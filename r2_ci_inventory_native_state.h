#ifndef R2_CI_INVENTORY_NATIVE_STATE_H
#define R2_CI_INVENTORY_NATIVE_STATE_H
#include "r2_ci_inventory_state.h"
#include "r2_ci_consolidation.h"
#include "r2_ci_delivery.h"

/* Native read traversal pins membership independently of observed
 * content revisions. Ref/owner generation changes use the existing
 * shared barrier. Classification/cue/formation changes receive local
 * membership stamps. A discovered content change must not repeatedly
 * restart the read traversal from its first source. */
#define R2_CI_MEM_BUMP "UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1;"
#define R2_CI_MEM_SERIAL "(SELECT serial FROM ci_history_epoch WHERE id=1)"
#define R2_CI_MEM_STAMP(ID) "INSERT INTO ci_inventory_membership_epoch(candidate,serial) VALUES(" ID "," R2_CI_MEM_SERIAL ") ON CONFLICT(candidate) DO UPDATE SET serial=excluded.serial;"
#define R2_CI_MEM_OFFER(ROW) \
    "INSERT INTO ci_inventory_membership_epoch(candidate,serial) SELECT DISTINCT candidate," R2_CI_MEM_SERIAL \
    " FROM ci_candidate_cue WHERE queue=" ROW ".queue AND offer=" ROW ".offer ON CONFLICT(candidate) DO UPDATE SET serial=excluded.serial;"

typedef enum {R2_CI_INV_NATIVE_READ=1,R2_CI_INV_NATIVE_VALIDATE,R2_CI_INV_NATIVE_COMPLETE} R2CIInventoryNativePhase;
typedef struct {
    R2EvidenceGeneration target,journal;
    int64_t candidate,pass,membership,catalog_epoch,classification_through,cue_through,total;
    int64_t after,visited,resolved,admissible;
    int64_t checked_epoch,check_after,checked,current,current_text,completed_at;
    R2CIInventoryNativePhase phase;
    unsigned char catalog_digest[32];
} R2CIInventoryNativeState;

static inline int r2_ci_inventory_native_present(sqlite3 *db)
{
    int64_t n=0;
    if(!db || r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_inventory_native_pass';",&n)) return -1;
    return n==1?1:n==0?0:-1;
}
static inline int r2_ci_inventory_native_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_inventory_membership_epoch("
        "candidate INTEGER PRIMARY KEY CHECK(candidate>0),serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0));"
        "CREATE TABLE IF NOT EXISTS main.ci_inventory_native_pass("
        "candidate INTEGER PRIMARY KEY REFERENCES ci_candidate(id) ON DELETE CASCADE,"
        "target BLOB NOT NULL CHECK(typeof(target)='blob' AND length(target)=16 AND target<>zeroblob(16)),"
        "journal BLOB NOT NULL CHECK(typeof(journal)='blob' AND length(journal)=16 AND journal<>zeroblob(16)),"
        "pass INTEGER NOT NULL CHECK(pass>0),membership INTEGER NOT NULL CHECK(membership>0),"
        "catalog_epoch INTEGER NOT NULL CHECK(catalog_epoch>0),classification_through INTEGER NOT NULL CHECK(classification_through>=0),"
        "cue_through INTEGER NOT NULL CHECK(cue_through>=0),total INTEGER NOT NULL CHECK(total>=1),"
        "cursor INTEGER NOT NULL CHECK(cursor>=0),visited INTEGER NOT NULL CHECK(visited BETWEEN 0 AND total),"
        "resolved INTEGER NOT NULL CHECK(resolved BETWEEN 0 AND visited),admissible INTEGER NOT NULL CHECK(admissible BETWEEN 0 AND resolved),"
        "checked_epoch INTEGER NOT NULL CHECK(checked_epoch>=0),check_cursor INTEGER NOT NULL CHECK(check_cursor>=0),"
        "checked INTEGER NOT NULL CHECK(checked BETWEEN 0 AND total),"
        "current INTEGER NOT NULL CHECK(current BETWEEN 0 AND checked AND current<=resolved),"
        "current_text INTEGER NOT NULL CHECK(current_text BETWEEN 0 AND current AND current_text<=admissible),"
        "completed_at INTEGER NOT NULL CHECK(completed_at>=0),phase INTEGER NOT NULL CHECK(phase IN(1,2,3)),"
        "catalog_digest BLOB NOT NULL CHECK(typeof(catalog_digest)='blob' AND length(catalog_digest)=32),"
        "CHECK((cursor=0)=(visited=0)),CHECK((check_cursor=0)=(checked=0)),"
        "CHECK((phase=1 AND visited<total AND checked_epoch=0 AND checked=0 AND completed_at=0) OR "
        "(phase=2 AND visited=total AND checked_epoch>0 AND checked<total AND completed_at=0) OR "
        "(phase=3 AND visited=total AND checked_epoch>0 AND checked=total)));"
        "CREATE TABLE IF NOT EXISTS main.ci_inventory_native_source("
        "candidate INTEGER NOT NULL REFERENCES ci_candidate(id) ON DELETE CASCADE,"
        "source INTEGER NOT NULL REFERENCES ci_ref(id) ON DELETE CASCADE,pass INTEGER NOT NULL CHECK(pass>0),"
        "generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "owner INTEGER NOT NULL CHECK(owner IN(2,5)),native_id INTEGER NOT NULL CHECK(native_id>0),"
        "roles INTEGER NOT NULL CHECK(roles BETWEEN 1 AND 31),status INTEGER NOT NULL CHECK(status BETWEEN 1 AND 6),"
        "observation INTEGER,revision INTEGER,digest BLOB,admissible INTEGER NOT NULL CHECK(admissible IN(0,1)),"
        "CHECK((status=1 AND observation IS NOT NULL AND revision IS NOT NULL AND revision>0 AND observation>=revision "
        "AND typeof(digest)='blob' AND length(digest)=32) OR "
        "(status<>1 AND observation IS NULL AND revision IS NULL AND digest IS NULL AND admissible=0)),"
        "CHECK(admissible=0 OR owner=2),PRIMARY KEY(candidate,source));"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_member_evidence_insert AFTER INSERT ON ci_candidate_evidence "
        "BEGIN " R2_CI_MEM_BUMP R2_CI_MEM_STAMP("new.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_member_evidence_delete AFTER DELETE ON ci_candidate_evidence "
        "BEGIN " R2_CI_MEM_BUMP R2_CI_MEM_STAMP("old.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_member_evidence_update AFTER UPDATE ON ci_candidate_evidence "
        "BEGIN " R2_CI_MEM_BUMP R2_CI_MEM_STAMP("old.candidate") R2_CI_MEM_STAMP("new.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_member_cue_insert AFTER INSERT ON ci_candidate_cue "
        "BEGIN " R2_CI_MEM_BUMP R2_CI_MEM_STAMP("new.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_member_cue_delete AFTER DELETE ON ci_candidate_cue "
        "BEGIN " R2_CI_MEM_BUMP R2_CI_MEM_STAMP("old.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_member_cue_update AFTER UPDATE ON ci_candidate_cue "
        "BEGIN " R2_CI_MEM_BUMP R2_CI_MEM_STAMP("old.candidate") R2_CI_MEM_STAMP("new.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_member_formation_insert AFTER INSERT ON ci_formation_result "
        "BEGIN " R2_CI_MEM_BUMP R2_CI_MEM_OFFER("new") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_member_formation_delete AFTER DELETE ON ci_formation_result "
        "BEGIN " R2_CI_MEM_BUMP R2_CI_MEM_OFFER("old") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_member_formation_update AFTER UPDATE ON ci_formation_result "
        "BEGIN " R2_CI_MEM_BUMP R2_CI_MEM_OFFER("old") R2_CI_MEM_OFFER("new") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_member_candidate_update AFTER UPDATE ON ci_candidate "
        "BEGIN " R2_CI_MEM_BUMP R2_CI_MEM_STAMP("old.id") R2_CI_MEM_STAMP("new.id") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_inventory_member_candidate_delete AFTER DELETE ON ci_candidate "
        "BEGIN " R2_CI_MEM_BUMP R2_CI_MEM_STAMP("old.id") " END;",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}
#undef R2_CI_MEM_BUMP
#undef R2_CI_MEM_SERIAL
#undef R2_CI_MEM_STAMP
#undef R2_CI_MEM_OFFER

static inline int r2_ci_inventory_membership_tx(sqlite3 *db,int64_t candidate,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!db || sqlite3_get_autocommit(db) || candidate<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT max(b.serial,coalesce(m.serial,0)) FROM main.ci_history_epoch_barrier b "
        "LEFT JOIN main.ci_inventory_membership_epoch m ON m.candidate=?1 WHERE b.id=1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t v=0;
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER && (v=sqlite3_column_int64(st,0))>0)
        rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *out=v;return 0;
}
static inline int r2_ci_inventory_native_valid(const R2CIInventoryNativeState *v)
{
    return v && v->candidate>0 && v->pass>0 && v->membership>0 && v->catalog_epoch>0 &&
        r2_evidence_generation_valid(&v->target) && r2_evidence_generation_valid(&v->journal) &&
        v->classification_through>=0 && v->cue_through>=0 && v->total>=1 &&
        v->after>=0 && v->visited>=0 && v->visited<=v->total && (v->after==0)==(v->visited==0) &&
        v->resolved>=0 && v->resolved<=v->visited && v->admissible>=0 && v->admissible<=v->resolved &&
        v->check_after>=0 && v->checked>=0 && v->checked<=v->total && (v->check_after==0)==(v->checked==0) &&
        v->current>=0 && v->current<=v->checked && v->current<=v->resolved &&
        v->current_text>=0 && v->current_text<=v->current && v->current_text<=v->admissible && v->completed_at>=0 &&
        ((v->phase==R2_CI_INV_NATIVE_READ && v->visited<v->total && !v->checked_epoch && !v->checked && !v->completed_at) ||
         (v->phase==R2_CI_INV_NATIVE_VALIDATE && v->visited==v->total && v->checked_epoch>=v->catalog_epoch && v->checked<v->total && !v->completed_at) ||
         (v->phase==R2_CI_INV_NATIVE_COMPLETE && v->visited==v->total && v->checked_epoch>=v->catalog_epoch && v->checked==v->total));
}
static inline int r2_ci_inventory_native_blob(sqlite3_stmt *st,int col,void *dest,int bytes)
{
    if(sqlite3_column_type(st,col)!=SQLITE_BLOB || sqlite3_column_bytes(st,col)!=bytes) return -1;
    const void *p=sqlite3_column_blob(st,col);
    if(!p) return -1;
    memcpy(dest,p,(size_t)bytes);return 0;
}
static inline int r2_ci_inventory_native_read_tx(sqlite3 *db,int64_t candidate,R2CIInventoryNativeState *out)
{
    if(!out) return -1;
    *out=(R2CIInventoryNativeState){0};
    if(!db || sqlite3_get_autocommit(db) || candidate<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT target,journal,pass,membership,catalog_epoch,classification_through,cue_through,total,"
        "cursor,visited,resolved,admissible,checked_epoch,check_cursor,checked,current,current_text,completed_at,phase,catalog_digest "
        "FROM main.ci_inventory_native_pass WHERE candidate=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIInventoryNativeState v={.candidate=candidate};
    if(found) {
        int64_t *values[]={&v.pass,&v.membership,&v.catalog_epoch,&v.classification_through,&v.cue_through,&v.total,
            &v.after,&v.visited,&v.resolved,&v.admissible,&v.checked_epoch,&v.check_after,&v.checked,&v.current,&v.current_text,&v.completed_at};
        int ok=!r2_ci_inventory_native_blob(st,0,v.target.bytes,16) &&
            !r2_ci_inventory_native_blob(st,1,v.journal.bytes,16) && !r2_ci_inventory_native_blob(st,19,v.catalog_digest,32);
        for(size_t i=0;i<sizeof(values)/sizeof(values[0]);i++) {
            if(sqlite3_column_type(st,(int)i+2)!=SQLITE_INTEGER) ok=0;
            *values[i]=sqlite3_column_int64(st,(int)i+2);
        }
        int64_t phase=sqlite3_column_int64(st,18);
        if(sqlite3_column_type(st,18)!=SQLITE_INTEGER || phase<1 || phase>3) ok=0;
        v.phase=(R2CIInventoryNativePhase)phase;
        rc=ok && r2_ci_inventory_native_valid(&v)?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=v;
    return found;
}
static inline int r2_ci_inventory_native_same(const R2CIInventoryNativeState *a,const R2CIInventoryNativeState *b)
{
    return a && b && a->candidate==b->candidate && a->pass==b->pass && a->membership==b->membership &&
        a->catalog_epoch==b->catalog_epoch && a->classification_through==b->classification_through &&
        a->cue_through==b->cue_through && a->total==b->total && a->after==b->after &&
        a->visited==b->visited && a->resolved==b->resolved && a->admissible==b->admissible &&
        a->checked_epoch==b->checked_epoch && a->check_after==b->check_after && a->checked==b->checked &&
        a->current==b->current && a->current_text==b->current_text && a->completed_at==b->completed_at &&
        a->phase==b->phase && !memcmp(a->catalog_digest,b->catalog_digest,32) &&
        !memcmp(a->target.bytes,b->target.bytes,16) && !memcmp(a->journal.bytes,b->journal.bytes,16);
}
static inline int r2_ci_inventory_native_binding_owned_tx(sqlite3 *db,const R2CIInventoryBoundary *b,
    const R2CIInventoryNativeState *v,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{
    int64_t membership=0;R2CIIndexTokens tokens={0};
    if((layout && !layout(db,expected)) || r2_ci_inventory_membership_tx(db,b->candidate,&membership) ||
        r2_ci_index_tokens_tx(db,layout,expected,projected,&tokens)) return -1;
    return !b->pending && b->extended && b->candidate==v->candidate && membership==v->membership &&
        b->classification_through==v->classification_through && b->cue_through==v->cue_through &&
        !memcmp(tokens.target.bytes,v->target.bytes,16) && !memcmp(tokens.journal.bytes,v->journal.bytes,16);
}

static inline int r2_ci_inventory_native_binding_using_tx(sqlite3 *db,const R2CIInventoryBoundary *b,
    const R2CIInventoryNativeState *v,R2CIIndexBinding layout,const void *expected)
{return r2_ci_inventory_native_binding_owned_tx(db,b,v,layout,expected,NULL);}

static inline int r2_ci_inventory_native_binding_tx(sqlite3 *db,const R2CIInventoryBoundary *b,
    const R2CIInventoryNativeState *v)
{return r2_ci_inventory_native_binding_using_tx(db,b,v,NULL,NULL);}

/* Read a completed validation only if its entire observed boundary is
 * still current AND the catalog has caught up to that boundary. Gaps
 * stay visible. A sequential sweep is not a simultaneous native snapshot. */
static inline int r2_ci_inventory_native_observed_snapshot_tx(sqlite3 *db,const R2CIInventoryState *catalog,
    R2CIInventoryNativeState *out,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected,int observed_here)
{
    if(!out) return -1;
    *out=(R2CIInventoryNativeState){0};
    if(!db || sqlite3_get_autocommit(db) || !catalog || !catalog->complete) return -1;
    int n=r2_ci_inventory_native_present(db);if(n<=0) return n;
    R2CIInventoryState now={0};
    if(observed_here && projected && sqlite3_txn_state(db,"main")==SQLITE_TXN_READ) now=*catalog;
    else {n=r2_ci_inventory_observed_tx(db,catalog->boundary.candidate,&now);if(n!=1) return n;}
    if(!r2_ci_inventory_state_same(catalog,&now)) return 0;
    R2CIInventoryNativeState v={0};n=r2_ci_inventory_native_read_tx(db,now.boundary.candidate,&v);
    if(n!=1) return n;
    if(v.phase!=R2_CI_INV_NATIVE_COMPLETE || v.checked_epoch!=now.boundary.epoch || v.total!=now.sources) return 0;
    n=r2_ci_inventory_native_binding_owned_tx(db,&now.boundary,&v,layout,expected,projected);
    if(n==1) *out=v;
    return n;
}
static inline int r2_ci_inventory_native_observed_owned_tx(sqlite3 *db,const R2CIInventoryState *catalog,
    R2CIInventoryNativeState *out,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{return r2_ci_inventory_native_observed_snapshot_tx(db,catalog,out,layout,expected,projected,0);}

static inline int r2_ci_inventory_native_observed_using_tx(sqlite3 *db,const R2CIInventoryState *catalog,
    R2CIInventoryNativeState *out,R2CIIndexBinding layout,const void *expected)
{return r2_ci_inventory_native_observed_owned_tx(db,catalog,out,layout,expected,NULL);}

static inline int r2_ci_inventory_native_observed_tx(sqlite3 *db,const R2CIInventoryState *catalog,
    R2CIInventoryNativeState *out)
{return r2_ci_inventory_native_observed_using_tx(db,catalog,out,NULL,NULL);}
#endif
