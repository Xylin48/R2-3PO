#ifndef R2_CI_PREPARED_CLASSIFICATION_H
#define R2_CI_PREPARED_CLASSIFICATION_H
#include "r2_ci_prepared_reasoning_ack.h"
#include "r2_ci_prepared_reasoning_basis.h"
#include "r2_ci_prepared_reasoning_visit.h"
#include "r2_ci_reasoning_pending.h"

/* Existing immutable reasoning receipt delivery. No new model decision,
 * new classification intent, or single-index writer on a partition. */
typedef enum {
    R2_CI_PREPARED_CLASS_ERROR=-1,R2_CI_PREPARED_CLASS_IDLE=0,
    R2_CI_PREPARED_CLASS_PROGRESS,R2_CI_PREPARED_CLASS_WAIT,
    R2_CI_PREPARED_CLASS_YIELDED,R2_CI_PREPARED_CLASS_RECOVERY_REQUIRED
} R2CIPreparedClassificationStatus;
typedef struct {int64_t receipt;R2CIReasoningState state;} R2CIPreparedClassificationReport;
static inline R2CIIndexTokens r2_ci_prepared_reason_tokens(const R2CIPreparedManifest *m)
{
    R2CIIndexTokens t={0};
    memcpy(t.target.bytes,m->token[R2_CI_PREPARED_TARGET_TOKEN],16);
    memcpy(t.journal.bytes,m->token[R2_CI_PREPARED_JOURNAL_TOKEN],16);
    return t;
}
static inline int r2_ci_prepared_classification_bound(const R2CIPreparedManifest *m,const R2CIReasoningReceipt *r)
{
    return r && r->id>0 && r->thread>0 && r->version>0 && r->review.candidate>0 &&
        (r->state==R2_CI_REASON_PENDING || r->state==R2_CI_REASON_APPLIED) && r->decision.polarity &&
        r2_ci_reasoning_decision_valid(&r->decision) &&
        !memcmp(r->review.target.bytes,m->token[R2_CI_PREPARED_TARGET_TOKEN],16) &&
        !memcmp(r->review.journal.bytes,m->token[R2_CI_PREPARED_JOURNAL_TOKEN],16);
}
/* Read only the selected immutable receipt, under already-owned work
 * snapshot. Applied rows are accepted solely to verify exact replay. */
static inline int r2_ci_prepared_classification_read_tx(sqlite3 *work,const R2CIPreparedManifest *m,
    int64_t id,R2CIReasoningReceipt *out)
{
    *out=(R2CIReasoningReceipt){0};
    if(id<=0 || sqlite3_get_autocommit(work)) return -1;
    R2CIReasoningReceipt r={0};
    int n=r2_ci_reasoning_receipt_read_tx(work,id-1,id,R2_CI_REASON_PENDING,&r);
    if(!n) n=r2_ci_reasoning_receipt_read_tx(work,id-1,id,R2_CI_REASON_APPLIED,&r);
    if(n==1) {
        if(r.id!=id || !r2_ci_prepared_classification_bound(m,&r)) return -1;
        *out=r;
    }
    return n;
}
static inline int r2_ci_prepared_classification_read(R2CIPreparedConnections *p,const size_t quota[5],
    int64_t id,R2CIReasoningReceipt *out)
{
    if(!out) return -1;
    *out=(R2CIReasoningReceipt){0};
    if(id<=0 || !quota || !r2_ci_prepared_aux_connections(p) || sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIReasoningReceipt r={0};R2CIPreparedCursor cut={0};R2CIPreparedAuxBinding binding={0};int n=-1;
    if(!r2_ci_prepared_aux_source_tx(p->episodic,&p->manifest) &&
        sqlite3_exec(p->knowledge,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK &&
        !r2_ci_prepared_current_proof_tx(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,&cut) &&
        sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK &&
        !r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,quota,&p->work_integrity,&binding))
        n=r2_ci_prepared_classification_read_tx(p->work,&p->manifest,id,&r);
    int a=r2_ci_prepared_rollback_owned(p->work),b=r2_ci_prepared_rollback_owned(p->knowledge),c=r2_ci_prepared_rollback_owned(p->episodic);
    if(a || b || c) {p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};return -2;}
    if(n<0) return -1;
    if(n) *out=r;
    return n;
}
typedef struct {
    const R2CIPreparedManifest *manifest;
    const R2CIReasoningReceipt *receipt;
    const R2CIPreparedReasonBasis *basis;
    R2CIReasoningState disposition;
    int review_obsolete;
} R2CIPreparedClassificationAck;
/* Committed classification wins. A negative native witness or changed
 * review can authorize OBSOLETE only when it is still true under the
 * exact same current cut as the independent workspace ACK. */
static inline int r2_ci_prepared_classification_ack_callback(sqlite3 *work,sqlite3 *knowledge,void *context)
{
    R2CIPreparedClassificationAck *c=context;R2CIReasoningReceipt actual={0};
    if(r2_ci_prepared_classification_read_tx(work,c->manifest,c->receipt->id,&actual)!=1 ||
        !r2_ci_reasoning_receipt_same(c->receipt,&actual)) return -1;
    R2CIIndexTokens tokens=r2_ci_prepared_reason_tokens(c->manifest);R2EvidenceGeneration workspace={0};
    memcpy(workspace.bytes,c->manifest->token[R2_CI_PREPARED_WORK_TOKEN],16);
    int n=r2_ci_reasoning_ack_projected_tx(work,knowledge,c->receipt,&workspace,r2_ci_prepared_knowledge_bound_tx,c->manifest,&tokens);
    if(n<0) return -1;
    if(n==1) {c->disposition=R2_CI_REASON_APPLIED;return 1;}
    if(actual.state!=R2_CI_REASON_PENDING) return -1;
    if(!c->basis) return 0;
    R2CIPreparedBasisStatus basis=r2_ci_prepared_reason_basis_tx(knowledge,c->manifest,
        c->receipt->decision.considered,c->receipt->decision.considered_count,c->basis);
    if(basis==R2_CI_PREPARED_BASIS_ERROR) return -1;
    if(basis==R2_CI_PREPARED_BASIS_READY && c->review_obsolete) {
        n=r2_ci_reasoning_review_current_tx(knowledge,c->receipt,r2_ci_prepared_knowledge_bound_tx,c->manifest,&tokens);
        if(n<0) return -1;
        if(!n) basis=R2_CI_PREPARED_BASIS_OBSOLETE;
    }
    if(basis!=R2_CI_PREPARED_BASIS_OBSOLETE) return 0;
    if(r2_ci_reasoning_ack_tx(work,c->receipt,R2_CI_REASON_OBSOLETE)) return -1;
    c->disposition=R2_CI_REASON_OBSOLETE;return 1;
}
static inline R2CIPreparedAckResult r2_ci_prepared_classification_ack(R2CIPreparedConnections *p,const size_t quota[5],
    const R2CIReasoningReceipt *receipt,const R2CIPreparedReasonBasis *basis,int review_obsolete,R2CIReasoningState *out)
{
    if(!out) return R2_CI_PREPARED_ACK_FAILED;
    *out=R2_CI_REASON_PENDING;
    if(!p || !receipt || receipt->state!=R2_CI_REASON_PENDING || !r2_ci_prepared_classification_bound(&p->manifest,receipt)) return R2_CI_PREPARED_ACK_FAILED;
    R2CIPreparedClassificationAck c={.manifest=&p->manifest,.receipt=receipt,.basis=basis,.review_obsolete=review_obsolete};
    R2CIPreparedAckResult rc=r2_ci_prepared_reasoning_ack_current(p,quota,R2_CI_PREPARED_REASON_ACK_CLASSIFICATION,receipt->id,r2_ci_prepared_classification_ack_callback,&c);
    if(rc==R2_CI_PREPARED_ACK_COMMITTED) *out=c.disposition;
    return rc;
}
typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    const R2CIReasoningReceipt *receipt;
    const R2CIPreparedReasonBasis *basis;
    int semantic,work_owned;
} R2CIPreparedClassificationPublish;
/* Keep the immutable workspace receipt pinned through the knowledge
 * commit. No workspace writes occur in this callback. The owner releases
 * its read snapshot even if the knowledge commit or cleanup fails. */
static inline int r2_ci_prepared_classification_publish_callback(sqlite3 *knowledge,void *context)
{
    R2CIPreparedClassificationPublish *c=context;R2CIPreparedConnections *p=c->p;
    R2CIReasoningReceipt actual={0};R2CIPreparedAuxBinding binding={0};c->semantic=-1;
    if(sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    c->work_owned=1;
    if(r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&binding) ||
        r2_ci_prepared_classification_read_tx(p->work,&p->manifest,c->receipt->id,&actual)!=1 ||
        actual.state!=R2_CI_REASON_PENDING || !r2_ci_reasoning_receipt_same(c->receipt,&actual)) return -1;
    R2CIPreparedBasisStatus basis=r2_ci_prepared_reason_basis_tx(knowledge,&p->manifest,c->receipt->decision.considered,
        c->receipt->decision.considered_count,c->basis);
    if(basis!=R2_CI_PREPARED_BASIS_READY) {
        if(basis==R2_CI_PREPARED_BASIS_WAIT) {
            c->semantic=R2_CI_REASON_PENDING;return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;
        }
        return -1;
    }
    R2CIIndexTokens tokens=r2_ci_prepared_reason_tokens(&p->manifest);
    c->semantic=r2_ci_reasoning_apply_observed_tx(knowledge,c->receipt,c->basis->fresh,r2_ci_prepared_knowledge_bound_tx,&p->manifest,&tokens);
    if(c->semantic==R2_CI_REASON_APPLIED) return 0;
    return c->semantic==R2_CI_REASON_PENDING || c->semantic==R2_CI_REASON_OBSOLETE?
        R2_CI_PREPARED_WRITE_CALLBACK_RETRY:-1;
}
static inline R2CIPreparedClassificationStatus r2_ci_prepared_classification_process(R2CIPreparedConnections *p,
    const size_t quota[5],int64_t id,R2CISourceReader read,void *source,int (*yield)(void *),void *yield_context,
    R2CIPreparedClassificationReport *out)
{
    if(!out) return R2_CI_PREPARED_CLASS_ERROR;
    *out=(R2CIPreparedClassificationReport){.state=R2_CI_REASON_PENDING};
    if(!quota || id<=0 || !read || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_CLASS_ERROR;
    R2CIPreparedOpenState state=r2_ci_prepared_connections_state(p);
    if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_aux_connections(p)?
        R2_CI_PREPARED_CLASS_ERROR:R2_CI_PREPARED_CLASS_RECOVERY_REQUIRED;
    if(state!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_CLASS_WAIT;
    R2CIReasoningReceipt r={0};int n=r2_ci_prepared_classification_read(p,quota,id,&r);
    if(n==-2) return R2_CI_PREPARED_CLASS_RECOVERY_REQUIRED;
    if(n<0) return R2_CI_PREPARED_CLASS_ERROR;
    if(!n) return R2_CI_PREPARED_CLASS_IDLE;
    out->receipt=id;
    /* The original ACK API expects the pending form of the immutable
       operation even when the workspace already records APPLIED. */
    r.state=R2_CI_REASON_PENDING;
    R2CIPreparedAckResult ack=r2_ci_prepared_classification_ack(p,quota,&r,NULL,0,&out->state);
    if(ack==R2_CI_PREPARED_ACK_COMMITTED) return R2_CI_PREPARED_CLASS_PROGRESS;
    if(ack==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || ack==R2_CI_PREPARED_ACK_CLEANUP_FAILED) return R2_CI_PREPARED_CLASS_RECOVERY_REQUIRED;
    if(ack!=R2_CI_PREPARED_ACK_NO_RECEIPT) return R2_CI_PREPARED_CLASS_ERROR;
    R2CIPreparedReasonBasis basis={0};R2CIPreparedBasisStatus fresh=r2_ci_prepared_reason_basis_refresh_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        r.decision.considered,r.decision.considered_count,read,source,yield,yield_context,&basis);
    if(fresh==R2_CI_PREPARED_BASIS_ERROR) return R2_CI_PREPARED_CLASS_ERROR;
    if(fresh==R2_CI_PREPARED_BASIS_WAIT) return R2_CI_PREPARED_CLASS_WAIT;
    if(fresh==R2_CI_PREPARED_BASIS_YIELDED) return R2_CI_PREPARED_CLASS_YIELDED;
    if(fresh==R2_CI_PREPARED_BASIS_RECOVERY_REQUIRED) return R2_CI_PREPARED_CLASS_RECOVERY_REQUIRED;
    int published=0,review_obsolete=0;
    if(fresh==R2_CI_PREPARED_BASIS_READY) {
        R2CIPreparedClassificationPublish c={.p=p,.quota=quota,.receipt=&r,.basis=&basis,.semantic=-1};
        R2CIPreparedWriteResult written=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_classification_publish_callback,&c);
        int cleanup=c.work_owned && r2_ci_prepared_rollback_owned(p->work);
        if(cleanup || written==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || written==R2_CI_PREPARED_WRITE_CLEANUP_FAILED) {
            p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};
            r2_ci_prepared_cut_proof_clear(&p->cut_proof);
            return R2_CI_PREPARED_CLASS_RECOVERY_REQUIRED;
        }
        if(written==R2_CI_PREPARED_WRITE_COMMITTED) published=1;
        else if(c.semantic==R2_CI_REASON_PENDING) return R2_CI_PREPARED_CLASS_WAIT;
        else if(c.semantic==R2_CI_REASON_OBSOLETE) review_obsolete=1;
        else return R2_CI_PREPARED_CLASS_ERROR;
    } else if(fresh!=R2_CI_PREPARED_BASIS_OBSOLETE) return R2_CI_PREPARED_CLASS_ERROR;
    ack=r2_ci_prepared_classification_ack(p,quota,&r,&basis,review_obsolete,&out->state);
    if(ack==R2_CI_PREPARED_ACK_COMMITTED) return R2_CI_PREPARED_CLASS_PROGRESS;
    if(published || ack==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || ack==R2_CI_PREPARED_ACK_CLEANUP_FAILED) return R2_CI_PREPARED_CLASS_RECOVERY_REQUIRED;
    return ack==R2_CI_PREPARED_ACK_NO_RECEIPT?R2_CI_PREPARED_CLASS_WAIT:R2_CI_PREPARED_CLASS_ERROR;
}
static inline R2CIPreparedClassificationStatus r2_ci_prepared_classification_next(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedReasonVisitCursor *cursor,R2CISourceReader read,void *source,
    int (*yield)(void *),void *yield_context,R2CIPreparedClassificationReport *out)
{
    if(!out) return R2_CI_PREPARED_CLASS_ERROR;
    *out=(R2CIPreparedClassificationReport){.state=R2_CI_REASON_PENDING};
    if(!read || !cursor) return R2_CI_PREPARED_CLASS_ERROR;
    R2CIPreparedReasonVisitCursor before=*cursor;
    int64_t selected=0;
    R2CIPreparedReasonVisitStatus n=r2_ci_prepared_reason_visit(p,quota,R2_CI_REASON_VISIT_CLASSIFICATION,cursor,yield,yield_context,&selected);
    if(n==R2_CI_PREPARED_REASON_VISIT_RECOVERY_REQUIRED) return R2_CI_PREPARED_CLASS_RECOVERY_REQUIRED;
    if(n==R2_CI_PREPARED_REASON_VISIT_ERROR) return R2_CI_PREPARED_CLASS_ERROR;
    if(n==R2_CI_PREPARED_REASON_VISIT_IDLE) return R2_CI_PREPARED_CLASS_IDLE;
    if(n==R2_CI_PREPARED_REASON_VISIT_WAIT) return R2_CI_PREPARED_CLASS_WAIT;
    if(n==R2_CI_PREPARED_REASON_VISIT_YIELDED) return R2_CI_PREPARED_CLASS_YIELDED;
    R2CIPreparedClassificationStatus rc=r2_ci_prepared_classification_process(p,quota,selected,read,source,yield,yield_context,out);
    if(rc==R2_CI_PREPARED_CLASS_YIELDED) {*cursor=before;out->receipt=0;}
    else {
        if(rc==R2_CI_PREPARED_CLASS_RECOVERY_REQUIRED) *cursor=before;
        out->receipt=selected;
    }
    return rc;
}
#endif
