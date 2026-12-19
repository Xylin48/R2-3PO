#ifndef R2_CI_PREPARED_READ_H
#define R2_CI_PREPARED_READ_H
#include "r2_ci_prepared_delivery.h"

/* Current-cut readers own a source writer reservation and a knowledge
 * read snapshot. The trusted callback may read only that snapshot; no
 * native/model I/O or retained statements. Return 0 success, 1 semantic
 * retry/absence, -1 failure, -2 cleanup failure. */
typedef int (*R2CIPreparedKnowledgeRead)(sqlite3 *,void *);
typedef struct {int denied;} R2CIPreparedReadGuard;
static inline int r2_ci_prepared_read_authorize(void *context,int action,
    const char *first,const char *second,const char *schema,const char *program)
{
    (void)schema;(void)program;
    R2CIPreparedReadGuard *g=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE ||
        (action==SQLITE_PRAGMA && (r2_ci_prepared_identity_pragma(first,second) ||
          (first && !second && !sqlite3_stricmp(first,"schema_version"))))) return SQLITE_OK;
    g->denied=1;return SQLITE_DENY;
}
static inline int r2_ci_prepared_read_current(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,R2CIPreparedKnowledgeRead read,void *context)
{
    if(!m || !read || !r2_ci_prepared_delivery_connections(source,knowledge) ||
        sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIPreparedCursor before={0};R2CIPreparedReadGuard guard={0};
    int source_guard=0,knowledge_guard=0,cleanup=0,status=-1;
    if(sqlite3_exec(knowledge,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_current_tx(source,knowledge,m,&before) ||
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
    return cleanup?-2:status;
}
#endif
