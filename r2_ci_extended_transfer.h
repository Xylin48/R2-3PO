#ifndef R2_CI_EXTENDED_TRANSFER_H
#define R2_CI_EXTENDED_TRANSFER_H
#include "r2_ci_extended_decision.h"
#include "r2_ci_knowledge_pending.h"

/* Reconstruct the original decision from its immutable checkpoint and the
 * exact ordered reasoning-source slots before copying pre-decision evidence.
 * This step confers no delivery-time freshness or learned-result status. */
typedef struct {
    int64_t receipt,thread,version;
    R2EvidenceGeneration workspace,target,journal;
    R2CIExtendedOffer offer;
    unsigned char operation[32];
    char note[R2_CI_THREAD_NOTE+1];
    size_t count;
    R2CIRevision sources[3];
} R2CIExtendedPending;

static inline int r2_ci_extended_pending_sources_tx(sqlite3 *work,int64_t receipt,
    R2CIRevision sources[3],size_t *count)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT slot,generation,native_id,observation,revision,digest "
        "FROM main.ci_concept_reasoning_source WHERE receipt=?1 ORDER BY slot LIMIT 4;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,receipt);
    *count=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(*count==3 || sqlite3_column_type(st,0)!=SQLITE_INTEGER ||
            sqlite3_column_type(st,2)!=SQLITE_INTEGER || sqlite3_column_type(st,3)!=SQLITE_INTEGER ||
            sqlite3_column_type(st,4)!=SQLITE_INTEGER ||
            sqlite3_column_int64(st,0)!=(int64_t)*count+1) {rc=SQLITE_ERROR;break;}
        R2CIRevision *r=&sources[(*count)++];
        r->key.owner=R2_EVIDENCE_LIFE_LOG;
        r->key.id=sqlite3_column_int64(st,2);r->observation=sqlite3_column_int64(st,3);
        r->revision=sqlite3_column_int64(st,4);r->status=R2_CI_RESOLVED;r->known=R2_CI_REV_PRESENT;
        if(r2_ci_extended_blob(st,1,r->key.generation.bytes,16) || r2_ci_extended_blob(st,5,r->digest,32) ||
            !r2_evidence_key_valid(&r->key) || r->revision<=0 || r->observation<r->revision) {rc=SQLITE_ERROR;break;}
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && *count>0?0:-1;
}

static inline int r2_ci_extended_decision_read_range_named_tx(sqlite3 *work,R2CIStageNames names,const R2CICoordinator *binding,int64_t after,int64_t through,
    R2CIKnowledgeIntentState state,R2CIExtendedPending *p,R2CIExtendedStage *s)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    if(after<0 || through<after || state<R2_CI_KINTENT_PENDING || state>R2_CI_KINTENT_OBSOLETE) return -1;
    *p=(R2CIExtendedPending){.workspace=binding->workspace,.target=binding->target,.journal=binding->journal};
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT d.receipt,d.manifest,d.seal,d.operation,d.note,r.thread,r.version,"
        "r.note=d.note AND r.polarity=0 AND r.status=0,c.candidate,c.target,c.journal,c.digest "
        "FROM main.ci_extended_decision_v1 d LEFT JOIN main.ci_concept_reasoning r ON r.id=d.receipt "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=r.thread AND c.version=r.version "
        "WHERE d.workspace=?1 AND d.state=?4 AND d.receipt>?2 AND d.receipt<=?3 ORDER BY d.receipt LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,binding->workspace.bytes,16,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,4,state);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        int types=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,4)==SQLITE_TEXT &&
            sqlite3_column_type(st,5)==SQLITE_INTEGER && sqlite3_column_type(st,6)==SQLITE_INTEGER &&
            sqlite3_column_type(st,8)==SQLITE_INTEGER;
        p->receipt=sqlite3_column_int64(st,0);p->thread=sqlite3_column_int64(st,5);
        p->version=sqlite3_column_int64(st,6);
        const unsigned char *note=sqlite3_column_text(st,4);
        int n=sqlite3_column_bytes(st,4);
        unsigned char target[16],journal[16],review[32];
        int ok=types && p->receipt>after && p->receipt<=through &&
            note && n>0 && (size_t)n<sizeof(p->note) && !memchr(note,0,(size_t)n) &&
            sqlite3_column_int(st,7)==1 && !r2_ci_extended_blob(st,1,p->offer.manifest,32) &&
            !r2_ci_extended_blob(st,2,p->offer.seal,32) && !r2_ci_extended_blob(st,3,p->operation,32) &&
            !r2_ci_extended_blob(st,9,target,16) && !r2_ci_extended_blob(st,10,journal,16) &&
            !r2_ci_extended_blob(st,11,review,32) && !memcmp(target,binding->target.bytes,16) &&
            !memcmp(journal,binding->journal.bytes,16) && r2_ci_stage_load_named(work,names,p->offer.manifest,s)==1 && s->sealed;
        const R2CIExtendedSession *session=&s->header.assessment.session;
        ok=ok && !memcmp(s->header.workspace.bytes,binding->workspace.bytes,16) &&
            session->candidate==sqlite3_column_int64(st,8) && !memcmp(review,session->review,32) &&
            !memcmp(target,session->target.bytes,16) && !memcmp(journal,session->journal.bytes,16) &&
            session->thread==p->thread && p->version>s->header.synthesis_version &&
            p->receipt>s->header.synthesis_receipt && !memcmp(p->offer.seal,s->seal,32);
        if(ok) {memcpy(p->note,note,(size_t)n);p->note[n]=0;}
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    unsigned char digest[32];
    R2CIExtendedManifestCursor cursor={0};int64_t pos=0;int verified=0;
    if(r2_ci_stage_extent_named(work,names,s) ||
        r2_ci_stage_verified_cursor_named(work,names,s,&pos,&cursor,&verified) || !verified ||
        r2_ci_extended_pending_sources_tx(work,p->receipt,p->sources,&p->count) ||
        r2_ci_extended_operation_hash(&binding->workspace,p->receipt,p->version,s->seal,p->note,p->sources,p->count,digest) ||
        memcmp(digest,p->operation,32)) return -1;
    return 1;
}

static inline int r2_ci_extended_decision_read_range_tx(sqlite3 *work,const R2CICoordinator *binding,int64_t after,int64_t through,
    R2CIKnowledgeIntentState state,R2CIExtendedPending *p,R2CIExtendedStage *s)
{
    return r2_ci_extended_decision_read_range_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,binding,after,through,state,p,s);
}

static inline int r2_ci_extended_pending_read_range_tx(sqlite3 *work,const R2CICoordinator *binding,int64_t after,int64_t through,
    R2CIExtendedPending *p,R2CIExtendedStage *s)
{
    return r2_ci_extended_decision_read_range_tx(work,binding,after,through,R2_CI_KINTENT_PENDING,p,s);
}

static inline int r2_ci_extended_pending_read_tx(sqlite3 *work,const R2CICoordinator *binding,int64_t after,
    R2CIExtendedPending *p,R2CIExtendedStage *s)
{
    return r2_ci_extended_pending_read_range_tx(work,binding,after,INT64_MAX,p,s);
}

typedef struct {
    int64_t receipt,position;
    int64_t candidate_epoch,identity_epoch,delivery_epoch,stage_epoch,sources;
    R2CIStageNames stage_names;
    unsigned char operation[32],chain[32];
} R2CIExtendedFreshness;

/* The terminal state must refer to the same original checkpoint,
 * sealed manifest and ordered source slots, not merely a matching
 * decision row. Reuse the bounded durable reader in the source write
 * transaction before and after changing state. No native owner read. */
static inline int r2_ci_extended_decision_evidence_exact_named_tx(sqlite3 *work,R2CIStageNames names,const R2CIExtendedPending *p,
    R2CIKnowledgeIntentState state)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    if(!p || p->receipt<=0 || sqlite3_get_autocommit(work)) return -1;
    R2CICoordinator binding={.workspace=p->workspace,.target=p->target,.journal=p->journal};
    R2CIExtendedPending saved={0};R2CIExtendedStage stage={0};
    return !r2_ci_extended_decision_exact_tx(work,p->receipt,&p->workspace,&p->offer,p->note,p->operation,state) &&
        r2_ci_extended_decision_read_range_named_tx(work,names,&binding,p->receipt-1,p->receipt,state,&saved,&stage)==1 &&
        saved.receipt==p->receipt && saved.thread==p->thread && saved.version==p->version &&
        saved.count==p->count && !memcmp(saved.offer.manifest,p->offer.manifest,32) &&
        !memcmp(saved.offer.seal,p->offer.seal,32) && !memcmp(saved.operation,p->operation,32) &&
        !strcmp(saved.note,p->note)?0:-1;
}

static inline int r2_ci_extended_decision_evidence_exact_tx(sqlite3 *work,const R2CIExtendedPending *p,
    R2CIKnowledgeIntentState state)
{
    return r2_ci_extended_decision_evidence_exact_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,p,state);
}

static inline int r2_ci_extended_pending_finish_named_tx(sqlite3 *work,R2CIStageNames names,const R2CIExtendedPending *p,R2CIKnowledgeIntentState state)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    if(!work || !p || (state!=R2_CI_KINTENT_APPLIED && state!=R2_CI_KINTENT_OBSOLETE) ||
        sqlite3_get_autocommit(work) || sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE) return -1;
    int ok=!r2_ci_extended_decision_evidence_exact_named_tx(work,names,p,R2_CI_KINTENT_PENDING);
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(work,"UPDATE main.ci_extended_decision_v1 SET state=?3 "
        "WHERE receipt=?1 AND state=1 AND operation=?2;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->receipt);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->operation,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,state);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1 &&
        !r2_ci_extended_decision_evidence_exact_named_tx(work,names,p,state);
    return ok?1:-1;
}

static inline int r2_ci_extended_pending_finish_named(sqlite3 *work,R2CIStageNames names,
    const R2CIExtendedPending *p,R2CIKnowledgeIntentState state)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    if(!work || !p || (state!=R2_CI_KINTENT_APPLIED && state!=R2_CI_KINTENT_OBSOLETE) ||
        !sqlite3_get_autocommit(work) || sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_extended_pending_finish_named_tx(work,names,p,state);
    return r2_ci_finish(work,n==1)?-1:n;
}

static inline int r2_ci_extended_pending_finish(sqlite3 *work,const R2CIExtendedPending *p,R2CIKnowledgeIntentState state)
{
    return r2_ci_extended_pending_finish_named(work,R2_CI_STAGE_NAMES_LEGACY,p,state);
}

/* Read one native dependency after destination verification. A recoverable
 * outage leaves both the operation and the current source position pending.
 * Cached observations never substitute for these delivery-time reads. */
static inline int r2_ci_extended_fresh_step_named_checked(sqlite3 *work,R2CIStageNames work_names,sqlite3 *index,R2CIStageNames index_names,
    const R2CIExtendedPending *p,const R2CIExtendedStage *dest,R2CIExtendedFreshness *fresh,
    R2CISourceReader read,void *source,R2CIKnowledgeIntentState *state,
    sqlite3 *queue,const R2CICoordinator *binding)
{
    if(!((work_names==R2_CI_STAGE_NAMES_LEGACY && index_names==R2_CI_STAGE_NAMES_LEGACY) ||
         (work_names==R2_CI_STAGE_NAMES_WORKSPACE && index_names==R2_CI_STAGE_NAMES_INDEX)) ||
        (binding && (!queue || work_names!=R2_CI_STAGE_NAMES_LEGACY))) return -1;
    int64_t candidate=dest->header.assessment.session.candidate;
    int64_t epoch=0,identity=0,delivery=0,stage=0;
    if(r2_ci_audit_epoch_named(index,index_names,candidate,&epoch) ||
        r2_ci_audit_epoch_named(index,index_names,0,&identity) ||
        r2_ci_extended_observation_epoch(index,dest->header.digest,&delivery) ||
        r2_ci_stage_epoch_named(index,index_names,dest->header.digest,&stage)) return -1;
    if(fresh->stage_names!=index_names || fresh->receipt!=p->receipt || memcmp(fresh->operation,p->operation,32) ||
        fresh->candidate_epoch!=epoch || fresh->identity_epoch!=identity || fresh->delivery_epoch!=delivery ||
        fresh->stage_epoch!=stage) {
        *fresh=(R2CIExtendedFreshness){.stage_names=index_names,.receipt=p->receipt,.candidate_epoch=epoch,.identity_epoch=identity,
            .delivery_epoch=delivery,.stage_epoch=stage};
        memcpy(fresh->operation,p->operation,32);
        memcpy(fresh->chain,p->operation,32);
    }
    if(fresh->position>=dest->position) return 0;
    /* Pin the verified stage and the selected frame in a read snapshot.
       Do not retain that transaction across native owner I/O. */
    if(!sqlite3_get_autocommit(index) || sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t snapshot_epoch=0,verified_position=0;int verified=0;
    R2CIExtendedFrame frame={0};R2CIExtendedManifestCursor cursor={0};
    int status=r2_ci_stage_epoch_named(index,index_names,dest->header.digest,&snapshot_epoch);
    if(!status && snapshot_epoch==stage)
        status=r2_ci_stage_verified_cursor_named(index,index_names,dest,&verified_position,&cursor,&verified);
    int current=!status && snapshot_epoch==stage && verified && verified_position==dest->position;
    int read_frame=current?r2_ci_stage_read_named(index,index_names,dest->header.digest,fresh->position+1,&frame):0;
    /* Missing/invalidated verification is retryable; corrupt verification
       or an unreadable epoch remains an actual error. */
    if(r2_ci_finish(index,!status && read_frame>=0)) return -1;
    if(!current) {*fresh=(R2CIExtendedFreshness){0};return 0;}
    if(read_frame!=1) return -1;
    if(frame.kind==R2_CI_MANIFEST_SOURCE) {
        R2CIRevision now={0};
        R2CITurnIndexBinding owner={.target=binding?&binding->target:NULL,.journal=binding?&binding->journal:NULL};
        int n=r2_ci_extended_delivery_source_observe(index,
            &frame.data.source.observed,read,source,NULL,NULL,binding?&owner:NULL,&now);
        if(n<0) return -1;
        /* Negative evidence cannot retire a receipt in a different
           workspace/queue/journal after an unlocked native callback. */
        R2CICoordinator actual={0};
        if(binding && (r2_ci_coordinator_binding(work,queue,index,&actual) ||
                       !r2_ci_coordinator_same(binding,&actual))) {
            *fresh=(R2CIExtendedFreshness){0};return -1;
        }
        if(n==2) return 0;
        /* The native callback runs outside the staging transaction.
           A changed manifest invalidates even a negative observation;
           it cannot retire an accepted operation on the wrong frame. */
        int64_t current_stage=0;
        if(r2_ci_stage_epoch_named(index,index_names,dest->header.digest,&current_stage)) return -1;
        if(current_stage!=stage) {
            *fresh=(R2CIExtendedFreshness){0};
            return 0;
        }
        if(!n) {
            *fresh=(R2CIExtendedFreshness){0};
            int finished=r2_ci_extended_pending_finish_named(work,work_names,p,R2_CI_KINTENT_OBSOLETE);
            if(finished==1) *state=R2_CI_KINTENT_OBSOLETE;
            return finished;
        }
        unsigned char chain[32];
        if(now.observation<frame.data.source.observed.observation ||
            r2_ci_extended_delivery_hash("R2-CI-delivery-source-v1",fresh->chain,frame.digest,
                fresh->position+1,now.observation,now.digest,chain)) return -1;
        if(binding) {
            if(!sqlite3_get_autocommit(index) || sqlite3_exec(index,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
            int64_t pinned=0;
            int valid=r2_ci_turn_index_bound(index,&owner) &&
                !r2_ci_stage_epoch_named(index,index_names,dest->header.digest,&pinned) && pinned==stage &&
                !r2_ci_extended_observation_append_tx(index,dest->header.digest,fresh->position+1,&now,delivery) &&
                r2_ci_turn_index_bound(index,&owner);
            if(r2_ci_finish(index,valid)) return -1;
        } else if(r2_ci_extended_observation_append(index,dest->header.digest,fresh->position+1,&now,delivery)) return -1;
        memcpy(fresh->chain,chain,32);
        fresh->delivery_epoch++;
        fresh->sources++;
    } else if(r2_ci_extended_observation_absent_tx(index,dest->header.digest,fresh->position+1)) return -1;
    fresh->position++;
    return 1;
}

static inline int r2_ci_extended_fresh_step_named(sqlite3 *work,R2CIStageNames work_names,sqlite3 *index,R2CIStageNames index_names,
    const R2CIExtendedPending *p,const R2CIExtendedStage *dest,R2CIExtendedFreshness *fresh,
    R2CISourceReader read,void *source,R2CIKnowledgeIntentState *state)
{return r2_ci_extended_fresh_step_named_checked(work,work_names,index,index_names,p,dest,fresh,
    read,source,state,NULL,NULL);}

static inline int r2_ci_extended_fresh_step(sqlite3 *work,sqlite3 *index,
    const R2CIExtendedPending *p,const R2CIExtendedStage *dest,R2CIExtendedFreshness *fresh,
    R2CISourceReader read,void *source,R2CIKnowledgeIntentState *state)
{
    return r2_ci_extended_fresh_step_named(work,R2_CI_STAGE_NAMES_LEGACY,index,R2_CI_STAGE_NAMES_LEGACY,
        p,dest,fresh,read,source,state);
}

static inline int r2_ci_extended_result_replay_named_tx(sqlite3 *index,R2CIStageNames names,const R2CIExtendedPending *p,
    const R2CIExtendedStage *source)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_INDEX) return -1;
    R2CIExtendedResultReceipt r={0};R2CIExtendedStage saved={0};
    R2CIExtendedManifestCursor cursor={0};int64_t id=0;
    int n=r2_ci_extended_result_read_named_tx(index,names,&source->header.workspace,p->receipt,
        source->header.assessment.session.candidate,&r,&saved,&cursor,&id);
    if(n!=1) return n;
    return memcmp(r.operation,p->operation,32) || memcmp(r.manifest,p->offer.manifest,32)?-1:1;
}

static inline int r2_ci_extended_result_replay_tx(sqlite3 *index,const R2CIExtendedPending *p,
    const R2CIExtendedStage *source)
{
    return r2_ci_extended_result_replay_named_tx(index,R2_CI_STAGE_NAMES_LEGACY,p,source);
}

/* Check the current review and verified destination in the same index
 * transaction as publication. This is an observed boundary after a
 * sequential native sweep. Native owners retain their write authority. */
typedef struct {
    R2CIExtendedStage actual;
    R2CIExtendedManifestCursor cursor;
    int64_t candidate,epoch,identity,delivery,stage;
} R2CIExtendedPublication;

/* Read-only original publication predicate. 1 ready, 0 retry, 2
 * terminal semantic rejection, -1 malformed/error. Split roles have
 * unprefixed stage tables and externally bound target/journal tokens.
 * This predicate can be checked again during an independent ACK. */
static inline int r2_ci_extended_publication_check_tx(sqlite3 *index,R2CIStageNames names,const R2CIExtendedPending *p,
    const R2CIExtendedStage *dest,const R2CIExtendedFreshness *fresh,R2CIIndexBinding layout,const void *expected,
    const R2CIIndexTokens *projected,R2CIExtendedPublication *out)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_INDEX) return -1;
    R2CIExtendedStage actual={0};R2CIExtendedManifestCursor cursor={0};
    if(!index || sqlite3_get_autocommit(index) || !p || !dest || !fresh || !out ||
        (layout && !layout(index,expected))) return -1;
    int64_t position=0,epoch=0,identity=0,delivery=0,stage=0;int verified=0;
    int64_t candidate=dest->header.assessment.session.candidate;
    if(fresh->stage_names!=names || fresh->receipt!=p->receipt || fresh->position!=dest->position ||
        memcmp(fresh->operation,p->operation,32) ||
        r2_ci_audit_epoch_named(index,names,candidate,&epoch) ||
        r2_ci_audit_epoch_named(index,names,0,&identity) ||
        r2_ci_stage_load_named(index,names,p->offer.manifest,&actual)!=1 || !actual.sealed ||
        actual.position!=dest->position || memcmp(actual.seal,p->offer.seal,32) ||
        r2_ci_stage_verified_cursor_named(index,names,&actual,&position,&cursor,&verified) || !verified ||
        r2_ci_extended_observation_epoch(index,p->offer.manifest,&delivery) ||
        r2_ci_stage_epoch_named(index,names,p->offer.manifest,&stage)) return -1;
    /* An actual intervening mutation invalidates the disposable sweep,
       not the accepted decision. Avoid starting result insertion when
       the existing observed boundary is already stale. */
    if(epoch!=fresh->candidate_epoch || identity!=fresh->identity_epoch ||
        delivery!=fresh->delivery_epoch || stage!=fresh->stage_epoch) return 0;
    R2CIConceptReview review={0};R2CIAdoption adoption={0};
    int n=r2_ci_concept_review_owned_tx(index,candidate,&review,layout,expected,projected);
    if(n<0) return -1;
    if(!n) return 2;
    /* Missing current coverage can recover after the inventory lane runs.
       A complete but different review cannot authorize the old decision. */
    if(!review.inventory.complete) return 0;
    if(!r2_ci_extended_manifest_eligible(&actual.header,&cursor,&review)) return 2;
    if(r2_ci_adoption_named_using_tx(index,&review,&adoption,names==R2_CI_STAGE_NAMES_INDEX?R2_CI_MANIFEST_NAMES_INDEX:R2_CI_MANIFEST_NAMES_LEGACY,layout,expected,projected)<0) return -1;
    if(adoption.state==R2_CI_ADOPTION_CURRENT) return 2;
    for(size_t i=0;i<p->count;i++) {
        int current=r2_ci_candidate_receipt_current_tx(index,&p->sources[i]);
        if(current<0) return -1;
        if(!current || r2_ci_registry_dependency_tx(index,&p->sources[i])!=R2_CI_RESOLVED) return 2;
    }
    *out=(R2CIExtendedPublication){.actual=actual,.cursor=cursor,.candidate=candidate,
        .epoch=epoch,.identity=identity,.delivery=delivery,.stage=stage};
    return 1;
}

static inline int r2_ci_extended_publish_owned_tx(sqlite3 *index,R2CIStageNames names,const R2CIExtendedPending *p,
    const R2CIExtendedStage *dest,const R2CIExtendedFreshness *fresh,R2CIIndexBinding layout,const void *expected,
    const R2CIIndexTokens *projected)
{
    if(!index || sqlite3_txn_state(index,"main")!=SQLITE_TXN_WRITE) return -1;
    R2CIExtendedPublication plan={0};
    int eligible=r2_ci_extended_publication_check_tx(index,names,p,dest,fresh,layout,expected,projected,&plan);
    if(eligible!=1) return eligible;
    R2CIExtendedStage actual=plan.actual;
    R2CIExtendedManifestCursor cursor=plan.cursor;
    int64_t candidate=plan.candidate,epoch=plan.epoch,identity=plan.identity,delivery=plan.delivery,stage=plan.stage;
    R2CIExtendedResultReceipt r={.receipt=p->receipt,.thread=p->thread,.version=p->version,.count=p->count};
    memcpy(r.manifest,p->offer.manifest,32);memcpy(r.seal,p->offer.seal,32);
    memcpy(r.operation,p->operation,32);memcpy(r.note,p->note,sizeof(r.note));
    memcpy(r.sources,p->sources,sizeof(r.sources));
    if(fresh->sources!=actual.header.sources || r2_ci_stage_extent_named(index,names,&actual) ||
        r2_ci_extended_observation_extent_tx(index,r.manifest,actual.position) ||
        r2_ci_extended_result_insert_tx(index,&actual,&r) ||
        r2_ci_extended_delivery_proof_tx(index,r.manifest,r.operation,fresh->chain,fresh->delivery_epoch,fresh->sources) ||
        r2_ci_extended_result_replay_named_tx(index,names,p,&actual)!=1) return -1;
    /* The final writes must not invalidate the observed boundary
       through a trigger, even if result readback itself is valid. */
    int64_t after_epoch=0,after_identity=0,after_stage=0,after_delivery=0;
    R2CIConceptReview after_review={0};
    if(r2_ci_audit_epoch_named(index,names,candidate,&after_epoch) || after_epoch!=epoch ||
        r2_ci_audit_epoch_named(index,names,0,&after_identity) || after_identity!=identity ||
        r2_ci_stage_epoch_named(index,names,r.manifest,&after_stage) || after_stage!=stage ||
        r2_ci_extended_observation_epoch(index,r.manifest,&after_delivery) || after_delivery!=delivery ||
        r2_ci_concept_review_owned_tx(index,candidate,&after_review,layout,expected,projected)!=1 ||
        !r2_ci_extended_manifest_eligible(&actual.header,&cursor,&after_review)) return -1;
    return 1;
}

static inline int r2_ci_extended_publish_using_tx(sqlite3 *index,R2CIStageNames names,const R2CIExtendedPending *p,
    const R2CIExtendedStage *dest,const R2CIExtendedFreshness *fresh,R2CIIndexBinding layout,const void *expected)
{
    if(names!=(layout?R2_CI_STAGE_NAMES_INDEX:R2_CI_STAGE_NAMES_LEGACY)) return -1;
    return r2_ci_extended_publish_owned_tx(index,names,p,dest,fresh,layout,expected,NULL);
}

static inline int r2_ci_extended_publish_tx(sqlite3 *index,const R2CIExtendedPending *p,
    const R2CIExtendedStage *dest,const R2CIExtendedFreshness *fresh)
{
    return r2_ci_extended_publish_using_tx(index,R2_CI_STAGE_NAMES_LEGACY,p,dest,fresh,NULL,NULL);
}

/* Copy at most one frame, or verify one destination row. Separate store
 * transactions and the expected final source seal permit restart at every
 * boundary. A staged receipt remains pending until native publication. */
static inline int r2_ci_extended_transfer_step_range_observed(const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,
    sqlite3 *index,int64_t *after,int64_t through,int64_t *receipt,R2CIExtendedFreshness *fresh,
    R2CISourceReader read,void *native,R2CIKnowledgeIntentState *state,int *stage_progress)
{
    if(stage_progress) *stage_progress=0;
    if(!binding || !after || !receipt || !fresh || !read || !state) return -1;
    *receipt=0;*state=R2_CI_KINTENT_PENDING;
    R2CICoordinator actual={0};
    if(r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(binding,&actual) ||
        sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIExtendedPending p={0};R2CIExtendedStage source={0},dest={0};
    R2CITurnIndexBinding owner={.target=&binding->target,.journal=&binding->journal};
    int found=r2_ci_extended_pending_read_range_tx(work,binding,*after,through,&p,&source);
    if(r2_ci_finish(work,found>=0)) return -1;
    if(!found) {*after=0;return 0;}
    *state=R2_CI_KINTENT_PENDING;
    *after=p.receipt;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int replay=r2_ci_turn_index_bound(index,&owner)?r2_ci_extended_result_replay_tx(index,&p,&source):-1;
    if(r2_ci_finish(index,replay>=0)) return -1;
    if(replay) {
        if(r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(binding,&actual)) return -1;
        int finished=r2_ci_extended_pending_finish(work,&p,R2_CI_KINTENT_APPLIED);
        if(finished==1) {*receipt=p.receipt;*state=R2_CI_KINTENT_APPLIED;}
        return finished;
    }
    int n=r2_ci_stage_load(index,p.offer.manifest,&dest);
    if(n<0) return -1;
    int staging=1;
    if(!n) n=r2_ci_stage_begin(index,&source.header)?-1:1;
    else if(dest.position<source.position) {
        R2CIExtendedFrame frame={0};
        int64_t pos=dest.position+1;
        if(r2_ci_stage_read(work,p.offer.manifest,pos,&frame)!=1) return -1;
        n=r2_ci_stage_append_expected(index,p.offer.manifest,pos,&frame,p.offer.seal);
    } else if(dest.position==source.position && dest.sealed && !memcmp(source.seal,dest.seal,32)) {
        n=r2_ci_stage_verify_durable(index,p.offer.manifest);
        if(!n) {
            staging=0;
            R2CIKnowledgeIntentState next=R2_CI_KINTENT_PENDING;
            n=r2_ci_extended_fresh_step_named_checked(work,R2_CI_STAGE_NAMES_LEGACY,index,R2_CI_STAGE_NAMES_LEGACY,
                &p,&dest,fresh,read,native,&next,queue,binding);
            if(n==1) *state=next;
            if(n==1 && next==R2_CI_KINTENT_PENDING) {
                if(fresh->position<dest.position) *after=p.receipt-1;
                else {
                    if(r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(binding,&actual) ||
                        sqlite3_exec(index,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
                    int published=r2_ci_turn_index_bound(index,&owner)?r2_ci_extended_publish_tx(index,&p,&dest,fresh):-1;
                    if(r2_ci_finish(index,published>=0 && r2_ci_turn_index_bound(index,&owner))) {
                        *fresh=(R2CIExtendedFreshness){0};
                        return -1;
                    }
                    *fresh=(R2CIExtendedFreshness){0};
                    if(published) {
                        if(r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(binding,&actual)) return -1;
                        next=published==1?R2_CI_KINTENT_APPLIED:R2_CI_KINTENT_OBSOLETE;
                        n=r2_ci_extended_pending_finish(work,&p,next);
                        if(n==1) *state=next;
                    }
                }
            }
        }
    } else return -1;
    if(n==1) {
        *receipt=p.receipt;
        /* Only an actual durable stage create, append or verification
         * step earns staging continuation. Freshness and replay do not. */
        if(stage_progress && staging) *stage_progress=1;
    }
    return n;
}

static inline int r2_ci_extended_transfer_step_range(const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,
    sqlite3 *index,int64_t *after,int64_t through,int64_t *receipt,R2CIExtendedFreshness *fresh,
    R2CISourceReader read,void *native,R2CIKnowledgeIntentState *state)
{
    return r2_ci_extended_transfer_step_range_observed(binding,work,queue,index,after,through,receipt,
        fresh,read,native,state,NULL);
}

static inline int r2_ci_extended_transfer_step(const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,
    sqlite3 *index,int64_t *after,int64_t *receipt,R2CIExtendedFreshness *fresh,
    R2CISourceReader read,void *native,R2CIKnowledgeIntentState *state)
{
    return r2_ci_extended_transfer_step_range(binding,work,queue,index,after,INT64_MAX,receipt,fresh,read,native,state);
}
#endif
