#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_runtime.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
int main(void)
{
    sqlite3 *work=NULL,*queue=NULL,*idx=NULL,*legacy=NULL,*wrong=NULL;
    char path[]="/tmp/r2-ci-runtime-index-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && !close(fd));
    assert(!sqlite3_open(":memory:",&work) && !sqlite3_open(":memory:",&queue) && !sqlite3_open(path,&idx) &&
        !sqlite3_open(":memory:",&legacy) && !sqlite3_open(":memory:",&wrong));
    sql(legacy,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory TEXT);INSERT INTO memories VALUES(1,'old record');");
    size_t quota[5]={2,2,2,2,2},changed[5]={1,1,1,1,1};
    R2CIRecurrent r={0};assert(r2_ci_runtime_prepare(&r,work,work,idx,quota)==R2_CI_PREPARE_ARGUMENT && !r.next);
    assert(r2_ci_runtime_prepare(&r,work,legacy,idx,quota)==R2_CI_PREPARE_PREFLIGHT && !r.next);
    assert(!scalar(work,"PRAGMA application_id;") && !scalar(idx,"PRAGMA application_id;") && scalar(legacy,"SELECT count(*) FROM memories;")==1);
    sql(queue,"BEGIN;");
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quota)==R2_CI_PREPARE_PREFLIGHT && !sqlite3_get_autocommit(queue));
    sql(queue,"ROLLBACK;");
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quota)==R2_CI_PREPARE_OK && r.next==R2_CI_RECURRENT_MAINTENANCE);
    R2CICoordinator binding=r.maintenance;int64_t changes=scalar(idx,"SELECT count(*) FROM ci_change;");
    R2CIThread t={0};assert(!r2_ci_thread_prepare(work,idx,&t));
    strcpy(t.note,"unfinished task");assert(!r2_ci_thread_save(work,idx,&t,NULL,NULL));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,changed)==R2_CI_PREPARE_PREFLIGHT && !r.next);
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quota)==R2_CI_PREPARE_OK && r2_ci_coordinator_same(&binding,&r.maintenance));
    assert(scalar(idx,"SELECT count(*) FROM ci_change;")==changes);
    R2CIThread saved={0};assert(r2_ci_thread_load(work,t.id,&saved)==1 && r2_ci_thread_equal(&t,&saved));
    assert(!sqlite3_close(idx) && !sqlite3_open(path,&idx));
    sql(idx,"PRAGMA foreign_keys=OFF;");
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quota)==R2_CI_PREPARE_OK && r2_ci_coordinator_same(&binding,&r.maintenance));
    assert(scalar(idx,"PRAGMA foreign_keys;")==1);
    assert(r2_ci_runtime_prepare(&r,work,queue,wrong,quota)==R2_CI_PREPARE_PREFLIGHT && !r.next);
    assert(!scalar(wrong,"PRAGMA application_id;"));
    assert(!r2_ci_init(wrong) && !r2_ci_revision_init(wrong) && !r2_ci_registry_init(wrong) && !r2_ci_consolidation_init(wrong) && !r2_ci_delivery_init(wrong));
    assert(r2_ci_runtime_prepare(&r,work,queue,wrong,quota)==R2_CI_PREPARE_PREFLIGHT && !r.next);
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quota)==R2_CI_PREPARE_OK && r2_ci_coordinator_same(&binding,&r.maintenance));
    assert(!sqlite3_close(wrong) && !sqlite3_close(legacy) && !sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !unlink(path));
    puts("Cognitive runtime preparation fixture passed.");return 0;
}
