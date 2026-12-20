#ifndef R2_CI_PREPARED_REASONING_VISIT_H
#define R2_CI_PREPARED_REASONING_VISIT_H
#include "r2_ci_prepared_aux_binding.h"
#include "r2_ci_reasoning_visit.h"

/* Disposable independent round per delivery lane. Neither an identity
 * selection nor a cursor advance constitutes receipt processing. */
typedef struct {int64_t after,through;} R2CIPreparedReasonVisitCursor;
typedef enum {
    R2_CI_PREPARED_REASON_VISIT_ERROR=-1,R2_CI_PREPARED_REASON_VISIT_IDLE=0,
    R2_CI_PREPARED_REASON_VISIT_SELECTED,R2_CI_PREPARED_REASON_VISIT_YIELDED,
    R2_CI_PREPARED_REASON_VISIT_WAIT,R2_CI_PREPARED_REASON_VISIT_RECOVERY_REQUIRED
} R2CIPreparedReasonVisitStatus;
/* Use exact source/workspace semantic identity and a current knowledge
 * cut before selecting. Pending projection is a separate recovery unit;
 * this selector neither performs it nor consumes a reasoning receipt.
 * Foreground yield restores the disposable position before processing. */
static inline R2CIPreparedReasonVisitStatus r2_ci_prepared_reason_visit_excluding(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIReasoningVisitKind kind,R2CIPreparedReasonVisitCursor *cursor,
    const int64_t excluded[R2_CI_EXTENDED_FLIGHTS],
    int (*yield)(void *),void *yield_context,int64_t *selected)
{
    if(!selected) return R2_CI_PREPARED_REASON_VISIT_ERROR;
    *selected=0;
    if(!quota || !cursor || cursor->after<0 || cursor->through<cursor->after ||
        (kind!=R2_CI_REASON_VISIT_CLASSIFICATION && kind!=R2_CI_REASON_VISIT_KNOWLEDGE && kind!=R2_CI_REASON_VISIT_EXTENDED) ||
        (excluded && kind!=R2_CI_REASON_VISIT_EXTENDED) || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_REASON_VISIT_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_REASON_VISIT_YIELDED;
    R2CIPreparedOpenState state=r2_ci_prepared_connections_state(p);
    if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_aux_connections(p)?
        R2_CI_PREPARED_REASON_VISIT_ERROR:R2_CI_PREPARED_REASON_VISIT_RECOVERY_REQUIRED;
    if(state!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_REASON_VISIT_WAIT;
    sqlite3 *source=p->episodic,*knowledge=p->knowledge,*work=p->work;
    if(sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_REASON_VISIT_ERROR;
    R2CIPreparedCursor cut={0};R2CIPreparedAuxBinding binding={0};R2CIPreparedReasonVisitCursor next=*cursor;int64_t id=0;
    R2EvidenceGeneration workspace={0};
    memcpy(workspace.bytes,p->manifest.token[R2_CI_PREPARED_WORK_TOKEN],16);
    int n=-1;
    if(!r2_ci_prepared_aux_source_tx(source,&p->manifest) &&
        sqlite3_exec(knowledge,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK && !r2_ci_prepared_current_proof_tx(source,knowledge,&p->manifest,&p->cut_proof,&cut) &&
        sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK && !r2_ci_prepared_workspace_binding_proof_tx(work,source,&p->manifest,quota,&p->work_integrity,&binding))
        n=r2_ci_reasoning_visit_query_excluding(work,kind,kind==R2_CI_REASON_VISIT_EXTENDED?&workspace:NULL,
            excluded,&next.after,&next.through,&id);
    int a=r2_ci_prepared_rollback_owned(work),b=r2_ci_prepared_rollback_owned(knowledge),c=r2_ci_prepared_rollback_owned(source);
    if(a || b || c) {p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};return R2_CI_PREPARED_REASON_VISIT_RECOVERY_REQUIRED;}
    if(n<0) return R2_CI_PREPARED_REASON_VISIT_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_REASON_VISIT_YIELDED;
    *cursor=next;*selected=id;return n?R2_CI_PREPARED_REASON_VISIT_SELECTED:R2_CI_PREPARED_REASON_VISIT_IDLE;
}
static inline R2CIPreparedReasonVisitStatus r2_ci_prepared_reason_visit(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIReasoningVisitKind kind,R2CIPreparedReasonVisitCursor *cursor,
    int (*yield)(void *),void *yield_context,int64_t *selected)
{return r2_ci_prepared_reason_visit_excluding(p,quota,kind,cursor,NULL,yield,yield_context,selected);}
#endif
