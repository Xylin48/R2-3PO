#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_activity_sqlite.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *context,int64_t id,R2EvidenceActivityBundle *out)
{return r2_evidence_read_activity_bundle_sqlite(context,id,out);}
typedef struct {sqlite3 *writer;int fired;} Change;
static int change_between_reads(unsigned event,void *arg,void *stmt,void *unused)
{
    (void)unused;
    Change *c=arg;
    const char *q=event==SQLITE_TRACE_STMT?sqlite3_sql(stmt):NULL;
    if (!c->fired && q && strstr(q,"FROM main.r2_log_events e")) {
        c->fired=1;
        sql(c->writer,"BEGIN IMMEDIATE; UPDATE r2_log_events SET summary='new start' WHERE id=1;"
            "UPDATE r2_log_activity_sessions SET activity_name='new name',status='ended',ended_utc='b',ended_local='b',ended_epoch=2,end_event_id=2 WHERE id=1; COMMIT;");
    }
    return 0;
}
int main(void)
{
    sqlite3 *source=NULL,*read=NULL,*index=NULL;
    char path[]="/tmp/r2-ci-bundle-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(path,&source)==SQLITE_OK);
    sql(source,"PRAGMA journal_mode=WAL; CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_activity_sessions(id INTEGER PRIMARY KEY,activity_key TEXT,activity_name TEXT,started_utc TEXT,started_local TEXT,started_epoch INTEGER,start_monotonic_ms INTEGER,ended_utc TEXT,ended_local TEXT,ended_epoch INTEGER,duration_ms INTEGER,last_verified_state TEXT,stop_reason TEXT,start_event_id INTEGER,end_event_id INTEGER,status TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'media','activity_started','old start',NULL,'tv',NULL,0),(2,'b','b',2,1,'media','activity_ended','end',NULL,'tv',NULL,0);"
        "INSERT INTO r2_log_activity_sessions(id,activity_key,activity_name,started_utc,started_local,started_epoch,start_monotonic_ms,start_event_id,status) VALUES(1,'tv','old name','a','a',1,1,1,'active');");
    assert(sqlite3_open_v2(path,&read,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);
    R2EvidenceActivityBundle b={0};assert(reader(read,1,&b)==1 && !b.session.page.records);
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    Change c={source,0};assert(sqlite3_trace_v2(read,SQLITE_TRACE_STMT,change_between_reads,&c)==SQLITE_OK);
    assert(reader(read,1,&b)==0 && c.fired && b.refs_valid && !b.has_end);
    assert(r2_ci_field_text(&b.session.page.records->fields[R2_EVIDENCE_ACTIVITY_NAME],"old name"));
    assert(r2_ci_field_text(&b.start.page.records->fields[R2_EVIDENCE_LOG_SUMMARY],"old start"));
    assert(sqlite3_get_autocommit(read));
    assert(sqlite3_open(":memory:",&index)==SQLITE_OK && r2_ci_init(index)==0 && r2_ci_activity_init(index)==0);
    int64_t id=0,again=0;assert(r2_ci_ingest_activity_bundle(index,&b,&id)==0 && id>0);
    r2_evidence_activity_bundle_release(&b);
    assert(sqlite3_trace_v2(read,0,NULL,NULL)==SQLITE_OK);
    R2CIResolvedActivity view={0};assert(r2_ci_resolve_activity_bundle(index,id,reader,read,&view)==1 && view.session_status==R2_CI_INVALID && !view.session.page.records);
    r2_ci_resolved_activity_release(&view);
    assert(reader(read,1,&b)==0 && b.refs_valid && b.has_end && b.end.page.count==1);
    assert(r2_ci_field_text(&b.session.page.records->fields[R2_EVIDENCE_ACTIVITY_NAME],"new name"));
    assert(r2_ci_field_text(&b.start.page.records->fields[R2_EVIDENCE_LOG_SUMMARY],"new start"));
    assert(r2_ci_ingest_activity_bundle(index,&b,&again)==0 && again==id);
    r2_evidence_activity_bundle_release(&b);
    assert(r2_ci_resolve_activity_bundle(index,id,reader,read,&view)==1 && view.session_status==R2_CI_RESOLVED && view.start_status==R2_CI_RESOLVED && view.end_status==R2_CI_RESOLVED && view.episode.ended);
    r2_ci_resolved_activity_release(&view);
    /* Each boundary independently rejects another session's reference. */
    sql(source,"INSERT INTO r2_log_activity_sessions(id,start_event_id) VALUES(2,1);");
    assert(reader(read,1,&b)==0 && b.session.page.count==1 && !b.refs_valid &&
        !b.start.page.records && !b.end.page.records);
    r2_evidence_activity_bundle_release(&b);
    sql(source,"UPDATE r2_log_activity_sessions SET start_event_id=3,end_event_id=2 WHERE id=2;");
    assert(reader(read,1,&b)==0 && b.session.page.count==1 && !b.refs_valid &&
        !b.start.page.records && !b.end.page.records);
    r2_evidence_activity_bundle_release(&b);
    sql(source,"DELETE FROM r2_log_activity_sessions WHERE id=2;");

    sql(source,"DELETE FROM r2_log_events WHERE id=2;");
    assert(r2_ci_resolve_activity_bundle(index,id,reader,read,&view)==1 && view.end_status==R2_CI_MISSING && !view.start.page.records);
    r2_ci_resolved_activity_release(&view);
    sql(source,"UPDATE r2_log_activity_sessions SET start_event_id=0 WHERE id=1;");
    assert(reader(read,1,&b)==0 && !b.refs_valid && b.session.page.count==1);
    assert(r2_ci_ingest_activity_bundle(index,&b,&again)==-1 && !again);
    r2_evidence_activity_bundle_release(&b);
    assert(reader(read,9,&b)==0 && !b.session.page.count && r2_evidence_generation_valid(&b.session.generation));
    r2_evidence_activity_bundle_release(&b);
    sql(read,"BEGIN;");assert(reader(read,1,&b)==-1 && !sqlite3_get_autocommit(read));sql(read,"ROLLBACK;");
    sql(source,"UPDATE r2_ci_store_identity SET generation=randomblob(16);");
    assert(r2_ci_resolve_activity_bundle(index,id,reader,read,&view)==1 && view.session_status==R2_CI_GENERATION_CHANGED && !view.session.page.records);
    r2_ci_resolved_activity_release(&view);
    assert(sqlite3_close(index)==SQLITE_OK && sqlite3_close(read)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive atomic activity bundle fixture passed.");return 0;
}
