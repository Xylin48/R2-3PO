#ifndef R2_CI_EXTENDED_RANK_VERIFY_H
#define R2_CI_EXTENDED_RANK_VERIFY_H
#include "r2_ci_extended_root_verify.h"

/* Once individual dispositions are unique, canonical, strictly ordered
 * and no greater than their tails, the union covers the exact prefix
 * iff its count equals the number of Life Log roots through that tail.
 * The rank proof is independent of dispositions; it can be extended
 * across ordinary appends or rebuilt in bounded catalog pages. */
typedef struct {
    int64_t after,roots;
    unsigned char scope[32];
} R2CIExtendedRankCursor;

static inline int r2_ci_extended_rank_scope_using(const R2CIExtendedScopeInputs *inputs,
    const unsigned char *placement,const R2CIExtendedSession *p,unsigned char out[32])
{
    int64_t fields[]={p->thread,p->candidate,p->epoch,
        inputs->candidate_audit,inputs->global_audit,inputs->work_schema,inputs->index_schema};
    unsigned char base[32];
    if(r2_ci_extended_gap_hash(inputs->names==R2_CI_STAGE_NAMES_LEGACY?
        "R2-CI-catalog-rank-v1":"R2-CI-catalog-rank-v1-shared",p->review,p->inventory,fields,
        sizeof(fields)/sizeof(fields[0]),base)) return -1;
    if(!placement) {memcpy(out,base,32);return 0;}
    return r2_ci_extended_gap_hash("R2-CI-prepared-rank-scope-v1",base,placement,NULL,0,out);
}

static inline int r2_ci_extended_rank_scope_named(sqlite3 *work,sqlite3 *index,R2CIStageNames names,
    const R2CIExtendedSession *p,unsigned char out[32])
{
    R2CIExtendedScopeInputs inputs;
    if(r2_ci_extended_scope_inputs(work,index,names,p->candidate,&inputs)) return -1;
    return r2_ci_extended_rank_scope_using(&inputs,NULL,p,out);
}

static inline int r2_ci_extended_rank_scope(sqlite3 *work,sqlite3 *index,
    const R2CIExtendedSession *s,unsigned char out[32])
{return r2_ci_extended_rank_scope_named(work,index,R2_CI_STAGE_NAMES_LEGACY,s,out);}

static inline int r2_ci_extended_rank_hash(const R2CIExtendedRankCursor *c,unsigned char out[32])
{
    const int64_t fields[]={c->after,c->roots};
    return r2_ci_extended_gap_hash("R2-CI-rank-cursor-v1",c->scope,NULL,fields,2,out);
}

static inline int r2_ci_extended_rank_load_tx(sqlite3 *work,int64_t thread,R2CIExtendedRankCursor *c)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT after_ref,roots,proof FROM main.ci_extended_rank_cursor_v1 "
        "WHERE thread=?1 AND scope=?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,c->scope,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        c->after=sqlite3_column_int64(st,0);c->roots=sqlite3_column_int64(st,1);
        unsigned char saved[32],actual[32];
        int ok=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER &&
            c->after>0 && c->roots>=0 && c->roots<=c->after &&
            !r2_ci_extended_blob(st,2,saved,32) && !r2_ci_extended_rank_hash(c,actual) && !memcmp(saved,actual,32);
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

static inline int r2_ci_extended_rank_save_tx(sqlite3 *work,int64_t thread,const R2CIExtendedRankCursor *c)
{
    unsigned char proof[32];
    if(r2_ci_extended_rank_hash(c,proof)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"INSERT INTO main.ci_extended_rank_cursor_v1(thread,scope,after_ref,roots,proof) "
        "VALUES(?1,?2,?3,?4,?5) ON CONFLICT(thread) DO UPDATE SET scope=excluded.scope,"
        "after_ref=excluded.after_ref,roots=excluded.roots,proof=excluded.proof;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,c->scope,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,c->after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,c->roots);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,proof,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1?0:-1;
}

/* Bound the physical catalog rows examined, including mirrors, rather
 * than LIMITing only the roots after an unbounded owner filter. */
static inline int r2_ci_extended_rank_page_tx(sqlite3 *index,const R2CIInventoryState *catalog,
    int64_t target,int64_t expected,R2CIExtendedRankCursor *c)
{
    R2CIInventoryState now={0};
    int n=r2_ci_inventory_observed_tx(index,catalog->boundary.candidate,&now);
    if(n!=1) return n;
    if(!r2_ci_inventory_state_same(catalog,&now)) return 0;
    if(c->roots>expected || c->after>target) return -1;
    if(c->after==target) return c->roots==expected?1:-1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,"SELECT s.source,r.generation,r.owner,r.native_id FROM main.ci_inventory_source s "
        "LEFT JOIN main.ci_ref r ON r.id=s.source WHERE s.candidate=?1 AND s.epoch=?2 "
        "AND s.source>?3 AND s.source<=?4 ORDER BY s.source LIMIT ?5;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,catalog->boundary.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,catalog->boundary.epoch);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,c->after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,target);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,5,R2_CI_INVENTORY_PAGE_MAX);
    size_t count=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        R2EvidenceKey key={0};
        int64_t ref=sqlite3_column_int64(st,0);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || ref<=c->after || ref>target ||
            r2_ci_relation_key(st,1,&key) || (ref==target && key.owner!=R2_EVIDENCE_LIFE_LOG)) {
            rc=SQLITE_ERROR;break;
        }
        if(key.owner==R2_EVIDENCE_LIFE_LOG) {
            if(c->roots==expected) {rc=SQLITE_ERROR;break;}
            c->roots++;
        }
        c->after=ref;count++;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(c->after==target) return c->roots==expected?1:-1;
    return count==R2_CI_INVENTORY_PAGE_MAX?1:-1;
}

/* Read a catalog rank from a pinned snapshot, then save only the derived
 * proof in workspace. A mutation during cursor write cannot commit a
 * historical disposition change. Neither database transaction spans
 * a native read or the other database's transaction. */
static inline int r2_ci_extended_rank_verify_step(sqlite3 *work,sqlite3 *index,
    const R2CIExtendedProgress *p,const R2CIInventoryState *catalog)
{
    if(p->done<0 || p->gaps<0 || p->deferred<0 || p->done>p->session.total ||
        p->gaps>p->session.total-p->done || p->deferred>p->session.total-p->done-p->gaps) return -1;
    int64_t expected=p->done+p->gaps+p->deferred,target=p->traversed_after,thread=p->session.thread;
    if(!expected) return target?-1:1;
    if(target<=0) return -1;
    R2CIExtendedRankCursor c={0};
    if(r2_ci_extended_rank_scope(work,index,&p->session,c.scope) ||
        sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=!r2_ci_extended_rank_load_tx(work,thread,&c);
    if(r2_ci_finish(work,ok)) return -1;
    if(c.after>target) {c.after=0;c.roots=0;} /* new or shorter pass */
    int64_t before=c.after;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_extended_rank_page_tx(index,catalog,target,expected,&c);
    if(r2_ci_finish(index,n>=0)) return -1;
    if(n!=1) return n;
    unsigned char scope[32];
    if(r2_ci_extended_rank_scope(work,index,&p->session,scope)) return -1;
    if(memcmp(scope,c.scope,32)) return 0;
    if(c.after!=before) {
        if(sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
        int64_t epoch=0,after=0;
        R2CIExtendedRankCursor saved={0};memcpy(saved.scope,c.scope,32);
        ok=!r2_ci_audit_epoch(work,thread,&epoch) &&
            !r2_ci_extended_rank_save_tx(work,thread,&c) &&
            !r2_ci_extended_rank_load_tx(work,thread,&saved) &&
            saved.after==c.after && saved.roots==c.roots &&
            !r2_ci_audit_epoch(work,thread,&after) && after==epoch;
        if(r2_ci_finish(work,ok)) return -1;
    }
    return c.after==target && c.roots==expected?1:0;
}

/* Shared-file selection owns one validated write snapshot for the
 * workspace proof and independent index catalog. No native read here.
 * A return of 0 may commit a bounded checked prefix, never a selection. */
/* A prepared prefix is scoped to its physical placement and knowledge
 * identity, not merely equal mutation counters in another clone. */
static inline int r2_ci_extended_rank_scope_owned(sqlite3 *work,sqlite3 *index,
    const unsigned char *placement,const R2CIExtendedSession *p,unsigned char out[32])
{
    R2CIExtendedScopeInputs inputs;
    if(!work || !index || (work==index?placement!=NULL:placement==NULL) ||
        r2_ci_extended_scope_inputs(work,index,work==index?R2_CI_STAGE_NAMES_INDEX:R2_CI_STAGE_NAMES_LEGACY,
            p->candidate,&inputs)) return -1;
    return r2_ci_extended_rank_scope_using(&inputs,placement,p,out);
}

static inline int r2_ci_extended_rank_verify_owned_tx(sqlite3 *work,sqlite3 *index,
    const unsigned char *placement,
    const R2CIExtendedProgress *p,const R2CIInventoryState *catalog)
{
    if(!work || !index || !p || !catalog || sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index) ||
        (work==index?placement!=NULL:placement==NULL) ||
        sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE ||
        p->done<0 || p->gaps<0 || p->deferred<0 || p->done>p->session.total ||
        p->gaps>p->session.total-p->done || p->deferred>p->session.total-p->done-p->gaps) return -1;
    int64_t expected=p->done+p->gaps+p->deferred,target=p->traversed_after,thread=p->session.thread;
    if(!expected) return target?-1:1;
    if(target<=0) return -1;
    R2CIExtendedRankCursor c={0};
    int64_t epoch=0,after=0;
    if(r2_ci_audit_epoch_named(work,work==index?R2_CI_STAGE_NAMES_WORKSPACE:R2_CI_STAGE_NAMES_LEGACY,thread,&epoch) ||
        r2_ci_extended_rank_scope_owned(work,index,placement,&p->session,c.scope) ||
        r2_ci_extended_rank_load_tx(work,thread,&c)) return -1;
    if(c.after>target) {c.after=0;c.roots=0;}
    int64_t before=c.after;
    int n=r2_ci_extended_rank_page_tx(index,catalog,target,expected,&c);
    if(n!=1) return n;
    if(c.after!=before) {
        R2CIExtendedRankCursor saved={0};memcpy(saved.scope,c.scope,32);
        if(r2_ci_extended_rank_save_tx(work,thread,&c) ||
            r2_ci_extended_rank_load_tx(work,thread,&saved) ||
            saved.after!=c.after || saved.roots!=c.roots) return -1;
    }
    unsigned char scope[32];
    if(r2_ci_audit_epoch_named(work,work==index?R2_CI_STAGE_NAMES_WORKSPACE:R2_CI_STAGE_NAMES_LEGACY,thread,&after) || after!=epoch ||
        r2_ci_extended_rank_scope_owned(work,index,placement,&p->session,scope) ||
        memcmp(scope,c.scope,32)) return -1;
    return c.after==target && c.roots==expected?1:0;
}
static inline int r2_ci_extended_rank_verify_shared_tx(sqlite3 *db,
    const R2CIExtendedProgress *p,const R2CIInventoryState *catalog)
{return r2_ci_extended_rank_verify_owned_tx(db,db,NULL,p,catalog);}
#endif
