#ifndef R2_CI_PREPARED_CONSOLIDATION_ACK_H
#define R2_CI_PREPARED_CONSOLIDATION_ACK_H
#include "r2_ci_prepared_aux_binding.h"
#include "r2_ci_prepared_queue_ack.h"

/* Historical episode completion is independent of knowledge projection
 * completion. The authoritative receipt and its canonical episode remain
 * in the episodic role. Hold its writer reservation through queue commit;
 * never repeat native/model work solely because acknowledgment failed. */
typedef struct {int denied;} R2CIPreparedJobAckGuard;
static inline int r2_ci_prepared_job_ack_authorize(void *context,int action,
    const char *first,const char *second,const char *schema,const char *program)
{
    R2CIPreparedJobAckGuard *g=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE ||
        (action==SQLITE_PRAGMA && r2_ci_prepared_identity_pragma(first,second))) return SQLITE_OK;
    if(action==SQLITE_UPDATE && first && second && schema && !program && !strcmp(schema,"main") &&
        !sqlite3_stricmp(first,"ci_job") && (!sqlite3_stricmp(second,"state") || !sqlite3_stricmp(second,"episode"))) return SQLITE_OK;
    g->denied=1;return SQLITE_DENY;
}
/* Use the existing exact claim comparison even for a verified ACK replay.
 * Do not change the actual state in storage or ignore the attempt fence. */
static inline int r2_ci_prepared_job_ack_identity(const R2CIJob *expected,const R2CIJob *actual)
{
    if(actual->state!=R2_CI_JOB_CLAIMED && actual->state!=R2_CI_JOB_ACKED) return 0;
    R2CIJob comparison=*actual;comparison.state=R2_CI_JOB_CLAIMED;
    return r2_ci_job_same_claim(expected,&comparison);
}
/* An exact committed receipt authorizes ACK of the original attempt, even
 * if a different process owned that attempt before restart. An absent
 * receipt authorizes no mutation (in particular no implicit defer/reclaim).
 * The serialized scheduler owns queue consumption; foreground admission
 * may append only. No knowledge/workspace writes or new claim owner. */
static inline R2CIPreparedAckResult r2_ci_prepared_consolidation_ack(R2CIPreparedConnections *p,
    const R2CIJob *expected,int64_t *out)
{
    if(!out) return R2_CI_PREPARED_ACK_FAILED;
    *out=0;
    if(!expected || expected->id<=0 || expected->attempt<=0 || expected->episode || expected->state!=R2_CI_JOB_CLAIMED ||
        !r2_ci_job_input_valid(&expected->input) || !r2_ci_prepared_aux_connections(p) ||
        memcmp(expected->queue.bytes,p->manifest.token[R2_CI_PREPARED_QUEUE_TOKEN],16) ||
        memcmp(expected->target.bytes,p->manifest.token[R2_CI_PREPARED_TARGET_TOKEN],16) ||
        sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_ACK_FAILED;
    sqlite3 *source=p->episodic,*queue=p->queue;R2CIJob actual={0},saved={0};int64_t episode=0,verified=0;
    R2CIPreparedJobAckGuard guard={0};int installed=0,committed=0,cleanup=0,queue_attempted=0,source_unchanged=0;
    R2CIPreparedAuxIntegrityProof next={0};
    R2CIPreparedAckResult status=R2_CI_PREPARED_ACK_FAILED;
    if(r2_ci_prepared_source_integrity_tx(p)) goto done;
    R2CIPreparedPinnedSource pinned={source,sqlite3_total_changes64(source)};
    queue_attempted=1;
    int reservation=sqlite3_exec(queue,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reservation!=SQLITE_OK) {
        if(r2_ci_prepared_queue_reservation_blocked(queue,reservation)) {
            queue_attempted=0;
            source_unchanged=r2_ci_prepared_source_integrity_unchanged_tx(p);
        }
        goto done;
    }
    if(r2_ci_prepared_queue_write_begin_tx(p) ||
        r2_ci_job_read_using_tx(queue,expected->id,r2_ci_queue_legacy_identity,NULL,&actual)!=1 ||
        !r2_ci_prepared_job_ack_identity(expected,&actual)) goto done;
    int found=r2_ci_receipt_tx(source,&actual.input,&episode);
    if(found<0 || (actual.state==R2_CI_JOB_ACKED && (found!=1 || actual.episode!=episode))) goto done;
    if(!found) {next=p->queue_integrity;status=R2_CI_PREPARED_ACK_NO_RECEIPT;goto done;}
    if(actual.state==R2_CI_JOB_CLAIMED) {
        if(sqlite3_set_authorizer(queue,r2_ci_prepared_job_ack_authorize,&guard)!=SQLITE_OK) goto done;
        installed=1;
        int rc=r2_ci_job_transition_using_tx(queue,r2_ci_queue_legacy_identity,NULL,expected,R2_CI_JOB_ACKED,episode,NULL,NULL);
        if(sqlite3_set_authorizer(queue,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
        installed=0;
        if(rc || guard.denied) goto done;
    }
    if(sqlite3_next_stmt(queue,NULL) || sqlite3_next_stmt(source,NULL) || sqlite3_txn_state(queue,"main")!=SQLITE_TXN_WRITE ||
        r2_ci_prepared_queue_write_end_tx(p,&next) || !r2_ci_prepared_pinned_source_bound(source,&pinned) ||
        r2_ci_receipt_tx(source,&actual.input,&verified)!=1 || verified!=episode ||
        r2_ci_job_read_using_tx(queue,expected->id,r2_ci_queue_legacy_identity,NULL,&saved)!=1 ||
        !r2_ci_prepared_job_ack_identity(expected,&saved) || saved.state!=R2_CI_JOB_ACKED || saved.episode!=episode) goto done;
    if(sqlite3_exec(queue,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(queue)) {
        committed=1;status=R2_CI_PREPARED_ACK_COMMITTED;
    }
done:
    if(installed && sqlite3_set_authorizer(queue,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(queue)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(cleanup) status=committed?R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_ACK_CLEANUP_FAILED;
    if(queue_attempted || cleanup)
        r2_ci_prepared_queue_write_finish(p,&next,committed || status==R2_CI_PREPARED_ACK_NO_RECEIPT,cleanup);
    if(cleanup || (status<0 && !source_unchanged)) p->source_integrity=(R2CIPreparedAuxIntegrityProof){0};
    if(status==R2_CI_PREPARED_ACK_COMMITTED) *out=episode;
    return status;
}
#endif
