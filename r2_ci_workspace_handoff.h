#ifndef R2_CI_WORKSPACE_HANDOFF_H
#define R2_CI_WORKSPACE_HANDOFF_H

#include "r2_ci_workspace.h"
#include "r2_ci_consolidation.h"

/* Enumerate one bounded queue-state snapshot; no claim or implied retry.
 * Cursor and high-water ID are explicit, and recovery is not a scheduler. */
typedef struct {
    R2CIJob jobs[R2_EVIDENCE_MAX_PAGE];
    size_t count;
    int64_t next_after;
    int has_more;
} R2CIJobPage;

static inline int r2_ci_job_page_using(sqlite3 *db,R2CIJobState state,int64_t after,int64_t through,
    size_t limit,R2CIQueueIdentityReader identity,const void *expected,R2CIJobPage *out)
{
    if (!out) return -1;
    *out=(R2CIJobPage){0};
    if (!db || !identity || state<R2_CI_JOB_PENDING || state>R2_CI_JOB_ACKED || after<0 || through<after ||
        !limit || limit>R2_EVIDENCE_MAX_PAGE || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2EvidenceGeneration queue={0},target={0};
    int ok=identity(db,expected,&queue,&target)==0;
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,"SELECT id FROM main.ci_job WHERE state=?1 AND id>?2 AND id<=?3 ORDER BY id LIMIT ?4;",-1,&st,NULL):SQLITE_ERROR;
    if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,state);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,after);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,through);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,4,(int)limit+1);
    R2CIJobPage page={.next_after=after};
    if (rc==SQLITE_OK) while ((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t id=sqlite3_column_int64(st,0);
        if (sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=page.next_after || id>through) {rc=SQLITE_ERROR;break;}
        if (page.count==limit) {page.has_more=1;rc=SQLITE_DONE;break;}
        R2CIJob *j=&page.jobs[page.count];
        if (r2_ci_job_read_using_tx(db,id,identity,expected,j)!=1 || j->state!=state || memcmp(j->queue.bytes,queue.bytes,16) || memcmp(j->target.bytes,target.bytes,16)) {rc=SQLITE_ERROR;break;}
        page.count++;page.next_after=id;
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if (r2_ci_finish(db,ok)) return -1;
    *out=page;return 0;
}

static inline int r2_ci_job_page(sqlite3 *db,R2CIJobState state,int64_t after,int64_t through,
    size_t limit,R2CIJobPage *out)
{
    return r2_ci_job_page_using(db,state,after,through,limit,r2_ci_queue_legacy_identity,NULL,out);
}

static inline const R2CIActivation *r2_ci_workspace_find(const R2CIWorkspace *w,int64_t id)
{
    if (!r2_ci_workspace_valid(w) || id<=0) return NULL;
    for (size_t i=0;i<w->count;i++) if (w->items[i].id==id) return &w->items[i];
    return NULL;
}

/* Capture the bound pair before the source callback. These are separate
 * store snapshots, not a cross-store transaction. The actual queue write
 * must use the captured pair in r2_ci_job_enqueue_bound. */
static inline int r2_ci_handoff_binding(sqlite3 *queue,sqlite3 *index,
    R2EvidenceGeneration *out_queue,R2EvidenceGeneration *out_target)
{
    if(!out_queue || !out_target || out_queue==out_target) return 0;
    *out_queue=(R2EvidenceGeneration){0};*out_target=(R2EvidenceGeneration){0};
    R2EvidenceGeneration q={0},target={0},actual={0};
    if(!queue || !index || queue==index || !sqlite3_get_autocommit(queue) ||
        !sqlite3_get_autocommit(index) || r2_ci_queue_token(queue,&q,&target) ||
        r2_ci_consolidation_token(index,&actual) || memcmp(target.bytes,actual.bytes,16)) return 0;
    *out_queue=q;*out_target=target;return 1;
}
static inline int r2_ci_handoff_target(sqlite3 *queue,sqlite3 *index)
{
    R2EvidenceGeneration q={0},target={0};
    return r2_ci_handoff_binding(queue,index,&q,&target);
}
static inline int r2_ci_handoff_index_matches(sqlite3 *index,const R2EvidenceGeneration *target)
{
    R2EvidenceGeneration actual={0};
    return index && r2_evidence_generation_valid(target) && sqlite3_get_autocommit(index) &&
        !r2_ci_consolidation_token(index,&actual) && !memcmp(actual.bytes,target->bytes,16);
}

typedef enum {R2_CI_HANDOFF_ERROR=-1,R2_CI_HANDOFF_OK=0,R2_CI_HANDOFF_STALE,
    R2_CI_HANDOFF_UNAVAILABLE,R2_CI_HANDOFF_INCOMPLETE,R2_CI_HANDOFF_RETRY} R2CIHandoffResult;

/* Refresh the activation's observed revision and verify that it is a
 * complete recorded conversation. This does not reactivate, retire or
 * otherwise change workspace state. Only source-backed references qualify. */
static inline R2CIHandoffResult r2_ci_handoff_refresh_using(sqlite3 *index,const R2EvidenceGeneration *target,
    const R2CIActivation *a,R2CISourceReader read,void *context,R2CIIndexBinding layout,
    const void *expected,R2CIRevision *out)
{
    if (!out) return R2_CI_HANDOFF_ERROR;
    *out=(R2CIRevision){0};
    if (!a || a->receipt.key.owner!=R2_EVIDENCE_LIFE_LOG || !read || (layout && target)) return R2_CI_HANDOFF_ERROR;
    R2CIRevision now={0};R2EvidenceScopedPage p={0};
    int rc=r2_ci_revision_refresh_using(index,&a->receipt.key,read,context,layout,expected,
        target?r2_ci_target_bound:NULL,target,&now,&p);
    if (rc) return rc==1?R2_CI_HANDOFF_RETRY:R2_CI_HANDOFF_ERROR;
    int valid=r2_ci_revision_matches(&a->receipt,&now) && now.observation>=a->receipt.observation &&
        p.page.count==1 && r2_ci_turn_valid(p.page.records);
    r2_evidence_scoped_release(&p);
    if (!valid) return now.status==R2_CI_RESOLVED || now.status==R2_CI_MISSING || now.status==R2_CI_GENERATION_CHANGED
        ?R2_CI_HANDOFF_STALE:R2_CI_HANDOFF_UNAVAILABLE;
    *out=now;return R2_CI_HANDOFF_OK;
}

static inline R2CIHandoffResult r2_ci_handoff_refresh_bound(sqlite3 *index,const R2EvidenceGeneration *target,
    const R2CIActivation *a,R2CISourceReader read,void *context,R2CIRevision *out)
{
    return r2_ci_handoff_refresh_using(index,target,a,read,context,NULL,NULL,out);
}

static inline R2CIHandoffResult r2_ci_handoff_refresh(sqlite3 *index,const R2CIActivation *a,
    R2CISourceReader read,void *context,R2CIRevision *out)
{
    return r2_ci_handoff_refresh_bound(index,NULL,a,read,context,out);
}

/* Explicitly submit one verified activation to the intermediate queue.
 * Suspension does not invalidate source-backed evidence. A duplicate
 * submission reuses the operation identity; no activation is consumed. */
static inline R2CIHandoffResult r2_ci_workspace_submit_turn(const R2CIWorkspace *w,int64_t activation,
    sqlite3 *queue,sqlite3 *index,R2CISourceReader read,void *context,int64_t *job)
{
    if (!job) return R2_CI_HANDOFF_ERROR;
    *job=0;
    R2EvidenceGeneration q={0},target={0};
    if (!r2_ci_handoff_binding(queue,index,&q,&target)) return R2_CI_HANDOFF_ERROR;
    const R2CIActivation *a=r2_ci_workspace_find(w,activation);
    R2CIRevision current={0};
    R2CIHandoffResult rc=r2_ci_handoff_refresh_bound(index,&target,a,read,context,&current);
    if (rc!=R2_CI_HANDOFF_OK) return rc;
    return r2_ci_handoff_index_matches(index,&target) &&
        r2_ci_job_enqueue_bound(queue,&q,&target,&current,job)==0?R2_CI_HANDOFF_OK:R2_CI_HANDOFF_ERROR;
}

/* Explicit retirement after acknowledged durable binding. The caller must
 * decide that the reference is no longer needed by its current operation.
 * A checkpoint is written before changing the live RAM workspace. The
 * original source, job, episode and receipt remain untouched. This is not
 * retirement of raw thoughts or proof of general cognitive consolidation. */
static inline R2CIHandoffResult r2_ci_workspace_retire_bound_turn(R2CIWorkspace *w,int64_t activation,
    sqlite3 *checkpoint,sqlite3 *queue,sqlite3 *index,int64_t job_id,R2CISourceReader read,void *context)
{
    R2EvidenceGeneration q={0},target={0};
    if (!r2_ci_handoff_binding(queue,index,&q,&target)) return R2_CI_HANDOFF_ERROR;
    const R2CIActivation *a=r2_ci_workspace_find(w,activation);
    if (!a) return R2_CI_HANDOFF_ERROR;
    R2CIJob j={0};int found=r2_ci_job_read(queue,job_id,&j);
    if (found<0) return R2_CI_HANDOFF_ERROR;
    if (!found || j.state!=R2_CI_JOB_ACKED) return R2_CI_HANDOFF_INCOMPLETE;
    if (memcmp(j.queue.bytes,q.bytes,16) || memcmp(j.target.bytes,target.bytes,16)) return R2_CI_HANDOFF_ERROR;
    if (!r2_ci_revision_matches(&a->receipt,&j.input)) return R2_CI_HANDOFF_STALE;
    int64_t episode=0;
    found=r2_ci_receipt_read_bound(index,&target,&j.input,&episode);
    if (found<0) return R2_CI_HANDOFF_ERROR;
    if (!found || j.episode!=episode) return R2_CI_HANDOFF_INCOMPLETE;
    R2CIRevision current={0};
    R2CIHandoffResult rc=r2_ci_handoff_refresh_bound(index,&target,a,read,context,&current);
    if (rc!=R2_CI_HANDOFF_OK) return rc;
    if (current.observation<j.input.observation) return R2_CI_HANDOFF_STALE;
    /* Native access takes place outside derived-store transactions.
       Recheck the exact acknowledged job and bound receipt afterward,
       before committing retirement in the serialized workspace. */
    R2CIJob verified={0};
    if (r2_ci_job_read(queue,job_id,&verified)!=1 || verified.state!=R2_CI_JOB_ACKED ||
        memcmp(verified.queue.bytes,q.bytes,16) || memcmp(verified.target.bytes,target.bytes,16) ||
        verified.attempt!=j.attempt || verified.episode!=episode ||
        verified.input.observation!=j.input.observation || !r2_ci_revision_matches(&j.input,&verified.input))
        return R2_CI_HANDOFF_ERROR;
    int64_t confirmed=0;
    found=r2_ci_receipt_read_bound(index,&target,&j.input,&confirmed);
    if (found<0) return R2_CI_HANDOFF_ERROR;
    if (!found || confirmed!=episode) return R2_CI_HANDOFF_INCOMPLETE;
    R2CIWorkspace next=*w;
    if (r2_ci_workspace_deactivate(&next,activation,1) || r2_ci_workspace_checkpoint(checkpoint,&next)) return R2_CI_HANDOFF_ERROR;
    *w=next;return R2_CI_HANDOFF_OK;
}

#endif
