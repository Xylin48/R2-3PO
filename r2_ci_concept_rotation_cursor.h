#ifndef R2_CI_CONCEPT_ROTATION_CURSOR_H
#define R2_CI_CONCEPT_ROTATION_CURSOR_H
#include "r2_ci_concept_thread.h"

/* Immutable attention receipt, stored only in the existing continuation
 * transaction. Cursor order is by canonical index root, not native event
 * number. A root can be selected in different categories independently.
 * A receipt links to the actual fresh reasoning input slot, never merely
 * to a selected inventory item or an unsuccessful inference. */
static inline int r2_ci_concept_rotation_cursor_init(sqlite3 *work)
{
    if(!r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,
        "CREATE TABLE IF NOT EXISTS main.ci_concept_rotation_receipt("
        "thread INTEGER NOT NULL,version INTEGER NOT NULL CHECK(version>0),"
        "kind INTEGER NOT NULL CHECK(kind BETWEEN 0 AND 2),"
        "root INTEGER NOT NULL CHECK(root>0),classification INTEGER NOT NULL CHECK(classification>0),"
        "epoch INTEGER NOT NULL CHECK(epoch>0),through INTEGER NOT NULL CHECK(through>=classification),"
        "receipt INTEGER NOT NULL,slot INTEGER NOT NULL CHECK(slot BETWEEN 1 AND 3),"
        "PRIMARY KEY(thread,kind,version),"
        "FOREIGN KEY(thread,version) REFERENCES ci_concept_checkpoint(thread,version),"
        "FOREIGN KEY(receipt,slot) REFERENCES ci_concept_reasoning_source(receipt,slot));",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(work,ok);
}

/* Latest successfully supplied source per category. An existing checkpoint
 * made by a legacy executable has no receipt and does not consume attention.
 * No index IDs are interpreted until the caller validates the binding. */
static inline int r2_ci_concept_rotation_cursor_latest_tx(sqlite3 *work,int64_t thread,
    int64_t version,int64_t roots[R2_CI_HISTORY_FOCUS_MAX],int64_t versions[R2_CI_HISTORY_FOCUS_MAX])
{
    if(!work || sqlite3_get_autocommit(work) || thread<=0 || version<=0 || !roots || !versions) return -1;
    memset(roots,0,R2_CI_HISTORY_FOCUS_MAX*sizeof(*roots));
    memset(versions,0,R2_CI_HISTORY_FOCUS_MAX*sizeof(*versions));
    int64_t exists=0;
    int ok=!r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_concept_rotation_receipt';",&exists);
    for(size_t i=0;ok && exists && i<R2_CI_HISTORY_FOCUS_MAX;i++) {
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(work,
            "SELECT a.root,a.version,r.id,s.receipt FROM main.ci_concept_rotation_receipt a "
            "LEFT JOIN main.ci_concept_reasoning r ON r.id=a.receipt AND r.thread=a.thread AND r.version=a.version "
            "LEFT JOIN main.ci_concept_reasoning_source s ON s.receipt=a.receipt AND s.slot=a.slot "
            "WHERE a.thread=?1 AND a.kind=?2 ORDER BY a.version DESC LIMIT 1;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,(int64_t)i);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(rc==SQLITE_ROW) {
            roots[i]=sqlite3_column_int64(st,0);
            versions[i]=sqlite3_column_int64(st,1);
            rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER &&
                sqlite3_column_type(st,2)==SQLITE_INTEGER && sqlite3_column_type(st,3)==SQLITE_INTEGER &&
                sqlite3_column_int64(st,2)>0 && sqlite3_column_int64(st,2)==sqlite3_column_int64(st,3) &&
                roots[i]>0 && versions[i]>0 && versions[i]<=version?sqlite3_step(st):SQLITE_ERROR;
        }
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    }
    return ok?0:-1;
}
static inline int r2_ci_concept_rotation_cursor_read(sqlite3 *work,int64_t thread,
    int64_t version,int64_t after[R2_CI_HISTORY_FOCUS_MAX])
{
    if(!after) return -1;
    memset(after,0,R2_CI_HISTORY_FOCUS_MAX*sizeof(*after));
    if(!work || !sqlite3_get_autocommit(work) || thread<=0 || version<=0 ||
        sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t roots[R2_CI_HISTORY_FOCUS_MAX]={0},versions[R2_CI_HISTORY_FOCUS_MAX]={0};
    int ok=!r2_ci_concept_rotation_cursor_latest_tx(work,thread,version,roots,versions);
    if(r2_ci_finish(work,ok)) return -1;
    memcpy(after,roots,sizeof(roots));return 0;
}

static inline int r2_ci_concept_rotation_cursor_append_tx(sqlite3 *work,
    int64_t thread,int64_t version,size_t kind,int64_t root,int64_t classification,
    int64_t epoch,int64_t through,size_t slot,const R2CIRevision *fresh)
{
    if(!work || sqlite3_get_autocommit(work) || thread<=0 || version<=0 ||
        kind>=R2_CI_HISTORY_FOCUS_MAX || root<=0 || classification<=0 || epoch<=0 ||
        through<classification || slot<1 || slot>3 || !fresh ||
        !r2_evidence_key_valid(&fresh->key) || fresh->key.owner!=R2_EVIDENCE_LIFE_LOG ||
        fresh->status!=R2_CI_RESOLVED || fresh->known!=R2_CI_REV_PRESENT ||
        fresh->revision<=0 || fresh->observation<fresh->revision) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_concept_rotation_receipt(thread,version,kind,root,classification,epoch,through,receipt,slot) "
        "SELECT r.thread,r.version,?3,?4,?5,?6,?7,r.id,s.slot "
        "FROM main.ci_concept_reasoning r JOIN main.ci_concept_reasoning_source s ON s.receipt=r.id "
        "WHERE r.thread=?1 AND r.version=?2 AND s.slot=?8 AND s.generation=?9 AND s.native_id=?10 "
        "AND s.observation=?11 AND s.revision=?12 AND s.digest=?13;",-1,&st,NULL);
    const int64_t values[]={thread,version,(int64_t)kind,root,classification,epoch,through,(int64_t)slot};
    for(int i=0;rc==SQLITE_OK && i<8;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,9,fresh->key.generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,10,fresh->key.id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,11,fresh->observation);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,12,fresh->revision);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,13,fresh->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(work)!=1) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(work,
        "SELECT 1 FROM main.ci_concept_rotation_receipt a JOIN main.ci_concept_reasoning r "
        "ON r.id=a.receipt AND r.thread=a.thread AND r.version=a.version "
        "JOIN main.ci_concept_reasoning_source s ON s.receipt=a.receipt AND s.slot=a.slot "
        "WHERE a.thread=?1 AND a.version=?2 AND a.kind=?3 AND a.root=?4 AND a.classification=?5 "
        "AND a.epoch=?6 AND a.through=?7 AND a.slot=?8 AND s.generation=?9 AND s.native_id=?10 "
        "AND s.observation=?11 AND s.revision=?12 AND s.digest=?13;",-1,&st,NULL);
    for(int i=0;rc==SQLITE_OK && i<8;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,9,fresh->key.generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,10,fresh->key.id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,11,fresh->observation);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,12,fresh->revision);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,13,fresh->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}
#endif
