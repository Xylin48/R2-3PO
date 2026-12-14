#ifndef R2_CI_REASONING_VISIT_H
#define R2_CI_REASONING_VISIT_H
#include "r2_ci_episode_sqlite.h"

/* Shared finite identity-only rounds for ordinary reasoning delivery.
 * Knowledge intents are attached to reasoning receipt IDs, so both
 * round bounds come from the same monotonic reasoning receipt table.
 * Do not parse payload here: one corrupt receipt must not pin a round. */
typedef enum {R2_CI_REASON_VISIT_CLASSIFICATION=1,R2_CI_REASON_VISIT_KNOWLEDGE,R2_CI_REASON_VISIT_EXTENDED} R2CIReasoningVisitKind;
enum { R2_CI_EXTENDED_FLIGHTS=4 };
/* Shared deterministic ordering, independent of physical store or
 * freshness payload. Zero denotes an unoccupied slot. */
static inline int r2_ci_reasoning_flight_order(const int64_t ids[R2_CI_EXTENDED_FLIGHTS],
    unsigned next,unsigned *active,unsigned *free_slot)
{
    if(!active || !free_slot || active==free_slot) return -1;
    *active=*free_slot=R2_CI_EXTENDED_FLIGHTS;
    if(!ids || next>=R2_CI_EXTENDED_FLIGHTS) return -1;
    for(unsigned i=0;i<R2_CI_EXTENDED_FLIGHTS;i++) {
        if(ids[i]<0) return -1;
        if(ids[i]) for(unsigned j=0;j<i;j++) if(ids[i]==ids[j]) return -1;
    }
    for(unsigned i=0;i<R2_CI_EXTENDED_FLIGHTS;i++) {
        unsigned k=(next+i)%R2_CI_EXTENDED_FLIGHTS;
        if(ids[k]) {
            if(*active==R2_CI_EXTENDED_FLIGHTS) *active=k;
        } else if(*free_slot==R2_CI_EXTENDED_FLIGHTS) *free_slot=k;
    }
    return 0;
}
/* The extended owner may have several active freshness sweeps. The
 * workspace identity is required, and selected active IDs are excluded.
 * Keep the same finite round bounds as ordinary receipt discovery. */
static inline int r2_ci_reasoning_visit_query_excluding(sqlite3 *work,R2CIReasoningVisitKind kind,
    const R2EvidenceGeneration *workspace,const int64_t excluded[R2_CI_EXTENDED_FLIGHTS],
    int64_t *after,int64_t *through,int64_t *receipt)
{
    if(!receipt || !after || !through) return -1;
    *receipt=0;
    if(!work || *after<0 || *through<*after ||
        (kind==R2_CI_REASON_VISIT_EXTENDED?!r2_evidence_generation_valid(workspace):workspace || excluded)) return -1;
    if(excluded) for(unsigned i=0;i<R2_CI_EXTENDED_FLIGHTS;i++) {
        if(excluded[i]<0) return -1;
        if(excluded[i]) for(unsigned j=0;j<i;j++) if(excluded[i]==excluded[j]) return -1;
    }
    const char *query=NULL;
    switch(kind) {
    case R2_CI_REASON_VISIT_CLASSIFICATION:
        query="SELECT id FROM main.ci_concept_reasoning WHERE status=1 AND id>?1 AND id<=?2 ORDER BY id LIMIT 1;";break;
    case R2_CI_REASON_VISIT_KNOWLEDGE:
        query="SELECT receipt FROM main.ci_concept_knowledge_intent WHERE state=1 AND receipt>?1 AND receipt<=?2 ORDER BY receipt LIMIT 1;";break;
    case R2_CI_REASON_VISIT_EXTENDED:
        query="SELECT receipt FROM main.ci_extended_decision_v1 WHERE workspace=?3 AND state=1 AND receipt>?1 AND receipt<=?2 "
            "AND receipt NOT IN(?4,?5,?6,?7) ORDER BY receipt LIMIT 1;";break;
    default:return -1;
    }
    int64_t bound=*through;
    if(!bound && r2_ci_scalar(work,"SELECT COALESCE(max(id),0) FROM main.ci_concept_reasoning;",&bound)) return -1;
    if(bound<*after) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,query,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,*after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,bound);
    if(rc==SQLITE_OK && kind==R2_CI_REASON_VISIT_EXTENDED) {
        rc=sqlite3_bind_blob(st,3,workspace->bytes,16,SQLITE_TRANSIENT);
        for(unsigned i=0;rc==SQLITE_OK && i<R2_CI_EXTENDED_FLIGHTS;i++)
            rc=sqlite3_bind_int64(st,4+(int)i,excluded?excluded[i]:0);
    }
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;int64_t id=0;
    if(found) {
        id=sqlite3_column_int64(st,0);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && id>*after && id<=bound?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *after=found?id:0;*through=found?bound:0;*receipt=id;
    return found;
}
/* Ordinary lanes do not accept an unbound extended selection. */
static inline int r2_ci_reasoning_visit_query(sqlite3 *work,R2CIReasoningVisitKind kind,
    int64_t *after,int64_t *through,int64_t *receipt)
{return r2_ci_reasoning_visit_query_excluding(work,kind,NULL,NULL,after,through,receipt);}
#endif
