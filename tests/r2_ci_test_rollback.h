#ifndef R2_CI_TEST_ROLLBACK_H
#define R2_CI_TEST_ROLLBACK_H
#include <sqlite3.h>

/* Actual SQLite transaction release failure, armed only after opening
 * the disposable fixture. Fail a particular rollback, not a commit or
 * an unrelated read. Clear the injection and release the retained
 * transaction before allowing any subsequent fixture operation. */
typedef struct {unsigned target,seen,denied;} R2CITestRollbackFault;
static inline int r2_ci_test_rollback_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    (void)second;(void)schema;(void)program;
    R2CITestRollbackFault *f=context;
    if(action==SQLITE_TRANSACTION && first && !sqlite3_stricmp(first,"ROLLBACK") &&
        ++f->seen==f->target) {f->denied++;return SQLITE_DENY;}
    return SQLITE_OK;
}
static inline int r2_ci_test_rollback_install(sqlite3 *db,R2CITestRollbackFault *f,unsigned target)
{
    if(!db || !f || !target || !sqlite3_get_autocommit(db) || sqlite3_next_stmt(db,NULL)) return -1;
    *f=(R2CITestRollbackFault){.target=target};
    return sqlite3_set_authorizer(db,r2_ci_test_rollback_authorize,f)==SQLITE_OK?0:-1;
}
static inline int r2_ci_test_rollback_release(sqlite3 *db,const R2CITestRollbackFault *f)
{
    int retained=!sqlite3_get_autocommit(db);
    if(sqlite3_set_authorizer(db,NULL,NULL)!=SQLITE_OK) return -1;
    if(retained && sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    return retained && f->denied==1 && f->seen==f->target &&
        sqlite3_get_autocommit(db) && !sqlite3_next_stmt(db,NULL)?0:-1;
}
#endif
