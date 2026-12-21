#ifndef R2_CI_PREPARED_CONSOLIDATION_LANE_H
#define R2_CI_PREPARED_CONSOLIDATION_LANE_H
#include "r2_ci_prepared_consolidation.h"
#include "r2_ci_coordinator.h"

/* The existing serialized native-directory owner supplies its claim token.
 * This disposable lane cursor never recovers another worker's attempt by
 * elapsed time. Selection is identity-only, so malformed jobs cannot pin
 * later jobs. No foreground admission or host routing is installed here. */
typedef struct {
    int64_t selected,episode;
    R2CIJobState selected_state;
    int claimed,released;
    R2CIPreparedConsolidationStatus processed;
    R2CIPreparedDeliveryResult delivery;
} R2CIPreparedConsolidationReport;
typedef enum {
    R2_CI_PREPARED_JOB_ERROR=-1,R2_CI_PREPARED_JOB_IDLE=0,R2_CI_PREPARED_JOB_PROGRESS,
    R2_CI_PREPARED_JOB_YIELDED,R2_CI_PREPARED_JOB_RECOVERY_REQUIRED
} R2CIPreparedJobStatus;
static inline int r2_ci_prepared_job_coordinator(const R2CIPreparedConnections *p,const R2CICoordinator *c)
{
    return p && c && r2_evidence_generation_valid(&c->claim_owner) &&
        (c->retry_deferred==0 || c->retry_deferred==1) && (c->replay_first==0 || c->replay_first==1) &&
        c->deferred_wait<R2_CI_DEFERRED_INTERVAL &&
        !memcmp(c->workspace.bytes,p->manifest.token[R2_CI_PREPARED_WORK_TOKEN],16) &&
        !memcmp(c->queue.bytes,p->manifest.token[R2_CI_PREPARED_QUEUE_TOKEN],16) &&
        !memcmp(c->target.bytes,p->manifest.token[R2_CI_PREPARED_TARGET_TOKEN],16) &&
        !memcmp(c->journal.bytes,p->manifest.token[R2_CI_PREPARED_JOURNAL_TOKEN],16);
}
static inline int r2_ci_prepared_job_select(R2CIPreparedConnections *p,R2CICoordinator *c,
    int64_t *out,R2CIJobState *state)
{
    if(!out || !state) return -1;
    *out=0;*state=0;
    if(!r2_ci_prepared_aux_connections(p) || !r2_ci_prepared_job_coordinator(p,c) ||
        sqlite3_exec(p->queue,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CICoordinator next=*c;int64_t id=0;int selected=-1,replay=next.replay_first;
    R2CIJobState expected=R2_CI_JOB_PENDING;
    if(r2_ci_prepared_queue_binding_proof_tx(p->queue,&p->manifest,&p->queue_integrity)) goto done;
    selected=0;
    if(next.retry_deferred) {
        if(next.deferred_wait) next.deferred_wait--;
        else {
            next.deferred_wait=R2_CI_DEFERRED_INTERVAL-1;
            selected=r2_ci_coordinator_job_next_query(p->queue,R2_CI_JOB_DEFERRED,&next.deferred_after,&next.deferred_through,&id);
            if(selected>0) {expected=R2_CI_JOB_DEFERRED;replay=0;}
        }
    }
    if(!selected) next.replay_first=!replay;
    for(int visit=0;!selected && visit<2;visit++) {
        expected=replay?R2_CI_JOB_CLAIMED:R2_CI_JOB_PENDING;
        selected=r2_ci_coordinator_job_next_query(p->queue,expected,
            replay?&next.claimed_after:&next.pending_after,replay?&next.claimed_through:&next.pending_through,&id);
        if(selected) break;
        replay=!replay;
    }
done:
    if(r2_ci_prepared_rollback_owned(p->queue)) {p->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};return -2;}
    if(selected<0) return -1;
    *c=next;*out=id;if(selected) *state=expected;return selected;
}
static inline int r2_ci_prepared_job_claim_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedJobAckGuard *g=context;
    if(first && schema && !program && !strcmp(schema,"main")) {
        if(action==SQLITE_UPDATE && second && !sqlite3_stricmp(first,"ci_job") &&
            (!sqlite3_stricmp(second,"state") || !sqlite3_stricmp(second,"attempt"))) return SQLITE_OK;
        if(!sqlite3_stricmp(first,"ci_job_claim_owner") && (action==SQLITE_INSERT ||
            (action==SQLITE_UPDATE && second && (!sqlite3_stricmp(second,"attempt") || !sqlite3_stricmp(second,"owner"))))) return SQLITE_OK;
    }
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE ||
        (action==SQLITE_PRAGMA && r2_ci_prepared_identity_pragma(first,second))) return SQLITE_OK;
    g->denied=1;return SQLITE_DENY;
}
static inline R2CIPreparedAckResult r2_ci_prepared_job_claim(R2CIPreparedConnections *p,const R2CICoordinator *c,
    int64_t id,R2CIJobState expected,R2CIJob *out)
{
    if(!out) return R2_CI_PREPARED_ACK_FAILED;
    *out=(R2CIJob){0};R2CIJob job={0};R2CIPreparedJobAckGuard guard={0};
    int installed=0,committed=0,cleanup=0,selection_changed=0,unchanged=0;
    R2CIPreparedAuxIntegrityProof next={0};
    R2CIPreparedAckResult status=R2_CI_PREPARED_ACK_FAILED;
    if(id<=0 || (expected!=R2_CI_JOB_PENDING && expected!=R2_CI_JOB_DEFERRED) ||
        !r2_ci_prepared_aux_connections(p) || !r2_ci_prepared_job_coordinator(p,c) ||
        sqlite3_exec(p->queue,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return status;
    sqlite3 *q=p->queue;
    if(r2_ci_prepared_queue_write_begin_tx(p) || sqlite3_set_authorizer(q,r2_ci_prepared_job_claim_authorize,&guard)!=SQLITE_OK) goto done;
    installed=1;
    int rc=r2_ci_job_claim_checked_using_tx(q,r2_ci_queue_legacy_identity,NULL,id,&c->queue,&c->target,
        expected,&c->claim_owner,&job,&selection_changed);
    if(sqlite3_set_authorizer(q,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    installed=0;
    if(selection_changed && rc && !guard.denied && !sqlite3_next_stmt(q,NULL) &&
        sqlite3_txn_state(q,"main")==SQLITE_TXN_WRITE && p->queue_integrity.valid) {
        R2CIPreparedCutVersion observed={0};
        if(!r2_ci_prepared_cut_version_tx(q,&observed) &&
            r2_ci_prepared_cut_version_equal(&p->queue_integrity.version,&observed)) {
            next=p->queue_integrity;unchanged=1;
        }
    }
    if(rc || guard.denied || sqlite3_next_stmt(q,NULL) || r2_ci_prepared_queue_write_end_tx(p,&next) ||
        r2_ci_job_owner_tx(q,id,job.attempt,&c->claim_owner,0)!=1 ||
        sqlite3_exec(q,"COMMIT;",NULL,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(q)) goto done;
    committed=1;status=R2_CI_PREPARED_ACK_COMMITTED;
done:
    if(installed && sqlite3_set_authorizer(q,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(q)) cleanup=1;
    if(cleanup) status=committed?R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_ACK_CLEANUP_FAILED;
    r2_ci_prepared_queue_write_finish(p,&next,committed || unchanged,cleanup);
    if(status==R2_CI_PREPARED_ACK_COMMITTED) *out=job;
    return status;
}
/* Release only the same owner's exact attempt, while the source lock proves
 * no receipt exists. Other owners/unmarked claims remain claimed. A receipt
 * discovered here must be replayed through the independent ACK operation. */
static inline R2CIPreparedAckResult r2_ci_prepared_job_release(R2CIPreparedConnections *p,const R2CICoordinator *c,const R2CIJob *job)
{
    if(!job || !r2_ci_prepared_aux_connections(p) || !r2_ci_prepared_job_coordinator(p,c) ||
        sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_ACK_FAILED;
    sqlite3 *s=p->episodic,*q=p->queue;R2CIJob actual={0};int64_t receipt=0;
    R2CIPreparedJobAckGuard guard={0};int installed=0,committed=0,cleanup=0,queue_attempted=0,source_unchanged=0;
    R2CIPreparedAuxIntegrityProof next={0};
    R2CIPreparedAckResult status=R2_CI_PREPARED_ACK_FAILED;
    if(r2_ci_prepared_source_integrity_tx(p)) goto done;
    queue_attempted=1;
    int reservation=sqlite3_exec(q,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reservation!=SQLITE_OK) {
        if(r2_ci_prepared_queue_reservation_blocked(q,reservation)) {
            queue_attempted=0;
            source_unchanged=r2_ci_prepared_source_integrity_unchanged_tx(p);
        }
        goto done;
    }
    if(r2_ci_prepared_queue_write_begin_tx(p) ||
        r2_ci_job_read_using_tx(q,job->id,r2_ci_queue_legacy_identity,NULL,&actual)!=1 || !r2_ci_job_same_claim(job,&actual)) goto done;
    int found=r2_ci_receipt_tx(s,&actual.input,&receipt);
    int owner=r2_ci_job_owner_tx(q,job->id,job->attempt,&c->claim_owner,0);
    if(found<0 || owner<0) goto done;
    if(found || !owner) {next=p->queue_integrity;status=R2_CI_PREPARED_ACK_NO_RECEIPT;goto done;}
    if(sqlite3_set_authorizer(q,r2_ci_prepared_job_ack_authorize,&guard)!=SQLITE_OK) goto done;
    installed=1;
    int rc=r2_ci_job_transition_using_tx(q,r2_ci_queue_legacy_identity,NULL,job,R2_CI_JOB_DEFERRED,0,NULL,&c->claim_owner);
    if(sqlite3_set_authorizer(q,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    installed=0;
    if(rc || guard.denied || sqlite3_next_stmt(q,NULL) || r2_ci_prepared_queue_write_end_tx(p,&next) ||
        sqlite3_exec(q,"COMMIT;",NULL,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(q)) goto done;
    committed=1;status=R2_CI_PREPARED_ACK_COMMITTED;
done:
    if(installed && sqlite3_set_authorizer(q,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(q)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(s)) cleanup=1;
    if(cleanup) status=committed?R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_ACK_CLEANUP_FAILED;
    if(queue_attempted || cleanup)
        r2_ci_prepared_queue_write_finish(p,&next,committed || status==R2_CI_PREPARED_ACK_NO_RECEIPT,cleanup);
    if(cleanup || (status<0 && !source_unchanged)) p->source_integrity=(R2CIPreparedAuxIntegrityProof){0};
    return status;
}
/* One recovery unit or one job visit. Pending projection is drained before
 * new claims; historical ACK remains separately callable. A yielded visit
 * restores only disposable selection state. An already committed claim is
 * never undone by yield, or retried before exact receipt/owner review. */
static inline R2CIPreparedJobStatus r2_ci_prepared_consolidation_step(R2CIPreparedConnections *p,R2CICoordinator *c,
    const size_t quota[5],R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,R2CIPreparedConsolidationReport *out)
{
    if(!out) return R2_CI_PREPARED_JOB_ERROR;
    *out=(R2CIPreparedConsolidationReport){0};
    if(!read || !quota || !r2_ci_prepared_aux_connections(p) || !r2_ci_prepared_job_coordinator(p,c)) return R2_CI_PREPARED_JOB_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_JOB_YIELDED;
    R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_aux_binding(p,quota,&binding)) return r2_ci_prepared_aux_connections(p)?
        R2_CI_PREPARED_JOB_ERROR:R2_CI_PREPARED_JOB_RECOVERY_REQUIRED;
    R2CIPreparedOpenState state=r2_ci_prepared_connections_state(p);
    if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_aux_connections(p)?
        R2_CI_PREPARED_JOB_ERROR:R2_CI_PREPARED_JOB_RECOVERY_REQUIRED;
    if(state!=R2_CI_PREPARED_OPEN_CURRENT) {
        if(yield && yield(yield_context)) return R2_CI_PREPARED_JOB_YIELDED;
        R2CIPreparedGroup group={0};out->delivery=r2_ci_prepared_recover_one_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,&group);
        if(out->delivery==R2_CI_PREPARED_DELIVERY_COMMITTED_RELEASE_FAILED ||
            out->delivery==R2_CI_PREPARED_DELIVERY_CLEANUP_FAILED) return R2_CI_PREPARED_JOB_RECOVERY_REQUIRED;
        return out->delivery<0?R2_CI_PREPARED_JOB_ERROR:R2_CI_PREPARED_JOB_PROGRESS;
    }
    R2CICoordinator saved=*c;int64_t id=0;R2CIJobState selected=0;
    int n=r2_ci_prepared_job_select(p,c,&id,&selected);
    if(n==-2) return R2_CI_PREPARED_JOB_RECOVERY_REQUIRED;
    if(n<0) return r2_ci_prepared_aux_connections(p)?R2_CI_PREPARED_JOB_ERROR:R2_CI_PREPARED_JOB_RECOVERY_REQUIRED;
    if(yield && yield(yield_context)) {*c=saved;return R2_CI_PREPARED_JOB_YIELDED;}
    if(!n) return R2_CI_PREPARED_JOB_IDLE;
    out->selected=id;out->selected_state=selected;
    R2CIJob job={0};R2CIPreparedAckResult rc;int64_t receipt=0;
    if(selected==R2_CI_JOB_CLAIMED) {
        n=r2_ci_prepared_job_snapshot(p,id,&job,&receipt);
        if(n!=1 || job.state!=selected) {
            if(r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_JOB_ERROR;
            *c=saved;return R2_CI_PREPARED_JOB_RECOVERY_REQUIRED;
        }
        rc=r2_ci_prepared_consolidation_ack(p,&job,&out->episode);
        if(rc==R2_CI_PREPARED_ACK_COMMITTED) return R2_CI_PREPARED_JOB_PROGRESS;
        if(rc==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || rc==R2_CI_PREPARED_ACK_CLEANUP_FAILED) {
            *c=saved;return R2_CI_PREPARED_JOB_RECOVERY_REQUIRED;
        }
        if(rc!=R2_CI_PREPARED_ACK_NO_RECEIPT) return R2_CI_PREPARED_JOB_ERROR;
        rc=r2_ci_prepared_job_release(p,c,&job);
        if(rc==R2_CI_PREPARED_ACK_COMMITTED) {out->released=1;return R2_CI_PREPARED_JOB_PROGRESS;}
        if(rc==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || rc==R2_CI_PREPARED_ACK_CLEANUP_FAILED) {
            *c=saved;return R2_CI_PREPARED_JOB_RECOVERY_REQUIRED;
        }
        return rc==R2_CI_PREPARED_ACK_NO_RECEIPT?R2_CI_PREPARED_JOB_IDLE:R2_CI_PREPARED_JOB_ERROR;
    }
    rc=r2_ci_prepared_job_claim(p,c,id,selected,&job);
    if(rc==R2_CI_PREPARED_ACK_CLEANUP_FAILED) {*c=saved;return R2_CI_PREPARED_JOB_RECOVERY_REQUIRED;}
    if(rc==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED) return R2_CI_PREPARED_JOB_RECOVERY_REQUIRED;
    if(rc!=R2_CI_PREPARED_ACK_COMMITTED) return R2_CI_PREPARED_JOB_ERROR;
    out->claimed=1;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_JOB_YIELDED;
    out->processed=r2_ci_prepared_consolidation_process(p,&job,read,context,c->retry_deferred,&out->episode);
    /* A committed claim consumed its original selection and retry cadence.
       Recovery must revisit the durable claimed attempt, not repeat the
       deferred opportunity or pretend the claim was rolled back. */
    if(out->processed==R2_CI_PREPARED_CONSOLIDATE_RECOVERY_REQUIRED || !r2_ci_prepared_aux_connections(p))
        return R2_CI_PREPARED_JOB_RECOVERY_REQUIRED;
    if(out->processed==R2_CI_PREPARED_CONSOLIDATE_ERROR) {
        if(c->retry_deferred) {
            rc=r2_ci_prepared_job_release(p,c,&job);
            if(rc==R2_CI_PREPARED_ACK_COMMITTED) out->released=1;
            if(rc==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || rc==R2_CI_PREPARED_ACK_CLEANUP_FAILED)
                return R2_CI_PREPARED_JOB_RECOVERY_REQUIRED;
        }
        return R2_CI_PREPARED_JOB_ERROR;
    }
    return R2_CI_PREPARED_JOB_PROGRESS;
}
#endif
