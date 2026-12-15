#ifndef R2_CI_ASSOCIATION_H
#define R2_CI_ASSOCIATION_H

#include "r2_ci_relation_sqlite.h"
#include "r2_ci_revision.h"

/* Initial associative view: explicit owner-backed edges only. The existing
 * edge reference is the association identity. No learned fact, independent
 * corroboration or confidence score is inferred from a recorded link. */
typedef struct {
    int64_t edge,revision,uses;
    unsigned char digest[R2_CI_DIGEST_BYTES];
} R2CIAssociation;
typedef enum {R2_CI_ASSOC_ERROR=-1,R2_CI_ASSOC_READY=0,R2_CI_ASSOC_ABSENT,
    R2_CI_ASSOC_STALE,R2_CI_ASSOC_UNAVAILABLE,R2_CI_ASSOC_RETRY} R2CIAssocResult;

static inline int r2_ci_assoc_init(sqlite3 *db)
{
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,"CREATE TABLE IF NOT EXISTS main.ci_association("
        "edge_ref INTEGER PRIMARY KEY REFERENCES ci_relation(edge_ref),"
        "revision INTEGER NOT NULL CHECK(revision>0),uses INTEGER NOT NULL DEFAULT 0 CHECK(uses>=0),"
        "format INTEGER NOT NULL CHECK(format=1),digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32));",NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if (ok) ok=sqlite3_prepare_v2(db,"SELECT a.edge_ref,a.revision,a.uses,a.format,a.digest FROM main.ci_association a JOIN main.ci_relation r ON r.edge_ref=a.edge_ref LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if (sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(db,ok);
}

static inline int r2_ci_assoc_read_tx(sqlite3 *db,int64_t id,R2CIAssociation *out)
{
    *out=(R2CIAssociation){0};sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT revision,uses,format,digest FROM main.ci_association WHERE edge_ref=?1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIAssociation a={.edge=id};
    if (found) {
        a.revision=sqlite3_column_int64(st,0);a.uses=sqlite3_column_int64(st,1);
        const void *p=sqlite3_column_type(st,3)==SQLITE_BLOB && sqlite3_column_bytes(st,3)==R2_CI_DIGEST_BYTES?sqlite3_column_blob(st,3):NULL;
        int ok=p && sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER && sqlite3_column_type(st,2)==SQLITE_INTEGER && a.revision>0 && a.uses>=0 && sqlite3_column_int64(st,2)==R2_CI_DIGEST_FORMAT;
        if (ok) {memcpy(a.digest,p,sizeof(a.digest));rc=sqlite3_step(st);}else rc=SQLITE_ERROR;
    }
    if (sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if (found) *out=a;
    return found;
}

static inline int r2_ci_assoc_read(sqlite3 *db,int64_t id,R2CIAssociation *out)
{
    if (!out) return -1;
    *out=(R2CIAssociation){0};
    if (!db || id<=0 || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db)) return -1;
    return r2_ci_assoc_read_tx(db,id,out);
}

static inline int r2_ci_assoc_same(const R2CIAssociation *a,const R2CIAssociation *b)
{return a->edge==b->edge && a->revision==b->revision && !memcmp(a->digest,b->digest,sizeof(a->digest));}

static inline R2CIAssocResult r2_ci_assoc_source(sqlite3 *db,int64_t id,R2CIRelationReader read,void *ctx,R2CIResolvedRelation *view,unsigned char digest[R2_CI_DIGEST_BYTES])
{
    int rc=r2_ci_resolve_relation_bundle(db,id,read,ctx,view);
    if (rc<0) return R2_CI_ASSOC_ERROR;
    if (!rc) return R2_CI_ASSOC_ABSENT;
    if (view->edge_status==R2_CI_RESOLVED && view->from_status==R2_CI_RESOLVED && view->to_status==R2_CI_RESOLVED) {
        if (!r2_ci_digest_record(&view->relation.edge,view->edge.page.records,digest)) return R2_CI_ASSOC_READY;
        r2_ci_resolved_relation_release(view);return R2_CI_ASSOC_ERROR;
    }
    R2CIResolution statuses[]={view->edge_status,view->from_status,view->to_status};
    r2_ci_resolved_relation_release(view);
    for (size_t i=0;i<3;i++) if (statuses[i]==R2_CI_INVALID || statuses[i]==R2_CI_MISSING || statuses[i]==R2_CI_GENERATION_CHANGED) return R2_CI_ASSOC_STALE;
    return R2_CI_ASSOC_UNAVAILABLE;
}

/* Resolve fresh owner evidence before recording a relation revision. An
 * endpoint remap must first be reconciled by the existing relation index.
 * A changed edge advances revision and resets revision-specific use count.
 * Missing/unavailable sources remain unresolved, never evidence of falsehood. */
static inline R2CIAssocResult r2_ci_assoc_refresh(sqlite3 *db,int64_t id,R2CIRelationReader read,void *ctx,R2CIAssociation *out)
{
    if (!out) return R2_CI_ASSOC_ERROR;
    *out=(R2CIAssociation){0};R2CIAssociation old={0};
    int found=r2_ci_assoc_read(db,id,&old);
    if (found<0 || !read) return R2_CI_ASSOC_ERROR;
    R2CIResolvedRelation view={0};unsigned char digest[R2_CI_DIGEST_BYTES];
    R2CIAssocResult status=r2_ci_assoc_source(db,id,read,ctx,&view,digest);
    if (status!=R2_CI_ASSOC_READY) return status;
    R2CIRelation relation=view.relation;r2_ci_resolved_relation_release(&view);
    if (sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_ASSOC_ERROR;
    R2CIAssociation current={0};R2CIRelation mapping={0};
    int now=r2_ci_assoc_read_tx(db,id,&current), mapped=r2_ci_relation_read_tx(db,id,&mapping);
    if (now<0 || mapped<0) {r2_ci_finish(db,0);return R2_CI_ASSOC_ERROR;}
    if (now!=found || (found && !r2_ci_assoc_same(&old,&current)) || mapped!=1 ||
        !r2_evidence_key_equal(&mapping.edge,&relation.edge) || !r2_evidence_key_equal(&mapping.from,&relation.from) || !r2_evidence_key_equal(&mapping.to,&relation.to)) {
        r2_ci_finish(db,0);return R2_CI_ASSOC_RETRY;
    }
    int changed=!found || memcmp(digest,current.digest,sizeof(digest));
    if (changed && current.revision==INT64_MAX) {r2_ci_finish(db,0);return R2_CI_ASSOC_ERROR;}
    R2CIAssociation expected=current;expected.edge=id;
    if (changed) {expected.revision++;expected.uses=0;memcpy(expected.digest,digest,sizeof(digest));}
    int ok=1;
    if (changed) {
        sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_association(edge_ref,revision,uses,format,digest) VALUES(?1,?2,0,1,?3) ON CONFLICT(edge_ref) DO UPDATE SET revision=excluded.revision,uses=0,digest=excluded.digest;",-1,&st,NULL);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,expected.revision);
        if (rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,digest,sizeof(digest),SQLITE_TRANSIENT);
        if (rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    }
    R2CIAssociation receipt={0};R2CIRelation saved={0};
    /* The final receipt and directed mapping are one commit. A write
       trigger or other in-transaction side effect must not publish a
       valid edge digest against a newly remapped endpoint. */
    if (ok) ok=r2_ci_assoc_read_tx(db,id,&receipt)==1 &&
        r2_ci_assoc_same(&receipt,&expected) && receipt.uses==expected.uses &&
        r2_ci_relation_read_tx(db,id,&saved)==1 &&
        r2_evidence_key_equal(&saved.edge,&relation.edge) &&
        r2_evidence_key_equal(&saved.from,&relation.from) &&
        r2_evidence_key_equal(&saved.to,&relation.to);
    if (r2_ci_finish(db,ok)) return R2_CI_ASSOC_ERROR;
    *out=receipt;return R2_CI_ASSOC_READY;
}

/* Recall returns original directed source evidence, not cached prose.
 * Retrieval does not increase confidence, support count or utility. */
static inline R2CIAssocResult r2_ci_assoc_recall(sqlite3 *db,int64_t id,R2CIRelationReader read,void *ctx,R2CIAssociation *out,R2CIResolvedRelation *view)
{
    if (!out || !view) return R2_CI_ASSOC_ERROR;
    *out=(R2CIAssociation){0};*view=(R2CIResolvedRelation){0};
    R2CIAssociation a={0};int found=r2_ci_assoc_read(db,id,&a);
    if (found<=0) return found?R2_CI_ASSOC_ERROR:R2_CI_ASSOC_ABSENT;
    unsigned char digest[R2_CI_DIGEST_BYTES];
    R2CIAssocResult rc=r2_ci_assoc_source(db,id,read,ctx,view,digest);
    if (rc!=R2_CI_ASSOC_READY) return rc;
    /* The source callback ran outside the index snapshot. A competing
       ingestion can remap the same edge reference without refreshing
       its association receipt. Pin both in one final read snapshot. */
    if (!sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) {
        r2_ci_resolved_relation_release(view);return R2_CI_ASSOC_ERROR;
    }
    R2CIAssociation current={0};R2CIRelation mapping={0};
    found=r2_ci_assoc_read_tx(db,id,&current);
    int mapped=r2_ci_relation_read_tx(db,id,&mapping);
    int exact=found==1 && mapped==1 && r2_ci_assoc_same(&a,&current) &&
        !memcmp(a.digest,digest,sizeof(digest)) &&
        r2_evidence_key_equal(&mapping.edge,&view->relation.edge) &&
        r2_evidence_key_equal(&mapping.from,&view->relation.from) &&
        r2_evidence_key_equal(&mapping.to,&view->relation.to);
    if (r2_ci_finish(db,found>=0 && mapped>=0)) {
        r2_ci_resolved_relation_release(view);return R2_CI_ASSOC_ERROR;
    }
    if (!exact) {
        r2_ci_resolved_relation_release(view);return R2_CI_ASSOC_STALE;
    }
    *out=current;return R2_CI_ASSOC_READY;
}

/* Explicit use telemetry for a recalled revision only. Not corroboration.
 * A stale receipt cannot increase a newer revision's use counter. */
static inline int r2_ci_assoc_note_use(sqlite3 *db,const R2CIAssociation *receipt)
{
    if (!db || !receipt || receipt->edge<=0 || receipt->revision<=0 || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIAssociation current={0};R2CIRelation mapping={0};
    int ok=r2_ci_assoc_read_tx(db,receipt->edge,&current)==1 && r2_ci_assoc_same(receipt,&current) &&
        current.uses<INT64_MAX && r2_ci_relation_read_tx(db,receipt->edge,&mapping)==1;
    sqlite3_stmt *st=NULL;int rc=ok?sqlite3_prepare_v2(db,"UPDATE main.ci_association SET uses=uses+1 WHERE edge_ref=?1;",-1,&st,NULL):SQLITE_ERROR;
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,receipt->edge);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    /* Telemetry changes only the use counter of the recalled revision.
     * Preserve the current mapping even when its native receipt awaits
     * refresh; this is not a new source observation or remap operation. */
    R2CIAssociation after={0};R2CIRelation saved={0};
    if(ok) ok=r2_ci_assoc_read_tx(db,receipt->edge,&after)==1 && r2_ci_assoc_same(&after,&current) &&
        after.uses==current.uses+1 && r2_ci_relation_read_tx(db,receipt->edge,&saved)==1 &&
        r2_evidence_key_equal(&mapping.edge,&saved.edge) &&
        r2_evidence_key_equal(&mapping.from,&saved.from) && r2_evidence_key_equal(&mapping.to,&saved.to);
    return r2_ci_finish(db,ok);
}

#endif
