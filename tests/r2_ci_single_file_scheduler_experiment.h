#ifndef R2_CI_SINGLE_FILE_SCHEDULER_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_SCHEDULER_EXPERIMENT_H
#include "r2_ci_single_file_recurrent_experiment.h"
#include "r2_ci_single_file_delivery_experiment.h"
#include "r2_ci_scheduler_runtime.h"
#include "r2_ci_single_file_history_experiment.h"
#include "r2_ci_single_file_selection_experiment.h"

/* Detached physical scheduler, not a production topology selection.
 * Host policy is explicitly enabled by the original-host experiment;
 * existing direct fixture callers retain the original finite lane order. */
typedef enum {
    R2_CI_SINGLE_LANE_MAINTENANCE=1,R2_CI_SINGLE_LANE_ATTENTION,
    R2_CI_SINGLE_LANE_PROSPECTIVE,R2_CI_SINGLE_LANE_HYPOTHESIS,
    R2_CI_SINGLE_LANE_ASSOCIATION,R2_CI_SINGLE_LANE_REFRESH,
    R2_CI_SINGLE_LANE_FEED,R2_CI_SINGLE_LANE_GAP,R2_CI_SINGLE_LANE_EXTENDED,
    R2_CI_SINGLE_LANE_CONCEPT,R2_CI_SINGLE_LANE_CLASSIFICATION,R2_CI_SINGLE_LANE_KNOWLEDGE,
    R2_CI_SINGLE_LANE_FORMATION,R2_CI_SINGLE_LANE_HISTORY,R2_CI_SINGLE_LANE_INVENTORY,
    R2_CI_SINGLE_LANE_CUES,R2_CI_SINGLE_LANE_RECENT,
    R2_CI_SINGLE_LANE_CONCEPT_SOURCE /* host-only; preserve existing lane IDs */
} R2CISingleLane;

typedef struct {
    sqlite3 *db; /* borrowed, serialized fixture connection */
    R2CISingleFileExpected expected;
    R2CIRecurrent recurrent;
    R2CISingleLane next;
    int64_t extended_after,extended_through,classification_after,classification_through,knowledge_after,knowledge_through;
    R2CIKnowledgeSweep knowledge_sweep;
    int64_t formation_after,formation_through;
    R2CIRecurrentCursor history_candidates,inventory_candidates;
    int epoch_drain_turn;
    R2CISingleDeliverySweep flights[R2_CI_EXTENDED_FLIGHTS];
    unsigned flight_next;
    int discover_first;
    int host_recent,recent_due,recent_manual;
    unsigned host_delivery_left;
    int host_delivery_due;
    int host_source_due; /* one extra source visit earned by ordinary maintenance */
    int host_burst_due; /* separately cancelable post-fence credit */
    R2CITurnScan recent;
    R2CISchedulerAuxMetrics observation;
} R2CISingleScheduler;
typedef struct {
    R2CISingleLane lane;
    R2CIRecurrentStatus status;
    R2CIRecurrentStep recurrent;
    R2CIFeedResult feed;
    int bounds_status,recent_visited,recent_offered;
    int64_t receipt,scan;
    R2CISingleTransferResult transfer;
    R2CISingleSweepResult sweep;
    R2CIReasoningState classification_state;
    R2CIKnowledgeIntentState knowledge_state;
    R2CIFormationNext formation_state;
    R2CIFormationInput formation_input;
    int64_t candidate;
    int epoch_drain,epoch_certified;
    R2CIHistoryResult history_state;
    R2CIHistoryReduceResult reduction_state;
    R2CIHistoryScan history;
    R2CIHistoryReduction reduction;
    R2CIInventorySweepResult inventory_state;
    R2CIInventoryNativeState native_inventory;
    R2CIInventoryState inventory;
    R2CICueReconcile comparisons;
    int64_t selection_thread;
    R2CIConceptRefreshResult selection_result;
} R2CISingleSchedulerReport;

static inline int r2_ci_single_file_scheduler_init(R2CISingleScheduler *out,sqlite3 *db,
    const R2CISingleFileExpected *expected,const R2EvidenceGeneration *fixture_owner)
{
    if(!out) return -1;
    *out=(R2CISingleScheduler){0};
    if(!expected || !r2_evidence_generation_valid(fixture_owner) ||
        !db || sqlite3_db_readonly(db,"main")!=0) return -1;
    R2CICoordinator actual={0};
    if(r2_ci_single_file_binding_snapshot(db,expected,&actual,NULL)) return -1;
    out->db=db;out->expected=*expected;out->next=R2_CI_SINGLE_LANE_MAINTENANCE;
    out->recurrent.maintenance=actual;out->recurrent.maintenance.claim_owner=*fixture_owner;
    out->recurrent.maintenance.retry_deferred=1;out->discover_first=1;
    return 0;
}

/* Discard all disposable state before close/reopen. It owns no
 * connection, lease, worker, or durable inference state. */
static inline void r2_ci_single_file_scheduler_reset(R2CISingleScheduler *s)
{
    if(s) *s=(R2CISingleScheduler){0};
}

static inline int r2_ci_single_file_scheduler_attach(R2CISingleScheduler *s,int64_t scan)
{
    if(!s || !s->db || s->recurrent.turn_scan || scan<=0) return -1;
    R2CITurnScan actual={0};
    if(r2_ci_single_file_scan_read(s->db,&s->expected,scan,&actual)!=1) return -1;
    s->recurrent.turn_scan=scan;return 0;
}

/* Project only the receipt IDs into the existing finite-round selector.
 * The new independent sweep state is never coerced into legacy cursors. */
static inline int r2_ci_single_file_flight_select(R2CISingleScheduler *s,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    R2CIExtendedFlights excluded={0};
    for(unsigned i=0;i<R2_CI_EXTENDED_FLIGHTS;i++)
        excluded.slot[i].receipt=s->flights[i].freshness.receipt;
    if(!sqlite3_get_autocommit(s->db) ||
        sqlite3_exec(s->db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t after=s->extended_after,through=s->extended_through,id=0;
    int n=r2_ci_single_file_current_tx(s->db,&s->expected)?
        r2_ci_scheduler_receipt_visit_query(s->db,R2_CI_VISIT_EXTENDED,
            &s->expected.lineage.workspace,&after,&through,&id,&excluded):-1;
    if(r2_ci_finish(s->db,n>=0)) return -1;
    s->extended_after=after;s->extended_through=through;*out=id;return n;
}

static inline int r2_ci_single_file_extended_visit(R2CISingleScheduler *s,
    R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,R2CISingleSchedulerReport *out)
{
    if(s->flight_next>=R2_CI_EXTENDED_FLIGHTS) return -1;
    unsigned active=R2_CI_EXTENDED_FLIGHTS,free_slot=R2_CI_EXTENDED_FLIGHTS;
    for(unsigned i=0;i<R2_CI_EXTENDED_FLIGHTS;i++) {
        unsigned k=(s->flight_next+i)%R2_CI_EXTENDED_FLIGHTS;
        const R2CISingleDeliverySweep *v=&s->flights[k];
        if(v->freshness.receipt) {
            if(v->db!=s->db || v->freshness.receipt<0 || v->freshness.position<=0) return -1;
            for(unsigned j=0;j<k;j++) if(s->flights[j].freshness.receipt==v->freshness.receipt) return -1;
            if(active==R2_CI_EXTENDED_FLIGHTS) active=k;
        } else if(free_slot==R2_CI_EXTENDED_FLIGHTS) free_slot=k;
    }
    int64_t saved_after=s->extended_after,saved_through=s->extended_through,selected=0;
    unsigned slot=active;
    if(free_slot<R2_CI_EXTENDED_FLIGHTS && (active==R2_CI_EXTENDED_FLIGHTS || s->discover_first)) {
        int n=r2_ci_single_file_flight_select(s,&selected);
        if(n<0) return -1;
        if(n==1) slot=free_slot;
        else if(active==R2_CI_EXTENDED_FLIGHTS) return 0;
        else s->observation.probes.discovery_fallback++;
    }
    if(slot==R2_CI_EXTENDED_FLIGHTS) return -1;
    if(!selected) selected=s->flights[slot].freshness.receipt;
    if(yield && yield(yield_ctx)) {
        s->extended_after=saved_after;s->extended_through=saved_through;return 2;
    }
    if(selected<=0) return -1;
    s->flight_next=(slot+1)%R2_CI_EXTENDED_FLIGHTS;
    s->discover_first=slot==active;
    out->receipt=selected;
    int64_t visited=0;
    R2CISingleTransferResult t=r2_ci_single_file_stage_transfer(s->db,&s->expected,selected-1,selected,&visited);
    out->transfer=t;
    if(t!=R2_CI_SINGLE_TRANSFER_NEEDS_SOURCE || visited!=selected) {
        s->flights[slot]=(R2CISingleDeliverySweep){0};
        return t<0 || (t>0 && visited!=selected)?-1:t==R2_CI_SINGLE_TRANSFER_IDLE?0:1;
    }
    R2CISingleSweepResult n=r2_ci_single_file_delivery_step(s->db,&s->expected,selected,
        &s->flights[slot],read,source);
    out->sweep=n;
    if(n!=R2_CI_SINGLE_SWEEP_PROGRESS) s->flights[slot]=(R2CISingleDeliverySweep){0};
    return n<0?-1:n==R2_CI_SINGLE_SWEEP_WAIT?0:1;
}

/* Preserve finite-round selection and the original progressing sweep
 * rule. Yield before a durable operation restores the disposable visit
 * cursor; a failed or unavailable operation cannot pin the lane. */
static inline int r2_ci_single_file_intent_visit(R2CISingleScheduler *s,R2CIPendingVisit kind,
    R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,R2CISingleSchedulerReport *out)
{
    if(!s || !out || (kind!=R2_CI_VISIT_CLASSIFICATION && kind!=R2_CI_VISIT_KNOWLEDGE)) return -1;
    int64_t *after=kind==R2_CI_VISIT_CLASSIFICATION?&s->classification_after:&s->knowledge_after;
    int64_t *through=kind==R2_CI_VISIT_CLASSIFICATION?&s->classification_through:&s->knowledge_through;
    int64_t a=*after,t=*through,id=0;
    if(yield && yield(yield_ctx)) return 2;
    if(!sqlite3_get_autocommit(s->db) || sqlite3_exec(s->db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_single_file_current_tx(s->db,&s->expected)?
        r2_ci_scheduler_receipt_visit_query(s->db,kind,NULL,&a,&t,&id,NULL):-1;
    if(r2_ci_finish(s->db,n>=0)) return -1;
    if(yield && yield(yield_ctx)) return 2;
    *after=a;*through=t;
    if(!n) {
        if(kind==R2_CI_VISIT_KNOWLEDGE) s->knowledge_sweep=(R2CIKnowledgeSweep){0};
        return 0;
    }
    out->receipt=id;
    if(kind==R2_CI_VISIT_CLASSIFICATION) {
        R2CIReasoningReceipt r={0};
        n=r2_ci_single_file_reasoning_step(s->db,&s->expected,id-1,id,read,source,&r);
        if(n==1) {
            if(r.id!=id) return -1;
            out->classification_state=r.state;
        }
    } else {
        R2CIKnowledgeSweep before=s->knowledge_sweep;int64_t receipt=0;
        out->knowledge_state=R2_CI_KINTENT_PENDING;
        n=r2_ci_single_file_knowledge_step(s->db,&s->expected,id-1,id,read,source,
            &s->knowledge_sweep,&receipt,&out->knowledge_state);
        if(n==1 && receipt!=id) n=-1;
        if(n!=1) s->knowledge_sweep=(R2CIKnowledgeSweep){0};
        else if(s->knowledge_sweep.receipt==id) {
            if(before.receipt!=id || s->knowledge_sweep.next>before.next) *after=id-1;
            else s->knowledge_sweep=(R2CIKnowledgeSweep){0};
        }
    }
    return n;
}

/* Formation returns bounded, explicit request-local input only.
 * Reconcile historical results before reading native records; a
 * temporary outage advances only the finite-round cursor. */
static inline R2CIFormationNext r2_ci_single_file_formation_next_probed(R2CISingleScheduler *s,
    R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,
    R2CIFormationProbe probe,void *probe_ctx,R2CIFormationInput *out)
{
    if(!out) return R2_CI_FORM_NEXT_ERROR;
    *out=(R2CIFormationInput){0};
    if(!s || !s->db || !read) return R2_CI_FORM_NEXT_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_FORM_NEXT_YIELDED;
    int64_t after=s->formation_after,through=s->formation_through,id=0;
    if(!sqlite3_get_autocommit(s->db) || sqlite3_exec(s->db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK)
        return R2_CI_FORM_NEXT_ERROR;
    int n=r2_ci_single_file_current_tx(s->db,&s->expected)?
        r2_ci_scheduler_receipt_visit_query(s->db,R2_CI_VISIT_FORMATION,NULL,&after,&through,&id,NULL):-1;
    R2CIFormationOffer offer={0};
    int decoded=n==1?r2_ci_formation_offer_read_using_tx(s->db,id,0,
        r2_ci_single_file_queue_identity,&s->expected,&offer):0;
    /* The raw visit, not the validity of its payload, owns the round
     * position. Keep malformed offers pending and report their error,
     * without preventing later identities from receiving a visit. */
    if(r2_ci_finish(s->db,n>=0)) return R2_CI_FORM_NEXT_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_FORM_NEXT_YIELDED;
    int64_t old_after=s->formation_after,old_through=s->formation_through;
    s->formation_after=after;s->formation_through=through;
    if(!n) return R2_CI_FORM_NEXT_IDLE;
    if(decoded!=1 || offer.state!=R2_CI_FORM_PENDING) return R2_CI_FORM_NEXT_ERROR;
    R2CIFormationResult replay={0};
    n=r2_ci_single_file_formation_replay(s->db,&s->expected,&offer,&replay);
    if(n<0) return R2_CI_FORM_NEXT_ERROR;
    if(n==1) return R2_CI_FORM_NEXT_PROGRESS;
    if(probe) {
        R2CIFormationProbeResult capacity=probe(&offer,read,source,yield,yield_ctx,probe_ctx);
        if(capacity==R2_CI_FORM_PROBE_YIELD || (yield && yield(yield_ctx))) {
            s->formation_after=old_after;s->formation_through=old_through;
            return R2_CI_FORM_NEXT_YIELDED;
        }
        R2CIFormationOffer current={0};
        if(r2_ci_single_file_formation_read(s->db,&s->expected,offer.id,&current)!=1 ||
            current.state!=R2_CI_FORM_PENDING || !r2_ci_formation_offer_same(&offer,&current))
            return R2_CI_FORM_NEXT_ERROR;
        if(yield && yield(yield_ctx)) {
            s->formation_after=old_after;s->formation_through=old_through;
            return R2_CI_FORM_NEXT_YIELDED;
        }
        if(capacity==R2_CI_FORM_PROBE_DEFER) return R2_CI_FORM_NEXT_CONTEXT_DEFERRED;
        if(capacity!=R2_CI_FORM_PROBE_ALLOW) return R2_CI_FORM_NEXT_ERROR;
    }
    R2CIFormationPreparation rc=r2_ci_single_file_formation_prepare(s->db,&s->expected,
        &offer,read,source,yield,yield_ctx,out);
    if(rc==R2_CI_FORMATION_YIELDED) {
        s->formation_after=old_after;s->formation_through=old_through;return R2_CI_FORM_NEXT_YIELDED;
    }
    if(rc==R2_CI_FORMATION_ERROR) return R2_CI_FORM_NEXT_ERROR;
    if(rc==R2_CI_FORMATION_READY) return R2_CI_FORM_NEXT_INPUT;
    if(rc==R2_CI_FORMATION_STALE || rc==R2_CI_FORMATION_TOO_LARGE) {
        R2CIFormationState state=rc==R2_CI_FORMATION_STALE?R2_CI_FORM_OBSOLETE:R2_CI_FORM_DEFERRED;
        if(r2_ci_single_file_formation_finish(s->db,&s->expected,&offer,state,0))
            return R2_CI_FORM_NEXT_ERROR;
    }
    return R2_CI_FORM_NEXT_PROGRESS;
}

static inline R2CIFormationNext r2_ci_single_file_formation_next(R2CISingleScheduler *s,
    R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,R2CIFormationInput *out)
{return r2_ci_single_file_formation_next_probed(s,read,source,yield,yield_ctx,NULL,NULL,out);}

/* Each independent maintenance lane visits a finite candidate round.
 * No native observation is counted as semantic acceptance. */
static inline int r2_ci_single_file_history_inventory_visit(R2CISingleScheduler *s,int inventory,
    R2CISourceReader read,void *source,int64_t now,R2CIYield yield,void *yield_ctx,R2CISingleSchedulerReport *out)
{
    if(!inventory) {
        if(yield && yield(yield_ctx)) return 2;
        if(!s->epoch_drain_turn) {
            int pending=r2_ci_epoch_pending_has(s->db);
            if(pending<0) return -1;
            if(pending) {
                if(yield && yield(yield_ctx)) return 2;
                int n=r2_ci_epoch_drain_using(s->db,r2_ci_single_file_index_layout,&s->expected);
                if(n<0) return -1;
                if(n) {s->epoch_drain_turn=1;out->epoch_drain=1;return 1;}
            }
        }
        s->epoch_drain_turn=0;
    }
    R2CIRecurrentCursor *cursor=inventory?&s->inventory_candidates:&s->history_candidates;
    R2CIRecurrentCursor before=*cursor,after=before;
    int64_t id=0;
    if(yield && yield(yield_ctx)) return 2;
    if(!sqlite3_get_autocommit(s->db) || sqlite3_exec(s->db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_single_file_current_tx(s->db,&s->expected)?
        r2_ci_scheduler_candidate_visit(s->db,&after,&id):-1;
    if(r2_ci_finish(s->db,n>=0)) return -1;
    if(yield && yield(yield_ctx)) return 2;
    *cursor=after;
    if(!n) return 0;
    out->candidate=id;
    if(inventory) {
        out->inventory_state=r2_ci_inventory_native_step_using(s->db,id,now,read,source,
            r2_ci_single_file_index_layout,&s->expected,&out->native_inventory);
        if(out->inventory_state==R2_CI_INV_SWEEP_ERROR) return -1;
        if(out->inventory_state==R2_CI_INV_SWEEP_NEED_CATALOG) {
            if(yield && yield(yield_ctx)) {*cursor=before;return 2;}
            return r2_ci_inventory_step_using(s->db,id,r2_ci_single_file_index_layout,&s->expected,&out->inventory);
        }
        return out->inventory_state==R2_CI_INV_SWEEP_PROGRESS;
    }
    int pending=r2_ci_epoch_pending_has(s->db);
    if(pending<0) return -1;
    if(pending) {
        if(yield && yield(yield_ctx)) {*cursor=before;return 2;}
        int certified=r2_ci_epoch_candidate_certify_using(s->db,id,r2_ci_single_file_index_layout,&s->expected);
        if(certified<0) return -1;
        if(certified) {out->epoch_certified=1;return 1;}
    }
    R2CIHistoryScan last={0};
    if(sqlite3_exec(s->db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    n=r2_ci_single_file_current_tx(s->db,&s->expected)?
        r2_ci_history_completed_read(s->db,&s->expected.lineage,id,&last):-1;
    if(r2_ci_finish(s->db,n>=0)) return -1;
    int complete=r2_ci_history_reduce_rotation_ready_using(s->db,id,
        r2_ci_single_file_index_layout,&s->expected);
    if(complete<0) return -1;
    int repeat=n==1 && complete==1 && now>=last.completed_at && now-last.completed_at>=900;
    out->history_state=r2_ci_single_file_history_step(s->db,&s->expected,id,now,repeat,
        read,source,yield,yield_ctx,&out->history);
    if(out->history_state==R2_CI_HISTORY_ERROR || out->history_state==R2_CI_HISTORY_RETRY) return -1;
    int reduce=out->history_state==R2_CI_HISTORY_IDLE && n==1 && !complete;
    if(out->history_state==R2_CI_HISTORY_YIELDED || (reduce && yield && yield(yield_ctx))) {
        *cursor=before;return 2;
    }
    if(reduce) {
        out->reduction_state=r2_ci_history_reduce_step_using(s->db,id,
            r2_ci_single_file_index_layout,&s->expected,&out->reduction);
        return out->reduction_state==R2_CI_REDUCE_ERROR?-1:out->reduction_state!=R2_CI_REDUCE_IDLE;
    }
    return out->history_state!=R2_CI_HISTORY_IDLE;
}

/* Host startup pins the native history before accepting foreground
 * input. Keep a completed empty selection as the supplemental anchor. */
static inline R2CIFeedResult r2_ci_single_file_host_feed(R2CISingleScheduler *s,
    const R2EvidenceBounds *bounds,int64_t *scan)
{
    if(!s || !scan || !bounds || s->recurrent.turn_scan ||
        bounds->owner!=R2_EVIDENCE_LIFE_LOG || bounds->through<0 ||
        bounds->excluded_nonpositive<0 || !r2_evidence_generation_valid(&bounds->generation))
        return R2_CI_FEED_ERROR;
    if(s->recent.id) {
        if(memcmp(bounds->generation.bytes,s->recent.generation.bytes,16)) return R2_CI_FEED_SOURCE_CHANGED;
        if(bounds->through<s->recent.through) return R2_CI_FEED_REWOUND;
    }
    R2CIFeedResult rc=r2_ci_single_file_feed_select(s->db,&s->expected,bounds,scan);
    if(rc!=R2_CI_FEED_ATTACH && rc!=R2_CI_FEED_IDLE) return rc;
    R2CITurnScan durable={0},recent={0};int manual=0;
    if(r2_ci_single_file_feed_snapshot(s->db,&s->expected,*scan,&durable,&manual)!=1 ||
        manual || (*scan && durable.id!=*scan) || durable.through>bounds->through ||
        memcmp(durable.generation.bytes,bounds->generation.bytes,16) ||
        r2_ci_turn_recent_anchor(&s->recent,s->recent_manual,&durable,0,&recent)) return R2_CI_FEED_ERROR;
    s->recent=recent;s->recent_manual=0;
    if(rc==R2_CI_FEED_ATTACH) s->recurrent.turn_scan=*scan;
    return rc;
}

/* One supplemental opportunity, using the same source window policy as
 * the original three-role scheduler. A failed/yielded read cannot publish
 * speculative cursor progress. Return 2 only for a cooperative yield. */
static inline int r2_ci_single_file_host_recent(R2CISingleScheduler *s,R2CIBoundsReader bounds,
    R2CISourceReader read,R2CISourceReader discovery,void *source,R2CIYield yield,void *yield_ctx,
    R2CISingleSchedulerReport *out)
{
    R2CITurnScan durable={0},current={0};int manual=0;
    int n=r2_ci_single_file_feed_snapshot(s->db,&s->expected,s->recurrent.turn_scan,&durable,&manual);
    if(!n && s->recent.id) n=r2_ci_single_file_feed_snapshot(s->db,&s->expected,s->recent.id,&durable,&manual);
    if(n!=1 || r2_ci_turn_recent_anchor(&s->recent,s->recent_manual,&durable,manual,&current)) return -1;
    if(current.after==current.through) {
        R2EvidenceBounds native={0};
        out->bounds_status=bounds(source,&native);
        if(yield && yield(yield_ctx)) return 2;
        if(out->bounds_status || native.owner!=R2_EVIDENCE_LIFE_LOG || native.through<0 ||
            native.excluded_nonpositive<0 || !r2_evidence_generation_valid(&native.generation)) {
            out->feed=R2_CI_FEED_ERROR;return -1;
        }
        if(memcmp(native.generation.bytes,current.generation.bytes,16)) {out->feed=R2_CI_FEED_SOURCE_CHANGED;return -1;}
        if(native.through<current.through) {out->feed=R2_CI_FEED_REWOUND;return -1;}
        current.through=native.through;
    }
    if(current.after==current.through) {
        s->recent=current;s->recent_manual=manual;return 0;
    }
    if(yield && yield(yield_ctx)) return 2;
    n=r2_ci_single_file_recent_observed(s->db,&s->expected,&durable,manual,&current,read,discovery,source);
    if(n<0) {out->feed=R2_CI_FEED_ERROR;return -1;}
    s->recent=current;s->recent_manual=manual;
    out->recent_visited=1;out->recent_offered=n!=0;
    if(n) s->recurrent.recent_queue_work=1;
    return 1;
}

/* One cooperative slice, not a real-time budget. Caller supplies actual
 * fixture owner readers and optional observed bounds reader. No hidden
 * I/O, autonomous worker, or production configuration switch. */
static inline int r2_ci_single_file_scheduler_step_mode(R2CISingleScheduler *s,
    R2CISingleSelection *selected,R2CISourceReader read,R2CISourceReader discovery,R2CIBoundsReader bounds,void *source,
    int64_t now,size_t limit,R2CIYield yield,void *yield_ctx,R2CISingleSchedulerReport *out)
{
    if(!out) return -1;
    *out=(R2CISingleSchedulerReport){0};
    if(!s || !s->db || !read || now<0 || !limit || limit>R2_CI_THREAD_PAGE_MAX ||
        limit>R2_CI_TRIGGER_PAGE_MAX || s->next<R2_CI_SINGLE_LANE_MAINTENANCE ||
        (s->next>R2_CI_SINGLE_LANE_CUES &&
         (s->next!=R2_CI_SINGLE_LANE_CONCEPT_SOURCE || !selected || selected->db!=s->db ||
          !selected->selection.thread || selected->selection.result!=R2_CI_CONCEPT_REFRESH_PROGRESS))) return -1;
    if(yield && yield(yield_ctx)) {out->status=R2_CI_RECURRENT_YIELDED;return 0;}
    R2CICoordinator actual={0};
    if(r2_ci_single_file_binding_snapshot(s->db,&s->expected,&actual,NULL) ||
        !r2_ci_coordinator_same(&actual,&s->recurrent.maintenance)) return -1;
    if(yield && yield(yield_ctx)) {out->status=R2_CI_RECURRENT_YIELDED;return 0;}
    /* Burst credit belongs only to the selected refresh and caught-up
     * recent cut, not the independent ordinary maintenance credit. */
    if(s->host_recent && (!s->recent.id || s->recent.after!=s->recent.through ||
        s->recurrent.recent_queue_work || !selected || selected->db!=s->db ||
        !r2_ci_concept_source_pending(&selected->selection))) s->host_burst_due=0;
    if(s->host_recent && s->recent_due && bounds && (s->recurrent.turn_scan || s->recent.id)) {
        int recent=r2_ci_single_file_host_recent(s,bounds,read,discovery,source,yield,yield_ctx,out);
        if(recent!=2) s->recent_due=0;
        if(recent) {
            s->host_burst_due=0; /* ordinary credit survives the outer visit */
            out->lane=R2_CI_SINGLE_LANE_RECENT;
            out->status=recent<0?R2_CI_RECURRENT_BLOCKED:recent==2?R2_CI_RECURRENT_YIELDED:R2_CI_RECURRENT_PROGRESS;
            return 0;
        }
        s->observation.probes.recent_idle++;
    }
    /* A pending selected refresh can consume one extra authenticated source
     * visit after successful ordinary maintenance. Preserve the ordinary
     * lane cursor: the extra visit is not a discovery round or a skipped
     * maintenance unit. Recent/foreground checks still precede this choice. */
    const int ordinary_credit=s->host_source_due,burst_credit=s->host_burst_due;
    const int extra_source=s->host_recent && (ordinary_credit || burst_credit) && selected &&
        selected->db==s->db && selected->selection.thread &&
        selected->selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS &&
        s->next!=R2_CI_SINGLE_LANE_CONCEPT_SOURCE;
    s->host_source_due=s->host_burst_due=0;
    /* A progressing receipt may need one empty discovery round before
     * selection resumes. Earn each extra visit from ordinary service.
     * Never advance the ordinary cursor or bypass foreground priority. */
    const int extra_delivery=s->host_recent && s->host_delivery_due &&
        !extra_source && s->next!=R2_CI_SINGLE_LANE_EXTENDED &&
        s->next!=R2_CI_SINGLE_LANE_CONCEPT_SOURCE && !s->recurrent.recent_queue_work;
    R2CISingleLane lane=extra_delivery?R2_CI_SINGLE_LANE_EXTENDED:extra_source?R2_CI_SINGLE_LANE_CONCEPT_SOURCE:s->next;
    out->lane=lane;
    if(!extra_source && !extra_delivery) s->next=lane==R2_CI_SINGLE_LANE_CUES?R2_CI_SINGLE_LANE_MAINTENANCE:
        lane==R2_CI_SINGLE_LANE_CONCEPT_SOURCE?R2_CI_SINGLE_LANE_CLASSIFICATION:(R2CISingleLane)(lane+1);
    int n=0;
    if(lane==R2_CI_SINGLE_LANE_CONCEPT_SOURCE) {
        /* As in the separated owner, refresh belongs to the recurrent
         * source lane, not to optional model cadence. Both priority
         * checks above precede the native observation. */
        R2CIConceptSelection *v=&selected->selection;
        R2CIConceptRefreshResult result=r2_ci_single_file_selection_step_mode(selected,read,source,1);
        out->recurrent.lane=R2_CI_RECURRENT_CONCEPT_SOURCE;
        out->recurrent.page.concept_source.thread=v->thread;
        out->recurrent.page.concept_source.version=v->version;
        out->recurrent.page.concept_source.candidate=v->refresh.sources.candidate;
        out->recurrent.page.concept_source.attempted=v->refresh.next;
        out->recurrent.page.concept_source.total=v->refresh.sources.count;
        out->recurrent.page.concept_source.result=result;
        out->recurrent.sweep_complete=result==R2_CI_CONCEPT_REFRESH_COMPLETE;
        n=result==R2_CI_CONCEPT_REFRESH_PROGRESS || result==R2_CI_CONCEPT_REFRESH_COMPLETE?1:-1;
        out->recurrent.status=n>0?R2_CI_RECURRENT_PROGRESS:R2_CI_RECURRENT_BLOCKED;
    } else if(lane==R2_CI_SINGLE_LANE_CONCEPT && selected && selected->selection.thread) {
        /* Do not consume another discovery page while the selected
         * owner is occupied. Advance the source refresh once per round. */
        out->recurrent.lane=R2_CI_RECURRENT_CONCEPT;
        if(selected->selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS)
            s->next=R2_CI_SINGLE_LANE_CONCEPT_SOURCE;
    } else if(lane==R2_CI_SINGLE_LANE_MAINTENANCE) {
        R2CITick tick={0};
        int rc=r2_ci_single_file_maintenance(s->db,&s->expected,&s->recurrent.maintenance,
            read,source,s->host_recent?r2_ci_recurrent_maintenance_budget(&s->recurrent):1,yield,yield_ctx,&tick);
        if(s->host_recent && (!tick.yielded || tick.attempted>=2)) s->recurrent.recent_queue_work=0;
        out->recurrent=(R2CIRecurrentStep){.lane=R2_CI_RECURRENT_MAINTENANCE,.page.maintenance=tick};
        if(rc) n=-1;
        else if(tick.yielded && !tick.attempted) n=2;
        else if(tick.blocked) n=-1;
        else n=tick.delivery_steps || tick.acknowledged || tick.deferred || tick.superseded;
    } else if((lane>=R2_CI_SINGLE_LANE_ATTENTION && lane<=R2_CI_SINGLE_LANE_REFRESH) ||
              lane==R2_CI_SINGLE_LANE_CONCEPT) {
        R2CIRecurrentLane kind=lane==R2_CI_SINGLE_LANE_ATTENTION?R2_CI_RECURRENT_ATTENTION:
            lane==R2_CI_SINGLE_LANE_PROSPECTIVE?R2_CI_RECURRENT_PROSPECTIVE:
            lane==R2_CI_SINGLE_LANE_REFRESH?R2_CI_RECURRENT_REFRESH:
            lane==R2_CI_SINGLE_LANE_CONCEPT?R2_CI_RECURRENT_CONCEPT:R2_CI_RECURRENT_KNOWLEDGE;
        R2CIKnowledgeKind knowledge=lane==R2_CI_SINGLE_LANE_ASSOCIATION?
            R2_CI_KNOWLEDGE_ASSOCIATION:R2_CI_KNOWLEDGE_HYPOTHESIS;
        if(r2_ci_single_file_discovery(s->db,&s->expected,&s->recurrent,kind,knowledge,
            now,limit,read,source,&out->recurrent)) n=-1;
        else n=out->recurrent.status==R2_CI_RECURRENT_BLOCKED?-1:
            out->recurrent.status==R2_CI_RECURRENT_PROGRESS;
    } else if(lane==R2_CI_SINGLE_LANE_FEED && s->recurrent.turn_scan) {
        out->scan=s->recurrent.turn_scan;
        int rc=r2_ci_single_file_scan_step(s->db,&s->expected,out->scan,read,discovery,source);
        if(rc==1) s->recurrent.turn_scan=0;
        n=rc<0?-1:1;
    } else if(lane==R2_CI_SINGLE_LANE_FEED || lane==R2_CI_SINGLE_LANE_GAP) {
        if(bounds) {
            R2EvidenceBounds observed={0};
            out->bounds_status=bounds(source,&observed);
            if(yield && yield(yield_ctx)) n=2;
            else if(out->bounds_status || !sqlite3_get_autocommit(s->db) ||
                r2_ci_single_file_binding_snapshot(s->db,&s->expected,&actual,NULL)) n=-1;
            else if(lane==R2_CI_SINGLE_LANE_FEED) {
                out->feed=s->host_recent?r2_ci_single_file_host_feed(s,&observed,&out->scan):
                    r2_ci_single_file_feed_select(s->db,&s->expected,&observed,&out->scan);
                if(out->feed==R2_CI_FEED_ATTACH) {s->recurrent.turn_scan=out->scan;n=1;}
                else if(out->feed!=R2_CI_FEED_IDLE) n=-1;
            } else {
                R2CITurnGapCursor gap={0};
                int found=r2_ci_single_file_gap_visit(s->db,&s->expected,&observed,&out->feed,&gap);
                if(found<0 || out->feed!=R2_CI_FEED_IDLE) n=-1;
                else if(found) {
                    out->scan=gap.scan;
                    n=r2_ci_single_file_gap_repair(s->db,&s->expected,&gap,&observed,read,source);
                }
            }
        }
    } else if(lane==R2_CI_SINGLE_LANE_CLASSIFICATION || lane==R2_CI_SINGLE_LANE_KNOWLEDGE) {
        n=r2_ci_single_file_intent_visit(s,lane==R2_CI_SINGLE_LANE_CLASSIFICATION?
            R2_CI_VISIT_CLASSIFICATION:R2_CI_VISIT_KNOWLEDGE,read,source,yield,yield_ctx,out);
    } else if(lane==R2_CI_SINGLE_LANE_FORMATION) {
        out->formation_state=r2_ci_single_file_formation_next(s,read,source,yield,yield_ctx,&out->formation_input);
        n=out->formation_state==R2_CI_FORM_NEXT_ERROR?-1:
            out->formation_state==R2_CI_FORM_NEXT_YIELDED?2:
            out->formation_state!=R2_CI_FORM_NEXT_IDLE;
    } else if(lane==R2_CI_SINGLE_LANE_HISTORY || lane==R2_CI_SINGLE_LANE_INVENTORY) {
        n=r2_ci_single_file_history_inventory_visit(s,lane==R2_CI_SINGLE_LANE_INVENTORY,
            read,source,now,yield,yield_ctx,out);
    } else if(lane==R2_CI_SINGLE_LANE_CUES) {
        if(yield && yield(yield_ctx)) n=2;
        else n=r2_ci_cue_reconcile_step_using(s->db,r2_ci_single_file_index_layout,&s->expected,&out->comparisons);
        out->candidate=out->comparisons.candidate;
    } else n=r2_ci_single_file_extended_visit(s,read,source,yield,yield_ctx,out);
    if(s->host_recent && n>=0 && n!=2 && (lane==R2_CI_SINGLE_LANE_FEED || lane==R2_CI_SINGLE_LANE_PROSPECTIVE))
        s->recent_due=s->recent.id || s->recurrent.turn_scan;
    if(s->host_recent && lane==R2_CI_SINGLE_LANE_MAINTENANCE && n>=0 && n!=2 &&
        selected && selected->db==s->db && selected->selection.thread &&
        selected->selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS)
        s->host_source_due=1;
    if(s->host_recent && n!=2) {
        if(lane==R2_CI_SINGLE_LANE_EXTENDED) {
            s->host_delivery_due=0;
            if(n>0 && out->receipt) s->host_delivery_left=2;
            else if(n<0 || out->receipt) s->host_delivery_left=0;
            else if(s->host_delivery_left) s->host_delivery_left--;
        } else if(n>=0 && lane!=R2_CI_SINGLE_LANE_CONCEPT_SOURCE && s->host_delivery_left)
            s->host_delivery_due=1;
    }
    if(n==2) {
        if(extra_delivery) s->host_delivery_due=1;
        else if(extra_source) {
            s->host_source_due=ordinary_credit;
            s->host_burst_due=burst_credit;
        }
        else s->next=lane;
    }
    out->status=n<0?R2_CI_RECURRENT_BLOCKED:n==2?R2_CI_RECURRENT_YIELDED:
        n?R2_CI_RECURRENT_PROGRESS:R2_CI_RECURRENT_IDLE;
    return 0;
}

/* Preserve the explicit detached API and its existing lane inventory. */
static inline int r2_ci_single_file_scheduler_step(R2CISingleScheduler *s,
    R2CISourceReader read,R2CISourceReader discovery,R2CIBoundsReader bounds,void *source,
    int64_t now,size_t limit,R2CIYield yield,void *yield_ctx,R2CISingleSchedulerReport *out)
{return r2_ci_single_file_scheduler_step_mode(s,NULL,read,discovery,bounds,source,now,limit,yield,yield_ctx,out);}

/* Original host opt-in is independent of physical placement. Read-only
 * discovery remains available, while accepted semantic intent delivery,
 * new candidate admission, formation/history/inventory/cue reconciliation
 * are not started by a fresh reasoning-disabled host. Direct detached
 * scheduler clients keep their explicit lane API. */
static inline R2CISingleLane r2_ci_single_file_host_next(R2CISingleLane lane,int reasoning,int selected)
{
    (void)selected; /* occupied discovery is handled by the host step */
    if(!reasoning) {
        if(lane==R2_CI_SINGLE_LANE_CONCEPT_SOURCE) return R2_CI_SINGLE_LANE_MAINTENANCE;
        if(lane==R2_CI_SINGLE_LANE_EXTENDED) return R2_CI_SINGLE_LANE_CONCEPT;
        if(lane>=R2_CI_SINGLE_LANE_CLASSIFICATION && lane<=R2_CI_SINGLE_LANE_CUES)
            return R2_CI_SINGLE_LANE_MAINTENANCE;
    } else {
        if(lane==R2_CI_SINGLE_LANE_FORMATION) return R2_CI_SINGLE_LANE_HISTORY;
    }
    return lane;
}

/* Host-only discovery/selection interleave. A candidate discovered by a
 * read-only visit is not consumed if foreground priority arrives before
 * selection. Preserve other real probes, and never rewind an attempted
 * selection: it may have committed a bounded proof prefix. */
static inline int r2_ci_single_file_scheduler_thread_pending(R2CISingleScheduler *s,int64_t thread)
{
    if(!s || !s->db || thread<=0 || !sqlite3_get_autocommit(s->db) ||
        sqlite3_exec(s->db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_single_file_current_tx(s->db,&s->expected)?
        r2_ci_decision_thread_pending_query(s->db,thread):-1;
    if(r2_ci_finish(s->db,n>=0 && r2_ci_single_file_current_tx(s->db,&s->expected))) return -1;
    return n;
}
static inline int r2_ci_single_file_scheduler_step_select(R2CISingleScheduler *s,
    R2CISingleSelection *selected,int reasoning,R2CISourceReader read,R2CISourceReader discovery,
    R2CIBoundsReader bounds,void *source,int64_t now,size_t limit,
    R2CIYield yield,void *yield_ctx,R2CISingleSchedulerReport *out)
{
    if(!s || !selected || !out) return -1;
    R2CISingleLane before_lane=s->next;
    R2CIRecurrentCursor before=s->recurrent.concepts;
    unsigned narrow=s->recurrent.narrow_discovery,incomplete=s->recurrent.incomplete_discovery;
    size_t page_limit=reasoning && !selected->selection.thread &&
        before_lane==R2_CI_SINGLE_LANE_CONCEPT && limit &&
        limit<=R2_CI_THREAD_PAGE_MAX && limit<=R2_CI_TRIGGER_PAGE_MAX?1:limit;
    int rc=r2_ci_single_file_scheduler_step_mode(s,reasoning?selected:NULL,
        read,discovery,bounds,source,now,page_limit,yield,yield_ctx,out);
    if(rc || !reasoning || selected->selection.thread ||
        out->lane!=R2_CI_SINGLE_LANE_CONCEPT || out->status!=R2_CI_RECURRENT_PROGRESS) return rc;
    if(out->recurrent.page.concepts.count!=1) {
        out->status=R2_CI_RECURRENT_BLOCKED;return -1;
    }
    const R2CIConceptCue *cue=&out->recurrent.page.concepts.items[0];
    if(yield && yield(yield_ctx)) goto interrupted;
    if(cue->candidate_missing) return 0;
    int pending=r2_ci_single_file_scheduler_thread_pending(s,cue->thread);
    if(yield && yield(yield_ctx)) goto interrupted;
    if(pending<0) {
        out->selection_thread=cue->thread;out->selection_result=R2_CI_CONCEPT_REFRESH_ERROR;
        return 0;
    }
    if(pending) return 0;
    out->selection_thread=cue->thread;
    out->selection_result=r2_ci_single_file_selection_begin(s->db,&s->expected,cue->thread,cue->version,selected);
    return 0;
interrupted:
    s->next=before_lane;s->recurrent.concepts=before;
    s->recurrent.narrow_discovery=narrow;s->recurrent.incomplete_discovery=incomplete;
    *out=(R2CISingleSchedulerReport){.lane=R2_CI_SINGLE_LANE_CONCEPT,.status=R2_CI_RECURRENT_YIELDED};
    return 0;
}
#endif
