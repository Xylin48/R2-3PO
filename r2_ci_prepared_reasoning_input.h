#ifndef R2_CI_PREPARED_REASONING_INPUT_H
#define R2_CI_PREPARED_REASONING_INPUT_H
#include "r2_ci_prepared_reasoning_work.h"

/* Keep the original bounded collector, JSON contract and parser. Only
 * the snapshot and native payload owners differ from the legacy path. */
typedef enum {
    R2_CI_PREPARED_REASON_INPUT_ERROR=-1,R2_CI_PREPARED_REASON_INPUT_EMPTY=0,
    R2_CI_PREPARED_REASON_INPUT_READY,R2_CI_PREPARED_REASON_INPUT_GAP_COMMITTED,
    R2_CI_PREPARED_REASON_INPUT_RETRY,R2_CI_PREPARED_REASON_INPUT_PENDING,
    R2_CI_PREPARED_REASON_INPUT_RECOVERY_REQUIRED,R2_CI_PREPARED_REASON_INPUT_YIELDED
} R2CIPreparedReasonInputStatus;
static inline R2CIPreparedReasonInputStatus r2_ci_prepared_reason_input_status(R2CIPreparedConceptStatus rc)
{
    if(rc==R2_CI_PREPARED_CONCEPT_ERROR) return R2_CI_PREPARED_REASON_INPUT_ERROR;
    if(rc==R2_CI_PREPARED_CONCEPT_PENDING) return R2_CI_PREPARED_REASON_INPUT_PENDING;
    if(rc==R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED) return R2_CI_PREPARED_REASON_INPUT_RECOVERY_REQUIRED;
    if(rc==R2_CI_PREPARED_CONCEPT_YIELDED) return R2_CI_PREPARED_REASON_INPUT_YIELDED;
    return R2_CI_PREPARED_REASON_INPUT_RETRY;
}
/* Metadata-only host preflight under the prepared current cut.
 * Keep workspace pending decisions distinct from a recoverable split
 * projection. Neither consumes a model collection opportunity. */
typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    int64_t thread,version;
    R2CIConceptContinuation continuation;
    int cleanup;
} R2CIPreparedReasoningPreflight;
static inline int r2_ci_prepared_reasoning_preflight_read(sqlite3 *index,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    R2CIPreparedReasoningPreflight *c=context;R2CIPreparedConnections *p=c->p;
    if(index!=p->knowledge || sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIPreparedAuxBinding aux={0};
    R2CICoordinator binding=r2_ci_prepared_extended_binding(&p->manifest);
    R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(&p->manifest);
    R2CIConceptContinuation v={0};int n=-1;
    if(!r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&aux)) {
        n=r2_ci_concept_continuation_work_tx(&binding,p->work,c->thread,&v);
        if(n==1 && (v.thread.version!=c->version || v.thread.state>=R2_CI_THREAD_COMPLETED)) n=0;
        if(n==1) {
            int pending=r2_ci_decision_thread_pending_query(p->work,c->thread);
            if(pending) n=pending<0?-1:0;
        }
        if(n==1) {
            n=r2_ci_concept_review_owned_tx(index,v.saved.candidate,&v.current,
                r2_ci_prepared_knowledge_read_bound,cut,&tokens);
            if(n==1) r2_ci_concept_continuation_observed(&v,n);
        }
    }
    if(r2_ci_prepared_rollback_owned(p->work)) {p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};c->cleanup=1;return -1;}
    if(n==1) c->continuation=v;
    return n;
}
static inline R2CIPreparedReasonInputStatus r2_ci_prepared_reasoning_preflight(
    R2CIPreparedConnections *p,const size_t quota[5],int64_t thread,int64_t version,R2CIConceptContinuation *out)
{
    if(!out) return R2_CI_PREPARED_REASON_INPUT_ERROR;
    *out=(R2CIConceptContinuation){0};
    if(!quota || thread<=0 || version<=0 || !r2_ci_prepared_aux_connections(p))
        return R2_CI_PREPARED_REASON_INPUT_ERROR;
    R2CIPreparedReasoningPreflight c={.p=p,.quota=quota,.thread=thread,.version=version};
    int n=r2_ci_prepared_read_classified(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        r2_ci_prepared_reasoning_preflight_read,&c);
    if(n==-2 || c.cleanup) return R2_CI_PREPARED_REASON_INPUT_RECOVERY_REQUIRED;
    if(n==R2_CI_PREPARED_READ_PENDING) return R2_CI_PREPARED_REASON_INPUT_PENDING;
    if(n<0) return R2_CI_PREPARED_REASON_INPUT_ERROR;
    if(n!=1) return R2_CI_PREPARED_REASON_INPUT_RETRY;
    *out=c.continuation;return R2_CI_PREPARED_REASON_INPUT_READY;
}

typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    const R2CIConceptSelection *s;
    R2CIReasoningInput *input;
    R2CIThread thread;
    int final,cleanup;
    R2CIPreparedReasonInputStatus status;
} R2CIPreparedReasoningPlan;
static inline int r2_ci_prepared_reasoning_plan_using_tx(R2CIPreparedReasoningPlan *c,
    R2CIIndexBinding layout,const void *expected)
{
    R2CIPreparedConnections *p=c->p;const R2CIConceptSelection *s=c->s;
    R2CIReasoningInput *v=c->input;sqlite3 *work=p->work,*index=p->knowledge;
    R2CIPreparedSelectionSnapshot snapshot={0};
    R2CIPreparedConceptStatus rc=r2_ci_prepared_selection_snapshot_using_tx(p,s,layout,expected,&snapshot);
    if(rc!=R2_CI_PREPARED_CONCEPT_PROGRESS) {c->status=r2_ci_prepared_reason_input_status(rc);return rc<0?-1:1;}
    R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(&p->manifest);
    R2CIConceptReview current={0};
    R2CIConceptRefreshResult result=r2_ci_concept_refresh_finish_owned_tx(index,&s->refresh,
        layout,expected,&tokens,&current);
    if(result==R2_CI_CONCEPT_REFRESH_ERROR) return -1;
    if(result!=R2_CI_CONCEPT_REFRESH_COMPLETE || !r2_ci_concept_same(&current,&s->review)) {
        c->status=R2_CI_PREPARED_REASON_INPUT_RETRY;return 1;
    }
    /* The full selected-source proof above and the continuation witness
     * refer to the same pinned work/index transactions. Keep the
     * refresh finish check; reuse only its already validated thread
     * and attention when the independent review is identical. */
    if(!r2_ci_concept_same(&snapshot.review,&current)) {
        c->status=R2_CI_PREPARED_REASON_INPUT_RETRY;return 1;
    }
    R2CIThread thread=snapshot.thread;int n=0;
    if(thread.version!=s->version || !r2_ci_concept_selection_thread_same(&s->base,&thread) ||
        (c->final && (!r2_ci_thread_equal(&thread,&c->thread) ||
                     !r2_ci_concept_selection_bases_same(&v->base,&s->base)))) {
        c->status=R2_CI_PREPARED_REASON_INPUT_RETRY;return 1;
    }
    R2CICumulativePlan cumulative={0};R2CISynthesisPlan synthesis={0};
    R2CIExtendedAttention attention={0};R2CIExtendedSynthesisPlan ext_synthesis={0};
    if(r2_ci_cumulative_plan_tx(work,s,&cumulative)<0 ||
        (cumulative.start && cumulative.done==cumulative.total &&
         r2_ci_synthesis_plan_tx(work,s,&cumulative,&synthesis)<0)) return -1;
    n=snapshot.extended;attention=snapshot.attention;
    if(n==R2_CI_EXT_PROGRESS_PENDING || !r2_ci_extended_attention_same(&attention,&s->extended)) {
        c->status=R2_CI_PREPARED_REASON_INPUT_RETRY;return 1;
    }
    if(n==1 && !attention.next.ref && !attention.progress.gaps && !attention.progress.deferred &&
        r2_ci_extended_synthesis_plan_tx(work,&attention.progress,s->version,&ext_synthesis)!=1) return -1;
    if(!c->final) {
        v->thread=s->thread;v->version=s->version;v->base=s->base;v->review=current;
        v->scope=r2_ci_reasoning_scope(&s->refresh.sources);v->total=s->refresh.sources.count;
        v->cumulative=cumulative;v->synthesis=synthesis;v->extended=attention;v->extended_synthesis=ext_synthesis;
        c->thread=thread;c->status=R2_CI_PREPARED_REASON_INPUT_READY;return 0;
    }
    if(!r2_ci_cumulative_same(&v->cumulative,&cumulative) ||
        !r2_ci_synthesis_same(&v->synthesis,&synthesis) ||
        !r2_ci_extended_attention_same(&v->extended,&attention) ||
        !r2_ci_extended_synthesis_same(&v->extended_synthesis,&ext_synthesis)) {
        c->status=R2_CI_PREPARED_REASON_INPUT_RETRY;return 1;
    }
    R2CIRevision considered[R2_CI_REASON_INPUT_MAX]={0};
    for(size_t i=0;i<v->count;i++) considered[i]=v->items[i].receipt;
    if(v->extended.progress.retry.version && v->extended_slot &&
        r2_ci_extended_prior_read_tx(work,&v->extended.progress,&current,&v->extended.next,
            &considered[v->extended_slot-1],&v->extended_prior)!=1) return -1;
    v->reaffirm_allowed=!s->refresh.sources.history_before && !s->refresh.sources.comparison_pending &&
        !s->refresh.sources.comparison_older && v->endpoint_slots[0] && v->endpoint_slots[1] &&
        v->endpoint_slots[0]!=v->endpoint_slots[1] && r2_ci_meta_basis_state(&current.review)!=R2_CI_ORIGIN_CURRENT;
    if(r2_ci_adoption_named_using_tx(index,&current,&v->adoption,R2_CI_MANIFEST_NAMES_LEGACY,
        layout,expected,&tokens)<0) return -1;
    v->adopt_allowed=v->adoption.state!=R2_CI_ADOPTION_CURRENT &&
        r2_ci_meta_learning_eligibility(&current.review)==R2_CI_LEARN_ELIGIBLE &&
        r2_ci_knowledge_complete_input(&s->refresh.sources,considered,v->count);
    if(v->adoption.state!=R2_CI_ADOPTION_CURRENT && v->synthesis.start && !v->synthesis.count &&
        v->synthesis.after==v->synthesis.total) {
        R2CICumulativeManifest manifest={0};
        n=r2_ci_manifest_export_tx(work,s,&manifest);
        if(n<0) return -1;
        if(n==1 && r2_ci_manifest_eligible(&manifest,&current)) {
            v->cumulative_adopt_allowed=1;memcpy(v->manifest_digest,manifest.digest,32);
        }
    }
    if(v->adoption.state!=R2_CI_ADOPTION_CURRENT && v->extended.progress.session.start &&
        v->extended_synthesis.last.through==v->extended.progress.session.total) {
        R2CICoordinator binding=r2_ci_prepared_extended_binding(&p->manifest);
        unsigned char placement[32];r2_ci_prepared_selection_placement(&p->manifest,placement);
        n=r2_ci_extended_offer_owned_tx(work,index,&binding,s->thread,s->version,&current,
            layout,expected,&tokens,placement,R2_CI_EXT_AUDIT_PREPARED,&v->extended_offer);
        if(n<0) return -1;
        v->extended_adopt_allowed=n;
    }
    c->status=R2_CI_PREPARED_REASON_INPUT_READY;return 0;
}
/* The save owner may write the workspace and must retain the original
 * complete role checks. Only the read callback receives the scoped cut. */
static inline int r2_ci_prepared_reasoning_plan_tx(R2CIPreparedReasoningPlan *c)
{return r2_ci_prepared_reasoning_plan_using_tx(c,r2_ci_prepared_knowledge_bound_tx,&c->p->manifest);}
static inline int r2_ci_prepared_reasoning_plan_read(sqlite3 *index,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    R2CIPreparedReasoningPlan *c=context;R2CIPreparedConnections *p=c->p;
    if(index!=p->knowledge || sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIPreparedAuxBinding binding={0};int n=-1;
    if(!r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&binding))
        n=r2_ci_prepared_reasoning_plan_using_tx(c,r2_ci_prepared_knowledge_read_bound,cut);
    if(r2_ci_prepared_rollback_owned(p->work)) {p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};c->cleanup=1;return -1;}
    return n;
}
static inline R2CIPreparedReasonInputStatus r2_ci_prepared_reasoning_plan(R2CIPreparedReasoningPlan *c)
{
    R2CIPreparedConnections *p=c->p;
    if(!r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_REASON_INPUT_ERROR;
    c->status=R2_CI_PREPARED_REASON_INPUT_ERROR;
    int n=r2_ci_prepared_read_classified(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_reasoning_plan_read,c);
    if(n==-2 || c->cleanup) return R2_CI_PREPARED_REASON_INPUT_RECOVERY_REQUIRED;
    if(n==R2_CI_PREPARED_READ_PENDING) return R2_CI_PREPARED_REASON_INPUT_PENDING;
    if(n<0) return r2_ci_prepared_aux_connections(p)?R2_CI_PREPARED_REASON_INPUT_ERROR:
        R2_CI_PREPARED_REASON_INPUT_RECOVERY_REQUIRED;
    return c->status;
}
typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    const R2CIConceptSelection *s;
    R2CIPreparedReasonInputStatus *status;
} R2CIPreparedReasoningCollect;
static inline R2CIConceptRefreshResult r2_ci_prepared_reasoning_payload(const void *context,size_t position,
    R2CISourceReader read,void *native,R2EvidenceScopedPage *out)
{
    const R2CIPreparedReasoningCollect *c=context;
    R2CIPreparedConceptStatus rc=r2_ci_prepared_selection_payload(c->p,c->quota,c->s,position,read,native,out);
    if(rc==R2_CI_PREPARED_CONCEPT_COMPLETE) return R2_CI_CONCEPT_REFRESH_COMPLETE;
    *c->status=r2_ci_prepared_reason_input_status(rc);
    return rc==R2_CI_PREPARED_CONCEPT_ERROR?R2_CI_CONCEPT_REFRESH_ERROR:R2_CI_CONCEPT_REFRESH_RETRY;
}
static inline int r2_ci_prepared_reasoning_gap(const void *context,size_t position,R2CIExtendedGapReason reason)
{
    const R2CIPreparedReasoningCollect *c=context;
    R2CIPreparedReasoningGap gap={.s=c->s,.position=position,.reason=reason};
    R2CIPreparedReasonWorkStatus rc=r2_ci_prepared_reasoning_work_scoped(c->p,c->quota,
        r2_ci_prepared_reasoning_gap_scoped_tx,&gap,r2_ci_prepared_reasoning_gap_authorize,NULL);
    if(rc==R2_CI_PREPARED_REASON_WORK_COMMITTED) return 0;
    *c->status=rc==R2_CI_PREPARED_REASON_WORK_RECOVERY_REQUIRED?R2_CI_PREPARED_REASON_INPUT_RECOVERY_REQUIRED:
        rc==R2_CI_PREPARED_REASON_WORK_WAIT?R2_CI_PREPARED_REASON_INPUT_RETRY:R2_CI_PREPARED_REASON_INPUT_ERROR;
    return -1;
}
static inline R2CIPreparedReasonInputStatus r2_ci_prepared_reasoning_input(R2CIPreparedConnections *p,
    const size_t quota[5],const R2CIConceptSelection *s,R2CISourceReader read,void *native,
    R2CIYield yield,void *yield_context,R2CIReasoningInput *out)
{
    if(!out) return R2_CI_PREPARED_REASON_INPUT_ERROR;
    *out=(R2CIReasoningInput){0};
    if(!quota || !s || s->result!=R2_CI_CONCEPT_REFRESH_COMPLETE || !read ||
        !r2_ci_prepared_concept_bound(p,&s->refresh)) return R2_CI_PREPARED_REASON_INPUT_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_REASON_INPUT_YIELDED;
    R2CIReasoningInput v={0};
    R2CIPreparedReasoningPlan plan={.p=p,.quota=quota,.s=s,.input=&v};
    R2CIPreparedReasonInputStatus rc=r2_ci_prepared_reasoning_plan(&plan);
    if(rc!=R2_CI_PREPARED_REASON_INPUT_READY) return rc;
    R2CIPreparedReasonInputStatus failure=R2_CI_PREPARED_REASON_INPUT_ERROR;
    R2CIPreparedReasoningCollect collect={.p=p,.quota=quota,.s=s,.status=&failure};
    int n=r2_ci_reasoning_collect(s,r2_ci_prepared_reasoning_payload,r2_ci_prepared_reasoning_gap,
        &collect,read,native,yield,yield_context,&v);
    if(n!=1) return n==R2_CI_REASON_GAP_COMMITTED?R2_CI_PREPARED_REASON_INPUT_GAP_COMMITTED:
        n==R2_CI_REASON_YIELDED?R2_CI_PREPARED_REASON_INPUT_YIELDED:n==0?R2_CI_PREPARED_REASON_INPUT_EMPTY:failure;
    plan.final=1;
    rc=r2_ci_prepared_reasoning_plan(&plan);
    if(rc!=R2_CI_PREPARED_REASON_INPUT_READY) {r2_ci_reasoning_input_release(&v);return rc;}
    if(r2_ci_reasoning_input_json(&v,s,&plan.thread)) {
        r2_ci_reasoning_input_release(&v);return R2_CI_PREPARED_REASON_INPUT_ERROR;
    }
    *out=v;return R2_CI_PREPARED_REASON_INPUT_READY;
}
#endif
