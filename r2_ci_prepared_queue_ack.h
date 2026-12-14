#ifndef R2_CI_PREPARED_QUEUE_ACK_H
#define R2_CI_PREPARED_QUEUE_ACK_H
#include "r2_ci_prepared_evidence.h"

/* Formation queue transaction ownership. The semantic callback must use
 * the actual formation receipt/offer identity contract; this helper does
 * not infer a decision from a projection receipt or fabricate an offer.
 * Source writer -> knowledge read -> queue writer, released in reverse.
 * Callback returns 1 verified disposition, 0 no receipt/no mutation,
 * -1 rejected. All connections exclusively owned, no native/model I/O. */
typedef int (*R2CIPreparedFormationAck)(sqlite3 *queue,sqlite3 *knowledge,void *context);
typedef enum {
    R2_CI_PREPARED_ACK_CLEANUP_FAILED=-2,
    R2_CI_PREPARED_ACK_FAILED=-1,
    R2_CI_PREPARED_ACK_NO_RECEIPT=0,
    R2_CI_PREPARED_ACK_COMMITTED=1,
    R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED=2
} R2CIPreparedAckResult;
typedef struct {int denied,queue;} R2CIPreparedAckGuard;
static inline int r2_ci_prepared_ack_authorize(void *context,int action,
    const char *first,const char *second,const char *schema,const char *program)
{
    R2CIPreparedAckGuard *g=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE ||
        (action==SQLITE_PRAGMA && r2_ci_prepared_identity_pragma(first,second))) return SQLITE_OK;
    /* Only the direct formation disposition update may write. The
       knowledge receipt must be observed, never manufactured by ACK. */
    if(g->queue && action==SQLITE_UPDATE && first && second && schema && !program && !strcmp(schema,"main") &&
        !sqlite3_stricmp(first,"ci_formation_offer") &&
        (!sqlite3_stricmp(second,"state") || !sqlite3_stricmp(second,"candidate"))) return SQLITE_OK;
    g->denied=1;return SQLITE_DENY;
}
static inline int r2_ci_prepared_queue_bound_tx(sqlite3 *queue,const R2CIPreparedManifest *m)
{return !r2_ci_prepared_aux_tx(queue,m,NULL,1);}
/* The callback may stage a disposition, but only the owner can commit.
 * Revalidate both cut and queue lineage before committing the queue.
 * A zero callback result must not leave any writes. An already verified
 * disposition is success even when the queue update is a no-op. Only the
 * semantic callback can authorize a terminal non-receipt disposition. */
static inline R2CIPreparedAckResult r2_ci_prepared_formation_disposition_current(sqlite3 *source,sqlite3 *knowledge,sqlite3 *queue,
    const R2CIPreparedManifest *m,R2CIPreparedFormationAck ack,void *context)
{
    if(!m || !ack || !r2_ci_prepared_delivery_connections(source,knowledge) || !queue || queue==source || queue==knowledge ||
        !sqlite3_get_autocommit(queue) || sqlite3_next_stmt(queue,NULL) ||
        sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_ACK_FAILED;
    R2CIPreparedCursor before={0},after={0};R2CIPreparedAckGuard kg={0},qg={.queue=1};
    int ki=0,qi=0,committed=0,cleanup=0;
    R2CIPreparedAckResult status=R2_CI_PREPARED_ACK_FAILED;
    if(sqlite3_exec(knowledge,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_current_tx(source,knowledge,m,&before) || sqlite3_exec(queue,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK ||
        !r2_ci_prepared_queue_bound_tx(queue,m)) goto done;
    if(sqlite3_set_authorizer(knowledge,r2_ci_prepared_ack_authorize,&kg)!=SQLITE_OK) goto done;
    ki=1;
    if(sqlite3_set_authorizer(queue,r2_ci_prepared_ack_authorize,&qg)!=SQLITE_OK) goto done;
    qi=1;
    sqlite3_int64 changes=sqlite3_total_changes64(queue);
    int rc=ack(queue,knowledge,context);
    if(sqlite3_set_authorizer(queue,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    qi=0;
    if(sqlite3_set_authorizer(knowledge,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    ki=0;
    if(rc<0 || rc>1 || kg.denied || qg.denied || sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(knowledge,NULL) ||
        sqlite3_next_stmt(queue,NULL) || sqlite3_txn_state(knowledge,"main")!=SQLITE_TXN_READ ||
        sqlite3_txn_state(queue,"main")!=SQLITE_TXN_WRITE || r2_ci_prepared_current_tx(source,knowledge,m,&after) ||
        !r2_ci_prepared_cursor_equal(&before,&after) || !r2_ci_prepared_queue_bound_tx(queue,m) || !r2_ci_prepared_fk_clean(queue)) goto done;
    if(!rc) {
        if(sqlite3_total_changes64(queue)==changes) status=R2_CI_PREPARED_ACK_NO_RECEIPT;
        goto done;
    }
    if(sqlite3_exec(queue,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(queue)) {
        committed=1;status=R2_CI_PREPARED_ACK_COMMITTED;
    }
done:
    if(qi && sqlite3_set_authorizer(queue,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(ki && sqlite3_set_authorizer(knowledge,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(queue)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(knowledge)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(cleanup) status=committed?R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_ACK_CLEANUP_FAILED;
    return status;
}
/* The existing receipt-only entry point retains its contract. */
static inline R2CIPreparedAckResult r2_ci_prepared_formation_ack_current(sqlite3 *source,sqlite3 *knowledge,sqlite3 *queue,
    const R2CIPreparedManifest *m,R2CIPreparedFormationAck ack,void *context)
{return r2_ci_prepared_formation_disposition_current(source,knowledge,queue,m,ack,context);}
#endif
