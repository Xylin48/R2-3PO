#ifndef R2_CI_PREPARED_RECURRENT_H
#define R2_CI_PREPARED_RECURRENT_H
#include "r2_ci_prepared_source_lane.h"
#include "r2_ci_prepared_discovery.h"
#include "r2_ci_prepared_cue_refresh.h"
#include "r2_ci_prepared_concept_selection.h"
#include "r2_ci_prepared_consolidation_lane.h"
#include "r2_ci_prepared_workspace_delivery.h"

/* Detached cooperative owner. No thread, native provisioning, physical
 * layout selection, automatic model invocation, or host activation.
 * The original discovery round state and fault policy are reused. */
typedef struct {
    R2CIRecurrent recurrent;
    R2CIPreparedSourceState source;
    unsigned char placement[32];
    size_t quota[5];
    int delivery_first,ready;
} R2CIPreparedRecurrent;
typedef enum {
    R2_CI_PREPARED_TICK_ERROR=-1,R2_CI_PREPARED_TICK_IDLE=0,
    R2_CI_PREPARED_TICK_PROGRESS,R2_CI_PREPARED_TICK_BLOCKED,
    R2_CI_PREPARED_TICK_YIELDED,R2_CI_PREPARED_TICK_RECOVERY_REQUIRED,
    R2_CI_PREPARED_TICK_INPUT
} R2CIPreparedTickStatus;
typedef struct {
    R2CIRecurrentStep step;
    R2CIPreparedWorkReport delivery;
    R2CIPreparedConsolidationReport consolidation;
    R2CIPreparedSourceReport source;
    R2CIPreparedDeliveryResult projection;
    R2CIPreparedConceptStatus concept;
    int64_t selected_thread;
    int recovered_projection;
} R2CIPreparedRecurrentReport;

static inline int r2_ci_prepared_recurrent_bound(R2CIPreparedConnections *p,const R2CIPreparedRecurrent *s)
{
    return s && s->ready==1 && r2_ci_prepared_aux_connections(p) &&
        r2_ci_prepared_job_coordinator(p,&s->recurrent.maintenance) &&
        !memcmp(s->placement,p->manifest.placement,16) &&
        !memcmp(s->placement+16,p->manifest.token[R2_CI_PREPARED_KNOWLEDGE_TOKEN],16);
}
static inline int r2_ci_prepared_recurrent_init(R2CIPreparedConnections *p,const size_t quota[5],
    const R2EvidenceGeneration *claim_owner,R2CIPreparedRecurrent *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedRecurrent){0};
    R2CIPreparedAuxBinding aux={0};
    if(!quota || !claim_owner || !r2_evidence_generation_valid(claim_owner) ||
        r2_ci_prepared_aux_binding(p,quota,&aux) ||
        r2_ci_prepared_open_state(p->episodic,p->knowledge,&p->manifest)==R2_CI_PREPARED_OPEN_INVALID) return -1;
    R2CIPreparedRecurrent v={0};
    v.recurrent.maintenance=r2_ci_prepared_extended_binding(&p->manifest);
    v.recurrent.maintenance.claim_owner=*claim_owner;
    v.recurrent.maintenance.retry_deferred=1;
    v.recurrent.maintenance.replay_first=1;
    v.recurrent.maintenance.next_lane=R2_CI_LANE_DELIVERY;
    v.recurrent.next=R2_CI_RECURRENT_MAINTENANCE;
    v.recurrent.knowledge_next=R2_CI_KNOWLEDGE_HYPOTHESIS;
    v.recurrent.concept_enabled=1;
    memcpy(v.placement,p->manifest.placement,16);
    memcpy(v.placement+16,p->manifest.token[R2_CI_PREPARED_KNOWLEDGE_TOKEN],16);
    memcpy(v.quota,quota,sizeof(v.quota));
    v.delivery_first=1;v.ready=1;*out=v;return 0;
}

static inline R2CIPreparedTickStatus r2_ci_prepared_recurrent_projection(R2CIPreparedConnections *p,
    R2CIYield yield,void *yield_ctx,R2CIPreparedRecurrentReport *out)
{
    R2CIPreparedOpenState open=r2_ci_prepared_open_state(p->episodic,p->knowledge,&p->manifest);
    if(open==R2_CI_PREPARED_OPEN_INVALID) return R2_CI_PREPARED_TICK_ERROR;
    if(open==R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_TICK_IDLE;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_TICK_YIELDED;
    R2CIPreparedGroup group={0};out->recovered_projection=1;
    out->projection=r2_ci_prepared_recover_one(p->episodic,p->knowledge,&p->manifest,&group);
    if(out->projection==R2_CI_PREPARED_DELIVERY_COMMITTED_RELEASE_FAILED ||
        out->projection==R2_CI_PREPARED_DELIVERY_CLEANUP_FAILED) return R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
    return out->projection<0?R2_CI_PREPARED_TICK_BLOCKED:R2_CI_PREPARED_TICK_PROGRESS;
}
static inline R2CIPreparedTickStatus r2_ci_prepared_recurrent_page(R2CIRecurrent *r,R2CIRecurrentCursor *saved,
    R2CIRecurrentCursor scan,unsigned mask,size_t cap,R2CIPreparedCandidateStatus status,
    R2CIPageFault fault,int64_t next,int more,R2CIRecurrentStep *out)
{
    if(status==R2_CI_PREPARED_CANDIDATE_YIELDED) return R2_CI_PREPARED_TICK_YIELDED;
    if(status==R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED) return R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
    if(status!=R2_CI_PREPARED_CANDIDATE_SELECTED && status!=R2_CI_PREPARED_CANDIDATE_IDLE) {
        r2_ci_recurrent_discovery_fault(r,saved,scan,mask,cap,fault,out);
        return R2_CI_PREPARED_TICK_BLOCKED;
    }
    r2_ci_recurrent_discovery_advance(r,saved,scan,mask,next,more,out);
    out->status=status==R2_CI_PREPARED_CANDIDATE_SELECTED?R2_CI_RECURRENT_PROGRESS:R2_CI_RECURRENT_IDLE;
    return status==R2_CI_PREPARED_CANDIDATE_SELECTED?R2_CI_PREPARED_TICK_PROGRESS:R2_CI_PREPARED_TICK_IDLE;
}
static inline R2CIRecurrentLane r2_ci_prepared_recurrent_next(const R2CIPreparedRecurrent *s)
{
    const R2CIRecurrent *r=&s->recurrent;
    switch(r->next) {
    case R2_CI_RECURRENT_MAINTENANCE:return R2_CI_RECURRENT_ATTENTION;
    case R2_CI_RECURRENT_ATTENTION:return R2_CI_RECURRENT_PROSPECTIVE;
    case R2_CI_RECURRENT_PROSPECTIVE:return s->source.attached?R2_CI_RECURRENT_SOURCE:R2_CI_RECURRENT_KNOWLEDGE;
    case R2_CI_RECURRENT_SOURCE:return R2_CI_RECURRENT_KNOWLEDGE;
    case R2_CI_RECURRENT_KNOWLEDGE:return R2_CI_RECURRENT_REFRESH;
    case R2_CI_RECURRENT_REFRESH:return R2_CI_RECURRENT_CONCEPT;
    case R2_CI_RECURRENT_CONCEPT:return r->selection.thread && r->selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS?
        R2_CI_RECURRENT_CONCEPT_SOURCE:R2_CI_RECURRENT_MAINTENANCE;
    default:return R2_CI_RECURRENT_MAINTENANCE;
    }
}
/* Exactly one recurrent opportunity after projection preflight. A pure
 * yield retains the same visit. An accepted claim is durable even when
 * foreground priority interrupts the following consolidation. */
static inline R2CIPreparedTickStatus r2_ci_prepared_recurrent_step(R2CIPreparedConnections *p,
    R2CIPreparedRecurrent *s,R2CISourceReader read,R2CISourceReader discovery,void *native,
    int64_t now,size_t limit,R2CIYield yield,void *yield_ctx,R2CIPreparedRecurrentReport *out)
{
    if(!out) return R2_CI_PREPARED_TICK_ERROR;
    *out=(R2CIPreparedRecurrentReport){0};
    if(!r2_ci_prepared_recurrent_bound(p,s) || !read || now<0 || !limit ||
        limit>R2_CI_THREAD_PAGE_MAX || limit>R2_CI_TRIGGER_PAGE_MAX) return R2_CI_PREPARED_TICK_ERROR;
    R2CIRecurrent *r=&s->recurrent;
    R2CIRecurrentLane lane=r->next;
    if(lane<R2_CI_RECURRENT_MAINTENANCE || lane>R2_CI_RECURRENT_CONCEPT_SOURCE ||
        (r->knowledge_next!=R2_CI_KNOWLEDGE_HYPOTHESIS && r->knowledge_next!=R2_CI_KNOWLEDGE_ASSOCIATION))
        return R2_CI_PREPARED_TICK_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_TICK_YIELDED;
    R2CIPreparedTickStatus rc=r2_ci_prepared_recurrent_projection(p,yield,yield_ctx,out);
    if(rc!=R2_CI_PREPARED_TICK_IDLE) return rc;
    out->step.lane=lane;
    rc=R2_CI_PREPARED_TICK_IDLE;
    if(lane==R2_CI_RECURRENT_MAINTENANCE) {
        if(s->delivery_first) {
            R2CIPreparedWorkStatus n=r2_ci_prepared_workspace_delivery_step(p,s->quota,&out->delivery);
            rc=n==R2_CI_PREPARED_WORK_PROGRESS?R2_CI_PREPARED_TICK_PROGRESS:
                n==R2_CI_PREPARED_WORK_IDLE?R2_CI_PREPARED_TICK_IDLE:
                n==R2_CI_PREPARED_WORK_RECOVERY_REQUIRED?R2_CI_PREPARED_TICK_RECOVERY_REQUIRED:R2_CI_PREPARED_TICK_BLOCKED;
        } else {
            R2CIPreparedJobStatus n=r2_ci_prepared_consolidation_step(p,&r->maintenance,s->quota,read,native,yield,yield_ctx,&out->consolidation);
            rc=n==R2_CI_PREPARED_JOB_PROGRESS?R2_CI_PREPARED_TICK_PROGRESS:
                n==R2_CI_PREPARED_JOB_IDLE?R2_CI_PREPARED_TICK_IDLE:
                n==R2_CI_PREPARED_JOB_YIELDED?(out->consolidation.claimed?R2_CI_PREPARED_TICK_PROGRESS:R2_CI_PREPARED_TICK_YIELDED):
                n==R2_CI_PREPARED_JOB_RECOVERY_REQUIRED?R2_CI_PREPARED_TICK_RECOVERY_REQUIRED:R2_CI_PREPARED_TICK_BLOCKED;
        }
        if(rc!=R2_CI_PREPARED_TICK_YIELDED) s->delivery_first=!s->delivery_first;
    } else if(lane==R2_CI_RECURRENT_SOURCE) {
        R2CIPreparedSourceLaneStatus n=r2_ci_prepared_source_history(p,&r->maintenance,&s->source,
            read,discovery,native,yield,yield_ctx,&out->source);
        rc=n==R2_CI_PREPARED_SOURCE_LANE_PROGRESS?R2_CI_PREPARED_TICK_PROGRESS:
            n==R2_CI_PREPARED_SOURCE_LANE_IDLE?R2_CI_PREPARED_TICK_IDLE:
            n==R2_CI_PREPARED_SOURCE_LANE_YIELDED?R2_CI_PREPARED_TICK_YIELDED:
            n==R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED?R2_CI_PREPARED_TICK_RECOVERY_REQUIRED:R2_CI_PREPARED_TICK_BLOCKED;
        if(rc==R2_CI_PREPARED_TICK_PROGRESS) {out->step.page.source=out->source.scan;out->step.sweep_complete=out->source.scan.done;}
    } else if(lane==R2_CI_RECURRENT_CONCEPT_SOURCE) {
        R2CIConceptSelection *v=&r->selection;
        if(!v->thread || v->result!=R2_CI_CONCEPT_REFRESH_PROGRESS) return R2_CI_PREPARED_TICK_ERROR;
        out->concept=r2_ci_prepared_selection_step(p,s->quota,v,read,native,1,yield,yield_ctx);
        out->step.page.concept_source.thread=v->thread;
        out->step.page.concept_source.version=v->version;
        out->step.page.concept_source.candidate=v->refresh.sources.candidate;
        out->step.page.concept_source.attempted=v->refresh.next;
        out->step.page.concept_source.total=v->refresh.sources.count;
        out->step.page.concept_source.result=v->result;
        if(out->concept==R2_CI_PREPARED_CONCEPT_PROGRESS || out->concept==R2_CI_PREPARED_CONCEPT_COMPLETE) {
            rc=R2_CI_PREPARED_TICK_PROGRESS;out->step.sweep_complete=out->concept==R2_CI_PREPARED_CONCEPT_COMPLETE;
        } else if(out->concept==R2_CI_PREPARED_CONCEPT_YIELDED) rc=R2_CI_PREPARED_TICK_YIELDED;
        else if(out->concept==R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED) rc=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
        else {
            /* No stale selection can indefinitely pin later threads. */
            rc=R2_CI_PREPARED_TICK_BLOCKED;
            if(out->concept!=R2_CI_PREPARED_CONCEPT_PENDING) r2_ci_recurrent_release_concept(r);
        }
    } else if(lane==R2_CI_RECURRENT_CONCEPT) {
        if(!r->selection.thread) {
            R2CIRecurrentCursor scan=r->concepts;
            R2CIPageFault fault={0};R2CIConceptPage page={0};
            R2CIPreparedCandidateStatus n=r2_ci_prepared_concept_discovery(p,s->quota,&scan,1,yield,yield_ctx,&page,&fault);
            if(n==R2_CI_PREPARED_CANDIDATE_SELECTED && page.count==1 && !page.items[0].candidate_missing) {
                out->selected_thread=page.items[0].thread;
                out->concept=r2_ci_prepared_selection_begin(p,s->quota,page.items[0].thread,page.items[0].version,
                    yield,yield_ctx,&r->selection);
                if(out->concept==R2_CI_PREPARED_CONCEPT_YIELDED) return R2_CI_PREPARED_TICK_YIELDED;
                if(out->concept==R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED) return R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
            }
            rc=r2_ci_prepared_recurrent_page(r,&r->concepts,scan,R2_CI_DISCOVERY_CONCEPT,1,n,fault,
                page.next_after,page.has_more,&out->step);
            if(rc==R2_CI_PREPARED_TICK_PROGRESS || rc==R2_CI_PREPARED_TICK_IDLE) out->step.page.concepts=page;
        }
    } else if(lane==R2_CI_RECURRENT_REFRESH) {
        R2CIRecurrentCursor scan=r->refresh;R2CICueRefresh cue={0};R2CIPageFault fault={0};
        R2CIPreparedCandidateStatus n=r2_ci_prepared_cue_refresh(p,s->quota,&scan,read,native,yield,yield_ctx,&cue,&fault);
        rc=r2_ci_prepared_recurrent_page(r,&r->refresh,scan,R2_CI_DISCOVERY_REFRESH,1,n,fault,
            cue.activation,n==R2_CI_PREPARED_CANDIDATE_SELECTED && cue.activation<scan.through,&out->step);
        if(rc==R2_CI_PREPARED_TICK_PROGRESS || rc==R2_CI_PREPARED_TICK_IDLE) out->step.page.refresh=cue;
    } else {
        R2CIKnowledgeKind kind=lane==R2_CI_RECURRENT_KNOWLEDGE?r->knowledge_next:0;
        R2CIRecurrentCursor *saved=lane==R2_CI_RECURRENT_ATTENTION?&r->attention:
            lane==R2_CI_RECURRENT_PROSPECTIVE?&r->prospective:
            kind==R2_CI_KNOWLEDGE_HYPOTHESIS?&r->hypotheses:&r->associations;
        unsigned mask=lane==R2_CI_RECURRENT_ATTENTION?R2_CI_DISCOVERY_ATTENTION:
            lane==R2_CI_RECURRENT_PROSPECTIVE?R2_CI_DISCOVERY_PROSPECTIVE:
            kind==R2_CI_KNOWLEDGE_HYPOTHESIS?R2_CI_DISCOVERY_HYPOTHESIS:R2_CI_DISCOVERY_ASSOCIATION;
        R2CIRecurrentCursor scan=*saved;size_t cap=r2_ci_recurrent_discovery_limit(r,mask,limit);
        R2CIPageFault fault={0};R2CIRecurrentStep page={0};
        R2CIPreparedCandidateStatus n=r2_ci_prepared_discover(p,s->quota,lane,kind,&scan,now,cap,yield,yield_ctx,&page,&fault);
        int64_t next=lane==R2_CI_RECURRENT_ATTENTION?page.page.attention.next_after:
            lane==R2_CI_RECURRENT_PROSPECTIVE?page.page.prospective.next_after:page.page.knowledge.next_after;
        int more=lane==R2_CI_RECURRENT_ATTENTION?page.page.attention.has_more:
            lane==R2_CI_RECURRENT_PROSPECTIVE?page.page.prospective.has_more:page.page.knowledge.has_more;
        rc=r2_ci_prepared_recurrent_page(r,saved,scan,mask,cap,n,fault,next,more,&out->step);
        if(rc==R2_CI_PREPARED_TICK_PROGRESS || rc==R2_CI_PREPARED_TICK_IDLE) out->step.page=page.page;
        out->step.knowledge_kind=kind;
        if(kind && rc!=R2_CI_PREPARED_TICK_YIELDED && rc!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED)
            r->knowledge_next=kind==R2_CI_KNOWLEDGE_HYPOTHESIS?R2_CI_KNOWLEDGE_ASSOCIATION:R2_CI_KNOWLEDGE_HYPOTHESIS;
    }
    out->step.status=rc==R2_CI_PREPARED_TICK_PROGRESS?R2_CI_RECURRENT_PROGRESS:
        rc==R2_CI_PREPARED_TICK_IDLE?R2_CI_RECURRENT_IDLE:
        rc==R2_CI_PREPARED_TICK_YIELDED?R2_CI_RECURRENT_YIELDED:R2_CI_RECURRENT_BLOCKED;
    if(rc!=R2_CI_PREPARED_TICK_YIELDED && rc!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED && rc!=R2_CI_PREPARED_TICK_ERROR) {
        /* release_concept may already reset next after an invalid sweep. */
        if(r->next==lane) r->next=r2_ci_prepared_recurrent_next(s);
    }
    return rc;
}
#endif
