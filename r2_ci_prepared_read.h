#ifndef R2_CI_PREPARED_READ_H
#define R2_CI_PREPARED_READ_H
#include "r2_ci_prepared_delivery.h"

/* Current-cut readers own a source writer reservation and a knowledge
 * read snapshot. The trusted callback may read only that snapshot; no
 * native/model I/O or retained statements. Return 0 success, 1 semantic
 * retry/absence, -1 failure, -2 cleanup failure. */
typedef int (*R2CIPreparedKnowledgeRead)(sqlite3 *,void *);
static inline int r2_ci_prepared_read_current_proof(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedKnowledgeRead read,void *context)
{
    if(!m || !read || !r2_ci_prepared_delivery_connections(source,knowledge)) {
        r2_ci_prepared_cut_proof_clear(proof);return -1;
    }
    int reserved=sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reserved!=SQLITE_OK) {
        if(!r2_ci_prepared_reservation_blocked(source,knowledge,reserved)) r2_ci_prepared_cut_proof_clear(proof);
        return -1;
    }
    R2CIPreparedCursor before={0};R2CIPreparedReadGuard guard={0};
    int source_guard=0,knowledge_guard=0,cleanup=0,status=-1;
    if(sqlite3_exec(knowledge,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_current_proof_tx(source,knowledge,m,proof,&before) ||
        sqlite3_set_authorizer(source,r2_ci_prepared_read_authorize,&guard)!=SQLITE_OK) goto done;
    source_guard=1;
    if(sqlite3_set_authorizer(knowledge,r2_ci_prepared_read_authorize,&guard)!=SQLITE_OK) goto done;
    knowledge_guard=1;
    sqlite3_int64 source_changes=sqlite3_total_changes64(source);
    sqlite3_int64 knowledge_changes=sqlite3_total_changes64(knowledge);
    int rc=read(knowledge,context);
    /* The full proof belongs to these same owned snapshots. The guards
       prevent callbacks from replacing the transactions or writing either
       role; an unchanged cut needs no second history and row scan. */
    if(rc<0 || rc>1 || guard.denied || sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(knowledge,NULL) ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE ||
        sqlite3_txn_state(knowledge,"main")!=SQLITE_TXN_READ ||
        sqlite3_total_changes64(source)!=source_changes ||
        sqlite3_total_changes64(knowledge)!=knowledge_changes) goto done;
    status=rc;
done:
    if(knowledge_guard && sqlite3_set_authorizer(knowledge,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(source_guard && sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(knowledge)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(cleanup || status<0) r2_ci_prepared_cut_proof_clear(proof);
    return cleanup?-2:status;
}
static inline int r2_ci_prepared_read_current(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,R2CIPreparedKnowledgeRead read,void *context)
{return r2_ci_prepared_read_current_proof(source,knowledge,m,NULL,read,context);}
#endif
