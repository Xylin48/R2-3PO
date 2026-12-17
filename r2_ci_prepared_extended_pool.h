#ifndef R2_CI_PREPARED_EXTENDED_POOL_H
#define R2_CI_PREPARED_EXTENDED_POOL_H
#include "r2_ci_prepared_extended_lane.h"

/* Only disposable freshness positions are retained. All four slots
 * share a single finite discovery round and the original receipt owner.
 * A staged, verified receipt occupies a slot even before its first
 * native observation. The shared query excludes every active ID. */
typedef struct {
    R2CIPreparedReasonVisitCursor visit;
    R2CIPreparedExtendedFlight slot[R2_CI_EXTENDED_FLIGHTS];
    unsigned next;
    int discover_first;
    uint64_t discovery_fallbacks;
} R2CIPreparedExtendedPool;

static inline int r2_ci_prepared_extended_pool_order(const R2CIPreparedExtendedPool *pool,
    int64_t ids[R2_CI_EXTENDED_FLIGHTS],unsigned *active,unsigned *free_slot)
{
    if(!pool || !ids || pool->visit.after<0 || pool->visit.through<pool->visit.after ||
        (pool->discover_first!=0 && pool->discover_first!=1)) return -1;
    for(unsigned i=0;i<R2_CI_EXTENDED_FLIGHTS;i++) {
        const R2CIPreparedExtendedFlight *f=&pool->slot[i];
        if(!r2_ci_prepared_extended_flight_valid(f) || f->visit.after || f->visit.through) return -1;
        ids[i]=f->active;
    }
    return r2_ci_reasoning_flight_order(ids,pool->next,active,free_slot);
}
static inline int r2_ci_prepared_extended_pool_active(const R2CIPreparedExtendedPool *pool)
{
    unsigned active,free_slot;int64_t ids[R2_CI_EXTENDED_FLIGHTS];
    if(r2_ci_prepared_extended_pool_order(pool,ids,&active,&free_slot)) return -1;
    return active<R2_CI_EXTENDED_FLIGHTS;
}
static inline R2CIPreparedExtendedLaneStatus r2_ci_prepared_extended_pool_resume(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedExtendedPool *pool,R2CISourceReader read,void *native,
    int (*yield)(void *),void *yield_context,int64_t *receipt)
{
    if(!receipt) return R2_CI_PREPARED_EXT_LANE_ERROR;
    *receipt=0;
    unsigned active,free_slot;int64_t ids[R2_CI_EXTENDED_FLIGHTS];
    if(!quota || !read || !r2_ci_prepared_aux_connections(p) ||
        r2_ci_prepared_extended_pool_order(pool,ids,&active,&free_slot)) return R2_CI_PREPARED_EXT_LANE_ERROR;
    if(active==R2_CI_EXTENDED_FLIGHTS) return R2_CI_PREPARED_EXT_LANE_IDLE;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_EXT_LANE_YIELDED;
    R2CIPreparedExtendedLaneStatus n=r2_ci_prepared_extended_flight_resume(p,quota,&pool->slot[active],read,native,yield,yield_context);
    if(n==R2_CI_PREPARED_EXT_LANE_YIELDED) return n;
    *receipt=ids[active];
    if(n!=R2_CI_PREPARED_EXT_LANE_RECOVERY_REQUIRED) pool->next=(active+1)%R2_CI_EXTENDED_FLIGHTS;
    return n;
}
static inline R2CIPreparedExtendedLaneStatus r2_ci_prepared_extended_pool_next(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedExtendedPool *pool,R2CISourceReader read,void *native,
    int (*yield)(void *),void *yield_context,int64_t *receipt)
{
    if(!receipt) return R2_CI_PREPARED_EXT_LANE_ERROR;
    *receipt=0;
    unsigned active,free_slot;int64_t ids[R2_CI_EXTENDED_FLIGHTS];
    if(!quota || !read || !r2_ci_prepared_aux_connections(p) ||
        r2_ci_prepared_extended_pool_order(pool,ids,&active,&free_slot)) return R2_CI_PREPARED_EXT_LANE_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_EXT_LANE_YIELDED;
    R2CIPreparedReasonVisitCursor previous=pool->visit;
    if(free_slot<R2_CI_EXTENDED_FLIGHTS && (active==R2_CI_EXTENDED_FLIGHTS || pool->discover_first)) {
        int64_t selected=0;
        R2CIPreparedReasonVisitStatus n=r2_ci_prepared_reason_visit_excluding(p,quota,R2_CI_REASON_VISIT_EXTENDED,
            &pool->visit,ids,yield,yield_context,&selected);
        switch(n) {
        case R2_CI_PREPARED_REASON_VISIT_SELECTED: {
            R2CIPreparedExtendedLaneStatus rc=r2_ci_prepared_extended_flight_stage(p,quota,&pool->slot[free_slot],
                selected,yield,yield_context);
            if(rc==R2_CI_PREPARED_EXT_LANE_YIELDED) {pool->visit=previous;return rc;}
            *receipt=selected;
            if(rc==R2_CI_PREPARED_EXT_LANE_RECOVERY_REQUIRED) pool->visit=previous;
            else pool->discover_first=0;
            return rc;
        }
        case R2_CI_PREPARED_REASON_VISIT_IDLE:
            if(active==R2_CI_EXTENDED_FLIGHTS) return R2_CI_PREPARED_EXT_LANE_IDLE;
            pool->discovery_fallbacks++;
            break;
        case R2_CI_PREPARED_REASON_VISIT_WAIT:return R2_CI_PREPARED_EXT_LANE_WAIT;
        case R2_CI_PREPARED_REASON_VISIT_YIELDED:return R2_CI_PREPARED_EXT_LANE_YIELDED;
        case R2_CI_PREPARED_REASON_VISIT_RECOVERY_REQUIRED:return R2_CI_PREPARED_EXT_LANE_RECOVERY_REQUIRED;
        default:return R2_CI_PREPARED_EXT_LANE_ERROR;
        }
    }
    R2CIPreparedExtendedLaneStatus rc=r2_ci_prepared_extended_pool_resume(p,quota,pool,read,native,yield,yield_context,receipt);
    /* An empty discovery round can reset its cursor before a resumed
       flight fails to release. Neither interrupted unit consumes it. */
    if(rc==R2_CI_PREPARED_EXT_LANE_YIELDED || rc==R2_CI_PREPARED_EXT_LANE_RECOVERY_REQUIRED) pool->visit=previous;
    else pool->discover_first=1;
    return rc;
}
#endif
