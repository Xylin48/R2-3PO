#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_runtime.h"
#include "r2_ci_turn_queue_scan.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *p)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,p);}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*queue=NULL,*work=NULL,*wrong=NULL;
    char path[]="/tmp/r2-ci-queue-scan-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && !close(fd));
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(path,&idx) && !sqlite3_open(":memory:",&queue) && !sqlite3_open(":memory:",&work) && !sqlite3_open(":memory:",&wrong));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(3,'a','a',3,1,'system','startup','start',NULL,'core',NULL,0),(4,'a','a',4,1,'conversation','conversation_turn','incomplete',NULL,'r2_talk',NULL,0),(6,'a','a',6,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'one','reply'),(6,'six','reply');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t q[5]={1,1,1,1,1};R2CIRecurrent r={0};
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,q)==R2_CI_PREPARE_OK && !r2_ci_turn_scan_init(idx) && !r2_ci_queue_init(wrong,idx));
    R2EvidenceBounds bounds={0};assert(!r2_evidence_read_bounds_sqlite(src,R2_EVIDENCE_LIFE_LOG,&bounds) && bounds.through==6);
    int64_t scan=0,direct=0;R2CITurnScan cursor={0};
    assert(!r2_ci_turn_queue_scan_begin(queue,idx,&bounds,&scan) && !r2_ci_turn_scan_begin(idx,&g,bounds.through,&direct));
    assert(r2_ci_turn_scan_step(idx,scan,reader,src)==-1);
    assert(r2_ci_turn_queue_scan_step(queue,idx,direct,reader,src)==-1);
    assert(r2_ci_turn_queue_scan_step(wrong,idx,scan,reader,src)==-1);
    int sw=sqlite3_total_changes(src);
    sql(queue,"CREATE TRIGGER block_enqueue BEFORE INSERT ON ci_job BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src)==-1 && !scalar(queue,"SELECT count(*) FROM ci_job;"));
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.after==0);
    sql(queue,"DROP TRIGGER block_enqueue;");
    sql(idx,"CREATE TRIGGER block_cursor BEFORE UPDATE ON ci_turn_scan BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src)==-1 && scalar(queue,"SELECT count(*) FROM ci_job;")==1);
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.after==0 && !cursor.done);
    sql(idx,"DROP TRIGGER block_cursor;");
    assert(!sqlite3_close(idx) && !sqlite3_open(path,&idx) && !r2_ci_init(idx));
    assert(!r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src) && scalar(queue,"SELECT count(*) FROM ci_job;")==1);
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.after==1);
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,reader,NULL)==-1);
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.after==1);
    assert(!r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src));
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.after==3);
    assert(!r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src) && scalar(idx,"SELECT native_id FROM ci_turn_scan_gap;")==4);
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src)==1 && scalar(queue,"SELECT count(*) FROM ci_job;")==2);
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.done && cursor.after==bounds.through);
    assert(!scalar(idx,"SELECT count(*) FROM ci_episode;"));
    for(int i=0;i<100;i++) {
        R2CITick tick={0};assert(!r2_ci_coordinator_tick(&r.maintenance,work,queue,idx,reader,src,8,NULL,NULL,&tick) && !tick.blocked);
        if(tick.idle==3)break;
        assert(i<99);
    }
    assert(scalar(idx,"SELECT count(*) FROM ci_episode;")==2 && scalar(queue,"SELECT count(*) FROM ci_job WHERE state=5;")==2);
    assert(sqlite3_total_changes(src)==sw);
    /* The old scan still works with its original cursor and direct ingestion. */
    assert(!r2_ci_turn_scan_step(idx,direct,reader,src));
    assert(scalar(idx,"SELECT count(*) FROM ci_episode;")==2);
    /* The existing coordinator can now schedule a native scan alongside
       maintenance, attention and prospective discovery, with no new worker. */
    int64_t scheduled=0;assert(!r2_ci_turn_queue_scan_begin(queue,idx,&bounds,&scheduled));
    assert(r2_ci_recurrent_attach_turn_scan(&r,work,queue,idx,direct)==-1);
    assert(!r2_ci_recurrent_attach_turn_scan(&r,work,queue,idx,scheduled));
    assert(r2_ci_recurrent_attach_turn_scan(&r,work,queue,idx,scan)==-1);
    unsigned seen=0;int blocked=0;
    for(int i=0;i<100 && r.turn_scan;i++) {
        R2CIRecurrentStep step={0};
        void *source=(!blocked && r.next==R2_CI_RECURRENT_SOURCE)?NULL:src;
        assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,source,100,2,NULL,NULL,&step));
        seen|=1u<<step.lane;
        if(!source) {
            assert(step.lane==R2_CI_RECURRENT_SOURCE && step.status==R2_CI_RECURRENT_BLOCKED);
            assert(r2_ci_turn_scan_read(idx,scheduled,&cursor)==1 && cursor.after==0);
            blocked=1;
        } else assert(step.status!=R2_CI_RECURRENT_BLOCKED);
    }
    assert(blocked && !r.turn_scan && seen==30u && r.next==R2_CI_RECURRENT_MAINTENANCE);
    assert(r2_ci_turn_scan_read(idx,scheduled,&cursor)==1 && cursor.done);
    assert(scalar(queue,"SELECT count(*) FROM ci_job;")==2 && scalar(idx,"SELECT count(*) FROM ci_episode;")==2);
    assert(sqlite3_total_changes(src)==sw);
    assert(!sqlite3_close(wrong) && !sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !sqlite3_close(src) && !unlink(path));
    puts("Cognitive queue-bound historical turn scan fixture passed.");return 0;
}
