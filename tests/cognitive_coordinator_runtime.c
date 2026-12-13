#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_coordinator.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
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
/* Use another committed WAL connection at the actual statement boundary,
 * not a mocked binding reader. Both related values must be from one
 * snapshot; an independent later binding must see the replacement. */
typedef struct {sqlite3 *writer;const char *match,*statement;int fired;} BindingRace;
static int binding_trace(unsigned event,void *context,void *stmt,void *unused)
{
    (void)unused;BindingRace *r=context;
    const char *query=event==SQLITE_TRACE_STMT?sqlite3_sql(stmt):NULL;
    if(query && !r->fired && strstr(query,r->match)) {
        r->fired=1;sql(r->writer,r->statement);
    }
    return 0;
}
static void restore_token(sqlite3 *db,const char *query,const R2EvidenceGeneration *token)
{
    sqlite3_stmt *st=NULL;assert(sqlite3_prepare_v2(db,query,-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_blob(st,1,token->bytes,16,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(db)==1 && sqlite3_finalize(st)==SQLITE_OK);
}
static void binding_snapshots(void)
{
    sqlite3 *work=NULL,*index=NULL,*queue=NULL,*ww=NULL,*iw=NULL;
    char wp[]="/tmp/r2-ci-binding-work-XXXXXX",ip[]="/tmp/r2-ci-binding-index-XXXXXX";
    int fd=mkstemp(wp);assert(fd>=0 && !close(fd));fd=mkstemp(ip);assert(fd>=0 && !close(fd));
    assert(!sqlite3_open(wp,&work) && !sqlite3_open(ip,&index) && !sqlite3_open(":memory:",&queue) &&
        !sqlite3_open(wp,&ww) && !sqlite3_open(ip,&iw));
    sql(work,"PRAGMA journal_mode=WAL;");sql(index,"PRAGMA journal_mode=WAL;");
    size_t quota[5]={1,1,1,1,1};
    assert(!r2_ci_init(index) && !r2_ci_revision_init(index) && !r2_ci_registry_init(index) &&
        !r2_ci_consolidation_init(index) && !r2_ci_delivery_init(index) && !r2_ci_queue_init(queue,index));
    assert(!r2_ci_workspace_db_init(work,quota) && !r2_ci_delivery_workspace_init(work,index));
    R2CICoordinator original={0},actual={0};R2CIWorkspace snapshot={0};
    assert(!r2_ci_coordinator_binding_snapshot(work,queue,index,&original,&snapshot) &&
        !memcmp(snapshot.store.bytes,original.workspace.bytes,16));
    BindingRace race={ww,"SELECT target,journal,done,active,through_id,after_id FROM main.ci_delivery",
        "BEGIN IMMEDIATE;UPDATE ci_workspace_meta SET store=randomblob(16);UPDATE ci_delivery SET journal=randomblob(16);COMMIT;",0};
    assert(!sqlite3_trace_v2(work,SQLITE_TRACE_STMT,binding_trace,&race));
    assert(!r2_ci_coordinator_binding_snapshot(work,queue,index,&actual,&snapshot) && race.fired &&
        r2_ci_coordinator_same(&original,&actual) && !memcmp(snapshot.store.bytes,original.workspace.bytes,16));
    assert(!sqlite3_trace_v2(work,0,NULL,NULL));
    assert(r2_ci_coordinator_binding_snapshot(work,queue,index,&actual,&snapshot)==-1 &&
        !r2_evidence_generation_valid(&actual.workspace) && !r2_evidence_generation_valid(&snapshot.store));
    restore_token(work,"UPDATE ci_workspace_meta SET store=?1;",&original.workspace);
    restore_token(work,"UPDATE ci_delivery SET journal=?1;",&original.journal);
    race=(BindingRace){iw,"SELECT token FROM main.ci_change_meta",
        "BEGIN IMMEDIATE;UPDATE ci_consolidation_meta SET token=randomblob(16);UPDATE ci_change_meta SET token=randomblob(16);COMMIT;",0};
    assert(!sqlite3_trace_v2(index,SQLITE_TRACE_STMT,binding_trace,&race));
    assert(!r2_ci_coordinator_binding_snapshot(work,queue,index,&actual,&snapshot) && race.fired &&
        r2_ci_coordinator_same(&original,&actual));
    assert(!sqlite3_trace_v2(index,0,NULL,NULL));
    assert(r2_ci_coordinator_binding_snapshot(work,queue,index,&actual,&snapshot)==-1 &&
        !r2_evidence_generation_valid(&actual.workspace) && !r2_evidence_generation_valid(&snapshot.store));
    restore_token(index,"UPDATE ci_consolidation_meta SET token=?1;",&original.target);
    restore_token(index,"UPDATE ci_change_meta SET token=?1;",&original.journal);
    sql(work,"BEGIN;");assert(r2_ci_coordinator_binding(work,queue,index,&actual)==-1 && !sqlite3_get_autocommit(work));sql(work,"ROLLBACK;");
    sql(index,"BEGIN;");assert(r2_ci_coordinator_binding(work,queue,index,&actual)==-1 && !sqlite3_get_autocommit(index));sql(index,"ROLLBACK;");
    assert(!r2_ci_coordinator_binding(work,queue,index,&actual) && r2_ci_coordinator_same(&original,&actual) &&
        sqlite3_get_autocommit(work) && sqlite3_get_autocommit(queue) && sqlite3_get_autocommit(index));
    assert(!sqlite3_close(ww) && !sqlite3_close(iw) && !sqlite3_close(work) && !sqlite3_close(index) && !sqlite3_close(queue) &&
        !unlink(wp) && !unlink(ip));
}
typedef struct {Source source;sqlite3 *index;int changed;} JournalRead;
static int replace_journal_read(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    JournalRead *r=ctx;int rc=reader(&r->source,owner,after,through,limit,out);
    if(!r->changed++) sql(r->index,"UPDATE ci_change_meta SET token=randomblob(16);");
    return rc;
}
static void consolidation_journal_binding(void)
{
    sqlite3 *src=NULL,*idx=NULL,*queue=NULL,*work=NULL;
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(":memory:",&idx) &&
        !sqlite3_open(":memory:",&queue) && !sqlite3_open(":memory:",&work));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'original','reply');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    assert(!r2_ci_init(idx) && !r2_ci_revision_init(idx) && !r2_ci_registry_init(idx) &&
        !r2_ci_consolidation_init(idx) && !r2_ci_delivery_init(idx) && !r2_ci_queue_init(queue,idx));
    size_t q[5]={1,1,1,1,1};assert(!r2_ci_workspace_db_init(work,q) &&
        !r2_ci_thread_init(work) && !r2_ci_thread_reconcile_init(work) && !r2_ci_delivery_workspace_init(work,idx));
    Source source={src,0};int64_t id=submit(idx,queue,&source,g,1);
    R2CICoordinator c={0};R2CITick tick={0};R2CIJob job={0};
    assert(!r2_ci_coordinator_init(&c,work,queue,idx) && r2_ci_job_read(queue,id,&job)==1);
    int64_t observation=job.input.observation;
    c.next_lane=R2_CI_LANE_CONSOLIDATION;c.retry_deferred=1;
    JournalRead race={{src,0},idx,0};
    assert(!r2_ci_coordinator_tick(&c,work,queue,idx,replace_journal_read,&race,1,NULL,NULL,&tick));
    assert(race.changed==1 && tick.blocked==R2_CI_LANE_CONSOLIDATION && !tick.acknowledged &&
        r2_ci_job_read(queue,id,&job)==1 && job.state==R2_CI_JOB_CLAIMED);
    assert(scalar(idx,"SELECT observation FROM ci_source_revision WHERE native_id=1;")==observation &&
        !scalar(idx,"SELECT count(*) FROM ci_episode;"));
    restore_token(idx,"UPDATE ci_change_meta SET token=?1;",&c.journal);
    /* A trigger during final publication may not commit either the
       receipt or the replacement journal. Earlier valid observation
       transactions are independent and may remain committed. */
    sql(idx,"CREATE TEMP TRIGGER swap_journal AFTER INSERT ON main.ci_turn_receipt "
        "BEGIN UPDATE ci_change_meta SET token=randomblob(16); END;");
    assert(r2_ci_job_process_revised_checked(queue,idx,&job,reader,&source,1,
        r2_ci_delivery_journal_bound,&c.journal)==-1);
    assert(r2_ci_delivery_journal_bound(idx,&c.journal) &&
        !scalar(idx,"SELECT count(*) FROM ci_episode;") &&
        !scalar(idx,"SELECT count(*) FROM ci_turn_receipt;"));
    sql(idx,"DROP TRIGGER temp.swap_journal;");
    /* A committed receipt remains available for exact replay after an
       interrupted acknowledgment, but not under a different journal. */
    sql(queue,"CREATE TEMP TRIGGER block_ack BEFORE UPDATE ON main.ci_job WHEN new.state=5 "
        "BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_job_process_revised_checked(queue,idx,&job,reader,&source,1,
        r2_ci_delivery_journal_bound,&c.journal)==-1);
    assert(scalar(idx,"SELECT count(*) FROM ci_turn_receipt;")==1 &&
        r2_ci_job_read(queue,id,&job)==1 && job.state==R2_CI_JOB_CLAIMED);
    sql(queue,"DROP TRIGGER temp.block_ack;");
    sql(idx,"UPDATE ci_change_meta SET token=randomblob(16);");
    assert(r2_ci_job_replay_ack_checked(queue,idx,&job,r2_ci_delivery_journal_bound,&c.journal)==-1 &&
        r2_ci_job_read(queue,id,&job)==1 && job.state==R2_CI_JOB_CLAIMED);
    restore_token(idx,"UPDATE ci_change_meta SET token=?1;",&c.journal);
    int reads=source.reads;
    assert(r2_ci_job_replay_ack_checked(queue,idx,&job,r2_ci_delivery_journal_bound,&c.journal)==1 &&
        r2_ci_job_read(queue,id,&job)==1 && job.state==R2_CI_JOB_ACKED &&
        source.reads==reads && scalar(idx,"SELECT count(*) FROM ci_episode;")==1);
    assert(!sqlite3_close(src) && !sqlite3_close(idx) && !sqlite3_close(queue) && !sqlite3_close(work));
}
int main(void)
{
    binding_snapshots();
    consolidation_journal_binding();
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
    assert(t.delivery_fault.stage==R2_CI_DELIVERY_FAULT_CHECKPOINT && t.delivery_fault.event>0 && !t.failed_job);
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
    /* A claim with no committed receipt could still belong to an active
       worker. A replay pass must leave the attempt and native source alone. */
    R2CIJob inflight={0};
    assert(!r2_ci_job_claim(queue,e,&inflight));
    c.next_lane=R2_CI_LANE_CONSOLIDATION;c.replay_first=1;reads=s.reads;
    assert(!r2_ci_coordinator_tick(&c,work,queue,idx,reader,&s,1,NULL,NULL,&t) &&
        !t.acknowledged && !t.blocked && s.reads==reads &&
        r2_ci_job_read(queue,e,&job)==1 && r2_ci_job_same_claim(&job,&inflight));
    assert(r2_ci_coordinator_retry(queue,idx,e,reader,&s)==0);
    assert(scalar(idx,"SELECT count(*) FROM ci_episode;")==3);
    for(int i=0;i<100;i++){assert(!r2_ci_coordinator_tick(&c,work,queue,idx,reader,&s,8,NULL,NULL,&t) && !t.blocked);if(t.idle==3 && !t.delivery_steps)break;assert(i<99);}
    /* Malformed pending payload and failed claim cannot pin the round.
       The original rows remain pending, not falsely acknowledged. */
    sql(src,"INSERT INTO r2_log_events SELECT id+4,utc_time,local_time,monotonic_ms+4,session_id,category,event_type,summary,details,source,related_event_id,memory_saved FROM r2_log_events WHERE id BETWEEN 1 AND 4;"
        "INSERT INTO r2_log_pending_conversations VALUES(5,'five','reply'),(6,'six','reply'),(7,'seven','reply'),(8,'eight','reply');");
    int64_t j5=submit(idx,queue,&s,g,5),j6=submit(idx,queue,&s,g,6),j7=submit(idx,queue,&s,g,7);
    R2CIJob original={0};assert(r2_ci_job_read(queue,j5,&original)==1);
    char *change=sqlite3_mprintf("PRAGMA ignore_check_constraints=ON;UPDATE ci_job SET observation=0 WHERE id=%lld;PRAGMA ignore_check_constraints=OFF;"
        "CREATE TRIGGER block_claim BEFORE UPDATE ON ci_job WHEN old.id=%lld AND new.state=2 BEGIN SELECT RAISE(ABORT,'fixture'); END;",
        (long long)j5,(long long)j6);
    assert(change);sql(queue,change);sqlite3_free(change);
    assert(!r2_ci_coordinator_init(&c,work,queue,idx));
#define CONSOLIDATE() do {c.next_lane=R2_CI_LANE_CONSOLIDATION;assert(!r2_ci_coordinator_tick(&c,work,queue,idx,reader,&s,1,NULL,NULL,&t));} while(0)
    reads=s.reads;CONSOLIDATE();
    assert(t.blocked==R2_CI_LANE_CONSOLIDATION && t.failed_job==j5 && !t.acknowledged && s.reads==reads &&
        c.pending_after==j5 && c.pending_through==j7 && sqlite3_get_autocommit(queue));
    int64_t j8=submit(idx,queue,&s,g,8);assert(j8>c.pending_through);
    reads=s.reads;CONSOLIDATE();
    assert(t.blocked==R2_CI_LANE_CONSOLIDATION && t.failed_job==j6 && s.reads==reads && c.pending_after==j6);
    assert(r2_ci_job_read(queue,j6,&job)==1 && job.state==R2_CI_JOB_PENDING && !job.attempt);
    CONSOLIDATE();assert(t.acknowledged==1 && !t.blocked && !c.pending_through);
    assert(r2_ci_job_read(queue,j7,&job)==1 && job.state==R2_CI_JOB_ACKED);
    assert(r2_ci_job_read(queue,j8,&job)==1 && job.state==R2_CI_JOB_PENDING);
    change=sqlite3_mprintf("UPDATE ci_job SET observation=%lld WHERE id=%lld;DROP TRIGGER block_claim;",
        (long long)original.input.observation,(long long)j5);
    assert(change);sql(queue,change);sqlite3_free(change);
    CONSOLIDATE();assert(t.acknowledged==1 && c.pending_after==j5 && c.pending_through==j8);
    CONSOLIDATE();assert(t.acknowledged==1 && c.pending_after==j6);
    CONSOLIDATE();assert(t.acknowledged==1 && !c.pending_through);
    CONSOLIDATE();assert(t.idle==R2_CI_LANE_CONSOLIDATION && !t.blocked);
    assert(r2_ci_job_read(queue,j5,&job)==1 && job.state==R2_CI_JOB_ACKED && job.attempt==1);
    assert(r2_ci_job_read(queue,j6,&job)==1 && job.state==R2_CI_JOB_ACKED && job.attempt==1);
    assert(r2_ci_job_read(queue,j8,&job)==1 && job.state==R2_CI_JOB_ACKED && job.attempt==1);
    assert(scalar(idx,"SELECT count(*) FROM ci_episode;")==7);
#undef CONSOLIDATE
    assert(!sqlite3_open(":memory:",&wrong) && !r2_ci_queue_init(wrong,idx));
    assert(r2_ci_coordinator_tick(&c,work,wrong,idx,reader,&s,8,NULL,NULL,&t)==-1 && !t.attempted);
    assert(!sqlite3_close(wrong) && !sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !sqlite3_close(src));
    puts("Cognitive cooperative coordinator fixture passed.");return 0;
}
