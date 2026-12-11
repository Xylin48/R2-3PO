#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_runtime.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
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
    /* Simulate an index written before extended publication existed. */
    sql(idx,"DROP TABLE ci_extended_result_v1;");
    assert(!scalar(idx,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_extended_result_v1';"));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,changed)==R2_CI_PREPARE_PREFLIGHT && !r.next);
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quota)==R2_CI_PREPARE_OK && r2_ci_coordinator_same(&binding,&r.maintenance));
    assert(scalar(idx,"SELECT count(*) FROM ci_change;")==changes);
    assert(scalar(idx,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_extended_result_v1';")==1 &&
        !scalar(idx,"SELECT count(*) FROM pragma_foreign_key_check;"));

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
    /* A populated workspace without a delivery binding cannot silently
       acquire a destination index. Preserve its original activations. */
    sqlite3 *orphan=NULL,*freshq=NULL,*src=NULL,*ro=NULL;
    assert(!sqlite3_open(":memory:",&orphan) && !sqlite3_open(":memory:",&freshq) && !sqlite3_open(":memory:",&src));
    sql(src,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);INSERT INTO memories VALUES(1,'evidence','a','a','a');");
    R2EvidenceGeneration gen={0};assert(!r2_evidence_generation_ensure(src,&gen));
    R2EvidenceKey key={gen,R2_EVIDENCE_MEMORY,1};R2CIRevision rev={0};R2EvidenceScopedPage p={0};
    assert(!r2_ci_revision_refresh(idx,&key,reader,src,&rev,&p));r2_evidence_scoped_release(&p);
    R2CIWorkspace w={0};int64_t activation=0;
    assert(!r2_ci_workspace_db_init(orphan,quota) && !r2_ci_workspace_load(orphan,&w));
    assert(!r2_ci_workspace_activate(&w,idx,&rev,R2_CI_FOCUS_TASK,&activation) && !r2_ci_workspace_checkpoint(orphan,&w));
    assert(r2_ci_runtime_prepare(&r,orphan,freshq,idx,quota)==R2_CI_PREPARE_PREFLIGHT && !r.next);
    R2CIWorkspace check={0};assert(!r2_ci_workspace_load(orphan,&check) && r2_ci_workspace_equal(&w,&check));
    assert(!scalar(freshq,"PRAGMA application_id;"));
    assert(!sqlite3_open_v2(path,&ro,SQLITE_OPEN_READONLY,NULL));
    assert(r2_ci_runtime_prepare(&r,work,queue,ro,quota)==R2_CI_PREPARE_PREFLIGHT && !r.next);
    assert(!sqlite3_close(ro) && !sqlite3_close(src) && !sqlite3_close(freshq) && !sqlite3_close(orphan));
    assert(!sqlite3_close(wrong) && !sqlite3_close(legacy) && !sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !unlink(path));
    /* An earlier index with no queue-backed history can still finish
       initialization. Once a formation receipt exists, a blank path is
       no longer equivalent to the original queue. */
    sqlite3 *partial=NULL,*replacement=NULL;
    assert(!sqlite3_open(":memory:",&work) && !sqlite3_open(":memory:",&queue) &&
        !sqlite3_open(":memory:",&partial) && !sqlite3_open(":memory:",&replacement));
    assert(!r2_ci_init(partial) && !r2_ci_revision_init(partial) &&
        !r2_ci_registry_init(partial) && !r2_ci_consolidation_init(partial));
    assert(r2_ci_runtime_prepare(&r,work,queue,partial,quota)==R2_CI_PREPARE_OK);
    binding=r.maintenance;
    sql(partial,"INSERT INTO ci_formation_result(queue,offer,generation,prior_id,turn_id,"
        "prior_observation,prior_revision,prior_digest,turn_observation,turn_revision,turn_digest,"
        "candidate,prior_offset,prior_length,turn_offset,turn_length) "
        "VALUES(randomblob(16),1,randomblob(16),1,2,1,1,zeroblob(32),1,1,zeroblob(32),NULL,0,0,0,0);");
    assert(!scalar(partial,"SELECT count(*) FROM ci_turn_scan_queue;") &&
        scalar(partial,"SELECT count(*) FROM ci_formation_result;")==1);
    assert(r2_ci_runtime_prepare(&r,work,replacement,partial,quota)==R2_CI_PREPARE_PREFLIGHT &&
        !scalar(replacement,"PRAGMA application_id;"));
    assert(r2_ci_runtime_prepare(&r,work,queue,partial,quota)==R2_CI_PREPARE_OK &&
        r2_ci_coordinator_same(&binding,&r.maintenance));
    /* Explicitly initialized queues retain their existing compatibility. */
    assert(!r2_ci_queue_init(replacement,partial) &&
        r2_ci_runtime_prepare(&r,work,replacement,partial,quota)==R2_CI_PREPARE_OK &&
        memcmp(binding.queue.bytes,r.maintenance.queue.bytes,16));
    assert(!sqlite3_close(partial) && !sqlite3_close(queue) &&
        !sqlite3_close(work) && !sqlite3_close(replacement));
    puts("Cognitive runtime preparation fixture passed.");return 0;
}
