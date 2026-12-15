#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_relation_scan.h"
#include "r2_ci_episode_join.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(r2_ci_scalar(db,s,&n)==0);return n;}
static int reader(void *ctx,int64_t after,int64_t through,R2EvidenceRelationBundle *out)
{return r2_evidence_read_relation_next_sqlite(ctx,after,through,out);}
int main(void)
{
    sqlite3 *source=NULL,*index=NULL;
    char path[]="/tmp/r2-ci-relation-scan-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK);
    sql(source,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_links(id INTEGER PRIMARY KEY,from_event_id INTEGER,to_event_id INTEGER,relationship TEXT,notes TEXT,created_utc TEXT);"
        "CREATE TABLE r2_log_activity_sessions(id INTEGER PRIMARY KEY,activity_key TEXT,activity_name TEXT,started_utc TEXT,started_local TEXT,started_epoch INTEGER,start_monotonic_ms INTEGER,ended_utc TEXT,ended_local TEXT,ended_epoch INTEGER,duration_ms INTEGER,last_verified_state TEXT,stop_reason TEXT,start_event_id INTEGER,end_event_id INTEGER,status TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),"
        "(2,'b','b',2,1,'media','activity_started','start',NULL,'tv',NULL,0),"
        "(3,'c','c',3,1,'media','activity_ended','end',NULL,'tv',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'hello','reply');"
        "INSERT INTO r2_log_activity_sessions VALUES(1,'tv','TV','b','b',2,2,'c','c',3,1000,'checkpoint','interrupted',2,3,'ended');"
        "INSERT INTO r2_log_links VALUES(-1,1,2,'legacy',NULL,'a'),(1,1,2,'related',NULL,'a'),(3,3,99,'related',NULL,'a'),(6,3,1,'related',NULL,'a');");
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    R2EvidenceBounds bounds={0};assert(r2_evidence_read_bounds_sqlite(source,R2_EVIDENCE_LIFE_LINK,&bounds)==0 && bounds.through==6 && bounds.excluded_nonpositive==1);
    assert(sqlite3_open(path,&index)==SQLITE_OK && r2_ci_init(index)==0 && r2_ci_relation_init(index)==0 && r2_ci_activity_init(index)==0 && r2_ci_relation_scan_init(index)==0);
    int64_t scan=0;R2CIRelationScan s={0};
    sql(index,"CREATE TEMP TRIGGER distort_scan_start AFTER INSERT ON main.ci_relation_scan "
        "BEGIN UPDATE ci_relation_scan SET through_id=through_id+1 WHERE id=NEW.id; END;");
    assert(r2_ci_relation_scan_begin(index,&bounds,&scan)==-1 && !scan && sqlite3_get_autocommit(index));
    assert(!scalar(index,"SELECT count(*) FROM ci_relation_scan;"));
    sql(index,"DROP TRIGGER temp.distort_scan_start;");
    assert(r2_ci_relation_scan_begin(index,&bounds,&scan)==0);
    sql(source,"INSERT INTO r2_log_links VALUES(9,2,2,'self',NULL,'a');");
    int writes=sqlite3_total_changes(source);
    sql(index,"CREATE TRIGGER block_cursor BEFORE UPDATE ON ci_relation_scan BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_relation_scan_step(index,scan,reader,source)==-1 && scalar(index,"SELECT count(*) FROM ci_relation;")==1);
    assert(r2_ci_relation_scan_read(index,scan,&s)==1 && !s.after && s.excluded_nonpositive==1);
    sql(index,"DROP TRIGGER block_cursor;");
    sql(index,"CREATE TEMP TRIGGER skip_scan AFTER UPDATE OF after_id ON main.ci_relation_scan "
        "BEGIN UPDATE ci_relation_scan SET after_id=through_id,done=1 WHERE id=NEW.id; END;");
    assert(r2_ci_relation_scan_step(index,scan,reader,source)==-1 && sqlite3_get_autocommit(index));
    assert(r2_ci_relation_scan_read(index,scan,&s)==1 && !s.after && !s.done);
    sql(index,"DROP TRIGGER temp.skip_scan;");
    /* All of the captured scan identity participates in the stale check. */
    sql(index,"UPDATE ci_relation_scan SET excluded_nonpositive=2;");
    assert(r2_ci_relation_scan_checkpoint(index,&s,1,0,0)==-1);
    assert(r2_ci_relation_scan_read(index,scan,&s)==1 && !s.after && s.excluded_nonpositive==2);
    sql(index,"UPDATE ci_relation_scan SET excluded_nonpositive=1;");
    assert(sqlite3_close(index)==SQLITE_OK && sqlite3_open(path,&index)==SQLITE_OK && r2_ci_init(index)==0);
    assert(r2_ci_relation_scan_step(index,scan,reader,source)==0 && scalar(index,"SELECT count(*) FROM ci_relation;")==1);
    assert(r2_ci_relation_scan_read(index,scan,&s)==1 && s.after==1);
    assert(r2_ci_relation_scan_step(index,scan,reader,NULL)==-1);
    sql(index,"CREATE TRIGGER block_gap BEFORE INSERT ON ci_relation_scan_gap BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_relation_scan_step(index,scan,reader,source)==-1 && r2_ci_relation_scan_read(index,scan,&s)==1 && s.after==1);
    sql(index,"DROP TRIGGER block_gap;");
    sql(index,"CREATE TEMP TRIGGER lose_scan_gap AFTER INSERT ON main.ci_relation_scan_gap "
        "BEGIN DELETE FROM ci_relation_scan_gap WHERE scan_id=NEW.scan_id AND native_id=NEW.native_id; END;");
    assert(r2_ci_relation_scan_step(index,scan,reader,source)==-1 && sqlite3_get_autocommit(index));
    assert(r2_ci_relation_scan_read(index,scan,&s)==1 && s.after==1 && !scalar(index,"SELECT count(*) FROM ci_relation_scan_gap;"));
    sql(index,"DROP TRIGGER temp.lose_scan_gap;");
    assert(r2_ci_relation_scan_step(index,scan,reader,source)==0 && scalar(index,"SELECT native_id FROM ci_relation_scan_gap;")==3);
    assert(r2_ci_relation_scan_step(index,scan,reader,source)==1 && scalar(index,"SELECT count(*) FROM ci_relation;")==2);
    assert(r2_ci_relation_scan_read(index,scan,&s)==1 && s.done && s.after==6);
    int64_t edge=scalar(index,"SELECT id FROM ci_ref WHERE owner=6 AND native_id=1;");
    R2CIEpisodeJoin j={0};assert(r2_ci_join_episode_relation(index,edge,&j)==1 && j.from_count==0 && j.to_count==0);
    R2EvidenceScopedPage p={0};R2EvidenceActivityBundle b={0};int64_t turn=0,activity=0;
    assert(r2_evidence_read_scoped_sqlite(source,R2_EVIDENCE_LIFE_LOG,0,1,1,&p)==0);
    assert(r2_ci_ingest_turn(index,&p,NULL,&turn)==0);
    assert(r2_evidence_read_activity_bundle_sqlite(source,1,&b)==0);
    assert(r2_ci_ingest_activity_bundle(index,&b,&activity)==0 && activity==turn);
    r2_evidence_scoped_release(&p);r2_evidence_activity_bundle_release(&b);
    assert(r2_ci_join_episode_relation(index,edge,&j)==1 && j.from_count==1 && j.to_count==1);
    assert(j.from[0].id==turn && j.from[0].kind==R2_CI_EPISODE_TURN && j.from[0].role==R2_CI_BOUNDARY_TURN);
    assert(j.to[0].id==activity && j.to[0].kind==R2_CI_EPISODE_ACTIVITY && j.to[0].role==R2_CI_BOUNDARY_START);
    int64_t edge6=scalar(index,"SELECT id FROM ci_ref WHERE owner=6 AND native_id=6;");
    assert(r2_ci_join_episode_relation(index,edge6,&j)==1 && j.from[0].role==R2_CI_BOUNDARY_END && j.to[0].kind==R2_CI_EPISODE_TURN);
    assert(sqlite3_total_changes(source)==writes);
    sql(source,"UPDATE r2_log_links SET from_event_id=2,to_event_id=1 WHERE id=1; UPDATE r2_log_links SET to_event_id=2 WHERE id=3;");
    assert(r2_evidence_read_bounds_sqlite(source,R2_EVIDENCE_LIFE_LINK,&bounds)==0 && bounds.through==9);
    int64_t again=0;assert(r2_ci_relation_scan_begin(index,&bounds,&again)==0);
    for(int i=0;i<3;i++) assert(r2_ci_relation_scan_step(index,again,reader,source)==0);
    assert(r2_ci_relation_scan_step(index,again,reader,source)==1 && scalar(index,"SELECT count(*) FROM ci_relation;")==4);
    assert(r2_ci_join_episode_relation(index,edge,&j)==1 && j.from[0].kind==R2_CI_EPISODE_ACTIVITY && j.to[0].kind==R2_CI_EPISODE_TURN);
    assert(scalar(index,"SELECT count(*) FROM ci_relation_scan_gap;")==1);
    int64_t blocked=0;assert(r2_ci_relation_scan_begin(index,&bounds,&blocked)==0);
    sql(source,"UPDATE r2_ci_store_identity SET generation=randomblob(16);");
    assert(r2_ci_relation_scan_step(index,blocked,reader,source)==-1 && r2_ci_relation_scan_read(index,blocked,&s)==1 && !s.after);
    assert(sqlite3_close(source)==SQLITE_OK && sqlite3_close(index)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive historical relation and typed episode join fixture passed.");return 0;
}
