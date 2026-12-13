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
static R2EvidenceBounds bounds(sqlite3 *src)
{R2EvidenceBounds b={0};assert(!r2_evidence_read_bounds_sqlite(src,R2_EVIDENCE_LIFE_LOG,&b));return b;}
typedef struct {sqlite3 *src,*index;int calls,replace_at;} GapJournalRace;
static int gap_journal_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    GapJournalRace *race=ctx;
    int rc=reader(race->src,owner,after,through,limit,out);
    if(++race->calls==race->replace_at) {
        assert(!rc && sqlite3_get_autocommit(race->index));
        sql(race->index,"UPDATE ci_change_meta SET token=randomblob(16) WHERE id=1;");
    }
    return rc;
}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*work=NULL,*queue=NULL;
    char path[]="/tmp/r2-ci-feed-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && !close(fd));
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(path,&idx) && !sqlite3_open(":memory:",&work) && !sqlite3_open(":memory:",&queue));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t q[5]={1,1,1,1,1};R2CIRecurrent r={0};assert(r2_ci_runtime_prepare(&r,work,queue,idx,q)==R2_CI_PREPARE_OK);
    R2EvidenceBounds b=bounds(src);int64_t scan=0;
    assert(r2_ci_turn_feed_attach(&r,work,queue,idx,&b)==R2_CI_FEED_IDLE && !r.turn_scan);
    assert(scalar(idx,"SELECT count(*) FROM ci_turn_scan;")==1 && scalar(idx,"SELECT count(*) FROM ci_turn_feed;")==1);
    sql(src,"INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(3,'a','a',3,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'one','reply'),(3,'three','reply');");
    b=bounds(src);
    sql(idx,"CREATE TRIGGER block_feed BEFORE UPDATE ON ci_turn_feed BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_turn_feed_attach(&r,work,queue,idx,&b)==R2_CI_FEED_ERROR && !r.turn_scan);
    assert(scalar(idx,"SELECT count(*) FROM ci_turn_scan;")==1 && scalar(idx,"SELECT count(*) FROM ci_turn_scan_queue;")==1);
    sql(idx,"DROP TRIGGER block_feed;");
    sql(idx,"CREATE TRIGGER rebind_feed AFTER UPDATE ON ci_turn_feed "
        "BEGIN UPDATE ci_consolidation_meta SET token=randomblob(16) WHERE id=1; END;");
    assert(r2_ci_turn_feed_attach(&r,work,queue,idx,&b)==R2_CI_FEED_ERROR && !r.turn_scan &&
        r2_ci_target_bound(idx,&r.maintenance.target) &&
        scalar(idx,"SELECT count(*) FROM ci_turn_scan;")==1 &&
        scalar(idx,"SELECT scan_id FROM ci_turn_feed;")==1);
    sql(idx,"DROP TRIGGER rebind_feed;"
        "CREATE TRIGGER rebind_feed_journal AFTER UPDATE ON ci_turn_feed "
        "BEGIN UPDATE ci_change_meta SET token=randomblob(16) WHERE id=1; END;");
    assert(r2_ci_turn_feed_attach(&r,work,queue,idx,&b)==R2_CI_FEED_ERROR && !r.turn_scan &&
        r2_ci_turn_gap_index_bound(idx,&r.maintenance) &&
        scalar(idx,"SELECT count(*) FROM ci_turn_scan;")==1 &&
        scalar(idx,"SELECT scan_id FROM ci_turn_feed;")==1);
    sql(idx,"DROP TRIGGER rebind_feed_journal;");
    assert(r2_ci_turn_feed_attach(&r,work,queue,idx,&b)==R2_CI_FEED_ATTACH && r.turn_scan>0);
    scan=r.turn_scan;R2CITurnScan s={0};
    assert(r2_ci_turn_scan_read(idx,scan,&s)==1 && s.after==0 && s.through==3 && !s.done);
    assert(!r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src));
    assert(r2_ci_turn_scan_read(idx,scan,&s)==1 && s.after==1);
    sql(src,"INSERT INTO r2_log_events VALUES(5,'a','a',5,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);INSERT INTO r2_log_pending_conversations VALUES(5,'five','reply');");
    b=bounds(src);assert(!sqlite3_close(idx) && !sqlite3_open(path,&idx));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,q)==R2_CI_PREPARE_OK && !r.turn_scan);
    assert(r2_ci_turn_feed_attach(&r,work,queue,idx,&b)==R2_CI_FEED_ATTACH && r.turn_scan==scan);
    assert(r2_ci_turn_scan_read(idx,scan,&s)==1 && s.after==1 && s.through==3);
    for(int i=0;i<16 && r.turn_scan;i++) {
        R2CIRecurrentStep step={0};assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&step));
        assert(step.status!=R2_CI_RECURRENT_BLOCKED);
    }
    assert(!r.turn_scan && r2_ci_turn_scan_read(idx,scan,&s)==1 && s.done);
    assert(r2_ci_turn_feed_attach(&r,work,queue,idx,&b)==R2_CI_FEED_ATTACH && r.turn_scan!=scan);
    scan=r.turn_scan;assert(r2_ci_turn_scan_read(idx,scan,&s)==1 && s.after==3 && s.through==5);
    for(int i=0;i<16 && r.turn_scan;i++) {
        R2CIRecurrentStep step={0};assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&step));
        assert(step.status!=R2_CI_RECURRENT_BLOCKED);
    }
    assert(!r.turn_scan && r2_ci_turn_feed_attach(&r,work,queue,idx,&b)==R2_CI_FEED_IDLE);
    assert(scalar(queue,"SELECT count(*) FROM ci_job;")==3 && scalar(idx,"SELECT count(*) FROM ci_turn_scan;")==3);
    /* Discovery is still filling this range. A newly discovered gap in
       the same scan belongs to the next repair round. */
    sql(src,"INSERT INTO r2_log_events VALUES"
        "(6,'a','a',6,1,'conversation','conversation_turn','first gap',NULL,'r2_talk',NULL,0),"
        "(7,'a','a',7,1,'conversation','conversation_turn','next gap',NULL,'r2_talk',NULL,0),"
        "(8,'a','a',8,1,'conversation','conversation_turn','later complete',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(8,'eight','reply');");
    b=bounds(src);
    assert(r2_ci_turn_feed_attach(&r,work,queue,idx,&b)==R2_CI_FEED_ATTACH);
    scan=r.turn_scan;
    assert(!r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src));
    R2CITurnGapCursor gap={0};
    assert(r2_ci_turn_gap_next(idx,&r.maintenance,&gap)==1 && gap.native==6);
    sql(src,"INSERT INTO r2_log_pending_conversations VALUES(6,'six restored','reply');");
    assert(!r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src));
    assert(!sqlite3_close(idx) && !sqlite3_open(path,&idx));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,q)==R2_CI_PREPARE_OK);
    assert(r2_ci_turn_feed_attach(&r,work,queue,idx,&b)==R2_CI_FEED_ATTACH && r.turn_scan==scan);
    assert(r2_ci_turn_gap_next(idx,&r.maintenance,&gap)==1 && gap.native==6);
    /* Exercise the preliminary exact read, registry probe and final
       exact read. No stale observation can create a repaired receipt. */
    sql(idx,"CREATE TEMP TABLE saved_gap_journal AS SELECT token FROM ci_change_meta;");
    int64_t before_jobs=scalar(queue,"SELECT count(*) FROM ci_job;");
    int64_t before_revision=scalar(idx,"SELECT count(*) FROM ci_source_revision WHERE owner=2 AND native_id=6;");
    for(int at=1;at<=3;at++) {
        GapJournalRace race={src,idx,0,at};
        assert(r2_ci_turn_gap_repair(queue,idx,&r.maintenance,&gap,&b,gap_journal_reader,&race)==-1 &&
            race.calls==at && scalar(queue,"SELECT count(*) FROM ci_job;")==before_jobs &&
            scalar(idx,"SELECT count(*) FROM ci_source_revision WHERE owner=2 AND native_id=6;")==before_revision &&
            scalar(idx,"SELECT repaired_job IS NULL FROM ci_turn_scan_gap WHERE native_id=6;")==1);
        sql(idx,"UPDATE ci_change_meta SET token=(SELECT token FROM temp.saved_gap_journal);");
    }
    /* Admission commits before the index marker. A failed marker must
       leave the original pending job reusable without a second job. */
    sql(idx,"CREATE TEMP TRIGGER rebind_repair_journal AFTER UPDATE OF repaired_job ON main.ci_turn_scan_gap "
        "BEGIN UPDATE ci_change_meta SET token=randomblob(16) WHERE id=1; END;");
    assert(r2_ci_turn_gap_repair(queue,idx,&r.maintenance,&gap,&b,reader,src)==-1 &&
        r2_ci_turn_gap_index_bound(idx,&r.maintenance) &&
        scalar(queue,"SELECT count(*) FROM ci_job;")==before_jobs+1 &&
        scalar(idx,"SELECT repaired_job IS NULL FROM ci_turn_scan_gap WHERE native_id=6;")==1);
    int64_t original_job=scalar(queue,"SELECT id FROM ci_job WHERE native_id=6;");
    sql(idx,"DROP TRIGGER temp.rebind_repair_journal;");
    assert(!r2_ci_turn_gap_repair(queue,idx,&r.maintenance,&gap,&b,reader,src));
    assert(scalar(idx,"SELECT count(*) FROM ci_turn_scan_gap WHERE native_id=6 AND repaired_job>0;")==1 &&
        scalar(idx,"SELECT repaired_job FROM ci_turn_scan_gap WHERE native_id=6;")==original_job &&
        scalar(queue,"SELECT count(*) FROM ci_job;")==before_jobs+1);
    assert(r2_ci_turn_gap_next(idx,&r.maintenance,&gap)==1 && gap.native==7);
    assert(r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src)==1);
    r.turn_scan=0;

    /* A populated bookmark from the previous schema remains resumable. */
    sql(idx,"ALTER TABLE ci_turn_gap_progress DROP COLUMN through_native;");
    assert(!sqlite3_close(idx) && !sqlite3_open(path,&idx));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,q)==R2_CI_PREPARE_OK);
    assert(scalar(idx,"SELECT native_id FROM ci_turn_gap_progress;")==7 &&
        scalar(idx,"SELECT through_native IS NULL FROM ci_turn_gap_progress;")==1);
    assert(r2_ci_turn_gap_next(idx,&r.maintenance,&gap)==1 && gap.native==7 && gap.through_native==7);

    sql(src,"DELETE FROM r2_log_events WHERE id=8;");
    b=bounds(src);assert(r2_ci_turn_feed_attach(&r,work,queue,idx,&b)==R2_CI_FEED_REWOUND && !r.turn_scan);
    sql(src,"UPDATE r2_ci_store_identity SET generation=randomblob(16);");
    b=bounds(src);assert(r2_ci_turn_feed_attach(&r,work,queue,idx,&b)==R2_CI_FEED_SOURCE_CHANGED && !r.turn_scan);
    assert(scalar(idx,"SELECT scan_id FROM ci_turn_feed;")==scan && scalar(idx,"SELECT count(*) FROM ci_turn_scan;")==4);
    assert(!sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !sqlite3_close(src) && !unlink(path));
    puts("Cognitive persistent turn feed fixture passed.");return 0;
}
