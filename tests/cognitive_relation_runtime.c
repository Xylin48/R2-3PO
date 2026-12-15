#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_relation_sqlite.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(r2_ci_scalar(db,s,&n)==0);return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *p)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,p);}
static void get(sqlite3 *db,R2EvidenceOwner owner,int64_t id,R2EvidenceScopedPage *p)
{assert(reader(db,owner,id-1,id,1,p)==0 && p->page.count==1);}
int main(void)
{
    sqlite3 *source=NULL,*index=NULL;
    char path[]="/tmp/r2-ci-rel-XXXXXX";
    int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK);
    sql(source,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_links(id INTEGER PRIMARY KEY,from_event_id INTEGER,to_event_id INTEGER,relationship TEXT,notes TEXT,created_utc TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0),"
        "(2,'a','a',1,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'hello','reply'),(2,'hello','reply');"
        "INSERT INTO r2_log_links VALUES(1,2,1,'supports','original','a'),(2,2,1,'describes',NULL,'a'),(3,1,1,'related',NULL,'a');");
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    assert(sqlite3_open(path,&index)==SQLITE_OK && r2_ci_init(index)==0);
    R2EvidenceScopedPage f={0},t={0},e={0};
    get(source,R2_EVIDENCE_LIFE_LOG,2,&f);get(source,R2_EVIDENCE_LIFE_LOG,1,&t);
    int64_t ep1=0,ep2=0,id=0,again=0,id2=0,id3=0;
    assert(r2_ci_ingest_turn(index,&f,NULL,&ep2)==0 && r2_ci_ingest_turn(index,&t,NULL,&ep1)==0 && ep1!=ep2);
    assert(r2_ci_relation_init(index)==0 && r2_ci_init(index)==0 && r2_ci_relation_init(index)==0);
    get(source,R2_EVIDENCE_LIFE_LINK,1,&e);
    int writes=sqlite3_total_changes(source);
    assert(r2_ci_ingest_relation(index,&e,&t,&f,&id)==-1 && !id);
    sql(index,"CREATE TRIGGER reject_relation BEFORE INSERT ON ci_relation BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_ingest_relation(index,&e,&f,&t,&id)==-1 && !id);
    assert(scalar(index,"SELECT count(*) FROM ci_ref;")==2);
    sql(index,"DROP TRIGGER reject_relation;");
    assert(r2_ci_ingest_relation(index,&e,&f,&t,&id)==0 && id>0);
    /* A replay must never attempt an INSERT on a durable relationship. */
    sql(index,"CREATE TEMP TRIGGER reject_relation_replay BEFORE INSERT ON main.ci_relation BEGIN SELECT RAISE(ABORT,'redundant insert'); END;");
    int changed=sqlite3_total_changes(index);
    assert(r2_ci_ingest_relation(index,&e,&f,&t,&again)==0 && id==again && sqlite3_total_changes(index)==changed);
    sql(index,"DROP TRIGGER temp.reject_relation_replay;");
    r2_evidence_scoped_release(&e);get(source,R2_EVIDENCE_LIFE_LINK,2,&e);
    assert(r2_ci_ingest_relation(index,&e,&f,&t,&id2)==0 && id2!=id);
    r2_evidence_scoped_release(&e);get(source,R2_EVIDENCE_LIFE_LINK,3,&e);
    assert(r2_ci_ingest_relation(index,&e,&t,&t,&id3)==0 && id3!=id2);
    assert(sqlite3_total_changes(source)==writes && scalar(index,"SELECT count(*) FROM ci_episode;")==2);
    R2EvidenceKey k={g,R2_EVIDENCE_LIFE_LOG,1};int64_t ids[3];size_t n=0;int more=0;
    assert(r2_ci_relation_incident(index,&k,0,1,ids,&n,&more)==0 && n==1 && more && ids[0]==id);
    assert(r2_ci_relation_incident(index,&k,id,3,ids,&n,&more)==0 && n==2 && !more && ids[0]==id2 && ids[1]==id3);
    k.id=2;assert(r2_ci_relation_incident(index,&k,0,3,ids,&n,&more)==0 && n==2);
    assert(sqlite3_close(index)==SQLITE_OK && sqlite3_open(path,&index)==SQLITE_OK && r2_ci_init(index)==0);
    R2CIRelation r={0};assert(r2_ci_read_relation(index,id,&r)==1 && r.edge.id==1 && r.from.id==2 && r.to.id==1);
    R2CIResolvedRelation view={0};assert(r2_ci_resolve_relation(index,id,reader,source,&view)==1);
    assert(view.edge_status==R2_CI_RESOLVED && view.from_status==R2_CI_RESOLVED && view.to_status==R2_CI_RESOLVED);
    assert(r2_ci_field_text(&view.edge.page.records->fields[R2_EVIDENCE_LINK_PREDICATE],"supports"));
    r2_ci_resolved_relation_release(&view);
    sql(source,"UPDATE r2_log_links SET relationship='corrected' WHERE id=1;");
    assert(r2_ci_resolve_relation(index,id,reader,source,&view)==1 && r2_ci_field_text(&view.edge.page.records->fields[R2_EVIDENCE_LINK_PREDICATE],"corrected"));
    r2_ci_resolved_relation_release(&view);
    sql(source,"UPDATE r2_log_links SET from_event_id=1,to_event_id=2 WHERE id=1;");
    assert(r2_ci_resolve_relation(index,id,reader,source,&view)==1 && view.edge_status==R2_CI_INVALID && !view.edge.page.records);
    r2_ci_resolved_relation_release(&view);
    r2_evidence_scoped_release(&e);get(source,R2_EVIDENCE_LIFE_LINK,1,&e);
    sql(index,"CREATE TEMP TRIGGER reject_relation_remap BEFORE UPDATE ON main.ci_relation BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_ingest_relation(index,&e,&t,&f,&again)==-1 && !again && sqlite3_get_autocommit(index));
    assert(r2_ci_read_relation(index,id,&r)==1 && r.from.id==2 && r.to.id==1);
    sql(index,"DROP TRIGGER temp.reject_relation_remap;");
    sql(index,"CREATE TEMP TRIGGER reject_relation_remap_insert BEFORE INSERT ON main.ci_relation BEGIN SELECT RAISE(ABORT,'wrong operation'); END;");
    assert(r2_ci_ingest_relation(index,&e,&t,&f,&again)==0 && again==id);
    sql(index,"DROP TRIGGER temp.reject_relation_remap_insert;");
    assert(r2_ci_read_relation(index,id,&r)==1 && r.from.id==1 && r.to.id==2);
    sql(source,"DELETE FROM r2_log_events WHERE id=2;");
    assert(r2_ci_resolve_relation(index,id,reader,source,&view)==1 && view.to_status==R2_CI_MISSING && !view.edge.page.records && !view.from.page.records);
    r2_ci_resolved_relation_release(&view);
    sql(source,"UPDATE r2_ci_store_identity SET generation=randomblob(16);");
    assert(r2_ci_resolve_relation(index,id,reader,source,&view)==1 && view.edge_status==R2_CI_GENERATION_CHANGED && !view.edge.page.records);
    r2_ci_resolved_relation_release(&view);
    r2_evidence_scoped_release(&e);r2_evidence_scoped_release(&f);r2_evidence_scoped_release(&t);
    assert(sqlite3_close(source)==SQLITE_OK && sqlite3_close(index)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive directed relation fixture passed.");return 0;
}
