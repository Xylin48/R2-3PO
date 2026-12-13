#define _POSIX_C_SOURCE 200809L
/* Exact bridge/coordinator components, without full runtime enrollment,
 * prospective triggers, attention selection, or independent model inference. */
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_turn_bridge.h"
#include <assert.h>
#include <stdio.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
typedef struct {sqlite3 *source,*changed;const char *statement;int fired;} Fault;
static int fault_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fault *f=ctx;int rc=reader(f->source,owner,after,through,limit,out);
    if(!rc && after!=through && !f->fired) {assert(sqlite3_get_autocommit(f->changed));sql(f->changed,f->statement);f->fired=1;}
    return rc;
}
static void drain(R2CICoordinator *c,sqlite3 *work,sqlite3 *queue,sqlite3 *index,sqlite3 *source)
{
    for(int i=0;i<100;i++) {
        R2CITick t={0};assert(!r2_ci_coordinator_tick(c,work,queue,index,reader,source,8,NULL,NULL,&t) && !t.blocked);
        if(t.idle==3) return;
    }
    assert(!"component coordinator did not drain");
}
static void assert_workspace(sqlite3 *work,const R2CIWorkspace *expected)
{
    R2CIWorkspace actual={0};assert(!r2_ci_workspace_load(work,&actual) && r2_ci_workspace_equal(expected,&actual));
}
int main(void)
{
    sqlite3 *src=NULL,*index=NULL,*queue=NULL,*work=NULL;
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(":memory:",&index) && !sqlite3_open(":memory:",&queue) && !sqlite3_open(":memory:",&work));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'same question','same reply'),(2,'same question','same reply');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    assert(!r2_ci_init(index) && !r2_ci_revision_init(index) && !r2_ci_registry_init(index) &&
        !r2_ci_consolidation_init(index) && !r2_ci_delivery_init(index) && !r2_ci_queue_init(queue,index));
    size_t q[5]={1,1,1,1,1};assert(!r2_ci_workspace_db_init(work,q) && !r2_ci_thread_init(work) &&
        !r2_ci_thread_reconcile_init(work) && !r2_ci_delivery_workspace_init(work,index));
    R2CICoordinator c={0};assert(!r2_ci_coordinator_init(&c,work,queue,index));
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1},b={g,R2_EVIDENCE_LIFE_LOG,2};
    R2CITurnBridge first={0},second={0},again={0};R2CIRevision observed={0};
    for(int i=0;i<5;i++) assert(r2_ci_turn_refresh(index,&a,reader,src,&observed)==R2_CI_TURN_OK);
    assert(r2_ci_turn_publish(queue,index,&a,reader,src,&first)==R2_CI_TURN_OK && first.receipt.observation>3);
    assert(r2_ci_turn_publish(queue,index,&a,reader,src,&again)==R2_CI_TURN_OK && again.job==first.job);
    assert(r2_ci_turn_publish(queue,index,&b,reader,src,&second)==R2_CI_TURN_OK && second.job!=first.job);
    assert(r2_ci_turn_reactivate(&c,work,queue,index,first.job,R2_CI_FOCUS_DIALOGUE,reader,src,&again)==R2_CI_TURN_INCOMPLETE && !again.activation);
    drain(&c,work,queue,index,src);
    R2CIJob ack={0};assert(r2_ci_job_read(queue,first.job,&ack)==1 && ack.state==R2_CI_JOB_ACKED);
    R2CIWorkspace before={0};assert(!r2_ci_workspace_load(work,&before) && !before.count);
    int64_t writes=sqlite3_total_changes64(src);
    sql(index,"UPDATE ci_source_revision SET observation=revision WHERE owner=2 AND native_id=1;");
    assert(r2_ci_turn_reactivate(&c,work,queue,index,first.job,R2_CI_FOCUS_DIALOGUE,reader,src,&again)==R2_CI_TURN_STALE && !again.activation);
    assert_workspace(work,&before);
    do {assert(r2_ci_turn_refresh(index,&a,reader,src,&observed)==R2_CI_TURN_OK);} while(observed.observation<ack.input.observation);
    sql(queue,"CREATE TEMP TABLE saved_queue AS SELECT * FROM ci_queue_meta;");
    sql(index,"CREATE TEMP TABLE saved_journal AS SELECT * FROM ci_change_meta;CREATE TEMP TABLE saved_receipts AS SELECT * FROM ci_turn_receipt;");
    /* A journal replacement in the exact native read must roll back
       the attempted revision, not merely reject activation afterward. */
    int64_t old_observation=scalar(index,"SELECT observation FROM ci_source_revision WHERE owner=2 AND native_id=1;");
    Fault journal_fault={src,index,"UPDATE ci_change_meta SET token=randomblob(16);",0};
    assert(r2_ci_turn_reactivate(&c,work,queue,index,first.job,R2_CI_FOCUS_DIALOGUE,fault_reader,&journal_fault,&again)==R2_CI_TURN_ERROR &&
        journal_fault.fired && !again.activation &&
        scalar(index,"SELECT observation FROM ci_source_revision WHERE owner=2 AND native_id=1;")==old_observation);
    sql(index,"UPDATE ci_change_meta SET token=(SELECT token FROM temp.saved_journal);");
    assert_workspace(work,&before);
    /* The same transaction fence must also protect initial publication. */
    int64_t old_jobs=scalar(queue,"SELECT count(*) FROM ci_job;");
    journal_fault=(Fault){src,index,"UPDATE ci_change_meta SET token=randomblob(16);",0};
    assert(r2_ci_turn_publish_checked(queue,index,&c.queue,&c.target,&c.journal,&a,fault_reader,&journal_fault,&again)==R2_CI_TURN_ERROR &&
        journal_fault.fired && !again.job && scalar(queue,"SELECT count(*) FROM ci_job;")==old_jobs &&
        scalar(index,"SELECT observation FROM ci_source_revision WHERE owner=2 AND native_id=1;")==old_observation);
    sql(index,"UPDATE ci_change_meta SET token=(SELECT token FROM temp.saved_journal);");
    struct {sqlite3 *db;const char *mutate,*restore;R2CITurnResult expected;} faults[]={
        {queue,"UPDATE ci_queue_meta SET token=randomblob(16);","UPDATE ci_queue_meta SET token=(SELECT token FROM temp.saved_queue);",R2_CI_TURN_ERROR},
        {index,"UPDATE ci_change_meta SET token=randomblob(16);","UPDATE ci_change_meta SET token=(SELECT token FROM temp.saved_journal);",R2_CI_TURN_ERROR},
        {queue,"UPDATE ci_job SET observation=observation+1 WHERE native_id=1;","UPDATE ci_job SET observation=observation-1 WHERE native_id=1;",R2_CI_TURN_ERROR},
        {index,"DELETE FROM ci_turn_receipt;","INSERT INTO ci_turn_receipt SELECT * FROM temp.saved_receipts;",R2_CI_TURN_INCOMPLETE}
    };
    for(size_t i=0;i<sizeof(faults)/sizeof(faults[0]);i++) {
        Fault f={src,faults[i].db,faults[i].mutate,0};
        assert(r2_ci_turn_reactivate(&c,work,queue,index,first.job,R2_CI_FOCUS_DIALOGUE,fault_reader,&f,&again)==faults[i].expected && f.fired && !again.activation);
        assert_workspace(work,&before);sql(faults[i].db,faults[i].restore);
    }
    assert(r2_ci_turn_reactivate(&c,work,queue,index,first.job,R2_CI_FOCUS_DIALOGUE,reader,src,&again)==R2_CI_TURN_OK && again.activation>0 && again.episode==ack.episode);
    int64_t activation=again.activation;
    assert(!r2_ci_workspace_load(work,&before) && before.count==1);
    assert(r2_ci_turn_reactivate(&c,work,queue,index,second.job,R2_CI_FOCUS_DIALOGUE,reader,src,&again)==R2_CI_TURN_CAPACITY && !again.activation);
    assert_workspace(work,&before);assert(sqlite3_total_changes64(src)==writes);
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='corrected reply' WHERE event_id=1;");
    assert(r2_ci_turn_reactivate(&c,work,queue,index,first.job,R2_CI_FOCUS_DIALOGUE,reader,src,&again)==R2_CI_TURN_STALE && !again.activation);
    assert_workspace(work,&before);
    R2CITurnBridge corrected={0};assert(r2_ci_turn_publish(queue,index,&a,reader,src,&corrected)==R2_CI_TURN_OK && corrected.job!=first.job);
    drain(&c,work,queue,index,src);
    assert(r2_ci_turn_reactivate(&c,work,queue,index,corrected.job,R2_CI_FOCUS_DIALOGUE,reader,src,&again)==R2_CI_TURN_OK && again.activation==activation && again.episode==ack.episode);
    assert(scalar(index,"SELECT count(*) FROM ci_episode;")==2 && scalar(index,"SELECT count(*) FROM ci_turn_receipt;")==3);
    int64_t historical=0;assert(r2_ci_receipt_read_bound(index,&c.target,&ack.input,&historical)==1 && historical==ack.episode);
    assert(!sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(index) && !sqlite3_close(src));
    puts("Cognitive exact turn bridge component fixture passed.");return 0;
}
