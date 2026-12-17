#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_runtime.h"
#include "r2_ci_turn_queue_scan.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *p)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,p);}
typedef struct {sqlite3 *src,*changed;const char *sql;int fired;} ScanRace;
static int scan_race(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    ScanRace *r=ctx;int rc=reader(r->src,owner,after,through,limit,out);
    if(!rc && !r->fired) {sql(r->changed,r->sql);r->fired=1;}
    return rc;
}
static void restore_token(sqlite3 *db,const char *query,const R2EvidenceGeneration *token)
{
    sqlite3_stmt *st=NULL;assert(sqlite3_prepare_v2(db,query,-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_blob(st,1,token->bytes,16,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(db)==1 && sqlite3_finalize(st)==SQLITE_OK);
}
typedef struct {sqlite3 *queue,*index;int calls;} RecurrentRace;
static int rebound_after_scheduler_check(void *context)
{
    RecurrentRace *r=context;
    if(++r->calls==2) {
        R2EvidenceGeneration target={0};
        sql(r->index,"UPDATE ci_consolidation_meta SET token=randomblob(16) WHERE id=1;");
        assert(!r2_ci_consolidation_token(r->index,&target));
        restore_token(r->queue,"UPDATE ci_queue_meta SET target=?1 WHERE id=1;",&target);
    }
    return 0;
}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*queue=NULL,*work=NULL,*wrong=NULL;
    char dir[]="/tmp/r2-ci-queue-scan-XXXXXX";assert(mkdtemp(dir));
    char path[256],qp[256],wp[256];
    assert(snprintf(path,sizeof(path),"%s/index",dir)>0);
    assert(snprintf(qp,sizeof(qp),"%s/queue",dir)>0);
    assert(snprintf(wp,sizeof(wp),"%s/work",dir)>0);
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(path,&idx) && !sqlite3_open(qp,&queue) && !sqlite3_open(wp,&work) && !sqlite3_open(":memory:",&wrong));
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
    sql(idx,"CREATE TRIGGER rebind_admission AFTER INSERT ON ci_turn_scan_queue "
        "BEGIN UPDATE ci_consolidation_meta SET token=randomblob(16) WHERE id=1; END;");
    assert(r2_ci_turn_queue_scan_begin(queue,idx,&bounds,&scan)==-1 && !scan &&
        !scalar(idx,"SELECT count(*) FROM ci_turn_scan;") && r2_ci_target_bound(idx,&r.maintenance.target));
    sql(idx,"DROP TRIGGER rebind_admission;");
    assert(!r2_ci_turn_queue_scan_begin(queue,idx,&bounds,&scan) && !r2_ci_turn_scan_begin(idx,&g,bounds.through,&direct));
    assert(r2_ci_turn_scan_step(idx,scan,reader,src)==-1);
    assert(r2_ci_turn_queue_scan_step(queue,idx,direct,reader,src)==-1);
    assert(r2_ci_turn_queue_scan_step(wrong,idx,scan,reader,src)==-1);
    int sw=sqlite3_total_changes(src);
    /* The original scan's queue must survive both the initial page
       read and the visitor's later exact revision read. */
    ScanRace race={src,queue,"UPDATE ci_queue_meta SET token=randomblob(16) WHERE id=1;",0};
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,scan_race,&race)==-1 &&
        race.fired && !scalar(queue,"SELECT count(*) FROM ci_job;"));
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && !cursor.after && !cursor.done);
    restore_token(queue,"UPDATE ci_queue_meta SET token=?1 WHERE id=1;",&r.maintenance.queue);
    sql(queue,"CREATE TRIGGER block_enqueue BEFORE INSERT ON ci_job BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src)==-1 && !scalar(queue,"SELECT count(*) FROM ci_job;"));
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.after==0);
    sql(queue,"DROP TRIGGER block_enqueue;");
    /* A changed mode row must not move the durable cursor even if the
       correct old queue already has the idempotent operation. */
    race=(ScanRace){src,idx,"UPDATE ci_turn_scan_queue SET queue=randomblob(16);",0};
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,scan_race,&race)==-1 &&
        race.fired && scalar(queue,"SELECT count(*) FROM ci_job;")==1);
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && !cursor.after && !cursor.done);
    restore_token(idx,"UPDATE ci_turn_scan_queue SET queue=?1;",&r.maintenance.queue);
    int64_t admitted=scalar(queue,"SELECT id FROM ci_job;");
    sql(idx,"CREATE TRIGGER remap_cursor AFTER UPDATE ON ci_turn_scan BEGIN UPDATE ci_turn_scan_queue SET queue=randomblob(16) WHERE scan_id=NEW.id; END;");
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src)==-1 &&
        r2_ci_turn_scan_read(idx,scan,&cursor)==1 && !cursor.after && !cursor.done &&
        !r2_ci_turn_scan_mode(idx,scan,&r.maintenance.queue) && scalar(queue,"SELECT id FROM ci_job;")==admitted);
    sql(idx,"DROP TRIGGER remap_cursor;");
    sql(idx,"CREATE TRIGGER block_cursor BEFORE UPDATE ON ci_turn_scan BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src)==-1 && scalar(queue,"SELECT count(*) FROM ci_job;")==1);
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.after==0 && !cursor.done);
    sql(idx,"DROP TRIGGER block_cursor;");
    /* Queue admission committed, source scan cursor did not. Discard
       every derived connection and restore the actual owner bindings. */
    assert(sqlite3_get_autocommit(idx) && sqlite3_get_autocommit(queue) && sqlite3_get_autocommit(work));
    assert(!sqlite3_close(idx) && !sqlite3_close(queue) && !sqlite3_close(work));
    idx=queue=work=NULL;
    assert(!sqlite3_open(path,&idx) && !sqlite3_open(qp,&queue) && !sqlite3_open(wp,&work));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,q)==R2_CI_PREPARE_OK);
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && !cursor.after && !cursor.done &&
        scalar(queue,"SELECT id FROM ci_job;")==admitted);
    assert(!r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src) && scalar(queue,"SELECT count(*) FROM ci_job;")==1 &&
        scalar(queue,"SELECT id FROM ci_job;")==admitted);
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.after==1);
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,reader,NULL)==-1);
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.after==1);
    race=(ScanRace){src,idx,"UPDATE ci_consolidation_meta SET token=randomblob(16) WHERE id=1;",0};
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,scan_race,&race)==-1 && race.fired &&
        r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.after==1);
    restore_token(idx,"UPDATE ci_consolidation_meta SET token=?1 WHERE id=1;",&r.maintenance.target);
    assert(!r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src));
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.after==3);
    sql(idx,"CREATE TRIGGER rebind_checkpoint AFTER UPDATE ON ci_turn_scan "
        "BEGIN UPDATE ci_consolidation_meta SET token=randomblob(16) WHERE id=1; END;");
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src)==-1 &&
        r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.after==3 &&
        !scalar(idx,"SELECT count(*) FROM ci_turn_scan_gap;") && r2_ci_target_bound(idx,&r.maintenance.target));
    sql(idx,"DROP TRIGGER rebind_checkpoint;");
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
    /* The completed cursor and exact ACKs must survive a second reopen. */
    assert(!sqlite3_close(idx) && !sqlite3_close(queue) && !sqlite3_close(work));
    idx=queue=work=NULL;
    assert(!sqlite3_open(path,&idx) && !sqlite3_open(qp,&queue) && !sqlite3_open(wp,&work));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,q)==R2_CI_PREPARE_OK);
    assert(r2_ci_turn_scan_read(idx,scan,&cursor)==1 && cursor.done && cursor.after==bounds.through &&
        scalar(idx,"SELECT count(*) FROM ci_episode;")==2 && scalar(queue,"SELECT count(*) FROM ci_job WHERE state=5;")==2);
    /* The old scan still works with its original cursor and direct ingestion. */
    assert(!r2_ci_turn_scan_step(idx,direct,reader,src));
    assert(scalar(idx,"SELECT count(*) FROM ci_episode;")==2);
    /* The existing coordinator can now schedule a native scan alongside
       maintenance, attention and prospective discovery, with no new worker. */
    int64_t scheduled=0;assert(!r2_ci_turn_queue_scan_begin(queue,idx,&bounds,&scheduled));
    assert(r2_ci_recurrent_attach_turn_scan(&r,work,queue,idx,direct)==-1);
    assert(!r2_ci_recurrent_attach_turn_scan(&r,work,queue,idx,scheduled));
    assert(r2_ci_recurrent_attach_turn_scan(&r,work,queue,idx,scan)==-1);
    R2CIRecurrentLane previous_lane=r.next;
    r.next=R2_CI_RECURRENT_SOURCE;
    RecurrentRace rebound={.queue=queue,.index=idx};
    R2CIRecurrentStep rejected={0};
    assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,
        rebound_after_scheduler_check,&rebound,&rejected));
    assert(rebound.calls==2 && rejected.status==R2_CI_RECURRENT_BLOCKED &&
        r2_ci_turn_scan_read(idx,scheduled,&cursor)==1 && !cursor.after);
    restore_token(idx,"UPDATE ci_consolidation_meta SET token=?1 WHERE id=1;",&r.maintenance.target);
    restore_token(queue,"UPDATE ci_queue_meta SET target=?1 WHERE id=1;",&r.maintenance.target);
    r.next=previous_lane;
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
    assert(!sqlite3_close(wrong) && !sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !sqlite3_close(src) && !unlink(path) && !unlink(qp) && !unlink(wp) && !rmdir(dir));
    puts("Cognitive queue-bound historical turn scan fixture passed.");return 0;
}
