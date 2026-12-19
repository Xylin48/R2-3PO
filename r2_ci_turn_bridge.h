#ifndef R2_CI_TURN_BRIDGE_H
#define R2_CI_TURN_BRIDGE_H
#include "r2_ci_coordinator.h"

/* Connect committed conversation evidence to the existing queue, and
 * acknowledged historical evidence back to the existing workspace. No
 * new inference, source record, worker, or native action. The caller
 * chooses the relevant turn/focus and owns serialized derived stores. */
typedef enum {
    R2_CI_TURN_ERROR=-1,R2_CI_TURN_OK=0,R2_CI_TURN_UNAVAILABLE,
    R2_CI_TURN_STALE,R2_CI_TURN_INCOMPLETE,R2_CI_TURN_RETRY,
    R2_CI_TURN_CAPACITY
} R2CITurnResult;
typedef struct {
    R2CIRevision receipt;
    int64_t job,episode,activation;
} R2CITurnBridge;

/* A coordinator-owned operation belongs to both index identities.
 * Standalone callers can still request target-only or unbound refresh. */
typedef struct {
    const R2EvidenceGeneration *target,*journal;
} R2CITurnIndexBinding;
static inline int r2_ci_turn_index_bound(sqlite3 *index,const void *expected)
{
    const R2CITurnIndexBinding *binding=expected;
    R2EvidenceGeneration journal={0};
    return binding && r2_evidence_generation_valid(binding->target) &&
        r2_ci_target_bound(index,binding->target) &&
        (!binding->journal || (r2_evidence_generation_valid(binding->journal) &&
            !r2_ci_delivery_token(index,&journal) &&
            !memcmp(journal.bytes,binding->journal->bytes,16)));
}

static inline R2CITurnResult r2_ci_turn_refresh_using_mode(sqlite3 *index,
    const R2CITurnIndexBinding *binding,const R2EvidenceKey *key,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *expected,
    int retry_unavailable,R2CIRevision *out)
{
    if(!out) return R2_CI_TURN_ERROR;
    *out=(R2CIRevision){0};
    if(!r2_evidence_key_valid(key) || key->owner!=R2_EVIDENCE_LIFE_LOG || !read ||
        (layout?binding!=NULL:(binding && !r2_ci_turn_index_bound(index,binding)))) return R2_CI_TURN_ERROR;
    R2CIRegistryOwner owner={0};
    int rc=r2_ci_registry_probe_using_mode(index,key->owner,read,source,layout,expected,
        binding?r2_ci_turn_index_bound:NULL,binding,retry_unavailable,&owner);
    if(rc) return rc==1?R2_CI_TURN_RETRY:R2_CI_TURN_ERROR;
    if(owner.status==R2_CI_INVALID) return R2_CI_TURN_ERROR;
    if(owner.status!=R2_CI_RESOLVED) return R2_CI_TURN_UNAVAILABLE;
    if(memcmp(owner.last_generation.bytes,key->generation.bytes,16)) return R2_CI_TURN_STALE;
    R2CIRevision r={0};R2EvidenceScopedPage p={0};
    rc=r2_ci_revision_refresh_using_mode(index,key,read,source,layout,expected,
        binding?r2_ci_turn_index_bound:NULL,binding,retry_unavailable,&r,&p);
    int valid=!rc && r.status==R2_CI_RESOLVED && p.page.count==1 && r2_ci_turn_valid(p.page.records);
    r2_evidence_scoped_release(&p);
    if(rc) return rc==1?R2_CI_TURN_RETRY:R2_CI_TURN_ERROR;
    if(r.status==R2_CI_GENERATION_CHANGED || r.status==R2_CI_MISSING) return R2_CI_TURN_STALE;
    if(r.status==R2_CI_INVALID) return R2_CI_TURN_ERROR;
    if(r.status!=R2_CI_RESOLVED) return R2_CI_TURN_UNAVAILABLE;
    if(!valid) return R2_CI_TURN_INCOMPLETE;
    R2CIResolution status=R2_CI_NOT_REQUESTED;
    if(r2_ci_registry_dependencies_using(index,&r,1,layout,expected,&status)) return R2_CI_TURN_ERROR;
    if(status!=R2_CI_RESOLVED) return R2_CI_TURN_RETRY;
    *out=r;return R2_CI_TURN_OK;
}
static inline R2CITurnResult r2_ci_turn_refresh_using(sqlite3 *index,
    const R2CITurnIndexBinding *binding,const R2EvidenceKey *key,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *expected,R2CIRevision *out)
{
    return r2_ci_turn_refresh_using_mode(index,binding,key,read,source,layout,expected,0,out);
}
static inline R2CITurnResult r2_ci_turn_refresh_checked(sqlite3 *index,
    const R2CITurnIndexBinding *binding,const R2EvidenceKey *key,
    R2CISourceReader read,void *source,R2CIRevision *out)
{
    return r2_ci_turn_refresh_using(index,binding,key,read,source,NULL,NULL,out);
}
static inline R2CITurnResult r2_ci_turn_refresh_bound(sqlite3 *index,
    const R2EvidenceGeneration *target,const R2EvidenceKey *key,
    R2CISourceReader read,void *source,R2CIRevision *out)
{
    R2CITurnIndexBinding binding={.target=target};
    return r2_ci_turn_refresh_checked(index,target?&binding:NULL,key,read,source,out);
}
static inline R2CITurnResult r2_ci_turn_refresh(sqlite3 *index,
    const R2EvidenceKey *key,R2CISourceReader read,void *source,R2CIRevision *out)
{
    return r2_ci_turn_refresh_bound(index,NULL,key,read,source,out);
}

/* Native ID and store generation must come from an actual committed owner
 * record or owner scan, not model-generated identifiers. Repeating the
 * same observed revision reuses the queue operation. The owner may change
 * between snapshots; the existing worker revalidates before binding. */
static inline R2CITurnResult r2_ci_turn_publish_checked(sqlite3 *queue,sqlite3 *index,
    const R2EvidenceGeneration *expected_queue,const R2EvidenceGeneration *expected_target,
    const R2EvidenceGeneration *expected_journal,
    const R2EvidenceKey *key,R2CISourceReader read,void *source,R2CITurnBridge *out)
{
    if(!out) return R2_CI_TURN_ERROR;
    *out=(R2CITurnBridge){0};
    R2EvidenceGeneration q={0},target={0};
    if(!r2_evidence_generation_valid(expected_queue) || !r2_evidence_generation_valid(expected_target) ||
        !r2_ci_handoff_binding(queue,index,&q,&target) ||
        memcmp(q.bytes,expected_queue->bytes,16) || memcmp(target.bytes,expected_target->bytes,16))
        return R2_CI_TURN_ERROR;
    R2CITurnBridge b={0};
    R2CITurnIndexBinding binding={.target=&target,.journal=expected_journal};
    R2CITurnResult rc=r2_ci_turn_refresh_checked(index,&binding,key,read,source,&b.receipt);
    if(rc!=R2_CI_TURN_OK) return rc;
    if(!r2_ci_turn_index_bound(index,&binding) ||
        r2_ci_job_enqueue_bound(queue,&q,&target,&b.receipt,&b.job)) return R2_CI_TURN_ERROR;
    *out=b;return R2_CI_TURN_OK;
}
static inline R2CITurnResult r2_ci_turn_publish_bound(sqlite3 *queue,sqlite3 *index,
    const R2EvidenceGeneration *expected_queue,const R2EvidenceGeneration *expected_target,
    const R2EvidenceKey *key,R2CISourceReader read,void *source,R2CITurnBridge *out)
{
    return r2_ci_turn_publish_checked(queue,index,expected_queue,expected_target,NULL,key,read,source,out);
}
static inline R2CITurnResult r2_ci_turn_publish(sqlite3 *queue,sqlite3 *index,
    const R2EvidenceKey *key,R2CISourceReader read,void *source,R2CITurnBridge *out)
{
    if(!out) return R2_CI_TURN_ERROR;
    *out=(R2CITurnBridge){0};
    R2EvidenceGeneration q={0},target={0};
    if(!r2_ci_handoff_binding(queue,index,&q,&target)) return R2_CI_TURN_ERROR;
    return r2_ci_turn_publish_bound(queue,index,&q,&target,key,read,source,out);
}

/* Explicit historical recall after durable acknowledgment. An old job
 * cannot supply a corrected turn's old payload: refresh the native record
 * and match the exact input revision before checkpointing an activation.
 * A full class remains full; no unrelated context or durable thread is
 * evicted. Metadata only; use workspace_resolve for subsequent payload.
 * On failure the old workspace remains authoritative. */
static inline R2CITurnResult r2_ci_turn_reactivate(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t job,
    R2CIFocusClass priority,R2CISourceReader read,void *source,R2CITurnBridge *out)
{
    if(!out) return R2_CI_TURN_ERROR;
    *out=(R2CITurnBridge){0};
    R2CICoordinator actual={0};
    if(!binding || !read || job<=0 || priority<1 || priority>R2_CI_WORKSPACE_CLASSES ||
        r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(binding,&actual))
        return R2_CI_TURN_ERROR;
    R2CIJob j={0};int found=r2_ci_job_read(queue,job,&j);
    if(found<0) return R2_CI_TURN_ERROR;
    if(!found || j.state!=R2_CI_JOB_ACKED) return R2_CI_TURN_INCOMPLETE;
    if(memcmp(j.queue.bytes,binding->queue.bytes,16) || memcmp(j.target.bytes,binding->target.bytes,16))
        return R2_CI_TURN_ERROR;
    R2CITurnBridge b={.job=job};
    found=r2_ci_receipt_read_bound(index,&binding->target,&j.input,&b.episode);
    if(found<0) return R2_CI_TURN_ERROR;
    if(!found || b.episode!=j.episode) return R2_CI_TURN_INCOMPLETE;
    R2CITurnIndexBinding identity={.target=&binding->target,.journal=&binding->journal};
    R2CITurnResult rc=r2_ci_turn_refresh_checked(index,&identity,&j.input.key,read,source,&b.receipt);
    if(rc!=R2_CI_TURN_OK) return rc;
    if(!r2_ci_revision_matches(&j.input,&b.receipt) || b.receipt.observation<j.input.observation)
        return R2_CI_TURN_STALE;
    /* The owner callback runs outside the derived transactions. Confirm
       the original acknowledgment and binding before activating a turn. */
    R2CIWorkspace w={0};
    if(r2_ci_coordinator_binding_snapshot(work,queue,index,&actual,&w) ||
        !r2_ci_coordinator_same(binding,&actual)) return R2_CI_TURN_ERROR;
    R2CIJob verified={0};
    if(r2_ci_job_read(queue,job,&verified)!=1 || verified.state!=R2_CI_JOB_ACKED ||
        memcmp(verified.queue.bytes,j.queue.bytes,16) || memcmp(verified.target.bytes,j.target.bytes,16) ||
        verified.attempt!=j.attempt || verified.episode!=j.episode ||
        verified.input.observation!=j.input.observation || !r2_ci_revision_matches(&j.input,&verified.input))
        return R2_CI_TURN_ERROR;
    int64_t confirmed=0;
    found=r2_ci_receipt_read_bound(index,&binding->target,&j.input,&confirmed);
    if(found<0) return R2_CI_TURN_ERROR;
    if(!found || confirmed!=b.episode) return R2_CI_TURN_INCOMPLETE;
    int activate=r2_ci_workspace_activate(&w,index,&b.receipt,priority,&b.activation);
    if(activate) return activate==1?R2_CI_TURN_CAPACITY:R2_CI_TURN_RETRY;
    if(r2_ci_workspace_checkpoint(work,&w)) return R2_CI_TURN_RETRY;
    *out=b;return R2_CI_TURN_OK;
}
#endif
