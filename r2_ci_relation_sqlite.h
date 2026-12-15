#ifndef R2_CI_RELATION_SQLITE_H
#define R2_CI_RELATION_SQLITE_H

#include "r2_ci_resolve.h"

/* Additive extension of the v1 episode index. Older readers still use the
 * same base tables and version. No source text or predicate is copied. */
static inline int r2_ci_relation_init(sqlite3 *db)
{
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_relation("
        "edge_ref INTEGER PRIMARY KEY REFERENCES ci_ref(id),"
        "from_ref INTEGER NOT NULL REFERENCES ci_ref(id),"
        "to_ref INTEGER NOT NULL REFERENCES ci_ref(id));"
        "CREATE INDEX IF NOT EXISTS main.ci_relation_from ON ci_relation(from_ref,edge_ref);"
        "CREATE INDEX IF NOT EXISTS main.ci_relation_to ON ci_relation(to_ref,edge_ref);",
        NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if (ok) ok=sqlite3_prepare_v2(db,"SELECT edge_ref,from_ref,to_ref FROM main.ci_relation LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if (sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(db,ok);
}

typedef struct {
    int64_t id;
    R2EvidenceKey edge,from,to;
} R2CIRelation;

static inline int r2_ci_relation_key(sqlite3_stmt *st,int col,R2EvidenceKey *key)
{
    if (sqlite3_column_type(st,col)!=SQLITE_BLOB ||
        sqlite3_column_bytes(st,col)!=R2_EVIDENCE_GENERATION_BYTES ||
        sqlite3_column_type(st,col+1)!=SQLITE_INTEGER ||
        sqlite3_column_type(st,col+2)!=SQLITE_INTEGER) return -1;
    const void *bytes=sqlite3_column_blob(st,col);
    sqlite3_int64 owner=sqlite3_column_int64(st,col+1);
    if (!bytes || owner<R2_EVIDENCE_MEMORY || owner>R2_EVIDENCE_ACTIVITY) return -1;
    memcpy(key->generation.bytes,bytes,R2_EVIDENCE_GENERATION_BYTES);
    key->owner=(R2EvidenceOwner)owner;
    key->id=sqlite3_column_int64(st,col+2);
    return r2_evidence_key_valid(key)?0:-1;
}

static inline int r2_ci_relation_valid(const R2CIRelation *r)
{
    return r && r->id>0 && r2_evidence_key_valid(&r->edge) &&
        r2_evidence_key_valid(&r->from) && r2_evidence_key_valid(&r->to) &&
        r->edge.owner==R2_EVIDENCE_LIFE_LINK &&
        r->from.owner==R2_EVIDENCE_LIFE_LOG && r->to.owner==R2_EVIDENCE_LIFE_LOG &&
        !memcmp(r->edge.generation.bytes,r->from.generation.bytes,R2_EVIDENCE_GENERATION_BYTES) &&
        !memcmp(r->edge.generation.bytes,r->to.generation.bytes,R2_EVIDENCE_GENERATION_BYTES);
}

/* Internal read is also used to verify a write before committing it. */
static inline int r2_ci_relation_read_tx(sqlite3 *db,int64_t id,R2CIRelation *out)
{
    *out=(R2CIRelation){0};
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT e.generation,e.owner,e.native_id,"
        "f.generation,f.owner,f.native_id,t.generation,t.owner,t.native_id "
        "FROM main.ci_relation l LEFT JOIN main.ci_ref e ON e.id=l.edge_ref "
        "LEFT JOIN main.ci_ref f ON f.id=l.from_ref LEFT JOIN main.ci_ref t ON t.id=l.to_ref "
        "WHERE l.edge_ref=?1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    R2CIRelation r={.id=id};
    if (found) {
        if (r2_ci_relation_key(st,0,&r.edge) || r2_ci_relation_key(st,3,&r.from) ||
            r2_ci_relation_key(st,6,&r.to) || !r2_ci_relation_valid(&r)) rc=SQLITE_ERROR;
        else rc=sqlite3_step(st);
    }
    if (sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if (found) *out=r;
    return found;
}

static inline int r2_ci_read_relation(sqlite3 *db,int64_t id,R2CIRelation *out)
{
    if (!out) return -1;
    *out=(R2CIRelation){0};
    if (!db || id<=0 || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db)) return -1;
    return r2_ci_relation_read_tx(db,id,out);
}

static inline int r2_ci_relation_snapshot_key(const R2EvidenceScopedPage *p,
    R2EvidenceOwner owner,R2EvidenceKey *key)
{
    if (!p || p->page.count!=1 || p->page.has_more || !p->page.records ||
        !r2_evidence_record_valid(p->page.records) || p->page.records->owner!=owner ||
        p->page.next_after_id!=p->page.records->id) return -1;
    *key=(R2EvidenceKey){p->generation,owner,p->page.records->id};
    return r2_evidence_key_valid(key)?0:-1;
}

static inline int r2_ci_relation_matches(const R2EvidenceRecord *edge,const R2CIRelation *r)
{
    R2EvidenceNativeRefs refs={0};
    return r2_evidence_record_valid(edge) && edge->owner==R2_EVIDENCE_LIFE_LINK &&
        edge->id==r->edge.id && r2_ci_text_present(&edge->fields[R2_EVIDENCE_LINK_PREDICATE]) &&
        r2_evidence_native_refs(edge,&refs)==0 && refs.count==2 &&
        refs.refs[0].role==R2_EVIDENCE_REF_EDGE_FROM && refs.refs[0].id==r->from.id &&
        refs.refs[1].role==R2_EVIDENCE_REF_EDGE_TO && refs.refs[1].id==r->to.id;
}

/* Explicit edge and both endpoint snapshots must agree in direction and
 * generation. A changed endpoint requires re-ingestion; the stable edge
 * reference ID survives. Separate source reads are not globally atomic. */
static inline int r2_ci_ingest_relation(sqlite3 *db,const R2EvidenceScopedPage *edge,
    const R2EvidenceScopedPage *from,const R2EvidenceScopedPage *to,int64_t *id_out)
{
    if (!id_out) return -1;
    *id_out=0;
    R2CIRelation expected={.id=1};
    if (r2_ci_relation_snapshot_key(edge,R2_EVIDENCE_LIFE_LINK,&expected.edge) ||
        r2_ci_relation_snapshot_key(from,R2_EVIDENCE_LIFE_LOG,&expected.from) ||
        r2_ci_relation_snapshot_key(to,R2_EVIDENCE_LIFE_LOG,&expected.to) ||
        !r2_ci_relation_valid(&expected) || !r2_ci_relation_matches(edge->page.records,&expected)) return -1;
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t e=0,f=0,t=0;
    int ok=r2_ci_ref(db,&expected.edge,&e)==0;
    R2CIRelation prior={0};
    int found=ok?r2_ci_relation_read_tx(db,e,&prior):-1;
    if (found<0 || (found && !r2_evidence_key_equal(&prior.edge,&expected.edge))) return r2_ci_finish(db,0);
    int changed=!found || !r2_evidence_key_equal(&prior.from,&expected.from) ||
        !r2_evidence_key_equal(&prior.to,&expected.to);
    /* Existing, unchanged mappings are pure replays. Do not execute an
     * INSERT conflict path: BEFORE INSERT can fire even for a no-op. */
    if (changed) {
        ok=r2_ci_ref(db,&expected.from,&f)==0 && r2_ci_ref(db,&expected.to,&t)==0;
        sqlite3_stmt *st=NULL;
        int rc=ok?sqlite3_prepare_v2(db,found?
            "UPDATE main.ci_relation SET from_ref=?2,to_ref=?3 WHERE edge_ref=?1;":
            "INSERT INTO main.ci_relation(edge_ref,from_ref,to_ref) VALUES(?1,?2,?3);",-1,&st,NULL):SQLITE_ERROR;
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,e);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,f);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,t);
        if (rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    }
    R2CIRelation actual={0};
    if (ok) ok=r2_ci_relation_read_tx(db,e,&actual)==1 &&
        r2_evidence_key_equal(&actual.edge,&expected.edge) &&
        r2_evidence_key_equal(&actual.from,&expected.from) &&
        r2_evidence_key_equal(&actual.to,&expected.to);
    if (r2_ci_finish(db,ok)) return -1;
    *id_out=e;
    return 0;
}

/* Bounded incident-edge scan, preserving the original directed endpoints.
 * Each result ID is an edge ref, not an episode or endpoint ID. */
static inline int r2_ci_relation_incident(sqlite3 *db,const R2EvidenceKey *key,
    int64_t after,size_t limit,int64_t *ids,size_t *count,int *more)
{
    if (!count || !more) return -1;
    *count=0; *more=0;
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        !r2_evidence_key_valid(key) || key->owner!=R2_EVIDENCE_LIFE_LOG ||
        after<0 || !limit || limit>R2_EVIDENCE_MAX_PAGE || !ids) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"WITH endpoint AS (SELECT id FROM main.ci_ref WHERE generation=?1 AND owner=?2 AND native_id=?3) "
        "SELECT edge_ref FROM main.ci_relation WHERE from_ref=(SELECT id FROM endpoint) AND edge_ref>?4 "
        "UNION SELECT edge_ref FROM main.ci_relation WHERE to_ref=(SELECT id FROM endpoint) AND edge_ref>?4 "
        "ORDER BY edge_ref LIMIT ?5;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=r2_ci_bind_key(st,key);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,after);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,5,(int)limit+1);
    size_t n=0; int extra=0;
    if (rc==SQLITE_OK) while ((rc=sqlite3_step(st))==SQLITE_ROW) {
        if (sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_int64(st,0)<=after) {rc=SQLITE_ERROR;break;}
        if (n==limit) {extra=1;rc=SQLITE_DONE;break;}
        ids[n++]=sqlite3_column_int64(st,0);
    }
    if (sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *count=n; *more=extra;
    return 0;
}

typedef struct {
    R2CIRelation relation;
    R2CIResolution edge_status,from_status,to_status;
    R2EvidenceScopedPage edge,from,to;
} R2CIResolvedRelation;

static inline void r2_ci_resolved_relation_release(R2CIResolvedRelation *r)
{
    if (!r) return;
    r2_evidence_scoped_release(&r->edge);
    r2_evidence_scoped_release(&r->from);
    r2_evidence_scoped_release(&r->to);
    *r=(R2CIResolvedRelation){0};
}

/* No source payload is exposed unless the edge and both endpoints resolve.
 * Current predicate/notes come from the edge owner, never a cached copy. */
static inline int r2_ci_resolve_relation(sqlite3 *db,int64_t id,R2CISourceReader read,
    void *context,R2CIResolvedRelation *out)
{
    if (!out) return -1;
    *out=(R2CIResolvedRelation){0};
    if (!read) return -1;
    int rc=r2_ci_read_relation(db,id,&out->relation);
    if (rc!=1) return rc;
    out->edge_status=r2_ci_resolve_key(read,context,&out->relation.edge,&out->edge);
    if (out->edge_status==R2_CI_RESOLVED && !r2_ci_relation_matches(out->edge.page.records,&out->relation)) out->edge_status=R2_CI_INVALID;
    if (out->edge_status==R2_CI_RESOLVED) {
        out->from_status=r2_ci_resolve_key(read,context,&out->relation.from,&out->from);
        out->to_status=r2_ci_resolve_key(read,context,&out->relation.to,&out->to);
    }
    if (out->edge_status!=R2_CI_RESOLVED || out->from_status!=R2_CI_RESOLVED || out->to_status!=R2_CI_RESOLVED) {
        r2_evidence_scoped_release(&out->edge);
        r2_evidence_scoped_release(&out->from);
        r2_evidence_scoped_release(&out->to);
    }
    return 1;
}

static inline int r2_ci_ingest_relation_bundle(sqlite3 *db,const R2EvidenceRelationBundle *b,int64_t *out)
{
    if (!out) return -1;
    *out=0;
    if (!b || !b->refs_valid) return -1;
    return r2_ci_ingest_relation(db,&b->edge,&b->from,&b->to,out);
}

typedef int (*R2CIRelationReader)(void *context,int64_t edge_id,R2EvidenceRelationBundle *out);

static inline int r2_ci_owner_relation_reader(void *context,int64_t id,R2EvidenceRelationBundle *out)
{
    (void)context;
    return r2_log_relation_evidence_bundle(id,out);
}

static inline R2CIResolution r2_ci_bundle_page_status(const R2EvidenceScopedPage *p,const R2EvidenceKey *key)
{
    if (!r2_evidence_generation_valid(&p->generation)) return R2_CI_INVALID;
    if (memcmp(p->generation.bytes,key->generation.bytes,R2_EVIDENCE_GENERATION_BYTES)) return R2_CI_GENERATION_CHANGED;
    if (!p->page.count && !p->page.has_more && p->page.next_after_id==key->id-1) return R2_CI_MISSING;
    R2EvidenceKey actual={0};
    return r2_ci_relation_snapshot_key(p,key->owner,&actual)==0 && r2_evidence_key_equal(&actual,key)
        ? R2_CI_RESOLVED:R2_CI_INVALID;
}

/* Preferred resolver: validate current original edge and both endpoints
 * from a single committed owner snapshot, not three separate reads. */
static inline int r2_ci_resolve_relation_bundle(sqlite3 *db,int64_t id,R2CIRelationReader read,
    void *context,R2CIResolvedRelation *out)
{
    if (!out) return -1;
    *out=(R2CIResolvedRelation){0};
    if (!read) return -1;
    int rc=r2_ci_read_relation(db,id,&out->relation);
    if (rc!=1) return rc;
    R2EvidenceRelationBundle b={0};
    rc=read(context,out->relation.edge.id,&b);
    out->edge_status=rc==1?R2_CI_UNENROLLED:rc!=0?R2_CI_UNAVAILABLE:
        r2_ci_bundle_page_status(&b.edge,&out->relation.edge);
    if (out->edge_status==R2_CI_RESOLVED && (!b.refs_valid ||
        !r2_ci_relation_matches(b.edge.page.records,&out->relation))) out->edge_status=R2_CI_INVALID;
    if (out->edge_status==R2_CI_RESOLVED) {
        out->from_status=r2_ci_bundle_page_status(&b.from,&out->relation.from);
        out->to_status=r2_ci_bundle_page_status(&b.to,&out->relation.to);
        if (out->from_status==R2_CI_RESOLVED && out->to_status==R2_CI_RESOLVED) {
            out->edge=b.edge;out->from=b.from;out->to=b.to;
            return 1;
        }
    }
    r2_evidence_relation_bundle_release(&b);
    return 1;
}

#endif
