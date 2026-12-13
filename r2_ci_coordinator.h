#ifndef R2_CI_COORDINATOR_H
#define R2_CI_COORDINATOR_H
#include "r2_ci_delivery.h"
#include "r2_ci_workspace_handoff.h"

/* Cooperative deterministic maintenance only. The caller owns one serialized
 * worker and the three database connections. No inference, hardware actions,
 * timer, sleep, or autonomous task resumption. A unit count is not a time limit. */
#define R2_CI_TICK_MAX 32
#define R2_CI_LANE_DELIVERY 1u
#define R2_CI_LANE_CONSOLIDATION 2u
#define R2_CI_DEFERRED_INTERVAL 8u
typedef struct {
    R2EvidenceGeneration workspace,queue,target,journal;
    R2EvidenceGeneration claim_owner; /* held native core directory lock */
    unsigned next_lane;
    int64_t pending_after,pending_through; /* disposable visit round */
    int64_t claimed_after,claimed_through;
    int64_t deferred_after,deferred_through;
    unsigned deferred_wait;
    int replay_first,retry_deferred;
} R2CICoordinator;
typedef struct {
    size_t attempted,delivery_steps,acknowledged,deferred,superseded;
    unsigned idle,blocked;
    int yielded;
    int64_t failed_job;
    R2CIDeliveryFault delivery_fault;
} R2CITick;
typedef int (*R2CIYield)(void *context);

/* Bind each derived store in its own committed read snapshot. The
 * workspace and delivery cursor must belong to the same workspace
 * snapshot; the destination and journal tokens to the same index
 * snapshot. Never hold one store's transaction while opening another.
 * Optionally return the already validated workspace for source selection. */
static inline int r2_ci_coordinator_binding_snapshot(sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    R2CICoordinator *out,R2CIWorkspace *snapshot)
{
    if(snapshot) *snapshot=(R2CIWorkspace){0};
    if(!out) return -1;
    *out=(R2CICoordinator){0};R2CIWorkspace w={0};R2CIDelivery d={0};
    R2CICoordinator c={.next_lane=R2_CI_LANE_DELIVERY};R2EvidenceGeneration qtarget={0};
    if(!work || !queue || !index || work==queue || work==index || queue==index ||
        !sqlite3_get_autocommit(work) || !sqlite3_get_autocommit(queue) || !sqlite3_get_autocommit(index) ||
        !r2_ci_workspace_db_ready(work) || sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=!r2_ci_workspace_load_tx(work,&w) && !r2_ci_delivery_cursor_tx(work,&d);
    if(r2_ci_finish(work,ok)) return -1;
    if(r2_ci_queue_token(queue,&c.queue,&qtarget) ||
        sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    ok=!r2_ci_consolidation_token(index,&c.target) && !r2_ci_delivery_token(index,&c.journal) &&
        !memcmp(qtarget.bytes,c.target.bytes,16) && !memcmp(d.target.bytes,c.target.bytes,16) &&
        !memcmp(d.journal.bytes,c.journal.bytes,16);
    if(r2_ci_finish(index,ok)) return -1;
    c.workspace=w.store;
    if(snapshot) *snapshot=w;
    *out=c;return 0;
}
static inline int r2_ci_coordinator_binding(sqlite3 *work,sqlite3 *queue,sqlite3 *index,R2CICoordinator *out)
{
    return r2_ci_coordinator_binding_snapshot(work,queue,index,out,NULL);
}
static inline int r2_ci_coordinator_init(R2CICoordinator *out,sqlite3 *work,sqlite3 *queue,sqlite3 *index)
{
    if(!out) return -1;
    return r2_ci_coordinator_binding(work,queue,index,out);
}
static inline int r2_ci_coordinator_same(const R2CICoordinator *a,const R2CICoordinator *b)
{
    return !memcmp(a->workspace.bytes,b->workspace.bytes,16) && !memcmp(a->queue.bytes,b->queue.bytes,16) &&
        !memcmp(a->target.bytes,b->target.bytes,16) && !memcmp(a->journal.bytes,b->journal.bytes,16);
}

/* Select identity before validating or claiming its payload. A failed
 * pending row remains pending, but cannot pin subsequent visits. Freeze
 * the round's maximum ID; arrivals enter a later round. If the rest of
 * a captured range disappeared, start at most one new round here rather
 * than reporting idle while earlier pending work still exists.
 * This is a visit cursor, not an acknowledgment or a recovery policy.
 * The coordinator has already checked the serialized queue binding. */
static inline int r2_ci_coordinator_job_next_query(sqlite3 *queue,R2CIJobState state,
    int64_t *cursor_after,int64_t *cursor_through,int64_t *out)
{
    if(!queue || !out || !cursor_after || !cursor_through ||
        *cursor_after<0 || *cursor_through<*cursor_after ||
        (*cursor_through && *cursor_after==*cursor_through)) return -1;
    *out=0;
    int64_t after=*cursor_after,through=*cursor_through;
    for(int pass=0;pass<2;pass++) {
        if(!through) {
            const char *maximum=NULL;
            switch(state) {
            case R2_CI_JOB_PENDING: maximum="SELECT coalesce(max(id),0) FROM main.ci_job WHERE state=1;";break;
            case R2_CI_JOB_CLAIMED: maximum="SELECT coalesce(max(id),0) FROM main.ci_job WHERE state=2;";break;
            case R2_CI_JOB_DEFERRED: maximum="SELECT coalesce(max(id),0) FROM main.ci_job WHERE state=3;";break;
            default: return -1;
            }
            if(r2_ci_scalar(queue,maximum,&through) || through<0) return -1;
            if(!through) {*cursor_after=*cursor_through=0;return 0;}
        }
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(queue,"SELECT id FROM main.ci_job WHERE state=?1 AND id>?2 AND id<=?3 ORDER BY id LIMIT 1;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,state);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,after);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,through);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        int64_t id=0;
        if(rc==SQLITE_ROW) {
            id=sqlite3_column_int64(st,0);
            rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && id>after && id<=through?
                sqlite3_step(st):SQLITE_ERROR;
        }
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
        if(id) {
            *cursor_after=id<through?id:0;
            *cursor_through=id<through?through:0;
            *out=id;return 1;
        }
        after=through=0;
    }
    /* A fresh nonempty high-water range with no matching ID is not idle. */
    return -1;
}

static inline int r2_ci_coordinator_job_next(sqlite3 *queue,R2CIJobState state,
    int64_t *cursor_after,int64_t *cursor_through,int64_t *out)
{
    if(!queue || !sqlite3_get_autocommit(queue)) return -1;
    return r2_ci_coordinator_job_next_query(queue,state,cursor_after,cursor_through,out);
}
static inline int r2_ci_coordinator_pending_next(R2CICoordinator *c,sqlite3 *queue,int64_t *out)
{
    if(!c) return -1;
    return r2_ci_coordinator_job_next(queue,R2_CI_JOB_PENDING,&c->pending_after,&c->pending_through,out);
}

/* A tick alternates lanes, including when budget=1. Idle or blocked lanes
 * are not polled repeatedly in the same tick. A later tick may revisit them.
 * A bounded pass can acknowledge an interrupted claim whose destination
 * committed. The production scheduler opts into paced deferred retry.
 * A previously owned claim without a receipt still requires an exclusive
 * recovery decision.
 * Return 0 for a reported tick, -1 for invalid arguments/binding. Lane
 * failures are reported in blocked, not concealed by other lane progress.
 * The yield callback is checked before binding reads and between units;
 * it cannot interrupt an in-flight SQLite operation or source callback. */
static inline int r2_ci_coordinator_tick(R2CICoordinator *c,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    R2CISourceReader read,void *source,size_t budget,R2CIYield yield,void *yield_ctx,R2CITick *out)
{
    if(!out) return -1;
    *out=(R2CITick){0};
    if(!c || !read || !budget || budget>R2_CI_TICK_MAX ||
        (c->next_lane!=R2_CI_LANE_DELIVERY && c->next_lane!=R2_CI_LANE_CONSOLIDATION)) return -1;
    if(yield && yield(yield_ctx)) {out->yielded=1;return 0;}
    R2CICoordinator actual={0};
    if(r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(c,&actual)) return -1;
    int recheck_after_source=0;
    while(out->attempted<budget) {
        unsigned stopped=out->idle|out->blocked;
        if(stopped==(R2_CI_LANE_DELIVERY|R2_CI_LANE_CONSOLIDATION)) break;
        if(yield && yield(yield_ctx)) {out->yielded=1;break;}
        /* A native callback runs outside the index transaction. Before
           visiting another lane, recheck the complete coordinator; a
           prior valid commit is not permission to use a changed workspace. */
        if(recheck_after_source) {
            if(r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(c,&actual)) {
                out->blocked|=R2_CI_LANE_DELIVERY|R2_CI_LANE_CONSOLIDATION;
                break;
            }
            recheck_after_source=0;
        }
        unsigned lane=c->next_lane;
        if(stopped&lane) lane=lane==R2_CI_LANE_DELIVERY?R2_CI_LANE_CONSOLIDATION:R2_CI_LANE_DELIVERY;
        c->next_lane=lane==R2_CI_LANE_DELIVERY?R2_CI_LANE_CONSOLIDATION:R2_CI_LANE_DELIVERY;
        out->attempted++;
        if(lane==R2_CI_LANE_DELIVERY) {
            int rc=r2_ci_delivery_step_observed(work,index,&out->delivery_fault);
            if(rc<0) out->blocked|=lane;
            else if(!rc) out->idle|=lane;
            else out->delivery_steps++;
        } else {
            R2CIJob claimed={0};int64_t id=0;
            int replay=c->replay_first,selected=0;
            R2CIJobState expected=R2_CI_JOB_PENDING;
            if(c->retry_deferred) {
                if(c->deferred_wait) c->deferred_wait--;
                else {
                    c->deferred_wait=R2_CI_DEFERRED_INTERVAL-1;
                    selected=r2_ci_coordinator_job_next(queue,R2_CI_JOB_DEFERRED,
                        &c->deferred_after,&c->deferred_through,&id);
                    if(selected>0) {expected=R2_CI_JOB_DEFERRED;replay=0;}
                }
            }
            /* Give pending and committed-claim replay each a turn under
               backlog. A due deferred visit uses at most one opportunity. */
            if(!selected) c->replay_first=!replay;
            for(int visit=0;!selected && visit<2;visit++) {
                selected=replay?r2_ci_coordinator_job_next(queue,R2_CI_JOB_CLAIMED,
                    &c->claimed_after,&c->claimed_through,&id):
                    r2_ci_coordinator_pending_next(c,queue,&id);
                if(selected) break;
                replay=!replay;
            }
            if(selected<0) {out->blocked|=lane;continue;}
            if(!selected) {out->idle|=lane;continue;}
            if(replay) {
                int found=r2_ci_job_read(queue,id,&claimed);
                if(found==1 && (memcmp(claimed.queue.bytes,c->queue.bytes,16) ||
                    memcmp(claimed.target.bytes,c->target.bytes,16))) found=-1;
                int rc=0;
                if(found==1 && claimed.state==R2_CI_JOB_CLAIMED)
                    rc=r2_ci_job_replay_ack_checked(queue,index,&claimed,r2_ci_delivery_journal_bound,&c->journal);
                if(rc==0 && found==1 && claimed.state==R2_CI_JOB_CLAIMED &&
                    r2_evidence_generation_valid(&c->claim_owner)) {
                    int owned=r2_ci_job_owner_tx(queue,id,claimed.attempt,&c->claim_owner,0);
                    if(owned==1) {
                        int released=r2_ci_job_transition_owned(queue,&claimed,R2_CI_JOB_DEFERRED,0,NULL,&c->claim_owner);
                        if(!released) {out->deferred++;continue;}
                        if(released<0) rc=-1;
                    } else if(owned<0) rc=-1;
                }
                if(found<0 || rc<0) {out->blocked|=lane;out->failed_job=id;}
                else if(rc) out->acknowledged++;
                else out->idle|=lane;
                continue;
            }
            const R2EvidenceGeneration *owner=r2_evidence_generation_valid(&c->claim_owner)?&c->claim_owner:NULL;
            if(r2_ci_job_claim_owned(queue,id,&c->queue,&c->target,expected,owner,&claimed)) {
                out->blocked|=lane;out->failed_job=id;continue;
            }
            int rc=r2_ci_job_process_revised_checked(queue,index,&claimed,read,source,c->retry_deferred,
                r2_ci_delivery_journal_bound,&c->journal);
            recheck_after_source=1;
            if(rc==0) out->acknowledged++;
            else if(rc==1) out->deferred++;
            else if(rc==2) out->superseded++;
            else {
                out->blocked|=lane;out->failed_job=id;
                /* This call owns the finished attempt. Release it for a
                   later visit only after verifying no destination receipt
                   committed. A failed ack keeps its original attempt. */
                int64_t episode=0;
                if(c->retry_deferred &&
                    r2_ci_receipt_read_checked(index,&claimed.target,&claimed.input,
                        r2_ci_delivery_journal_bound,&c->journal,&episode)==0)
                    (void)r2_ci_job_defer(queue,&claimed);
            }
        }
    }
    return 0;
}

/* Explicit retry or interrupted-claim recovery by the serialized owner.
 * Caller must establish the prior worker has stopped before calling.
 * Reclaim advances the attempt number and fences stale acknowledgments.
 * No loop, no automatic recovery based on elapsed time. */
static inline int r2_ci_coordinator_retry(sqlite3 *queue,sqlite3 *index,int64_t id,R2CISourceReader read,void *source)
{
    if(!read || !r2_ci_handoff_target(queue,index)) return -1;
    R2CIJob j={0};
    if(r2_ci_job_read(queue,id,&j)!=1) return -1;
    if(j.state==R2_CI_JOB_CLAIMED) {
        if(r2_ci_job_defer(queue,&j)) return -1;
    } else if(j.state!=R2_CI_JOB_DEFERRED) return -1;
    R2CIJob claimed={0};
    if(r2_ci_job_claim_bound(queue,id,&j.queue,&j.target,R2_CI_JOB_DEFERRED,&claimed)) return -1;
    return r2_ci_job_process(queue,index,&claimed,read,source);
}
#endif
