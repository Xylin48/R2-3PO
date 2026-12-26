#ifndef R2_CI_PREPARED_SCHEDULER_H
#define R2_CI_PREPARED_SCHEDULER_H
#include "r2_ci_prepared_recurrent.h"
#include "r2_ci_prepared_classification.h"
#include "r2_ci_prepared_knowledge_lane.h"
#include "r2_ci_prepared_extended_pool.h"
#include "r2_ci_prepared_maintenance_visit.h"
#include "r2_ci_prepared_cue_reconcile.h"
#include "r2_ci_prepared_formation_lane.h"
#include "r2_ci_prepared_reasoning_save.h"

/* Explicit detached scheduler; the production three-file owner is
 * unchanged. The caller owns the native directory lock, its claim token,
 * scheduling interval and model opportunities. Only disposable state
 * lives here. No model response or source payload is stored in it. */
typedef struct {
    R2CIPreparedRecurrent core;
    R2CIPreparedReasonVisitCursor classification,knowledge;
    R2CIPreparedKnowledgeSweep sweep;
    R2CIPreparedExtendedPool extended;
    R2CIPreparedFormationCursor formation;
    R2CIPreparedMaintenanceVisits maintenance;
    unsigned ticks_until_feed,ticks_until_gap,ticks_until_intent,intent_lane;
    int recent_due,extended_first,extended_due;
    int host_discovery_wait;
    unsigned host_delivery_left;
    int host_delivery_due;
    int host_source_due; /* one ordinary maintenance credit, host policy only */
    int host_burst_due; /* separately cancelable bounded post-fence credit */
    unsigned host_recent_maintenance_left; /* unspent part of one recent paired visit */
    R2CISchedulerAuxMetrics observation;
} R2CIPreparedScheduler;
typedef enum {
    R2_CI_PREPARED_SCHED_RECURRENT=1,R2_CI_PREPARED_SCHED_PROJECTION,
    R2_CI_PREPARED_SCHED_FEED,R2_CI_PREPARED_SCHED_RECENT,R2_CI_PREPARED_SCHED_GAP,
    R2_CI_PREPARED_SCHED_INTENT,R2_CI_PREPARED_SCHED_EXTENDED
} R2CIPreparedScheduleLane;
typedef struct {
    R2CIPreparedScheduleLane lane;
    R2CIPreparedTickStatus status;
    unsigned intent_lane;
    int64_t receipt;
    int semantic;
    int extended_progress; /* 0 no receipt visited, 1 pending progress, -1 stalled or finished */
    int maintenance_extra; /* resumed allowance, not a new ordinary opportunity */
    R2CIPreparedRecurrentReport recurrent;
    R2CIPreparedSourceReport source;
    R2CIPreparedClassificationReport classification;
    R2CIPreparedKnowledgeLaneReport knowledge;
    R2CIPreparedMaintenanceReport maintenance;
    R2CIPreparedCueReport comparisons;
} R2CIPreparedSchedulerReport;

static inline int r2_ci_prepared_scheduler_init(R2CIPreparedConnections *p,const size_t quota[5],
    const R2EvidenceGeneration *claim_owner,R2CIPreparedScheduler *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedScheduler){0};
    return r2_ci_prepared_recurrent_init(p,quota,claim_owner,&out->core);
}
/* The caller retains the original native directory flock throughout
 * the open/step/close lifetime. Re-read its published witness before
 * deriving the same boot-scoped claim identity as the legacy owner. */
static inline int r2_ci_prepared_scheduler_init_locked(R2CIPreparedConnections *p,const size_t quota[5],
    int locked_dir,R2CIPreparedScheduler *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedScheduler){0};
    if(!r2_ci_prepared_aux_connections(p) || locked_dir<0) return -1;
    R2CICoordinator saved={0},expected=r2_ci_prepared_extended_binding(&p->manifest);
    R2EvidenceGeneration owner={0};
    if(r2_ci_native_set_read(locked_dir,&saved)!=1 || !r2_ci_coordinator_same(&saved,&expected) ||
        r2_ci_scheduler_lock_identity(locked_dir,&owner)) return -1;
    return r2_ci_prepared_scheduler_init(p,quota,&owner,out);
}
static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_source_status(R2CIPreparedSourceLaneStatus n)
{
    switch(n) {
    case R2_CI_PREPARED_SOURCE_LANE_IDLE:return R2_CI_PREPARED_TICK_IDLE;
    case R2_CI_PREPARED_SOURCE_LANE_PROGRESS:return R2_CI_PREPARED_TICK_PROGRESS;
    case R2_CI_PREPARED_SOURCE_LANE_YIELDED:return R2_CI_PREPARED_TICK_YIELDED;
    case R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED:return R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
    default:return R2_CI_PREPARED_TICK_BLOCKED;
    }
}
static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_extended(R2CIPreparedConnections *p,
    R2CIPreparedScheduler *s,R2CISourceReader read,void *native,R2CIYield yield,void *yield_ctx,
    R2CIPreparedSchedulerReport *out,int resume_only)
{
    R2CIPreparedExtendedLaneStatus n=resume_only?
        r2_ci_prepared_extended_pool_resume(p,s->core.quota,&s->extended,read,native,yield,yield_ctx,&out->receipt):
        r2_ci_prepared_extended_pool_next(p,s->core.quota,&s->extended,read,native,yield,yield_ctx,&out->receipt);
    out->semantic=n;
    if(out->receipt)
        out->extended_progress=n==R2_CI_PREPARED_EXT_LANE_STAGE || n==R2_CI_PREPARED_EXT_LANE_FRESH?1:-1;
    switch(n) {
    case R2_CI_PREPARED_EXT_LANE_IDLE:return R2_CI_PREPARED_TICK_IDLE;
    case R2_CI_PREPARED_EXT_LANE_STAGE:case R2_CI_PREPARED_EXT_LANE_FRESH:
    case R2_CI_PREPARED_EXT_LANE_APPLIED:case R2_CI_PREPARED_EXT_LANE_OBSOLETE:return R2_CI_PREPARED_TICK_PROGRESS;
    case R2_CI_PREPARED_EXT_LANE_YIELDED:return R2_CI_PREPARED_TICK_YIELDED;
    case R2_CI_PREPARED_EXT_LANE_RECOVERY_REQUIRED:return R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
    default:return R2_CI_PREPARED_TICK_BLOCKED;
    }
}
static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_knowledge(R2CIPreparedConnections *p,
    R2CIPreparedScheduler *s,R2CISourceReader read,void *native,R2CIYield yield,void *yield_ctx,
    R2CIPreparedSchedulerReport *out)
{
    R2CIPreparedKnowledgeLaneStatus n=r2_ci_prepared_knowledge_lane_next(p,s->core.quota,&s->knowledge,&s->sweep,
        read,native,yield,yield_ctx,&out->knowledge);
    out->receipt=out->knowledge.receipt;out->semantic=n;
    switch(n) {
    case R2_CI_PREPARED_KLANE_IDLE:return R2_CI_PREPARED_TICK_IDLE;
    case R2_CI_PREPARED_KLANE_PROGRESS:case R2_CI_PREPARED_KLANE_SWEEP_ADVANCED:return R2_CI_PREPARED_TICK_PROGRESS;
    case R2_CI_PREPARED_KLANE_YIELDED:return R2_CI_PREPARED_TICK_YIELDED;
    case R2_CI_PREPARED_KLANE_RECOVERY_REQUIRED:return R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
    default:return R2_CI_PREPARED_TICK_BLOCKED;
    }
}
/* Original six intent opportunities, with bounded/extended knowledge
 * sharing the fourth. No fallback after a receipt has been examined. */
static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_intent(R2CIPreparedConnections *p,
    R2CIPreparedScheduler *s,R2CISourceReader read,void *native,int64_t now,R2CIYield yield,void *yield_ctx,
    R2CIPreparedSchedulerReport *out)
{
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_TICK_YIELDED;
    unsigned lane=s->intent_lane+1;out->intent_lane=lane;
    R2CIPreparedTickStatus rc=R2_CI_PREPARED_TICK_BLOCKED;
    if(lane==1) {
        R2CIPreparedClassificationStatus n=r2_ci_prepared_classification_next(p,s->core.quota,&s->classification,
            read,native,yield,yield_ctx,&out->classification);
        out->semantic=n;out->receipt=out->classification.receipt;
        rc=n==R2_CI_PREPARED_CLASS_IDLE?R2_CI_PREPARED_TICK_IDLE:
            n==R2_CI_PREPARED_CLASS_PROGRESS?R2_CI_PREPARED_TICK_PROGRESS:
            n==R2_CI_PREPARED_CLASS_YIELDED?R2_CI_PREPARED_TICK_YIELDED:
            n==R2_CI_PREPARED_CLASS_RECOVERY_REQUIRED?R2_CI_PREPARED_TICK_RECOVERY_REQUIRED:R2_CI_PREPARED_TICK_BLOCKED;
    } else if(lane==2 || lane==3 || lane==6) {
        R2CIPreparedMaintenanceLane which=lane==2?R2_CI_PREPARED_MAINT_CANDIDATE:
            lane==3?R2_CI_PREPARED_MAINT_HISTORY:R2_CI_PREPARED_MAINT_INVENTORY;
        R2CIPreparedMaintenanceStatus n=r2_ci_prepared_maintenance_next(p,s->core.quota,&s->maintenance,which,
            now,read,native,yield,yield_ctx,&out->maintenance);
        out->semantic=n;out->receipt=out->maintenance.candidate;
        rc=n==R2_CI_PREPARED_MAINT_IDLE?R2_CI_PREPARED_TICK_IDLE:
            n==R2_CI_PREPARED_MAINT_PROGRESS || n==R2_CI_PREPARED_MAINT_COMPLETE?R2_CI_PREPARED_TICK_PROGRESS:
            n==R2_CI_PREPARED_MAINT_YIELDED?R2_CI_PREPARED_TICK_YIELDED:
            n==R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED?R2_CI_PREPARED_TICK_RECOVERY_REQUIRED:R2_CI_PREPARED_TICK_BLOCKED;
    } else if(lane==4) {
        R2CIPreparedReasonVisitCursor cursor=s->knowledge;
        R2CIPreparedReasonVisitCursor ext_cursor=s->extended.visit;
        int first=s->extended_first;
        rc=first?r2_ci_prepared_scheduler_extended(p,s,read,native,yield,yield_ctx,out,0):
            r2_ci_prepared_scheduler_knowledge(p,s,read,native,yield,yield_ctx,out);
        if(rc==R2_CI_PREPARED_TICK_IDLE && !out->receipt) {
            if(first) s->observation.probes.extended_fallback++;
            else s->observation.probes.knowledge_fallback++;
            rc=first?r2_ci_prepared_scheduler_knowledge(p,s,read,native,yield,yield_ctx,out):
                r2_ci_prepared_scheduler_extended(p,s,read,native,yield,yield_ctx,out,0);
        }
        /* The first lane may have completed only an empty identity
           round before the fallback hit recovery. Preserve both cursors
           on interruption; active sweep/flight ownership stays local. */
        if(rc==R2_CI_PREPARED_TICK_YIELDED || rc==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED) {
            s->knowledge=cursor;s->extended.visit=ext_cursor;
        } else s->extended_first=!first;
    } else if(lane==5) {
        R2CIPreparedCueStatus n=r2_ci_prepared_cue_reconcile_using(p,read,native,yield,yield_ctx,&out->comparisons);
        out->semantic=n;out->receipt=out->comparisons.report.candidate;
        rc=n==R2_CI_PREPARED_CUE_IDLE?R2_CI_PREPARED_TICK_IDLE:
            n==R2_CI_PREPARED_CUE_PROGRESS?R2_CI_PREPARED_TICK_PROGRESS:
            n==R2_CI_PREPARED_CUE_YIELDED?R2_CI_PREPARED_TICK_YIELDED:
            n==R2_CI_PREPARED_CUE_RECOVERY_REQUIRED?R2_CI_PREPARED_TICK_RECOVERY_REQUIRED:R2_CI_PREPARED_TICK_BLOCKED;
    } else return R2_CI_PREPARED_TICK_ERROR;
    if(!r2_ci_prepared_aux_connections(p)) rc=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
    if(rc!=R2_CI_PREPARED_TICK_YIELDED && rc!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED)
        s->intent_lane=lane==6?0:lane;
    return rc;
}

/* Match original feed/intent opportunity cadence. One normal recurrent
 * unit advances counters. Projection recovery, explicit source units,
 * and optional active extended delivery do not consume those counters. */
static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_step_mode(R2CIPreparedConnections *p,
    R2CIPreparedScheduler *s,R2CIBoundsReader bounds,R2CISourceReader read,R2CISourceReader discovery,
    void *native,int64_t now,unsigned feed_interval,size_t limit,R2CIYield yield,void *yield_ctx,
    int host_interleave,R2CIPreparedSchedulerReport *out)
{
    if(!out) return R2_CI_PREPARED_TICK_ERROR;
    *out=(R2CIPreparedSchedulerReport){.status=R2_CI_PREPARED_TICK_ERROR};
    if(!s || !bounds || !read || now<0 || !feed_interval || !limit ||
        limit>R2_CI_THREAD_PAGE_MAX || limit>R2_CI_TRIGGER_PAGE_MAX || s->intent_lane>=6 ||
        (s->recent_due!=0 && s->recent_due!=1) || (s->extended_due!=0 && s->extended_due!=1) ||
        (s->extended_first!=0 && s->extended_first!=1) ||
        (host_interleave!=0 && host_interleave!=1) ||
        (s->host_source_due!=0 && s->host_source_due!=1) ||
        (s->host_burst_due!=0 && s->host_burst_due!=1) ||
        s->host_recent_maintenance_left>2 ||
        r2_ci_prepared_extended_pool_active(&s->extended)<0 ||
        !r2_ci_prepared_source_state_valid(&s->core.source) ||
        !r2_ci_prepared_recurrent_bound(p,&s->core)) return out->status;
    if(yield && yield(yield_ctx)) return out->status=R2_CI_PREPARED_TICK_YIELDED;
    if(!host_interleave || s->core.recurrent.recent_queue_work || !s->core.recurrent.pair_maintenance)
        s->host_recent_maintenance_left=0;
    const int feed_due=!s->core.source.attached && !s->ticks_until_feed;
    const int recent_due=s->recent_due && (s->core.source.attached || s->core.source.recent.id);
    const int extended_due=!s->core.host_reasoning_disabled && s->extended_due;
    const int intent_due=!s->core.host_reasoning_disabled && !s->ticks_until_intent;
    const int gap_due=!s->ticks_until_gap;
    /* A burst credit is not the original maintenance credit. Cancel it
     * before it can suppress delivery or dispatch across observed debt. */
    if(host_interleave && (!s->core.source.recent.id ||
        s->core.source.recent.after!=s->core.source.recent.through ||
        s->core.recurrent.recent_queue_work || s->core.host_reasoning_disabled ||
        !s->core.recurrent.selection.thread ||
        s->core.recurrent.selection.result!=R2_CI_CONCEPT_REFRESH_PROGRESS))
        s->host_burst_due=0;
    const int delivery_due=host_interleave && !s->core.host_reasoning_disabled &&
        s->host_delivery_due && !s->core.recurrent.recent_queue_work &&
        !s->host_source_due && !s->host_burst_due;
    const int outer_visit=delivery_due || feed_due || recent_due || extended_due || intent_due || gap_due;
    R2CIPreparedTickStatus rc;
    /* The recurrent owner already checks projection before using any
     * role. Probe here only when an outer lane can run before it. */
    if(outer_visit) {
        rc=r2_ci_prepared_recurrent_projection(p,yield,yield_ctx,&out->recurrent);
        if(rc!=R2_CI_PREPARED_TICK_IDLE) {
            out->lane=R2_CI_PREPARED_SCHED_PROJECTION;return out->status=rc;
        }
        s->observation.probes.projection_idle++;
    }
    R2CICoordinator *owner=&s->core.recurrent.maintenance;
    if(feed_due) {
        out->lane=R2_CI_PREPARED_SCHED_FEED;
        rc=r2_ci_prepared_scheduler_source_status(r2_ci_prepared_source_feed(p,owner,&s->core.source,
            bounds,native,yield,yield_ctx,&out->source));
        if(!r2_ci_prepared_aux_connections(p)) rc=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
        if(rc!=R2_CI_PREPARED_TICK_YIELDED && rc!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED)
            s->ticks_until_feed=feed_interval;
        return out->status=rc;
    }
    if(recent_due) {
        out->lane=R2_CI_PREPARED_SCHED_RECENT;
        rc=r2_ci_prepared_scheduler_source_status(r2_ci_prepared_source_recent(p,owner,&s->core.source,
            bounds,read,discovery,native,yield,yield_ctx,&out->source));
        if(!r2_ci_prepared_aux_connections(p)) rc=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
        if(rc==R2_CI_PREPARED_TICK_PROGRESS && out->source.recent_offered) {
            /* Re-observing an exact terminal ACK creates no new queue
             * debt. Never clear an earlier genuine credit, and preserve
             * the unscanned recent suffix and all ordinary priorities. */
            if(!host_interleave || !out->source.recent_acknowledged)
                s->core.recurrent.recent_queue_work=1;
            s->host_recent_maintenance_left=0;
        }
        if(rc!=R2_CI_PREPARED_TICK_YIELDED && rc!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED) s->recent_due=0;
        if(rc!=R2_CI_PREPARED_TICK_IDLE) return out->status=rc;
        s->observation.probes.recent_idle++;
    }
    if(extended_due) {
        int active=r2_ci_prepared_extended_pool_active(&s->extended);
        if(active<0) return out->status;
        if(active) {
            out->lane=R2_CI_PREPARED_SCHED_EXTENDED;
            rc=r2_ci_prepared_scheduler_extended(p,s,read,native,yield,yield_ctx,out,1);
            if(!r2_ci_prepared_aux_connections(p)) rc=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
            if(rc!=R2_CI_PREPARED_TICK_YIELDED && rc!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED) s->extended_due=0;
            return out->status=rc;
        }
        s->extended_due=0;
        s->observation.probes.resume_empty++;
    }
    int idle_gap_probe=0;
    if(gap_due) {
        out->lane=R2_CI_PREPARED_SCHED_GAP;
        rc=r2_ci_prepared_scheduler_source_status(r2_ci_prepared_source_gap(p,owner,&s->core.source,
            bounds,read,native,yield,yield_ctx,&out->source));
        if(!r2_ci_prepared_aux_connections(p)) rc=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
        if(rc!=R2_CI_PREPARED_TICK_YIELDED && rc!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED)
            s->ticks_until_gap=feed_interval;
        if(rc!=R2_CI_PREPARED_TICK_IDLE) return out->status=rc;
        idle_gap_probe=1;
        s->observation.probes.gap_idle++;
    }
    if(intent_due) {
        out->lane=R2_CI_PREPARED_SCHED_INTENT;
        rc=r2_ci_prepared_scheduler_intent(p,s,read,native,now,yield,yield_ctx,out);
        if((rc==R2_CI_PREPARED_TICK_YIELDED || rc==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED) && idle_gap_probe) s->ticks_until_gap=0;
        if(rc!=R2_CI_PREPARED_TICK_YIELDED && rc!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED)
            s->ticks_until_intent=4;
        if(host_interleave && out->extended_progress>0 && rc==R2_CI_PREPARED_TICK_PROGRESS)
            s->host_delivery_left=2;
        return out->status=rc;
    }
    /* Stage through the original finite pool only after all outer
     * priorities and projection. One empty discovery round may precede
     * the next stage. Each extra visit costs an ordinary recurrent turn. */
    if(delivery_due) {
        out->lane=R2_CI_PREPARED_SCHED_EXTENDED;
        rc=r2_ci_prepared_scheduler_extended(p,s,read,native,yield,yield_ctx,out,0);
        if(!r2_ci_prepared_aux_connections(p)) rc=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
        if(rc==R2_CI_PREPARED_TICK_YIELDED || rc==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED) {
            if(idle_gap_probe) s->ticks_until_gap=0;
        } else {
            s->host_delivery_due=0;
            if(rc==R2_CI_PREPARED_TICK_PROGRESS && out->extended_progress>0) s->host_delivery_left=2;
            else if(rc!=R2_CI_PREPARED_TICK_IDLE || out->receipt) s->host_delivery_left=0;
            else if(s->host_delivery_left) s->host_delivery_left--;
        }
        return out->status=rc;
    }
    out->lane=R2_CI_PREPARED_SCHED_RECURRENT;
    /* All existing outer priorities have already had their opportunity.
     * The extra visit still runs the recurrent projection preflight and
     * the same bounded source owner, without consuming the ordinary cursor. */
    R2CIRecurrent *r=&s->core.recurrent;
    const int pending=!s->core.host_reasoning_disabled && r->selection.thread &&
        r->selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS;
    if(host_interleave && !pending) s->host_source_due=s->host_burst_due=0;
    const int extra_source=host_interleave && (s->host_source_due || s->host_burst_due) && pending &&
        r->next!=R2_CI_RECURRENT_CONCEPT_SOURCE;
    /* A saved continuation can earn one normal cursor discovery after
     * ordinary service. Do not select a particular thread or rewind a page. */
    const int discover=host_interleave && s->host_discovery_wait==2 &&
        !s->core.host_reasoning_disabled && !r->selection.thread && r->concept_enabled &&
        !r->recent_queue_work && r->next!=R2_CI_RECURRENT_CONCEPT &&
        r->next!=R2_CI_RECURRENT_CONCEPT_SOURCE;
    /* The split's projection boundary can truncate the original four-unit
     * recent maintenance allowance after its first pair. Complete only
     * that unspent allowance on a later dispatch, after outer priorities
     * and independently authenticated projection recovery. Never advance
     * an ordinary cursor, issue another source/delivery credit or replenish
     * this remainder from itself. A new recent admission supersedes it. */
    if(host_interleave && s->host_recent_maintenance_left && !s->host_source_due &&
        !s->host_burst_due && !discover && r->next!=R2_CI_RECURRENT_MAINTENANCE) {
        rc=r2_ci_prepared_recurrent_projection(p,yield,yield_ctx,&out->recurrent);
        if(rc!=R2_CI_PREPARED_TICK_IDLE) {
            out->recurrent.projection_only=1;out->lane=R2_CI_PREPARED_SCHED_PROJECTION;
            if(idle_gap_probe && (rc==R2_CI_PREPARED_TICK_YIELDED || rc==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED))
                s->ticks_until_gap=0;
            if(rc!=R2_CI_PREPARED_TICK_PROGRESS && rc!=R2_CI_PREPARED_TICK_YIELDED)
                s->host_recent_maintenance_left=0;
            return out->status=rc;
        }
        if(yield && yield(yield_ctx)) {
            if(idle_gap_probe) s->ticks_until_gap=0;
            return out->status=R2_CI_PREPARED_TICK_YIELDED;
        }
        out->maintenance_extra=1;out->recurrent.step.lane=R2_CI_RECURRENT_MAINTENANCE;
        unsigned budget=s->host_recent_maintenance_left;
        rc=r2_ci_prepared_recurrent_maintenance_budgeted(p,&s->core,read,native,yield,yield_ctx,&out->recurrent,budget);
        size_t used=out->recurrent.step.page.maintenance.attempted;
        if(!r2_ci_prepared_aux_connections(p)) rc=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
        if(idle_gap_probe && (rc==R2_CI_PREPARED_TICK_YIELDED || rc==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED))
            s->ticks_until_gap=0;
        if(rc==R2_CI_PREPARED_TICK_YIELDED && !used) return out->status=rc;
        s->host_recent_maintenance_left=rc==R2_CI_PREPARED_TICK_PROGRESS &&
            !out->recurrent.step.page.maintenance.yielded && out->recurrent.maintenance_projection_wait && used<budget?
            budget-(unsigned)used:0;
        out->recurrent.step.status=rc==R2_CI_PREPARED_TICK_PROGRESS?R2_CI_RECURRENT_PROGRESS:
            rc==R2_CI_PREPARED_TICK_IDLE?R2_CI_RECURRENT_IDLE:
            rc==R2_CI_PREPARED_TICK_YIELDED?R2_CI_RECURRENT_YIELDED:R2_CI_RECURRENT_BLOCKED;
        return out->status=rc;
    }
    const int recent_budget=host_interleave && !extra_source && !discover && r->next==R2_CI_RECURRENT_MAINTENANCE &&
        r->recent_queue_work && r->pair_maintenance;
    if(host_interleave && r->next==R2_CI_RECURRENT_MAINTENANCE && !extra_source && !discover)
        s->host_recent_maintenance_left=0;
    rc=r2_ci_prepared_recurrent_dispatch(p,&s->core,read,discovery,native,now,limit,yield,yield_ctx,
        discover?2:extra_source,&out->recurrent);
    if(discover && !out->recurrent.projection_only && rc!=R2_CI_PREPARED_TICK_YIELDED &&
        rc!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED) s->host_discovery_wait=0;
    if((rc==R2_CI_PREPARED_TICK_YIELDED || rc==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED) && idle_gap_probe) s->ticks_until_gap=0;
    if(out->recurrent.projection_only) {out->lane=R2_CI_PREPARED_SCHED_PROJECTION;return out->status=rc;}
    if(!outer_visit && out->recurrent.step.lane) s->observation.probes.projection_idle++;
    if(rc==R2_CI_PREPARED_TICK_YIELDED || rc==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED || rc==R2_CI_PREPARED_TICK_ERROR)
        return out->status=rc;
    R2CIRecurrentLane lane=out->recurrent.step.lane;
    if(recent_budget && lane==R2_CI_RECURRENT_MAINTENANCE && rc==R2_CI_PREPARED_TICK_PROGRESS &&
        out->recurrent.maintenance_projection_wait && !out->recurrent.step.page.maintenance.yielded &&
        out->recurrent.step.page.maintenance.attempted>=2 && out->recurrent.step.page.maintenance.attempted<4)
        s->host_recent_maintenance_left=4-(unsigned)out->recurrent.step.page.maintenance.attempted;
    /* A real ordinary maintenance visit earns at most one extra source
     * unit. A projection-only result or a yield never spends that credit.
     * The original detached schedule and ordinary cursor stay unchanged. */
    if(host_interleave) {
        if(s->host_delivery_left && lane && lane!=R2_CI_RECURRENT_CONCEPT_SOURCE &&
            (rc==R2_CI_PREPARED_TICK_PROGRESS || rc==R2_CI_PREPARED_TICK_IDLE))
            s->host_delivery_due=1;
        if(lane==R2_CI_RECURRENT_CONCEPT_SOURCE) s->host_source_due=s->host_burst_due=0;
        else if(lane==R2_CI_RECURRENT_MAINTENANCE && rc==R2_CI_PREPARED_TICK_PROGRESS &&
            !s->core.host_reasoning_disabled && r->selection.thread &&
            r->selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS) s->host_source_due=1;
    }
    if(lane==R2_CI_RECURRENT_SOURCE || (lane==R2_CI_RECURRENT_PROSPECTIVE && !s->core.source.attached))
        s->recent_due=s->core.source.attached || s->core.source.recent.id;
    if(!s->core.host_reasoning_disabled && lane==R2_CI_RECURRENT_MAINTENANCE) {
        int active=r2_ci_prepared_extended_pool_active(&s->extended);
        if(active<0) return out->status=R2_CI_PREPARED_TICK_ERROR;
        s->extended_due=active;
    }
    /* Earned extra source/discovery visits do not advance the ordinary
     * rotation. Keep the feed, gap and intent countdowns on that rotation. */
    if(!extra_source && !discover) {
        if(s->ticks_until_feed) s->ticks_until_feed--;
        if(s->ticks_until_gap) s->ticks_until_gap--;
        if(s->ticks_until_intent) s->ticks_until_intent--;
    }
    return out->status=rc;
}

/* Preserve the detached scheduler API and its original lane order. */
static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_step(R2CIPreparedConnections *p,
    R2CIPreparedScheduler *s,R2CIBoundsReader bounds,R2CISourceReader read,R2CISourceReader discovery,
    void *native,int64_t now,unsigned feed_interval,size_t limit,R2CIYield yield,void *yield_ctx,
    R2CIPreparedSchedulerReport *out)
{return r2_ci_prepared_scheduler_step_mode(p,s,bounds,read,discovery,native,now,feed_interval,limit,yield,yield_ctx,0,out);}

/* Optional inference opportunities stay outside scheduler_step. The
 * serialized caller owns the returned input and the existing model.
 * A missing/replaced selection is not authorization for another save. */
static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_formation_input_probed(R2CIPreparedConnections *p,
    R2CIPreparedScheduler *s,R2CISourceReader read,void *native,R2CIYield yield,void *yield_ctx,
    R2CIFormationProbe probe,void *probe_ctx,R2CIFormationInput *out,R2CIPreparedFormationLaneReport *report)
{
    if(!out || !report) return R2_CI_PREPARED_TICK_ERROR;
    *out=(R2CIFormationInput){0};*report=(R2CIPreparedFormationLaneReport){0};
    if(!s || s->core.host_reasoning_disabled || !read ||
        !r2_ci_prepared_recurrent_bound(p,&s->core)) return R2_CI_PREPARED_TICK_ERROR;
    R2CIPreparedFormationLaneStatus n=r2_ci_prepared_formation_next_probed(p,&s->formation,read,native,yield,yield_ctx,probe,probe_ctx,out,report);
    switch(n) {
    case R2_CI_PREPARED_LANE_CONTEXT_DEFERRED:return R2_CI_PREPARED_TICK_CONSUMED;
    case R2_CI_PREPARED_LANE_INPUT:return R2_CI_PREPARED_TICK_INPUT;
    case R2_CI_PREPARED_LANE_PROGRESS:return R2_CI_PREPARED_TICK_PROGRESS;
    case R2_CI_PREPARED_LANE_IDLE:return R2_CI_PREPARED_TICK_IDLE;
    case R2_CI_PREPARED_LANE_YIELDED:return R2_CI_PREPARED_TICK_YIELDED;
    case R2_CI_PREPARED_LANE_RECOVERY_REQUIRED:return R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
    default:return R2_CI_PREPARED_TICK_BLOCKED;
    }
}
static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_formation_input(R2CIPreparedConnections *p,
    R2CIPreparedScheduler *s,R2CISourceReader read,void *native,R2CIYield yield,void *yield_ctx,
    R2CIFormationInput *out,R2CIPreparedFormationLaneReport *report)
{return r2_ci_prepared_scheduler_formation_input_probed(p,s,read,native,yield,yield_ctx,NULL,NULL,out,report);}
static inline R2CIPreparedFormationStatus r2_ci_prepared_scheduler_formation_accept(R2CIPreparedConnections *p,
    R2CIPreparedScheduler *s,const R2CIFormationInput *input,const R2CIFormationDecision *decision,
    R2CISourceReader read,void *native,R2CIFormationResult *out)
{
    if(!out) return R2_CI_PREPARED_FORM_ERROR;
    *out=(R2CIFormationResult){0};
    if(!s || s->core.host_reasoning_disabled || !r2_ci_prepared_recurrent_bound(p,&s->core))
        return R2_CI_PREPARED_FORM_ERROR;
    return r2_ci_prepared_formation_accept(p,input,decision,read,native,out);
}

/* Original host consumes an attempted input collection even when no
 * admissible utterance exists or the selected evidence becomes stale.
 * Keep that distinct from durable gap progress, idle before collection,
 * and prepared projection recovery. Detached callers keep old statuses. */
static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_reasoning_outcome(
    R2CIRecurrent *r,R2CIPreparedReasonInputStatus n,int host_policy)
{
    if(n==R2_CI_PREPARED_REASON_INPUT_READY) return R2_CI_PREPARED_TICK_INPUT;
    if(n==R2_CI_PREPARED_REASON_INPUT_YIELDED) return R2_CI_PREPARED_TICK_YIELDED;
    if(n==R2_CI_PREPARED_REASON_INPUT_PENDING) return R2_CI_PREPARED_TICK_BLOCKED;
    if(n==R2_CI_PREPARED_REASON_INPUT_RECOVERY_REQUIRED) return R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
    r2_ci_recurrent_release_concept(r);
    if(n==R2_CI_PREPARED_REASON_INPUT_GAP_COMMITTED) return R2_CI_PREPARED_TICK_PROGRESS;
    if(host_policy && (n==R2_CI_PREPARED_REASON_INPUT_EMPTY ||
        n==R2_CI_PREPARED_REASON_INPUT_RETRY || n==R2_CI_PREPARED_REASON_INPUT_ERROR))
        return R2_CI_PREPARED_TICK_CONSUMED;
    return n==R2_CI_PREPARED_REASON_INPUT_EMPTY?R2_CI_PREPARED_TICK_IDLE:R2_CI_PREPARED_TICK_BLOCKED;
}

/* Host policy is opt-in: preserve original idle cadence, including bounded
 * audit/stage progress before the model interval, and do not reconsider a
 * stable waiting thread. Existing detached direct callers retain their policy. */
static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_reasoning_input_mode(R2CIPreparedConnections *p,
    R2CIPreparedScheduler *s,R2CISourceReader read,void *native,R2CIYield yield,void *yield_ctx,
    int host_policy,int model_due,R2CIReasoningInput *out)
{
    if(!out) return R2_CI_PREPARED_TICK_ERROR;
    *out=(R2CIReasoningInput){0};
    if(!s || s->core.host_reasoning_disabled || !read ||
        !r2_ci_prepared_recurrent_bound(p,&s->core)) return R2_CI_PREPARED_TICK_ERROR;
    R2CIConceptSelection *v=&s->core.recurrent.selection;
    if(!v->thread || v->result==R2_CI_CONCEPT_REFRESH_PROGRESS) return R2_CI_PREPARED_TICK_IDLE;
    if(v->result!=R2_CI_CONCEPT_REFRESH_COMPLETE) {
        if(host_policy) r2_ci_recurrent_release_concept(&s->core.recurrent);
        return R2_CI_PREPARED_TICK_IDLE;
    }
    if(yield && yield(yield_ctx)) return host_policy?R2_CI_PREPARED_TICK_IDLE:R2_CI_PREPARED_TICK_YIELDED;
    R2CIPreparedRecurrentReport projection={0};
    R2CIPreparedTickStatus recovery=r2_ci_prepared_recurrent_projection(p,yield,yield_ctx,&projection);
    if(recovery!=R2_CI_PREPARED_TICK_IDLE) return recovery;
    s->observation.probes.reasoning_projection_idle++;
    R2CIConceptContinuation continuation={0};
    const int stage_candidate=v->extended.progress.session.start && !v->extended.next.ref &&
        !v->extended.progress.gaps && !v->extended.progress.deferred;
    const int host_build=host_policy && stage_candidate &&
        v->extended.progress.done==v->extended.progress.session.total;
    R2CIPreparedExtendedBuildStatus host_result=R2_CI_PREPARED_EXT_BUILD_WAIT;
    if(host_build) {
        /* A committed bounded audit/stage visit does not consume the
         * model continuation. The build owner already authenticates
         * the current cut, workspace binding, thread/version, pending
         * decisions and current review in its own transaction.
         * Do not open a second read-only preflight for that same unit.
         * WAIT/OFFER and non-recovery errors still pass the original
         * preflight before any model input or ordinary outcome. */
        R2CIExtendedOffer offer={0};
        const uint64_t started=r2_phase_g_stage_ns();
        const int64_t stage_version=v->version;
        r2_phase_g_stage_part="open";
        host_result=r2_ci_prepared_extended_build_step(p,s->core.quota,v->thread,v->version,
            yield,yield_ctx,&offer);
        const uint64_t finished=r2_phase_g_stage_ns();
        const int progress=host_result==R2_CI_PREPARED_EXT_BUILD_AUDIT || host_result==R2_CI_PREPARED_EXT_BUILD_STAGE;
        const int rotation=progress && r2_ci_concept_preparation_rotate(v);
        fprintf(stderr,"[R2 Stage Profile] version=%" PRId64 " part=%s rc=%d rotation=%d model_due=%d start_ns=%" PRIu64 " end_ns=%" PRIu64 "\n",
            stage_version,r2_phase_g_stage_part,(int)host_result,rotation,model_due,started,finished);
        if(progress) {
            if(rotation) r2_ci_recurrent_release_concept(&s->core.recurrent);
            return R2_CI_PREPARED_TICK_PROGRESS;
        }
        if(host_result==R2_CI_PREPARED_EXT_BUILD_YIELDED) return R2_CI_PREPARED_TICK_YIELDED;
        if(host_result==R2_CI_PREPARED_EXT_BUILD_RECOVERY_REQUIRED) return R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
    }
    if(host_policy) {
        R2CIPreparedReasonInputStatus checked=r2_ci_prepared_reasoning_preflight(p,s->core.quota,
            v->thread,v->version,&continuation);
        if(checked!=R2_CI_PREPARED_REASON_INPUT_READY) {
            if(checked==R2_CI_PREPARED_REASON_INPUT_RECOVERY_REQUIRED) return R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
            if(checked==R2_CI_PREPARED_REASON_INPUT_PENDING) return R2_CI_PREPARED_TICK_BLOCKED;
            r2_ci_recurrent_release_concept(&s->core.recurrent);return R2_CI_PREPARED_TICK_IDLE;
        }
        if(yield && yield(yield_ctx)) return R2_CI_PREPARED_TICK_IDLE;
    }
    /* The build owner independently verifies complete synthesis. The
       host must not collect a full reasoning plan just to check cadence.
       Keep detached callers' existing plan/offer gate. */
    if(stage_candidate) {
        int build=host_build;
        if(!host_policy) {
            R2CIReasoningInput metadata={0};
            R2CIPreparedReasoningPlan plan={.p=p,.quota=s->core.quota,.s=v,.input=&metadata};
            R2CIPreparedReasonInputStatus checked=r2_ci_prepared_reasoning_plan(&plan);
            if(checked!=R2_CI_PREPARED_REASON_INPUT_READY) {
                if(checked==R2_CI_PREPARED_REASON_INPUT_RECOVERY_REQUIRED) return R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
                if(checked==R2_CI_PREPARED_REASON_INPUT_PENDING) return R2_CI_PREPARED_TICK_BLOCKED;
                r2_ci_recurrent_release_concept(&s->core.recurrent);return R2_CI_PREPARED_TICK_BLOCKED;
            }
            build=metadata.extended_synthesis.last.through==metadata.extended.progress.session.total;
        }
        if(build) {
            R2CIExtendedOffer offer={0};
            R2CIPreparedExtendedBuildStatus b=host_policy?host_result:
                r2_ci_prepared_extended_build_step(p,s->core.quota,v->thread,v->version,yield,yield_ctx,&offer);
            if(b==R2_CI_PREPARED_EXT_BUILD_AUDIT || b==R2_CI_PREPARED_EXT_BUILD_STAGE)
                return R2_CI_PREPARED_TICK_PROGRESS;
            if(b==R2_CI_PREPARED_EXT_BUILD_YIELDED) return R2_CI_PREPARED_TICK_YIELDED;
            if(b==R2_CI_PREPARED_EXT_BUILD_RECOVERY_REQUIRED) return R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
            if(b==R2_CI_PREPARED_EXT_BUILD_STALE || b==R2_CI_PREPARED_EXT_BUILD_ERROR) {
                r2_ci_recurrent_release_concept(&s->core.recurrent);return R2_CI_PREPARED_TICK_BLOCKED;
            }
        }
    }
    if(host_policy && continuation.thread.stage>0 &&
        continuation.thread.state!=R2_CI_THREAD_SUSPENDED &&
        !continuation.checkpoint_changed && !continuation.review_changed) {
        r2_ci_recurrent_release_concept(&s->core.recurrent);return R2_CI_PREPARED_TICK_IDLE;
    }
    if(!model_due) return R2_CI_PREPARED_TICK_IDLE;
    if(yield && yield(yield_ctx)) return host_policy?R2_CI_PREPARED_TICK_IDLE:R2_CI_PREPARED_TICK_YIELDED;
    R2CIPreparedReasonInputStatus n=r2_ci_prepared_reasoning_input(p,s->core.quota,v,read,native,yield,yield_ctx,out);
    return r2_ci_prepared_scheduler_reasoning_outcome(&s->core.recurrent,n,host_policy);
}
static inline R2CIPreparedTickStatus r2_ci_prepared_scheduler_reasoning_input(R2CIPreparedConnections *p,
    R2CIPreparedScheduler *s,R2CISourceReader read,void *native,R2CIYield yield,void *yield_ctx,
    R2CIReasoningInput *out)
{return r2_ci_prepared_scheduler_reasoning_input_mode(p,s,read,native,yield,yield_ctx,0,1,out);}

static inline R2CIPreparedReasonSaveStatus r2_ci_prepared_scheduler_reasoning_accept(R2CIPreparedConnections *p,
    R2CIPreparedScheduler *s,const R2CIReasoningInput *in,struct json_object *response,
    R2CISourceReader read,void *native,R2CIYield yield,void *yield_ctx,R2CIThread *out)
{
    if(!out) return R2_CI_PREPARED_REASON_SAVE_ERROR;
    *out=(R2CIThread){0};
    if(!s || s->core.host_reasoning_disabled || !r2_ci_prepared_recurrent_bound(p,&s->core))
        return R2_CI_PREPARED_REASON_SAVE_ERROR;
    R2CIPreparedReasonSaveStatus n=r2_ci_prepared_reasoning_accept(p,s->core.quota,&s->core.recurrent.selection,
        in,response,read,native,yield,yield_ctx,out);
    if(n==R2_CI_PREPARED_REASON_SAVE_COMMITTED || n==R2_CI_PREPARED_REASON_SAVE_RETRY ||
        n==R2_CI_PREPARED_REASON_SAVE_ERROR || n==R2_CI_PREPARED_REASON_SAVE_RECOVERY_REQUIRED)
        r2_ci_recurrent_release_concept(&s->core.recurrent);
    return n;
}
#endif
