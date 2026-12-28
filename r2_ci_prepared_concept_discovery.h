#ifndef R2_CI_PREPARED_CONCEPT_DISCOVERY_H
#define R2_CI_PREPARED_CONCEPT_DISCOVERY_H
#include "r2_ci_prepared_candidate.h"

/* Discovery produces original concept cues, not authorization to resume.
 * A finite round captures the workspace high-water mark within the
 * validated current cut. The original page fault policy belongs to the
 * recurrent owner; a failed item is never returned as a successful page. */
typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    R2CIRecurrentCursor scan;
    size_t limit;
    R2CIConceptPage page;
    R2CIPageFault fault;
    int cleanup;
} R2CIPreparedConceptDiscovery;

static inline int r2_ci_prepared_concept_discovery_read(sqlite3 *index,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    R2CIPreparedConceptDiscovery *c=context;R2CIPreparedConnections *p=c->p;
    if(index!=p->knowledge || !cut || cut->source!=p->episodic || cut->manifest!=&p->manifest ||
        !r2_ci_prepared_knowledge_read_bound(index,cut) ||
        sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIPreparedAuxBinding aux={0};
    R2CICoordinator b=r2_ci_prepared_extended_binding(&p->manifest);
    R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(&p->manifest);
    R2CIConceptPage page={.workspace=b.workspace,.target=b.target,.next_after=c->scan.after};
    int rc=-1;int64_t ids[R2_CI_THREAD_PAGE_MAX+1]={0};size_t n=0;
    if(r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&aux)) goto done;
    if(!c->scan.through && (r2_ci_scalar(p->work,"SELECT coalesce(max(thread),0) FROM main.ci_concept_checkpoint;",&c->scan.through) ||
        c->scan.through<0)) goto done;
    if(r2_ci_concept_page_ids(p->work,c->scan.after,c->scan.through,c->limit,ids,&n)) goto done;
    page.has_more=n>c->limit;page.count=page.has_more?c->limit:n;
    for(size_t i=0;i<page.count;i++) {
        R2CIConceptContinuation v={0};
        int found=r2_ci_concept_continuation_work_tx(&b,p->work,ids[i],&v);
        if(found==1) found=r2_ci_concept_review_owned_tx(index,v.saved.candidate,&v.current,
            r2_ci_prepared_knowledge_read_bound,cut,&tokens);
        else found=-1;
        if(found<0 || v.thread.state>=R2_CI_THREAD_COMPLETED) {
            c->fault=(R2CIPageFault){.id=ids[i],.before=i};rc=1;goto done;
        }
        r2_ci_concept_continuation_observed(&v,found);
        page.items[i]=(R2CIConceptCue){.thread=v.thread.id,.version=v.thread.version,
            .candidate=v.saved.candidate,.reviewed_version=v.saved.version,.stage=v.thread.stage,.state=v.thread.state,
            .checkpoint_changed=v.checkpoint_changed,.review_changed=v.review_changed,
            .candidate_missing=v.candidate_missing,.review=v.current.review};
        page.next_after=ids[i];
    }
    if(!r2_ci_recurrent_page_valid(&b,&page.workspace,&page.target,c->scan,page.next_after,page.count,c->limit,page.has_more)) goto done;
    c->page=page;rc=0;
done:
    if(r2_ci_prepared_rollback_owned(p->work)) {p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};c->cleanup=1;return -1;}
    return rc;
}

/* Return the captured round on success or a validated record fault.
 * All other errors and foreground yields leave the caller's position
 * unchanged. No page, source text, or partial prefix escapes a failure. */
static inline R2CIPreparedCandidateStatus r2_ci_prepared_concept_discovery(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIRecurrentCursor *scan,size_t limit,R2CIYield yield,void *yield_ctx,
    R2CIConceptPage *out,R2CIPageFault *fault)
{
    if(!out || !fault) return R2_CI_PREPARED_CANDIDATE_ERROR;
    *out=(R2CIConceptPage){0};*fault=(R2CIPageFault){0};
    if(!quota || !scan || !r2_ci_recurrent_cursor_valid(*scan) || !limit || limit>R2_CI_THREAD_PAGE_MAX ||
        !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_CANDIDATE_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_CANDIDATE_YIELDED;
    /* Authenticate discovery against the same guarded snapshots that
     * supply its continuation. Pending cuts expose no page or cursor. */
    R2CIPreparedConceptDiscovery c={.p=p,.quota=quota,.scan=*scan,.limit=limit};
    int rc=r2_ci_prepared_read_classified(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_concept_discovery_read,&c);
    if(rc==-2 || c.cleanup) return R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED;
    if(rc==R2_CI_PREPARED_READ_PENDING) return R2_CI_PREPARED_CANDIDATE_PENDING;
    if(rc<0) return R2_CI_PREPARED_CANDIDATE_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_CANDIDATE_YIELDED;
    *scan=c.scan;
    if(rc==1) {*fault=c.fault;return R2_CI_PREPARED_CANDIDATE_RETRY;}
    *out=c.page;
    return c.page.count?R2_CI_PREPARED_CANDIDATE_SELECTED:R2_CI_PREPARED_CANDIDATE_IDLE;
}
#endif
