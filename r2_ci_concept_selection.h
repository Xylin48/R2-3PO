#ifndef R2_CI_CONCEPT_SELECTION_H
#define R2_CI_CONCEPT_SELECTION_H
#include "r2_ci_concept_comparison_cursor.h"
#include "r2_ci_concept_refresh.h"
#include "r2_ci_extended_assessment.h"
#include "r2_ci_extended_rank_verify.h"

/* One caller-selected continuation from the existing concept page.
 * Disposable preparation state, not a second cognitive thread or a
 * reservation to run inference. Exact thread and saved review receipts
 * fence this selection; changed checkpoints require explicit reconsideration. */
typedef struct {
    R2EvidenceGeneration workspace;
    int64_t thread,version;
    R2CIConceptSelectionBase base;
    R2CIConceptRefresh refresh;
    R2CIConceptReview review;
    R2CIExtendedAttention extended;
    R2CIExtendedGapCursor gap_cursor,root_cursor[2];
    R2CIConceptRefreshResult result;
    unsigned preparation_units;
} R2CIConceptSelection;

/* A selected refresh already owns a bounded source list. It can use the
 * cooperative slice while idle, with the regular lane rotation intact. */
static inline int r2_ci_concept_source_pending(const R2CIConceptSelection *selection)
{
    return selection->thread && selection->result == R2_CI_CONCEPT_REFRESH_PROGRESS;
}

/* Successful audit and manifest steps keep the same checkpoint. Allow
 * one bounded run of preparation visits before rotating to other work.
 * Each caller still runs ordinary maintenance between these visits. */
static inline int r2_ci_concept_preparation_rotate(R2CIConceptSelection *selection)
{
    return ++selection->preparation_units >= R2_CI_TICK_MAX;
}

/* The legacy work snapshot is independent of the index snapshot. Pin
 * both persisted halves in that snapshot, including same-version forks. */
static inline R2CIConceptRefreshResult r2_ci_concept_selection_work_current_tx(
    const R2CICoordinator *binding,sqlite3 *work,const R2CIConceptSelection *s)
{
    R2CIConceptContinuation v={0};
    int n=r2_ci_concept_continuation_work_tx(binding,work,s->thread,&v);
    if(n<0) return R2_CI_CONCEPT_REFRESH_ERROR;
    if(!n) return R2_CI_CONCEPT_REFRESH_ABSENT;
    return v.thread.version==s->version && v.thread.state<R2_CI_THREAD_COMPLETED &&
        r2_ci_concept_selection_base_same(&s->base,&v.thread,&v.saved)?
        R2_CI_CONCEPT_REFRESH_PROGRESS:R2_CI_CONCEPT_REFRESH_RETRY;
}

static inline R2CIConceptRefreshResult r2_ci_concept_selection_work_current(
    const R2CICoordinator *binding,sqlite3 *work,const R2CIConceptSelection *s)
{
    if(!work || !sqlite3_get_autocommit(work) || sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK)
        return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptRefreshResult rc=r2_ci_concept_selection_work_current_tx(binding,work,s);
    return r2_ci_finish(work,rc!=R2_CI_CONCEPT_REFRESH_ERROR)?R2_CI_CONCEPT_REFRESH_ERROR:rc;
}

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
    /* The index review ran after the initial workspace snapshot. Read both
       cursor families against the same revalidated workspace checkpoint. */
    if(sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptContinuation pinned={0};
    int found=r2_ci_concept_continuation_work_tx(binding,work,thread,&pinned);
    int same=found==1 && r2_ci_thread_equal(&pinned.thread,&v.thread) &&
        r2_ci_concept_checkpoint_same(&pinned.saved,&v.saved);
    int64_t after[R2_CI_HISTORY_FOCUS_MAX]={0},comparison_after=0;
    int ok=found>=0 && (!same ||
        (!r2_ci_concept_rotation_traversal_read_tx(work,thread,version,after) &&
         !r2_ci_concept_comparison_cursor_read_tx(work,thread,version,v.saved.candidate,0,&comparison_after)));
    if(r2_ci_finish(work,ok)) return R2_CI_CONCEPT_REFRESH_ERROR;
    if(!found) return R2_CI_CONCEPT_REFRESH_ABSENT;
    if(!same) return R2_CI_CONCEPT_REFRESH_RETRY;
    R2CIConceptRefreshResult result=r2_ci_concept_refresh_begin_attention(index,v.saved.candidate,after,comparison_after,&out->refresh);
    if(result!=R2_CI_CONCEPT_REFRESH_PROGRESS) {*out=(R2CIConceptSelection){0};return result;}
    /* Pin the shared workspace mutation epoch across the independent
       catalog/ledger snapshots, even for an empty disposition prefix. */
    int64_t tracked=0,epoch=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' "
        "AND name='ci_extended_audit_epoch';",&tracked) ||
        (tracked && r2_ci_audit_epoch(work,thread,&epoch))) {
        *out=(R2CIConceptSelection){0};return R2_CI_CONCEPT_REFRESH_ERROR;
    }
    /* Aggregate attribution is independent of canonical membership.
       Publish the validated workspace snapshot once before a bounded
       membership visit may return RETRY. Ordinary attention readers
       retain their original read-only contract. */
    int extended=r2_ci_extended_attention_mode(work,index,thread,version,&v.current,1,&out->extended);
    if(extended==R2_CI_EXT_PROGRESS_PENDING) {
        *out=(R2CIConceptSelection){0};return R2_CI_CONCEPT_REFRESH_RETRY;
    }
    if(extended==1) {
        int verified=r2_ci_extended_gap_verify_step(work,index,&out->extended.progress,
            &v.current.inventory,&out->gap_cursor);
        if(verified!=1) {
            *out=(R2CIConceptSelection){0};
            return verified<0?R2_CI_CONCEPT_REFRESH_ERROR:R2_CI_CONCEPT_REFRESH_RETRY;
        }
    }
    if(extended==1) for(int lane=R2_CI_ROOT_DEFERRED;lane<=R2_CI_ROOT_ASSESSED;lane++) {
        int verified=r2_ci_extended_root_verify_step(work,index,&out->extended.progress,
            &v.current.inventory,lane,&out->root_cursor[lane-1]);
        if(verified!=1) {
            *out=(R2CIConceptSelection){0};
            return verified<0?R2_CI_CONCEPT_REFRESH_ERROR:R2_CI_CONCEPT_REFRESH_RETRY;
        }
    }
    if(extended==1) {
        int rank=r2_ci_extended_rank_verify_step(work,index,&out->extended.progress,&v.current.inventory);
        if(rank!=1) {
            *out=(R2CIConceptSelection){0};
            return rank<0?R2_CI_CONCEPT_REFRESH_ERROR:R2_CI_CONCEPT_REFRESH_RETRY;
        }
    }
    if(extended==1) {
        int64_t current_epoch=0;
        if(!tracked || r2_ci_audit_epoch(work,thread,&current_epoch)) {
            *out=(R2CIConceptSelection){0};return R2_CI_CONCEPT_REFRESH_ERROR;
        }
        if(current_epoch!=epoch) {
            *out=(R2CIConceptSelection){0};return R2_CI_CONCEPT_REFRESH_RETRY;
        }
    }
    if(extended<0 || (extended==1 && out->extended.next.ref &&
        r2_ci_concept_refresh_extend(&out->refresh,&v.current.inventory,out->extended.progress.traversed_after,&out->extended.next))) {
        *out=(R2CIConceptSelection){0};return R2_CI_CONCEPT_REFRESH_ERROR;
    }
    out->workspace=v.thread.store;out->thread=thread;out->version=version;
    out->base=r2_ci_concept_selection_base(&v.thread,&v.saved);
    result=r2_ci_concept_selection_work_current(binding,work,out);
    if(result!=R2_CI_CONCEPT_REFRESH_PROGRESS) {*out=(R2CIConceptSelection){0};return result;}
    out->result=result;return result;
}

static inline R2CIConceptRefreshResult r2_ci_concept_selection_current(
    const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    const R2CIConceptSelection *s)
{
    R2CICoordinator actual={0};
    if(!binding || !s || s->thread<=0 || s->version<=0 ||
        r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(binding,&actual) ||
        memcmp(binding->workspace.bytes,s->workspace.bytes,16) ||
        memcmp(binding->target.bytes,s->refresh.sources.target.bytes,16) ||
        memcmp(binding->journal.bytes,s->refresh.sources.journal.bytes,16))
        return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptRefreshResult current=r2_ci_concept_selection_work_current(binding,work,s);
    if(current!=R2_CI_CONCEPT_REFRESH_PROGRESS) return current;
    if(s->extended.progress.session.start) {
        unsigned char scope[32];
        int fresh=r2_ci_extended_gap_work_current(work,s->thread,&s->gap_cursor);
        if(fresh<0 || r2_ci_extended_gap_scope(work,index,&s->extended.progress,scope))
            return R2_CI_CONCEPT_REFRESH_ERROR;
        if(!fresh || memcmp(scope,s->gap_cursor.scope,32)) return R2_CI_CONCEPT_REFRESH_RETRY;
    }
    if(s->extended.progress.session.start) for(int lane=R2_CI_ROOT_DEFERRED;lane<=R2_CI_ROOT_ASSESSED;lane++) {
        unsigned char scope[32];
        const R2CIExtendedGapCursor *c=&s->root_cursor[lane-1];
        int fresh=r2_ci_extended_root_work_current(work,s->thread,lane,c,0);
        if(fresh<0 || (c->observed && r2_ci_extended_root_scope(work,index,&s->extended.progress,lane,scope)))
            return R2_CI_CONCEPT_REFRESH_ERROR;
        if(!fresh || (c->observed && memcmp(scope,c->scope,32))) return R2_CI_CONCEPT_REFRESH_RETRY;
    }
    return R2_CI_CONCEPT_REFRESH_PROGRESS;
}

/* One refresh unit. A failure or changed checkpoint is reported to the
 * owner; no automatic replacement or resume. Completed data can be used
 * only through selection_payload, which rechecks both versions. */
static inline R2CIConceptRefreshResult r2_ci_concept_selection_step_mode(
    const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    R2CIConceptSelection *s,R2CISourceReader read,void *source,int queue_feedback)
{
    if(!s || !read || s->result!=R2_CI_CONCEPT_REFRESH_PROGRESS)
        return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptRefreshResult rc=r2_ci_concept_selection_current(binding,work,queue,index,s);
    if(rc==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        rc=r2_ci_concept_refresh_step_mode(index,&s->refresh,
            queue_feedback?queue:NULL,queue_feedback?&binding->queue:NULL,read,source);
        if(rc==R2_CI_CONCEPT_REFRESH_PROGRESS) {
            R2CIConceptRefreshResult current=r2_ci_concept_selection_current(binding,work,queue,index,s);
            if(current!=R2_CI_CONCEPT_REFRESH_PROGRESS) rc=current;
        }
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
/* Original explicit-selection contract remains registry-only. The live
 * recurrent owner explicitly enables feedback through the existing queue. */
static inline R2CIConceptRefreshResult r2_ci_concept_selection_step(
    const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    R2CIConceptSelection *s,R2CISourceReader read,void *source)
{
    return r2_ci_concept_selection_step_mode(binding,work,queue,index,s,read,source,0);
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

typedef enum {
    R2_CI_EXT_GAP_MISSING=1,R2_CI_EXT_GAP_GENERATION,R2_CI_EXT_GAP_UNENROLLED,
    R2_CI_EXT_GAP_INVALID,R2_CI_EXT_GAP_UNAVAILABLE,R2_CI_EXT_GAP_NO_TEXT,
    R2_CI_EXT_GAP_OVERSIZE,R2_CI_EXT_GAP_INVALID_TEXT
} R2CIExtendedGapReason;

static inline R2CIExtendedGapReason r2_ci_extended_resolution_gap(R2CIResolution status)
{
    switch(status) {
    case R2_CI_MISSING: return R2_CI_EXT_GAP_MISSING;
    case R2_CI_GENERATION_CHANGED: return R2_CI_EXT_GAP_GENERATION;
    case R2_CI_UNENROLLED: return R2_CI_EXT_GAP_UNENROLLED;
    case R2_CI_INVALID: return R2_CI_EXT_GAP_INVALID;
    case R2_CI_UNAVAILABLE: return R2_CI_EXT_GAP_UNAVAILABLE;
    default: return 0;
    }
}

static inline int r2_ci_concept_gap_insert_tx(sqlite3 *work,const R2CIConceptSelection *s,
    const R2CIExtendedProgress *p,const R2CIConceptObservation *observed,int64_t fence,
    R2CIExtendedGapReason reason)
{
    /* Aggregate traversal checks cannot detect a change to the
       new row's identity or observation. Read the exact row back after
       the insert and its triggers, using the same expected values. */
    const char *statements[]={
        "INSERT INTO main.ci_extended_gap(thread,fence,review,ref,ordinal,version,generation,native_id,"
        "reason,owner_observation,owner_generation,observation,revision,digest) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14);",
        "SELECT 1 FROM main.ci_extended_gap WHERE thread=?1 AND fence=?2 AND review=?3 AND ref=?4 "
        "AND ordinal=?5 AND version=?6 AND generation=?7 AND native_id=?8 AND reason=?9 "
        "AND owner_observation=?10 AND owner_generation=?11 "
        "AND observation IS ?12 AND revision IS ?13 AND digest IS ?14;"
    };
    const R2EvidenceKey *key=&s->extended.next.key;
    const int64_t head[]={s->thread,fence};
    const int64_t root[]={s->extended.next.ref,p->gaps+1,s->version};
    const int64_t observation[]={key->id,reason,observed->owner.observation};
    for(size_t step=0;step<sizeof(statements)/sizeof(statements[0]);step++) {
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(work,statements[step],-1,&st,NULL);
        for(int i=0;rc==SQLITE_OK && i<2;i++) rc=sqlite3_bind_int64(st,i+1,head[i]);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,p->session.review,32,SQLITE_TRANSIENT);
        for(int i=0;rc==SQLITE_OK && i<3;i++) rc=sqlite3_bind_int64(st,i+4,root[i]);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,key->generation.bytes,16,SQLITE_TRANSIENT);
        for(int i=0;rc==SQLITE_OK && i<3;i++) rc=sqlite3_bind_int64(st,i+8,observation[i]);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,11,observed->owner.last_generation.bytes,16,SQLITE_TRANSIENT);
        if(observed->exact_observation) {
            const R2CIRevision *r=&observed->receipt;
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,12,r->observation);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,13,r->revision);
            if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,14,r->digest,32,SQLITE_TRANSIENT);
        }
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        int ok=step?rc==SQLITE_ROW && sqlite3_step(st)==SQLITE_DONE:
            rc==SQLITE_DONE && sqlite3_changes(work)==1;
        if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    }
    return 0;
}

/* An observed gap advances traversal without creating a reasoning receipt
 * or updating the thread note/version. The caller owns the derived stores. */
static inline int r2_ci_concept_selection_record_gap(
    const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    const R2CIConceptSelection *s,size_t position,R2CIExtendedGapReason reason)
{
    if(!s || s->result!=R2_CI_CONCEPT_REFRESH_COMPLETE || position>=s->refresh.sources.count ||
        !s->extended.next.ref || reason<R2_CI_EXT_GAP_MISSING || reason>R2_CI_EXT_GAP_INVALID_TEXT ||
        !r2_evidence_key_equal(&s->extended.next.key,&s->refresh.sources.sources[position].key))
        return -1;
    const R2CIConceptObservation *observed=&s->refresh.observations[position];
    if(reason<R2_CI_EXT_GAP_NO_TEXT) {
        if(reason!=r2_ci_extended_resolution_gap(observed->status)) return -1;
    } else if(!observed->exact_observation || observed->status!=R2_CI_RESOLVED) return -1;
    R2CIConceptReview current={0};
    if(r2_ci_concept_selection_current(binding,work,queue,index,s)!=R2_CI_CONCEPT_REFRESH_PROGRESS ||
        r2_ci_concept_refresh_finish(index,&s->refresh,&current)!=R2_CI_CONCEPT_REFRESH_COMPLETE ||
        !r2_ci_concept_same(&s->review,&current) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIExtendedProgress p={0};
    int64_t epoch=0;
    int ok=!r2_ci_audit_epoch(work,s->thread,&epoch) &&
        r2_ci_extended_gap_work_current(work,s->thread,&s->gap_cursor)==1 &&
        r2_ci_extended_root_work_current(work,s->thread,R2_CI_ROOT_DEFERRED,&s->root_cursor[0],0)==1 &&
        r2_ci_extended_root_work_current(work,s->thread,R2_CI_ROOT_ASSESSED,&s->root_cursor[1],0)==1 &&
        r2_ci_concept_selection_work_current_tx(binding,work,s)==R2_CI_CONCEPT_REFRESH_PROGRESS &&
        r2_ci_extended_progress_tx(work,s->thread,s->version,&current,&p)==1 &&
        r2_ci_extended_progress_same(&p,&s->extended.progress) &&
        s->extended.next.ref>p.traversed_after && p.gaps<p.session.total-p.done-p.deferred;
    int64_t fence=p.gap_fence;
    if(ok && !p.gaps) ok=!r2_ci_extended_pass_fence_tx(work,&p,s->version,&fence);
    if(ok) ok=!r2_ci_concept_gap_insert_tx(work,s,&p,observed,fence,reason);
    if(ok) ok=!r2_ci_extended_gap_advance_tx(work,s->version,&current,&p,
        &s->extended.next,fence,epoch);
    if(ok) ok=r2_ci_concept_selection_work_current_tx(binding,work,s)==R2_CI_CONCEPT_REFRESH_PROGRESS;
    return r2_ci_finish(work,ok)?-1:0;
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
    return r2_ci_concept_checkpoint_save_using(binding,work,queue,index,&current,&s->base,updated,NULL,NULL);
}
#endif
