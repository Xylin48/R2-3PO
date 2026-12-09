#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_relation_sqlite.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *context,int64_t id,R2EvidenceRelationBundle *out)
{return r2_evidence_read_relation_bundle_sqlite(context,id,out);}
typedef struct {sqlite3 *writer;int fired;} Change;
static int change_between_reads(unsigned event,void *arg,void *stmt,void *unused)
{
    (void)unused;
    Change *c=arg;
    const char *q=event==SQLITE_TRACE_STMT?sqlite3_sql(stmt):NULL;
    if (!c->fired && q && strstr(q,"FROM main.r2_log_events e")) {
        c->fired=1;
        sql(c->writer,"BEGIN IMMEDIATE; UPDATE r2_log_events SET summary='new start' WHERE id=1;"
            "UPDATE r2_log_links SET from_event_id=2,to_event_id=1,notes='corrected' WHERE id=1; COMMIT;");
    }
    return 0;
}
int main(void)
{
    sqlite3 *source=NULL,*read=NULL,*index=NULL;
    char path[]="/tmp/r2-ci-edge-bundle-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(path,&source)==SQLITE_OK);
    sql(source,"PRAGMA journal_mode=WAL; CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_links(id INTEGER PRIMARY KEY,from_event_id INTEGER,to_event_id INTEGER,relationship TEXT,notes TEXT,created_utc TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'media','activity_started','old start',NULL,'physical',NULL,0),(2,'a','a',2,1,'media','activity_started','virtual',NULL,'virtual',NULL,0);"
        "INSERT INTO r2_log_links VALUES(1,1,2,'physical_and_virtual_views_of_same_session','original','a'),(3,2,2,'related',NULL,'a');");
    assert(sqlite3_open_v2(path,&read,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);
    R2EvidenceRelationBundle b={0};assert(reader(read,1,&b)==1 && !b.edge.page.records);
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    Change c={source,0};assert(sqlite3_trace_v2(read,SQLITE_TRACE_STMT,change_between_reads,&c)==SQLITE_OK);
    assert(reader(read,1,&b)==0 && c.fired && b.refs_valid);
    assert(b.from.page.records->id==1 && b.to.page.records->id==2);
    assert(r2_ci_field_text(&b.from.page.records->fields[R2_EVIDENCE_LOG_SUMMARY],"old start"));
    assert(r2_ci_field_text(&b.edge.page.records->fields[R2_EVIDENCE_LINK_NOTES],"original"));
    assert(sqlite3_open(":memory:",&index)==SQLITE_OK && r2_ci_init(index)==0 && r2_ci_relation_init(index)==0);
    int64_t id=0,again=0;assert(r2_ci_ingest_relation_bundle(index,&b,&id)==0 && id>0);
    r2_evidence_relation_bundle_release(&b);
    assert(sqlite3_trace_v2(read,0,NULL,NULL)==SQLITE_OK);
    R2CIResolvedRelation view={0};assert(r2_ci_resolve_relation_bundle(index,id,reader,read,&view)==1 && view.edge_status==R2_CI_INVALID && !view.edge.page.records);
    r2_ci_resolved_relation_release(&view);
    assert(reader(read,1,&b)==0 && b.from.page.records->id==2 && b.to.page.records->id==1);
    assert(r2_ci_field_text(&b.to.page.records->fields[R2_EVIDENCE_LOG_SUMMARY],"new start"));
    assert(r2_ci_ingest_relation_bundle(index,&b,&again)==0 && again==id);
    r2_evidence_relation_bundle_release(&b);
    assert(r2_ci_resolve_relation_bundle(index,id,reader,read,&view)==1 && view.edge_status==R2_CI_RESOLVED && view.from_status==R2_CI_RESOLVED && view.to_status==R2_CI_RESOLVED);
    assert(r2_ci_field_text(&view.edge.page.records->fields[R2_EVIDENCE_LINK_NOTES],"corrected"));
    r2_ci_resolved_relation_release(&view);
    assert(r2_evidence_read_relation_next_sqlite(read,0,3,&b)==0 && b.edge.page.has_more && b.edge.page.next_after_id==1);
    r2_evidence_relation_bundle_release(&b);
    assert(r2_evidence_read_relation_next_sqlite(read,1,3,&b)==0 && !b.edge.page.has_more && b.from.page.records->id==2 && b.to.page.records->id==2);
    r2_evidence_relation_bundle_release(&b);
    sql(source,"DELETE FROM r2_log_events WHERE id=1;");
    assert(r2_ci_resolve_relation_bundle(index,id,reader,read,&view)==1 && view.to_status==R2_CI_MISSING && !view.edge.page.records && !view.from.page.records);
    r2_ci_resolved_relation_release(&view);
    sql(source,"UPDATE r2_log_links SET from_event_id=0 WHERE id=1;");
    assert(reader(read,1,&b)==0 && !b.refs_valid && b.edge.page.count==1);
    r2_evidence_relation_bundle_release(&b);
    sql(source,"DELETE FROM r2_log_links WHERE id=1;");
    assert(r2_ci_resolve_relation_bundle(index,id,reader,read,&view)==1 && view.edge_status==R2_CI_MISSING);
    r2_ci_resolved_relation_release(&view);
    sql(read,"BEGIN;");assert(reader(read,3,&b)==-1 && !sqlite3_get_autocommit(read));sql(read,"ROLLBACK;");
    sql(source,"UPDATE r2_ci_store_identity SET generation=randomblob(16);");
    assert(r2_ci_resolve_relation_bundle(index,id,reader,read,&view)==1 && view.edge_status==R2_CI_GENERATION_CHANGED);
    r2_ci_resolved_relation_release(&view);
    assert(sqlite3_close(index)==SQLITE_OK && sqlite3_close(read)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive atomic relation bundle fixture passed.");return 0;
}
