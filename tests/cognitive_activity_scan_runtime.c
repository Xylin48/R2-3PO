#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_activity_scan.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(r2_ci_scalar(db,s,&n)==0);return n;}
static int reader(void *ctx,int64_t after,int64_t through,R2EvidenceActivityBundle *out)
{return r2_evidence_read_activity_next_sqlite(ctx,after,through,out);}
int main(void)
{
    sqlite3 *source=NULL,*index=NULL;
    char path[]="/tmp/r2-ci-activity-scan-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK);
    sql(source,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_links(id INTEGER PRIMARY KEY);"
        "CREATE TABLE r2_log_activity_sessions(id INTEGER PRIMARY KEY,activity_key TEXT,activity_name TEXT,started_utc TEXT,started_local TEXT,started_epoch INTEGER,start_monotonic_ms INTEGER,ended_utc TEXT,ended_local TEXT,ended_epoch INTEGER,duration_ms INTEGER,last_verified_state TEXT,stop_reason TEXT,start_event_id INTEGER,end_event_id INTEGER,status TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'media','activity_started','start',NULL,'tv',NULL,0),"
        "(2,'b','b',2,1,'media','activity_ended','end',NULL,'tv',NULL,0),"
        "(3,'c','c',3,1,'media','activity_started','start',NULL,'game',NULL,0),"
        "(4,'d','d',4,1,'media','activity_started','start',NULL,'tv',NULL,0);"
        "INSERT INTO r2_log_activity_sessions(id,activity_key,activity_name,started_utc,started_local,started_epoch,start_monotonic_ms,start_event_id,status) VALUES"
        "(-1,'legacy','legacy','a','a',1,1,99,'active'),(1,'tv','TV','a','a',1,1,1,'active'),"
        "(3,'game','game','c','c',3,3,88,'active'),(6,'tv','TV','d','d',4,4,4,'active');");
    R2EvidenceBounds bounds={0};
    assert(r2_evidence_read_bounds_sqlite(source,R2_EVIDENCE_ACTIVITY,&bounds)==1 && bounds.owner==0);
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    assert(r2_evidence_read_bounds_sqlite(source,R2_EVIDENCE_LIFE_LOG,&bounds)==0 && bounds.through==4);
    assert(r2_evidence_read_bounds_sqlite(source,R2_EVIDENCE_LIFE_LINK,&bounds)==0 && bounds.through==0);
    assert(r2_evidence_read_bounds_sqlite(source,R2_EVIDENCE_MEMORY,&bounds)==-1 && bounds.owner==0);
    sql(source,"BEGIN;");assert(r2_evidence_read_bounds_sqlite(source,R2_EVIDENCE_ACTIVITY,&bounds)==-1 && !sqlite3_get_autocommit(source));sql(source,"ROLLBACK;");
    assert(r2_evidence_read_bounds_sqlite(source,R2_EVIDENCE_ACTIVITY,&bounds)==0 && bounds.through==6 && bounds.excluded_nonpositive==1);
    assert(!memcmp(g.bytes,bounds.generation.bytes,sizeof(g.bytes)));
    assert(sqlite3_open(path,&index)==SQLITE_OK && r2_ci_init(index)==0 && r2_ci_activity_init(index)==0 && r2_ci_activity_scan_init(index)==0);
    int64_t scan=0;R2CIActivityScan s={0};
    sql(index,"CREATE TEMP TRIGGER distort_scan_start AFTER INSERT ON main.ci_activity_scan "
        "BEGIN UPDATE ci_activity_scan SET through_id=through_id+1 WHERE id=NEW.id; END;");
    assert(r2_ci_activity_scan_begin(index,&bounds,&scan)==-1 && !scan && sqlite3_get_autocommit(index));
    assert(!scalar(index,"SELECT count(*) FROM ci_activity_scan;"));
    sql(index,"DROP TRIGGER temp.distort_scan_start;");
    assert(r2_ci_activity_scan_begin(index,&bounds,&scan)==0);
    /* A newer activity is beyond this scan's captured high-water bound. */
    sql(source,"INSERT INTO r2_log_events VALUES(5,'e','e',5,1,'media','activity_started','start',NULL,'radio',NULL,0);"
        "INSERT INTO r2_log_activity_sessions(id,activity_key,activity_name,started_utc,started_local,started_epoch,start_monotonic_ms,start_event_id,status) VALUES(9,'radio','radio','e','e',5,5,5,'active');");
    int writes=sqlite3_total_changes(source);
    sql(index,"CREATE TRIGGER block_cursor BEFORE UPDATE ON ci_activity_scan BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_activity_scan_step(index,scan,reader,source)==-1 && scalar(index,"SELECT count(*) FROM ci_activity;")==1);
    assert(r2_ci_activity_scan_read(index,scan,&s)==1 && !s.after && s.excluded_nonpositive==1);
    sql(index,"DROP TRIGGER block_cursor;");
    sql(index,"CREATE TEMP TRIGGER skip_scan AFTER UPDATE OF after_id ON main.ci_activity_scan "
        "BEGIN UPDATE ci_activity_scan SET after_id=through_id,done=1 WHERE id=NEW.id; END;");
    assert(r2_ci_activity_scan_step(index,scan,reader,source)==-1 && sqlite3_get_autocommit(index));
    assert(r2_ci_activity_scan_read(index,scan,&s)==1 && !s.after && !s.done);
    sql(index,"DROP TRIGGER temp.skip_scan;");
    /* All of the captured scan identity participates in the stale check. */
    sql(index,"UPDATE ci_activity_scan SET excluded_nonpositive=2;");
    assert(r2_ci_activity_scan_checkpoint(index,&s,1,0,0)==-1);
    assert(r2_ci_activity_scan_read(index,scan,&s)==1 && !s.after && s.excluded_nonpositive==2);
    sql(index,"UPDATE ci_activity_scan SET excluded_nonpositive=1;");
    assert(sqlite3_close(index)==SQLITE_OK && sqlite3_open(path,&index)==SQLITE_OK && r2_ci_init(index)==0);
    assert(r2_ci_activity_scan_step(index,scan,reader,source)==0 && scalar(index,"SELECT count(*) FROM ci_activity;")==1);
    assert(r2_ci_activity_scan_read(index,scan,&s)==1 && s.after==1);
    assert(r2_ci_activity_scan_step(index,scan,reader,NULL)==-1);
    assert(r2_ci_activity_scan_read(index,scan,&s)==1 && s.after==1);
    sql(index,"CREATE TRIGGER block_gap BEFORE INSERT ON ci_activity_scan_gap BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_activity_scan_step(index,scan,reader,source)==-1 && r2_ci_activity_scan_read(index,scan,&s)==1 && s.after==1);
    sql(index,"DROP TRIGGER block_gap;");
    sql(index,"CREATE TEMP TRIGGER lose_scan_gap AFTER INSERT ON main.ci_activity_scan_gap "
        "BEGIN DELETE FROM ci_activity_scan_gap WHERE scan_id=NEW.scan_id AND native_id=NEW.native_id; END;");
    assert(r2_ci_activity_scan_step(index,scan,reader,source)==-1 && sqlite3_get_autocommit(index));
    assert(r2_ci_activity_scan_read(index,scan,&s)==1 && s.after==1 && !scalar(index,"SELECT count(*) FROM ci_activity_scan_gap;"));
    sql(index,"DROP TRIGGER temp.lose_scan_gap;");
    assert(r2_ci_activity_scan_step(index,scan,reader,source)==0 && scalar(index,"SELECT native_id FROM ci_activity_scan_gap;")==3);
    assert(r2_ci_activity_scan_step(index,scan,reader,source)==1 && scalar(index,"SELECT count(*) FROM ci_activity;")==2);
    assert(r2_ci_activity_scan_read(index,scan,&s)==1 && s.done && s.after==6 && s.excluded_nonpositive==1);
    assert(sqlite3_total_changes(source)==writes);
    /* A corrected prior gap and a closed session behind the cursor appear on rescan. */
    sql(source,"UPDATE r2_log_activity_sessions SET start_event_id=3 WHERE id=3;"
        "UPDATE r2_log_activity_sessions SET ended_utc='b',ended_local='b',ended_epoch=2,end_event_id=2,status='ended',stop_reason='interrupted' WHERE id=1;");
    assert(r2_evidence_read_bounds_sqlite(source,R2_EVIDENCE_ACTIVITY,&bounds)==0 && bounds.through==9);
    int64_t again=0;assert(r2_ci_activity_scan_begin(index,&bounds,&again)==0);
    for(int i=0;i<3;i++) assert(r2_ci_activity_scan_step(index,again,reader,source)==0);
    assert(r2_ci_activity_scan_step(index,again,reader,source)==1 && scalar(index,"SELECT count(*) FROM ci_activity;")==4);
    assert(scalar(index,"SELECT revision FROM ci_activity WHERE session_id=1;")==2);
    assert(scalar(index,"SELECT count(*) FROM ci_activity_scan_gap;")==1);
    int64_t blocked=0;assert(r2_ci_activity_scan_begin(index,&bounds,&blocked)==0);
    sql(source,"UPDATE r2_ci_store_identity SET generation=randomblob(16);");
    assert(r2_ci_activity_scan_step(index,blocked,reader,source)==-1 && r2_ci_activity_scan_read(index,blocked,&s)==1 && !s.after);
    assert(sqlite3_close(source)==SQLITE_OK && sqlite3_close(index)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive bounded activity scan fixture passed.");return 0;
}
