#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
#include "r2_ci_reasoning_model.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
/* Simulate a durable legacy formation receipt, not a new observation or
 * inference. A null proposal still records the compared source pair. */
static void formation(sqlite3 *db,R2EvidenceGeneration queue,int64_t offer,
    R2EvidenceGeneration g,int64_t a,int64_t b,int eager)
{
    sql(db,"BEGIN IMMEDIATE;");
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_formation_result(queue,offer,generation,prior_id,turn_id,"
        "prior_observation,prior_revision,prior_digest,turn_observation,turn_revision,turn_digest,"
        "candidate,prior_offset,prior_length,turn_offset,turn_length) "
        "VALUES(?1,?2,?3,?4,?5,1,1,zeroblob(32),1,1,zeroblob(32),NULL,0,0,0,0);",
        -1,&st,NULL)==SQLITE_OK);
    assert(sqlite3_bind_blob(st,1,queue.bytes,16,SQLITE_TRANSIENT)==SQLITE_OK);
    assert(sqlite3_bind_int64(st,2,offer)==SQLITE_OK);
    assert(sqlite3_bind_blob(st,3,g.bytes,16,SQLITE_TRANSIENT)==SQLITE_OK);
    assert(sqlite3_bind_int64(st,4,a)==SQLITE_OK && sqlite3_bind_int64(st,5,b)==SQLITE_OK);
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
    if(eager) {
        R2EvidenceKey anchor={g,R2_EVIDENCE_LIFE_LOG,a},source={g,R2_EVIDENCE_LIFE_LOG,b};
        assert(!r2_ci_candidate_cues_add_tx(db,&queue,offer,&anchor,&source));
    }
    sql(db,"COMMIT;");
}

static R2CIInventoryState catalog(sqlite3 *db,int64_t id)
{
    R2CIInventoryState v={0};
    for(int i=0;i<300;i++) {
        assert(r2_ci_inventory_step(db,id,&v)>=0);
        if(v.complete) return v;
    }
    assert(0);return v;
}
static int observed(sqlite3 *db,const R2CIInventoryState *v,R2CIInventoryNativeState *n)
{
    sql(db,"BEGIN;");
    int rc=r2_ci_inventory_native_observed_tx(db,v,n);
    sql(db,"COMMIT;");return rc;
}
int main(void)
{
    sqlite3 *src=NULL;char dir[]="/tmp/r2-ci-inventory-XXXXXX";assert(mkdtemp(dir));
    char work[256],queue[256],index[256];
    assert(snprintf(work,sizeof(work),"%s/work",dir)>0 && snprintf(queue,sizeof(queue),"%s/queue",dir)>0 &&
        snprintf(index,sizeof(index),"%s/index",dir)>0);
    assert(!sqlite3_open(":memory:",&src));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_sensory_journal(event_id INTEGER PRIMARY KEY,journal_kind TEXT,indexed_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_diary_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER,linked_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_reflection_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER);"
        "INSERT INTO r2_sensory_journal VALUES(3,'conversation','a');");
    for(int i=1;i<=53;i++) {
        char statement[512];
        assert(snprintf(statement,sizeof(statement),
            "INSERT INTO r2_log_events VALUES(%d,'a','a',%d,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
            "INSERT INTO r2_log_pending_conversations VALUES(%d,'reported preference %d','assistant interpretation');",i,i,i,i)>0);
        sql(src,statement);
    }
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t quotas[5]={2,2,2,2,2};R2CISchedulerRuntime s={0};
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
    R2CIRegistryOwner owner={0};
    assert(!r2_ci_registry_probe(s.index,R2_EVIDENCE_LIFE_LOG,reader,src,&owner));
    assert(!r2_ci_registry_probe(s.index,R2_EVIDENCE_SENSORY_INDEX,reader,src,&owner));
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1},z={g,R2_EVIDENCE_LIFE_LOG,2};
    int64_t candidate=0;
    assert(!r2_ci_candidate_create(s.index,&a,&z,"reported preference","fixture",reader,src,&candidate));
    for(int i=3;i<=37;i++) {
        R2EvidenceKey key={g,R2_EVIDENCE_LIFE_LOG,i};
        assert(!r2_ci_candidate_add(s.index,candidate,&key,1,reader,src));
    }
    R2EvidenceKey mirror={g,R2_EVIDENCE_SENSORY_INDEX,3};
    assert(!r2_ci_candidate_add(s.index,candidate,&mirror,1,reader,src));

    R2EvidenceGeneration q={0};memset(q.bytes,9,16);
    for(int i=30;i<=52;i++) formation(s.index,q,i,g,1,i,1);
    R2CICueReconcile reconcile={0};
    for(int i=0;i<100;i++) assert(r2_ci_cue_reconcile_step(s.index,&reconcile)>=0);
    R2CIInventoryState v=catalog(s.index,candidate);
    assert(v.complete && v.sources==53 && v.roots==52 && v.classified==36 && v.cues==23);
    R2CIInventoryPage p={0};R2CIInventoryCursor cursor={0};
    do {assert(r2_ci_inventory_page(s.index,&v,cursor,5,&p)==1);cursor=p.next;} while(!p.complete);
    assert(cursor.visited==53);
    R2CIInventoryNativeState n={0};
    sql(s.index,"CREATE TRIGGER invalidate_seed AFTER INSERT ON ci_inventory_native_pass BEGIN "
        "UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1;"
        "UPDATE ci_history_epoch_barrier SET serial=(SELECT serial FROM ci_history_epoch WHERE id=1) WHERE id=1; END;");
    int64_t seed_epoch=scalar(s.index,"SELECT serial FROM ci_history_epoch;");
    assert(r2_ci_inventory_native_step(s.index,candidate,1000,reader,src,&n)==R2_CI_INV_SWEEP_ERROR);
    assert(!n.pass && sqlite3_get_autocommit(s.index));
    assert(!scalar(s.index,"SELECT count(*) FROM ci_inventory_native_pass;"));
    assert(scalar(s.index,"SELECT serial FROM ci_history_epoch;")==seed_epoch);
    sql(s.index,"DROP TRIGGER invalidate_seed;");
    assert(r2_ci_inventory_native_step(s.index,candidate,1000,reader,src,&n)==R2_CI_INV_SWEEP_PROGRESS);
    assert(n.phase==R2_CI_INV_NATIVE_READ && n.visited==0);
    int64_t pass=n.pass;
    for(int i=0;i<4;i++) assert(r2_ci_inventory_native_step(s.index,candidate,1000,reader,src,&n)==R2_CI_INV_SWEEP_PROGRESS);
    assert(n.visited==4);
    sql(s.index,"CREATE TRIGGER fail_native_pass BEFORE UPDATE ON ci_inventory_native_pass WHEN NEW.visited>OLD.visited BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_inventory_native_step(s.index,candidate,1000,reader,src,&n)==R2_CI_INV_SWEEP_ERROR);
    assert(scalar(s.index,"SELECT count(*) FROM ci_inventory_native_source;")==4);
    assert(scalar(s.index,"SELECT visited FROM ci_inventory_native_pass;")==4);
    sql(s.index,"DROP TRIGGER fail_native_pass;");
    sql(s.index,"CREATE TRIGGER invalidate_native_progress AFTER UPDATE ON ci_inventory_native_pass "
        "WHEN NEW.visited>OLD.visited BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1;"
        "UPDATE ci_history_epoch_barrier SET serial=(SELECT serial FROM ci_history_epoch WHERE id=1) WHERE id=1; END;");
    int64_t barrier=scalar(s.index,"SELECT serial FROM ci_history_epoch_barrier;");
    assert(r2_ci_inventory_native_step(s.index,candidate,1000,reader,src,&n)==R2_CI_INV_SWEEP_ERROR);
    assert(!n.pass && sqlite3_get_autocommit(s.index));
    assert(scalar(s.index,"SELECT count(*) FROM ci_inventory_native_source;")==4);
    assert(scalar(s.index,"SELECT visited FROM ci_inventory_native_pass;")==4);
    assert(scalar(s.index,"SELECT serial FROM ci_history_epoch_barrier;")==barrier);
    sql(s.index,"DROP TRIGGER invalidate_native_progress;");
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='corrected statement' WHERE event_id=38;"
        "DELETE FROM r2_log_pending_conversations WHERE event_id=40;"
        "DELETE FROM r2_log_events WHERE id=40;"
        "UPDATE r2_log_pending_conversations SET user_text='' WHERE event_id=42;");
    for(int i=0;i<100;i++) {
        assert(r2_ci_inventory_native_step(s.index,candidate,1000,reader,src,&n)==R2_CI_INV_SWEEP_PROGRESS);
        assert(n.pass==pass);
        if(n.phase==R2_CI_INV_NATIVE_VALIDATE)break;
    }
    assert(n.phase==R2_CI_INV_NATIVE_VALIDATE && n.visited==53 && n.resolved==52 && n.admissible==50);
    for(int i=0;i<3;i++)assert(r2_ci_inventory_native_step(s.index,candidate,1000,reader,src,&n)==R2_CI_INV_SWEEP_PROGRESS);
    assert(n.checked==3);
    sql(s.index,"CREATE TRIGGER invalidate_validation AFTER UPDATE ON ci_inventory_native_pass "
        "WHEN NEW.checked>OLD.checked BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1;"
        "INSERT INTO ci_history_candidate_epoch(candidate,serial) VALUES(NEW.candidate,"
        "(SELECT serial FROM ci_history_epoch WHERE id=1)) ON CONFLICT(candidate) DO UPDATE SET serial=excluded.serial; END;");
    int64_t validation_epoch=scalar(s.index,"SELECT serial FROM ci_history_epoch;");
    assert(r2_ci_inventory_native_step(s.index,candidate,1000,reader,src,&n)==R2_CI_INV_SWEEP_ERROR);
    assert(!n.pass && sqlite3_get_autocommit(s.index));
    assert(scalar(s.index,"SELECT checked FROM ci_inventory_native_pass;")==3);
    assert(scalar(s.index,"SELECT serial FROM ci_history_epoch;")==validation_epoch);
    sql(s.index,"DROP TRIGGER invalidate_validation;");
    /* A correction to a previously visited root invalidates validation,
       not the completed native traversal. */
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='corrected endpoint' WHERE event_id=1;");
    R2CIRevision revision={0};R2EvidenceScopedPage payload={0};
    assert(!r2_ci_revision_refresh(s.index,&a,reader,src,&revision,&payload));
    r2_evidence_scoped_release(&payload);
    assert(r2_ci_inventory_native_step(s.index,candidate,1000,reader,src,&n)==R2_CI_INV_SWEEP_PROGRESS);
    assert(n.checked==1 && n.visited==53 && n.pass==pass);
    for(int i=0;i<100 && n.phase!=R2_CI_INV_NATIVE_COMPLETE;i++)
        assert(r2_ci_inventory_native_step(s.index,candidate,1000,reader,src,&n)==R2_CI_INV_SWEEP_PROGRESS);
    assert(n.phase==R2_CI_INV_NATIVE_COMPLETE && n.current==51 && n.current_text==49);
    assert(observed(s.index,&v,&n)==0);
    assert(r2_ci_inventory_native_step(s.index,candidate,1000,reader,src,&n)==R2_CI_INV_SWEEP_NEED_CATALOG);
    v=catalog(s.index,candidate);assert(observed(s.index,&v,&n)==1 && n.current==51);
    assert(r2_ci_inventory_native_step(s.index,candidate,1899,reader,src,&n)==R2_CI_INV_SWEEP_IDLE);
    assert(r2_ci_inventory_native_step(s.index,candidate,1900,reader,src,&n)==R2_CI_INV_SWEEP_PROGRESS && n.pass==pass+1);
    formation(s.index,q,53,g,1,53,1);
    for(int i=0;i<100;i++)assert(r2_ci_cue_reconcile_step(s.index,&reconcile)>=0);
    assert(r2_ci_inventory_native_step(s.index,candidate,1900,reader,src,&n)==R2_CI_INV_SWEEP_NEED_CATALOG);
    v=catalog(s.index,candidate);
    assert(v.sources==54 && v.roots==53 && observed(s.index,&v,&n)==0);
    assert(r2_ci_inventory_native_step(s.index,candidate,1900,reader,src,&n)==R2_CI_INV_SWEEP_PROGRESS && n.pass==pass+2);
    assert(!scalar(s.index,"SELECT count(*) FROM ci_knowledge_result;"));
    r2_ci_scheduler_close(&s);
    assert(!sqlite3_close(src));
    unlink(work);unlink(queue);unlink(index);rmdir(dir);
    puts("Extended inventory and native receipt traversal fixture passed.");return 0;
}
