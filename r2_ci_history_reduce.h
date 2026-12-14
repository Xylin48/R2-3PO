#ifndef R2_CI_HISTORY_REDUCE_H
#define R2_CI_HISTORY_REDUCE_H
#include "r2_ci_history_epoch.h"
#include "r2_ci_history_focus.h"
#include "r2_ci_history_rotation.h"

/* A bounded, restartable reduction of the observed classification ledger.
 * Ordered by canonical root, so a single pending root mask suffices.
 * The epoch prevents a result assembled from different observed registry
 * states. A completed reduction is NOT a fresh native-world observation
 * and is not an adoption decision. */
typedef struct {
    int64_t candidate,epoch,through,root,row,visited,current,stale,unavailable,historical;
    int64_t supporting,contradicting,mixed,later_supporting;
    unsigned mask;
    int complete;
} R2CIHistoryReduction;
static inline int r2_ci_history_reduce_valid(const R2CIHistoryReduction *v)
{
    return v && v->candidate>0 && v->epoch>0 && v->through>0 &&
        v->root>=0 && v->row>=0 && v->row<=v->through &&
        v->visited>=0 && v->visited<=v->through &&
        (!v->visited)==(!v->root) && (!v->visited)==(!v->row) &&
        v->current>=0 && v->current<=v->visited &&
        v->stale>=0 && v->stale<=v->visited-v->current &&
        v->unavailable>=0 && v->unavailable<=v->visited-v->current-v->stale &&
        v->historical==v->visited-v->current-v->stale-v->unavailable &&
        v->supporting>=0 && v->supporting<=v->current &&
        v->contradicting>=0 && v->contradicting<=v->current-v->supporting &&
        v->mixed>=0 && v->mixed<=v->current-v->supporting-v->contradicting &&
        v->later_supporting>=0 && v->later_supporting<=v->supporting &&
        v->mask<=3 && (!v->mask || v->root) &&
        (v->complete==0 || v->complete==1) && (!v->complete || (!v->mask && v->visited));
}
static inline int r2_ci_history_reduce_init(sqlite3 *db)
{
    if(r2_ci_history_epoch_init(db) || r2_ci_history_focus_init(db) || r2_ci_history_rotation_init(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK)
        return -1;
    int ok=sqlite3_exec(db,
        "CREATE INDEX IF NOT EXISTS main.ci_candidate_history_root ON ci_candidate_evidence(candidate,root,id);"
        "CREATE TABLE IF NOT EXISTS main.ci_history_reduction("
        "candidate INTEGER PRIMARY KEY REFERENCES ci_candidate(id),"
        "epoch INTEGER NOT NULL CHECK(epoch>0),through INTEGER NOT NULL CHECK(through>0),"
        "root INTEGER NOT NULL CHECK(root>=0),row_id INTEGER NOT NULL CHECK(row_id>=0 AND row_id<=through),"
        "visited INTEGER NOT NULL CHECK(visited>=0 AND visited<=through),"
        "current INTEGER NOT NULL CHECK(current>=0 AND current<=visited),"
        "stale INTEGER NOT NULL CHECK(stale>=0 AND stale<=visited-current),"
        "unavailable INTEGER NOT NULL CHECK(unavailable>=0 AND unavailable<=visited-current-stale),"
        "historical INTEGER NOT NULL CHECK(historical=visited-current-stale-unavailable),"
        "supporting INTEGER NOT NULL CHECK(supporting>=0 AND supporting<=current),"
        "contradicting INTEGER NOT NULL CHECK(contradicting>=0 AND contradicting<=current-supporting),"
        "mixed INTEGER NOT NULL CHECK(mixed>=0 AND mixed<=current-supporting-contradicting),"
        "later_supporting INTEGER NOT NULL CHECK(later_supporting>=0 AND later_supporting<=supporting),"
        "mask INTEGER NOT NULL CHECK(mask BETWEEN 0 AND 3),complete INTEGER NOT NULL CHECK(complete IN(0,1)),"
        "CHECK((visited=0)=(root=0)),CHECK((visited=0)=(row_id=0)),CHECK(complete=0 OR (mask=0 AND visited>0)));",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}
static inline int r2_ci_history_reduce_read_tx(sqlite3 *db,int64_t candidate,R2CIHistoryReduction *out)
{
    if(!out) return -1;
    *out=(R2CIHistoryReduction){0};
    if(!db || sqlite3_get_autocommit(db) || candidate<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT epoch,through,root,row_id,visited,current,stale,unavailable,historical,supporting,contradicting,mixed,later_supporting,mask,complete "
        "FROM main.ci_history_reduction WHERE candidate=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIHistoryReduction v={.candidate=candidate};
    if(found) {
        int ok=1;
        int64_t *fields[]={&v.epoch,&v.through,&v.root,&v.row,&v.visited,&v.current,&v.stale,&v.unavailable,
            &v.historical,&v.supporting,&v.contradicting,&v.mixed,&v.later_supporting};
        for(int i=0;i<15;i++) if(sqlite3_column_type(st,i)!=SQLITE_INTEGER) ok=0;
        for(int i=0;i<13;i++) *fields[i]=sqlite3_column_int64(st,i);
        int64_t mask=sqlite3_column_int64(st,13),complete=sqlite3_column_int64(st,14);
        ok=ok && mask>=0 && mask<=3 && complete>=0 && complete<=1;
        v.mask=(unsigned)mask;v.complete=(int)complete;
        rc=ok && r2_ci_history_reduce_valid(&v)?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=v;
    return found;
}
static inline int r2_ci_history_reduce_same(const R2CIHistoryReduction *a,const R2CIHistoryReduction *b)
{
    return a->candidate==b->candidate && a->epoch==b->epoch && a->through==b->through &&
        a->root==b->root && a->row==b->row && a->visited==b->visited &&
        a->current==b->current && a->stale==b->stale && a->unavailable==b->unavailable &&
        a->historical==b->historical && a->supporting==b->supporting &&
        a->contradicting==b->contradicting && a->mixed==b->mixed &&
        a->later_supporting==b->later_supporting && a->mask==b->mask && a->complete==b->complete;
}
static inline int r2_ci_history_reduce_write_tx(sqlite3 *db,const R2CIHistoryReduction *v)
{
    if(!db || sqlite3_get_autocommit(db) || !r2_ci_history_reduce_valid(v)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_history_reduction(candidate,epoch,through,root,row_id,visited,current,stale,unavailable,historical,"
        "supporting,contradicting,mixed,later_supporting,mask,complete) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16) "
        "ON CONFLICT(candidate) DO UPDATE SET epoch=excluded.epoch,through=excluded.through,root=excluded.root,row_id=excluded.row_id,"
        "visited=excluded.visited,current=excluded.current,stale=excluded.stale,unavailable=excluded.unavailable,historical=excluded.historical,"
        "supporting=excluded.supporting,contradicting=excluded.contradicting,mixed=excluded.mixed,later_supporting=excluded.later_supporting,"
        "mask=excluded.mask,complete=excluded.complete;",-1,&st,NULL);
    const int64_t fields[]={v->candidate,v->epoch,v->through,v->root,v->row,v->visited,v->current,v->stale,v->unavailable,
        v->historical,v->supporting,v->contradicting,v->mixed,v->later_supporting,v->mask,v->complete};
    for(int i=0;rc==SQLITE_OK && i<16;i++) rc=sqlite3_bind_int64(st,i+1,fields[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    R2CIHistoryReduction saved={0};
    return ok && r2_ci_history_reduce_read_tx(db,v->candidate,&saved)==1 && r2_ci_history_reduce_same(v,&saved)?0:-1;
}
static inline int r2_ci_history_reduce_next_tx(sqlite3 *db,const R2CIHistoryReduction *v,
    R2CIHistoryRow *row,int64_t *root)
{
    *row=(R2CIHistoryRow){0};*root=0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT e.id,e.polarity,e.basis,e.ev_rev,e.root_rev,e.ev_digest,e.root_digest,"
        "a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id,e.root "
        "FROM main.ci_candidate_evidence e LEFT JOIN main.ci_ref a ON a.id=e.evidence "
        "LEFT JOIN main.ci_ref b ON b.id=e.root WHERE e.candidate=?1 AND (e.root,e.id)>(?2,?3) "
        "AND e.id<=?4 ORDER BY e.root,e.id LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,v->root);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,v->row);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,v->through);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        *root=sqlite3_column_int64(st,13);
        rc=sqlite3_column_type(st,13)==SQLITE_INTEGER && *root>0 &&
            !r2_ci_history_row_read(st,row) && row->id<=v->through &&
            (*root>v->root || (*root==v->root && row->id>v->row))?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}
static inline void r2_ci_history_reduce_flush(R2CIHistoryReduction *v,int64_t subject,int64_t object)
{
    if(v->mask==1) {
        v->supporting++;
        if(v->root!=subject && v->root!=object) v->later_supporting++;
    } else if(v->mask==2) v->contradicting++;
    else if(v->mask==3) v->mixed++;
    v->mask=0;
}
typedef enum {
    R2_CI_REDUCE_ERROR=-1,R2_CI_REDUCE_IDLE=0,R2_CI_REDUCE_PROGRESS,R2_CI_REDUCE_COMPLETE
} R2CIHistoryReduceResult;

/* One observed classification per transaction, or initialize/finalize.
 * If any meaningful index observation changed, discard only the derived
 * partial counts and begin a new epoch. Never discard ledger history.
 * No owner callback, full-history count or materialized root list. */
static inline R2CIHistoryReduceResult r2_ci_history_reduce_step_owned_tx(sqlite3 *db,int64_t candidate,
    R2CIIndexBinding layout,const void *expected,R2CIHistoryReduction *out)
{
    if(!out) return R2_CI_REDUCE_ERROR;
    *out=(R2CIHistoryReduction){0};
    if(!db || candidate<=0 || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE || (!layout && !r2_ci_schema_ready(db))) return R2_CI_REDUCE_ERROR;
    if(layout && !layout(db,expected)) return R2_CI_REDUCE_ERROR;
    int64_t epoch=0,before=0,through=0;
    int ok=!r2_ci_history_epoch_read_tx(db,candidate,&epoch) && !r2_ci_candidate_window_tx(db,candidate,&before,&through);
    if(!ok) return R2_CI_REDUCE_ERROR;
    if(!before) return R2_CI_REDUCE_IDLE;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT subject,object FROM main.ci_candidate WHERE id=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t subject=0,object=0;
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER) {
        subject=sqlite3_column_int64(st,0);object=sqlite3_column_int64(st,1);rc=sqlite3_step(st);
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && subject>0 && object>0;
    R2CIHistoryReduction v={0};
    int found=ok?r2_ci_history_reduce_read_tx(db,candidate,&v):-1;
    R2CIHistoryFocus focus={0};
    int focused=ok?r2_ci_history_focus_read_tx(db,candidate,&focus):-1;
    int rotation=found==1?r2_ci_history_rotation_match_tx(db,candidate,v.epoch,v.through,v.root,v.row,v.visited,v.complete):0;
    R2CIHistoryReduceResult result=R2_CI_REDUCE_PROGRESS;
    if(found<0 || focused<0 || rotation<0) ok=0;
    else if(!found || v.epoch!=epoch || v.through!=through ||
        !focused || focus.epoch!=epoch || focus.through!=through || !rotation) {
        /* An older derived reduction without matching attention inventory
           needs one replay. Original ledger and old review receipts survive. */
        v=(R2CIHistoryReduction){.candidate=candidate,.epoch=epoch,.through=through};
        focus=(R2CIHistoryFocus){.candidate=candidate,.epoch=epoch,.through=through};
    }
    else if(v.complete) {
        *out=v;return R2_CI_REDUCE_IDLE;
    } else {
        R2CIHistoryRow row={0};int64_t root=0;
        found=r2_ci_history_reduce_next_tx(db,&v,&row,&root);
        if(found<0) ok=0;
        else if(!found) {
            r2_ci_history_reduce_flush(&v,subject,object);
            v.complete=1;result=R2_CI_REDUCE_COMPLETE;
        } else if(v.visited>=v.through) ok=0;
        else {
            if(root!=v.root) r2_ci_history_reduce_flush(&v,subject,object);
            v.root=root;v.row=row.id;v.visited++;
            R2CIHistoryRowState state=r2_ci_history_row_state_tx(db,candidate,root,&row);
            r2_ci_history_focus_consider(&focus,before,&row,state);
            if(r2_ci_history_rotation_note_tx(db,&focus,before,root,&row,state)) ok=0;
            switch(state) {
            case R2_CI_HISTORY_ROW_CURRENT:v.current++;v.mask|=row.polarity==1?1u:2u;break;
            case R2_CI_HISTORY_ROW_STALE:v.stale++;break;
            case R2_CI_HISTORY_ROW_UNAVAILABLE:v.unavailable++;break;
            case R2_CI_HISTORY_ROW_HISTORICAL:v.historical++;break;
            default:ok=0;break;
            }
        }
    }
    if(ok) ok=!r2_ci_history_reduce_write_tx(db,&v) && !r2_ci_history_focus_write_tx(db,&focus) &&
        !r2_ci_history_rotation_mark_tx(db,candidate,v.epoch,v.through,v.root,v.row,v.visited,v.complete);
    if(ok && layout) {
        int64_t actual=0,lower=0,upper=0;
        ok=layout(db,expected) && !r2_ci_history_epoch_read_tx(db,candidate,&actual) && actual==epoch &&
            !r2_ci_candidate_window_tx(db,candidate,&lower,&upper) && lower==before && upper==through;
    }
    if(!ok) return R2_CI_REDUCE_ERROR;
    *out=v;return result;
}

static inline R2CIHistoryReduceResult r2_ci_history_reduce_step_using(sqlite3 *db,int64_t candidate,
    R2CIIndexBinding layout,const void *expected,R2CIHistoryReduction *out)
{
    if(!out) return R2_CI_REDUCE_ERROR;
    *out=(R2CIHistoryReduction){0};
    if(!db || candidate<=0 || !sqlite3_get_autocommit(db) || (!layout && !r2_ci_schema_ready(db)) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_REDUCE_ERROR;
    R2CIHistoryReduction value={0};
    R2CIHistoryReduceResult n=r2_ci_history_reduce_step_owned_tx(db,candidate,layout,expected,&value);
    if(r2_ci_finish(db,n>=0)) return R2_CI_REDUCE_ERROR;
    if(n>=0) *out=value;
    return n;
}

static inline R2CIHistoryReduceResult r2_ci_history_reduce_step(sqlite3 *db,int64_t candidate,R2CIHistoryReduction *out)
{return r2_ci_history_reduce_step_using(db,candidate,NULL,NULL,out);}

/* Only a complete result of the current observed epoch is visible.
 * The caller must still establish the appropriate native freshness and
 * review origin/scope before making any semantic decision. */
static inline int r2_ci_history_reduce_observed_tx(sqlite3 *db,int64_t candidate,R2CIHistoryReduction *out)
{
    if(!out) return -1;
    *out=(R2CIHistoryReduction){0};
    if(!db || candidate<=0 || sqlite3_get_autocommit(db)) return -1;
    int64_t exists=0;
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_history_reduction';",&exists)) return -1;
    if(!exists) return 0;
    int64_t epoch=0;R2CIHistoryReduction v={0};
    int n=r2_ci_history_epoch_read_tx(db,candidate,&epoch)?-1:r2_ci_history_reduce_read_tx(db,candidate,&v);
    if(n<0) return -1;
    if(n==1 && v.complete && v.epoch==epoch) {
        R2CIHistoryFocus focus={0};
        int f=r2_ci_history_focus_read_tx(db,candidate,&focus);
        if(f<0) return -1;
        if(f==1 && focus.epoch==epoch && focus.through==v.through) {*out=v;return 1;}
    }
    return 0;
}
/* A read-only rotation step over distinct canonical roots in one category.
 * 0 means no eligible anchor or no complete matching inventory. 1 returns an
 * exact original row and the next root cursor. No reasoning receipt or cursor
 * is consumed by a read. The durable reasoning owner must advance its cursor. */
static inline int r2_ci_history_reduce_rotation_tx(sqlite3 *db,int64_t candidate,size_t kind,
    int64_t after,int64_t *root,R2CIHistoryRow *out)
{
    if(!root || !out) return -1;
    *root=0;*out=(R2CIHistoryRow){0};
    if(!db || sqlite3_get_autocommit(db) || candidate<=0 ||
        kind>=R2_CI_HISTORY_FOCUS_MAX || after<0) return -1;
    R2CIHistoryReduction v={0};
    int n=r2_ci_history_reduce_observed_tx(db,candidate,&v);
    if(n!=1) return n;
    n=r2_ci_history_rotation_match_tx(db,candidate,v.epoch,v.through,v.root,v.row,v.visited,v.complete);
    if(n!=1) return n;
    int64_t before=0,through=0;
    if(r2_ci_candidate_window_tx(db,candidate,&before,&through) || through!=v.through || before<=0) return -1;
    R2CIHistoryFocus focus={.candidate=candidate,.epoch=v.epoch,.through=v.through};
    return r2_ci_history_rotation_seek_tx(db,&focus,kind,before,after,root,out);
}
/* Maintenance must distinguish a legacy completed reduction from a
 * completed rotation inventory. Keep legacy review receipts readable
 * while the scheduler replays the derived data after an upgrade. */
static inline int r2_ci_history_reduce_rotation_ready_using(sqlite3 *db,int64_t candidate,
    R2CIIndexBinding layout,const void *expected)
{
    if(!db || candidate<=0 || !sqlite3_get_autocommit(db) || (!layout && !r2_ci_schema_ready(db)) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIHistoryReduction v={0};
    int n=(!layout || layout(db,expected))?r2_ci_history_reduce_observed_tx(db,candidate,&v):-1;
    if(n==1) n=r2_ci_history_rotation_match_tx(db,candidate,v.epoch,v.through,v.root,v.row,v.visited,v.complete);
    return r2_ci_finish(db,n>=0)?-1:n;
}
static inline int r2_ci_history_reduce_rotation_ready(sqlite3 *db,int64_t candidate)
{return r2_ci_history_reduce_rotation_ready_using(db,candidate,NULL,NULL);}

static inline int r2_ci_history_reduce_read(sqlite3 *db,int64_t candidate,R2CIHistoryReduction *out)
{
    if(!out) return -1;
    *out=(R2CIHistoryReduction){0};
    if(!db || candidate<=0 || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIHistoryReduction v={0};int n=r2_ci_history_reduce_observed_tx(db,candidate,&v);
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n==1) *out=v;
    return n;
}
#endif
