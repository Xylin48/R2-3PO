#ifndef R2_CI_CONCEPT_COMPARISON_CURSOR_H
#define R2_CI_CONCEPT_COMPARISON_CURSOR_H
#include "r2_ci_concept_rotation_gap.h"

/* Comparison traversal belongs to the existing reasoning owner. A source
 * receipt and a retrieval gap have distinct meanings; neither budget
 * omission nor an unsuccessful model operation advances the cursor. */
static inline int r2_ci_concept_comparison_cursor_init(sqlite3 *work)
{
    if(!r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,
        "CREATE TABLE IF NOT EXISTS main.ci_concept_comparison_receipt("
        "thread INTEGER NOT NULL,version INTEGER NOT NULL CHECK(version>0),"
        "candidate INTEGER NOT NULL CHECK(candidate>0),cue INTEGER NOT NULL CHECK(cue>0),"
        "generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "native_id INTEGER NOT NULL CHECK(native_id>0),receipt INTEGER NOT NULL REFERENCES ci_concept_reasoning(id),"
        "slot INTEGER,reason INTEGER NOT NULL CHECK(reason BETWEEN 0 AND 2),"
        "CHECK((reason=0 AND slot IS NOT NULL AND slot BETWEEN 1 AND 3) OR (reason IN(1,2) AND slot IS NULL)),"
        "PRIMARY KEY(thread,version),FOREIGN KEY(thread,version) REFERENCES ci_concept_checkpoint(thread,version),"
        "FOREIGN KEY(receipt,slot) REFERENCES ci_concept_reasoning_source(receipt,slot));"
        "CREATE INDEX IF NOT EXISTS main.ci_concept_comparison_semantic ON ci_concept_comparison_receipt(thread,reason,version DESC);",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(work,ok);
}

static inline int r2_ci_concept_comparison_cursor_read_tx(sqlite3 *work,int64_t thread,int64_t version,
    int64_t candidate,int semantic,int64_t *after)
{
    if(!after) return -1;
    *after=0;
    if(!work || sqlite3_get_autocommit(work) || thread<=0 || version<=0 || candidate<=0 ||
        (semantic!=0 && semantic!=1)) return -1;
    int64_t exists=0,selected=0;
    int ok=!r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_concept_comparison_receipt';",&exists);
    if(ok && exists) {
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(work,
            "SELECT a.cue,a.version,a.candidate,a.reason,r.id,c.candidate,a.slot,"
            "CASE WHEN a.reason=0 THEN s.receipt=a.receipt AND s.generation=a.generation AND s.native_id=a.native_id "
            "ELSE a.slot IS NULL AND NOT EXISTS(SELECT 1 FROM main.ci_concept_reasoning_source x "
            "WHERE x.receipt=a.receipt AND x.generation=a.generation AND x.native_id=a.native_id) END "
            "FROM main.ci_concept_comparison_receipt a "
            "LEFT JOIN main.ci_concept_reasoning r ON r.id=a.receipt AND r.thread=a.thread AND r.version=a.version "
            "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=a.thread AND c.version=a.version "
            "LEFT JOIN main.ci_concept_reasoning_source s ON s.receipt=a.receipt AND s.slot=a.slot "
            "WHERE a.thread=?1 AND (?2=0 OR a.reason=0) ORDER BY a.version DESC LIMIT 1;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,2,semantic);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(rc==SQLITE_ROW) {
            selected=sqlite3_column_int64(st,0);
            int64_t saved=sqlite3_column_int64(st,1),reason=sqlite3_column_int64(st,3);
            int valid=1;
            for(int i=0;i<6;i++) if(sqlite3_column_type(st,i)!=SQLITE_INTEGER) valid=0;
            valid=valid && selected>0 && saved>0 && saved<=version &&
                sqlite3_column_int64(st,2)==candidate && sqlite3_column_int64(st,4)>0 &&
                sqlite3_column_int64(st,5)==candidate &&
                reason>=0 && reason<=2 && (!semantic || reason==0) &&
                (reason==0?(sqlite3_column_type(st,6)==SQLITE_INTEGER && sqlite3_column_int64(st,6)>=1 &&
                    sqlite3_column_int64(st,6)<=3):sqlite3_column_type(st,6)==SQLITE_NULL) &&
                sqlite3_column_type(st,7)==SQLITE_INTEGER && sqlite3_column_int(st,7)==1;
            rc=valid?sqlite3_step(st):SQLITE_ERROR;
        }
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    }
    if(!ok) return -1;
    *after=selected;return 0;
}

static inline int r2_ci_concept_comparison_cursor_read(sqlite3 *work,int64_t thread,int64_t version,
    int64_t candidate,int semantic,int64_t *after)
{
    if(!after) return -1;
    *after=0;
    if(!work || !sqlite3_get_autocommit(work) || thread<=0 || version<=0 || candidate<=0 ||
        (semantic!=0 && semantic!=1) || sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t selected=0;
    int ok=!r2_ci_concept_comparison_cursor_read_tx(work,thread,version,candidate,semantic,&selected);
    if(r2_ci_finish(work,ok)) return -1;
    *after=selected;return 0;
}

static inline int r2_ci_concept_comparison_cursor_append_tx(sqlite3 *work,int64_t thread,int64_t version,
    int64_t candidate,int64_t cue,const R2EvidenceKey *key,size_t slot,const R2CIRevision *fresh,R2CIAttentionGap gap)
{
    if(!work || sqlite3_get_autocommit(work) || thread<=0 || version<=0 || candidate<=0 || cue<=0 ||
        !r2_evidence_key_valid(key) || key->owner!=R2_EVIDENCE_LIFE_LOG ||
        (gap!=R2_CI_ATTENTION_NO_GAP && gap!=R2_CI_ATTENTION_UNAVAILABLE && gap!=R2_CI_ATTENTION_NO_TEXT)) return -1;
    if(gap==R2_CI_ATTENTION_NO_GAP) {
        if(!fresh || slot<1 || slot>3 || !r2_evidence_key_equal(&fresh->key,key) ||
            fresh->status!=R2_CI_RESOLVED || fresh->known!=R2_CI_REV_PRESENT ||
            fresh->revision<=0 || fresh->observation<fresh->revision) return -1;
    } else if(fresh || slot) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_concept_comparison_receipt(thread,version,candidate,cue,generation,native_id,receipt,slot,reason) "
        "SELECT r.thread,r.version,c.candidate,?4,?5,?6,r.id,?7,?8 FROM main.ci_concept_reasoning r "
        "JOIN main.ci_concept_checkpoint c ON c.thread=r.thread AND c.version=r.version "
        "WHERE r.thread=?1 AND r.version=?2 AND c.candidate=?3 AND "
        "((?8=0 AND EXISTS(SELECT 1 FROM main.ci_concept_reasoning_source s WHERE s.receipt=r.id AND s.slot=?7 "
        "AND s.generation=?5 AND s.native_id=?6 AND s.observation=?9 AND s.revision=?10 AND s.digest=?11)) OR "
        "(?8 IN(1,2) AND NOT EXISTS(SELECT 1 FROM main.ci_concept_reasoning_source s "
        "WHERE s.receipt=r.id AND s.generation=?5 AND s.native_id=?6)));",-1,&st,NULL);
    const int64_t ids[]={thread,version,candidate,cue};
    for(int i=0;rc==SQLITE_OK && i<4;i++) rc=sqlite3_bind_int64(st,i+1,ids[i]);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,key->generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,key->id);
    if(rc==SQLITE_OK && slot) rc=sqlite3_bind_int64(st,7,(int64_t)slot);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,8,gap);
    if(rc==SQLITE_OK && fresh) rc=sqlite3_bind_int64(st,9,fresh->observation);
    if(rc==SQLITE_OK && fresh) rc=sqlite3_bind_int64(st,10,fresh->revision);
    if(rc==SQLITE_OK && fresh) rc=sqlite3_bind_blob(st,11,fresh->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(work)!=1) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(work,
        "SELECT 1 FROM main.ci_concept_comparison_receipt a JOIN main.ci_concept_reasoning r "
        "ON r.id=a.receipt AND r.thread=a.thread AND r.version=a.version "
        "JOIN main.ci_concept_checkpoint c ON c.thread=a.thread AND c.version=a.version "
        "WHERE a.thread=?1 AND a.version=?2 AND a.candidate=?3 AND c.candidate=?3 AND a.cue=?4 "
        "AND a.generation=?5 AND a.native_id=?6 AND a.slot IS ?7 AND a.reason=?8 AND "
        "((?8=0 AND EXISTS(SELECT 1 FROM main.ci_concept_reasoning_source s WHERE s.receipt=a.receipt AND s.slot=?7 "
        "AND s.generation=?5 AND s.native_id=?6 AND s.observation=?9 AND s.revision=?10 AND s.digest=?11)) OR "
        "(?8 IN(1,2) AND NOT EXISTS(SELECT 1 FROM main.ci_concept_reasoning_source s "
        "WHERE s.receipt=a.receipt AND s.generation=?5 AND s.native_id=?6)));",-1,&st,NULL);
    for(int i=0;rc==SQLITE_OK && i<4;i++) rc=sqlite3_bind_int64(st,i+1,ids[i]);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,key->generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,key->id);
    if(rc==SQLITE_OK && slot) rc=sqlite3_bind_int64(st,7,(int64_t)slot);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,8,gap);
    if(rc==SQLITE_OK && fresh) rc=sqlite3_bind_int64(st,9,fresh->observation);
    if(rc==SQLITE_OK && fresh) rc=sqlite3_bind_int64(st,10,fresh->revision);
    if(rc==SQLITE_OK && fresh) rc=sqlite3_bind_blob(st,11,fresh->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}
#endif
