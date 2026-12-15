#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_activity_sqlite.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *p)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,p);}
static void get(sqlite3 *db,R2EvidenceOwner owner,int64_t id,R2EvidenceScopedPage *p)
{assert(reader(db,owner,id-1,id,1,p)==0 && p->page.count==1);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(r2_ci_scalar(db,s,&n)==0);return n;}
int main(void)
{
    sqlite3 *source=NULL,*index=NULL;
    char path[]="/tmp/r2-ci-activity-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK);
    sql(source,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_activity_sessions(id INTEGER PRIMARY KEY,activity_key TEXT,activity_name TEXT,started_utc TEXT,started_local TEXT,started_epoch INTEGER,start_monotonic_ms INTEGER,ended_utc TEXT,ended_local TEXT,ended_epoch INTEGER,duration_ms INTEGER,last_verified_state TEXT,stop_reason TEXT,start_event_id INTEGER,end_event_id INTEGER,status TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'media','activity_started','start',NULL,'tv',NULL,0),"
        "(2,'b','b',2,1,'media','activity_ended','end',NULL,'tv',NULL,0),"
        "(3,'c','c',3,1,'media','activity_started','start',NULL,'tv',NULL,0);"
        "INSERT INTO r2_log_activity_sessions(id,activity_key,activity_name,started_utc,started_local,started_epoch,start_monotonic_ms,start_event_id,status) VALUES(1,'tv','TV','a','a',1,1,1,'active'),(2,'tv','TV','c','c',3,3,3,'active');");
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    assert(sqlite3_open(path,&index)==SQLITE_OK && r2_ci_init(index)==0 && r2_ci_activity_init(index)==0);
    R2EvidenceScopedPage a={0},b={0},start={0},end={0},other={0};
    get(source,R2_EVIDENCE_ACTIVITY,1,&a);get(source,R2_EVIDENCE_LIFE_LOG,1,&start);
    get(source,R2_EVIDENCE_ACTIVITY,2,&other);get(source,R2_EVIDENCE_LIFE_LOG,3,&b);
    int64_t id=0,id2=0,retry=0;int writes=sqlite3_total_changes(source);
    assert(r2_ci_ingest_activity(index,&a,&b,NULL,&retry)==-1 && !retry);
    sql(index,"CREATE TEMP TRIGGER distort_activity_insert AFTER INSERT ON main.ci_activity "
        "BEGIN UPDATE ci_activity SET revision=7 WHERE id=NEW.id; END;");
    assert(r2_ci_ingest_activity(index,&a,&start,NULL,&id)==-1 && !id && sqlite3_get_autocommit(index));
    assert(!scalar(index,"SELECT count(*) FROM ci_ref;") && !scalar(index,"SELECT count(*) FROM ci_activity;"));
    sql(index,"DROP TRIGGER temp.distort_activity_insert;");
    assert(r2_ci_ingest_activity(index,&a,&start,NULL,&id)==0 && id>0);
    int changes=sqlite3_total_changes(index);
    assert(r2_ci_ingest_activity(index,&a,&start,NULL,&retry)==0 && retry==id && sqlite3_total_changes(index)==changes);
    assert(r2_ci_ingest_activity(index,&other,&b,NULL,&id2)==0 && id2!=id);
    assert(sqlite3_total_changes(source)==writes);
    R2CIResolvedActivity view={0};assert(r2_ci_resolve_activity(index,id,reader,source,&view)==1 && view.session_status==R2_CI_RESOLVED && !view.episode.ended);
    r2_ci_resolved_activity_release(&view);
    sql(source,"UPDATE r2_log_activity_sessions SET ended_utc='b',ended_local='b',ended_epoch=2,duration_ms=1000,last_verified_state='paused at scene',stop_reason='interrupted',end_event_id=2,status='ended' WHERE id=1;");
    assert(r2_ci_resolve_activity(index,id,reader,source,&view)==1 && view.session_status==R2_CI_INVALID && !view.session.page.records);
    r2_ci_resolved_activity_release(&view);
    R2EvidenceScopedPage closed={0};get(source,R2_EVIDENCE_ACTIVITY,1,&closed);get(source,R2_EVIDENCE_LIFE_LOG,2,&end);
    sql(index,"CREATE TRIGGER stop_close BEFORE UPDATE ON ci_activity BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_ingest_activity(index,&closed,&start,&end,&retry)==-1 && !retry);
    assert(scalar(index,"SELECT count(*) FROM ci_ref;")==2);
    sql(index,"DROP TRIGGER stop_close;");
    R2CIActivity stored={0};
    sql(index,"CREATE TEMP TRIGGER distort_activity_close AFTER UPDATE OF end_ref ON main.ci_activity "
        "BEGIN UPDATE ci_activity SET revision=revision+1 WHERE id=NEW.id; END;");
    assert(r2_ci_ingest_activity(index,&closed,&start,&end,&retry)==-1 && !retry && sqlite3_get_autocommit(index));
    assert(scalar(index,"SELECT count(*) FROM ci_ref;")==2 && r2_ci_read_activity(index,id,&stored)==1 && !stored.ended && stored.revision==1);
    sql(index,"DROP TRIGGER temp.distort_activity_close;");
    sql(index,"CREATE TEMP TRIGGER replace_activity_id AFTER UPDATE OF end_ref ON main.ci_activity "
        "BEGIN UPDATE ci_activity SET id=id+100 WHERE id=NEW.id; END;");
    assert(r2_ci_ingest_activity(index,&closed,&start,&end,&retry)==-1 && !retry && sqlite3_get_autocommit(index));
    assert(scalar(index,"SELECT count(*) FROM ci_ref;")==2 && r2_ci_read_activity(index,id,&stored)==1 && !stored.ended && stored.revision==1);
    sql(index,"DROP TRIGGER temp.replace_activity_id;");
    sql(index,"UPDATE ci_activity SET revision=9223372036854775807 WHERE session_id=1;");
    changes=sqlite3_total_changes(index);
    assert(r2_ci_ingest_activity(index,&a,&start,NULL,&retry)==0 && retry==id && sqlite3_total_changes(index)==changes);
    assert(r2_ci_ingest_activity(index,&closed,&start,&end,&retry)==-1 && !retry && sqlite3_get_autocommit(index));
    assert(scalar(index,"SELECT count(*) FROM ci_ref;")==2 && r2_ci_read_activity(index,id,&stored)==1 && !stored.ended && stored.revision==INT64_MAX);
    sql(index,"UPDATE ci_activity SET revision=1 WHERE session_id=1;");
    /* A session first observed after closure starts at revision one. */
    sqlite3 *late=NULL;int64_t late_id=0;
    assert(sqlite3_open(":memory:",&late)==SQLITE_OK && r2_ci_init(late)==0 && r2_ci_activity_init(late)==0);
    assert(r2_ci_ingest_activity(late,&closed,&start,&end,&late_id)==0 && late_id>0);
    assert(r2_ci_read_activity(late,late_id,&stored)==1 && stored.ended && stored.revision==1);
    changes=sqlite3_total_changes(late);
    assert(r2_ci_ingest_activity(late,&closed,&start,&end,&retry)==0 && retry==late_id && sqlite3_total_changes(late)==changes);
    assert(sqlite3_close(late)==SQLITE_OK);
    assert(r2_ci_ingest_activity(index,&closed,&start,&end,&retry)==0 && retry==id);
    assert(r2_ci_read_activity(index,id,&stored)==1 && stored.ended && stored.revision==2 && stored.end.id==2);
    assert(r2_ci_ingest_activity(index,&a,&start,NULL,&retry)==-1 && !retry);
    changes=sqlite3_total_changes(index);
    assert(r2_ci_ingest_activity(index,&closed,&start,&end,&retry)==0 && retry==id && sqlite3_total_changes(index)==changes);
    assert(sqlite3_close(index)==SQLITE_OK && sqlite3_open(path,&index)==SQLITE_OK && r2_ci_init(index)==0 && r2_ci_activity_init(index)==0);
    assert(r2_ci_resolve_activity(index,id,reader,source,&view)==1 && view.session_status==R2_CI_RESOLVED && view.episode.ended && view.episode.revision==2);
    assert(r2_ci_field_text(&view.session.page.records->fields[R2_EVIDENCE_ACTIVITY_STOP_REASON],"interrupted"));
    assert(r2_ci_field_text(&view.session.page.records->fields[R2_EVIDENCE_ACTIVITY_CHECKPOINT],"paused at scene"));
    r2_ci_resolved_activity_release(&view);
    sql(source,"INSERT INTO r2_log_activity_sessions SELECT 9,activity_key,activity_name,started_utc,started_local,started_epoch,start_monotonic_ms,ended_utc,ended_local,ended_epoch,duration_ms,last_verified_state,stop_reason,start_event_id,end_event_id,status FROM r2_log_activity_sessions WHERE id=1;");
    assert(r2_ci_resolve_activity(index,id,reader,source,&view)==1 && view.session_status==R2_CI_INVALID && !view.session.page.records);
    r2_ci_resolved_activity_release(&view);
    sql(source,"DELETE FROM r2_log_activity_sessions WHERE id=9; DELETE FROM r2_log_events WHERE id=2;");
    assert(r2_ci_resolve_activity(index,id,reader,source,&view)==1 && view.end_status==R2_CI_MISSING && !view.session.page.records);
    r2_ci_resolved_activity_release(&view);
    r2_evidence_scoped_release(&a);r2_evidence_scoped_release(&b);r2_evidence_scoped_release(&start);r2_evidence_scoped_release(&end);r2_evidence_scoped_release(&other);r2_evidence_scoped_release(&closed);
    assert(sqlite3_close(index)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive activity lifecycle fixture passed.");return 0;
}
