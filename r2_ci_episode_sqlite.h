#ifndef R2_CI_EPISODE_SQLITE_H
#define R2_CI_EPISODE_SQLITE_H

#include "r2_evidence_identity.h"
#include <sqlite3.h>

/* Phase B shadow index. Only a dedicated integration connection is allowed.
 * Store keys, not copies of source text; callers must resolve current evidence
 * through the original owner before using any result. No runtime enrollment. */
#define R2_CI_APPLICATION_ID 1379021641
#define R2_CI_SCHEMA_VERSION 1

typedef enum {
    R2_CI_TURN_ANCHOR = 1,
    R2_CI_SENSORY_INDEX_MEMBER = 2
} R2CIMemberRole;

static inline int r2_ci_scalar(sqlite3 *db, const char *sql, int64_t *value)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_ROW && sqlite3_column_type(st,0) == SQLITE_INTEGER) {
        *value = sqlite3_column_int64(st,0);
        rc = sqlite3_step(st);
        if (rc != SQLITE_DONE) rc = SQLITE_ERROR;
    } else rc = SQLITE_ERROR;
    return sqlite3_finalize(st) == SQLITE_OK && rc == SQLITE_DONE ? 0 : -1;
}

static inline int r2_ci_schema_ready(sqlite3 *db)
{
    int64_t id = 0, version = 0, fk = 0;
    return db && r2_ci_scalar(db,"PRAGMA main.application_id;",&id) == 0 &&
        r2_ci_scalar(db,"PRAGMA main.user_version;",&version) == 0 &&
        r2_ci_scalar(db,"PRAGMA foreign_keys;",&fk) == 0 &&
        id == R2_CI_APPLICATION_ID && version == R2_CI_SCHEMA_VERSION && fk == 1;
}

static inline int r2_ci_finish(sqlite3 *db, int ok)
{
    if (ok && sqlite3_exec(db,"COMMIT;",NULL,NULL,NULL) == SQLITE_OK) return 0;
    if (!sqlite3_get_autocommit(db)) (void)sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL);
    return -1;
}

/* Only initialize an empty dedicated main DB; never appropriate an old R2
 * source store or downgrade an unknown version. Caller serializes connection. */
static inline int r2_ci_init(sqlite3 *db)
{
    if (!db || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"PRAGMA foreign_keys=ON; BEGIN IMMEDIATE;",NULL,NULL,NULL) != SQLITE_OK)
        return -1;
    int64_t id = 0, version = 0, objects = 0;
    int ok = r2_ci_scalar(db,"PRAGMA main.application_id;",&id) == 0 &&
        r2_ci_scalar(db,"PRAGMA main.user_version;",&version) == 0;
    if (ok && id == 0 && version == 0) {
        ok = r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE name NOT GLOB 'sqlite_*';",&objects) == 0 && objects == 0;
        if (ok) ok = sqlite3_exec(db,
            "CREATE TABLE main.ci_ref("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
            "owner INTEGER NOT NULL CHECK(owner BETWEEN 1 AND 6),native_id INTEGER NOT NULL CHECK(native_id>0),"
            "UNIQUE(generation,owner,native_id));"
            "CREATE TABLE main.ci_episode(id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "anchor_ref INTEGER NOT NULL UNIQUE REFERENCES ci_ref(id),kind TEXT NOT NULL CHECK(kind='conversation_turn'),"
            "revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0));"
            "CREATE TABLE main.ci_member(episode_id INTEGER NOT NULL REFERENCES ci_episode(id),"
            "ref_id INTEGER NOT NULL REFERENCES ci_ref(id),role INTEGER NOT NULL CHECK(role IN(1,2)),"
            "PRIMARY KEY(episode_id,ref_id,role));"
            "CREATE INDEX main.ci_member_ref_idx ON ci_member(ref_id,episode_id);"
            "PRAGMA main.application_id=1379021641; PRAGMA main.user_version=1;",
            NULL,NULL,NULL) == SQLITE_OK;
    } else if (ok) ok = id == R2_CI_APPLICATION_ID && version == R2_CI_SCHEMA_VERSION;
    if (ok) {
        sqlite3_stmt *st = NULL;
        ok = sqlite3_prepare_v2(db,"SELECT e.id,e.anchor_ref,e.kind,e.revision,r.generation,r.owner,r.native_id,m.role "
            "FROM main.ci_episode e JOIN main.ci_ref r ON r.id=e.anchor_ref JOIN main.ci_member m ON m.episode_id=e.id LIMIT 0;",-1,&st,NULL) == SQLITE_OK;
        if (sqlite3_finalize(st) != SQLITE_OK) ok = 0;
    }
    return r2_ci_finish(db,ok && r2_ci_schema_ready(db));
}

static inline int r2_ci_bind_key(sqlite3_stmt *st,const R2EvidenceKey *key)
{
    int rc = sqlite3_bind_blob(st,1,key->generation.bytes,R2_EVIDENCE_GENERATION_BYTES,SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st,2,key->owner);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st,3,key->id);
    return rc;
}

/* Find a canonical reference without allocating it. Returns 1, 0, or -1
 * for exact match, absent key, or SQL/identity error. */
static inline int r2_ci_ref_read_tx(sqlite3 *db,const R2EvidenceKey *key,int64_t *ref)
{
    if (!db || !ref || !r2_evidence_key_valid(key)) return -1;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(db,"SELECT id FROM main.ci_ref WHERE generation=?1 AND owner=?2 AND native_id=?3;",-1,&st,NULL);
    if (rc == SQLITE_OK) rc = r2_ci_bind_key(st,key);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int64_t value = 0;
    if (rc == SQLITE_ROW) {
        if (sqlite3_column_type(st,0) != SQLITE_INTEGER || sqlite3_column_int64(st,0) <= 0) {
            rc = SQLITE_ERROR;
        } else {
            value = sqlite3_column_int64(st,0);
            rc = sqlite3_step(st);
            if (rc != SQLITE_DONE) rc = SQLITE_ERROR;
        }
    }
    if (sqlite3_finalize(st) != SQLITE_OK || rc != SQLITE_DONE) return -1;
    if (!value) return 0;
    *ref = value;
    return 1;
}

/* Only the canonical authority may allocate a missing reference.
 * Preserve the caller's transaction; standalone callers need their own
 * transaction so failed identity readback cannot publish a replacement. */
static inline int r2_ci_ref(sqlite3 *db,const R2EvidenceKey *key,int64_t *ref)
{
    if (!db || !ref || !r2_evidence_key_valid(key)) return -1;
    int own=sqlite3_get_autocommit(db);
    if(own && sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t value=0;
    int found=r2_ci_ref_read_tx(db,key,&value),ok=found>=0;
    if(ok && !found) {
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_ref(generation,owner,native_id) VALUES(?1,?2,?3);",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=r2_ci_bind_key(st,key);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
        int64_t allocated=ok?sqlite3_last_insert_rowid(db):0;
        if(ok) ok=allocated>0 && r2_ci_ref_read_tx(db,key,&value)==1 && value==allocated;
    }
    if(own && r2_ci_finish(db,ok)) return -1;
    if(!ok) return -1;
    *ref=value;
    return 0;
}

static inline int r2_ci_field_text(const R2EvidenceField *f,const char *value)
{
    size_t n = strlen(value);
    return f->type == R2_EVIDENCE_TEXT && f->length == n && !memcmp(f->bytes,value,n);
}

static inline int r2_ci_text_present(const R2EvidenceField *f)
{
    return f->type == R2_EVIDENCE_TEXT && f->length > 0 && !memchr(f->bytes,0,f->length);
}

static inline int r2_ci_pair_equal(const R2EvidenceField *a,const R2EvidenceField *b)
{
    return r2_ci_text_present(a) && r2_ci_text_present(b) && a->length == b->length && !memcmp(a->bytes,b->bytes,a->length);
}

static inline int r2_ci_turn_event(const R2EvidenceRecord *r)
{
    return r2_evidence_record_valid(r) && r->owner == R2_EVIDENCE_LIFE_LOG &&
        r2_ci_field_text(&r->fields[R2_EVIDENCE_LOG_CATEGORY],"conversation") &&
        r2_ci_field_text(&r->fields[R2_EVIDENCE_LOG_TYPE],"conversation_turn");
}

/* Archived and pending pairs represent the same committed turn, not two
 * observations. Conflicting or incomplete pairs are not episode anchors. */
static inline int r2_ci_turn_valid(const R2EvidenceRecord *r)
{
    if (!r2_ci_turn_event(r)) return 0;
    const R2EvidenceField *f = r->fields;
    int archived = f[R2_EVIDENCE_LOG_ARCHIVE_ID].type != R2_EVIDENCE_NULL;
    int pending = f[R2_EVIDENCE_LOG_PENDING_USER].type != R2_EVIDENCE_NULL || f[R2_EVIDENCE_LOG_PENDING_REPLY].type != R2_EVIDENCE_NULL;
    if (archived) {
        if (f[R2_EVIDENCE_LOG_ARCHIVE_ID].type != R2_EVIDENCE_INTEGER || f[R2_EVIDENCE_LOG_ARCHIVE_ID].integer <= 0 ||
            !r2_ci_text_present(&f[R2_EVIDENCE_LOG_ARCHIVE_USER]) || !r2_ci_text_present(&f[R2_EVIDENCE_LOG_ARCHIVE_REPLY])) return 0;
    } else if (f[R2_EVIDENCE_LOG_ARCHIVE_USER].type != R2_EVIDENCE_NULL || f[R2_EVIDENCE_LOG_ARCHIVE_REPLY].type != R2_EVIDENCE_NULL) return 0;
    if (pending && (!r2_ci_text_present(&f[R2_EVIDENCE_LOG_PENDING_USER]) || !r2_ci_text_present(&f[R2_EVIDENCE_LOG_PENDING_REPLY]))) return 0;
    if (archived && pending && (!r2_ci_pair_equal(&f[R2_EVIDENCE_LOG_ARCHIVE_USER],&f[R2_EVIDENCE_LOG_PENDING_USER]) ||
        !r2_ci_pair_equal(&f[R2_EVIDENCE_LOG_ARCHIVE_REPLY],&f[R2_EVIDENCE_LOG_PENDING_REPLY]))) return 0;
    return archived || pending;
}

static inline int r2_ci_member(sqlite3 *db,int64_t episode,int64_t ref,R2CIMemberRole role,int *added)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(db,"INSERT INTO main.ci_member(episode_id,ref_id,role) VALUES(?1,?2,?3) ON CONFLICT(episode_id,ref_id,role) DO NOTHING;",-1,&st,NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st,1,episode);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st,2,ref);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st,3,role);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    *added = rc == SQLITE_DONE && sqlite3_changes(db) == 1;
    return sqlite3_finalize(st) == SQLITE_OK && rc == SQLITE_DONE ? 0 : -1;
}

/* Read only stored references, never cached factual prose. The caller must
 * resolve them against current source generations and availability. */
typedef struct {
    int64_t id, revision;
    R2EvidenceKey anchor, sensory;
    int has_sensory;
} R2CITurnEpisode;

/* Internal statement snapshot, also usable by the owning writer. */
static inline int r2_ci_read_turn_snapshot(sqlite3 *db,int64_t id,R2CITurnEpisode *out);

/* Ingest a single genuine turn and optionally its sensory index row. The
 * caller supplies actual scoped snapshots, not model-proposed IDs. No
 * source writes. Repeated notification and archive publication retain IDs.
 * Member revision describes membership only, not source-content revision. */
/* Internal: caller owns the destination write transaction and rolls back
 * on any failure. The public entry point retains its transaction contract. */
typedef int (*R2CIIndexBinding)(sqlite3 *db,const void *expected);

/* A nonlegacy caller supplies a validated layout predicate, not a flag
 * that skips physical readiness. All reads and writes remain in the
 * caller's transaction; no native access takes place here. */
static inline int r2_ci_ingest_turn_using_tx(sqlite3 *db,const R2EvidenceScopedPage *turn,
    const R2EvidenceScopedPage *sensory,R2CIIndexBinding layout,const void *expected,int64_t *episode_out)
{
    if (!episode_out) return -1;
    *episode_out = 0;
    if (!turn || turn->page.count != 1 || !turn->page.records || !r2_ci_turn_valid(turn->page.records) ||
        !r2_evidence_generation_valid(&turn->generation)) return -1;
    const R2EvidenceRecord *r = turn->page.records;
    R2EvidenceKey anchor = {turn->generation,r->owner,r->id};
    R2EvidenceKey index = {0};
    if (sensory) {
        if (sensory->page.count != 1 || !sensory->page.records || !r2_evidence_record_valid(sensory->page.records) ||
            sensory->page.records->owner != R2_EVIDENCE_SENSORY_INDEX || sensory->page.records->id != r->id ||
            memcmp(sensory->generation.bytes,turn->generation.bytes,R2_EVIDENCE_GENERATION_BYTES) ||
            !r2_ci_field_text(&sensory->page.records->fields[R2_EVIDENCE_SENSORY_KIND],"conversation")) return -1;
        index = (R2EvidenceKey){sensory->generation,R2_EVIDENCE_SENSORY_INDEX,r->id};
    }
    if (!db || sqlite3_get_autocommit(db) ||
        (layout?!layout(db,expected):!r2_ci_schema_ready(db))) return -1;
    /* Establish the durable episode before attempting any membership write.
     * A repeated notification may omit an already-known sensory member; it
     * must not erase that member or execute a redundant INSERT trigger. */
    int64_t ref=0,episode=0,member=0,revision=1;
    int anchor_exists=r2_ci_ref_read_tx(db,&anchor,&ref);
    if(anchor_exists<0) return -1;
    int found=0;
    R2CITurnEpisode prior={0};
    sqlite3_stmt *st=NULL;
    int rc=SQLITE_DONE;
    if(anchor_exists) {
        rc=sqlite3_prepare_v2(db,"SELECT id FROM main.ci_episode WHERE anchor_ref=?1;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,ref);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        found=rc==SQLITE_ROW;
        if(found) {
            if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || (episode=sqlite3_column_int64(st,0))<=0) rc=SQLITE_ERROR;
            else rc=sqlite3_step(st);
        }
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
        st=NULL;
        if(found) {
            if(r2_ci_read_turn_snapshot(db,episode,&prior)!=1 || !r2_evidence_key_equal(&prior.anchor,&anchor) ||
                (prior.has_sensory && sensory && !r2_evidence_key_equal(&prior.sensory,&index))) return -1;
            revision=prior.revision;
        }
    }
    int add_sensory=sensory && !prior.has_sensory;
    if(found && add_sensory && revision==INT64_MAX) return -1;
    if(!found) {
        if(!anchor_exists && r2_ci_ref(db,&anchor,&ref)) return -1;
        rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_episode(anchor_ref,kind) VALUES(?1,'conversation_turn');",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,ref);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1) return -1;
        episode=sqlite3_last_insert_rowid(db);
        int added=0;
        if(episode<=0 || r2_ci_member(db,episode,ref,R2_CI_TURN_ANCHOR,&added) || !added) return -1;
    }
    if(add_sensory) {
        int added=0;
        if(r2_ci_ref(db,&index,&member) || r2_ci_member(db,episode,member,R2_CI_SENSORY_INDEX_MEMBER,&added) || !added) return -1;
        if(found) {
            st=NULL;
            rc=sqlite3_prepare_v2(db,"UPDATE main.ci_episode SET revision=revision+1 WHERE id=?1 AND revision=?2;",-1,&st,NULL);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,episode);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,revision);
            if(rc==SQLITE_OK) rc=sqlite3_step(st);
            if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1) return -1;
            ++revision;
        }
    }
    /* Verify the complete intended membership, allocated identity and exact
     * revision in the same transaction, including previously known members. */
    R2CITurnEpisode exact={0};
    int want_sensory=prior.has_sensory || sensory!=NULL;
    const R2EvidenceKey *expected_sensory=prior.has_sensory?&prior.sensory:&index;
    if(r2_ci_read_turn_snapshot(db,episode,&exact)!=1 || exact.revision!=revision ||
        !r2_evidence_key_equal(&anchor,&exact.anchor) || exact.has_sensory!=want_sensory ||
        (want_sensory && !r2_evidence_key_equal(expected_sensory,&exact.sensory)) ||
        (layout && !layout(db,expected))) return -1;
    *episode_out = episode;
    return 0;
}

static inline int r2_ci_ingest_turn_tx(sqlite3 *db,const R2EvidenceScopedPage *turn,
    const R2EvidenceScopedPage *sensory,int64_t *episode_out)
{
    return r2_ci_ingest_turn_using_tx(db,turn,sensory,NULL,NULL,episode_out);
}

static inline int r2_ci_ingest_turn(sqlite3 *db,const R2EvidenceScopedPage *turn,
    const R2EvidenceScopedPage *sensory,int64_t *episode_out)
{
    if (!episode_out) return -1;
    *episode_out=0;
    if (!db || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t episode=0;
    int ok=r2_ci_ingest_turn_tx(db,turn,sensory,&episode)==0;
    if (r2_ci_finish(db,ok)) return -1;
    *episode_out=episode;return 0;
}

/* 1 found, 0 absent, -1 invalid/unavailable; one statement snapshot.
 * Caller owns the transaction or has checked the public read contract. */
static inline int r2_ci_read_turn_snapshot(sqlite3 *db,int64_t id,R2CITurnEpisode *out)
{
    if (!out) return -1;
    *out = (R2CITurnEpisode){0};
    if (!db || id <= 0) return -1;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(db,"SELECT e.revision,e.anchor_ref,m.ref_id,m.role,r.generation,r.owner,r.native_id "
        "FROM main.ci_episode e LEFT JOIN main.ci_member m ON m.episode_id=e.id "
        "LEFT JOIN main.ci_ref r ON r.id=m.ref_id WHERE e.id=?1 AND e.kind='conversation_turn' ORDER BY m.role;",-1,&st,NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st,1,id);
    if (rc != SQLITE_OK) { sqlite3_finalize(st); return -1; }
    R2CITurnEpisode value = {.id=id};
    int count = 0, ok = 1;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        if (count >= 2 || sqlite3_column_type(st,0) != SQLITE_INTEGER || sqlite3_column_int64(st,0)<=0 ||
            sqlite3_column_type(st,1) != SQLITE_INTEGER || sqlite3_column_type(st,2) != SQLITE_INTEGER ||
            sqlite3_column_type(st,3) != SQLITE_INTEGER || sqlite3_column_type(st,4) != SQLITE_BLOB ||
            sqlite3_column_bytes(st,4) != R2_EVIDENCE_GENERATION_BYTES || sqlite3_column_type(st,5) != SQLITE_INTEGER ||
            sqlite3_column_type(st,6) != SQLITE_INTEGER) { ok=0; break; }
        const void *bytes = sqlite3_column_blob(st,4);
        sqlite3_int64 owner=sqlite3_column_int64(st,5),role=sqlite3_column_int64(st,3);
        if (!bytes || (owner!=R2_EVIDENCE_LIFE_LOG && owner!=R2_EVIDENCE_SENSORY_INDEX)) { ok=0; break; }
        R2EvidenceKey key = {0};
        memcpy(key.generation.bytes,bytes,R2_EVIDENCE_GENERATION_BYTES);
        key.owner = (R2EvidenceOwner)owner;
        key.id = sqlite3_column_int64(st,6);
        if (!r2_evidence_key_valid(&key)) { ok=0; break; }
        if (count == 0 && role==R2_CI_TURN_ANCHOR && key.owner==R2_EVIDENCE_LIFE_LOG &&
            sqlite3_column_int64(st,1)==sqlite3_column_int64(st,2)) {
            value.anchor=key;
            value.revision=sqlite3_column_int64(st,0);
        } else if (count == 1 && role==R2_CI_SENSORY_INDEX_MEMBER &&
            key.owner==R2_EVIDENCE_SENSORY_INDEX && key.id==value.anchor.id &&
            !memcmp(key.generation.bytes,value.anchor.generation.bytes,R2_EVIDENCE_GENERATION_BYTES)) {
            value.sensory=key;
            value.has_sensory=1;
        } else { ok=0; break; }
        ++count;
    }
    if (sqlite3_finalize(st) != SQLITE_OK || rc != SQLITE_DONE || !ok) return -1;
    if (!count) return 0;
    *out=value;
    return 1;
}

static inline int r2_ci_read_turn(sqlite3 *db,int64_t id,R2CITurnEpisode *out)
{
    if (!out) return -1;
    *out=(R2CITurnEpisode){0};
    if (!db || id<=0 || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db)) return -1;
    return r2_ci_read_turn_snapshot(db,id,out);
}

#endif
