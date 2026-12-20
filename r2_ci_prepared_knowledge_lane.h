#ifndef R2_CI_PREPARED_KNOWLEDGE_LANE_H
#define R2_CI_PREPARED_KNOWLEDGE_LANE_H
#include "r2_ci_prepared_knowledge_sweep.h"

/* Commit the existing knowledge result, then independently acknowledge
 * its exact original workspace operation. No model or native I/O while
 * any of these transaction callbacks own a snapshot. */
typedef enum {
    R2_CI_PREPARED_KLANE_ERROR=-1,R2_CI_PREPARED_KLANE_IDLE=0,
    R2_CI_PREPARED_KLANE_PROGRESS,R2_CI_PREPARED_KLANE_WAIT,
    R2_CI_PREPARED_KLANE_YIELDED,R2_CI_PREPARED_KLANE_RECOVERY_REQUIRED,
    R2_CI_PREPARED_KLANE_SWEEP_ADVANCED
} R2CIPreparedKnowledgeLaneStatus;
typedef struct {
    int64_t receipt;
    R2CIKnowledgeIntentState state;
    R2CIKnowledgeResult result;
} R2CIPreparedKnowledgeLaneReport;
typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    const R2CIKnowledgeOperation *operation;
    const R2CIPreparedKnowledgeSweep *sweep;
    int work_owned,semantic;
} R2CIPreparedKnowledgePublish;
static inline int r2_ci_prepared_knowledge_publish_callback(sqlite3 *knowledge,void *context)
{
    R2CIPreparedKnowledgePublish *c=context;R2CIPreparedConnections *p=c->p;
    R2CIKnowledgeOperation actual={0};R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    R2CIPreparedAuxBinding binding={0};c->semantic=-1;
    if(sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    c->work_owned=1;
    if(r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&binding) ||
        r2_ci_prepared_knowledge_operation_read_tx(p->work,&p->manifest,c->operation->receipt,&actual,&state)!=1 ||
        state!=R2_CI_KINTENT_PENDING || !r2_ci_knowledge_operation_same(c->operation,&actual)) return -1;
    /* A concurrent exact publication wins before any eligibility test. */
    R2CIIndexTokens tokens=r2_ci_prepared_knowledge_tokens(&p->manifest);
    R2CIKnowledgeResult result={0};
    int n=r2_ci_knowledge_result_read_named_using_tx(knowledge,&actual,R2_CI_MANIFEST_NAMES_LEGACY,r2_ci_prepared_knowledge_bound_tx,&p->manifest,&tokens,&result);
    if(n<0) return -1;
    if(n==1) {c->semantic=0;return 0;}
    R2CIPreparedKnowledgeSweepStatus sweep=r2_ci_prepared_knowledge_sweep_tx(knowledge,&p->manifest,&actual,c->sweep);
    if(sweep==R2_CI_PREPARED_KSWEEP_WAIT) {c->semantic=2;return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;}
    if(sweep!=R2_CI_PREPARED_KSWEEP_READY) return -1;
    c->semantic=r2_ci_knowledge_result_commit_named_using_tx(knowledge,&actual,R2_CI_MANIFEST_NAMES_LEGACY,r2_ci_prepared_knowledge_bound_tx,&p->manifest,&tokens,&result);
    if(c->semantic==0) return 0;
    return c->semantic==1 || c->semantic==2?R2_CI_PREPARED_WRITE_CALLBACK_RETRY:-1;
}
typedef struct {
    const R2CIPreparedManifest *manifest;
    const R2CIKnowledgeOperation *operation;
    const R2CIPreparedKnowledgeSweep *sweep;
    int eligibility_rejected;
    R2CIKnowledgeIntentState state;
    R2CIKnowledgeResult result;
} R2CIPreparedKnowledgeDisposition;
/* Exact committed result always wins, including after native changes.
 * Terminal non-result requires a fresh negative witness, or complete
 * positive witnesses plus the original read-only rejection predicate.
 * A transient error cannot authorize an obsolete acknowledgment. */
static inline int r2_ci_prepared_knowledge_disposition_callback(sqlite3 *work,sqlite3 *knowledge,void *context)
{
    R2CIPreparedKnowledgeDisposition *c=context;
    R2CIPreparedKnowledgeReplay replay={.manifest=c->manifest,.operation=c->operation};
    int n=r2_ci_prepared_knowledge_replay_callback(work,knowledge,&replay);
    if(n<0) return -1;
    if(n==1) {c->state=R2_CI_KINTENT_APPLIED;c->result=replay.result;return 1;}
    if(!c->sweep) return 0;
    R2CIPreparedKnowledgeSweepStatus sweep=r2_ci_prepared_knowledge_sweep_tx(knowledge,c->manifest,c->operation,c->sweep);
    if(sweep==R2_CI_PREPARED_KSWEEP_ERROR) return -1;
    if(sweep==R2_CI_PREPARED_KSWEEP_READY && c->eligibility_rejected) {
        R2CIIndexTokens tokens=r2_ci_prepared_knowledge_tokens(c->manifest);
        n=r2_ci_knowledge_eligible_named_using_tx(knowledge,c->operation,R2_CI_MANIFEST_NAMES_LEGACY,r2_ci_prepared_knowledge_bound_tx,c->manifest,&tokens);
        if(n<0) return -1;
        if(n==1) sweep=R2_CI_PREPARED_KSWEEP_OBSOLETE;
    }
    if(sweep!=R2_CI_PREPARED_KSWEEP_OBSOLETE) return 0;
    if(r2_ci_knowledge_ack_named_tx(work,R2_CI_MANIFEST_NAMES_LEGACY,c->operation,R2_CI_KINTENT_OBSOLETE)) return -1;
    c->state=R2_CI_KINTENT_OBSOLETE;return 1;
}
static inline R2CIPreparedAckResult r2_ci_prepared_knowledge_disposition(R2CIPreparedConnections *p,
    const size_t quota[5],const R2CIKnowledgeOperation *o,const R2CIPreparedKnowledgeSweep *sweep,
    int eligibility_rejected,R2CIPreparedKnowledgeLaneReport *out)
{
    if(!out || !p || !r2_ci_prepared_knowledge_operation_bound(&p->manifest,o)) return R2_CI_PREPARED_ACK_FAILED;
    R2CIPreparedKnowledgeDisposition c={.manifest=&p->manifest,.operation=o,.sweep=sweep,
        .eligibility_rejected=eligibility_rejected,.state=R2_CI_KINTENT_PENDING};
    R2CIPreparedAckResult rc=r2_ci_prepared_reasoning_ack_current(p,quota,R2_CI_PREPARED_REASON_ACK_KNOWLEDGE,o->receipt,
        r2_ci_prepared_knowledge_disposition_callback,&c);
    if(rc==R2_CI_PREPARED_ACK_COMMITTED) {out->state=c.state;out->result=c.result;}
    return rc;
}
/* A selected receipt remains the active disposable sweep until terminal
 * disposition, outage, or error. Exact replay precedes each new native
 * observation, even if a previous invocation committed but lost its ACK. */
static inline R2CIPreparedKnowledgeLaneStatus r2_ci_prepared_knowledge_lane_process(R2CIPreparedConnections *p,
    const size_t quota[5],int64_t id,R2CIPreparedKnowledgeSweep *sweep,R2CISourceReader read,void *source,
    int (*yield)(void *),void *yield_context,R2CIPreparedKnowledgeLaneReport *out)
{
    if(!out) return R2_CI_PREPARED_KLANE_ERROR;
    *out=(R2CIPreparedKnowledgeLaneReport){.state=R2_CI_KINTENT_PENDING};
    if(id<=0 || !quota || !sweep || !read || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_KLANE_ERROR;
    R2CIPreparedOpenState open_state=r2_ci_prepared_connections_state(p);
    if(open_state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_aux_connections(p)?
        R2_CI_PREPARED_KLANE_ERROR:R2_CI_PREPARED_KLANE_RECOVERY_REQUIRED;
    if(open_state!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_KLANE_WAIT;
    R2CIKnowledgeOperation o={0};R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    int n=r2_ci_prepared_knowledge_operation_read(p,quota,id,&o,&state);
    if(n==-2) return R2_CI_PREPARED_KLANE_RECOVERY_REQUIRED;
    if(n!=1) {
        r2_ci_prepared_knowledge_sweep_reset(sweep);
        return n<0?R2_CI_PREPARED_KLANE_ERROR:R2_CI_PREPARED_KLANE_IDLE;
    }
    out->receipt=id;
    R2CIPreparedAckResult ack=r2_ci_prepared_knowledge_disposition(p,quota,&o,NULL,0,out);
    if(ack==R2_CI_PREPARED_ACK_COMMITTED || ack==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED) {
        r2_ci_prepared_knowledge_sweep_reset(sweep);
        return ack==R2_CI_PREPARED_ACK_COMMITTED?R2_CI_PREPARED_KLANE_PROGRESS:R2_CI_PREPARED_KLANE_RECOVERY_REQUIRED;
    }
    if(ack==R2_CI_PREPARED_ACK_CLEANUP_FAILED) {
        r2_ci_prepared_knowledge_sweep_reset(sweep);return R2_CI_PREPARED_KLANE_RECOVERY_REQUIRED;
    }
    if(ack!=R2_CI_PREPARED_ACK_NO_RECEIPT || state!=R2_CI_KINTENT_PENDING) {
        r2_ci_prepared_knowledge_sweep_reset(sweep);return R2_CI_PREPARED_KLANE_ERROR;
    }
    if(yield && yield(yield_context)) return R2_CI_PREPARED_KLANE_YIELDED;
    R2CIPreparedKnowledgeSweepStatus fresh=r2_ci_prepared_knowledge_sweep_step_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        &o,sweep,read,source,yield,yield_context);
    switch(fresh) {
        case R2_CI_PREPARED_KSWEEP_ADVANCED: return R2_CI_PREPARED_KLANE_SWEEP_ADVANCED;
        case R2_CI_PREPARED_KSWEEP_WAIT: return R2_CI_PREPARED_KLANE_WAIT;
        case R2_CI_PREPARED_KSWEEP_YIELDED: return R2_CI_PREPARED_KLANE_YIELDED;
        case R2_CI_PREPARED_KSWEEP_RECOVERY_REQUIRED: return R2_CI_PREPARED_KLANE_RECOVERY_REQUIRED;
        case R2_CI_PREPARED_KSWEEP_READY: case R2_CI_PREPARED_KSWEEP_OBSOLETE: break;
        default: return R2_CI_PREPARED_KLANE_ERROR;
    }
    if(yield && yield(yield_context)) return R2_CI_PREPARED_KLANE_YIELDED;
    int published=0,rejected=0;
    if(fresh==R2_CI_PREPARED_KSWEEP_READY) {
        R2CIPreparedKnowledgePublish c={.p=p,.quota=quota,.operation=&o,.sweep=sweep,.semantic=-1};
        R2CIPreparedWriteResult rc=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
            r2_ci_prepared_knowledge_publish_callback,&c);
        int cleanup=c.work_owned && r2_ci_prepared_rollback_owned(p->work);
        if(cleanup || rc==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || rc==R2_CI_PREPARED_WRITE_CLEANUP_FAILED) {
            p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};
            r2_ci_prepared_cut_proof_clear(&p->cut_proof);
            r2_ci_prepared_knowledge_sweep_reset(sweep);return R2_CI_PREPARED_KLANE_RECOVERY_REQUIRED;
        }
        if(rc==R2_CI_PREPARED_WRITE_COMMITTED) published=1;
        else if(c.semantic==1) rejected=1;
        else {
            r2_ci_prepared_knowledge_sweep_reset(sweep);
            return c.semantic==2?R2_CI_PREPARED_KLANE_WAIT:R2_CI_PREPARED_KLANE_ERROR;
        }
    }
    ack=r2_ci_prepared_knowledge_disposition(p,quota,&o,sweep,rejected,out);
    r2_ci_prepared_knowledge_sweep_reset(sweep);
    if(ack==R2_CI_PREPARED_ACK_COMMITTED) return R2_CI_PREPARED_KLANE_PROGRESS;
    if(published || ack==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || ack==R2_CI_PREPARED_ACK_CLEANUP_FAILED) return R2_CI_PREPARED_KLANE_RECOVERY_REQUIRED;
    return ack==R2_CI_PREPARED_ACK_NO_RECEIPT?R2_CI_PREPARED_KLANE_WAIT:R2_CI_PREPARED_KLANE_ERROR;
}
/* Fair finite rounds; continue an active sweep before consuming another
 * visit. Projection recovery is independent of this lane and its cursor. */
static inline R2CIPreparedKnowledgeLaneStatus r2_ci_prepared_knowledge_lane_next(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedReasonVisitCursor *cursor,R2CIPreparedKnowledgeSweep *sweep,
    R2CISourceReader read,void *source,int (*yield)(void *),void *yield_context,R2CIPreparedKnowledgeLaneReport *out)
{
    if(!out) return R2_CI_PREPARED_KLANE_ERROR;
    *out=(R2CIPreparedKnowledgeLaneReport){.state=R2_CI_KINTENT_PENDING};
    if(!cursor || !sweep || !read) return R2_CI_PREPARED_KLANE_ERROR;
    int64_t selected=sweep->receipt;
    R2CIPreparedReasonVisitCursor before=*cursor;int active=selected!=0;
    if(!selected) {
        R2CIPreparedReasonVisitStatus n=r2_ci_prepared_reason_visit(p,quota,R2_CI_REASON_VISIT_KNOWLEDGE,
            cursor,yield,yield_context,&selected);
        if(n==R2_CI_PREPARED_REASON_VISIT_RECOVERY_REQUIRED) return R2_CI_PREPARED_KLANE_RECOVERY_REQUIRED;
        if(n==R2_CI_PREPARED_REASON_VISIT_ERROR) return R2_CI_PREPARED_KLANE_ERROR;
        if(n==R2_CI_PREPARED_REASON_VISIT_IDLE) return R2_CI_PREPARED_KLANE_IDLE;
        if(n==R2_CI_PREPARED_REASON_VISIT_WAIT) return R2_CI_PREPARED_KLANE_WAIT;
        if(n==R2_CI_PREPARED_REASON_VISIT_YIELDED) return R2_CI_PREPARED_KLANE_YIELDED;
    }
    R2CIPreparedKnowledgeLaneStatus rc=r2_ci_prepared_knowledge_lane_process(p,quota,selected,sweep,read,source,yield,yield_context,out);
    if(rc==R2_CI_PREPARED_KLANE_YIELDED && !active) {
        *cursor=before;r2_ci_prepared_knowledge_sweep_reset(sweep);out->receipt=0;
    } else {
        if(rc==R2_CI_PREPARED_KLANE_RECOVERY_REQUIRED) {
            /* Retry an existing selection even if publication/ACK reset its
               witnesses. A receipt alone is not a valid sweep: the next
               step re-reads the operation and reconstructs the witnesses. */
            if(active) {
                if(sweep->receipt!=selected) {
                    r2_ci_prepared_knowledge_sweep_reset(sweep);sweep->receipt=selected;
                }
            } else {
                *cursor=before;r2_ci_prepared_knowledge_sweep_reset(sweep);
            }
        }
        out->receipt=selected;
    }
    return rc;
}
#endif
