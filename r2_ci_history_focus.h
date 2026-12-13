#ifndef R2_CI_HISTORY_FOCUS_H
#define R2_CI_HISTORY_FOCUS_H
#include "r2_ci_history_row_state.h"

/* Bounded attention anchors derived during the whole-history reduction.
 * These are original classification IDs, not new classifications or
 * proof of source truth. One oldest omitted row per category is a
 * deterministic initial selection policy, not exhaustive reconsideration. */
#define R2_CI_HISTORY_FOCUS_MAX 3
enum {R2_CI_HISTORY_FOCUS_NEGATIVE=0,R2_CI_HISTORY_FOCUS_STALE,R2_CI_HISTORY_FOCUS_UNAVAILABLE};
typedef struct {
    int64_t candidate,epoch,through;
    int64_t ids[R2_CI_HISTORY_FOCUS_MAX];
} R2CIHistoryFocus;
static inline int r2_ci_history_focus_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_history_focus("
        "candidate INTEGER PRIMARY KEY REFERENCES ci_candidate(id),"
        "epoch INTEGER NOT NULL CHECK(epoch>0),through INTEGER NOT NULL CHECK(through>0),"
        "negative INTEGER NOT NULL CHECK(negative BETWEEN 0 AND through),"
        "stale INTEGER NOT NULL CHECK(stale BETWEEN 0 AND through),"
        "unavailable INTEGER NOT NULL CHECK(unavailable BETWEEN 0 AND through));",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}
static inline int r2_ci_history_focus_read_tx(sqlite3 *db,int64_t candidate,R2CIHistoryFocus *out)
{
    if(!out) return -1;
    *out=(R2CIHistoryFocus){0};
    if(!db || sqlite3_get_autocommit(db) || candidate<=0) return -1;
    int64_t exists=0;
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_history_focus';",&exists)) return -1;
    if(!exists) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT epoch,through,negative,stale,unavailable FROM main.ci_history_focus WHERE candidate=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    R2CIHistoryFocus v={.candidate=candidate};
    if(found) {
        int ok=1;
        for(int i=0;i<5;i++) if(sqlite3_column_type(st,i)!=SQLITE_INTEGER) ok=0;
        v.epoch=sqlite3_column_int64(st,0);v.through=sqlite3_column_int64(st,1);
        ok=ok && v.epoch>0 && v.through>0;
        for(size_t i=0;i<R2_CI_HISTORY_FOCUS_MAX;i++) {
            v.ids[i]=sqlite3_column_int64(st,(int)i+2);
            if(v.ids[i]<0 || v.ids[i]>v.through) ok=0;
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=v;
    return found;
}
static inline int r2_ci_history_focus_write_tx(sqlite3 *db,const R2CIHistoryFocus *v)
{
    if(!db || sqlite3_get_autocommit(db) || !v || v->candidate<=0 || v->epoch<=0 || v->through<=0) return -1;
    for(size_t i=0;i<R2_CI_HISTORY_FOCUS_MAX;i++)
        if(v->ids[i]<0 || v->ids[i]>v->through) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_history_focus(candidate,epoch,through,negative,stale,unavailable) VALUES(?1,?2,?3,?4,?5,?6) "
        "ON CONFLICT(candidate) DO UPDATE SET epoch=excluded.epoch,through=excluded.through,negative=excluded.negative,stale=excluded.stale,unavailable=excluded.unavailable;",
        -1,&st,NULL);
    const int64_t values[]={v->candidate,v->epoch,v->through,v->ids[0],v->ids[1],v->ids[2]};
    for(int i=0;rc==SQLITE_OK && i<6;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1) return -1;
    R2CIHistoryFocus saved={0};
    return r2_ci_history_focus_read_tx(db,v->candidate,&saved)==1 &&
        saved.epoch==v->epoch && saved.through==v->through &&
        !memcmp(saved.ids,v->ids,sizeof(v->ids))?0:-1;
}
static inline void r2_ci_history_focus_consider(R2CIHistoryFocus *v,int64_t before,
    const R2CIHistoryRow *row,R2CIHistoryRowState state)
{
    if(!v || !row || row->id<=0 || row->id>before || row->id>v->through) return;
    int kind=-1;
    if(state==R2_CI_HISTORY_ROW_CURRENT && row->polarity<0) kind=R2_CI_HISTORY_FOCUS_NEGATIVE;
    else if(state==R2_CI_HISTORY_ROW_STALE) kind=R2_CI_HISTORY_FOCUS_STALE;
    else if(state==R2_CI_HISTORY_ROW_UNAVAILABLE) kind=R2_CI_HISTORY_FOCUS_UNAVAILABLE;
    if(kind>=0 && (!v->ids[kind] || row->id<v->ids[kind])) v->ids[kind]=row->id;
}
/* Resolve an exact stored classification, in the caller's registry
 * snapshot, and verify the recorded selection category. */
static inline int r2_ci_history_focus_row_tx(sqlite3 *db,const R2CIHistoryFocus *v,
    size_t kind,int64_t before,R2CIHistoryRow *out)
{
    if(!out) return -1;
    *out=(R2CIHistoryRow){0};
    if(!db || sqlite3_get_autocommit(db) || !v || v->candidate<=0 || kind>=R2_CI_HISTORY_FOCUS_MAX) return -1;
    int64_t id=v->ids[kind];
    if(!id) return 0;
    if(id<0 || id>before || id>v->through) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT e.id,e.polarity,e.basis,e.ev_rev,e.root_rev,e.ev_digest,e.root_digest,"
        "a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id,e.root "
        "FROM main.ci_candidate_evidence e LEFT JOIN main.ci_ref a ON a.id=e.evidence "
        "LEFT JOIN main.ci_ref b ON b.id=e.root WHERE e.candidate=?1 AND e.id=?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    R2CIHistoryRow row={0};int64_t root=0;
    if(rc==SQLITE_ROW && !r2_ci_history_row_read(st,&row) && row.id==id &&
        sqlite3_column_type(st,13)==SQLITE_INTEGER && (root=sqlite3_column_int64(st,13))>0)
        rc=sqlite3_step(st);
    else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    R2CIHistoryRowState state=r2_ci_history_row_state_tx(db,v->candidate,root,&row);
    if((kind==R2_CI_HISTORY_FOCUS_NEGATIVE && (state!=R2_CI_HISTORY_ROW_CURRENT || row.polarity!=-1)) ||
        (kind==R2_CI_HISTORY_FOCUS_STALE && state!=R2_CI_HISTORY_ROW_STALE) ||
        (kind==R2_CI_HISTORY_FOCUS_UNAVAILABLE && state!=R2_CI_HISTORY_ROW_UNAVAILABLE)) return -1;
    *out=row;return 1;
}
#endif
