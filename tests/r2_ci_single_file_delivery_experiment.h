#ifndef R2_CI_SINGLE_FILE_DELIVERY_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_DELIVERY_EXPERIMENT_H
#include "r2_ci_single_file_operations_experiment.h"

typedef enum {
    R2_CI_SINGLE_SWEEP_ERROR=-1,
    R2_CI_SINGLE_SWEEP_WAIT=0,
    R2_CI_SINGLE_SWEEP_PROGRESS=1,
    R2_CI_SINGLE_SWEEP_PUBLISHED=2,
    R2_CI_SINGLE_SWEEP_OBSOLETE=3
} R2CISingleSweepResult;

typedef struct {
    R2CIExtendedPending pending;
    R2CIExtendedStage source,dest;
    int64_t source_epoch,stage_epoch,candidate_epoch,identity_epoch,delivery_epoch;
} R2CISingleDeliveryBoundary;

/* Disposable state belongs to one live caller-owned connection. Reset it
 * before close/reopen, even if the same pointer address is later reused. */
typedef struct {
    sqlite3 *db;
    unsigned char source_manifest[32],catalog[32];
    int64_t source_epoch;
    R2CIExtendedFreshness freshness;
} R2CISingleDeliverySweep;

/* A complete observed boundary, read in one SQLite snapshot. Return 2
 * for a historical committed result awaiting source acknowledgment, 0
 * if the pending decision or its independent verification is absent,
 * and -1 for invalid/corrupt evidence. No native read or mutation. */
static inline int r2_ci_single_file_delivery_boundary_tx(sqlite3 *db,
    const R2CISingleFileExpected *expected,int64_t receipt,R2CISingleDeliveryBoundary *out)
{
    if(!out) return -1;
    *out=(R2CISingleDeliveryBoundary){0};
    if(!db || !expected || receipt<=0 || sqlite3_get_autocommit(db)) return -1;
    R2CISingleDeliveryBoundary b={0};
    int found=r2_ci_extended_decision_read_range_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,
        &expected->lineage,receipt-1,receipt,R2_CI_KINTENT_PENDING,&b.pending,&b.source);
    if(found!=1) return found;
    int replay=r2_ci_extended_result_replay_named_tx(db,R2_CI_STAGE_NAMES_INDEX,&b.pending,&b.source);
    if(replay) return replay==1?2:-1;
    found=r2_ci_stage_load_named(db,R2_CI_STAGE_NAMES_INDEX,b.pending.offer.manifest,&b.dest);
    if(found!=1) return found;
    if(!b.dest.sealed || b.dest.position!=b.source.position) return 0;
    if(memcmp(b.dest.seal,b.source.seal,32) ||
        r2_ci_stage_extent_named(db,R2_CI_STAGE_NAMES_INDEX,&b.dest)) return -1;
    int64_t position=0;int verified=0;
    R2CIExtendedManifestCursor cursor={0};
    if(r2_ci_stage_verified_cursor_named(db,R2_CI_STAGE_NAMES_INDEX,&b.dest,&position,&cursor,&verified))
        return -1;
    if(!verified || position!=b.dest.position) return 0;
    int64_t candidate=b.dest.header.assessment.session.candidate;
    if(r2_ci_stage_epoch_named(db,R2_CI_STAGE_NAMES_WORKSPACE,b.pending.offer.manifest,&b.source_epoch) ||
        r2_ci_stage_epoch_named(db,R2_CI_STAGE_NAMES_INDEX,b.pending.offer.manifest,&b.stage_epoch) ||
        r2_ci_audit_epoch_named(db,R2_CI_STAGE_NAMES_INDEX,candidate,&b.candidate_epoch) ||
        r2_ci_audit_epoch_named(db,R2_CI_STAGE_NAMES_INDEX,0,&b.identity_epoch) ||
        r2_ci_extended_observation_epoch(db,b.pending.offer.manifest,&b.delivery_epoch)) return -1;
    *out=b;return 1;
}

static inline int r2_ci_single_file_delivery_same(const R2CISingleDeliveryBoundary *a,
    const R2CISingleDeliveryBoundary *b)
{
    return a->pending.receipt==b->pending.receipt &&
        !memcmp(a->pending.operation,b->pending.operation,32) &&
        !memcmp(a->pending.offer.manifest,b->pending.offer.manifest,32) &&
        !memcmp(a->pending.offer.seal,b->pending.offer.seal,32) &&
        a->source.position==b->source.position && a->dest.position==b->dest.position &&
        a->source_epoch==b->source_epoch && a->stage_epoch==b->stage_epoch &&
        a->delivery_epoch==b->delivery_epoch;
}

static inline int r2_ci_single_file_sweep_matches(const R2CIExtendedFreshness *f,
    const R2CISingleDeliveryBoundary *b)
{
    return f->stage_names==R2_CI_STAGE_NAMES_INDEX && f->receipt==b->pending.receipt &&
        !memcmp(f->operation,b->pending.operation,32) &&
        f->candidate_epoch==b->candidate_epoch && f->identity_epoch==b->identity_epoch &&
        f->stage_epoch==b->stage_epoch && f->delivery_epoch==b->delivery_epoch &&
        f->position>=0 && f->position<=b->dest.position && f->sources>=0 &&
        f->sources<=f->position && f->sources<=b->dest.header.sources;
}

static inline int r2_ci_single_file_source_stage_unchanged(sqlite3 *db,
    const R2CISingleDeliveryBoundary *b,R2CIKnowledgeIntentState state)
{
    int64_t epoch=0;
    return !r2_ci_stage_epoch_named(db,R2_CI_STAGE_NAMES_WORKSPACE,b->pending.offer.manifest,&epoch) &&
        epoch==b->source_epoch &&
        !r2_ci_extended_decision_evidence_exact_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,&b->pending,state);
}

/* One detached delivery unit. The external fixture supplies the reader;
 * do not open native databases here. Source access runs ONLY after the
 * read snapshot commits. Each subsequent write is bound to the original
 * decision, verified stage, operation and epochs. The disposable cursor
 * advances only after commit. A committed publication remains pending
 * until a later stage-transfer replay acknowledges its exact result. */
static inline R2CISingleSweepResult r2_ci_single_file_delivery_step(sqlite3 *db,
    const R2CISingleFileExpected *expected,int64_t receipt,R2CISingleDeliverySweep *sweep,
    R2CISourceReader read,void *context)
{
    if(!db || !expected || !sweep || !read || receipt<=0 || !sqlite3_get_autocommit(db) ||
        sqlite3_db_readonly(db,"main")!=0 ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_SINGLE_SWEEP_ERROR;
    R2CISingleDeliveryBoundary before={0};
    int found=r2_ci_single_file_current_tx(db,expected)?
        r2_ci_single_file_delivery_boundary_tx(db,expected,receipt,&before):-1;
    R2CIExtendedFreshness next=sweep->freshness;
    R2CIExtendedFrame frame={0};
    int selected=0;
    if(found==1) {
        if(sweep->db!=db || sweep->source_epoch!=before.source_epoch ||
            memcmp(sweep->source_manifest,expected->source_manifest,32) ||
            memcmp(sweep->catalog,expected->catalog,32) ||
            !r2_ci_single_file_sweep_matches(&next,&before)) {
            next=(R2CIExtendedFreshness){.stage_names=R2_CI_STAGE_NAMES_INDEX,.receipt=receipt,
                .candidate_epoch=before.candidate_epoch,.identity_epoch=before.identity_epoch,
                .delivery_epoch=before.delivery_epoch,.stage_epoch=before.stage_epoch};
            memcpy(next.operation,before.pending.operation,32);
            memcpy(next.chain,before.pending.operation,32);
        }
        if(next.position<before.dest.position) {
            selected=r2_ci_stage_read_named(db,R2_CI_STAGE_NAMES_INDEX,before.pending.offer.manifest,
                next.position+1,&frame);
            if(selected!=1) found=-1;
        }
    }
    if(r2_ci_finish(db,found>=0)) return R2_CI_SINGLE_SWEEP_ERROR;
    if(found!=1) {*sweep=(R2CISingleDeliverySweep){0};return R2_CI_SINGLE_SWEEP_WAIT;}
    int observed=1;
    R2CIRevision now={0};
    if(selected && frame.kind==R2_CI_MANIFEST_SOURCE) {
        observed=r2_ci_knowledge_manifest_source_observe_using(db,&frame.data.source.observed,
            read,context,r2_ci_single_file_index_layout,expected,&now);
        if(observed<0) return R2_CI_SINGLE_SWEEP_ERROR;
        if(observed==2) {*sweep=(R2CISingleDeliverySweep){0};return R2_CI_SINGLE_SWEEP_WAIT;}
    }
    if(r2_ci_single_file_begin_write(db,expected)) return R2_CI_SINGLE_SWEEP_ERROR;
    R2CISingleDeliveryBoundary current={0};
    found=r2_ci_single_file_delivery_boundary_tx(db,expected,receipt,&current);
    R2CISingleSweepResult result=R2_CI_SINGLE_SWEEP_ERROR;
    int verify_boundary=0;
    if(found>=0 && (found!=1 || !r2_ci_single_file_delivery_same(&before,&current) ||
        (observed && (current.candidate_epoch!=before.candidate_epoch ||
                     current.identity_epoch!=before.identity_epoch)))) {
        result=R2_CI_SINGLE_SWEEP_WAIT;
    } else if(found==1 && !observed) {
        verify_boundary=1;
        /* Changed native evidence may alter the candidate epochs. It
         * cannot authorize retiring a different or mutated decision. */
        if(r2_ci_extended_pending_finish_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,&current.pending,
                R2_CI_KINTENT_OBSOLETE)==1)
            result=R2_CI_SINGLE_SWEEP_OBSOLETE;
    } else if(found==1) {
        verify_boundary=1;
        int ok=1;
        if(selected && frame.kind==R2_CI_MANIFEST_SOURCE) {
            unsigned char chain[32];
            ok=now.observation>=frame.data.source.observed.observation &&
                r2_ci_registry_dependency_tx(db,&now)==R2_CI_RESOLVED &&
                !r2_ci_extended_delivery_hash("R2-CI-delivery-source-v1",next.chain,frame.digest,
                    next.position+1,now.observation,now.digest,chain) &&
                !r2_ci_extended_observation_append_tx(db,current.pending.offer.manifest,
                    next.position+1,&now,next.delivery_epoch);
            if(ok) {memcpy(next.chain,chain,32);next.delivery_epoch++;next.sources++;}
        } else if(selected) ok=!r2_ci_extended_observation_absent_tx(db,current.pending.offer.manifest,
            next.position+1);
        if(ok && selected) next.position++;
        if(ok && next.position==current.dest.position) {
            int published=r2_ci_extended_publish_using_tx(db,R2_CI_STAGE_NAMES_INDEX,
                &current.pending,&current.dest,&next,r2_ci_single_file_index_layout,expected);
            if(published==1) result=R2_CI_SINGLE_SWEEP_PUBLISHED;
            else if(published==0) result=R2_CI_SINGLE_SWEEP_WAIT;
            else if(published==2 && r2_ci_extended_pending_finish_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,
                    &current.pending,R2_CI_KINTENT_OBSOLETE)==1)
                result=R2_CI_SINGLE_SWEEP_OBSOLETE;
        } else if(ok) result=R2_CI_SINGLE_SWEEP_PROGRESS;
    }
    if(result>=0 && verify_boundary) {
        int64_t stage=0,delivery=0,epoch=0,identity=0;
        R2CIKnowledgeIntentState state=result==R2_CI_SINGLE_SWEEP_OBSOLETE?
            R2_CI_KINTENT_OBSOLETE:R2_CI_KINTENT_PENDING;
        if(!r2_ci_single_file_source_stage_unchanged(db,&current,state) ||
            r2_ci_stage_epoch_named(db,R2_CI_STAGE_NAMES_INDEX,current.pending.offer.manifest,&stage) ||
            stage!=current.stage_epoch ||
            r2_ci_extended_observation_epoch(db,current.pending.offer.manifest,&delivery) ||
            delivery!=next.delivery_epoch ||
            r2_ci_audit_epoch_named(db,R2_CI_STAGE_NAMES_INDEX,current.dest.header.assessment.session.candidate,&epoch) ||
            epoch!=current.candidate_epoch ||
            r2_ci_audit_epoch_named(db,R2_CI_STAGE_NAMES_INDEX,0,&identity) || identity!=current.identity_epoch ||
            (selected && observed && frame.kind==R2_CI_MANIFEST_SOURCE &&
                r2_ci_extended_observation_exact_tx(db,current.pending.offer.manifest,next.position,&now)) ||
            (result==R2_CI_SINGLE_SWEEP_PUBLISHED &&
                r2_ci_extended_result_replay_named_tx(db,R2_CI_STAGE_NAMES_INDEX,&current.pending,&current.source)!=1))
            result=R2_CI_SINGLE_SWEEP_ERROR;
    }
    if(r2_ci_single_file_finish_write(db,expected,result>=0)) return R2_CI_SINGLE_SWEEP_ERROR;
    *sweep=(R2CISingleDeliverySweep){0};
    if(result==R2_CI_SINGLE_SWEEP_PROGRESS) {
        sweep->db=db;sweep->source_epoch=current.source_epoch;sweep->freshness=next;
        memcpy(sweep->source_manifest,expected->source_manifest,32);
        memcpy(sweep->catalog,expected->catalog,32);
    }
    return result;
}
#endif
