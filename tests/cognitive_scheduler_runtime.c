#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t v=-1;assert(!r2_ci_scalar(db,s,&v));return v;}
static int read_source(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static int bounds(void *ctx,R2EvidenceBounds *out)
{return r2_evidence_read_bounds_sqlite(ctx,R2_EVIDENCE_LIFE_LOG,out);}
static int yield_now(void *ctx){return *(int *)ctx;}
int main(void)
{
    char dir[]="/tmp/r2-ci-scheduler-XXXXXX";assert(mkdtemp(dir));
    char work[256],queue[256],index[256],alias[256];
    assert(snprintf(work,sizeof(work),"%s/work",dir)>0);
    assert(snprintf(queue,sizeof(queue),"%s/queue",dir)>0);
    assert(snprintf(index,sizeof(index),"%s/index",dir)>0);
    assert(snprintf(alias,sizeof(alias),"%s/alias",dir)>0);
    sqlite3 *src=NULL,*empty=NULL;assert(!sqlite3_open(":memory:",&src));
    assert(!sqlite3_open(work,&empty) && !sqlite3_close(empty) && !link(work,alias));
    size_t q[5]={2,2,2,2,2};R2CISchedulerRuntime s={0};
    assert(r2_ci_scheduler_open(&s,work,alias,index,q)==R2_CI_PREPARE_PREFLIGHT && !s.ready && !s.work);
    assert(!unlink(alias));
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK && s.ready);
    assert(scalar(s.work,"PRAGMA foreign_keys;")==1 && scalar(s.queue,"PRAGMA foreign_keys;")==1);
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'one','reply'),(2,'two','reply');");
    R2EvidenceGeneration generation={0};assert(!r2_evidence_generation_ensure(src,&generation));
    R2CISchedulerReport report={0};int stop=1;
#define STEP() r2_ci_scheduler_step(&s,bounds,read_source,src,100,3,2,yield_now,&stop,&report)
    assert(STEP()==R2_CI_SCHED_YIELDED && !s.ticks_until_feed && !s.recurrent.turn_scan);
    stop=0;assert(STEP()==R2_CI_SCHED_UNIT && report.feed==R2_CI_FEED_ATTACH && s.recurrent.turn_scan>0);
    int64_t scan=s.recurrent.turn_scan;
    int source_changes=sqlite3_total_changes(src),seen=0;
    for(int i=0;i<24 && !seen;i++) {
        assert(STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED && report.step.status!=R2_CI_RECURRENT_BLOCKED);
        if(report.step.lane==R2_CI_RECURRENT_SOURCE) seen=1;
    }
    assert(seen && s.recurrent.turn_scan==scan);
    R2CITurnScan cursor={0};assert(r2_ci_turn_scan_read(s.index,scan,&cursor)==1 && cursor.after==1);
    r2_ci_scheduler_close(&s);assert(!s.ready&&!s.work&&!s.queue&&!s.index);
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK);
    assert(STEP()==R2_CI_SCHED_UNIT && report.feed==R2_CI_FEED_ATTACH && s.recurrent.turn_scan==scan);
    for(int i=0;i<160;i++) {
        assert(STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED && report.step.status!=R2_CI_RECURRENT_BLOCKED);
        if(!s.recurrent.turn_scan && scalar(s.queue,"SELECT count(*) FROM ci_job WHERE state=5;")==2) break;
        assert(i<159);
    }
    assert(scalar(s.index,"SELECT count(*) FROM ci_episode;")==2);
    assert(sqlite3_total_changes(src)==source_changes);
    /* Keep the real turn feed backlogged while the maintenance lanes
     * rotate. This measures scheduling opportunities, independent of
     * wall-clock jitter or model speed. */
    sql(src,"WITH RECURSIVE ids(id) AS (VALUES(3) UNION ALL SELECT id+1 FROM ids WHERE id<512) "
        "INSERT INTO r2_log_events SELECT id,'b','b',id,1,'conversation','conversation_turn','turn',NULL,"
        "'r2_talk',NULL,0 FROM ids;"
        "INSERT INTO r2_log_pending_conversations SELECT id,'later turn','reply' FROM r2_log_events WHERE id>=3;");
    source_changes=sqlite3_total_changes(src);
    assert(!r2_ci_scheduler_enable_reasoning(&s));
    unsigned visits=0;int attempts=0;
    for(;attempts<256 && visits<24;attempts++) {
        assert(STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED);
        if(report.intent_lane) assert(report.intent_lane==visits++%6+1);
    }
    assert(visits==24 && sqlite3_total_changes(src)==source_changes);
    int64_t episodes=scalar(s.index,"SELECT count(*) FROM ci_episode;");
    assert(episodes>2 && episodes<512);
    printf("Native feed backlog: %u intent visits in %d scheduler calls, %" PRId64 " episodes.\n",
        visits,attempts,episodes);
    r2_ci_scheduler_close(&s);r2_ci_scheduler_close(&s);
    assert(!sqlite3_close(src) && !unlink(work) && !unlink(queue) && !unlink(index) && !rmdir(dir));
    puts("Native cognitive scheduler lifecycle fixture passed.");return 0;
}
