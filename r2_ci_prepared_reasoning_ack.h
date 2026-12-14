#ifndef R2_CI_PREPARED_REASONING_ACK_H
#define R2_CI_PREPARED_REASONING_ACK_H
#include "r2_ci_prepared_aux_binding.h"
#include "r2_ci_prepared_queue_ack.h"

/* Shared ownership boundary for classification and knowledge-intent
 * acknowledgments. Semantic callbacks must validate the actual original
 * workspace receipt and committed knowledge result (or a justified
 * terminal non-result). This helper does not infer either outcome. */
typedef enum {R2_CI_PREPARED_REASON_ACK_CLASSIFICATION=1,R2_CI_PREPARED_REASON_ACK_KNOWLEDGE,R2_CI_PREPARED_REASON_ACK_EXTENDED} R2CIPreparedReasonAckKind;
typedef int (*R2CIPreparedReasonAck)(sqlite3 *work,sqlite3 *knowledge,void *context);
typedef struct {int denied;R2CIPreparedReasonAckKind kind;} R2CIPreparedReasonAckGuard;
static inline int r2_ci_prepared_reason_ack_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedReasonAckGuard *g=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE ||
        (action==SQLITE_PRAGMA && r2_ci_prepared_identity_pragma(first,second))) return SQLITE_OK;
    if(action==SQLITE_UPDATE && first && second && schema && !program && !strcmp(schema,"main") &&
        ((g->kind==R2_CI_PREPARED_REASON_ACK_CLASSIFICATION && !sqlite3_stricmp(first,"ci_concept_reasoning") && !sqlite3_stricmp(second,"status")) ||
         (g->kind==R2_CI_PREPARED_REASON_ACK_KNOWLEDGE && !sqlite3_stricmp(first,"ci_concept_knowledge_intent") && !sqlite3_stricmp(second,"state")) ||
         (g->kind==R2_CI_PREPARED_REASON_ACK_EXTENDED && !sqlite3_stricmp(first,"ci_extended_decision_v1") && !sqlite3_stricmp(second,"state")))) return SQLITE_OK;
    g->denied=1;return SQLITE_DENY;
}
/* Source writer reservation -> knowledge read snapshot -> workspace
 * writer. The callback is trusted, synchronous, and performs no native
 * or model I/O. Return 1 verified disposition, 0 no result/no mutation,
 * -1 error. Only a single disposition row may be changed. An already
 * applied exact receipt may require no update. A zero callback result
 * never commits. The independent workspace delivery cursor is immutable. */
static inline R2CIPreparedAckResult r2_ci_prepared_reasoning_ack_current(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedReasonAckKind kind,R2CIPreparedReasonAck ack,void *context)
{
    if(!quota || !ack || (kind!=R2_CI_PREPARED_REASON_ACK_CLASSIFICATION && kind!=R2_CI_PREPARED_REASON_ACK_KNOWLEDGE && kind!=R2_CI_PREPARED_REASON_ACK_EXTENDED) ||
        !r2_ci_prepared_aux_connections(p) || sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_ACK_FAILED;
    sqlite3 *source=p->episodic,*knowledge=p->knowledge,*work=p->work;const R2CIPreparedManifest *m=&p->manifest;
    R2CIPreparedCursor before={0},after={0};R2CIPreparedAuxBinding binding={0},verified={0};
    R2CIPreparedAckGuard kg={0};R2CIPreparedReasonAckGuard wg={.kind=kind};
    int ki=0,wi=0,committed=0,cleanup=0;R2CIPreparedAckResult status=R2_CI_PREPARED_ACK_FAILED;
    if(r2_ci_prepared_aux_source_tx(source,m) || sqlite3_exec(knowledge,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_current_tx(source,knowledge,m,&before) || sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_workspace_binding_tx(work,source,m,quota,&binding)) goto done;
    if(sqlite3_set_authorizer(knowledge,r2_ci_prepared_ack_authorize,&kg)!=SQLITE_OK) goto done;
    ki=1;
    if(sqlite3_set_authorizer(work,r2_ci_prepared_reason_ack_authorize,&wg)!=SQLITE_OK) goto done;
    wi=1;
    sqlite3_int64 changes=sqlite3_total_changes64(work);
    int rc=ack(work,knowledge,context);
    if(sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    wi=0;
    if(sqlite3_set_authorizer(knowledge,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    ki=0;
    sqlite3_int64 modified=sqlite3_total_changes64(work);
    if(rc<0 || rc>1 || kg.denied || wg.denied || modified<changes || modified-changes>1 ||
        sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(knowledge,NULL) || sqlite3_next_stmt(work,NULL) ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE || sqlite3_txn_state(knowledge,"main")!=SQLITE_TXN_READ ||
        sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE || r2_ci_prepared_current_tx(source,knowledge,m,&after) ||
        !r2_ci_prepared_cursor_equal(&before,&after) || r2_ci_prepared_workspace_binding_tx(work,source,m,quota,&verified) ||
        !r2_ci_delivery_equal(&binding.delivery,&verified.delivery)) goto done;
    if(!rc) {if(modified==changes) status=R2_CI_PREPARED_ACK_NO_RECEIPT;goto done;}
    if(sqlite3_exec(work,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(work)) {
        committed=1;status=R2_CI_PREPARED_ACK_COMMITTED;
    }
done:
    if(wi && sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(ki && sqlite3_set_authorizer(knowledge,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(work)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(knowledge)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(cleanup) status=committed?R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_ACK_CLEANUP_FAILED;
    return status;
}
#endif
