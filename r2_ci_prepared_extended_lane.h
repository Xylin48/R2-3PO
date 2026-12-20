#ifndef R2_CI_PREPARED_EXTENDED_LANE_H
#define R2_CI_PREPARED_EXTENDED_LANE_H
#include "r2_ci_prepared_extended_fresh.h"

typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    const R2CIExtendedPending *pending;
    const R2CIPreparedExtendedFrameSelection *selection;
    const R2CIPreparedExtendedObservation *observation;
    R2CIExtendedFreshness next;
    int work_owned,semantic;
} R2CIPreparedExtendedAdvance;

/* Same original stage, frame and operation after releasing the snapshot
 * for native I/O. The destination may have been changed in the interim.
 * A negative observation uses only its own exact frame and stage epoch,
 * not the earlier positive prefix (the observation may invalidate it). */
static inline int r2_ci_prepared_extended_frame_same(const R2CIPreparedExtendedFrameSelection *a,
    const R2CIPreparedExtendedFrameSelection *b)
{
    return a->position>0 && a->position==b->position &&
        a->fresh.stage_epoch==b->fresh.stage_epoch &&
        a->stage.position==b->stage.position &&
        !memcmp(a->stage.header.digest,b->stage.header.digest,32) &&
        !memcmp(a->stage.seal,b->stage.seal,32) &&
        a->frame.kind==b->frame.kind && !memcmp(a->frame.digest,b->frame.digest,32);
}
static inline int r2_ci_prepared_extended_advance_callback(sqlite3 *knowledge,void *context)
{
    R2CIPreparedExtendedAdvance *c=context;R2CIPreparedConnections *p=c->p;
    c->semantic=-1;
    if(sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    c->work_owned=1;
    R2CIPreparedAuxBinding binding={0};R2CIExtendedPending actual={0};R2CIExtendedStage source={0};
    R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    if(r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&binding) ||
        r2_ci_prepared_extended_read_tx(p->work,&p->manifest,c->pending->receipt,&actual,&source,&state)!=1 ||
        state!=R2_CI_KINTENT_PENDING || !r2_ci_prepared_extended_same(c->pending,&actual)) return -1;
    int n=r2_ci_extended_result_replay_named_tx(knowledge,R2_CI_STAGE_NAMES_LEGACY,&actual,&source);
    if(n<0) return -1;
    if(n==1) {c->semantic=3;return 0;}
    R2CIPreparedExtendedFrameSelection selected={0};
    n=r2_ci_prepared_extended_select_tx(p->work,knowledge,&p->manifest,&actual,&c->selection->fresh,&selected);
    if(n<0) return -1;
    if(!n || !r2_ci_prepared_extended_epochs_same(&selected.fresh,&c->selection->fresh) ||
        !r2_ci_prepared_extended_frame_same(&selected,c->selection)) {
        c->semantic=0;return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;
    }
    R2CIExtendedFreshness next=selected.fresh;
    if(selected.frame.kind==R2_CI_MANIFEST_SOURCE) {
        if(!c->observation) return -1;
        n=r2_ci_prepared_extended_observation_tx(knowledge,&selected.frame.data.source.observed,c->observation);
        if(n<0) return -1;
        if(n!=1) {c->semantic=n;return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;}
        const R2CIRevision *now=&c->observation->evidence.revision;
        unsigned char chain[32];
        if(r2_ci_extended_delivery_hash("R2-CI-delivery-source-v1",next.chain,selected.frame.digest,
            selected.position,now->observation,now->digest,chain) ||
            r2_ci_extended_observation_append_tx(knowledge,actual.offer.manifest,selected.position,now,next.delivery_epoch)) return -1;
        memcpy(next.chain,chain,32);next.delivery_epoch++;next.sources++;
    } else if(selected.frame.kind!=R2_CI_MANIFEST_SYNTHESIS || c->observation ||
        r2_ci_extended_observation_absent_tx(knowledge,actual.offer.manifest,selected.position)) return -1;
    next.position=selected.position;
    R2CIExtendedFreshness after={0};
    if(r2_ci_prepared_extended_epochs_tx(knowledge,&actual,&selected.stage,&after) ||
        !r2_ci_prepared_extended_epochs_same(&next,&after)) return -1;
    c->next=next;c->semantic=1;return 0;
}

typedef struct {
    const R2CIPreparedManifest *manifest;
    const R2CIExtendedPending *pending;
    const R2CIPreparedExtendedFrameSelection *selection;
    const R2CIPreparedExtendedObservation *observation;
    int eligibility_rejected;
    R2CIKnowledgeIntentState state;
} R2CIPreparedExtendedDisposition;
/* Existing committed result always wins. Otherwise only an exact current
 * negative observation or the original terminal eligibility predicate
 * can retire the operation. A retry or malformed store stays pending. */
static inline int r2_ci_prepared_extended_disposition_callback(sqlite3 *work,sqlite3 *knowledge,void *context)
{
    R2CIPreparedExtendedDisposition *c=context;
    R2CIPreparedExtendedReplay replay={.manifest=c->manifest,.pending=c->pending};
    int n=r2_ci_prepared_extended_replay_callback(work,knowledge,&replay);
    if(n<0) return -1;
    if(n==1) {c->state=R2_CI_KINTENT_APPLIED;return 1;}
    R2CIExtendedPending actual={0};R2CIExtendedStage source={0},dest={0};
    R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    if(r2_ci_prepared_extended_read_tx(work,c->manifest,c->pending->receipt,&actual,&source,&state)!=1 ||
        state!=R2_CI_KINTENT_PENDING || !r2_ci_prepared_extended_same(c->pending,&actual)) return -1;
    n=r2_ci_prepared_extended_verified_tx(knowledge,&actual,&source,&dest);
    if(n!=1) return n;
    if(c->observation) {
        R2CIPreparedExtendedFrameSelection selected={.stage=dest,.position=c->selection->position};
        if(r2_ci_prepared_extended_epochs_tx(knowledge,&actual,&dest,&selected.fresh)) return -1;
        if(selected.fresh.stage_epoch!=c->selection->fresh.stage_epoch) return 0;
        if(selected.position<=0 || selected.position>dest.position ||
            r2_ci_stage_read_named(knowledge,R2_CI_STAGE_NAMES_LEGACY,actual.offer.manifest,
                selected.position,&selected.frame)!=1) return -1;
        if(!r2_ci_prepared_extended_frame_same(&selected,c->selection) || selected.frame.kind!=R2_CI_MANIFEST_SOURCE)
            return 0;
        n=r2_ci_prepared_extended_observation_tx(knowledge,&selected.frame.data.source.observed,c->observation);
    } else if(c->eligibility_rejected) {
        R2CIExtendedPublication plan={0};
        R2CIIndexTokens tokens={.target=actual.target,.journal=actual.journal};
        n=r2_ci_extended_publication_check_tx(knowledge,R2_CI_STAGE_NAMES_LEGACY,&actual,&dest,
            &c->selection->fresh,r2_ci_prepared_knowledge_bound_tx,c->manifest,&tokens,&plan);
    } else return 0;
    if(n<0) return -1;
    if(n!=2) return 0;
    n=r2_ci_extended_pending_finish_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,&actual,R2_CI_KINTENT_OBSOLETE);
    if(n==1) c->state=R2_CI_KINTENT_OBSOLETE;
    return n;
}
static inline R2CIPreparedExtendedFreshStatus r2_ci_prepared_extended_dispose(R2CIPreparedConnections *p,
    const size_t quota[5],const R2CIExtendedPending *pending,const R2CIPreparedExtendedFrameSelection *selection,
    const R2CIPreparedExtendedObservation *observation,int rejected,int published)
{
    R2CIPreparedExtendedDisposition c={.manifest=&p->manifest,.pending=pending,.selection=selection,
        .observation=observation,.eligibility_rejected=rejected,.state=R2_CI_KINTENT_PENDING};
    R2CIPreparedAckResult rc=r2_ci_prepared_reasoning_ack_current(p,quota,R2_CI_PREPARED_REASON_ACK_EXTENDED,pending->receipt,
        r2_ci_prepared_extended_disposition_callback,&c);
    if(rc==R2_CI_PREPARED_ACK_COMMITTED)
        return c.state==R2_CI_KINTENT_APPLIED?R2_CI_PREPARED_EXT_FRESH_APPLIED:R2_CI_PREPARED_EXT_FRESH_OBSOLETE;
    if(published || rc==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || rc==R2_CI_PREPARED_ACK_CLEANUP_FAILED)
        return R2_CI_PREPARED_EXT_FRESH_RECOVERY_REQUIRED;
    return rc==R2_CI_PREPARED_ACK_NO_RECEIPT?R2_CI_PREPARED_EXT_FRESH_WAIT:R2_CI_PREPARED_EXT_FRESH_ERROR;
}

static inline int r2_ci_prepared_extended_publish_callback(sqlite3 *knowledge,void *context)
{
    R2CIPreparedExtendedAdvance *c=context;R2CIPreparedConnections *p=c->p;
    c->semantic=-1;
    if(sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    c->work_owned=1;
    R2CIPreparedAuxBinding binding={0};R2CIExtendedPending actual={0};R2CIExtendedStage source={0},dest={0};
    R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    if(r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&binding) ||
        r2_ci_prepared_extended_read_tx(p->work,&p->manifest,c->pending->receipt,&actual,&source,&state)!=1 ||
        state!=R2_CI_KINTENT_PENDING || !r2_ci_prepared_extended_same(c->pending,&actual)) return -1;
    int n=r2_ci_extended_result_replay_named_tx(knowledge,R2_CI_STAGE_NAMES_LEGACY,&actual,&source);
    if(n<0) return -1;
    if(n==1) {c->semantic=3;return 0;}
    n=r2_ci_prepared_extended_verified_tx(knowledge,&actual,&source,&dest);
    if(n!=1) {c->semantic=n;return n==0?R2_CI_PREPARED_WRITE_CALLBACK_RETRY:-1;}
    R2CIIndexTokens tokens={.target=actual.target,.journal=actual.journal};
    c->semantic=r2_ci_extended_publish_owned_tx(knowledge,R2_CI_STAGE_NAMES_LEGACY,&actual,&dest,
        &c->selection->fresh,r2_ci_prepared_knowledge_bound_tx,&p->manifest,&tokens);
    if(c->semantic==1) return 0;
    return c->semantic==0 || c->semantic==2?R2_CI_PREPARED_WRITE_CALLBACK_RETRY:-1;
}

/* One selected frame, or one final publication. Native I/O is performed
 * only after releasing all snapshots. Durable observation append and
 * its chain advance are committed before the caller retains progress. */
static inline R2CIPreparedExtendedFreshStatus r2_ci_prepared_extended_fresh_step(R2CIPreparedConnections *p,
    const size_t quota[5],const R2CIExtendedPending *pending,R2CIExtendedFreshness *fresh,
    R2CISourceReader read,void *native,int (*yield)(void *),void *yield_context)
{
    if(!quota || !pending || pending->receipt<=0 || !fresh || !read || !r2_ci_prepared_aux_connections(p))
        return R2_CI_PREPARED_EXT_FRESH_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_EXT_FRESH_YIELDED;
    R2CIPreparedOpenState open_state=r2_ci_prepared_connections_state(p);
    if(open_state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_aux_connections(p)?
        R2_CI_PREPARED_EXT_FRESH_ERROR:R2_CI_PREPARED_EXT_FRESH_RECOVERY_REQUIRED;
    if(open_state!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_EXT_FRESH_WAIT;
    R2CIPreparedAckResult ack=r2_ci_prepared_extended_replay(p,quota,pending);
    if(ack==R2_CI_PREPARED_ACK_COMMITTED) {*fresh=(R2CIExtendedFreshness){0};return R2_CI_PREPARED_EXT_FRESH_APPLIED;}
    if(ack==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || ack==R2_CI_PREPARED_ACK_CLEANUP_FAILED)
        return R2_CI_PREPARED_EXT_FRESH_RECOVERY_REQUIRED;
    if(ack!=R2_CI_PREPARED_ACK_NO_RECEIPT) return R2_CI_PREPARED_EXT_FRESH_ERROR;
    R2CIPreparedExtendedSelect c={.p=p,.quota=quota,.pending=pending,.fresh=fresh};
    int n=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_extended_select_callback,&c);
    if(n || c.cleanup) return n==-2 || c.cleanup?R2_CI_PREPARED_EXT_FRESH_RECOVERY_REQUIRED:
        n==1?R2_CI_PREPARED_EXT_FRESH_WAIT:R2_CI_PREPARED_EXT_FRESH_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_EXT_FRESH_YIELDED;
    R2CIPreparedExtendedObservation observation={0},*observed=NULL;
    int publish=!c.selection.position;
    if(!publish && c.selection.frame.kind==R2_CI_MANIFEST_SOURCE) {
        R2CIPreparedExtendedFreshStatus rc=r2_ci_prepared_extended_observe(p,&c.selection.frame,read,native,&observation);
        if(rc!=R2_CI_PREPARED_EXT_FRESH_ADVANCED) return rc;
        observed=&observation;
    }
    if(yield && yield(yield_context)) return R2_CI_PREPARED_EXT_FRESH_YIELDED;
    /* A changed dependency may invalidate its previous positive prefix.
       Check a negative observation directly under the exact ACK fence
       before deciding whether the full sweep needs restarting. */
    if(observed) {
        const R2CIRevision *r=&c.selection.frame.data.source.observed;
        if(observed->invalid_input || observation.evidence.resolution!=R2_CI_RESOLVED ||
            !r2_ci_revision_matches(r,&observation.evidence.revision)) {
            R2CIPreparedExtendedFreshStatus rc=r2_ci_prepared_extended_dispose(p,quota,pending,&c.selection,observed,0,0);
            *fresh=(R2CIExtendedFreshness){0};return rc;
        }
    }
    R2CIPreparedExtendedAdvance a={.p=p,.quota=quota,.pending=pending,.selection=&c.selection,.observation=observed,.semantic=-1};
    R2CIPreparedWriteResult rc=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        publish?r2_ci_prepared_extended_publish_callback:r2_ci_prepared_extended_advance_callback,&a);
    int cleanup=a.work_owned && r2_ci_prepared_rollback_owned(p->work);
    if(cleanup || rc==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || rc==R2_CI_PREPARED_WRITE_CLEANUP_FAILED) {
        p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};
        r2_ci_prepared_cut_proof_clear(&p->cut_proof);
        *fresh=(R2CIExtendedFreshness){0};return R2_CI_PREPARED_EXT_FRESH_RECOVERY_REQUIRED;
    }
    if(rc==R2_CI_PREPARED_WRITE_COMMITTED) {
        if(publish || a.semantic==3) {
            *fresh=(R2CIExtendedFreshness){0};
            return r2_ci_prepared_extended_dispose(p,quota,pending,&c.selection,NULL,0,1);
        }
        *fresh=a.next;
        return fresh->position==c.selection.stage.position?R2_CI_PREPARED_EXT_FRESH_READY:R2_CI_PREPARED_EXT_FRESH_ADVANCED;
    }
    *fresh=(R2CIExtendedFreshness){0};
    if(publish && a.semantic==2) return r2_ci_prepared_extended_dispose(p,quota,pending,&c.selection,NULL,1,0);
    return a.semantic==0?R2_CI_PREPARED_EXT_FRESH_WAIT:R2_CI_PREPARED_EXT_FRESH_ERROR;
}

typedef struct {
    R2CIPreparedReasonVisitCursor visit;
    int64_t active;
    R2CIExtendedFreshness fresh;
} R2CIPreparedExtendedFlight;
typedef enum {
    R2_CI_PREPARED_EXT_LANE_ERROR=-1,R2_CI_PREPARED_EXT_LANE_IDLE=0,
    R2_CI_PREPARED_EXT_LANE_STAGE,R2_CI_PREPARED_EXT_LANE_FRESH,
    R2_CI_PREPARED_EXT_LANE_APPLIED,R2_CI_PREPARED_EXT_LANE_OBSOLETE,
    R2_CI_PREPARED_EXT_LANE_WAIT,R2_CI_PREPARED_EXT_LANE_YIELDED,
    R2_CI_PREPARED_EXT_LANE_RECOVERY_REQUIRED
} R2CIPreparedExtendedLaneStatus;
static inline void r2_ci_prepared_extended_flight_clear(R2CIPreparedExtendedFlight *flight)
{flight->active=0;flight->fresh=(R2CIExtendedFreshness){0};}

static inline R2CIPreparedExtendedLaneStatus r2_ci_prepared_extended_flight_stage(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedExtendedFlight *flight,int64_t selected,int (*yield)(void *),void *yield_context)
{
    if(!flight || flight->active || flight->fresh.receipt || selected<=0) return R2_CI_PREPARED_EXT_LANE_ERROR;
    R2CIPreparedExtendedStageStatus stage=r2_ci_prepared_extended_stage_step(p,quota,selected,yield,yield_context);
    switch(stage) {
    case R2_CI_PREPARED_EXT_STAGE_ADVANCED:return R2_CI_PREPARED_EXT_LANE_STAGE;
    case R2_CI_PREPARED_EXT_STAGE_READY:
        flight->active=selected;return R2_CI_PREPARED_EXT_LANE_STAGE;
    case R2_CI_PREPARED_EXT_STAGE_APPLIED:return R2_CI_PREPARED_EXT_LANE_APPLIED;
    case R2_CI_PREPARED_EXT_STAGE_IDLE:return R2_CI_PREPARED_EXT_LANE_IDLE;
    case R2_CI_PREPARED_EXT_STAGE_WAIT:return R2_CI_PREPARED_EXT_LANE_WAIT;
    case R2_CI_PREPARED_EXT_STAGE_YIELDED:return R2_CI_PREPARED_EXT_LANE_YIELDED;
    case R2_CI_PREPARED_EXT_STAGE_RECOVERY_REQUIRED:return R2_CI_PREPARED_EXT_LANE_RECOVERY_REQUIRED;
    default:return R2_CI_PREPARED_EXT_LANE_ERROR;
    }
}

static inline int r2_ci_prepared_extended_flight_valid(const R2CIPreparedExtendedFlight *f)
{
    return f && f->active>=0 && f->fresh.receipt>=0 &&
        (f->fresh.receipt?f->active==f->fresh.receipt && f->fresh.position>0:!f->fresh.position);
}
static inline R2CIPreparedExtendedLaneStatus r2_ci_prepared_extended_flight_resume(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedExtendedFlight *flight,R2CISourceReader read,void *native,
    int (*yield)(void *),void *yield_context)
{
    if(!quota || !r2_ci_prepared_extended_flight_valid(flight) || !flight->active ||
        !read || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_EXT_LANE_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_EXT_LANE_YIELDED;
    R2CIPreparedOpenState open=r2_ci_prepared_connections_state(p);
    if(open==R2_CI_PREPARED_OPEN_INVALID) {
        if(!r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_EXT_LANE_RECOVERY_REQUIRED;
        r2_ci_prepared_extended_flight_clear(flight);return R2_CI_PREPARED_EXT_LANE_ERROR;
    }
    if(open!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_EXT_LANE_WAIT;
    R2CIExtendedPending pending={0};R2CIExtendedStage stage={0};R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    int n=r2_ci_prepared_extended_read(p,quota,flight->active,&pending,&stage,&state);
    if(n==-2) return R2_CI_PREPARED_EXT_LANE_RECOVERY_REQUIRED;
    if(n!=1) {
        r2_ci_prepared_extended_flight_clear(flight);
        return n<0?R2_CI_PREPARED_EXT_LANE_ERROR:R2_CI_PREPARED_EXT_LANE_IDLE;
    }
    R2CIPreparedExtendedFreshStatus rc=r2_ci_prepared_extended_fresh_step(p,quota,&pending,&flight->fresh,read,native,yield,yield_context);
    if(rc==R2_CI_PREPARED_EXT_FRESH_ADVANCED || rc==R2_CI_PREPARED_EXT_FRESH_READY)
        return R2_CI_PREPARED_EXT_LANE_FRESH;
    if(rc==R2_CI_PREPARED_EXT_FRESH_YIELDED) return R2_CI_PREPARED_EXT_LANE_YIELDED;
    /* The fresh step owns invalidation of its prefix. Retain any
       unconsumed position and the exact active receipt on recovery. */
    if(rc==R2_CI_PREPARED_EXT_FRESH_RECOVERY_REQUIRED) return R2_CI_PREPARED_EXT_LANE_RECOVERY_REQUIRED;
    r2_ci_prepared_extended_flight_clear(flight);
    switch(rc) {
    case R2_CI_PREPARED_EXT_FRESH_APPLIED:return R2_CI_PREPARED_EXT_LANE_APPLIED;
    case R2_CI_PREPARED_EXT_FRESH_OBSOLETE:return R2_CI_PREPARED_EXT_LANE_OBSOLETE;
    case R2_CI_PREPARED_EXT_FRESH_WAIT:return R2_CI_PREPARED_EXT_LANE_WAIT;
    default:return R2_CI_PREPARED_EXT_LANE_ERROR;
    }
}
/* The finite round selects each pending operation once. Staging advances
 * one durable unit per round; a verified stage gets a disposable native
 * sweep. A blocked sweep releases its active selection so later receipts
 * are not starved. No host scheduling or inference is implicit here. */
static inline R2CIPreparedExtendedLaneStatus r2_ci_prepared_extended_lane_next(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedExtendedFlight *flight,R2CISourceReader read,void *native,
    int (*yield)(void *),void *yield_context,int64_t *receipt)
{
    if(!receipt) return R2_CI_PREPARED_EXT_LANE_ERROR;
    *receipt=0;
    if(!quota || !flight || !read || !r2_ci_prepared_aux_connections(p) || !r2_ci_prepared_extended_flight_valid(flight)) return R2_CI_PREPARED_EXT_LANE_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_EXT_LANE_YIELDED;
    if(!flight->active) {
        R2CIPreparedReasonVisitCursor previous=flight->visit;int64_t selected=0;
        R2CIPreparedReasonVisitStatus n=r2_ci_prepared_reason_visit(p,quota,R2_CI_REASON_VISIT_EXTENDED,
            &flight->visit,yield,yield_context,&selected);
        switch(n) {
        case R2_CI_PREPARED_REASON_VISIT_IDLE:return R2_CI_PREPARED_EXT_LANE_IDLE;
        case R2_CI_PREPARED_REASON_VISIT_WAIT:return R2_CI_PREPARED_EXT_LANE_WAIT;
        case R2_CI_PREPARED_REASON_VISIT_YIELDED:return R2_CI_PREPARED_EXT_LANE_YIELDED;
        case R2_CI_PREPARED_REASON_VISIT_RECOVERY_REQUIRED:return R2_CI_PREPARED_EXT_LANE_RECOVERY_REQUIRED;
        case R2_CI_PREPARED_REASON_VISIT_SELECTED:break;
        default:return R2_CI_PREPARED_EXT_LANE_ERROR;
        }
        R2CIPreparedExtendedLaneStatus rc=r2_ci_prepared_extended_flight_stage(p,quota,flight,selected,yield,yield_context);
        if(rc==R2_CI_PREPARED_EXT_LANE_YIELDED) {flight->visit=previous;return rc;}
        if(rc==R2_CI_PREPARED_EXT_LANE_RECOVERY_REQUIRED) flight->visit=previous;
        *receipt=selected;return rc;
    }
    int64_t selected=flight->active;
    R2CIPreparedExtendedLaneStatus rc=r2_ci_prepared_extended_flight_resume(p,quota,flight,read,native,yield,yield_context);
    if(rc!=R2_CI_PREPARED_EXT_LANE_YIELDED) *receipt=selected;
    return rc;
}

#endif
