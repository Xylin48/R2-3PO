#ifndef R2_CI_PREPARED_CONCEPT_REFRESH_H
#define R2_CI_PREPARED_CONCEPT_REFRESH_H
#include "r2_ci_concept_refresh.h"
#include "r2_ci_prepared_turn_admission.h"
#include "r2_ci_prepared_read.h"

/* The original concept inventory and observations remain the reasoning
 * input contract. Only the transaction and evidence delivery owners
 * differ. This adapter does not create or advance a saved thread. */
typedef enum {
    R2_CI_PREPARED_CONCEPT_ERROR=-1,R2_CI_PREPARED_CONCEPT_PROGRESS=0,
    R2_CI_PREPARED_CONCEPT_COMPLETE,R2_CI_PREPARED_CONCEPT_RETRY,
    R2_CI_PREPARED_CONCEPT_ABSENT,R2_CI_PREPARED_CONCEPT_UNAVAILABLE,
    R2_CI_PREPARED_CONCEPT_PENDING,R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED,
    R2_CI_PREPARED_CONCEPT_YIELDED
} R2CIPreparedConceptStatus;
static inline R2CIIndexTokens r2_ci_prepared_concept_tokens(const R2CIPreparedManifest *m)
{
    R2CIIndexTokens t={0};
    memcpy(t.target.bytes,m->token[R2_CI_PREPARED_TARGET_TOKEN],16);
    memcpy(t.journal.bytes,m->token[R2_CI_PREPARED_JOURNAL_TOKEN],16);
    return t;
}
static inline int r2_ci_prepared_concept_bound(R2CIPreparedConnections *p,const R2CIConceptRefresh *r)
{
    if(!r || !r2_ci_prepared_aux_connections(p) || r->sources.candidate<=0 ||
        !r->sources.count || r->sources.count>R2_CI_CONCEPT_SOURCE_MAX ||
        r->next>r->sources.count) return 0;
    R2CIIndexTokens t=r2_ci_prepared_concept_tokens(&p->manifest);
    return !memcmp(t.target.bytes,r->sources.target.bytes,16) &&
        !memcmp(t.journal.bytes,r->sources.journal.bytes,16);
}
static inline R2CIPreparedConceptStatus r2_ci_prepared_concept_cut(R2CIPreparedConnections *p)
{
    if(!r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_CONCEPT_ERROR;
    R2CIPreparedOpenState s=r2_ci_prepared_connections_state(p);
    return s==R2_CI_PREPARED_OPEN_CURRENT?R2_CI_PREPARED_CONCEPT_PROGRESS:
        s==R2_CI_PREPARED_OPEN_INVALID?(r2_ci_prepared_aux_connections(p)?R2_CI_PREPARED_CONCEPT_ERROR:R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED):R2_CI_PREPARED_CONCEPT_PENDING;
}
typedef struct {
    R2CIPreparedConnections *p;
    int64_t candidate,comparison_after;
    const int64_t *after;
    R2CIConceptRefresh refresh;
} R2CIPreparedConceptBegin;
static inline int r2_ci_prepared_concept_begin_read(sqlite3 *knowledge,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    R2CIPreparedConceptBegin *c=context;R2CIConceptReview review={0};
    R2CIIndexTokens t=r2_ci_prepared_concept_tokens(&c->p->manifest);
    int n=r2_ci_concept_sources_attention_owned_tx(knowledge,c->candidate,c->after,c->comparison_after,
        &c->refresh.sources,&review,r2_ci_prepared_knowledge_read_bound,cut,&t);
    return n==1?0:n==0?1:-1;
}
static inline R2CIPreparedConceptStatus r2_ci_prepared_concept_begin(R2CIPreparedConnections *p,
    int64_t candidate,const int64_t *after,int64_t comparison_after,R2CIConceptRefresh *out)
{
    if(!out) return R2_CI_PREPARED_CONCEPT_ERROR;
    *out=(R2CIConceptRefresh){0};
    if(candidate<=0 || comparison_after < -1) return R2_CI_PREPARED_CONCEPT_ERROR;
    R2CIPreparedConceptStatus status=r2_ci_prepared_concept_cut(p);
    if(status!=R2_CI_PREPARED_CONCEPT_PROGRESS) return status;
    R2CIPreparedConceptBegin c={.p=p,.candidate=candidate,.comparison_after=comparison_after,.after=after};
    int rc=r2_ci_prepared_read_current_scoped(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_concept_begin_read,&c);
    if(rc) return rc==1?R2_CI_PREPARED_CONCEPT_ABSENT:rc==-2?R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED:R2_CI_PREPARED_CONCEPT_ERROR;
    *out=c.refresh;return R2_CI_PREPARED_CONCEPT_PROGRESS;
}
typedef struct {
    R2CIPreparedConnections *p;
    const R2CIConceptRefresh *refresh;
    R2CIConceptReview review;
    R2CIConceptRefreshResult result;
} R2CIPreparedConceptFinish;
static inline int r2_ci_prepared_concept_finish_read(sqlite3 *knowledge,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    R2CIPreparedConceptFinish *c=context;
    R2CIIndexTokens t=r2_ci_prepared_concept_tokens(&c->p->manifest);
    c->result=r2_ci_concept_refresh_finish_owned_tx(knowledge,c->refresh,
        r2_ci_prepared_knowledge_read_bound,cut,&t,&c->review);
    return c->result==R2_CI_CONCEPT_REFRESH_COMPLETE?0:c->result==R2_CI_CONCEPT_REFRESH_ERROR?-1:1;
}
static inline R2CIPreparedConceptStatus r2_ci_prepared_concept_finish(R2CIPreparedConnections *p,
    const R2CIConceptRefresh *r,R2CIConceptReview *out)
{
    if(!out) return R2_CI_PREPARED_CONCEPT_ERROR;
    *out=(R2CIConceptReview){0};
    if(!r2_ci_prepared_concept_bound(p,r) || r->next!=r->sources.count) return R2_CI_PREPARED_CONCEPT_ERROR;
    R2CIPreparedConceptStatus status=r2_ci_prepared_concept_cut(p);
    if(status!=R2_CI_PREPARED_CONCEPT_PROGRESS) return status;
    R2CIPreparedConceptFinish c={.p=p,.refresh=r,.result=R2_CI_CONCEPT_REFRESH_ERROR};
    int n=r2_ci_prepared_read_current_scoped(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_concept_finish_read,&c);
    if(n) return n==-2?R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED:n<0?R2_CI_PREPARED_CONCEPT_ERROR:
        c.result==R2_CI_CONCEPT_REFRESH_ABSENT?R2_CI_PREPARED_CONCEPT_ABSENT:R2_CI_PREPARED_CONCEPT_RETRY;
    *out=c.review;return R2_CI_PREPARED_CONCEPT_COMPLETE;
}
typedef struct {
    sqlite3 *source;
    const R2CIPreparedManifest *manifest;
    const R2CIRevision *revision;
    int found;
    R2CIPreparedKnowledgeScopedRead after_receipt;
    void *after_context;
} R2CIPreparedConceptReceipt;
static inline int r2_ci_prepared_concept_receipt_read(sqlite3 *knowledge,void *context)
{
    R2CIPreparedConceptReceipt *c=context;int64_t episode=0;
    if(!r2_ci_prepared_episodic_bound_tx(c->source,c->manifest)) return -1;
    if(r2_ci_registry_dependency_tx(knowledge,c->revision)!=R2_CI_RESOLVED) return 1;
    c->found=r2_ci_receipt_tx(c->source,c->revision,&episode);
    return c->found<0 || (c->found==1 && episode<=0)?-1:0;
}
/* For a receipt that already exists, subsequent validation can reuse
 * this exact authenticated snapshot. Missing receipts retain the old
 * independent admission and fresh post-admission check. */
static inline int r2_ci_prepared_concept_receipt_scoped_read(sqlite3 *knowledge,void *context,
    const R2CIPreparedKnowledgeReadCut *cut)
{
    R2CIPreparedConceptReceipt *c=context;
    int rc=r2_ci_prepared_concept_receipt_read(knowledge,c);
    return !rc && c->found?c->after_receipt(knowledge,c->after_context,cut):rc;
}
static inline R2CIPreparedConceptStatus r2_ci_prepared_concept_feedback_using(R2CIPreparedConnections *p,
    const R2CIRevision *revision,R2CIPreparedKnowledgeScopedRead after_receipt,void *context)
{
    R2CIPreparedConceptReceipt c={.source=p->episodic,.manifest=&p->manifest,.revision=revision,
        .after_receipt=after_receipt,.after_context=context};
    int n=after_receipt?
        r2_ci_prepared_read_current_scoped(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
            r2_ci_prepared_concept_receipt_scoped_read,&c):
        r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
            r2_ci_prepared_concept_receipt_read,&c);
    if(n<0) return n==-2?R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED:R2_CI_PREPARED_CONCEPT_ERROR;
    if(n && !c.found) return R2_CI_PREPARED_CONCEPT_RETRY;
    if(c.found) return R2_CI_PREPARED_CONCEPT_PROGRESS;
    int64_t job=0;
    R2CIPreparedAckResult ack=r2_ci_prepared_turn_enqueue(p,revision,&job);
    if(ack==R2_CI_PREPARED_ACK_COMMITTED && job>0) return R2_CI_PREPARED_CONCEPT_PROGRESS;
    return ack==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || ack==R2_CI_PREPARED_ACK_CLEANUP_FAILED?
        R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED:R2_CI_PREPARED_CONCEPT_ERROR;
}
static inline R2CIPreparedConceptStatus r2_ci_prepared_concept_feedback(R2CIPreparedConnections *p,const R2CIRevision *revision)
{return r2_ci_prepared_concept_feedback_using(p,revision,NULL,NULL);}

static inline R2CIPreparedConceptStatus r2_ci_prepared_concept_evidence_status(R2CIPreparedEvidenceStatus s)
{
    switch(s) {
    case R2_CI_PREPARED_EVIDENCE_RECORDED:return R2_CI_PREPARED_CONCEPT_PROGRESS;
    case R2_CI_PREPARED_EVIDENCE_RETRY:return R2_CI_PREPARED_CONCEPT_RETRY;
    case R2_CI_PREPARED_EVIDENCE_PENDING:return R2_CI_PREPARED_CONCEPT_PENDING;
    case R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED:return R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED;
    default:return R2_CI_PREPARED_CONCEPT_ERROR;
    }
}
/* One native key per visit. Unknown and missing evidence retain their
 * original distinct resolution; neither is an infrastructure failure.
 * No payload survives a sweep visit. Optional historical turn feedback
 * uses the authoritative episode receipt before independent admission. */
static inline R2CIPreparedConceptStatus r2_ci_prepared_concept_step_using(R2CIPreparedConnections *p,
    R2CIConceptRefresh *r,R2CISourceReader read,void *context,int feedback,int (*yield)(void *),void *yield_context,
    R2CIPreparedKnowledgeScopedRead after_receipt,void *after_context)
{
    if(!read || !r2_ci_prepared_concept_bound(p,r) || (feedback!=0 && feedback!=1)) return R2_CI_PREPARED_CONCEPT_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_CONCEPT_YIELDED;
    if(r->next==r->sources.count) return R2_CI_PREPARED_CONCEPT_COMPLETE;
    const R2EvidenceKey *key=&r->sources.sources[r->next].key;
    R2CIPreparedEvidence v={0};R2EvidenceScopedPage page={0};
    R2CIPreparedConceptStatus s=r2_ci_prepared_concept_evidence_status(
        r2_ci_prepared_evidence_observe_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,key,read,context,0,&v,&page));
    int complete=feedback && s==R2_CI_PREPARED_CONCEPT_PROGRESS && key->owner==R2_EVIDENCE_LIFE_LOG &&
        v.has_revision && v.resolution==R2_CI_RESOLVED && page.page.count==1 && r2_ci_turn_valid(page.page.records);
    r2_evidence_scoped_release(&page);
    if(s!=R2_CI_PREPARED_CONCEPT_PROGRESS) return s;
    if(complete) {
        s=r2_ci_prepared_concept_feedback_using(p,&v.revision,after_receipt,after_context);
        if(s!=R2_CI_PREPARED_CONCEPT_PROGRESS) return s;
    }
    R2CIConceptObservation observed={.owner=v.owner,.receipt=v.revision,.status=v.resolution,.exact_observation=v.has_revision};
    r->observations[r->next++]=observed;
    return r->next==r->sources.count?R2_CI_PREPARED_CONCEPT_COMPLETE:R2_CI_PREPARED_CONCEPT_PROGRESS;
}
static inline R2CIPreparedConceptStatus r2_ci_prepared_concept_step(R2CIPreparedConnections *p,
    R2CIConceptRefresh *r,R2CISourceReader read,void *context,int feedback,int (*yield)(void *),void *yield_context)
{return r2_ci_prepared_concept_step_using(p,r,read,context,feedback,yield,yield_context,NULL,NULL);}

/* Native reread and exact revision comparison shared by both checked
 * payload entry points. This internal observation does not authenticate
 * the selection or review by itself; callers keep the page private until
 * their final current-cut check succeeds. */
static inline R2CIPreparedConceptStatus r2_ci_prepared_concept_payload_observe(R2CIPreparedConnections *p,
    const R2CIConceptRefresh *r,size_t position,R2CISourceReader read,void *context,R2EvidenceScopedPage *out)
{
    if(!out) return R2_CI_PREPARED_CONCEPT_ERROR;
    *out=(R2EvidenceScopedPage){0};
    if(!read || !r2_ci_prepared_concept_bound(p,r) || position>=r->sources.count)
        return R2_CI_PREPARED_CONCEPT_ERROR;
    const R2CIConceptObservation *old=&r->observations[position];
    if(!old->exact_observation || old->status!=R2_CI_RESOLVED) return R2_CI_PREPARED_CONCEPT_UNAVAILABLE;
    R2CIPreparedEvidence observed={0};R2EvidenceScopedPage page={0};
    R2CIPreparedConceptStatus s=r2_ci_prepared_concept_evidence_status(r2_ci_prepared_evidence_observe_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,&r->sources.sources[position].key,read,context,0,&observed,&page));
    if(s!=R2_CI_PREPARED_CONCEPT_PROGRESS) goto done;
    if(observed.resolution!=R2_CI_RESOLVED || !observed.has_revision) {s=R2_CI_PREPARED_CONCEPT_UNAVAILABLE;goto done;}
    if(!r2_ci_revision_matches(&old->receipt,&observed.revision)) {s=R2_CI_PREPARED_CONCEPT_RETRY;goto done;}
    *out=page;page=(R2EvidenceScopedPage){0};s=R2_CI_PREPARED_CONCEPT_COMPLETE;
done:
    r2_evidence_scoped_release(&page);return s;
}
/* Resolve only an exact selected source, between two current-cut
 * inventory checks. A changed revision or review releases the page
 * instead of supplying old text to an inference consumer. */
static inline R2CIPreparedConceptStatus r2_ci_prepared_concept_payload(R2CIPreparedConnections *p,
    const R2CIConceptRefresh *r,const R2CIConceptReview *review,size_t position,
    R2CISourceReader read,void *context,R2EvidenceScopedPage *out)
{
    if(!out) return R2_CI_PREPARED_CONCEPT_ERROR;
    *out=(R2EvidenceScopedPage){0};
    if(!review || !read || !r2_ci_prepared_concept_bound(p,r) || position>=r->sources.count) return R2_CI_PREPARED_CONCEPT_ERROR;
    R2CIConceptReview current={0};
    R2CIPreparedConceptStatus s=r2_ci_prepared_concept_finish(p,r,&current);
    if(s!=R2_CI_PREPARED_CONCEPT_COMPLETE) return s;
    if(!r2_ci_concept_same(review,&current)) return R2_CI_PREPARED_CONCEPT_RETRY;
    R2EvidenceScopedPage page={0};
    s=r2_ci_prepared_concept_payload_observe(p,r,position,read,context,&page);
    if(s!=R2_CI_PREPARED_CONCEPT_COMPLETE) goto done;
    s=r2_ci_prepared_concept_finish(p,r,&current);
    if(s!=R2_CI_PREPARED_CONCEPT_COMPLETE) goto done;
    if(!r2_ci_concept_same(review,&current)) {s=R2_CI_PREPARED_CONCEPT_RETRY;goto done;}
    *out=page;page=(R2EvidenceScopedPage){0};
done:
    r2_evidence_scoped_release(&page);return s;
}
#endif
