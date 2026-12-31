#ifndef R2_CI_INVENTORY_STATE_H
#define R2_CI_INVENTORY_STATE_H
#include "r2_ci_history_epoch.h"
#include "r2_ci_cue_reconcile.h"

/* Full dependency inventory is a derived cache, not another evidence
 * owner. Existing history epochs cover classification rows; supplement
 * them for endpoints and comparison-only sources. The shared serial
 * allocator makes max(history,extra) an unambiguous change stamp.
 * Identical observation counter increments do not invalidate a pass. */
#define R2_CI_INV_BUMP "UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1;"
#define R2_CI_INV_SERIAL "(SELECT serial FROM ci_history_epoch WHERE id=1)"
#define R2_CI_INV_STAMP(ID) "INSERT INTO ci_inventory_extra_epoch(candidate,serial) VALUES(" ID "," R2_CI_INV_SERIAL ") ON CONFLICT(candidate) DO UPDATE SET serial=excluded.serial;"
#define R2_CI_INV_REF_KEY(ROW) "(generation=" ROW ".generation AND owner=" ROW ".owner AND native_id=" ROW ".native_id)"
#define R2_CI_INV_REF(ROW) "(SELECT id FROM ci_ref WHERE " R2_CI_INV_REF_KEY(ROW) ")"
#define R2_CI_INV_REFS "(SELECT id FROM ci_ref WHERE " R2_CI_INV_REF_KEY("old") " OR " R2_CI_INV_REF_KEY("new") ")"
#define R2_CI_INV_DEPENDENTS(REFS) \
    "INSERT INTO ci_revision_epoch_pending(kind,ref,serial,after_candidate) SELECT 2,id," R2_CI_INV_SERIAL ",0 FROM ci_ref " \
    "WHERE id IN " REFS " AND (EXISTS(SELECT 1 FROM ci_candidate WHERE subject=ci_ref.id) " \
    "OR EXISTS(SELECT 1 FROM ci_candidate WHERE object=ci_ref.id) " \
    "OR EXISTS(SELECT 1 FROM ci_candidate_cue WHERE source=ci_ref.id)) " \
    "ON CONFLICT(kind,ref) DO UPDATE SET serial=excluded.serial,after_candidate=0;"
#define R2_CI_INV_OFFER(ROW) \
    "INSERT INTO ci_inventory_extra_epoch(candidate,serial) SELECT DISTINCT candidate," R2_CI_INV_SERIAL \
    " FROM ci_candidate_cue WHERE queue=" ROW ".queue AND offer=" ROW ".offer ON CONFLICT(candidate) DO UPDATE SET serial=excluded.serial;"

typedef struct {
    int64_t candidate,epoch,classification_through,cue_through;
    int pending,extended;
} R2CIInventoryBoundary;
typedef struct {
    R2CIInventoryBoundary boundary;
    int64_t classification_after,cue_after,classified,cues,sources,roots;
    int complete;
    unsigned char digest[32];
} R2CIInventoryState;

static inline int r2_ci_inventory_present(sqlite3 *db)
{
    int64_t n=0;
    if(!db || r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_inventory_pass';",&n)) return -1;
    return n==1?1:n==0?0:-1;
}
#define R2_CI_INV_REV_INSERT "ci_inventory_revision_insert AFTER INSERT ON ci_source_revision " \
    "BEGIN " R2_CI_INV_BUMP R2_CI_INV_DEPENDENTS(R2_CI_INV_REF("new")) " END"
#define R2_CI_INV_REV_DELETE "ci_inventory_revision_delete AFTER DELETE ON ci_source_revision " \
    "BEGIN " R2_CI_INV_BUMP R2_CI_INV_DEPENDENTS(R2_CI_INV_REF("old")) " END"
#define R2_CI_INV_REV_UPDATE "ci_inventory_revision_update_v2 AFTER UPDATE ON ci_source_revision " \
    "WHEN new.generation IS NOT old.generation OR new.owner IS NOT old.owner OR new.native_id IS NOT old.native_id " \
    "OR new.revision IS NOT old.revision OR new.status IS NOT old.status OR new.known IS NOT old.known " \
    "OR new.format IS NOT old.format OR new.digest IS NOT old.digest " \
    "BEGIN " R2_CI_INV_BUMP R2_CI_INV_DEPENDENTS(R2_CI_INV_REFS) " END"

static inline int r2_ci_inventory_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_inventory_extra_epoch("
        "candidate INTEGER PRIMARY KEY CHECK(candidate>0),serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0));"
        "CREATE TABLE IF NOT EXISTS main.ci_inventory_pass("
        "candidate INTEGER PRIMARY KEY REFERENCES ci_candidate(id) ON DELETE CASCADE,"
        "epoch INTEGER NOT NULL CHECK(epoch>0),"
        "classification_through INTEGER NOT NULL CHECK(classification_through>=0),"
        "cue_through INTEGER NOT NULL CHECK(cue_through>=0),"
        "classification_after INTEGER NOT NULL CHECK(classification_after BETWEEN 0 AND classification_through),"
        "cue_after INTEGER NOT NULL CHECK(cue_after BETWEEN 0 AND cue_through),"
        "classified INTEGER NOT NULL CHECK(classified BETWEEN 0 AND classification_after),"
        "cues INTEGER NOT NULL CHECK(cues BETWEEN 0 AND cue_after),"
        "sources INTEGER NOT NULL CHECK(sources>=1),roots INTEGER NOT NULL CHECK(roots BETWEEN 0 AND sources),"
        "complete INTEGER NOT NULL CHECK(complete IN(0,1)),"
        "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),"
        "CHECK(cue_after=0 OR classification_after=classification_through),"
        "CHECK(complete=0 OR (classification_after=classification_through AND cue_after=cue_through)));"
        /* A new epoch replaces a source's cache entry only when visited.
           No bulk delete on a scheduler opportunity; old entries are
           invisible, and at most one cache row per candidate/ref exists. */
        "CREATE TABLE IF NOT EXISTS main.ci_inventory_source("
        "candidate INTEGER NOT NULL REFERENCES ci_candidate(id) ON DELETE CASCADE,"
        "source INTEGER NOT NULL REFERENCES ci_ref(id) ON DELETE CASCADE,epoch INTEGER NOT NULL CHECK(epoch>0),"
        "roles INTEGER NOT NULL CHECK(roles BETWEEN 1 AND 31),"
        "PRIMARY KEY(candidate,source));"
        "CREATE INDEX IF NOT EXISTS main.ci_inventory_source_page ON ci_inventory_source(candidate,epoch,source);"
        "CREATE INDEX IF NOT EXISTS main.ci_candidate_cue_offer ON ci_candidate_cue(queue,offer,candidate);"
        "DROP TRIGGER IF EXISTS main.ci_inventory_revision_update;"
        "",
        NULL,NULL,NULL)==SQLITE_OK;
    /* Ordinary reopen must preserve a durable cursor's schema identity.
     * Replace the complete current revision-trigger group only on migration. */
    if(ok) {
        const int current_insert=r2_ci_revision_trigger_current_tx(db,"ci_inventory_revision_insert","CREATE TRIGGER " R2_CI_INV_REV_INSERT);
        const int current_delete=r2_ci_revision_trigger_current_tx(db,"ci_inventory_revision_delete","CREATE TRIGGER " R2_CI_INV_REV_DELETE);
        const int current_update=r2_ci_revision_trigger_current_tx(db,"ci_inventory_revision_update_v2","CREATE TRIGGER " R2_CI_INV_REV_UPDATE);
        ok=current_insert>=0 && current_delete>=0 && current_update>=0;
        if(ok && !(current_insert && current_delete && current_update)) ok=sqlite3_exec(db,
            "DROP TRIGGER IF EXISTS main.ci_inventory_revision_insert;"
            "DROP TRIGGER IF EXISTS main.ci_inventory_revision_delete;"
            "DROP TRIGGER IF EXISTS main.ci_inventory_revision_update_v2;"
            "CREATE TRIGGER IF NOT EXISTS main." R2_CI_INV_REV_INSERT ";"
            "CREATE TRIGGER IF NOT EXISTS main." R2_CI_INV_REV_DELETE ";"
            "CREATE TRIGGER IF NOT EXISTS main." R2_CI_INV_REV_UPDATE ";",
            NULL,NULL,NULL)==SQLITE_OK;
    }
    /* Keep original SQLite trigger creation order: revision triggers first. */
    if(ok) ok=sqlite3_exec(db,
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_cue_insert AFTER INSERT ON ci_candidate_cue "
        "BEGIN " R2_CI_INV_BUMP R2_CI_INV_STAMP("new.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_cue_delete AFTER DELETE ON ci_candidate_cue "
        "BEGIN " R2_CI_INV_BUMP R2_CI_INV_STAMP("old.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_cue_update AFTER UPDATE ON ci_candidate_cue "
        "BEGIN " R2_CI_INV_BUMP R2_CI_INV_STAMP("old.candidate") R2_CI_INV_STAMP("new.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_formation_insert AFTER INSERT ON ci_formation_result "
        "BEGIN " R2_CI_INV_BUMP R2_CI_INV_OFFER("new") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_formation_delete AFTER DELETE ON ci_formation_result "
        "BEGIN " R2_CI_INV_BUMP R2_CI_INV_OFFER("old") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_formation_update AFTER UPDATE ON ci_formation_result "
        "BEGIN " R2_CI_INV_BUMP R2_CI_INV_OFFER("old") R2_CI_INV_OFFER("new") " END;",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}
#undef R2_CI_INV_REV_INSERT
#undef R2_CI_INV_REV_DELETE
#undef R2_CI_INV_REV_UPDATE
#undef R2_CI_INV_BUMP
#undef R2_CI_INV_SERIAL
#undef R2_CI_INV_STAMP
#undef R2_CI_INV_REF_KEY
#undef R2_CI_INV_REFS
#undef R2_CI_INV_REF
#undef R2_CI_INV_DEPENDENTS
#undef R2_CI_INV_OFFER

/* The guarded review can reuse cue coverage only in the same uninterrupted
 * knowledge read transaction. All other inventory and native observations
 * keep their own reads. Public callers do not supply this receipt. */
typedef struct {
    sqlite3 *db;
    int64_t candidate;
    int pending,older;
} R2CIInventoryCueCoverage;

static inline int r2_ci_inventory_cue_coverage_tx(sqlite3 *db,int64_t candidate,
    const R2CIInventoryCueCoverage *coverage,int *pending,int *older)
{
    if(!coverage || coverage->db!=db || coverage->candidate!=candidate ||
        sqlite3_txn_state(db,"main")!=SQLITE_TXN_READ)
        return r2_ci_cue_coverage_tx(db,candidate,pending,older);
    *pending=coverage->pending;*older=coverage->older;
    return 0;
}

/* Capture membership high-water marks and the observed epoch in the
 * same index transaction. A pending cue reconciliation is not complete
 * coverage, even if all presently materialized cue rows were visited. */
static inline int r2_ci_inventory_boundary_with_cues_tx(sqlite3 *db,int64_t candidate,
    const R2CIInventoryCueCoverage *coverage,R2CIInventoryBoundary *out)
{
    if(!out) return -1;
    *out=(R2CIInventoryBoundary){0};
    if(!db || sqlite3_get_autocommit(db) || candidate<=0) return -1;
    int present=r2_ci_inventory_present(db);
    if(present<=0) return present;
    int64_t history=0,before=0;
    R2CIInventoryBoundary v={.candidate=candidate};
    if(r2_ci_history_epoch_read_tx(db,candidate,&history)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT coalesce(e.serial,0),coalesce((SELECT max(id) FROM main.ci_candidate_cue WHERE candidate=c.id),0) "
        "FROM main.ci_candidate c LEFT JOIN main.ci_inventory_extra_epoch e ON e.candidate=c.id WHERE c.id=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        int64_t extra=sqlite3_column_int64(st,0);
        v.cue_through=sqlite3_column_int64(st,1);v.epoch=extra>history?extra:history;
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER &&
            extra>=0 && v.cue_through>=0?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    int64_t epoch=0;
    if(r2_ci_epoch_pending_max_tx(db,2,candidate,v.epoch,&epoch)) return -1;
    v.epoch=epoch;
    int older=0;
    if(r2_ci_candidate_window_tx(db,candidate,&before,&v.classification_through) ||
        r2_ci_inventory_cue_coverage_tx(db,candidate,coverage,&v.pending,&older)) return -1;
    v.extended=before>0 || older;
    *out=v;return 1;
}
static inline int r2_ci_inventory_boundary_tx(sqlite3 *db,int64_t candidate,R2CIInventoryBoundary *out)
{return r2_ci_inventory_boundary_with_cues_tx(db,candidate,NULL,out);}

static inline int r2_ci_inventory_boundary_same(const R2CIInventoryBoundary *a,const R2CIInventoryBoundary *b)
{
    return a && b && a->candidate==b->candidate && a->epoch==b->epoch &&
        a->classification_through==b->classification_through && a->cue_through==b->cue_through;
}
static inline int r2_ci_inventory_state_valid(const R2CIInventoryState *v)
{
    return v && v->boundary.candidate>0 && v->boundary.epoch>0 &&
        v->classification_after>=0 && v->classification_after<=v->boundary.classification_through &&
        v->cue_after>=0 && v->cue_after<=v->boundary.cue_through &&
        v->classified>=0 && v->classified<=v->classification_after &&
        v->cues>=0 && v->cues<=v->cue_after && v->sources>=1 && v->roots>=0 && v->roots<=v->sources &&
        (!v->cue_after || v->classification_after==v->boundary.classification_through) &&
        (v->complete==0 || v->complete==1) && (!v->complete ||
        (v->classification_after==v->boundary.classification_through && v->cue_after==v->boundary.cue_through));
}
static inline int r2_ci_inventory_read_tx(sqlite3 *db,int64_t candidate,R2CIInventoryState *out)
{
    if(!out) return -1;
    *out=(R2CIInventoryState){0};
    if(!db || sqlite3_get_autocommit(db) || candidate<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT epoch,classification_through,cue_through,classification_after,cue_after,classified,cues,sources,roots,complete,digest "
        "FROM main.ci_inventory_pass WHERE candidate=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIInventoryState v={.boundary={.candidate=candidate}};
    if(found) {
        int64_t *values[]={&v.boundary.epoch,&v.boundary.classification_through,&v.boundary.cue_through,
            &v.classification_after,&v.cue_after,&v.classified,&v.cues,&v.sources,&v.roots};
        int ok=1;
        for(size_t i=0;i<sizeof(values)/sizeof(values[0]);i++) {
            if(sqlite3_column_type(st,(int)i)!=SQLITE_INTEGER) ok=0;
            *values[i]=sqlite3_column_int64(st,(int)i);
        }
        int64_t complete=sqlite3_column_int64(st,9);
        if(complete!=0 && complete!=1) ok=0;
        v.complete=(int)complete;
        const void *digest=sqlite3_column_type(st,10)==SQLITE_BLOB && sqlite3_column_bytes(st,10)==32?sqlite3_column_blob(st,10):NULL;
        if(ok && sqlite3_column_type(st,9)==SQLITE_INTEGER && digest && r2_ci_inventory_state_valid(&v)) {
            memcpy(v.digest,digest,32);rc=sqlite3_step(st);
        } else rc=SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=v;
    return found;
}
static inline int r2_ci_inventory_state_same(const R2CIInventoryState *a,const R2CIInventoryState *b)
{
    return a && b && r2_ci_inventory_boundary_same(&a->boundary,&b->boundary) &&
        a->classification_after==b->classification_after && a->cue_after==b->cue_after &&
        a->classified==b->classified && a->cues==b->cues && a->sources==b->sources &&
        a->roots==b->roots && a->complete==b->complete && !memcmp(a->digest,b->digest,32);
}
/* Only a complete pass of the current boundary is visible. No native
 * refresh or semantic completeness is implied by this receipt. */
static inline int r2_ci_inventory_observed_with_cues_tx(sqlite3 *db,int64_t candidate,
    const R2CIInventoryCueCoverage *coverage,R2CIInventoryState *out)
{
    if(!out) return -1;
    *out=(R2CIInventoryState){0};
    R2CIInventoryBoundary b={0};int n=r2_ci_inventory_boundary_with_cues_tx(db,candidate,coverage,&b);
    if(n!=1) return n;
    if(!b.extended || b.pending) return 0;
    R2CIInventoryState v={0};n=r2_ci_inventory_read_tx(db,candidate,&v);
    if(n!=1) return n;
    if(!v.complete || !r2_ci_inventory_boundary_same(&b,&v.boundary)) return 0;
    v.boundary=b;*out=v;return 1;
}
static inline int r2_ci_inventory_observed_tx(sqlite3 *db,int64_t candidate,R2CIInventoryState *out)
{return r2_ci_inventory_observed_with_cues_tx(db,candidate,NULL,out);}
#endif
