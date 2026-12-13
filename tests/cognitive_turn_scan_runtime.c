#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_turn_scan.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(r2_ci_scalar(db,s,&n)==0);return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *p)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,p);}
int main(void)
{
    sqlite3 *source=NULL,*index=NULL;
    char path[]="/tmp/r2-ci-scan-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK);
    sql(source,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0),"
        "(3,'a','a',1,1,'system','startup','preview',NULL,'core',NULL,0),"
        "(4,'a','a',1,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0),"
        "(6,'a','a',1,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'hello','reply'),(6,'hello','reply');");
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    assert(sqlite3_open(path,&index)==SQLITE_OK && r2_ci_init(index)==0 && r2_ci_turn_scan_init(index)==0);
    int64_t scan=0;R2CITurnScan s={0};
    const char *range_faults[]={
        "UPDATE ci_turn_scan SET after_id=through_id,done=1 WHERE id=new.id;",
        "UPDATE ci_turn_scan SET through_id=through_id+1 WHERE id=new.id;",
        "UPDATE ci_turn_scan SET generation=randomblob(16) WHERE id=new.id;",
        "INSERT INTO ci_turn_scan_queue VALUES(new.id,randomblob(16));"
    };
    for(size_t i=0;i<sizeof(range_faults)/sizeof(range_faults[0]);i++) {
        char *trigger=sqlite3_mprintf("CREATE TEMP TRIGGER distort_range AFTER INSERT ON main.ci_turn_scan BEGIN %s END;",range_faults[i]);
        assert(trigger);sql(index,trigger);sqlite3_free(trigger);
        assert(r2_ci_turn_scan_begin(index,&g,7,&scan)==-1 && !scan && sqlite3_get_autocommit(index) &&
            !scalar(index,"SELECT count(*) FROM ci_turn_scan;") && !scalar(index,"SELECT count(*) FROM ci_turn_scan_queue;"));
        sql(index,"DROP TRIGGER temp.distort_range;");
    }
    sql(index,"CREATE TEMP TRIGGER distort_bound_range AFTER INSERT ON main.ci_turn_scan_queue "
        "BEGIN UPDATE ci_turn_scan SET after_id=through_id,done=1 WHERE id=new.scan_id; END;");
    assert(r2_ci_turn_scan_begin_mode(index,&g,7,&g,&scan)==-1 && !scan &&
        !scalar(index,"SELECT count(*) FROM ci_turn_scan;") && !scalar(index,"SELECT count(*) FROM ci_turn_scan_queue;"));
    sql(index,"DROP TRIGGER temp.distort_bound_range;");
    assert(r2_ci_turn_scan_begin(index,&g,7,&scan)==0);
    int writes=sqlite3_total_changes(source);
    /* Force interruption after durable episode ingestion, before cursor commit. */
    sql(index,"CREATE TRIGGER block_cursor BEFORE UPDATE ON ci_turn_scan BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_turn_scan_step(index,scan,reader,source)==-1 && scalar(index,"SELECT count(*) FROM ci_episode;")==1);
    assert(r2_ci_turn_scan_read(index,scan,&s)==1 && s.after==0 && !s.done);
    sql(index,"DROP TRIGGER block_cursor;");
    sql(index,"CREATE TEMP TRIGGER skip_cursor AFTER UPDATE OF after_id ON main.ci_turn_scan "
        "BEGIN UPDATE ci_turn_scan SET after_id=through_id,done=1 WHERE id=new.id; END;");
    assert(r2_ci_turn_scan_step(index,scan,reader,source)==-1 && sqlite3_get_autocommit(index) &&
        r2_ci_turn_scan_read(index,scan,&s)==1 && s.after==0 && !s.done && s.through==7 &&
        scalar(index,"SELECT count(*) FROM ci_episode;")==1);
    sql(index,"DROP TRIGGER temp.skip_cursor;");
    assert(sqlite3_close(index)==SQLITE_OK && sqlite3_open(path,&index)==SQLITE_OK && r2_ci_init(index)==0);
    assert(r2_ci_turn_scan_step(index,scan,reader,source)==0 && scalar(index,"SELECT count(*) FROM ci_episode;")==1);
    assert(r2_ci_turn_scan_read(index,scan,&s)==1 && s.after==1);
    assert(r2_ci_turn_scan_step(index,scan,reader,NULL)==-1);
    assert(r2_ci_turn_scan_read(index,scan,&s)==1 && s.after==1);
    assert(r2_ci_turn_scan_step(index,scan,reader,source)==0);
    assert(r2_ci_turn_scan_read(index,scan,&s)==1 && s.after==3);
    sql(index,"CREATE TRIGGER block_gap BEFORE INSERT ON ci_turn_scan_gap BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_turn_scan_step(index,scan,reader,source)==-1);
    assert(r2_ci_turn_scan_read(index,scan,&s)==1 && s.after==3);
    sql(index,"DROP TRIGGER block_gap;");
    const char *gap_faults[]={
        "DELETE FROM ci_turn_scan_gap WHERE scan_id=new.scan_id AND native_id=new.native_id;",
        "UPDATE ci_turn_scan_gap SET native_id=5 WHERE scan_id=new.scan_id AND native_id=new.native_id;",
        "UPDATE ci_turn_scan_gap SET repaired_job=999 WHERE scan_id=new.scan_id AND native_id=new.native_id;",
        "UPDATE ci_turn_scan SET after_id=through_id,done=1 WHERE id=new.scan_id;"
    };
    for(size_t i=0;i<sizeof(gap_faults)/sizeof(gap_faults[0]);i++) {
        char *trigger=sqlite3_mprintf("CREATE TEMP TRIGGER distort_gap AFTER INSERT ON main.ci_turn_scan_gap BEGIN %s END;",gap_faults[i]);
        assert(trigger);sql(index,trigger);sqlite3_free(trigger);
        assert(r2_ci_turn_scan_step(index,scan,reader,source)==-1 && sqlite3_get_autocommit(index) &&
            r2_ci_turn_scan_read(index,scan,&s)==1 && s.after==3 && !s.done &&
            !scalar(index,"SELECT count(*) FROM ci_turn_scan_gap;"));
        sql(index,"DROP TRIGGER temp.distort_gap;");
    }
    assert(r2_ci_turn_scan_step(index,scan,reader,source)==0 && scalar(index,"SELECT native_id FROM ci_turn_scan_gap;")==4);
    assert(r2_ci_turn_scan_step(index,scan,reader,source)==1 && scalar(index,"SELECT count(*) FROM ci_episode;")==2);
    assert(r2_ci_turn_scan_read(index,scan,&s)==1 && s.after==7 && s.done);
    assert(sqlite3_total_changes(source)==writes);
    assert(r2_ci_turn_scan_step(index,scan,reader,NULL)==1); /* already examined, not fresh coverage */
    sql(source,"INSERT INTO r2_log_pending_conversations VALUES(4,'fixed','reply');");
    int64_t rescan=0;assert(r2_ci_turn_scan_begin(index,&g,7,&rescan)==0 && rescan!=scan);
    for(int i=0;i<3;i++) assert(r2_ci_turn_scan_step(index,rescan,reader,source)==0);
    assert(r2_ci_turn_scan_step(index,rescan,reader,source)==1 && scalar(index,"SELECT count(*) FROM ci_episode;")==3);
    assert(scalar(index,"SELECT count(*) FROM ci_turn_scan_gap;")==1);
    int64_t old=0;assert(r2_ci_turn_scan_begin(index,&g,10,&old)==0);
    sql(source,"UPDATE r2_ci_store_identity SET generation=randomblob(16);");
    assert(r2_ci_turn_scan_step(index,old,reader,source)==-1 && r2_ci_turn_scan_read(index,old,&s)==1 && s.after==0);
    assert(sqlite3_close(source)==SQLITE_OK && sqlite3_close(index)==SQLITE_OK && unlink(path)==0);
    /* Pre-extension direct-scan databases have neither queue-mode nor
       repaired_job metadata. Keep their standalone cursor contract. */
    assert(sqlite3_open(":memory:",&index)==SQLITE_OK && !r2_ci_init(index));
    sql(index,"CREATE TABLE ci_turn_scan(id INTEGER PRIMARY KEY AUTOINCREMENT,generation BLOB NOT NULL,"
        "through_id INTEGER NOT NULL,after_id INTEGER NOT NULL,done INTEGER NOT NULL);"
        "CREATE TABLE ci_turn_scan_gap(scan_id INTEGER,native_id INTEGER,reason INTEGER,PRIMARY KEY(scan_id,native_id));"
        "BEGIN IMMEDIATE;");
    assert(!r2_ci_turn_scan_begin_range_tx(index,&g,3,7,NULL,&scan) && !r2_ci_finish(index,1));
    assert(r2_ci_turn_scan_read(index,scan,&s)==1 && s.after==3 && s.through==7 && !s.done);
    assert(!r2_ci_turn_scan_checkpoint(index,&s,4,0,4) &&
        scalar(index,"SELECT native_id FROM ci_turn_scan_gap;")==4);
    assert(r2_ci_turn_scan_read(index,scan,&s)==1 && s.after==4 && !s.done);
    assert(!r2_ci_turn_scan_checkpoint(index,&s,7,1,0) &&
        r2_ci_turn_scan_read(index,scan,&s)==1 && s.done);
    sql(index,"UPDATE ci_turn_scan SET done=4294967297;");
    assert(r2_ci_turn_scan_read(index,scan,&s)==-1 && !s.id);
    assert(!sqlite3_close(index));
    puts("Cognitive bounded turn scan fixture passed.");return 0;
}
