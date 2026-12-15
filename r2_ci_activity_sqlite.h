#ifndef R2_CI_ACTIVITY_SQLITE_H
#define R2_CI_ACTIVITY_SQLITE_H

#include "r2_ci_relation_sqlite.h"

/* Separate typed activity episode IDs preserve the v1 conversation schema
 * and existing IDs. Boundary event references share the v1 registry.
 * No source prose is copied; the session owner retains its lifecycle. */
typedef struct {
    int64_t id, revision;
    R2EvidenceKey session, start, end;
    int ended;
} R2CIActivity;

static inline int r2_ci_activity_init(sqlite3 *db)
{
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_activity("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "session_id INTEGER NOT NULL CHECK(session_id>0),"
        "start_ref INTEGER NOT NULL UNIQUE REFERENCES ci_ref(id),"
        "end_ref INTEGER UNIQUE REFERENCES ci_ref(id),"
        "revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),"
        "CHECK(end_ref IS NULL OR end_ref<>start_ref),UNIQUE(generation,session_id));",
        NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if (ok) ok=sqlite3_prepare_v2(db,"SELECT id,generation,session_id,start_ref,end_ref,revision FROM main.ci_activity LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if (sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(db,ok);
}

static inline int r2_ci_activity_key_valid(const R2CIActivity *a)
{
    return a && a->id>0 && a->revision>0 && r2_evidence_key_valid(&a->session) &&
        a->session.owner==R2_EVIDENCE_ACTIVITY && r2_evidence_key_valid(&a->start) &&
        a->start.owner==R2_EVIDENCE_LIFE_LOG &&
        !memcmp(a->session.generation.bytes,a->start.generation.bytes,R2_EVIDENCE_GENERATION_BYTES) &&
        (a->ended==0 || (a->ended==1 && r2_evidence_key_valid(&a->end) &&
            a->end.owner==R2_EVIDENCE_LIFE_LOG && a->end.id>a->start.id &&
            !memcmp(a->session.generation.bytes,a->end.generation.bytes,R2_EVIDENCE_GENERATION_BYTES)));
}

/* An active row is a recorded open boundary, not proof a device is live.
 * Ended does not imply successful completion. Keep owner stop reason and
 * checkpoint available through resolution, not a fabricated outcome. */
static inline int r2_ci_activity_matches(const R2CIActivity *a,
    const R2EvidenceRecord *session,const R2EvidenceRecord *start,const R2EvidenceRecord *end)
{
    if (!r2_ci_activity_key_valid(a) || !r2_evidence_record_valid(session) ||
        !r2_evidence_record_valid(start) || session->owner!=a->session.owner ||
        session->id!=a->session.id || start->owner!=a->start.owner || start->id!=a->start.id)
        return 0;
    const R2EvidenceField *f=session->fields;
    R2EvidenceNativeRefs refs={0};
    if (!r2_ci_text_present(&f[R2_EVIDENCE_ACTIVITY_KEY]) ||
        !r2_ci_text_present(&f[R2_EVIDENCE_ACTIVITY_NAME]) ||
        !r2_ci_text_present(&f[R2_EVIDENCE_ACTIVITY_STARTED_UTC]) ||
        !r2_ci_text_present(&f[R2_EVIDENCE_ACTIVITY_STARTED_LOCAL]) ||
        f[R2_EVIDENCE_ACTIVITY_UNIQUE_BOUNDARIES].type!=R2_EVIDENCE_INTEGER ||
        f[R2_EVIDENCE_ACTIVITY_UNIQUE_BOUNDARIES].integer!=1 ||
        r2_evidence_native_refs(session,&refs)!=0 || refs.count!=(size_t)(1+a->ended) ||
        refs.refs[0].id!=a->start.id ||
        !r2_ci_field_text(&start->fields[R2_EVIDENCE_LOG_CATEGORY],"media") ||
        !r2_ci_field_text(&start->fields[R2_EVIDENCE_LOG_TYPE],"activity_started") ||
        !r2_ci_pair_equal(&f[R2_EVIDENCE_ACTIVITY_KEY],&start->fields[R2_EVIDENCE_LOG_SOURCE])) return 0;
    if (!a->ended) return !end && r2_ci_field_text(&f[R2_EVIDENCE_ACTIVITY_STATUS],"active") &&
        f[R2_EVIDENCE_ACTIVITY_ENDED_UTC].type==R2_EVIDENCE_NULL &&
        f[R2_EVIDENCE_ACTIVITY_ENDED_LOCAL].type==R2_EVIDENCE_NULL &&
        f[R2_EVIDENCE_ACTIVITY_ENDED_EPOCH].type==R2_EVIDENCE_NULL &&
        f[R2_EVIDENCE_ACTIVITY_DURATION].type==R2_EVIDENCE_NULL;
    return r2_evidence_record_valid(end) && end->owner==a->end.owner && end->id==a->end.id &&
        refs.refs[1].id==a->end.id && r2_ci_field_text(&f[R2_EVIDENCE_ACTIVITY_STATUS],"ended") &&
        r2_ci_text_present(&f[R2_EVIDENCE_ACTIVITY_ENDED_UTC]) &&
        r2_ci_text_present(&f[R2_EVIDENCE_ACTIVITY_ENDED_LOCAL]) &&
        f[R2_EVIDENCE_ACTIVITY_ENDED_EPOCH].type==R2_EVIDENCE_INTEGER &&
        (f[R2_EVIDENCE_ACTIVITY_DURATION].type==R2_EVIDENCE_NULL ||
         (f[R2_EVIDENCE_ACTIVITY_DURATION].type==R2_EVIDENCE_INTEGER && f[R2_EVIDENCE_ACTIVITY_DURATION].integer>=0)) &&
        r2_ci_field_text(&end->fields[R2_EVIDENCE_LOG_CATEGORY],"media") &&
        r2_ci_field_text(&end->fields[R2_EVIDENCE_LOG_TYPE],"activity_ended") &&
        r2_ci_pair_equal(&f[R2_EVIDENCE_ACTIVITY_KEY],&end->fields[R2_EVIDENCE_LOG_SOURCE]);
}

static inline int r2_ci_activity_read_tx(sqlite3 *db,int64_t id,R2CIActivity *out)
{
    *out=(R2CIActivity){0};
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT a.revision,a.generation,7,a.session_id,"
        "s.generation,s.owner,s.native_id,e.generation,e.owner,e.native_id,a.end_ref "
        "FROM main.ci_activity a LEFT JOIN main.ci_ref s ON s.id=a.start_ref "
        "LEFT JOIN main.ci_ref e ON e.id=a.end_ref WHERE a.id=?1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    R2CIActivity a={.id=id};
    if (found) {
        a.revision=sqlite3_column_int64(st,0);
        a.ended=sqlite3_column_type(st,10)!=SQLITE_NULL;
        if (sqlite3_column_type(st,0)!=SQLITE_INTEGER ||
            r2_ci_relation_key(st,1,&a.session) || r2_ci_relation_key(st,4,&a.start) ||
            (a.ended && r2_ci_relation_key(st,7,&a.end)) || !r2_ci_activity_key_valid(&a)) rc=SQLITE_ERROR;
        else rc=sqlite3_step(st);
    }
    if (sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if (found) *out=a;
    return found;
}

static inline int r2_ci_read_activity(sqlite3 *db,int64_t id,R2CIActivity *out)
{
    if (!out) return -1;
    *out=(R2CIActivity){0};
    if (!db || id<=0 || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db)) return -1;
    return r2_ci_activity_read_tx(db,id,out);
}

/* Lookup the durable episode before creating references or modifying it.
 * Caller owns the write transaction, so absence and the prior revision
 * belong to the same destination snapshot as the eventual publication. */
static inline int r2_ci_activity_find_tx(sqlite3 *db,const R2EvidenceKey *session,R2CIActivity *out)
{
    *out=(R2CIActivity){0};
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT id FROM main.ci_activity WHERE generation=?1 AND session_id=?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,session->generation.bytes,R2_EVIDENCE_GENERATION_BYTES,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,session->id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    int64_t id=0;
    if(found) {
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || (id=sqlite3_column_int64(st,0))<=0) rc=SQLITE_ERROR;
        else rc=sqlite3_step(st);
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    R2CIActivity actual={0};
    if(r2_ci_activity_read_tx(db,id,&actual)!=1 || !r2_evidence_key_equal(&actual.session,session)) return -1;
    *out=actual;return 1;
}

/* Only an observed open-to-ended transition updates an existing boundary.
 * A delayed active snapshot cannot reopen a closed episode. A corrected
 * boundary requires explicit reconciliation, not a silent reassignment. */
static inline int r2_ci_ingest_activity(sqlite3 *db,const R2EvidenceScopedPage *session,
    const R2EvidenceScopedPage *start,const R2EvidenceScopedPage *end,int64_t *out)
{
    if (!out) return -1;
    *out=0;
    R2CIActivity expected={.id=1,.revision=1,.ended=end!=NULL};
    if (r2_ci_relation_snapshot_key(session,R2_EVIDENCE_ACTIVITY,&expected.session) ||
        r2_ci_relation_snapshot_key(start,R2_EVIDENCE_LIFE_LOG,&expected.start) ||
        (end && r2_ci_relation_snapshot_key(end,R2_EVIDENCE_LIFE_LOG,&expected.end)) ||
        !r2_ci_activity_matches(&expected,session->page.records,start->page.records,end?end->page.records:NULL)) return -1;
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIActivity prior={0};
    int found=r2_ci_activity_find_tx(db,&expected.session,&prior);
    if(found<0) return r2_ci_finish(db,0);
    int closing=found && !prior.ended && expected.ended;
    if(found) {
        if(!r2_evidence_key_equal(&prior.start,&expected.start) ||
            (prior.ended && (!expected.ended || !r2_evidence_key_equal(&prior.end,&expected.end))) ||
            (closing && prior.revision==INT64_MAX)) return r2_ci_finish(db,0);
        expected.id=prior.id;
        expected.revision=prior.revision+closing;
    }
    int ok=1;
    if(!found || closing) {
        int64_t s=0,e=0;
        ok=r2_ci_ref(db,&expected.start,&s)==0 && (!end || r2_ci_ref(db,&expected.end,&e)==0);
        sqlite3_stmt *st=NULL;
        int rc=ok?sqlite3_prepare_v2(db,found?
            "UPDATE main.ci_activity SET end_ref=?4,revision=revision+1 "
            "WHERE generation=?1 AND session_id=?2 AND start_ref=?3 AND end_ref IS NULL AND id=?5 AND revision=?6;":
            "INSERT INTO main.ci_activity(generation,session_id,start_ref,end_ref) VALUES(?1,?2,?3,?4);",-1,&st,NULL):SQLITE_ERROR;
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,expected.session.generation.bytes,R2_EVIDENCE_GENERATION_BYTES,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,expected.session.id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,s);
        if(rc==SQLITE_OK) rc=end?sqlite3_bind_int64(st,4,e):sqlite3_bind_null(st,4);
        if(rc==SQLITE_OK && found) rc=sqlite3_bind_int64(st,5,prior.id);
        if(rc==SQLITE_OK && found) rc=sqlite3_bind_int64(st,6,prior.revision);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
        if(ok && !found) expected.id=sqlite3_last_insert_rowid(db);
    }
    /* Verify the intended ID, exact revision and boundaries before commit.
     * A successful statement alone is not a publication receipt. A replay
     * preserves the actual previous revision, including legacy rows. */
    R2CIActivity actual={0};
    if(ok) ok=r2_ci_activity_find_tx(db,&expected.session,&actual)==1 &&
        actual.id==expected.id && actual.revision==expected.revision &&
        r2_evidence_key_equal(&actual.start,&expected.start) && actual.ended==expected.ended &&
        (!end || r2_evidence_key_equal(&actual.end,&expected.end));
    if(r2_ci_finish(db,ok)) return -1;
    *out=expected.id;
    return 0;
}

typedef struct {
    R2CIActivity episode;
    R2CIResolution session_status,start_status,end_status;
    R2EvidenceScopedPage session,start,end;
} R2CIResolvedActivity;

static inline void r2_ci_resolved_activity_release(R2CIResolvedActivity *a)
{
    if (!a) return;
    r2_evidence_scoped_release(&a->session);
    r2_evidence_scoped_release(&a->start);
    r2_evidence_scoped_release(&a->end);
    *a=(R2CIResolvedActivity){0};
}

static inline int r2_ci_resolve_activity(sqlite3 *db,int64_t id,R2CISourceReader read,
    void *context,R2CIResolvedActivity *out)
{
    if (!out) return -1;
    *out=(R2CIResolvedActivity){0};
    if (!read) return -1;
    int rc=r2_ci_read_activity(db,id,&out->episode);
    if (rc!=1) return rc;
    out->session_status=r2_ci_resolve_key(read,context,&out->episode.session,&out->session);
    if (out->session_status==R2_CI_RESOLVED) {
        out->start_status=r2_ci_resolve_key(read,context,&out->episode.start,&out->start);
        if (out->episode.ended) out->end_status=r2_ci_resolve_key(read,context,&out->episode.end,&out->end);
    }
    if (out->session_status==R2_CI_RESOLVED && out->start_status==R2_CI_RESOLVED &&
        (!out->episode.ended || out->end_status==R2_CI_RESOLVED)) {
        if (r2_ci_activity_matches(&out->episode,out->session.page.records,out->start.page.records,
            out->episode.ended?out->end.page.records:NULL)) return 1;
        out->session_status=R2_CI_INVALID;
    }
    r2_evidence_scoped_release(&out->session);
    r2_evidence_scoped_release(&out->start);
    r2_evidence_scoped_release(&out->end);
    return 1;
}

/* Prefer a single-owner bundle to separately read boundary snapshots. */
static inline int r2_ci_ingest_activity_bundle(sqlite3 *db,
    const R2EvidenceActivityBundle *bundle,int64_t *out)
{
    if (!out) return -1;
    *out=0;
    if (!bundle || !bundle->refs_valid) return -1;
    return r2_ci_ingest_activity(db,&bundle->session,&bundle->start,
        bundle->has_end?&bundle->end:NULL,out);
}

typedef int (*R2CIActivityReader)(void *context,int64_t session_id,R2EvidenceActivityBundle *out);

static inline int r2_ci_owner_activity_reader(void *context,int64_t id,R2EvidenceActivityBundle *out)
{
    (void)context;
    return r2_log_activity_evidence_bundle(id,out);
}

static inline R2CIResolution r2_ci_activity_page_status(const R2EvidenceScopedPage *p,const R2EvidenceKey *key)
{
    return r2_ci_bundle_page_status(p,key);
}

/* Preferred resolver: session and boundaries come from one source snapshot.
 * Distinguish stale index boundaries from a missing original record. */
static inline int r2_ci_resolve_activity_bundle(sqlite3 *db,int64_t id,
    R2CIActivityReader read,void *context,R2CIResolvedActivity *out)
{
    if (!out) return -1;
    *out=(R2CIResolvedActivity){0};
    if (!read) return -1;
    int rc=r2_ci_read_activity(db,id,&out->episode);
    if (rc!=1) return rc;
    R2EvidenceActivityBundle b={0};
    rc=read(context,out->episode.session.id,&b);
    out->session_status=rc==1?R2_CI_UNENROLLED:rc!=0?R2_CI_UNAVAILABLE:
        r2_ci_activity_page_status(&b.session,&out->episode.session);
    if (out->session_status==R2_CI_RESOLVED) {
        if (!b.refs_valid || b.has_end!=out->episode.ended) out->session_status=R2_CI_INVALID;
        else {
            out->start_status=r2_ci_activity_page_status(&b.start,&out->episode.start);
            if (b.has_end) out->end_status=r2_ci_activity_page_status(&b.end,&out->episode.end);
            if (out->start_status==R2_CI_RESOLVED && (!b.has_end || out->end_status==R2_CI_RESOLVED)) {
                if (r2_ci_activity_matches(&out->episode,b.session.page.records,b.start.page.records,
                        b.has_end?b.end.page.records:NULL)) {
                    out->session=b.session;out->start=b.start;out->end=b.end;
                    return 1;
                }
                out->session_status=R2_CI_INVALID;
            }
        }
    }
    r2_evidence_activity_bundle_release(&b);
    return 1;
}

#endif
