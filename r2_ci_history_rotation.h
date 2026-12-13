#ifndef R2_CI_HISTORY_ROTATION_H
#define R2_CI_HISTORY_ROTATION_H
#include "r2_ci_history_focus.h"

/* Derived per-canonical-root attention inventory, not another evidence ledger.
 * Rebuilt one classification at a time in the reduction transaction. The
 * pass marker detects an absent inventory or a reducer advanced by an older
 * executable. An old epoch is never selected; existing root slots are reused. */
static inline int r2_ci_history_rotation_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_history_rotation_pass("
        "candidate INTEGER PRIMARY KEY REFERENCES ci_candidate(id),"
        "epoch INTEGER NOT NULL CHECK(epoch>0),through INTEGER NOT NULL CHECK(through>0),"
        "root INTEGER NOT NULL CHECK(root>=0),row_id INTEGER NOT NULL CHECK(row_id BETWEEN 0 AND through),"
        "visited INTEGER NOT NULL CHECK(visited BETWEEN 0 AND through),"
        "complete INTEGER NOT NULL CHECK(complete IN(0,1)));"
        "CREATE TABLE IF NOT EXISTS main.ci_history_rotation_root("
        "candidate INTEGER NOT NULL REFERENCES ci_candidate(id),"
        "kind INTEGER NOT NULL CHECK(kind BETWEEN 0 AND 2),"
        "root INTEGER NOT NULL REFERENCES ci_ref(id),"
        "epoch INTEGER NOT NULL CHECK(epoch>0),through INTEGER NOT NULL CHECK(through>0),"
        "row_id INTEGER NOT NULL CHECK(row_id>0 AND row_id<=through),"
        "PRIMARY KEY(candidate,kind,root));"
        "CREATE INDEX IF NOT EXISTS main.ci_history_rotation_order "
        "ON ci_history_rotation_root(candidate,epoch,through,kind,root);",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}

static inline int r2_ci_history_rotation_match_tx(sqlite3 *db,int64_t candidate,
    int64_t epoch,int64_t through,int64_t root,int64_t row,int64_t visited,int complete)
{
    if(!db || sqlite3_get_autocommit(db)) return -1;
    int64_t exists=0;
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_history_rotation_pass';",&exists)) return -1;
    if(!exists) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT 1 FROM main.ci_history_rotation_pass WHERE candidate=?1 AND epoch=?2 "
        "AND through=?3 AND root=?4 AND row_id=?5 AND visited=?6 AND complete=?7;",-1,&st,NULL);
    const int64_t values[]={candidate,epoch,through,root,row,visited,complete};
    for(int i=0;rc==SQLITE_OK && i<7;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}

static inline int r2_ci_history_rotation_mark_tx(sqlite3 *db,int64_t candidate,
    int64_t epoch,int64_t through,int64_t root,int64_t row,int64_t visited,int complete)
{
    if(!db || sqlite3_get_autocommit(db)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_history_rotation_pass(candidate,epoch,through,root,row_id,visited,complete) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7) ON CONFLICT(candidate) DO UPDATE SET "
        "epoch=excluded.epoch,through=excluded.through,root=excluded.root,row_id=excluded.row_id,"
        "visited=excluded.visited,complete=excluded.complete;",-1,&st,NULL);
    const int64_t values[]={candidate,epoch,through,root,row,visited,complete};
    for(int i=0;rc==SQLITE_OK && i<7;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1 &&
        r2_ci_history_rotation_match_tx(db,candidate,epoch,through,root,row,visited,complete)==1?0:-1;
}

static inline int r2_ci_history_rotation_note_tx(sqlite3 *db,const R2CIHistoryFocus *v,
    int64_t before,int64_t root,const R2CIHistoryRow *row,R2CIHistoryRowState state)
{
    if(!db || sqlite3_get_autocommit(db) || !v || !row || root<=0 ||
        v->candidate<=0 || v->epoch<=0 || v->through<=0 || row->id<=0 ||
        row->id>v->through) return -1;
    if(row->id>before) return 0;
    int kind=-1;
    if(state==R2_CI_HISTORY_ROW_CURRENT && row->polarity<0) kind=R2_CI_HISTORY_FOCUS_NEGATIVE;
    else if(state==R2_CI_HISTORY_ROW_STALE) kind=R2_CI_HISTORY_FOCUS_STALE;
    else if(state==R2_CI_HISTORY_ROW_UNAVAILABLE) kind=R2_CI_HISTORY_FOCUS_UNAVAILABLE;
    if(kind<0) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_history_rotation_root(candidate,kind,root,epoch,through,row_id) "
        "VALUES(?1,?2,?3,?4,?5,?6) ON CONFLICT(candidate,kind,root) DO UPDATE SET "
        "row_id=CASE WHEN epoch=excluded.epoch AND through=excluded.through "
        "THEN min(row_id,excluded.row_id) ELSE excluded.row_id END,"
        "epoch=excluded.epoch,through=excluded.through;",-1,&st,NULL);
    const int64_t values[]={v->candidate,kind,root,v->epoch,v->through,row->id};
    for(int i=0;rc==SQLITE_OK && i<6;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        "SELECT row_id FROM main.ci_history_rotation_root WHERE candidate=?1 AND kind=?2 "
        "AND root=?3 AND epoch=?4 AND through=?5;",-1,&st,NULL);
    for(int i=0;rc==SQLITE_OK && i<5;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER &&
        sqlite3_column_int64(st,0)>0 && sqlite3_column_int64(st,0)<=row->id)
        rc=sqlite3_step(st);
    else rc=SQLITE_ERROR;
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* Cursor is the stable canonical root reference, not the classification ID.
 * Seek then wrap using the indexed ordering, without rescanning the ledger.
 * Caller must establish a matching completed pass before using this helper. */
static inline int r2_ci_history_rotation_seek_tx(sqlite3 *db,const R2CIHistoryFocus *v,
    size_t kind,int64_t before,int64_t after,int64_t *root_out,R2CIHistoryRow *out)
{
    if(!root_out || !out) return -1;
    *root_out=0;*out=(R2CIHistoryRow){0};
    if(!db || sqlite3_get_autocommit(db) || !v || v->candidate<=0 || v->epoch<=0 ||
        v->through<=0 || kind>=R2_CI_HISTORY_FOCUS_MAX || before<=0 || after<0) return -1;
    for(int wrap=0;wrap<2;wrap++) {
        if(wrap && !after) break;
        sqlite3_stmt *st=NULL;
        const char *sql=wrap?
            "SELECT root,row_id FROM main.ci_history_rotation_root WHERE candidate=?1 AND epoch=?2 AND through=?3 AND kind=?4 AND root<=?5 ORDER BY root LIMIT 1;":
            "SELECT root,row_id FROM main.ci_history_rotation_root WHERE candidate=?1 AND epoch=?2 AND through=?3 AND kind=?4 AND root>?5 ORDER BY root LIMIT 1;";
        int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
        const int64_t values[]={v->candidate,v->epoch,v->through,(int64_t)kind,after};
        for(int i=0;rc==SQLITE_OK && i<5;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        int found=rc==SQLITE_ROW;
        int64_t root=0,id=0;
        if(found) {
            root=sqlite3_column_int64(st,0);id=sqlite3_column_int64(st,1);
            rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER &&
                root>0 && id>0 && id<=before && id<=v->through?sqlite3_step(st):SQLITE_ERROR;
        }
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
        if(!found) continue;
        st=NULL;
        rc=sqlite3_prepare_v2(db,"SELECT 1 FROM main.ci_candidate_evidence WHERE candidate=?1 AND id=?2 AND root=?3;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v->candidate);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,root);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(rc==SQLITE_ROW) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
        R2CIHistoryFocus selection=*v;selection.ids[kind]=id;
        if(r2_ci_history_focus_row_tx(db,&selection,kind,before,out)!=1) return -1;
        *root_out=root;return 1;
    }
    return 0;
}
#endif
