#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_workspace_handoff.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(r2_ci_scalar(db,s,&n)==0);return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
typedef struct {sqlite3 *source,*mutate;const char *statement;int fired;} FaultReader;
static int fault_reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    FaultReader *f=context;
    int rc=reader(f->source,owner,after,through,limit,out);
    assert(!rc && !f->fired++ && sqlite3_get_autocommit(f->mutate));
    sql(f->mutate,f->statement);return rc;
}
static R2CIRevision refresh(sqlite3 *index,sqlite3 *source,const R2EvidenceKey *k)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};assert(r2_ci_revision_refresh(index,k,reader,source,&r,&p)==0 && r.status==R2_CI_RESOLVED);
    r2_evidence_scoped_release(&p);return r;
}
static void reopen(sqlite3 **db,const char *path)
{
    assert(sqlite3_get_autocommit(*db));
    assert(sqlite3_close(*db)==SQLITE_OK);
    *db=NULL;
    assert(sqlite3_open(path,db)==SQLITE_OK);
}
int main(void)
{
    sqlite3 *source=NULL,*index=NULL,*queue=NULL,*checkpoint=NULL;
    char dir[]="/tmp/r2-ci-workspace-handoff-XXXXXX";assert(mkdtemp(dir));
    char ip[256],qp[256],wp[256];
    assert(snprintf(ip,sizeof(ip),"%s/index",dir)>0);
    assert(snprintf(qp,sizeof(qp),"%s/queue",dir)>0);
    assert(snprintf(wp,sizeof(wp),"%s/work",dir)>0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK && sqlite3_open(ip,&index)==SQLITE_OK && sqlite3_open(qp,&queue)==SQLITE_OK && sqlite3_open(wp,&checkpoint)==SQLITE_OK);
    sql(source,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),"
        "(2,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'hello','reply'),(2,'hello','reply');");
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    assert(r2_ci_init(index)==0 && r2_ci_revision_init(index)==0 && r2_ci_consolidation_init(index)==0 && r2_ci_queue_init(queue,index)==0);
    size_t quota[5]={1,2,1,1,1};assert(r2_ci_workspace_db_init(checkpoint,quota)==0);
    R2CIWorkspace w={0},saved={0};assert(r2_ci_workspace_load(checkpoint,&w)==0);
    R2EvidenceKey k={g,R2_EVIDENCE_LIFE_LOG,1},k2={g,R2_EVIDENCE_LIFE_LOG,2};
    R2CIRevision a=refresh(index,source,&k),b=refresh(index,source,&k2);
    for(int i=0;i<4;i++) a=refresh(index,source,&k);
    int64_t one=0,two=0,job=0,job2=0,again=0;
    assert(r2_ci_workspace_activate(&w,index,&a,R2_CI_FOCUS_DIALOGUE,&one)==0 && r2_ci_workspace_activate(&w,index,&b,R2_CI_FOCUS_DIALOGUE,&two)==0);
    assert(r2_ci_workspace_deactivate(&w,two,0)==0 && r2_ci_workspace_checkpoint(checkpoint,&w)==0);
    int writes=sqlite3_total_changes(source);
    sql(index,"UPDATE ci_source_revision SET observation=revision WHERE owner=2 AND native_id=1;");
    assert(r2_ci_workspace_submit_turn(&w,one,queue,index,reader,source,&job)==R2_CI_HANDOFF_STALE && !job &&
        !scalar(queue,"SELECT count(*) FROM ci_job;"));
    R2CIRevision latest={0};
    do {latest=refresh(index,source,&k);} while(latest.observation<a.observation);
    /* A target change during the source callback must prevent recording
       the observation under the substituted index identity. */
    sql(index,"CREATE TEMP TABLE saved_target AS SELECT token FROM ci_consolidation_meta;");
    FaultReader fault={source,index,"UPDATE ci_consolidation_meta SET token=randomblob(16);",0};
    assert(r2_ci_workspace_submit_turn(&w,one,queue,index,fault_reader,&fault,&job)==R2_CI_HANDOFF_ERROR && !job && fault.fired==1 &&
        !scalar(queue,"SELECT count(*) FROM ci_job;"));
    R2CIRevision observed={0};assert(r2_ci_revision_read(index,&k,&observed)==1 && observed.observation==latest.observation);
    sql(index,"UPDATE ci_consolidation_meta SET token=(SELECT token FROM temp.saved_target);");
    assert(r2_ci_workspace_submit_turn(&w,one,queue,index,reader,source,&job)==R2_CI_HANDOFF_OK && job>0);
    assert(r2_ci_workspace_submit_turn(&w,one,queue,index,reader,source,&again)==R2_CI_HANDOFF_OK && again==job);
    assert(r2_ci_workspace_submit_turn(&w,two,queue,index,reader,source,&job2)==R2_CI_HANDOFF_OK && job2!=job);
    assert(w.count==2 && r2_ci_workspace_find(&w,two)->state==R2_CI_SUSPENDED);
    /* Queue admission committed: discard the live derived handles and
       reload the workspace checkpoint before claiming any queued job. */
    reopen(&checkpoint,wp);reopen(&queue,qp);reopen(&index,ip);
    sql(index,"PRAGMA foreign_keys=ON;");assert(r2_ci_schema_ready(index));
    assert(!r2_ci_workspace_load(checkpoint,&saved) && r2_ci_workspace_equal(&saved,&w));
    w=saved;
    assert(r2_ci_workspace_submit_turn(&w,one,queue,index,reader,source,&again)==R2_CI_HANDOFF_OK && again==job);
    R2CIJobPage page={0};int changes=sqlite3_total_changes(queue);
    assert(r2_ci_job_page(queue,R2_CI_JOB_PENDING,0,INT64_MAX,1,&page)==0 && page.count==1 && page.has_more && page.jobs[0].id==job);
    assert(r2_ci_job_page(queue,R2_CI_JOB_PENDING,page.next_after,INT64_MAX,1,&page)==0 && page.count==1 && !page.has_more && page.jobs[0].id==job2);
    assert(r2_ci_job_page(queue,R2_CI_JOB_CLAIMED,0,INT64_MAX,1,&page)==0 && !page.count && !page.has_more);
    assert(sqlite3_total_changes(queue)==changes);
    assert(r2_ci_workspace_retire_bound_turn(&w,one,checkpoint,queue,index,job,reader,source)==R2_CI_HANDOFF_INCOMPLETE && w.count==2);
    R2CIJob j={0};assert(r2_ci_job_claim(queue,job,&j)==0);
    assert(r2_ci_job_page(queue,R2_CI_JOB_CLAIMED,0,INT64_MAX,1,&page)==0 && page.count==1 && page.jobs[0].attempt==j.attempt);
    assert(r2_ci_job_process(queue,index,&j,reader,source)==0);
    assert(r2_ci_workspace_retire_bound_turn(&w,two,checkpoint,queue,index,job,reader,source)==R2_CI_HANDOFF_STALE && w.count==2);
    R2CIJob ack={0};assert(r2_ci_job_read(queue,job,&ack)==1 && ack.state==R2_CI_JOB_ACKED && ack.input.observation>a.observation);
    sql(index,"UPDATE ci_source_revision SET observation=4 WHERE owner=2 AND native_id=1;");
    assert(r2_ci_workspace_retire_bound_turn(&w,one,checkpoint,queue,index,job,reader,source)==R2_CI_HANDOFF_STALE && w.count==2);
    do {latest=refresh(index,source,&k);} while(latest.observation<ack.input.observation);
    /* The destination episode and ACK are committed, but the original
       workspace item is still durable. Reopen before attempting retirement. */
    reopen(&checkpoint,wp);reopen(&queue,qp);reopen(&index,ip);
    sql(index,"PRAGMA foreign_keys=ON;");assert(r2_ci_schema_ready(index));
    assert(!r2_ci_workspace_load(checkpoint,&saved) && r2_ci_workspace_equal(&saved,&w));
    w=saved;
    assert(r2_ci_job_read(queue,job,&j)==1 && j.state==R2_CI_JOB_ACKED && j.attempt==ack.attempt);
    assert(scalar(index,"SELECT count(*) FROM ci_episode;")==1);
    sql(index,"CREATE TEMP TABLE saved_target AS SELECT token FROM ci_consolidation_meta;");
    sql(queue,"CREATE TEMP TABLE saved_queue AS SELECT token FROM ci_queue_meta;");
    sql(index,"CREATE TEMP TABLE saved_receipts AS SELECT * FROM ci_turn_receipt;");
    struct {sqlite3 *db;const char *mutate,*restore;R2CIHandoffResult expected;} faults[]={
        {index,"UPDATE ci_consolidation_meta SET token=randomblob(16);",
            "UPDATE ci_consolidation_meta SET token=(SELECT token FROM temp.saved_target);",R2_CI_HANDOFF_ERROR},
        {queue,"UPDATE ci_queue_meta SET token=randomblob(16);",
            "UPDATE ci_queue_meta SET token=(SELECT token FROM temp.saved_queue);",R2_CI_HANDOFF_ERROR},
        {queue,"UPDATE ci_job SET observation=observation+1 WHERE state=5;",
            "UPDATE ci_job SET observation=observation-1 WHERE state=5;",R2_CI_HANDOFF_ERROR},
        {index,"DELETE FROM ci_turn_receipt;",
            "INSERT INTO ci_turn_receipt SELECT * FROM temp.saved_receipts;",R2_CI_HANDOFF_INCOMPLETE}
    };
    for(size_t i=0;i<sizeof(faults)/sizeof(faults[0]);i++) {
        assert(r2_ci_revision_read(index,&k,&latest)==1);
        fault=(FaultReader){source,faults[i].db,faults[i].mutate,0};
        assert(r2_ci_workspace_retire_bound_turn(&w,one,checkpoint,queue,index,job,fault_reader,&fault)==faults[i].expected &&
            fault.fired==1 && w.count==2 && !r2_ci_workspace_load(checkpoint,&saved) && r2_ci_workspace_equal(&saved,&w));
        if(i==0) assert(r2_ci_revision_read(index,&k,&observed)==1 && observed.observation==latest.observation);
        sql(faults[i].db,faults[i].restore);
    }
    sql(checkpoint,"CREATE TRIGGER block_retirement BEFORE DELETE ON ci_workspace_item BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_workspace_retire_bound_turn(&w,one,checkpoint,queue,index,job,reader,source)==R2_CI_HANDOFF_ERROR && w.count==2);
    assert(r2_ci_workspace_load(checkpoint,&saved)==0 && r2_ci_workspace_equal(&saved,&w));
    reopen(&checkpoint,wp);reopen(&queue,qp);reopen(&index,ip);
    sql(index,"PRAGMA foreign_keys=ON;");assert(r2_ci_schema_ready(index));
    assert(!r2_ci_workspace_load(checkpoint,&saved) && r2_ci_workspace_equal(&saved,&w));
    w=saved;
    sql(checkpoint,"DROP TRIGGER block_retirement;");
    assert(r2_ci_workspace_retire_bound_turn(&w,one,checkpoint,queue,index,job,reader,NULL)==R2_CI_HANDOFF_UNAVAILABLE && w.count==2);
    assert(r2_ci_workspace_retire_bound_turn(&w,one,checkpoint,queue,index,job,reader,source)==R2_CI_HANDOFF_OK && w.count==1);
    assert(r2_ci_workspace_load(checkpoint,&saved)==0 && r2_ci_workspace_equal(&saved,&w) && saved.items[0].id==two);
    reopen(&checkpoint,wp);reopen(&queue,qp);reopen(&index,ip);
    sql(index,"PRAGMA foreign_keys=ON;");assert(r2_ci_schema_ready(index));
    assert(!r2_ci_workspace_load(checkpoint,&saved) && r2_ci_workspace_equal(&saved,&w));
    w=saved;
    assert(sqlite3_total_changes(source)==writes && scalar(source,"SELECT count(*) FROM r2_log_events;")==2 && scalar(index,"SELECT count(*) FROM ci_episode;")==1);
    assert(r2_ci_job_claim(queue,job2,&j)==0 && r2_ci_job_process(queue,index,&j,reader,source)==0);
    sql(source,"UPDATE r2_log_pending_conversations SET assistant_text='corrected' WHERE event_id=2;");
    assert(r2_ci_workspace_retire_bound_turn(&w,two,checkpoint,queue,index,job2,reader,source)==R2_CI_HANDOFF_STALE && w.count==1);
    assert(r2_ci_workspace_submit_turn(&w,two,queue,index,reader,source,&again)==R2_CI_HANDOFF_STALE && !again);
    b=refresh(index,source,&k2);assert(r2_ci_workspace_activate(&w,index,&b,R2_CI_FOCUS_DIALOGUE,&again)==0 && again==two);
    assert(r2_ci_workspace_submit_turn(&w,two,queue,index,reader,source,&again)==R2_CI_HANDOFF_OK && again!=job2);
    assert(r2_ci_job_claim(queue,again,&j)==0 && r2_ci_job_process(queue,index,&j,reader,source)==0);
    assert(r2_ci_workspace_retire_bound_turn(&w,two,checkpoint,queue,index,again,reader,source)==R2_CI_HANDOFF_OK && !w.count);
    assert(scalar(index,"SELECT count(*) FROM ci_episode;")==2 && scalar(index,"SELECT count(*) FROM ci_turn_receipt;")==3);
    assert(sqlite3_close(checkpoint)==SQLITE_OK && sqlite3_close(queue)==SQLITE_OK && sqlite3_close(index)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK);
    assert(!unlink(wp) && !unlink(qp) && !unlink(ip) && !rmdir(dir));
    puts("Cognitive workspace consolidation handoff disk-reopen fixture passed.");return 0;
}
