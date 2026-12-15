#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_association.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,int64_t id,R2EvidenceRelationBundle *out)
{return r2_evidence_read_relation_bundle_sqlite(ctx,id,out);}
static int64_t ingest(sqlite3 *db,sqlite3 *source,int64_t native)
{
    R2EvidenceRelationBundle b={0};int64_t id=0;
    assert(reader(source,native,&b)==0 && r2_ci_ingest_relation_bundle(db,&b,&id)==0 && id>0);
    r2_evidence_relation_bundle_release(&b);return id;
}
typedef struct {sqlite3 *source,*other;int64_t edge;int fired;} Race;
static int race_reader(void *ctx,int64_t id,R2EvidenceRelationBundle *out)
{
    Race *r=ctx;int rc=reader(r->source,id,out);assert(!rc && !r->fired);r->fired=1;
    sql(r->source,"UPDATE r2_log_links SET notes='newer' WHERE id=1;");
    R2CIAssociation newer={0};assert(r2_ci_assoc_refresh(r->other,r->edge,reader,r->source,&newer)==R2_CI_ASSOC_READY);
    return rc;
}
/* Remap the edge after the original native snapshot, but deliberately
 * leave the association receipt unchanged. This is a legal intermediate
 * state between relation ingestion and association refresh. */
static int remap_reader(void *ctx,int64_t id,R2EvidenceRelationBundle *out)
{
    Race *r=ctx;int rc=reader(r->source,id,out);assert(!rc && !r->fired);r->fired=1;
    sql(r->source,"UPDATE r2_log_links SET from_event_id=2,to_event_id=1 WHERE id=1;");
    assert(ingest(r->other,r->source,id)==r->edge);
    return rc;
}
int main(void)
{
    sqlite3 *source=NULL,*db=NULL,*other=NULL;
    char path[]="/tmp/r2-ci-association-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK);
    sql(source,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_links(id INTEGER PRIMARY KEY,from_event_id INTEGER,to_event_id INTEGER,relationship TEXT,notes TEXT,created_utc TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'media','activity_started','physical',NULL,'physical',NULL,0),(2,'a','a',2,1,'media','activity_started','virtual',NULL,'virtual',NULL,0);"
        "INSERT INTO r2_log_links VALUES(1,1,2,'physical_and_virtual_views_of_same_session','original','a'),(2,1,2,'related',NULL,'a');");
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    assert(sqlite3_open(path,&db)==SQLITE_OK && r2_ci_init(db)==0 && r2_ci_relation_init(db)==0 && r2_ci_assoc_init(db)==0);
    int64_t id=ingest(db,source,1),id2=ingest(db,source,2);assert(id!=id2);
    R2CIAssociation a={0},b={0},c={0};R2CIResolvedRelation view={0};
    assert(r2_ci_assoc_recall(db,id,reader,source,&a,&view)==R2_CI_ASSOC_ABSENT);
    int writes=sqlite3_total_changes(source);
    assert(r2_ci_assoc_refresh(db,id,reader,source,&a)==R2_CI_ASSOC_READY && a.revision==1 && !a.uses);
    int changes=sqlite3_total_changes(db);
    assert(r2_ci_assoc_refresh(db,id,reader,source,&b)==R2_CI_ASSOC_READY && r2_ci_assoc_same(&a,&b) && sqlite3_total_changes(db)==changes);
    sql(db,"CREATE TRIGGER remap_assoc_insert AFTER INSERT ON ci_association BEGIN UPDATE ci_relation SET from_ref=to_ref,to_ref=from_ref WHERE edge_ref=NEW.edge_ref; END;");
    assert(r2_ci_assoc_refresh(db,id2,reader,source,&c)==R2_CI_ASSOC_ERROR && !c.edge &&
        r2_ci_assoc_read(db,id2,&c)==0 && sqlite3_get_autocommit(db));
    R2CIRelation original_second={0};assert(r2_ci_read_relation(db,id2,&original_second)==1 &&
        original_second.from.id==1 && original_second.to.id==2);
    sql(db,"DROP TRIGGER remap_assoc_insert;");
    assert(r2_ci_assoc_refresh(db,id2,reader,source,&c)==R2_CI_ASSOC_READY && c.edge!=a.edge);
    for (int i=0;i<3;i++) {
        assert(r2_ci_assoc_recall(db,id,reader,source,&b,&view)==R2_CI_ASSOC_READY && b.uses==i && view.relation.from.id==1 && view.relation.to.id==2);
        assert(r2_ci_field_text(&view.edge.page.records->fields[R2_EVIDENCE_LINK_PREDICATE],"physical_and_virtual_views_of_same_session"));
        r2_ci_resolved_relation_release(&view);assert(r2_ci_assoc_note_use(db,&b)==0);
    }
    assert(r2_ci_assoc_read(db,id,&b)==1 && b.revision==1 && b.uses==3);
    /* A telemetry write must not change the underlying directed edge. */
    sql(db,"CREATE TEMP TRIGGER remap_on_use AFTER UPDATE OF uses ON main.ci_association "
        "BEGIN UPDATE ci_relation SET from_ref=to_ref,to_ref=from_ref WHERE edge_ref=NEW.edge_ref; END;");
    assert(r2_ci_assoc_note_use(db,&b)==-1 && sqlite3_get_autocommit(db));
    R2CIRelation used_mapping={0};
    assert(r2_ci_read_relation(db,id,&used_mapping)==1 && used_mapping.from.id==1 && used_mapping.to.id==2);
    assert(r2_ci_assoc_read(db,id,&b)==1 && b.revision==1 && b.uses==3);
    sql(db,"DROP TRIGGER temp.remap_on_use;");
    assert(sqlite3_total_changes(source)==writes);
    sql(source,"UPDATE r2_log_links SET notes='corrected' WHERE id=1;");
    assert(r2_ci_assoc_recall(db,id,reader,source,&b,&view)==R2_CI_ASSOC_STALE && !view.edge.page.records);
    sql(db,"CREATE TRIGGER block_assoc BEFORE UPDATE ON ci_association BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_assoc_refresh(db,id,reader,source,&b)==R2_CI_ASSOC_ERROR && !b.edge);
    assert(r2_ci_assoc_read(db,id,&b)==1 && b.revision==1 && b.uses==3);
    sql(db,"DROP TRIGGER block_assoc;");
    /* A valid receipt can still be inconsistent if a write trigger
       changes its directed mapping in the same transaction. Roll back
       both effects, preserving the prior revision and telemetry. */
    sql(db,"CREATE TRIGGER remap_assoc AFTER UPDATE ON ci_association BEGIN UPDATE ci_relation SET from_ref=to_ref,to_ref=from_ref WHERE edge_ref=NEW.edge_ref; END;");
    assert(r2_ci_assoc_refresh(db,id,reader,source,&b)==R2_CI_ASSOC_ERROR && !b.edge && sqlite3_get_autocommit(db));
    R2CIRelation mapping={0};
    assert(r2_ci_assoc_read(db,id,&b)==1 && b.revision==1 && b.uses==3 &&
        r2_ci_read_relation(db,id,&mapping)==1 && mapping.from.id==1 && mapping.to.id==2);
    sql(db,"DROP TRIGGER remap_assoc;");
    assert(r2_ci_assoc_refresh(db,id,reader,source,&b)==R2_CI_ASSOC_READY && b.revision==2 && !b.uses && r2_ci_assoc_note_use(db,&a)==-1);
    assert(sqlite3_close(db)==SQLITE_OK && sqlite3_open(path,&db)==SQLITE_OK && r2_ci_init(db)==0 && r2_ci_assoc_init(db)==0);
    assert(r2_ci_assoc_read(db,id,&c)==1 && r2_ci_assoc_same(&b,&c));
    assert(sqlite3_open(path,&other)==SQLITE_OK && r2_ci_init(other)==0);
    Race race={source,other,id,0};assert(r2_ci_assoc_refresh(db,id,race_reader,&race,&c)==R2_CI_ASSOC_RETRY && race.fired);
    assert(r2_ci_assoc_read(db,id,&c)==1 && c.revision==3 && !c.uses);
    Race remap={source,other,id,0};
    assert(r2_ci_assoc_recall(db,id,remap_reader,&remap,&b,&view)==R2_CI_ASSOC_STALE &&
        remap.fired && !b.edge && !view.edge.page.records && !view.from.page.records &&
        !view.to.page.records && sqlite3_get_autocommit(db));
    assert(r2_ci_assoc_read(db,id,&c)==1 && c.revision==3 && !c.uses);
    assert(r2_ci_assoc_refresh(db,id,reader,source,&b)==R2_CI_ASSOC_READY && b.revision==4);
    /* A native remap without index ingestion is also stale. Restore the
       native direction afterwards without changing the index revision. */
    sql(source,"UPDATE r2_log_links SET from_event_id=1,to_event_id=2 WHERE id=1;");
    assert(r2_ci_assoc_refresh(db,id,reader,source,&b)==R2_CI_ASSOC_STALE);
    sql(source,"UPDATE r2_log_links SET from_event_id=2,to_event_id=1 WHERE id=1;");
    assert(r2_ci_assoc_refresh(db,id,reader,source,&b)==R2_CI_ASSOC_READY && b.revision==4);
    assert(r2_ci_assoc_recall(db,id,reader,source,&c,&view)==R2_CI_ASSOC_READY && view.relation.from.id==2 && view.relation.to.id==1);
    r2_ci_resolved_relation_release(&view);
    assert(r2_ci_assoc_recall(db,id,reader,NULL,&c,&view)==R2_CI_ASSOC_UNAVAILABLE && !view.edge.page.records);
    sql(source,"DELETE FROM r2_log_events WHERE id=1;");
    assert(r2_ci_assoc_recall(db,id,reader,source,&c,&view)==R2_CI_ASSOC_STALE && !view.edge.page.records);
    assert(r2_ci_assoc_read(db,id,&c)==1 && c.revision==4);
    assert(sqlite3_close(other)==SQLITE_OK && sqlite3_close(db)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive owner-backed association fixture passed.");return 0;
}
