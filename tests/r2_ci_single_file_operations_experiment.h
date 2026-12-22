#ifndef R2_CI_SINGLE_FILE_OPERATIONS_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_OPERATIONS_EXPERIMENT_H
#include "r2_ci_single_file_binding_experiment.h"
#include "r2_ci_extended_transfer.h"

/* Detached operations only. One connection owns each complete unit.
 * These are not a scheduler, native ownership lease, or permission to
 * open a live R2 installation. The expected binding is independent of
 * the candidate file. No source reader is invoked under a transaction. */
static inline int r2_ci_single_file_current_tx(sqlite3 *db,const R2CISingleFileExpected *expected)
{
    R2CICoordinator current={0};
    return !r2_ci_single_file_binding_tx(db,expected,&current,NULL);
}

static inline int r2_ci_single_file_index_layout(sqlite3 *db,const void *context)
{
    return r2_ci_single_file_current_tx(db,context);
}

static inline int r2_ci_single_file_begin_write(sqlite3 *db,const R2CISingleFileExpected *expected)
{
    if(!db || !expected || sqlite3_db_readonly(db,"main")!=0 ||
        !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    if(sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE ||
        !r2_ci_single_file_current_tx(db,expected)) return r2_ci_finish(db,0);
    return 0;
}

static inline int r2_ci_single_file_finish_write(sqlite3 *db,const R2CISingleFileExpected *expected,int ok)
{
    return r2_ci_finish(db,ok && r2_ci_single_file_current_tx(db,expected));
}

/* Stack-local read prefix of a fully authenticated, owned write.
 * Only the static operations below use this witness. They cannot invoke
 * a native reader, transaction control, or schema/configuration writes
 * while it is live. Keep full authentication after any mutation, and
 * the independent final binding before commit. Never replace a caller's
 * authorizer, or retain this value across a transaction boundary. */
typedef struct {
    sqlite3 *db;
    const R2CISingleFileExpected *expected;
    sqlite3_int64 changes;
    int64_t schema;
} R2CISingleOwnedPrefix;

static inline int r2_ci_single_file_begin_prefix(sqlite3 *db,
    const R2CISingleFileExpected *expected,R2CISingleOwnedPrefix *out)
{
    if(!out) return -1;
    *out=(R2CISingleOwnedPrefix){0};
    if(r2_ci_single_file_begin_write(db,expected)) return -1;
    R2CISingleOwnedPrefix cut={db,expected,sqlite3_total_changes64(db),0};
    if(cut.changes<0 || r2_ci_scalar(db,"PRAGMA main.schema_version;",&cut.schema))
        return r2_ci_finish(db,0);
    *out=cut;return 0;
}
static inline int r2_ci_single_file_owned_prefix_layout(sqlite3 *db,const void *context)
{
    const R2CISingleOwnedPrefix *cut=context;
    if(!cut || !cut->expected || !db || db!=cut->db || sqlite3_get_autocommit(db) ||
        sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return 0;
    int64_t schema=0;
    if(r2_ci_scalar(db,"PRAGMA main.schema_version;",&schema)) return 0;
    if(schema==cut->schema && sqlite3_total_changes64(db)==cut->changes) return 1;
    return r2_ci_single_file_current_tx(db,cut->expected);
}
static inline int r2_ci_single_file_owned_prefix_queue(sqlite3 *db,const void *context,
    R2EvidenceGeneration *queue,R2EvidenceGeneration *target)
{
    if(!queue || !target) return -1;
    *queue=(R2EvidenceGeneration){0};*target=(R2EvidenceGeneration){0};
    const R2CISingleOwnedPrefix *cut=context;
    if(!r2_ci_single_file_owned_prefix_layout(db,cut)) return -1;
    *queue=cut->expected->lineage.queue;*target=cut->expected->lineage.target;
    return 0;
}

static inline int r2_ci_single_file_workspace_checkpoint(sqlite3 *db,const R2CISingleFileExpected *expected,
    R2CIWorkspace *workspace)
{
    if(!workspace || !r2_ci_workspace_valid(workspace) ||
        r2_ci_single_file_begin_write(db,expected)) return -1;
    int ok=!r2_ci_workspace_checkpoint_tx(db,workspace);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;
    workspace->checkpoint=workspace->generation;
    return 0;
}

static inline int r2_ci_single_file_job_read(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t id,R2CIJob *out)
{
    if(!out) return -1;
    *out=(R2CIJob){0};
    if(!db || !expected || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIJob j={0};
    int n=r2_ci_job_read_using_tx(db,id,r2_ci_single_file_queue_identity,expected,&j);
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n==1) *out=j;
    return n;
}

static inline int r2_ci_single_file_job_enqueue(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIRevision *input,int64_t *out)
{
    R2CISingleOwnedPrefix cut={0};
    if(!out) return -1;
    *out=0;
    if(!r2_ci_job_input_valid(input) || r2_ci_single_file_begin_prefix(db,expected,&cut)) return -1;
    int64_t id=0;
    int ok=!r2_ci_job_enqueue_using_tx(db,r2_ci_single_file_owned_prefix_queue,&cut,
        &expected->lineage.queue,&expected->lineage.target,input,&id);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;
    *out=id;return 0;
}

/* The owner token is supplied by the serialized test owner. This does
 * not obtain or simulate the production native directory lock. */
static inline int r2_ci_single_file_job_claim(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t id,R2CIJobState state,const R2EvidenceGeneration *owner,R2CIJob *out)
{
    R2CISingleOwnedPrefix cut={0};
    if(!out) return -1;
    *out=(R2CIJob){0};
    if(id<=0 || (state!=R2_CI_JOB_PENDING && state!=R2_CI_JOB_DEFERRED) ||
        !r2_evidence_generation_valid(owner) || r2_ci_single_file_begin_prefix(db,expected,&cut)) return -1;
    R2CIJob j={0};
    int ok=!r2_ci_job_claim_using_tx(db,r2_ci_single_file_owned_prefix_queue,&cut,id,
        &expected->lineage.queue,&expected->lineage.target,state,owner,&j);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;
    *out=j;return 0;
}

/* Deferral requires the exact outstanding owned attempt. No arbitrary
 * ACKED or SUPERSEDED transition is exported by this adapter: those
 * need a checked destination receipt or a fresh owner revision. */
static inline int r2_ci_single_file_job_defer(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIJob *job,const R2EvidenceGeneration *owner)
{
    R2CISingleOwnedPrefix cut={0};
    if(!job || !r2_evidence_generation_valid(owner) ||
        r2_ci_single_file_begin_prefix(db,expected,&cut)) return -1;
    int n=r2_ci_job_transition_using_tx(db,r2_ci_single_file_owned_prefix_queue,&cut,
        job,R2_CI_JOB_DEFERRED,0,NULL,owner);
    return r2_ci_single_file_finish_write(db,expected,n>=0)?-1:n;
}

/* Historical receipt replay needs no native I/O. In the shared file the
 * receipt, exact claim and terminal update can be checked atomically.
 * An interrupted previous owner may be acknowledged by the serialized
 * test caller; no new claim or owner token is invented. */
static inline int r2_ci_single_file_job_replay_ack(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIJob *job)
{
    R2CISingleOwnedPrefix cut={0};
    if(!job || job->state!=R2_CI_JOB_CLAIMED ||
        r2_ci_single_file_begin_prefix(db,expected,&cut)) return -1;
    R2CIJob current={0};
    int64_t episode=0,verified=0;
    int ok=r2_ci_job_read_using_tx(db,job->id,r2_ci_single_file_owned_prefix_queue,&cut,&current)==1 &&
        r2_ci_job_same_claim(job,&current);
    int found=ok?r2_ci_receipt_tx(db,&job->input,&episode):-1;
    if(found==1) ok=!r2_ci_job_transition_using_tx(db,r2_ci_single_file_owned_prefix_queue,&cut,
        job,R2_CI_JOB_ACKED,episode,NULL,NULL) &&
        r2_ci_receipt_tx(db,&job->input,&verified)==1 && verified==episode;
    else ok=found==0;
    return r2_ci_single_file_finish_write(db,expected,ok)?-1:found;
}

typedef enum {
    R2_CI_SINGLE_TRANSFER_ERROR=-1,
    R2_CI_SINGLE_TRANSFER_IDLE=0,
    R2_CI_SINGLE_TRANSFER_PROGRESS=1,
    R2_CI_SINGLE_TRANSFER_NEEDS_SOURCE=2,
    R2_CI_SINGLE_TRANSFER_ACKNOWLEDGED=3
} R2CISingleTransferResult;

/* A bounded detached unit operates entirely inside one physical write
 * transaction. Keep original decision and independent destination
 * verification identities. It never asserts current native evidence
 * or creates a result from a verified stage alone. */
static inline R2CISingleTransferResult r2_ci_single_file_stage_transfer(sqlite3 *db,
    const R2CISingleFileExpected *expected,int64_t after,int64_t through,int64_t *receipt)
{
    if(!receipt) return R2_CI_SINGLE_TRANSFER_ERROR;
    *receipt=0;
    if(after<0 || through<after || r2_ci_single_file_begin_write(db,expected))
        return R2_CI_SINGLE_TRANSFER_ERROR;
    R2CIExtendedPending p={0};
    R2CIExtendedStage source={0},dest={0};
    int found=r2_ci_extended_decision_read_range_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,
        &expected->lineage,after,through,R2_CI_KINTENT_PENDING,&p,&source);
    R2CISingleTransferResult result=R2_CI_SINGLE_TRANSFER_ERROR;
    if(found==0) result=R2_CI_SINGLE_TRANSFER_IDLE;
    else if(found==1) {
        int64_t source_epoch=0,final_epoch=0;
        int ok=!r2_ci_stage_epoch_named(db,R2_CI_STAGE_NAMES_WORKSPACE,p.offer.manifest,&source_epoch);
        int replay=ok?r2_ci_extended_result_replay_named_tx(db,R2_CI_STAGE_NAMES_INDEX,&p,&source):-1;
        if(replay==1) {
            if(r2_ci_extended_pending_finish_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,&p,R2_CI_KINTENT_APPLIED)==1 &&
                r2_ci_extended_result_replay_named_tx(db,R2_CI_STAGE_NAMES_INDEX,&p,&source)==1)
                result=R2_CI_SINGLE_TRANSFER_ACKNOWLEDGED;
        } else if(replay==0) {
            int n=r2_ci_stage_load_named(db,R2_CI_STAGE_NAMES_INDEX,p.offer.manifest,&dest);
            if(n==0) {
                if(!r2_ci_stage_begin_named_tx(db,R2_CI_STAGE_NAMES_INDEX,&source.header))
                    result=R2_CI_SINGLE_TRANSFER_PROGRESS;
            } else if(n==1 && dest.position<source.position) {
                R2CIExtendedFrame frame={0};
                int64_t pos=dest.position+1;
                if(r2_ci_stage_read_named(db,R2_CI_STAGE_NAMES_WORKSPACE,p.offer.manifest,pos,&frame)==1 &&
                    r2_ci_stage_append_expected_named_tx(db,R2_CI_STAGE_NAMES_INDEX,p.offer.manifest,pos,
                        &frame,p.offer.seal)==1) result=R2_CI_SINGLE_TRANSFER_PROGRESS;
            } else if(n==1 && dest.position==source.position && dest.sealed &&
                !memcmp(source.seal,dest.seal,32)) {
                n=r2_ci_stage_verify_durable_named_tx(db,R2_CI_STAGE_NAMES_INDEX,p.offer.manifest);
                if(n==1) result=R2_CI_SINGLE_TRANSFER_PROGRESS;
                else if(n==0 && !r2_ci_stage_extent_named(db,R2_CI_STAGE_NAMES_INDEX,&dest))
                    result=R2_CI_SINGLE_TRANSFER_NEEDS_SOURCE;
            }
        }
        if(result>=0 && (r2_ci_stage_epoch_named(db,R2_CI_STAGE_NAMES_WORKSPACE,p.offer.manifest,&final_epoch) ||
            final_epoch!=source_epoch ||
            r2_ci_extended_decision_evidence_exact_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,&p,
                result==R2_CI_SINGLE_TRANSFER_ACKNOWLEDGED?R2_CI_KINTENT_APPLIED:R2_CI_KINTENT_PENDING)))
            result=R2_CI_SINGLE_TRANSFER_ERROR;
    }
    if(r2_ci_single_file_finish_write(db,expected,result>=0)) return R2_CI_SINGLE_TRANSFER_ERROR;
    if(found==1) *receipt=p.receipt;
    return result;
}


/* Keep an actual owned claim as a second identity fence across native
 * I/O. No source payload or queue transaction is held across callbacks. */
typedef struct {
    const R2CISingleFileExpected *expected;
    const R2CIJob *job;
    const R2EvidenceGeneration *owner;
} R2CISingleClaimBinding;

static inline int r2_ci_single_file_claim_bound_using(sqlite3 *db,const R2CISingleClaimBinding *b,
    R2CIQueueIdentityReader identity,const void *expected)
{
    if(!b || !b->job || !identity || !r2_evidence_generation_valid(b->owner) ||
        !db || sqlite3_get_autocommit(db)) return 0;
    R2CIJob current={0};
    return r2_ci_job_read_using_tx(db,b->job->id,identity,expected,&current)==1 &&
        r2_ci_job_same_claim(b->job,&current) &&
        r2_ci_job_owner_tx(db,current.id,current.attempt,b->owner,0)==1;
}
/* Native binding crosses an independent read/transaction boundary, so
 * it always retains the original complete callback authentication. */
static inline int r2_ci_single_file_claim_bound(sqlite3 *db,const void *context)
{
    const R2CISingleClaimBinding *b=context;
    return b && r2_ci_single_file_claim_bound_using(db,b,r2_ci_single_file_queue_identity,b->expected);
}

/* 0 acknowledged, 1 deferred, 2 superseded, -1 blocked. The actual
 * consolidation algorithm creates the destination episode and receipt
 * first. The queue is acknowledged in a later transaction; interruption
 * at that boundary remains recoverable by the original receipt replay. */
static inline int r2_ci_single_file_process_claim(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIJob *job,const R2EvidenceGeneration *owner,R2CISourceReader read,void *context,int follow_revision)
{
    if(!db || !expected || !job || job->state!=R2_CI_JOB_CLAIMED ||
        !r2_ci_job_input_valid(&job->input) || !read || !r2_evidence_generation_valid(owner) ||
        !sqlite3_get_autocommit(db) || sqlite3_db_readonly(db,"main")!=0) return -1;
    R2CISingleClaimBinding binding={expected,job,owner};
    int64_t episode=0;
    R2CIRevision replacement={0};
    /* The claim predicate authenticates the complete layout before reading
     * the exact job and owner. Use it as the combined layout predicate,
     * retaining the generic target check without repeating the same catalog.
     * Independent layout checks also require the current claim. No witness
     * crosses a native owner callback or SQLite transaction boundary. */
    R2CIBindResult rc=r2_ci_bind_turn_result_using(db,&expected->lineage.target,&job->input,
        read,context,&episode,follow_revision?&replacement:NULL,
        r2_ci_single_file_claim_bound,&binding,NULL,NULL);
    R2CISingleOwnedPrefix cut={0};
    if(rc==R2_CI_BIND_ERROR || r2_ci_single_file_begin_prefix(db,expected,&cut)) return -1;
    int64_t committed=0,confirmed=0;
    int found=r2_ci_single_file_claim_bound_using(db,&binding,r2_ci_single_file_owned_prefix_queue,&cut)?r2_ci_receipt_tx(db,&job->input,&committed):-1;
    int result=-1;
    if(found==1 && (rc!=R2_CI_BIND_COMMITTED || committed==episode)) {
        if(!r2_ci_job_transition_using_tx(db,r2_ci_single_file_owned_prefix_queue,&cut,
                job,R2_CI_JOB_ACKED,committed,NULL,owner) &&
            r2_ci_receipt_tx(db,&job->input,&confirmed)==1 && confirmed==committed) result=0;
    } else if(found==0 && rc==R2_CI_BIND_DEFER) {
        if(!r2_ci_job_transition_using_tx(db,r2_ci_single_file_owned_prefix_queue,&cut,
                job,R2_CI_JOB_DEFERRED,0,NULL,owner)) result=1;
    } else if(found==0 && rc==R2_CI_BIND_SUPERSEDED) {
        R2CIRevision latest={0};
        int valid=!replacement.revision ||
            (r2_ci_revision_read_tx(db,&replacement.key,&latest)==1 &&
             r2_ci_revision_matches(&latest,&replacement) && latest.observation>=replacement.observation);
        if(valid && !r2_ci_job_transition_using_tx(db,r2_ci_single_file_owned_prefix_queue,&cut,
                job,R2_CI_JOB_SUPERSEDED,0,replacement.revision?&replacement:NULL,owner)) result=2;
    }
    return r2_ci_single_file_finish_write(db,expected,result>=0)?-1:result;
}

/* Release a completed local attempt only if it has no committed
 * destination receipt and still carries this serialized test owner.
 * A prior owner's abandoned attempt is never automatically reclaimed. */
static inline int r2_ci_single_file_release_uncommitted(sqlite3 *db,
    const R2CISingleFileExpected *expected,const R2CIJob *job,const R2EvidenceGeneration *owner)
{
    R2CISingleOwnedPrefix cut={0};
    if(!job || !r2_evidence_generation_valid(owner) ||
        r2_ci_single_file_begin_prefix(db,expected,&cut)) return -1;
    R2CISingleClaimBinding binding={expected,job,owner};
    R2CIJob current={0};int64_t episode=0;
    int found=r2_ci_job_read_using_tx(db,job->id,r2_ci_single_file_owned_prefix_queue,&cut,&current);
    int n=-1;
    if(found==1 && r2_ci_job_same_claim(job,&current)) {
        int owned=r2_ci_job_owner_tx(db,current.id,current.attempt,owner,0);
        if(!owned) n=0;
        else if(owned==1 && r2_ci_single_file_claim_bound_using(db,&binding,r2_ci_single_file_owned_prefix_queue,&cut)) {
            int receipt=r2_ci_receipt_tx(db,&job->input,&episode);
            if(receipt==1) n=0;
            else if(receipt==0 && !r2_ci_job_transition_using_tx(db,
                r2_ci_single_file_owned_prefix_queue,&cut,job,R2_CI_JOB_DEFERRED,0,NULL,owner)) n=1;
        }
    } else if(found>=0) n=0;
    return r2_ci_single_file_finish_write(db,expected,n>=0)?-1:n;
}
#endif
