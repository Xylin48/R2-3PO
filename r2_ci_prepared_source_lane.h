#ifndef R2_CI_PREPARED_SOURCE_LANE_H
#define R2_CI_PREPARED_SOURCE_LANE_H
#include "r2_ci_prepared_turn_feed.h"
#include "r2_ci_prepared_read.h"
#include "r2_ci_scheduler_runtime.h"

/* Source scheduling owns only disposable attachment and recent window
 * positions. The original episodic feed, scan and gap records remain
 * authoritative. A recent visit never certifies historical coverage. */
typedef struct {
    int64_t attached;
    R2CITurnScan recent;
    int recent_manual;
} R2CIPreparedSourceState;
typedef enum {
    R2_CI_PREPARED_SOURCE_LANE_ERROR=-1,R2_CI_PREPARED_SOURCE_LANE_IDLE=0,
    R2_CI_PREPARED_SOURCE_LANE_PROGRESS,R2_CI_PREPARED_SOURCE_LANE_BLOCKED,
    R2_CI_PREPARED_SOURCE_LANE_YIELDED,R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED
} R2CIPreparedSourceLaneStatus;
typedef struct {
    R2CIFeedResult feed;
    R2CITurnScan scan;
    R2CIPreparedScanReport history;
    R2CITurnGapCursor gap;
    R2CITurnBridge admission;
    int bounds_status,recent_visited,recent_offered,gap_repaired;
    int recent_acknowledged; /* exact existing queue ACK and episode receipt; scheduling only */
} R2CIPreparedSourceReport;

typedef struct {
    R2CIPreparedConnections *p;
    const R2CICoordinator *owner;
    int64_t requested,selected;
    R2CITurnScan scan;
    int found,manual,cleanup,queue_attempted;
} R2CIPreparedSourceSnapshot;
static inline int r2_ci_prepared_source_snapshot_read(sqlite3 *index,void *context)
{
    R2CIPreparedSourceSnapshot *c=context;R2CIPreparedConnections *p=c->p;
    if(index!=p->knowledge || r2_ci_prepared_aux_source_tx(p->episodic,&p->manifest)) return -1;
    c->queue_attempted=1;
    int rc=sqlite3_exec(p->queue,"BEGIN;",NULL,NULL,NULL);
    if(rc!=SQLITE_OK) {
        if(r2_ci_prepared_aux_reservation_blocked(p->queue,rc)) c->queue_attempted=0;
        if(r2_ci_prepared_rollback_owned(p->queue)) c->cleanup=1;
        return -1;
    }
    rc=-1;
    if(r2_ci_prepared_queue_binding_proof_tx(p->queue,&p->manifest,&p->queue_integrity)) goto done;
    int n=r2_ci_turn_feed_selected_tx(p->episodic,&c->owner->queue,&c->selected);
    if(n<0) goto done;
    int64_t id=c->requested?c->requested:c->selected;
    if(!id) {rc=0;goto done;}
    c->manual=!n || id!=c->selected;
    if(r2_ci_turn_scan_mode(p->episodic,id,&c->owner->queue) ||
        r2_ci_turn_scan_read_using_tx(p->episodic,id,r2_ci_prepared_episodic_bound_tx,&p->manifest,&c->scan)!=1)
        goto done;
    c->found=1;rc=0;
done:
    if(r2_ci_prepared_rollback_owned(p->queue)) {
        p->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};c->cleanup=1;return -1;
    }
    return rc;
}
/* Returns 1 exact attached/selected scan, 0 absent, -1 failure,
 * -2 cleanup failure. The requested explicit scan never becomes feed. */
static inline int r2_ci_prepared_source_snapshot(R2CIPreparedConnections *p,const R2CICoordinator *owner,
    int64_t id,R2CITurnScan *out,int *manual)
{
    if(!out || !manual) return -1;
    *out=(R2CITurnScan){0};*manual=0;
    if(id<0 || !r2_ci_prepared_aux_connections(p) || !r2_ci_prepared_job_coordinator(p,owner)) return -1;
    R2CIPreparedSourceSnapshot c={.p=p,.owner=owner,.requested=id};
    int n=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_source_snapshot_read,&c);
    if(n || c.cleanup) {
        /* Source reservation refusal never enters the queue owner.
           Do not replace or discard its previously authenticated sample.
           Real queue/receipt errors and uncertain releases still clear it. */
        if(c.queue_attempted || n==-2 || c.cleanup)
            p->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};
        return n==-2 || c.cleanup?-2:-1;
    }
    if(c.found) {*out=c.scan;*manual=c.manual;}
    return c.found;
}
static inline int r2_ci_prepared_source_state_valid(const R2CIPreparedSourceState *s)
{
    return s && s->attached>=0 && s->recent.id>=0 && (s->recent_manual==0 || s->recent_manual==1) &&
        (s->recent.id?(s->recent.after>=0 && s->recent.through>=s->recent.after &&
            !s->recent.done && r2_evidence_generation_valid(&s->recent.generation)):!s->recent_manual);
}
static inline R2CIPreparedSourceLaneStatus r2_ci_prepared_source_preflight(R2CIPreparedConnections *p,
    const R2CICoordinator *owner,const R2CIPreparedSourceState *s,R2CIYield yield,void *yield_ctx)
{
    if(!r2_ci_prepared_source_state_valid(s) || !r2_ci_prepared_aux_connections(p) ||
        !r2_ci_prepared_job_coordinator(p,owner)) return R2_CI_PREPARED_SOURCE_LANE_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_SOURCE_LANE_YIELDED;
    R2CIPreparedOpenState open=r2_ci_prepared_connections_state(p);
    return open==R2_CI_PREPARED_OPEN_CURRENT?R2_CI_PREPARED_SOURCE_LANE_PROGRESS:
        open==R2_CI_PREPARED_OPEN_INVALID?(r2_ci_prepared_aux_connections(p)?R2_CI_PREPARED_SOURCE_LANE_ERROR:R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED):R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
}
static inline int r2_ci_prepared_source_bounds_valid(const R2EvidenceBounds *b)
{
    return b && b->owner==R2_EVIDENCE_LIFE_LOG && b->through>=0 && b->excluded_nonpositive>=0 &&
        r2_evidence_generation_valid(&b->generation);
}
static inline R2CIPreparedSourceLaneStatus r2_ci_prepared_source_attach_scan(R2CIPreparedConnections *p,
    const R2CICoordinator *owner,R2CIPreparedSourceState *s,int64_t id)
{
    if(id<=0 || !r2_ci_prepared_source_state_valid(s) || (s->attached && s->attached!=id))
        return R2_CI_PREPARED_SOURCE_LANE_ERROR;
    R2CITurnScan durable={0};int manual=0;
    int n=r2_ci_prepared_source_snapshot(p,owner,id,&durable,&manual);
    if(n!=1) return n==-2?R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED:R2_CI_PREPARED_SOURCE_LANE_ERROR;
    s->attached=id;return R2_CI_PREPARED_SOURCE_LANE_PROGRESS;
}

/* Read native bounds outside all derived transactions. Do not replace
 * an explicitly attached unfinished range. A newly selected feed is
 * durable before its disposable recent window is initialized. */
static inline R2CIPreparedSourceLaneStatus r2_ci_prepared_source_feed(R2CIPreparedConnections *p,
    const R2CICoordinator *owner,R2CIPreparedSourceState *s,R2CIBoundsReader bounds,void *native,
    R2CIYield yield,void *yield_ctx,R2CIPreparedSourceReport *out)
{
    if(!out || !bounds) return R2_CI_PREPARED_SOURCE_LANE_ERROR;
    *out=(R2CIPreparedSourceReport){0};
    R2CIPreparedSourceLaneStatus rc=r2_ci_prepared_source_preflight(p,owner,s,yield,yield_ctx);
    if(rc!=R2_CI_PREPARED_SOURCE_LANE_PROGRESS) return rc;
    if(s->attached) return R2_CI_PREPARED_SOURCE_LANE_IDLE;
    R2EvidenceBounds b={0};out->bounds_status=bounds(native,&b);
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_SOURCE_LANE_YIELDED;
    if(out->bounds_status || !r2_ci_prepared_source_bounds_valid(&b)) {
        out->feed=R2_CI_FEED_ERROR;return R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
    }
    if(s->recent.id) {
        if(memcmp(b.generation.bytes,s->recent.generation.bytes,16)) {
            out->feed=R2_CI_FEED_SOURCE_CHANGED;return R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
        }
        if(b.through<s->recent.through) {out->feed=R2_CI_FEED_REWOUND;return R2_CI_PREPARED_SOURCE_LANE_BLOCKED;}
    }
    int64_t scan=0;int recovery=0;
    out->feed=r2_ci_prepared_feed_select_checked(p,owner,&b,&scan,&recovery);
    if(recovery) return R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED;
    if(out->feed!=R2_CI_FEED_ATTACH && out->feed!=R2_CI_FEED_IDLE)
        return R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
    R2CITurnScan durable={0},recent={0};int manual=0;
    int n=r2_ci_prepared_source_snapshot(p,owner,scan,&durable,&manual);
    if(n!=1 || manual || (scan && scan!=durable.id) ||
        memcmp(durable.generation.bytes,b.generation.bytes,16) || durable.through>b.through ||
        r2_ci_turn_recent_anchor(&s->recent,s->recent_manual,&durable,0,&recent))
        return R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED;
    s->attached=scan;s->recent=recent;s->recent_manual=0;out->scan=durable;
    return R2_CI_PREPARED_SOURCE_LANE_PROGRESS;
}

static inline R2CIPreparedSourceLaneStatus r2_ci_prepared_source_history(R2CIPreparedConnections *p,
    const R2CICoordinator *owner,R2CIPreparedSourceState *s,R2CISourceReader read,R2CISourceReader discovery,
    void *native,R2CIYield yield,void *yield_ctx,R2CIPreparedSourceReport *out)
{
    if(!out || !read) return R2_CI_PREPARED_SOURCE_LANE_ERROR;
    *out=(R2CIPreparedSourceReport){0};
    R2CIPreparedSourceLaneStatus rc=r2_ci_prepared_source_preflight(p,owner,s,yield,yield_ctx);
    if(rc!=R2_CI_PREPARED_SOURCE_LANE_PROGRESS) return rc;
    if(!s->attached) return R2_CI_PREPARED_SOURCE_LANE_IDLE;
    int n=r2_ci_prepared_turn_scan_step(p,s->attached,read,discovery,native,&out->history);
    if(n<0 || n>1) return n==2?R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED:R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
    int manual=0;
    if(r2_ci_prepared_source_snapshot(p,owner,s->attached,&out->scan,&manual)!=1 ||
        out->scan.done!=(n==1)) return R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED;
    if(n==1) s->attached=0;
    return R2_CI_PREPARED_SOURCE_LANE_PROGRESS;
}

/* Recent supplemental work reuses the exact native observation and
 * queue admission callback, but never invokes scan_write/checkpoint. */
static inline R2CIPreparedSourceLaneStatus r2_ci_prepared_source_recent(R2CIPreparedConnections *p,
    const R2CICoordinator *owner,R2CIPreparedSourceState *s,R2CIBoundsReader bounds,
    R2CISourceReader read,R2CISourceReader discovery,void *native,R2CIYield yield,void *yield_ctx,
    R2CIPreparedSourceReport *out)
{
    if(!out || !bounds || !read) return R2_CI_PREPARED_SOURCE_LANE_ERROR;
    *out=(R2CIPreparedSourceReport){0};
    R2CIPreparedSourceLaneStatus rc=r2_ci_prepared_source_preflight(p,owner,s,yield,yield_ctx);
    if(rc!=R2_CI_PREPARED_SOURCE_LANE_PROGRESS) return rc;
    if(!s->attached && !s->recent.id) return R2_CI_PREPARED_SOURCE_LANE_IDLE;
    R2CITurnScan durable={0},current={0};int manual=0;
    int64_t id=s->attached?s->attached:0;
    int n=r2_ci_prepared_source_snapshot(p,owner,id,&durable,&manual);
    if(!n && s->recent.id) n=r2_ci_prepared_source_snapshot(p,owner,s->recent.id,&durable,&manual);
    if(n!=1 || r2_ci_turn_recent_anchor(&s->recent,s->recent_manual,&durable,manual,&current))
        return n==-2?R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED:R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
    if(current.after==current.through) {
        R2EvidenceBounds b={0};out->bounds_status=bounds(native,&b);
        if(yield && yield(yield_ctx)) return R2_CI_PREPARED_SOURCE_LANE_YIELDED;
        if(out->bounds_status || !r2_ci_prepared_source_bounds_valid(&b)) {
            out->feed=R2_CI_FEED_ERROR;return R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
        }
        if(memcmp(b.generation.bytes,current.generation.bytes,16)) {
            out->feed=R2_CI_FEED_SOURCE_CHANGED;return R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
        }
        if(b.through<current.through) {out->feed=R2_CI_FEED_REWOUND;return R2_CI_PREPARED_SOURCE_LANE_BLOCKED;}
        current.through=b.through;
    }
    if(current.after==current.through) {
        s->recent=current;s->recent_manual=manual;return R2_CI_PREPARED_SOURCE_LANE_IDLE;
    }
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_SOURCE_LANE_YIELDED;
    R2CIPreparedScanVisit visit={.p=p,.read=read,.context=native,.result=R2_CI_TURN_ERROR,.observe_ack=1};
    R2CITurnObservation observed={0};
    if(r2_ci_turn_scan_observe(p->episodic,&current,discovery?discovery:read,native,
        r2_ci_prepared_scan_visit,&visit,&observed)) {
        return visit.result==R2_CI_TURN_RETRY?R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED:R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
    }
    out->admission=visit.admitted;
    R2CITurnScan check={0};int again=0;
    n=r2_ci_prepared_source_snapshot(p,owner,current.id,&check,&again);
    if(n!=1 || again!=manual || check.id!=durable.id || check.after!=durable.after ||
        check.through!=durable.through || check.done!=durable.done ||
        memcmp(check.generation.bytes,durable.generation.bytes,16))
        return n==-2 || visit.admitted.job?R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED:R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
    current.after=observed.next;s->recent=current;s->recent_manual=manual;
    out->recent_visited=1;out->recent_offered=observed.visited_turn;out->scan=current;
    out->recent_acknowledged=observed.visited_turn && visit.acknowledged;
    return R2_CI_PREPARED_SOURCE_LANE_PROGRESS;
}

typedef struct {R2CIPreparedConnections *p;int pending;} R2CIPreparedGapDue;
static inline int r2_ci_prepared_gap_due_read(sqlite3 *index,void *context)
{
    R2CIPreparedGapDue *c=context;
    if(index!=c->p->knowledge || r2_ci_prepared_aux_source_tx(c->p->episodic,&c->p->manifest)) return -1;
    c->pending=r2_ci_turn_gap_pending(c->p->episodic);
    return c->pending<0?-1:0;
}

static inline R2CIPreparedSourceLaneStatus r2_ci_prepared_source_gap(R2CIPreparedConnections *p,
    const R2CICoordinator *owner,R2CIPreparedSourceState *s,R2CIBoundsReader bounds,R2CISourceReader read,
    void *native,R2CIYield yield,void *yield_ctx,R2CIPreparedSourceReport *out)
{
    if(!out || !bounds || !read) return R2_CI_PREPARED_SOURCE_LANE_ERROR;
    *out=(R2CIPreparedSourceReport){0};
    R2CIPreparedSourceLaneStatus rc=r2_ci_prepared_source_preflight(p,owner,s,yield,yield_ctx);
    if(rc!=R2_CI_PREPARED_SOURCE_LANE_PROGRESS) return rc;
    R2CIPreparedGapDue due={.p=p};
    int probe=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_gap_due_read,&due);
    if(probe) return probe==-2?R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED:R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
    if(!due.pending) return R2_CI_PREPARED_SOURCE_LANE_IDLE;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_SOURCE_LANE_YIELDED;
    R2EvidenceBounds b={0};out->bounds_status=bounds(native,&b);
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_SOURCE_LANE_YIELDED;
    if(out->bounds_status || !r2_ci_prepared_source_bounds_valid(&b)) {
        out->feed=R2_CI_FEED_ERROR;return R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
    }
    int n=r2_ci_prepared_gap_visit(p,owner,&b,&out->feed,&out->gap);
    if(n==-2) return R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED;
    if(n<0 || out->feed!=R2_CI_FEED_IDLE) return R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
    if(!n) return R2_CI_PREPARED_SOURCE_LANE_IDLE;
    /* The original bookmark has already committed. A yield does not
       reverse it; the pending gap remains eligible next finite round. */
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_SOURCE_LANE_PROGRESS;
    n=r2_ci_prepared_gap_repair(p,owner,&out->gap,&b,read,native,&out->admission);
    if(n==2) return R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED;
    if(n<0) return R2_CI_PREPARED_SOURCE_LANE_BLOCKED;
    out->gap_repaired=n==1;return R2_CI_PREPARED_SOURCE_LANE_PROGRESS;
}
#endif
