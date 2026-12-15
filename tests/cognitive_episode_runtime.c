#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_resolve.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *s)
{
    assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);
}
static int64_t scalar(sqlite3 *db,const char *s)
{
    int64_t n=-1;
    assert(r2_ci_scalar(db,s,&n)==0);
    return n;
}
static void get(sqlite3 *db,R2EvidenceOwner owner,int64_t id,R2EvidenceScopedPage *p)
{
    assert(r2_evidence_read_scoped_sqlite(db,owner,id-1,id,1,p)==0 && p->page.count==1);
}

static int source_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);
}

typedef struct { int calls, reject_after; } Binding;
static int bound_layout(sqlite3 *db,const void *expected)
{
    Binding *b=(Binding *)expected;
    ++b->calls;
    return scalar(db,"PRAGMA application_id;")==12345 && scalar(db,"PRAGMA foreign_keys;")==1 &&
        (!b->reject_after || b->calls<b->reject_after);
}

/* Standalone allocation must roll back a failed publication too. The
 * transaction variant must leave ownership with the caller. */
static void canonical_fixture(const R2EvidenceScopedPage *t)
{
    sqlite3 *db=NULL;
    assert(sqlite3_open(":memory:",&db)==SQLITE_OK && r2_ci_init(db)==0);
    R2EvidenceKey key={t->generation,t->page.records[0].owner,t->page.records[0].id};
    int64_t ref=0,again=0;
    sql(db,"CREATE TEMP TRIGGER distort_ref AFTER INSERT ON main.ci_ref "
        "BEGIN UPDATE ci_ref SET id=id+100 WHERE id=NEW.id; END;");
    assert(r2_ci_ref(db,&key,&ref)==-1 && !ref && sqlite3_get_autocommit(db));
    assert(!scalar(db,"SELECT count(*) FROM ci_ref;"));
    sql(db,"BEGIN IMMEDIATE;");
    assert(r2_ci_ref(db,&key,&ref)==-1 && !ref && !sqlite3_get_autocommit(db));
    sql(db,"ROLLBACK; DROP TRIGGER temp.distort_ref;");
    assert(!scalar(db,"SELECT count(*) FROM ci_ref;"));
    assert(r2_ci_ref(db,&key,&ref)==0 && ref>0 && sqlite3_get_autocommit(db));
    int changes=sqlite3_total_changes(db);
    int64_t seq=scalar(db,"SELECT seq FROM sqlite_sequence WHERE name='ci_ref';");
    sql(db,"CREATE TEMP TRIGGER reject_ref_replay BEFORE INSERT ON main.ci_ref "
        "BEGIN SELECT RAISE(ABORT,'redundant reference'); END;");
    assert(r2_ci_ref(db,&key,&again)==0 && again==ref && sqlite3_get_autocommit(db));
    assert(sqlite3_total_changes(db)==changes && scalar(db,"SELECT seq FROM sqlite_sequence WHERE name='ci_ref';")==seq);
    assert(sqlite3_close(db)==SQLITE_OK);
}

/* The alternate layout callback is a narrow test of the original bound
 * transaction entry point, not a prepared physical-layout experiment. */
static void bound_fixture(const R2EvidenceScopedPage *t,const R2EvidenceScopedPage *s)
{
    sqlite3 *db=NULL;int64_t anchor=0,id=0,retry=0;
    assert(sqlite3_open(":memory:",&db)==SQLITE_OK && r2_ci_init(db)==0);
    sql(db,"PRAGMA application_id=12345; BEGIN IMMEDIATE;");
    R2EvidenceKey key={t->generation,t->page.records[0].owner,t->page.records[0].id};
    assert(r2_ci_ref(db,&key,&anchor)==0 && anchor>0);
    sql(db,"COMMIT;");
    assert(!r2_ci_schema_ready(db));
    int64_t ref_sequence=scalar(db,"SELECT seq FROM sqlite_sequence WHERE name='ci_ref';");
    Binding binding={.reject_after=2};
    sql(db,"BEGIN IMMEDIATE;");
    assert(r2_ci_ingest_turn_using_tx(db,t,NULL,bound_layout,&binding,&id)==-1 && !id && binding.calls==2);
    assert(!sqlite3_get_autocommit(db));sql(db,"ROLLBACK;");
    assert(scalar(db,"SELECT count(*) FROM ci_ref;")==1 && !scalar(db,"SELECT count(*) FROM ci_episode;") &&
        scalar(db,"SELECT seq FROM sqlite_sequence WHERE name='ci_ref';")==ref_sequence);
    binding=(Binding){0};sql(db,"BEGIN IMMEDIATE;");
    assert(r2_ci_ingest_turn_using_tx(db,t,NULL,bound_layout,&binding,&id)==0 && id>0 && binding.calls==2);
    sql(db,"COMMIT;");
    assert(scalar(db,"SELECT anchor_ref FROM ci_episode;")==anchor &&
        scalar(db,"SELECT seq FROM sqlite_sequence WHERE name='ci_ref';")==ref_sequence);
    sql(db,"UPDATE ci_episode SET revision=9223372036854775807; BEGIN IMMEDIATE;");
    binding=(Binding){0};
    assert(r2_ci_ingest_turn_using_tx(db,t,s,bound_layout,&binding,&retry)==-1 && !retry);
    sql(db,"ROLLBACK;");
    assert(scalar(db,"SELECT count(*) FROM ci_ref;")==1 && scalar(db,"SELECT revision FROM ci_episode;")==INT64_MAX);
    sql(db,"UPDATE ci_episode SET revision=7; BEGIN IMMEDIATE;");binding=(Binding){0};
    assert(r2_ci_ingest_turn_using_tx(db,t,s,bound_layout,&binding,&retry)==0 && retry==id && binding.calls==2);
    sql(db,"COMMIT;");
    R2CITurnEpisode stored={0};
    assert(r2_ci_read_turn_snapshot(db,id,&stored)==1 && stored.revision==8 && stored.has_sensory);
    int changes=sqlite3_total_changes(db);
    sql(db,"BEGIN IMMEDIATE;");binding=(Binding){0};
    assert(r2_ci_ingest_turn_using_tx(db,t,NULL,bound_layout,&binding,&retry)==0 && retry==id && binding.calls==2);
    sql(db,"COMMIT;");
    assert(sqlite3_total_changes(db)==changes && r2_ci_read_turn_snapshot(db,id,&stored)==1 && stored.revision==8 && stored.has_sensory);
    assert(sqlite3_close(db)==SQLITE_OK);
}

int main(void)
{
    sqlite3 *source=NULL,*index=NULL,*other=NULL;
    char path[]="/tmp/r2-ci-episode-XXXXXX";
    int fd=mkstemp(path);
    assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK);
    sql(source,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_sensory_journal(event_id INTEGER PRIMARY KEY,journal_kind TEXT,indexed_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_diary_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER,linked_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_reflection_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER);"
        "INSERT INTO r2_log_events VALUES(1,'2026-02-01T12:00:00Z','2026-02-01 07:00:00 -0500',1,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0),"
        "(2,'2026-02-02T12:00:00Z','2026-02-02 07:00:00 -0500',2,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0),"
        "(3,'a','a',1,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'hello','reply'),(2,'hello','reply');"
        "INSERT INTO r2_sensory_journal VALUES(1,'conversation','a'),(2,'conversation','a');");
    R2EvidenceGeneration gen={0};
    assert(r2_evidence_generation_ensure(source,&gen)==0);
    assert(r2_ci_init(source)==-1 && scalar(source,"PRAGMA application_id;")==0);
    assert(scalar(source,"SELECT count(*) FROM r2_log_events;")==3);
    assert(sqlite3_open(path,&index)==SQLITE_OK && r2_ci_init(index)==0);
    R2EvidenceScopedPage t={0},s={0};
    R2CITurnEpisode view={0};
    int64_t id=0,again=0,second=0;
    get(source,R2_EVIDENCE_LIFE_LOG,1,&t);
    /* A successful INSERT count is not a durable membership receipt. */
    sql(index,"CREATE TEMP TRIGGER lose_anchor AFTER INSERT ON main.ci_member WHEN NEW.role=1 "
        "BEGIN DELETE FROM ci_member WHERE episode_id=NEW.episode_id AND ref_id=NEW.ref_id AND role=1; END;");
    assert(r2_ci_ingest_turn(index,&t,NULL,&id)==-1 && !id && sqlite3_get_autocommit(index));
    assert(!scalar(index,"SELECT count(*) FROM ci_ref;") && !scalar(index,"SELECT count(*) FROM ci_episode;") &&
        !scalar(index,"SELECT count(*) FROM ci_member;"));
    sql(index,"DROP TRIGGER temp.lose_anchor;");
    sql(index,"CREATE TEMP TRIGGER distort_episode_revision AFTER INSERT ON main.ci_episode "
        "BEGIN UPDATE ci_episode SET revision=7 WHERE id=NEW.id; END;");
    assert(r2_ci_ingest_turn(index,&t,NULL,&id)==-1 && !id && sqlite3_get_autocommit(index));
    assert(!scalar(index,"SELECT count(*) FROM ci_ref;") && !scalar(index,"SELECT count(*) FROM ci_episode;"));
    sql(index,"DROP TRIGGER temp.distort_episode_revision;");
    sql(index,"CREATE TEMP TRIGGER replace_episode_id AFTER INSERT ON main.ci_episode "
        "BEGIN UPDATE ci_episode SET id=id+100 WHERE id=NEW.id; END;");
    assert(r2_ci_ingest_turn(index,&t,NULL,&id)==-1 && !id && sqlite3_get_autocommit(index));
    assert(!scalar(index,"SELECT count(*) FROM ci_ref;") && !scalar(index,"SELECT count(*) FROM ci_episode;"));
    sql(index,"DROP TRIGGER temp.replace_episode_id;");
    sql(index,"CREATE TEMP TRIGGER replace_ref_id AFTER INSERT ON main.ci_ref "
        "BEGIN UPDATE ci_ref SET id=id+100 WHERE id=NEW.id; END;");
    assert(r2_ci_ingest_turn(index,&t,NULL,&id)==-1 && !id && sqlite3_get_autocommit(index));
    assert(!scalar(index,"SELECT count(*) FROM ci_ref;") && !scalar(index,"SELECT count(*) FROM ci_episode;"));
    sql(index,"DROP TRIGGER temp.replace_ref_id;");
    assert(r2_ci_ingest_turn(index,&t,NULL,&id)==0 && id>0);
    assert(r2_ci_read_turn(index,id,&view)==1 && view.revision==1 && !view.has_sensory);
    int changes=sqlite3_total_changes(source);
    int idx_changes=sqlite3_total_changes(index);
    assert(r2_ci_ingest_turn(index,&t,NULL,&again)==0 && again==id);
    assert(sqlite3_total_changes(index)==idx_changes);
    get(source,R2_EVIDENCE_SENSORY_INDEX,2,&s);
    assert(r2_ci_ingest_turn(index,&t,&s,&again)==-1 && !again);
    r2_evidence_scoped_release(&s);
    get(source,R2_EVIDENCE_SENSORY_INDEX,1,&s);
    s.generation.bytes[0]^=1;
    assert(r2_ci_ingest_turn(index,&t,&s,&again)==-1 && !again);
    s.generation=gen;
    sql(index,"CREATE TRIGGER reject_member BEFORE INSERT ON ci_member WHEN NEW.role=2 BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_ingest_turn(index,&t,&s,&again)==-1 && !again);
    assert(scalar(index,"SELECT count(*) FROM ci_ref;")==1);
    sql(index,"DROP TRIGGER reject_member;");
    sql(index,"CREATE TEMP TRIGGER lose_sensory AFTER INSERT ON main.ci_member WHEN NEW.role=2 "
        "BEGIN DELETE FROM ci_member WHERE episode_id=NEW.episode_id AND ref_id=NEW.ref_id AND role=2; END;");
    assert(r2_ci_ingest_turn(index,&t,&s,&again)==-1 && !again && sqlite3_get_autocommit(index));
    assert(r2_ci_read_turn(index,id,&view)==1 && view.revision==1 && !view.has_sensory &&
        scalar(index,"SELECT count(*) FROM ci_ref;")==1);
    sql(index,"DROP TRIGGER temp.lose_sensory;");
    sql(index,"CREATE TEMP TRIGGER distort_member_revision AFTER UPDATE OF revision ON main.ci_episode "
        "BEGIN UPDATE ci_episode SET revision=revision+1 WHERE id=NEW.id; END;");
    assert(r2_ci_ingest_turn(index,&t,&s,&again)==-1 && !again && sqlite3_get_autocommit(index));
    assert(r2_ci_read_turn(index,id,&view)==1 && view.revision==1 && !view.has_sensory &&
        scalar(index,"SELECT count(*) FROM ci_ref;")==1);
    sql(index,"DROP TRIGGER temp.distort_member_revision;");
    assert(r2_ci_ingest_turn(index,&t,&s,&again)==0 && again==id);
    assert(r2_ci_read_turn(index,id,&view)==1 && view.revision==2 && view.has_sensory);
    assert(view.anchor.id==1 && view.sensory.id==1 && view.anchor.owner!=view.sensory.owner);
    bound_fixture(&t,&s);
    canonical_fixture(&t);
    /* A replay that omits the sensory input must not attempt an anchor
     * insertion or lose the already committed sensory membership. */
    sql(index,"CREATE TEMP TRIGGER remove_existing_sensory BEFORE INSERT ON main.ci_member WHEN NEW.role=1 "
        "BEGIN DELETE FROM ci_member WHERE episode_id=NEW.episode_id AND role=2; END;");
    idx_changes=sqlite3_total_changes(index);
    assert(r2_ci_ingest_turn(index,&t,NULL,&again)==0 && again==id && sqlite3_total_changes(index)==idx_changes);
    assert(r2_ci_read_turn(index,id,&view)==1 && view.revision==2 && view.has_sensory);
    assert(r2_ci_ingest_turn(index,&t,&s,&again)==0 && again==id && sqlite3_total_changes(index)==idx_changes);
    sql(index,"DROP TRIGGER temp.remove_existing_sensory;");
    /* A malformed pre-existing episode is not a new occurrence and must
     * not be silently repaired by ordinary ingestion. */
    sql(index,"DELETE FROM ci_member WHERE role=1;");
    idx_changes=sqlite3_total_changes(index);
    assert(r2_ci_ingest_turn(index,&t,&s,&again)==-1 && !again && sqlite3_get_autocommit(index));
    assert(sqlite3_total_changes(index)==idx_changes && scalar(index,"SELECT count(*) FROM ci_member;")==1);
    sql(index,"INSERT INTO ci_member SELECT id,anchor_ref,1 FROM ci_episode;");
    assert(r2_ci_read_turn(index,id,&view)==1 && view.revision==2 && view.has_sensory);
    assert(sqlite3_total_changes(source)==changes);
    r2_evidence_scoped_release(&t);
    sql(source,"INSERT INTO r2_log_conversations VALUES(100,1,'hello','reply'); DELETE FROM r2_log_pending_conversations WHERE event_id=1;");
    get(source,R2_EVIDENCE_LIFE_LOG,1,&t);
    assert(r2_ci_ingest_turn(index,&t,&s,&again)==0 && again==id);
    assert(r2_ci_read_turn(index,id,&view)==1 && view.revision==2);
    r2_evidence_scoped_release(&t);r2_evidence_scoped_release(&s);
    get(source,R2_EVIDENCE_LIFE_LOG,2,&t);
    assert(r2_ci_ingest_turn(index,&t,NULL,&second)==0 && second!=id);
    r2_evidence_scoped_release(&t);
    sql(source,"INSERT INTO r2_log_conversations VALUES(101,2,'hello','reply'); DELETE FROM r2_log_pending_conversations WHERE event_id=2;");
    get(source,R2_EVIDENCE_LIFE_LOG,3,&t);
    assert(r2_ci_ingest_turn(index,&t,NULL,&again)==-1 && !again);
    r2_evidence_scoped_release(&t);
    sql(source,"INSERT INTO r2_log_pending_conversations VALUES(1,'conflict','reply');");
    get(source,R2_EVIDENCE_LIFE_LOG,1,&t);
    assert(r2_ci_ingest_turn(index,&t,NULL,&again)==-1 && !again);
    r2_evidence_scoped_release(&t);
    sql(source,"DELETE FROM r2_log_pending_conversations WHERE event_id=1;");
    assert(sqlite3_close(index)==SQLITE_OK && sqlite3_open(path,&index)==SQLITE_OK && r2_ci_init(index)==0);
    assert(r2_ci_read_turn(index,id,&view)==1 && view.revision==2 && view.has_sensory);
    get(source,view.anchor.owner,view.anchor.id,&t);
    get(source,view.sensory.owner,view.sensory.id,&s);
    assert(!memcmp(t.generation.bytes,view.anchor.generation.bytes,16));
    assert(!memcmp(s.generation.bytes,view.sensory.generation.bytes,16));
    assert(r2_ci_turn_valid(t.page.records));
    r2_evidence_scoped_release(&t);r2_evidence_scoped_release(&s);
    R2CIResolvedTurn resolved={0};
    assert(r2_ci_resolve_turn(index,id,source_reader,source,&resolved)==1);
    assert(resolved.anchor_status==R2_CI_RESOLVED && resolved.sensory_status==R2_CI_RESOLVED);
    assert(resolved.anchor.page.records->id==1 &&
        r2_ci_field_text(&resolved.anchor.page.records->fields[R2_EVIDENCE_LOG_UTC],"2026-02-01T12:00:00Z") &&
        r2_ci_field_text(&resolved.anchor.page.records->fields[R2_EVIDENCE_LOG_ARCHIVE_USER],"hello") &&
        r2_ci_field_text(&resolved.anchor.page.records->fields[R2_EVIDENCE_LOG_ARCHIVE_REPLY],"reply"));
    r2_ci_resolved_turn_release(&resolved);
    assert(r2_ci_resolve_turn(index,second,source_reader,source,&resolved)==1 &&
        resolved.anchor_status==R2_CI_RESOLVED && resolved.anchor.page.records->id==2 &&
        r2_ci_field_text(&resolved.anchor.page.records->fields[R2_EVIDENCE_LOG_UTC],"2026-02-02T12:00:00Z") &&
        r2_ci_field_text(&resolved.anchor.page.records->fields[R2_EVIDENCE_LOG_ARCHIVE_USER],"hello") &&
        r2_ci_field_text(&resolved.anchor.page.records->fields[R2_EVIDENCE_LOG_ARCHIVE_REPLY],"reply"));
    r2_ci_resolved_turn_release(&resolved);
    sql(source,"UPDATE r2_log_conversations SET user_text='corrected' WHERE event_id=1;");
    assert(r2_ci_resolve_turn(index,id,source_reader,source,&resolved)==1);
    assert(resolved.anchor_status==R2_CI_RESOLVED && resolved.anchor.page.records->fields[R2_EVIDENCE_LOG_ARCHIVE_USER].length==9);
    r2_ci_resolved_turn_release(&resolved);
    sql(source,"UPDATE r2_sensory_journal SET journal_kind='thinking' WHERE event_id=1;");
    assert(r2_ci_resolve_turn(index,id,source_reader,source,&resolved)==1);
    assert(resolved.anchor_status==R2_CI_RESOLVED && resolved.sensory_status==R2_CI_INVALID && !resolved.sensory.page.records);
    r2_ci_resolved_turn_release(&resolved);
    sql(source,"DELETE FROM r2_sensory_journal WHERE event_id=1;");
    assert(r2_ci_resolve_turn(index,id,source_reader,source,&resolved)==1);
    assert(resolved.anchor_status==R2_CI_RESOLVED && resolved.sensory_status==R2_CI_MISSING);
    r2_ci_resolved_turn_release(&resolved);
    sql(source,"DELETE FROM r2_log_conversations WHERE event_id=1;");
    assert(r2_ci_resolve_turn(index,id,source_reader,source,&resolved)==1);
    assert(resolved.anchor_status==R2_CI_INVALID && resolved.sensory_status==R2_CI_NOT_REQUESTED && !resolved.anchor.page.records);
    r2_ci_resolved_turn_release(&resolved);
    sql(source,"DELETE FROM r2_log_events WHERE id=1;");
    assert(r2_ci_resolve_turn(index,id,source_reader,source,&resolved)==1);
    assert(resolved.anchor_status==R2_CI_MISSING && !resolved.anchor.page.records);
    r2_ci_resolved_turn_release(&resolved);
    sql(source,"UPDATE r2_ci_store_identity SET generation=randomblob(16);");
    assert(r2_ci_resolve_turn(index,id,source_reader,source,&resolved)==1);
    assert(resolved.anchor_status==R2_CI_GENERATION_CHANGED && !resolved.anchor.page.records);
    r2_ci_resolved_turn_release(&resolved);
    assert(r2_ci_resolve_turn(index,id,source_reader,NULL,&resolved)==1);
    assert(resolved.anchor_status==R2_CI_UNAVAILABLE && !resolved.anchor.page.records);
    r2_ci_resolved_turn_release(&resolved);
    sql(source,"DROP TABLE r2_ci_store_identity;");
    assert(r2_ci_resolve_turn(index,id,source_reader,source,&resolved)==1);
    assert(resolved.anchor_status==R2_CI_UNENROLLED && !resolved.anchor.page.records);
    r2_ci_resolved_turn_release(&resolved);
    assert(r2_ci_read_turn(index,999,&view)==0);
    assert(scalar(index,"SELECT count(*) FROM ci_episode;")==2);
    assert(sqlite3_open(":memory:",&other)==SQLITE_OK);
    sql(other,"CREATE TABLE sqliteX(a);");
    assert(r2_ci_init(other)==-1);
    sql(other,"DROP TABLE sqliteX; PRAGMA user_version=99;");
    assert(r2_ci_init(other)==-1 && scalar(other,"PRAGMA user_version;")==99);
    assert(sqlite3_close(other)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK && sqlite3_close(index)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive episode persistence fixture passed.");
    return 0;
}
