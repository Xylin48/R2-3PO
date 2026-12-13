#define _POSIX_C_SOURCE 200809L
/* Queue-bound scan components; no full recurrent runtime enrollment. */
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_turn_queue_scan.h"
#include <assert.h>
#include <stdio.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
typedef struct {sqlite3 *source;int discovery_calls,exact_calls;} SplitRead;
static int exact_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    SplitRead *s=ctx;s->exact_calls++;
    return reader(s->source,owner,after,through,limit,out);
}
static int discovery_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    SplitRead *s=ctx;assert(owner==R2_EVIDENCE_LIFE_LOG);s->discovery_calls++;
    return r2_evidence_read_turn_discovery_sqlite(s->source,after,through,limit,out);
}
typedef struct {sqlite3 *source,*changed;const char *statement;int calls;} Fault;
static int fault_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fault *f=ctx;int rc=reader(f->source,owner,after,through,limit,out);
    if(!f->calls++) {assert(!rc && sqlite3_get_autocommit(f->changed));sql(f->changed,f->statement);}
    return rc;
}
static void cursor(sqlite3 *index,int64_t scan,int64_t after,int done)
{
    R2CITurnScan actual={0};assert(r2_ci_turn_scan_read(index,scan,&actual)==1 && actual.after==after && actual.done==done);
}
int main(void)
{
    sqlite3 *source=NULL,*queue=NULL,*index=NULL;
    assert(!sqlite3_open(":memory:",&source) && !sqlite3_open(":memory:",&queue) && !sqlite3_open(":memory:",&index));
    sql(source,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'system','startup','preview',NULL,'core',NULL,0),"
        "(3,'a','a',1,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0),"
        "(5,'a','a',1,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(5,'hello','reply');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(source,&g));
    assert(!r2_ci_init(index) && !r2_ci_revision_init(index) && !r2_ci_registry_init(index) &&
        !r2_ci_consolidation_init(index) && !r2_ci_turn_scan_init(index) && !r2_ci_queue_init(queue,index));
    R2CICoordinator owner={0};assert(!r2_ci_queue_token(queue,&owner.queue,&owner.target));
    R2EvidenceBounds bounds={0};assert(!r2_evidence_read_bounds_sqlite(source,R2_EVIDENCE_LIFE_LOG,&bounds) && bounds.through==5);
    int64_t scan=0;assert(!r2_ci_turn_queue_scan_begin(queue,index,&bounds,&scan));
    sql(queue,"CREATE TEMP TABLE saved_binding AS SELECT * FROM ci_queue_meta;");
    sql(index,"CREATE TEMP TABLE saved_target AS SELECT token FROM ci_consolidation_meta;");
    const char *replace="UPDATE ci_queue_meta SET token=randomblob(16);";
    const char *restore="UPDATE ci_queue_meta SET token=(SELECT token FROM temp.saved_binding);";
    int writes=sqlite3_total_changes(source);
    /* Non-turn rows do not call the queue visitor. A replacement during
       the native read must not advance durable or disposable cursors. */
    Fault f={source,queue,replace,0};
    assert(r2_ci_turn_queue_scan_step_bound(queue,index,&owner,scan,fault_reader,&f)==-1 && f.calls==1);
    cursor(index,scan,0,0);sql(queue,restore);
    R2CITurnScan recent={0};assert(r2_ci_turn_scan_read(index,scan,&recent)==1);
    f=(Fault){source,queue,replace,0};
    assert(r2_ci_turn_queue_recent_step(queue,index,&owner,&recent,fault_reader,&f)==-1 && f.calls==1 && recent.after==0);
    cursor(index,scan,0,0);sql(queue,restore);
    assert(r2_ci_turn_queue_recent_step(queue,index,&owner,&recent,reader,source)==0 && recent.after==1);
    cursor(index,scan,0,0);
    assert(!r2_ci_turn_queue_scan_step_bound(queue,index,&owner,scan,reader,source));cursor(index,scan,1,0);
    /* Enroll the optional journal only after exercising the legacy
       queue/target-only API above. Coordinator scans now bind it too. */
    assert(!r2_ci_delivery_init(index) && !r2_ci_delivery_token(index,&owner.journal));
    sql(index,"CREATE TEMP TABLE saved_journal AS SELECT token FROM ci_change_meta;");
    const char *journal_change="UPDATE ci_change_meta SET token=randomblob(16);";
    const char *journal_restore="UPDATE ci_change_meta SET token=(SELECT token FROM temp.saved_journal);";
    f=(Fault){source,index,journal_change,0};
    assert(r2_ci_turn_queue_scan_step_bound(queue,index,&owner,scan,fault_reader,&f)==-1 && f.calls==1);
    cursor(index,scan,1,0);assert(!scalar(index,"SELECT count(*) FROM ci_turn_scan_gap;"));sql(index,journal_restore);
    f=(Fault){source,index,journal_change,0};
    assert(r2_ci_turn_queue_recent_step(queue,index,&owner,&recent,fault_reader,&f)==-1 && recent.after==1);
    sql(index,journal_restore);
    sql(index,"CREATE TEMP TRIGGER change_scan_journal AFTER UPDATE ON main.ci_turn_scan "
        "BEGIN UPDATE ci_change_meta SET token=randomblob(16); END;");
    assert(r2_ci_turn_queue_scan_step_bound(queue,index,&owner,scan,reader,source)==-1);
    cursor(index,scan,1,0);assert(!scalar(index,"SELECT count(*) FROM ci_turn_scan_gap;") &&
        !scalar(index,"SELECT count(*) FROM ci_change_meta WHERE token<>(SELECT token FROM temp.saved_journal);"));
    sql(index,"DROP TRIGGER temp.change_scan_journal;");
    /* An incomplete conversation must not commit a gap under the wrong binding. */
    f=(Fault){source,queue,replace,0};
    assert(r2_ci_turn_queue_scan_step_bound(queue,index,&owner,scan,fault_reader,&f)==-1 && f.calls==1);
    cursor(index,scan,1,0);assert(!scalar(index,"SELECT count(*) FROM ci_turn_scan_gap;"));sql(queue,restore);
    f=(Fault){source,index,"UPDATE ci_consolidation_meta SET token=randomblob(16);",0};
    assert(r2_ci_turn_queue_recent_step(queue,index,&owner,&recent,fault_reader,&f)==-1 && recent.after==1);
    sql(index,"UPDATE ci_consolidation_meta SET token=(SELECT token FROM temp.saved_target);");
    assert(!r2_ci_turn_queue_scan_step_bound(queue,index,&owner,scan,reader,source));cursor(index,scan,3,0);
    assert(scalar(index,"SELECT native_id FROM ci_turn_scan_gap;")==3);
    /* Existing complete-turn publication remains idempotent after a failed cursor write. */
    sql(index,"CREATE TEMP TRIGGER block_cursor BEFORE UPDATE ON main.ci_turn_scan BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_turn_queue_scan_step_bound(queue,index,&owner,scan,reader,source)==-1);
    cursor(index,scan,3,0);assert(scalar(queue,"SELECT count(*) FROM ci_job;")==1);
    sql(index,"DROP TRIGGER temp.block_cursor;");
    assert(r2_ci_turn_queue_scan_step_bound(queue,index,&owner,scan,reader,source)==1);cursor(index,scan,5,1);
    assert(scalar(queue,"SELECT count(*) FROM ci_job;")==1 && !scalar(index,"SELECT count(*) FROM ci_episode;"));
    /* An empty native page is also a progress observation. */
    int64_t tail=0;sql(index,"BEGIN IMMEDIATE;");
    assert(!r2_ci_turn_scan_begin_range_tx(index,&g,5,9,&owner.queue,&tail) && !r2_ci_finish(index,1));
    f=(Fault){source,queue,replace,0};
    assert(r2_ci_turn_queue_scan_step_bound(queue,index,&owner,tail,fault_reader,&f)==-1 && f.calls==1);
    cursor(index,tail,5,0);sql(queue,restore);
    assert(r2_ci_turn_scan_read(index,tail,&recent)==1);
    f=(Fault){source,queue,replace,0};
    assert(r2_ci_turn_queue_recent_step(queue,index,&owner,&recent,fault_reader,&f)==-1 && recent.after==5);
    sql(queue,restore);
    assert(!r2_ci_turn_queue_recent_step(queue,index,&owner,&recent,reader,source) && recent.after==9);
    cursor(index,tail,5,0);
    assert(r2_ci_turn_queue_scan_step_bound(queue,index,&owner,tail,reader,source)==1);cursor(index,tail,9,1);
    assert(r2_ci_turn_queue_recent_step(queue,index,NULL,&recent,reader,source)==-1);
    assert(r2_ci_turn_queue_recent_step(queue,index,&owner,NULL,reader,source)==-1);
    assert(r2_ci_turn_queue_recent_step(queue,index,&owner,&recent,NULL,source)==-1);
    /* Filtered discovery skips native event 1, records the incomplete
       turn 3, and uses the original full reader for the exact refresh.
       Replaying the same complete turn must reuse the existing job. */
    int64_t filtered=0;assert(!r2_ci_turn_queue_scan_begin(queue,index,&bounds,&filtered));
    SplitRead split={.source=source};
    assert(!r2_ci_turn_queue_scan_step_readers(queue,index,&owner,filtered,exact_reader,discovery_reader,&split));
    cursor(index,filtered,3,0);
    assert(split.discovery_calls==1 && !split.exact_calls);
    assert(r2_ci_turn_queue_scan_step_readers(queue,index,&owner,filtered,exact_reader,discovery_reader,&split)==1);
    cursor(index,filtered,5,1);
    assert(split.discovery_calls==2 && split.exact_calls>0);
    assert(scalar(queue,"SELECT count(*) FROM ci_job;")==1);
    assert(scalar(index,"SELECT count(*) FROM ci_turn_scan_gap;")==2);
    assert(sqlite3_total_changes(source)==writes);
    assert(!sqlite3_close(source) && !sqlite3_close(queue) && !sqlite3_close(index));
    puts("Cognitive queue scan component fixture passed.");return 0;
}
