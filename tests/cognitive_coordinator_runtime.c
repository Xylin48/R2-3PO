#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_coordinator.h"
#include <assert.h>
#include <stdio.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
typedef struct {sqlite3 *db;int reads;} Source;
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{Source *s=ctx;s->reads++;return r2_evidence_read_scoped_sqlite(s->db,owner,after,through,limit,out);}
static int stop(void *ctx){int *n=ctx;return --*n<=0;}
static int64_t submit(sqlite3 *index,sqlite3 *queue,Source *source,R2EvidenceGeneration g,int64_t native)
{
    R2EvidenceKey k={g,R2_EVIDENCE_LIFE_LOG,native};R2CIRevision r={0};R2EvidenceScopedPage p={0};int64_t id=0;
    assert(!r2_ci_revision_refresh(index,&k,reader,source,&r,&p) && r.status==R2_CI_RESOLVED);
    r2_evidence_scoped_release(&p);assert(!r2_ci_job_enqueue(queue,&r,&id));return id;
}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*queue=NULL,*work=NULL,*wrong=NULL;
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(":memory:",&idx) && !sqlite3_open(":memory:",&queue) && !sqlite3_open(":memory:",&work));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(3,'a','a',3,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(4,'a','a',4,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'one','reply'),(2,'two','reply'),(3,'three','reply'),(4,'four','reply');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    assert(!r2_ci_init(idx) && !r2_ci_revision_init(idx) && !r2_ci_registry_init(idx) && !r2_ci_consolidation_init(idx) && !r2_ci_delivery_init(idx) && !r2_ci_queue_init(queue,idx));
    size_t q[5]={1,1,1,1,1};assert(!r2_ci_workspace_db_init(work,q) && !r2_ci_thread_init(work) && !r2_ci_thread_reconcile_init(work) && !r2_ci_delivery_workspace_init(work,idx));
    Source s={src,0};int64_t a=submit(idx,queue,&s,g,1),b=submit(idx,queue,&s,g,2),d=submit(idx,queue,&s,g,3),e=submit(idx,queue,&s,g,4);
    R2CICoordinator c={0};R2CITick t={0};assert(!r2_ci_coordinator_init(&c,work,queue,idx));
    int reads=s.reads,writes=sqlite3_total_changes(work),stop_now=1;
    assert(!r2_ci_coordinator_tick(&c,work,queue,idx,reader,&s,8,stop,&stop_now,&t) && t.yielded && !t.attempted && s.reads==reads && sqlite3_total_changes(work)==writes);
    assert(r2_ci_coordinator_tick(&c,work,queue,idx,reader,&s,0,NULL,NULL,&t)==-1);
    assert(!r2_ci_coordinator_tick(&c,work,queue,idx,reader,&s,1,NULL,NULL,&t) && t.attempted==1 && t.delivery_steps==1 && !t.acknowledged && s.reads==reads);
    assert(!r2_ci_coordinator_tick(&c,work,queue,idx,reader,&s,1,NULL,NULL,&t) && t.attempted==1 && t.acknowledged==1 && s.reads==reads+1);
    R2CIJob job={0};assert(r2_ci_job_read(queue,a,&job)==1 && job.state==R2_CI_JOB_ACKED);
    int stop_later=3;assert(!r2_ci_coordinator_tick(&c,work,queue,idx,reader,&s,8,stop,&stop_later,&t) && t.yielded && t.attempted==1 && t.delivery_steps==1);
    /* Failed delivery does not starve an independent consolidation lane. */
    sql(work,"CREATE TRIGGER block_cursor BEFORE UPDATE ON ci_delivery BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    s.db=NULL;
    assert(!r2_ci_coordinator_tick(&c,work,queue,idx,reader,&s,8,NULL,NULL,&t) && t.blocked==R2_CI_LANE_DELIVERY && t.deferred==3 && (t.idle&R2_CI_LANE_CONSOLIDATION));
    assert(r2_ci_job_read(queue,b,&job)==1 && job.state==R2_CI_JOB_DEFERRED && job.attempt==1);
    reads=s.reads;assert(!r2_ci_coordinator_tick(&c,work,queue,idx,reader,&s,8,NULL,NULL,&t) && t.attempted==2 && s.reads==reads);
    sql(work,"DROP TRIGGER block_cursor;");s.db=src;
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='changed' WHERE event_id=2;");
    assert(r2_ci_coordinator_retry(queue,idx,b,reader,&s)==2);
    assert(r2_ci_job_read(queue,b,&job)==1 && job.state==R2_CI_JOB_SUPERSEDED && job.attempt==2);
    /* A destination commit followed by failed queue acknowledgment is recoverable. */
    sql(queue,"CREATE TRIGGER block_ack BEFORE UPDATE ON ci_job WHEN new.state=5 BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_coordinator_retry(queue,idx,d,reader,&s)==-1);
    assert(r2_ci_job_read(queue,d,&job)==1 && job.state==R2_CI_JOB_CLAIMED && job.attempt==2);
    R2CIJob stale=job;reads=s.reads;
    assert(!r2_ci_coordinator_tick(&c,work,queue,idx,reader,&s,4,NULL,NULL,&t) && !t.acknowledged && s.reads==reads);
    sql(queue,"DROP TRIGGER block_ack;");
    assert(r2_ci_coordinator_retry(queue,idx,d,reader,&s)==0 && s.reads==reads);
    assert(r2_ci_job_ack(queue,idx,&stale)==-1 && r2_ci_job_read(queue,d,&job)==1 && job.state==R2_CI_JOB_ACKED && job.attempt==3);
    assert(r2_ci_coordinator_retry(queue,idx,e,reader,&s)==0);
    assert(scalar(idx,"SELECT count(*) FROM ci_episode;")==3);
    for(int i=0;i<100;i++){assert(!r2_ci_coordinator_tick(&c,work,queue,idx,reader,&s,8,NULL,NULL,&t) && !t.blocked);if(t.idle==3 && !t.delivery_steps)break;assert(i<99);}
    assert(!sqlite3_open(":memory:",&wrong) && !r2_ci_queue_init(wrong,idx));
    assert(r2_ci_coordinator_tick(&c,work,wrong,idx,reader,&s,8,NULL,NULL,&t)==-1 && !t.attempted);
    assert(!sqlite3_close(wrong) && !sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !sqlite3_close(src));
    puts("Cognitive cooperative coordinator fixture passed.");return 0;
}
