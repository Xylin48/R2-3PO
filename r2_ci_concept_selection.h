#ifndef R2_CI_CONCEPT_SELECTION_H
#define R2_CI_CONCEPT_SELECTION_H
#include "r2_ci_concept_comparison_cursor.h"
#include "r2_ci_concept_refresh.h"
#include "r2_ci_extended_assessment.h"

/* One caller-selected continuation from the existing concept page.
 * Disposable preparation state, not a second cognitive thread or a
 * reservation to run inference. The durable thread version fences this
 * selection; a changed checkpoint requires explicit reconsideration. */
typedef struct {
    R2EvidenceGeneration workspace;
    int64_t thread,version;
    R2CIConceptRefresh refresh;
    R2CIConceptReview review;
    R2CIExtendedAttention extended;
    R2CIConceptRefreshResult result;
} R2CIConceptSelection;

static inline R2CIConceptRefreshResult r2_ci_concept_selection_begin(
    const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    int64_t thread,int64_t version,R2CIConceptSelection *out)
{
    if(!out) return R2_CI_CONCEPT_REFRESH_ERROR;
    *out=(R2CIConceptSelection){0};
    if(!binding || thread<=0 || version<=0) return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptContinuation v={0};
    R2CIConceptResult rc=r2_ci_concept_continuation(binding,work,queue,index,thread,&v);
    if(rc==R2_CI_CONCEPT_ABSENT || (rc==R2_CI_CONCEPT_OK && v.candidate_missing))
        return R2_CI_CONCEPT_REFRESH_ABSENT;
    if(rc!=R2_CI_CONCEPT_OK) return R2_CI_CONCEPT_REFRESH_ERROR;
    if(v.thread.version!=version || v.thread.state>=R2_CI_THREAD_COMPLETED)
        return R2_CI_CONCEPT_REFRESH_RETRY;
    int64_t after[R2_CI_HISTORY_FOCUS_MAX]={0};
    if(r2_ci_concept_rotation_traversal_read(work,thread,version,after)) return R2_CI_CONCEPT_REFRESH_ERROR;
    int64_t comparison_after=0;
    if(r2_ci_concept_comparison_cursor_read(work,thread,version,v.saved.candidate,0,&comparison_after))
        return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptRefreshResult result=r2_ci_concept_refresh_begin_attention(index,v.saved.candidate,after,comparison_after,&out->refresh);
    if(result!=R2_CI_CONCEPT_REFRESH_PROGRESS) {*out=(R2CIConceptSelection){0};return result;}
    int extended=r2_ci_extended_attention(work,index,thread,version,&v.current,&out->extended);
    if(extended<0 || (extended==1 && out->extended.next.ref &&
        r2_ci_concept_refresh_extend(&out->refresh,&v.current.inventory,out->extended.progress.after,&out->extended.next))) {
        *out=(R2CIConceptSelection){0};return R2_CI_CONCEPT_REFRESH_ERROR;
    }
    out->workspace=v.thread.store;out->thread=thread;out->version=version;
    out->result=result;return result;
}

static inline R2CIConceptRefreshResult r2_ci_concept_selection_current(
    const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    const R2CIConceptSelection *s)
{
    R2CICoordinator actual={0};R2CIThread t={0};
    if(!binding || !s || s->thread<=0 || s->version<=0 ||
        r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(binding,&actual) ||
        memcmp(binding->workspace.bytes,s->workspace.bytes,16) ||
        memcmp(binding->target.bytes,s->refresh.sources.target.bytes,16) ||
        memcmp(binding->journal.bytes,s->refresh.sources.journal.bytes,16))
        return R2_CI_CONCEPT_REFRESH_ERROR;
    int found=r2_ci_thread_load(work,s->thread,&t);
    if(found<0) return R2_CI_CONCEPT_REFRESH_ERROR;
    if(!found) return R2_CI_CONCEPT_REFRESH_ABSENT;
    if(t.version!=s->version || t.state>=R2_CI_THREAD_COMPLETED)
        return R2_CI_CONCEPT_REFRESH_RETRY;
    if(memcmp(t.store.bytes,s->workspace.bytes,16) || memcmp(t.target.bytes,binding->target.bytes,16))
        return R2_CI_CONCEPT_REFRESH_ERROR;
    return R2_CI_CONCEPT_REFRESH_PROGRESS;
}

/* One refresh unit. A failure or changed checkpoint is reported to the
 * owner; no automatic replacement or resume. Completed data can be used
 * only through selection_payload, which rechecks both versions. */
static inline R2CIConceptRefreshResult r2_ci_concept_selection_step(
    const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    R2CIConceptSelection *s,R2CISourceReader read,void *source)
{
    if(!s || !read || s->result!=R2_CI_CONCEPT_REFRESH_PROGRESS)
        return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptRefreshResult rc=r2_ci_concept_selection_current(binding,work,queue,index,s);
    if(rc==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        rc=r2_ci_concept_refresh_step(index,&s->refresh,read,source);
        if(rc==R2_CI_CONCEPT_REFRESH_COMPLETE) {
            rc=r2_ci_concept_refresh_finish(index,&s->refresh,&s->review);
            if(rc==R2_CI_CONCEPT_REFRESH_COMPLETE) {
                R2CIConceptRefreshResult current=r2_ci_concept_selection_current(binding,work,queue,index,s);
                if(current!=R2_CI_CONCEPT_REFRESH_PROGRESS) rc=current;
            }
        }
    }
    if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE) s->review=(R2CIConceptReview){0};
    s->result=rc;return rc;
}
static inline R2CIConceptRefreshResult r2_ci_concept_selection_payload(
    const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    const R2CIConceptSelection *s,size_t position,R2CISourceReader read,void *source,
    R2EvidenceScopedPage *out)
{
    if(!out) return R2_CI_CONCEPT_REFRESH_ERROR;
    *out=(R2EvidenceScopedPage){0};
    if(!s || s->result!=R2_CI_CONCEPT_REFRESH_COMPLETE) return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptRefreshResult rc=r2_ci_concept_selection_current(binding,work,queue,index,s);
    if(rc!=R2_CI_CONCEPT_REFRESH_PROGRESS) return rc;
    rc=r2_ci_concept_refresh_payload(index,&s->refresh,&s->review,position,read,source,out);
    if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE) return rc;
    rc=r2_ci_concept_selection_current(binding,work,queue,index,s);
    if(rc!=R2_CI_CONCEPT_REFRESH_PROGRESS) {r2_evidence_scoped_release(out);return rc;}
    return R2_CI_CONCEPT_REFRESH_COMPLETE;
}

/* Return a completed reasoning operation to its original durable thread.
 * Caller supplies the updated suspended/waiting checkpoint after reasoning.
 * A changed observed review or thread version requires reconsideration.
 * This does not generate a classification, promote a relation, or assert
 * that the caller's conclusion is true. Existing checkpoint transaction
 * commits the updated continuation and its review receipt together. */
static inline R2CIConceptResult r2_ci_concept_selection_save(
    const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    const R2CIConceptSelection *s,R2CIThread *updated)
{
    if(!s || s->result!=R2_CI_CONCEPT_REFRESH_COMPLETE || !updated ||
        updated->id!=s->thread || updated->version!=s->version)
        return R2_CI_CONCEPT_ERROR;
    R2CIConceptRefreshResult rc=r2_ci_concept_selection_current(binding,work,queue,index,s);
    if(rc!=R2_CI_CONCEPT_REFRESH_PROGRESS)
        return rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
    R2CIConceptReview current={0};
    rc=r2_ci_concept_refresh_finish(index,&s->refresh,&current);
    if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE || !r2_ci_concept_same(&s->review,&current))
        return rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
    return r2_ci_concept_checkpoint_save(binding,work,queue,index,&current,updated);
}
#endif
