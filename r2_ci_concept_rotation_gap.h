#ifndef R2_CI_CONCEPT_ROTATION_GAP_H
#define R2_CI_CONCEPT_ROTATION_GAP_H
#include "r2_ci_concept_rotation_cursor.h"

/* Retrieval gaps are not reasoning-source receipts. They permit cyclic
 * traversal to pass a root for which a completed reasoning operation
 * reported no admissible native utterance. A failed operation, capacity
 * omission, or absent model result must never advance either cursor. */
typedef enum {
    R2_CI_ATTENTION_NO_GAP=0,
    R2_CI_ATTENTION_UNAVAILABLE=1,
    R2_CI_ATTENTION_NO_TEXT=2
} R2CIAttentionGap;

static inline int r2_ci_concept_rotation_gap_init(sqlite3 *work)
{
    if(!r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,
        "CREATE TABLE IF NOT EXISTS main.ci_concept_rotation_gap("
        "thread INTEGER NOT NULL,version INTEGER NOT NULL CHECK(version>0),"
        "kind INTEGER NOT NULL CHECK(kind BETWEEN 0 AND 2),"
        "root INTEGER NOT NULL CHECK(root>0),classification INTEGER NOT NULL CHECK(classification>0),"
        "epoch INTEGER NOT NULL CHECK(epoch>0),through INTEGER NOT NULL CHECK(through>=classification),"
        "receipt INTEGER NOT NULL REFERENCES ci_concept_reasoning(id),"
        "generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "native_id INTEGER NOT NULL CHECK(native_id>0),"
        "reason INTEGER NOT NULL CHECK(reason IN(1,2)),"
        "PRIMARY KEY(thread,kind,version),"
        "FOREIGN KEY(thread,version) REFERENCES ci_concept_checkpoint(thread,version));",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(work,ok);
}

/* Semantic progress remains independently readable. Selection alone uses
 * the most recent committed semantic OR gap receipt in each category. */
static inline int r2_ci_concept_rotation_traversal_read_tx(sqlite3 *work,int64_t thread,
    int64_t version,int64_t after[R2_CI_HISTORY_FOCUS_MAX])
{
    if(!after) return -1;
    memset(after,0,R2_CI_HISTORY_FOCUS_MAX*sizeof(*after));
    if(!work || sqlite3_get_autocommit(work) || thread<=0 || version<=0) return -1;
    int64_t roots[R2_CI_HISTORY_FOCUS_MAX]={0},versions[R2_CI_HISTORY_FOCUS_MAX]={0};
    int64_t exists=0;
    int ok=!r2_ci_concept_rotation_cursor_latest_tx(work,thread,version,roots,versions) &&
        !r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_concept_rotation_gap';",&exists);
    for(size_t i=0;ok && exists && i<R2_CI_HISTORY_FOCUS_MAX;i++) {
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(work,
            "SELECT a.root,a.version,r.id,a.reason FROM main.ci_concept_rotation_gap a "
            "LEFT JOIN main.ci_concept_reasoning r ON r.id=a.receipt AND r.thread=a.thread AND r.version=a.version "
            "WHERE a.thread=?1 AND a.kind=?2 ORDER BY a.version DESC LIMIT 1;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,(int64_t)i);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(rc==SQLITE_ROW) {
            int64_t root=sqlite3_column_int64(st,0),saved=sqlite3_column_int64(st,1);
            sqlite3_int64 reason=sqlite3_column_int64(st,3);
            if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_type(st,1)!=SQLITE_INTEGER ||
                sqlite3_column_type(st,2)!=SQLITE_INTEGER || sqlite3_column_int64(st,2)<=0 ||
                sqlite3_column_type(st,3)!=SQLITE_INTEGER ||
                (reason!=R2_CI_ATTENTION_UNAVAILABLE && reason!=R2_CI_ATTENTION_NO_TEXT) ||
                root<=0 || saved<=0 || saved>version || saved==versions[i]) rc=SQLITE_ERROR;
            else {
                if(saved>versions[i]) roots[i]=root;
                rc=sqlite3_step(st);
            }
        }
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    }
    if(!ok) return -1;
    memcpy(after,roots,sizeof(roots));return 0;
}

static inline int r2_ci_concept_rotation_traversal_read(sqlite3 *work,int64_t thread,
    int64_t version,int64_t after[R2_CI_HISTORY_FOCUS_MAX])
{
    if(!after) return -1;
    memset(after,0,R2_CI_HISTORY_FOCUS_MAX*sizeof(*after));
    if(!work || !sqlite3_get_autocommit(work) || thread<=0 || version<=0 ||
        sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t roots[R2_CI_HISTORY_FOCUS_MAX]={0};
    int ok=!r2_ci_concept_rotation_traversal_read_tx(work,thread,version,roots);
    if(r2_ci_finish(work,ok)) return -1;
    memcpy(after,roots,sizeof(roots));return 0;
}

/* The caller validates the current retrieval snapshot outside the
 * workspace transaction. Here enforce the exact committed reasoning
 * version and absence of an actual supplied source for this native key. */
static inline int r2_ci_concept_rotation_gap_append_tx(sqlite3 *work,
    int64_t thread,int64_t version,size_t kind,int64_t root,int64_t classification,
    int64_t epoch,int64_t through,const R2EvidenceKey *key,R2CIAttentionGap reason)
{
    if(!work || sqlite3_get_autocommit(work) || thread<=0 || version<=0 ||
        kind>=R2_CI_HISTORY_FOCUS_MAX || root<=0 || classification<=0 || epoch<=0 ||
        through<classification || !r2_evidence_key_valid(key) || key->owner!=R2_EVIDENCE_LIFE_LOG ||
        (reason!=R2_CI_ATTENTION_UNAVAILABLE && reason!=R2_CI_ATTENTION_NO_TEXT)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_concept_rotation_gap(thread,version,kind,root,classification,epoch,through,receipt,generation,native_id,reason) "
        "SELECT r.thread,r.version,?3,?4,?5,?6,?7,r.id,?8,?9,?10 FROM main.ci_concept_reasoning r "
        "WHERE r.thread=?1 AND r.version=?2 "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_concept_reasoning_source s WHERE s.receipt=r.id AND s.generation=?8 AND s.native_id=?9) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_concept_rotation_receipt a WHERE a.thread=?1 AND a.version=?2 AND a.kind=?3);",
        -1,&st,NULL);
    const int64_t values[]={thread,version,(int64_t)kind,root,classification,epoch,through};
    for(int i=0;rc==SQLITE_OK && i<7;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,8,key->generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,9,key->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,10,reason);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(work)!=1) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(work,
        "SELECT 1 FROM main.ci_concept_rotation_gap a JOIN main.ci_concept_reasoning r "
        "ON r.id=a.receipt AND r.thread=a.thread AND r.version=a.version "
        "WHERE a.thread=?1 AND a.version=?2 AND a.kind=?3 AND a.root=?4 AND a.classification=?5 "
        "AND a.epoch=?6 AND a.through=?7 AND a.generation=?8 AND a.native_id=?9 AND a.reason=?10;",
        -1,&st,NULL);
    for(int i=0;rc==SQLITE_OK && i<7;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,8,key->generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,9,key->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,10,reason);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}
#endif
