#ifndef R2_CI_HISTORY_EPOCH_H
#define R2_CI_HISTORY_EPOCH_H
#include "r2_ci_candidate.h"

/* A global serial allocator plus candidate-local last-change stamps.
 * Unrelated source changes do not restart an existing concept's long
 * reduction. An owner availability/generation change affecting the
 * supported lineage owners, or a reference identity rewrite, advances
 * a shared boundary. Identical rereads leave all relevant stamps alone.
 * Triggers execute for older writers as well. This is an observed index
 * boundary, not detection of unobserved native edits. */
#define R2_CI_EPOCH_BUMP "UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1;"
#define R2_CI_EPOCH_SERIAL "(SELECT serial FROM ci_history_epoch WHERE id=1)"
#define R2_CI_EPOCH_BARRIER "UPDATE ci_history_epoch_barrier SET serial=" R2_CI_EPOCH_SERIAL " WHERE id=1;"
#define R2_CI_EPOCH_STAMP(ID) "INSERT INTO ci_history_candidate_epoch(candidate,serial) VALUES(" ID "," R2_CI_EPOCH_SERIAL ") " \
    "ON CONFLICT(candidate) DO UPDATE SET serial=excluded.serial;"
#define R2_CI_EPOCH_REF_KEY(ROW) "(generation=" ROW ".generation AND owner=" ROW ".owner AND native_id=" ROW ".native_id)"
#define R2_CI_EPOCH_REF(ROW) "(SELECT id FROM ci_ref WHERE " R2_CI_EPOCH_REF_KEY(ROW) ")"
#define R2_CI_EPOCH_REFS "(SELECT id FROM ci_ref WHERE " R2_CI_EPOCH_REF_KEY("old") " OR " R2_CI_EPOCH_REF_KEY("new") ")"
/* A semantic source change publishes a reference-local pending stamp.
 * The producer never enumerates its dependent candidates. Membership
 * mutations continue to stamp their own candidate in the same transaction. */
#define R2_CI_EPOCH_DEPENDENTS(REFS) \
    "INSERT INTO ci_revision_epoch_pending(kind,ref,serial,after_candidate) SELECT 1,id," R2_CI_EPOCH_SERIAL ",0 FROM ci_ref " \
    "WHERE id IN " REFS " AND (EXISTS(SELECT 1 FROM ci_candidate_evidence WHERE evidence=ci_ref.id) " \
    "OR EXISTS(SELECT 1 FROM ci_candidate_evidence WHERE root=ci_ref.id)) " \
    "ON CONFLICT(kind,ref) DO UPDATE SET serial=excluded.serial,after_candidate=0;"

/* Historical stores without the deferred-stamp table retain the eager
 * trigger contract. A partial schema missing a table named by its new
 * triggers must not silently fall back to stale local stamps. */
static inline int r2_ci_epoch_pending_present(sqlite3 *db)
{
    int64_t n=0;
    if(!db || r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_revision_epoch_pending';",&n)) return -1;
    if(n==1) return 1;
    if(n || r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='trigger' AND tbl_name='ci_source_revision' "
        "AND instr(sql,'ci_revision_epoch_pending')>0;",&n) || n) return -1;
    return 0;
}

/* A checked-through certificate is only a derived proof of absence of
 * unmaterialized changes through a serial. The candidate-local stamp is
 * still the effective epoch; never use the global serial as that epoch.
 * Membership changes and shared barriers allocate a newer direct stamp,
 * which dominates every earlier certificate. */
enum {R2_CI_EPOCH_READ_MAX=32,R2_CI_EPOCH_DEFERRED=-2};
static inline int r2_ci_epoch_checked_present(sqlite3 *db)
{
    int64_t n=0;
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_revision_epoch_checked';",&n) ||
        (n!=0 && n!=1)) return -1;
    return (int)n;
}
static inline int r2_ci_epoch_checked_tx(sqlite3 *db,int kind,int64_t candidate,int64_t upper,int64_t *out)
{
    *out=0;
    int present=r2_ci_epoch_checked_present(db);
    if(present<=0) return present;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,
        "SELECT through_serial FROM main.ci_revision_epoch_checked WHERE kind=?1 AND candidate=?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,kind);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t v=0;
    if(rc==SQLITE_ROW) {
        v=sqlite3_column_int64(st,0);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && v>0 && v<=upper?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *out=v;return 0;
}
static inline int r2_ci_epoch_direct_tx(sqlite3 *db,int kind,int64_t candidate,int64_t *out)
{
    *out=0;
    const char *sql=kind==1?
        "SELECT max(b.serial,coalesce(c.serial,0)) FROM main.ci_history_epoch_barrier b "
        "LEFT JOIN main.ci_history_candidate_epoch c ON c.candidate=?1 WHERE b.id=1;":
        "SELECT max(b.serial,coalesce(c.serial,0)) FROM main.ci_history_epoch_barrier b "
        "LEFT JOIN main.ci_inventory_extra_epoch c ON c.candidate=?1 WHERE b.id=1;";
    if(!db || sqlite3_get_autocommit(db) || candidate<=0 || (kind!=1 && kind!=2)) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t v=0;
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {
        v=sqlite3_column_int64(st,0);rc=sqlite3_step(st);
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || v<=0) return -1;
    *out=v;return 0;
}
/* Indexed membership probes are independent of classification count. */
static inline int r2_ci_epoch_member_tx(sqlite3 *db,int kind,int64_t candidate,int64_t ref)
{
    const char *sql=kind==1?
        "SELECT EXISTS(SELECT 1 FROM main.ci_candidate_evidence INDEXED BY ci_candidate_evidence_cue WHERE evidence=?2 AND candidate=?1) OR "
        "EXISTS(SELECT 1 FROM main.ci_candidate_evidence INDEXED BY ci_candidate_root_cue WHERE root=?2 AND candidate=?1);":
        "SELECT EXISTS(SELECT 1 FROM main.ci_candidate WHERE id=?1 AND (subject=?2 OR object=?2)) OR "
        "EXISTS(SELECT 1 FROM main.ci_candidate_cue INDEXED BY ci_candidate_cue_source WHERE source=?2 AND candidate=?1);";
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,ref);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int n=-1;
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {
        n=sqlite3_column_int(st,0);
        rc=(n==0 || n==1)?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?n:-1;
}
/* The LIMIT is on changed keys BEFORE applying the membership predicate.
 * Otherwise an absent match could still scan the entire pending ledger.
 * Descending readers may stop at the first match (the exact maximum).
 * Ascending maintenance scans a finite prefix, materializing its maximum.
 * An extra row witnesses incomplete coverage; never certify its serial,
 * including a two-key change with a shared serial at a page boundary. */
static inline int r2_ci_epoch_scan_tx(sqlite3 *db,int kind,int64_t candidate,int64_t floor,
    int64_t upper,int oldest,int64_t *match,int64_t *through)
{
    *match=0;*through=floor;
    const char *sql=oldest?
        "SELECT serial,ref FROM main.ci_revision_epoch_pending INDEXED BY ci_revision_epoch_pending_read "
        "WHERE kind=?1 AND serial>?2 ORDER BY serial,ref LIMIT ?3;":
        "SELECT serial,ref FROM main.ci_revision_epoch_pending INDEXED BY ci_revision_epoch_pending_read "
        "WHERE kind=?1 AND serial>?2 ORDER BY serial DESC,ref DESC LIMIT ?3;";
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,kind);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,floor);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,R2_CI_EPOCH_READ_MAX+1);
    unsigned seen=0;int more=0,ok=1,exact=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t serial=sqlite3_column_int64(st,0),ref=sqlite3_column_int64(st,1);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || serial<=floor || serial>upper ||
            sqlite3_column_type(st,1)!=SQLITE_INTEGER || ref<=0) {ok=0;break;}
        if(seen==R2_CI_EPOCH_READ_MAX) {
            more=1;if(oldest) *through=serial-1;
            break;
        }
        seen++;
        int member=r2_ci_epoch_member_tx(db,kind,candidate,ref);
        if(member<0) {ok=0;break;}
        if(member) {
            if(serial>*match) *match=serial;
            if(!oldest) {exact=1;break;}
        }
    }
    if(!more && rc==SQLITE_DONE) *through=upper;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok || (!more && !exact && rc!=SQLITE_DONE)) return -1;
    return more;
}
static inline int r2_ci_epoch_pending_max_tx(sqlite3 *db,int kind,int64_t candidate,int64_t base,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!db || sqlite3_get_autocommit(db) || candidate<=0 || base<=0 || (kind!=1 && kind!=2)) return -1;
    int present=r2_ci_epoch_pending_present(db);
    if(present<0) return -1;
    if(!present) {*out=base;return 0;}
    int64_t upper=0,checked=0;
    if(r2_ci_scalar(db,"SELECT serial FROM main.ci_history_epoch WHERE id=1;",&upper) ||
        upper<base || r2_ci_epoch_checked_tx(db,kind,candidate,upper,&checked)) return -1;
    int64_t floor=base>checked?base:checked,match=0,through=0;
    int n=r2_ci_epoch_scan_tx(db,kind,candidate,floor,upper,0,&match,&through);
    if(n<0) return -1;
    /* No negative witness is published on an incomplete search. A
       caller requiring a current review must defer, not use an older
       epoch or reinterpret uncertainty as a changed source. */
    if(n && !match) return R2_CI_EPOCH_DEFERRED;
    *out=match>base?match:base;return 0;
}
/* Return 1 or 2 only for a candidate whose exact proof needs another
 * bounded page, 0 if both epoch reads are exact, -1 for actual failure.
 * The inventory's effective base includes the exact history epoch. */
static inline int r2_ci_epoch_candidate_proof_needed_tx(sqlite3 *db,int64_t candidate,int64_t *base)
{
    *base=0;
    int present=r2_ci_epoch_pending_present(db);
    if(present<=0) return present;
    int64_t h=0,v=0,epoch=0,any=0;
    if(r2_ci_scalar(db,"SELECT EXISTS(SELECT 1 FROM main.ci_revision_epoch_pending);",&any) ||
        (any!=0 && any!=1)) return -1;
    if(!any) return 0;
    if(r2_ci_epoch_direct_tx(db,1,candidate,&h)) return -1;
    int n=r2_ci_epoch_pending_max_tx(db,1,candidate,h,&epoch);
    if(n==R2_CI_EPOCH_DEFERRED) {*base=h;return 1;}
    if(n || r2_ci_scalar(db,"SELECT EXISTS(SELECT 1 FROM main.ci_revision_epoch_pending WHERE kind=2);",&any) ||
        (any!=0 && any!=1)) return -1;
    /* History-only initializers may have no inventory tables yet. No
       inventory proof is needed until a kind-2 invalidation exists. */
    if(!any) return 0;
    if(r2_ci_epoch_direct_tx(db,2,candidate,&v)) return -1;
    if(epoch>v) v=epoch;
    n=r2_ci_epoch_pending_max_tx(db,2,candidate,v,&epoch);
    if(n==R2_CI_EPOCH_DEFERRED) {*base=v;return 2;}
    return n?-1:0;
}
/* One candidate proof page, committed by the existing knowledge owner.
 * Advancing the proof does NOT advance an unrelated candidate's epoch.
 * Coalesced or drained keys remain safe: newer serials are inspected
 * subsequently, and retired keys have already stamped all members. */
static inline int r2_ci_epoch_candidate_certify_owned_tx(sqlite3 *db,int64_t candidate)
{
    if(!db || candidate<=0 || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    int present=r2_ci_epoch_pending_present(db);
    if(present<=0) return present;
    present=r2_ci_epoch_checked_present(db);
    if(present<=0) return present; /* older prepared catalogue: drain only */
    int64_t base=0,upper=0,checked=0,match=0,through=0;
    int kind=r2_ci_epoch_candidate_proof_needed_tx(db,candidate,&base);
    if(kind<=0) return kind;
    if(r2_ci_scalar(db,"SELECT serial FROM main.ci_history_epoch WHERE id=1;",&upper) ||
        upper<base || r2_ci_epoch_checked_tx(db,kind,candidate,upper,&checked)) return -1;
    int64_t floor=base>checked?base:checked;
    if(r2_ci_epoch_scan_tx(db,kind,candidate,floor,upper,1,&match,&through)<0 || through<=floor) return -1;
    sqlite3_stmt *st=NULL;int rc=SQLITE_OK;
    if(match) {
        rc=sqlite3_prepare_v2(db,kind==1?
            "INSERT INTO main.ci_history_candidate_epoch(candidate,serial) VALUES(?1,?2) "
            "ON CONFLICT(candidate) DO UPDATE SET serial=excluded.serial WHERE excluded.serial>ci_history_candidate_epoch.serial;":
            "INSERT INTO main.ci_inventory_extra_epoch(candidate,serial) VALUES(?1,?2) "
            "ON CONFLICT(candidate) DO UPDATE SET serial=excluded.serial WHERE excluded.serial>ci_inventory_extra_epoch.serial;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,match);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        int64_t stamp=0;
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE ||
            r2_ci_epoch_direct_tx(db,kind,candidate,&stamp) || stamp<match) return -1;
    }
    st=NULL;rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_revision_epoch_checked(kind,candidate,through_serial) VALUES(?1,?2,?3) "
        "ON CONFLICT(kind,candidate) DO UPDATE SET through_serial=excluded.through_serial "
        "WHERE excluded.through_serial>ci_revision_epoch_checked.through_serial;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,kind);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,through);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_DONE && sqlite3_changes(db)==1;
    return sqlite3_finalize(st)==SQLITE_OK && ok &&
        !r2_ci_epoch_checked_tx(db,kind,candidate,upper,&checked) && checked==through?1:-1;
}
static inline int r2_ci_epoch_candidate_certify_using(sqlite3 *db,int64_t candidate,
    R2CIIndexBinding layout,const void *expected)
{
    if(!db || !sqlite3_get_autocommit(db) || (!layout && !r2_ci_schema_ready(db)) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=(!layout || layout(db,expected))?r2_ci_epoch_candidate_certify_owned_tx(db,candidate):-1;
    if(n>=0 && layout && !layout(db,expected)) n=-1;
    return r2_ci_finish(db,n>=0)?-1:n;
}

/* A scheduling hint only. A write owner must establish the actual
 * pending row again in its own transaction before advancing it. */
static inline int r2_ci_epoch_pending_has(sqlite3 *db)
{
    int present=r2_ci_epoch_pending_present(db);int64_t n=0;
    if(present<=0) return present;
    if(r2_ci_scalar(db,"SELECT EXISTS(SELECT 1 FROM main.ci_revision_epoch_pending);",&n) || (n!=0 && n!=1)) return -1;
    return (int)n;
}

/* Seek the next distinct candidate in each sorted reverse index. Repeated
 * classifications of the same candidate never expand a page of work.
 * The index searches are independent, then merge their at-most-three
 * minima. The producer does not build a materialized dependent list. */
static inline int r2_ci_epoch_next_candidate_tx(sqlite3 *db,int kind,int64_t ref,int64_t after,int64_t *out)
{
    *out=0;
    const char *const history[]={
        "SELECT candidate FROM main.ci_candidate_evidence INDEXED BY ci_candidate_evidence_cue WHERE evidence=?1 AND candidate>?2 ORDER BY candidate LIMIT 1;",
        "SELECT candidate FROM main.ci_candidate_evidence INDEXED BY ci_candidate_root_cue WHERE root=?1 AND candidate>?2 ORDER BY candidate LIMIT 1;"
    };
    const char *const inventory[]={
        "SELECT id FROM main.ci_candidate INDEXED BY ci_candidate_subject WHERE subject=?1 AND id>?2 ORDER BY id LIMIT 1;",
        "SELECT id FROM main.ci_candidate INDEXED BY ci_candidate_object WHERE object=?1 AND id>?2 ORDER BY id LIMIT 1;",
        "SELECT candidate FROM main.ci_candidate_cue INDEXED BY ci_candidate_cue_source WHERE source=?1 AND candidate>?2 ORDER BY candidate LIMIT 1;"
    };
    if((kind!=1 && kind!=2) || ref<=0 || after<0) return -1;
    const char *const *sql=kind==1?history:inventory;
    int count=kind==1?2:3;int64_t next=0;
    for(int i=0;i<count;i++) {
        sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,sql[i],-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,ref);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,after);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(rc==SQLITE_ROW) {
            int64_t id=sqlite3_column_int64(st,0);
            if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=after) rc=SQLITE_ERROR;
            else {if(!next || id<next) next=id;rc=sqlite3_step(st);}
        }
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    }
    *out=next;return next?1:0;
}

enum {R2_CI_EPOCH_DRAIN_MAX=16};
/* One restartable page of one pending key, in oldest-serial order.
 * The same transaction stamps the candidates and advances/deletes the
 * exact row. Newer membership stamps dominate old pending work, so a
 * removed link or an insertion behind the cursor cannot lose invalidation.
 * A repeated revision resets that key's cursor with the new serial.
 * 1 durable page/retirement, 0 idle, -1 rollback required. */
static inline int r2_ci_epoch_drain_owned_tx(sqlite3 *db)
{
    if(!db || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    int present=r2_ci_epoch_pending_present(db);if(present<=0) return present;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT p.kind,p.ref,p.serial,p.after_candidate,e.serial "
        "FROM main.ci_revision_epoch_pending p INDEXED BY ci_revision_epoch_pending_order "
        "CROSS JOIN main.ci_history_epoch e WHERE e.id=1 ORDER BY p.serial,p.kind,p.ref LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW,kind=0;int64_t ref=0,serial=0,after=0;
    if(found) {
        kind=sqlite3_column_int(st,0);ref=sqlite3_column_int64(st,1);
        serial=sqlite3_column_int64(st,2);after=sqlite3_column_int64(st,3);
        int ok=(kind==1 || kind==2) && ref>0 && serial>0 && after>=0 && serial<=sqlite3_column_int64(st,4);
        for(int i=0;i<5;i++) ok=ok && sqlite3_column_type(st,i)==SQLITE_INTEGER;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) {
        /* Missing allocator must not masquerade as an empty pending set. */
        return r2_ci_epoch_pending_has(db)==0?0:-1;
    }
    const int64_t start=after;int complete=0;
    for(unsigned i=0;i<R2_CI_EPOCH_DRAIN_MAX;i++) {
        int64_t next=0;int n=r2_ci_epoch_next_candidate_tx(db,kind,ref,after,&next);
        if(n<0) return -1;
        if(!n) {complete=1;break;}
        st=NULL;rc=sqlite3_prepare_v2(db,kind==1?
            "INSERT INTO main.ci_history_candidate_epoch(candidate,serial) VALUES(?1,?2) "
            "ON CONFLICT(candidate) DO UPDATE SET serial=excluded.serial WHERE excluded.serial>ci_history_candidate_epoch.serial;":
            "INSERT INTO main.ci_inventory_extra_epoch(candidate,serial) VALUES(?1,?2) "
            "ON CONFLICT(candidate) DO UPDATE SET serial=excluded.serial WHERE excluded.serial>ci_inventory_extra_epoch.serial;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,next);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,serial);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
        after=next;
    }
    st=NULL;rc=sqlite3_prepare_v2(db,complete?
        "DELETE FROM main.ci_revision_epoch_pending WHERE kind=?1 AND ref=?2 AND serial=?3 AND after_candidate=?4;":
        "UPDATE main.ci_revision_epoch_pending SET after_candidate=?5 WHERE kind=?1 AND ref=?2 AND serial=?3 AND after_candidate=?4;",-1,&st,NULL);
    const int64_t values[]={kind,ref,serial,start,after};
    for(int i=0;rc==SQLITE_OK && i<(complete?4:5);i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_DONE && sqlite3_changes(db)==1;
    return sqlite3_finalize(st)==SQLITE_OK && ok?1:-1;
}
static inline int r2_ci_epoch_drain_using(sqlite3 *db,R2CIIndexBinding layout,const void *expected)
{
    if(!db || !sqlite3_get_autocommit(db) || (!layout && !r2_ci_schema_ready(db)) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=(!layout || layout(db,expected))?r2_ci_epoch_drain_owned_tx(db):-1;
    if(n>=0 && layout && !layout(db,expected)) n=-1;
    return r2_ci_finish(db,n>=0)?-1:n;
}

static inline int r2_ci_history_epoch_read_tx(sqlite3 *db,int64_t candidate,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!db || sqlite3_get_autocommit(db) || candidate<=0) return -1;
    int64_t v=0;
    if(r2_ci_epoch_direct_tx(db,1,candidate,&v)) return -1;
    return r2_ci_epoch_pending_max_tx(db,1,candidate,v,out);
}
/* Compare the exact SQLite-stored trigger definition in the owned schema
 * transaction. A missing or different definition requires migration; a
 * read failure must fail initialization rather than bless an unknown body.
 * SQLite stores CREATE TRIGGER without IF NOT EXISTS or the main qualifier. */
static inline int r2_ci_revision_trigger_current_tx(sqlite3 *db,const char *name,const char *definition)
{
    if(!db || sqlite3_get_autocommit(db) || !name || !definition) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT sql FROM main.sqlite_schema WHERE type='trigger' AND name=?1 AND tbl_name='ci_source_revision';",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,1,name,-1,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int current=0;
    if(rc==SQLITE_ROW) {
        const unsigned char *actual=sqlite3_column_text(st,0);
        size_t n=strlen(definition);
        if(sqlite3_column_type(st,0)!=SQLITE_TEXT || !actual) rc=SQLITE_ERROR;
        else {
            current=(size_t)sqlite3_column_bytes(st,0)==n && !memcmp(actual,definition,n);
            rc=sqlite3_step(st);
        }
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?current:-1;
}

#define R2_CI_HIST_REV_INSERT "ci_hist_epoch_v2_revision_insert AFTER INSERT ON ci_source_revision " \
    "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_DEPENDENTS(R2_CI_EPOCH_REF("new")) " END"
#define R2_CI_HIST_REV_DELETE "ci_hist_epoch_v2_revision_delete AFTER DELETE ON ci_source_revision " \
    "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_DEPENDENTS(R2_CI_EPOCH_REF("old")) " END"
#define R2_CI_HIST_REV_UPDATE "ci_hist_epoch_v3_revision_update AFTER UPDATE ON ci_source_revision " \
    "WHEN new.generation IS NOT old.generation OR new.owner IS NOT old.owner OR new.native_id IS NOT old.native_id " \
    "OR new.revision IS NOT old.revision OR new.status IS NOT old.status OR new.known IS NOT old.known " \
    "OR new.format IS NOT old.format OR new.digest IS NOT old.digest " \
    "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_DEPENDENTS(R2_CI_EPOCH_REFS) " END"

static inline int r2_ci_history_epoch_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_history_epoch("
        "id INTEGER PRIMARY KEY CHECK(id=1),"
        "serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0));"
        "INSERT INTO main.ci_history_epoch(id,serial) VALUES(1,1) ON CONFLICT(id) DO NOTHING;"
        "CREATE TABLE IF NOT EXISTS main.ci_history_epoch_barrier("
        "id INTEGER PRIMARY KEY CHECK(id=1),serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0));"
        "INSERT INTO main.ci_history_epoch_barrier SELECT id,serial FROM main.ci_history_epoch WHERE id=1 ON CONFLICT(id) DO NOTHING;"
        "CREATE TABLE IF NOT EXISTS main.ci_history_candidate_epoch("
        "candidate INTEGER PRIMARY KEY CHECK(candidate>0),serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0));"
        "CREATE TABLE IF NOT EXISTS main.ci_revision_epoch_pending("
        "kind INTEGER NOT NULL CHECK(kind IN(1,2)),ref INTEGER NOT NULL CHECK(ref>0),"
        "serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0),"
        "after_candidate INTEGER NOT NULL CHECK(typeof(after_candidate)='integer' AND after_candidate>=0),"
        "PRIMARY KEY(kind,ref));"
        "CREATE INDEX IF NOT EXISTS main.ci_revision_epoch_pending_read ON ci_revision_epoch_pending(kind,serial DESC,ref DESC);"
        "CREATE INDEX IF NOT EXISTS main.ci_revision_epoch_pending_order ON ci_revision_epoch_pending(serial,kind,ref);"
        "CREATE TABLE IF NOT EXISTS main.ci_revision_epoch_checked("
        "kind INTEGER NOT NULL CHECK(kind IN(1,2)),candidate INTEGER NOT NULL CHECK(candidate>0),"
        "through_serial INTEGER NOT NULL CHECK(typeof(through_serial)='integer' AND through_serial>0),"
        "PRIMARY KEY(kind,candidate));"
        /* Replace only the experimental global-only epoch triggers.
           Existing source and classification tables remain untouched. */
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_revision_insert;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_revision_delete;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_revision_update;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_owner_insert;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_owner_delete;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_owner_update;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_evidence_insert;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_evidence_delete;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_evidence_update;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_candidate_update;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_candidate_delete;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_ref_update;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_ref_delete;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_v2_revision_update;"
        "",
        NULL,NULL,NULL)==SQLITE_OK;
    /* Ordinary reopen must preserve a durable cursor's schema identity.
     * Replace the complete current revision-trigger group only on migration. */
    if(ok) {
        const int current_insert=r2_ci_revision_trigger_current_tx(db,"ci_hist_epoch_v2_revision_insert","CREATE TRIGGER " R2_CI_HIST_REV_INSERT);
        const int current_delete=r2_ci_revision_trigger_current_tx(db,"ci_hist_epoch_v2_revision_delete","CREATE TRIGGER " R2_CI_HIST_REV_DELETE);
        const int current_update=r2_ci_revision_trigger_current_tx(db,"ci_hist_epoch_v3_revision_update","CREATE TRIGGER " R2_CI_HIST_REV_UPDATE);
        ok=current_insert>=0 && current_delete>=0 && current_update>=0;
        if(ok && !(current_insert && current_delete && current_update)) ok=sqlite3_exec(db,
            "DROP TRIGGER IF EXISTS main.ci_hist_epoch_v2_revision_insert;"
            "DROP TRIGGER IF EXISTS main.ci_hist_epoch_v2_revision_delete;"
            "DROP TRIGGER IF EXISTS main.ci_hist_epoch_v3_revision_update;"
            "CREATE TRIGGER IF NOT EXISTS main." R2_CI_HIST_REV_INSERT ";"
            "CREATE TRIGGER IF NOT EXISTS main." R2_CI_HIST_REV_DELETE ";"
            "CREATE TRIGGER IF NOT EXISTS main." R2_CI_HIST_REV_UPDATE ";",
            NULL,NULL,NULL)==SQLITE_OK;
    }
    /* Keep original SQLite trigger creation order: revision triggers first. */
    if(ok) ok=sqlite3_exec(db,
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_owner_insert AFTER INSERT ON ci_owner_probe WHEN new.owner IN(2,5) "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_BARRIER " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_owner_delete AFTER DELETE ON ci_owner_probe WHEN old.owner IN(2,5) "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_BARRIER " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_owner_update AFTER UPDATE ON ci_owner_probe "
        "WHEN (new.owner IN(2,5) OR old.owner IN(2,5)) AND "
        "(new.owner IS NOT old.owner OR new.status IS NOT old.status OR new.generation IS NOT old.generation) "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_BARRIER " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_evidence_insert AFTER INSERT ON ci_candidate_evidence "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_STAMP("new.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_evidence_delete AFTER DELETE ON ci_candidate_evidence "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_STAMP("old.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_evidence_update AFTER UPDATE ON ci_candidate_evidence "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_STAMP("old.candidate") R2_CI_EPOCH_STAMP("new.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_candidate_update AFTER UPDATE ON ci_candidate "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_STAMP("old.id") R2_CI_EPOCH_STAMP("new.id") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_candidate_delete AFTER DELETE ON ci_candidate "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_STAMP("old.id") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_ref_update AFTER UPDATE ON ci_ref "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_BARRIER " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_ref_delete AFTER DELETE ON ci_ref "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_BARRIER " END;",
        NULL,NULL,NULL)==SQLITE_OK;
    int64_t epoch=0;
    /* Initialization is not a request for candidate 1's current proof.
       A valid retained backlog may require multiple scheduler pages. */
    if(ok) ok=!r2_ci_epoch_direct_tx(db,1,1,&epoch);
    return r2_ci_finish(db,ok);
}
#undef R2_CI_HIST_REV_INSERT
#undef R2_CI_HIST_REV_DELETE
#undef R2_CI_HIST_REV_UPDATE
#undef R2_CI_EPOCH_DEPENDENTS
#undef R2_CI_EPOCH_REF_KEY
#undef R2_CI_EPOCH_REFS
#undef R2_CI_EPOCH_REF
#undef R2_CI_EPOCH_STAMP
#undef R2_CI_EPOCH_BARRIER
#undef R2_CI_EPOCH_SERIAL
#undef R2_CI_EPOCH_BUMP
#endif
