#ifndef R2_CI_KNOWLEDGE_INTENT_H
#define R2_CI_KNOWLEDGE_INTENT_H
#include "r2_ci_concept_selection.h"

/* One explicit, attributed knowledge decision per existing reasoning
 * checkpoint. No inference, classification, or second worker here. */
typedef enum {
    R2_CI_KNOWLEDGE_NONE=0,R2_CI_KNOWLEDGE_REAFFIRM=1,R2_CI_KNOWLEDGE_ADOPT=2
} R2CIKnowledgeIntentKind;
typedef struct {
    R2CIKnowledgeIntentKind kind;
    size_t slot[2],offset[2],length[2]; /* directed subject, object */
} R2CIKnowledgeIntent;
typedef enum {
    R2_CI_KINTENT_PENDING=1,R2_CI_KINTENT_APPLIED=2,R2_CI_KINTENT_OBSOLETE=3
} R2CIKnowledgeIntentState;

static inline int r2_ci_knowledge_intent_valid(const R2CIKnowledgeIntent *d,size_t count)
{
    if(!d || count>3) return 0;
    if(d->kind==R2_CI_KNOWLEDGE_NONE || d->kind==R2_CI_KNOWLEDGE_ADOPT)
        return !d->slot[0] && !d->slot[1] && !d->offset[0] && !d->offset[1] &&
            !d->length[0] && !d->length[1] && (d->kind==R2_CI_KNOWLEDGE_NONE || count>0);
    if(d->kind!=R2_CI_KNOWLEDGE_REAFFIRM || d->slot[0]==d->slot[1]) return 0;
    for(size_t i=0;i<2;i++) if(!d->slot[i] || d->slot[i]>count ||
        d->offset[i]>=1536 || !d->length[i] || d->length[i]>512 ||
        d->length[i]>1536-d->offset[i]) return 0;
    return 1;
}
static inline int r2_ci_knowledge_intent_init(sqlite3 *work)
{
    if(!r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,
        "CREATE TABLE IF NOT EXISTS main.ci_concept_knowledge_intent("
        "receipt INTEGER PRIMARY KEY REFERENCES ci_concept_reasoning(id),"
        "kind INTEGER NOT NULL CHECK(kind IN(1,2)),state INTEGER NOT NULL CHECK(state BETWEEN 1 AND 3),"
        "subject_slot INTEGER NOT NULL,subject_offset INTEGER NOT NULL,subject_length INTEGER NOT NULL,"
        "object_slot INTEGER NOT NULL,object_offset INTEGER NOT NULL,object_length INTEGER NOT NULL,"
        "CHECK((kind=2 AND subject_slot=0 AND subject_offset=0 AND subject_length=0 AND "
        "object_slot=0 AND object_offset=0 AND object_length=0) OR "
        "(kind=1 AND subject_slot BETWEEN 1 AND 3 AND object_slot BETWEEN 1 AND 3 AND subject_slot<>object_slot AND "
        "subject_offset BETWEEN 0 AND 1535 AND subject_length BETWEEN 1 AND 512 AND subject_length<=1536-subject_offset AND "
        "object_offset BETWEEN 0 AND 1535 AND object_length BETWEEN 1 AND 512 AND object_length<=1536-object_offset)));"
        "CREATE INDEX IF NOT EXISTS main.ci_concept_knowledge_pending ON ci_concept_knowledge_intent(state,receipt);",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(work,ok);
}

/* Confirm the exact originally supplied input slots after the workspace
 * write. A trigger can otherwise rewrite an individual source receipt
 * while preserving the slot count and checkpoint. */
static inline int r2_ci_reasoning_slots_check_tx(sqlite3 *work,const R2CIThread *t,
    const R2CIRevision *considered,size_t count)
{
    if(!work || sqlite3_get_autocommit(work) || !t || t->id<=0 || t->version<=0 ||
        !considered || !count || count>3) return -1;
    sqlite3_stmt *st=NULL;
    int checked=sqlite3_prepare_v2(work,
        "SELECT s.slot,s.generation,s.native_id,s.observation,s.revision,s.digest "
        "FROM main.ci_concept_reasoning_source s JOIN main.ci_concept_reasoning r ON r.id=s.receipt "
        "WHERE r.thread=?1 AND r.version=?2 ORDER BY s.slot LIMIT 4;",-1,&st,NULL);
    if(checked==SQLITE_OK) checked=sqlite3_bind_int64(st,1,t->id);
    if(checked==SQLITE_OK) checked=sqlite3_bind_int64(st,2,t->version);
    size_t n=0;
    if(checked==SQLITE_OK) while((checked=sqlite3_step(st))==SQLITE_ROW) {
        if(n>=count) {checked=SQLITE_ERROR;break;}
        const R2CIRevision *r=&considered[n];
        const void *g=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
        const void *h=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==32?sqlite3_column_blob(st,5):NULL;
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_int64(st,0)!=(int64_t)n+1 ||
            !g || !h || r->key.owner!=R2_EVIDENCE_LIFE_LOG || memcmp(g,r->key.generation.bytes,16) ||
            memcmp(h,r->digest,32) || sqlite3_column_type(st,2)!=SQLITE_INTEGER ||
            sqlite3_column_int64(st,2)!=r->key.id || sqlite3_column_type(st,3)!=SQLITE_INTEGER ||
            sqlite3_column_int64(st,3)!=r->observation || sqlite3_column_type(st,4)!=SQLITE_INTEGER ||
            sqlite3_column_int64(st,4)!=r->revision) {checked=SQLITE_ERROR;break;}
        n++;
    }
    return sqlite3_finalize(st)==SQLITE_OK && checked==SQLITE_DONE && n==count?0:-1;
}

/* Called after the original reasoning and its source rows are inserted,
 * inside the existing workspace transaction. No independent save. */
static inline int r2_ci_knowledge_intent_append_tx(sqlite3 *work,const R2CIThread *t,
    const R2CIKnowledgeIntent *d,const R2CIRevision *considered,size_t count)
{
    if(!work || sqlite3_get_autocommit(work) || !t || t->id<=0 || t->version<=0 ||
        !r2_ci_knowledge_intent_valid(d,count)) return -1;
    if(d->kind==R2_CI_KNOWLEDGE_NONE) return 0;
    if(r2_ci_reasoning_slots_check_tx(work,t,considered,count)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_concept_knowledge_intent(receipt,kind,state,subject_slot,subject_offset,subject_length,object_slot,object_offset,object_length) "
        "SELECT r.id,?3,1,?4,?5,?6,?7,?8,?9 FROM main.ci_concept_reasoning r "
        "WHERE r.thread=?1 AND r.version=?2 AND r.polarity=0 AND "
        "(?3=2 OR (EXISTS(SELECT 1 FROM main.ci_concept_reasoning_source s WHERE s.receipt=r.id AND s.slot=?4) "
        "AND EXISTS(SELECT 1 FROM main.ci_concept_reasoning_source s WHERE s.receipt=r.id AND s.slot=?7)));",-1,&st,NULL);
    const int64_t values[]={t->id,t->version,(int64_t)d->kind,
        (int64_t)d->slot[0],(int64_t)d->offset[0],(int64_t)d->length[0],
        (int64_t)d->slot[1],(int64_t)d->offset[1],(int64_t)d->length[1]};
    for(int i=0;rc==SQLITE_OK && i<9;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(work)!=1) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(work,
        "SELECT 1 FROM main.ci_concept_knowledge_intent k JOIN main.ci_concept_reasoning r ON r.id=k.receipt "
        "WHERE r.thread=?1 AND r.version=?2 AND r.polarity=0 AND k.kind=?3 AND k.state=1 "
        "AND k.subject_slot=?4 AND k.subject_offset=?5 AND k.subject_length=?6 "
        "AND k.object_slot=?7 AND k.object_offset=?8 AND k.object_length=?9;",-1,&st,NULL);
    for(int i=0;rc==SQLITE_OK && i<9;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* The first adoption policy fits the existing three-source contract:
 * every source identity in this small, direct-only inventory must have
 * been actually supplied. Older/historical broad coverage is not
 * silently converted into fresh semantic review. */
static inline int r2_ci_knowledge_complete_input(const R2CIConceptSources *s,
    const R2CIRevision *considered,size_t count)
{
    if(!s || !considered || !count || count>3 || s->count!=count || s->history_before ||
        s->comparison_pending || s->comparison_older) return 0;
    for(size_t i=0;i<s->count;i++) {
        if(s->sources[i].key.owner!=R2_EVIDENCE_LIFE_LOG) return 0;
        int found=0;
        for(size_t j=0;j<count;j++)
            if(r2_evidence_key_equal(&s->sources[i].key,&considered[j].key)) {found=1;break;}
        if(!found) return 0;
    }
    return 1;
}
#endif
