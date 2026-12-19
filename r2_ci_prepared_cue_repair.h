#ifndef R2_CI_PREPARED_CUE_REPAIR_H
#define R2_CI_PREPARED_CUE_REPAIR_H
#include "r2_ci_prepared_cue.h"
#include "r2_ci_prepared_aux_binding.h"

/* Discover one missing historical source reference from the original
 * bounded event/receipt reader at a current cut. Do not advance either
 * cue cursor here, or infer a historical content revision from a key. */
typedef struct {
    const R2CIPreparedManifest *manifest;
    int64_t candidate;
    R2CICueEvent event;
} R2CIPreparedCueMissing;
static inline int r2_ci_prepared_cue_missing_tx(sqlite3 *knowledge,void *context)
{
    R2CIPreparedCueMissing *c=context;
    R2EvidenceKey endpoints[2]={0};int64_t after=0,through=0;
    R2CICueEvent events[R2_CI_CUE_RECONCILE_BATCH]={0};size_t n=0;
    if(!r2_ci_prepared_knowledge_bound_tx(knowledge,c->manifest) ||
        r2_ci_cue_candidate_tx(knowledge,c->candidate,endpoints,&after)!=1 ||
        r2_ci_scalar(knowledge,"SELECT COALESCE(max(id),0) FROM main.ci_cue_event;",&through) ||
        r2_ci_cue_events_tx(knowledge,endpoints,after,through,R2_CI_CUE_RECONCILE_BATCH,events,&n)) return -1;
    for(size_t i=0;i<n;i++) {
        int64_t ref=0;
        /* Anchor must already be a valid candidate endpoint. */
        if(r2_ci_ref_read_tx(knowledge,&events[i].anchor,&ref)!=1) return -1;
        int found=r2_ci_ref_read_tx(knowledge,&events[i].source,&ref);
        if(found<0) return -1;
        if(!found) {c->event=events[i];return 0;}
    }
    return 1;
}
typedef enum {
    R2_CI_PREPARED_CUE_REPAIR_ERROR=-1,R2_CI_PREPARED_CUE_REPAIR_IDLE=0,
    R2_CI_PREPARED_CUE_REPAIR_RECORDED,R2_CI_PREPARED_CUE_REPAIR_UNRESOLVED,
    R2_CI_PREPARED_CUE_REPAIR_WAIT,R2_CI_PREPARED_CUE_REPAIR_YIELDED,
    R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED
} R2CIPreparedCueRepairStatus;
typedef struct {R2CICueEvent event;R2CIResolution resolution;int64_t ref;} R2CIPreparedCueRepair;
/* An old formation receipt authorizes discovery of its source key, not
 * a fabricated ref or a new fact. Resolve the exact generation and row
 * through the original native reader, capture the authoritative ref and
 * confirm its projection. Materialization is a later fair visit. */
static inline R2CIPreparedCueRepairStatus r2_ci_prepared_cue_repair_one(R2CIPreparedConnections *p,int64_t candidate,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,R2CIPreparedCueRepair *out)
{
    if(!out) return R2_CI_PREPARED_CUE_REPAIR_ERROR;
    *out=(R2CIPreparedCueRepair){0};
    if(candidate<=0 || !read || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_CUE_REPAIR_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_CUE_REPAIR_YIELDED;
    R2CIPreparedOpenState state=r2_ci_prepared_connections_state(p);
    if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_aux_connections(p)?
        R2_CI_PREPARED_CUE_REPAIR_ERROR:R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED;
    if(state!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_CUE_REPAIR_WAIT;
    R2CIPreparedCueMissing missing={.manifest=&p->manifest,.candidate=candidate};
    int found=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_cue_missing_tx,&missing);
    if(found==-2) return R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED;
    if(found<0) return R2_CI_PREPARED_CUE_REPAIR_ERROR;
    if(found) return R2_CI_PREPARED_CUE_REPAIR_IDLE;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_CUE_REPAIR_YIELDED;
    R2CIPreparedEvidence evidence={0};R2EvidenceScopedPage page={0};
    R2CIPreparedEvidenceStatus observed=r2_ci_prepared_evidence_observe_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        &missing.event.source,read,context,1,&evidence,&page);
    r2_evidence_scoped_release(&page);
    if(observed==R2_CI_PREPARED_EVIDENCE_ERROR) return R2_CI_PREPARED_CUE_REPAIR_ERROR;
    if(observed==R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED) return R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED;
    if(observed!=R2_CI_PREPARED_EVIDENCE_RECORDED) return R2_CI_PREPARED_CUE_REPAIR_WAIT;
    out->event=missing.event;out->resolution=evidence.resolution;out->ref=evidence.ref;
    return evidence.resolution==R2_CI_RESOLVED && evidence.ref>0?R2_CI_PREPARED_CUE_REPAIR_RECORDED:R2_CI_PREPARED_CUE_REPAIR_UNRESOLVED;
}
/* Cooperative integration: selection remains durable on retry; perform
 * at most one repair and leave the candidate cursor for a later round. */
static inline R2CIPreparedCueStatus r2_ci_prepared_cue_step_using(R2CIPreparedConnections *p,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,
    R2CIPreparedCueReport *out,R2CIPreparedCueRepair *repair)
{
    if(!out || !repair) return R2_CI_PREPARED_CUE_ERROR;
    *out=(R2CIPreparedCueReport){0};*repair=(R2CIPreparedCueRepair){0};
    if(!read || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_CUE_ERROR;
    R2CIPreparedCueStatus rc=r2_ci_prepared_cue_step(p,yield,yield_context,out);
    if(rc!=R2_CI_PREPARED_CUE_RETRY) return rc;
    R2CIPreparedCueRepairStatus fixed=r2_ci_prepared_cue_repair_one(p,out->selected.candidate,read,context,yield,yield_context,repair);
    if(fixed==R2_CI_PREPARED_CUE_REPAIR_ERROR) return R2_CI_PREPARED_CUE_ERROR;
    if(fixed==R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED) return R2_CI_PREPARED_CUE_RECOVERY_REQUIRED;
    if(fixed==R2_CI_PREPARED_CUE_REPAIR_YIELDED) return R2_CI_PREPARED_CUE_YIELDED;
    if(fixed==R2_CI_PREPARED_CUE_REPAIR_RECORDED) return R2_CI_PREPARED_CUE_PROGRESS;
    return R2_CI_PREPARED_CUE_RETRY;
}
#endif
