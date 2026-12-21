#include <stdlib.h>
#include "r2_ci_prepared_write.h"
static int reject_commit(void *context) {(void)context;return 1;}
static int operate(sqlite3 *db,void *context)
{
    const char *mode=context;
    if(!strcmp(mode,"probe")) return 0;
    if(!strcmp(mode,"retry")) return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;
    if(!strcmp(mode,"retry-denied")) {
        (void)sqlite3_exec(db,"UPDATE ci_ref SET native_id=5;",NULL,NULL,NULL);
        return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;
    }
    if(sqlite3_exec(db,"INSERT INTO ci_test_outcome(ref) VALUES(1);",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    if(!strcmp(mode,"retry-after-write")) return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;
    if(!strcmp(mode,"callback-fail")) return -1;
    if(!strcmp(mode,"deny-mirror")) (void)sqlite3_exec(db,"UPDATE ci_ref SET native_id=5;",NULL,NULL,NULL);
    if(!strcmp(mode,"deny-receipt")) (void)sqlite3_exec(db,"DELETE FROM r2_ci_projection_group_receipt_v1;",NULL,NULL,NULL);
    if(!strcmp(mode,"deny-commit")) (void)sqlite3_exec(db,"COMMIT;",NULL,NULL,NULL);
    if(!strcmp(mode,"deny-ddl")) (void)sqlite3_exec(db,"CREATE TABLE bad(id);",NULL,NULL,NULL);
    if(!strcmp(mode,"deny-pragma")) (void)sqlite3_exec(db,"PRAGMA foreign_keys=OFF;",NULL,NULL,NULL);
    if(!strcmp(mode,"deny-savepoint")) (void)sqlite3_exec(db,"SAVEPOINT bad;",NULL,NULL,NULL);
    if(!strcmp(mode,"deny-trigger")) (void)sqlite3_exec(db,"INSERT INTO ci_test_protected(id) VALUES(1);",NULL,NULL,NULL);
    if(!strcmp(mode,"deny-role")) (void)sqlite3_exec(db,"DELETE FROM r2_ci_split_role_v1;",NULL,NULL,NULL);
    if(!strcmp(mode,"foreign-key")) return sqlite3_exec(db,"INSERT INTO ci_test_outcome(ref) VALUES(99);",NULL,NULL,NULL)!=SQLITE_OK;
    return 0;
}
static int trace_prefix(unsigned mask,void *context,void *statement,void *unused)
{
    (void)unused;
    const char *sql=mask==SQLITE_TRACE_STMT?sqlite3_sql(statement):NULL;
    if(sql && !strcmp(sql,"SELECT first,last,prior,digest FROM main.r2_ci_projection_group_receipt_v1 ORDER BY first;"))
        ++*(int*)context;
    return 0;
}

static int retry_fixture(sqlite3 *source,sqlite3 *target,const R2CIPreparedManifest *m)
{
    R2CIPreparedCutProof proof={0};
    if(r2_ci_prepared_write_current_proof(source,target,m,&proof,operate,"probe")!=R2_CI_PREPARED_WRITE_COMMITTED) return -1;
    int reusable=proof.valid,scans=0;
    /* Direct cold knowledge-write proof authenticates canonical rows,
       not the source's complete FK set. No-op retry must retain that
       limited proof without upgrading its FK witness. */
    int fk=proof.fk_checked;
    if(fk) return -1;
    if(sqlite3_trace_v2(target,SQLITE_TRACE_STMT,trace_prefix,&scans)!=SQLITE_OK) return -1;
    int ok=1;
    for(int i=0;i<2 && ok;i++)
        ok=r2_ci_prepared_write_current_proof(source,target,m,&proof,operate,"retry")==R2_CI_PREPARED_WRITE_FAILED &&
            sqlite3_get_autocommit(source) && sqlite3_get_autocommit(target) && (!reusable || (proof.valid && proof.fk_checked==fk && !scans));
    if(sqlite3_trace_v2(target,0,NULL,NULL)!=SQLITE_OK || !ok) return -1;
    if(r2_ci_prepared_write_current_proof(source,target,m,&proof,operate,"retry-denied")!=R2_CI_PREPARED_WRITE_FAILED ||
        proof.valid ||
        r2_ci_prepared_write_current_proof(source,target,m,&proof,operate,"probe")!=R2_CI_PREPARED_WRITE_COMMITTED ||
        r2_ci_prepared_write_current_proof(source,target,m,&proof,operate,"retry-after-write")!=R2_CI_PREPARED_WRITE_FAILED ||
        proof.valid ||
        r2_ci_prepared_write_current_proof(source,target,m,&proof,operate,"probe")!=R2_CI_PREPARED_WRITE_COMMITTED ||
        r2_ci_prepared_write_current_proof(source,target,m,&proof,operate,"callback-fail")!=R2_CI_PREPARED_WRITE_FAILED ||
        proof.valid || !sqlite3_get_autocommit(source) || !sqlite3_get_autocommit(target)) return -1;
    return 0;
}

int main(int argc,char **argv)
{
    if(argc!=5) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    sqlite3 *a=NULL,*b=NULL;
    if(sqlite3_open_v2(argv[2],&a,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[3],&b,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK) return 2;
    const char *settings="PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;";
    if(sqlite3_exec(a,settings,NULL,NULL,NULL)!=SQLITE_OK || sqlite3_exec(b,settings,NULL,NULL,NULL)!=SQLITE_OK) return 2;
    if(!strcmp(argv[4],"retry-fixture")) {
        int rc=retry_fixture(a,b,&m);
        if(sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK || rc) return 2;
        return 1;
    }
    if(!strcmp(argv[4],"commit-hook")) sqlite3_commit_hook(b,reject_commit,NULL);
    if(!strcmp(argv[4],"owned")) {
        if(sqlite3_exec(a,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
        if(r2_ci_prepared_write_current(a,b,&m,operate,argv[4])!=R2_CI_PREPARED_WRITE_FAILED || sqlite3_get_autocommit(a)) return 2;
        if(sqlite3_exec(a,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
        if(sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK) return 2;
        return 1;
    }
    R2CIPreparedWriteResult rc=r2_ci_prepared_write_current(a,b,&m,operate,argv[4]);
    if(!sqlite3_get_autocommit(a) || !sqlite3_get_autocommit(b) || sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK) return 2;
    return rc==R2_CI_PREPARED_WRITE_COMMITTED?0:rc==R2_CI_PREPARED_WRITE_FAILED?1:2;
}
