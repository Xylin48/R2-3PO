#ifndef R2_EVIDENCE_IDENTITY_SQLITE_H
#define R2_EVIDENCE_IDENTITY_SQLITE_H

#include "r2_evidence_identity.h"
#include "r2_evidence_sqlite.h"
#include <sqlite3.h>

/* Optional additive generation metadata. A copied/restored database retains
 * its lineage token; detecting divergent restores needs explicit reconciliation.
 * Caller must own the connection and serialize access. This is not invoked
 * during existing startup yet. Never derive an identity from a file path. */
static inline int r2_evidence_generation_read(sqlite3 *db,
                                               R2EvidenceGeneration *out)
{
    if (!out) return -1;
    *out = (R2EvidenceGeneration){0};
    if (!db) return -1;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(db,
        "SELECT type FROM main.sqlite_schema WHERE name='r2_ci_store_identity' COLLATE NOCASE;",
        -1,&st,NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE) return sqlite3_finalize(st) == SQLITE_OK ? 0 : -1;
    const unsigned char *type = rc == SQLITE_ROW ? sqlite3_column_text(st,0) : NULL;
    int valid = type && sqlite3_column_bytes(st,0) == 5 && !memcmp(type,"table",5);
    if (valid) valid = sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK || !valid) return -1;
    st = NULL;
    rc = sqlite3_prepare_v2(db,"SELECT id,generation FROM main.r2_ci_store_identity;",-1,&st,NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    R2EvidenceGeneration value = {0};
    valid = rc == SQLITE_ROW && sqlite3_column_type(st,0) == SQLITE_INTEGER &&
        sqlite3_column_int64(st,0) == 1 && sqlite3_column_type(st,1) == SQLITE_BLOB &&
        sqlite3_column_bytes(st,1) == R2_EVIDENCE_GENERATION_BYTES;
    const void *bytes = valid ? sqlite3_column_blob(st,1) : NULL;
    if (bytes) memcpy(value.bytes,bytes,sizeof(value.bytes));
    valid = bytes && r2_evidence_generation_valid(&value) && sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK || !valid) return -1;
    *out = value;
    return 1;
}

/* Explicit opt-in, owns an entire transaction, returns 0 on success.
 * An existing malformed or empty identity table is an error, not a request
 * to silently replace the original identity. A read-only caller uses read(). */
static inline int r2_evidence_generation_ensure(sqlite3 *db,
                                                 R2EvidenceGeneration *out)
{
    if (!out) return -1;
    *out = (R2EvidenceGeneration){0};
    if (!db || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL) != SQLITE_OK) return -1;
    R2EvidenceGeneration value = {0};
    int status = r2_evidence_generation_read(db,&value);
    if (status == 0) {
        int rc = sqlite3_exec(db,
            "CREATE TABLE main.r2_ci_store_identity("
            "id INTEGER PRIMARY KEY CHECK(id=1),generation BLOB NOT NULL "
            "CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)));"
            "INSERT INTO main.r2_ci_store_identity(id,generation) VALUES(1,randomblob(16));",
            NULL,NULL,NULL);
        status = rc == SQLITE_OK ? r2_evidence_generation_read(db,&value) : -1;
    }
    if (status == 1 && sqlite3_exec(db,"COMMIT;",NULL,NULL,NULL) == SQLITE_OK) {
        *out = value;
        return 0;
    }
    if (!sqlite3_get_autocommit(db)) (void)sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL);
    return -1;
}

/* Pin the generation and source rows to the same SQLite main snapshot.
 * Caller owns the connection and its lifecycle lock, if any. */
static inline int r2_evidence_read_scoped_mode_sqlite(sqlite3 *db,
    R2EvidenceOwner owner, int64_t after, int64_t through, size_t limit,
    int report_limit, int turns_only, R2EvidenceScopedPage *out)
{
    if (!out) return -1;
    *out = (R2EvidenceScopedPage){0};
    if (!db || !r2_evidence_field_count(owner) || after < 0 ||
        through < after || !limit || limit > R2_EVIDENCE_MAX_PAGE ||
        (turns_only != 0 && turns_only != 1) || (turns_only && owner != R2_EVIDENCE_LIFE_LOG) ||
        !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL) != SQLITE_OK) return -1;
    R2EvidenceGeneration generation = {0};
    int status = r2_evidence_generation_read(db,&generation);
    if (status == 1) {
        int read = r2_evidence_read_snapshot_budget_mode_sqlite(db,owner,after,through,limit,
            R2_EVIDENCE_DEFAULT_PAYLOAD_BUDGET,&out->page,report_limit ? &out->oversized : NULL,turns_only);
        if (read) status = out->oversized.id > 0 ? R2_EVIDENCE_PAYLOAD_TOO_LARGE : -1;
    }
    if ((status >= 0 || status == R2_EVIDENCE_PAYLOAD_TOO_LARGE) &&
        sqlite3_exec(db,"COMMIT;",NULL,NULL,NULL) == SQLITE_OK) {
        if (status == 0) return 1;
        out->generation = generation;
        return status == 1 ? 0 : status;
    }
    if (!sqlite3_get_autocommit(db)) (void)sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL);
    r2_evidence_scoped_release(out);
    return -1;
}

static inline int r2_evidence_read_scoped_detail_sqlite(sqlite3 *db,
    R2EvidenceOwner owner, int64_t after, int64_t through, size_t limit,
    int report_limit, R2EvidenceScopedPage *out)
{
    return r2_evidence_read_scoped_mode_sqlite(db,owner,after,through,limit,report_limit,0,out);
}

/* Only a conversation discovery cursor may use this filtered snapshot.
 * Exact source resolution and generic owner inventory remain unfiltered. */
static inline int r2_evidence_read_turn_discovery_sqlite(sqlite3 *db,
    int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    return r2_evidence_read_scoped_mode_sqlite(db,R2_EVIDENCE_LIFE_LOG,after,through,limit,1,1,out);
}

static inline int r2_evidence_read_scoped_sqlite(sqlite3 *db,
    R2EvidenceOwner owner, int64_t after, int64_t through, size_t limit,
    R2EvidenceScopedPage *out)
{
    return r2_evidence_read_scoped_detail_sqlite(db,owner,after,through,limit,0,out);
}

/* All constituent reads are pinned to the same generation and snapshot.
 * Never borrow the caller's transaction or publish a partially read bundle. */
static inline int r2_evidence_read_activity_next_sqlite(sqlite3 *db,int64_t after,int64_t through,
    R2EvidenceActivityBundle *out)
{
    if (!out) return -1;
    *out=(R2EvidenceActivityBundle){0};
    if (!db || after<0 || through<after || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2EvidenceGeneration generation={0};
    int status=r2_evidence_generation_read(db,&generation);
    if (status==1) {
        if (r2_evidence_read_snapshot_sqlite(db,R2_EVIDENCE_ACTIVITY,after,through,1,&out->session.page)) status=-1;
        else {
            out->session.generation=generation;
            if (out->session.page.count==1) {
                R2EvidenceNativeRefs refs={0};
                if (r2_evidence_native_refs(out->session.page.records,&refs)==0 &&
                    (refs.count==1 || refs.count==2)) {
                    out->refs_valid=1;
                    out->has_end=refs.count==2;
                    int64_t start=refs.refs[0].id;
                    if (r2_evidence_read_snapshot_sqlite(db,R2_EVIDENCE_LIFE_LOG,start-1,start,1,&out->start.page)) status=-1;
                    else out->start.generation=generation;
                    if (status==1 && out->has_end) {
                        int64_t end=refs.refs[1].id;
                        if (r2_evidence_read_snapshot_sqlite(db,R2_EVIDENCE_LIFE_LOG,end-1,end,1,&out->end.page)) status=-1;
                        else out->end.generation=generation;
                    }
                }
            }
        }
    }
    if (status>=0 && sqlite3_exec(db,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK)
        return status==0?1:0;
    if (!sqlite3_get_autocommit(db)) (void)sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL);
    r2_evidence_activity_bundle_release(out);
    return -1;
}

static inline int r2_evidence_read_activity_bundle_sqlite(sqlite3 *db,int64_t id,
    R2EvidenceActivityBundle *out)
{
    if (id<=0) { if (out) *out=(R2EvidenceActivityBundle){0}; return -1; }
    return r2_evidence_read_activity_next_sqlite(db,id-1,id,out);
}

/* Fixed owner queries; never derive an SQL table name from supplied text.
 * MAX uses the native primary key; excluded count is a separate range. */
static inline int r2_evidence_read_bounds_sqlite(sqlite3 *db,R2EvidenceOwner owner,
    R2EvidenceBounds *out)
{
    if (!out) return -1;
    *out=(R2EvidenceBounds){0};
    const char *sql;
    switch (owner) {
        case R2_EVIDENCE_LIFE_LOG:
            sql="SELECT coalesce((SELECT max(id) FROM main.r2_log_events WHERE id>0),0),"
                "(SELECT count(*) FROM main.r2_log_events WHERE id<=0);";break;
        case R2_EVIDENCE_ACTIVITY:
            sql="SELECT coalesce((SELECT max(id) FROM main.r2_log_activity_sessions WHERE id>0),0),"
                "(SELECT count(*) FROM main.r2_log_activity_sessions WHERE id<=0);";break;
        case R2_EVIDENCE_LIFE_LINK:
            sql="SELECT coalesce((SELECT max(id) FROM main.r2_log_links WHERE id>0),0),"
                "(SELECT count(*) FROM main.r2_log_links WHERE id<=0);";break;
        default:return -1;
    }
    if (!db || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2EvidenceBounds value={.owner=owner};
    int status=r2_evidence_generation_read(db,&value.generation);
    if (status==1) {
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
        if (rc==SQLITE_OK) rc=sqlite3_step(st);
        if (rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER) {
            value.through=sqlite3_column_int64(st,0);
            value.excluded_nonpositive=sqlite3_column_int64(st,1);
            rc=value.through>=0 && value.excluded_nonpositive>=0?sqlite3_step(st):SQLITE_ERROR;
        } else rc=SQLITE_ERROR;
        if (sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) status=-1;
    }
    if (status>=0 && sqlite3_exec(db,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK) {
        if (!status) return 1;
        *out=value;
        return 0;
    }
    if (!sqlite3_get_autocommit(db)) (void)sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL);
    return -1;
}

/* Keep direction and endpoint payloads pinned to the original edge snapshot. */
static inline int r2_evidence_read_relation_next_sqlite(sqlite3 *db,int64_t after,int64_t through,
    R2EvidenceRelationBundle *out)
{
    if (!out) return -1;
    *out=(R2EvidenceRelationBundle){0};
    if (!db || after<0 || through<after || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2EvidenceGeneration generation={0};
    int status=r2_evidence_generation_read(db,&generation);
    if (status==1) {
        if (r2_evidence_read_snapshot_sqlite(db,R2_EVIDENCE_LIFE_LINK,after,through,1,&out->edge.page)) status=-1;
        else {
            out->edge.generation=generation;
            if (out->edge.page.count==1) {
                R2EvidenceNativeRefs refs={0};
                if (r2_evidence_native_refs(out->edge.page.records,&refs)==0 && refs.count==2 &&
                    refs.refs[0].role==R2_EVIDENCE_REF_EDGE_FROM && refs.refs[1].role==R2_EVIDENCE_REF_EDGE_TO) {
                    out->refs_valid=1;
                    int64_t from=refs.refs[0].id,to=refs.refs[1].id;
                    if (r2_evidence_read_snapshot_sqlite(db,R2_EVIDENCE_LIFE_LOG,from-1,from,1,&out->from.page)) status=-1;
                    else out->from.generation=generation;
                    if (status==1) {
                        if (r2_evidence_read_snapshot_sqlite(db,R2_EVIDENCE_LIFE_LOG,to-1,to,1,&out->to.page)) status=-1;
                        else out->to.generation=generation;
                    }
                }
            }
        }
    }
    if (status>=0 && sqlite3_exec(db,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK) return status==0?1:0;
    if (!sqlite3_get_autocommit(db)) (void)sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL);
    r2_evidence_relation_bundle_release(out);
    return -1;
}

static inline int r2_evidence_read_relation_bundle_sqlite(sqlite3 *db,int64_t id,R2EvidenceRelationBundle *out)
{
    if (id<=0) { if (out) *out=(R2EvidenceRelationBundle){0}; return -1; }
    return r2_evidence_read_relation_next_sqlite(db,id-1,id,out);
}

#endif
