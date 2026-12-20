#ifndef R2_CI_PREPARED_FORMATION_LANE_H
#define R2_CI_PREPARED_FORMATION_LANE_H
#include "r2_ci_prepared_formation.h"
#include "r2_ci_formation_visit.h"

/* This disposable cursor belongs to the existing serialized scheduler.
 * No worker, durable inference state or new host topology is installed. */
typedef struct {int64_t after,through;} R2CIPreparedFormationCursor;
typedef enum {
    R2_CI_PREPARED_LANE_ERROR=-1,R2_CI_PREPARED_LANE_IDLE=0,
    R2_CI_PREPARED_LANE_PROGRESS,R2_CI_PREPARED_LANE_INPUT,R2_CI_PREPARED_LANE_YIELDED,
    R2_CI_PREPARED_LANE_RECOVERY_REQUIRED,R2_CI_PREPARED_LANE_CONTEXT_DEFERRED
} R2CIPreparedFormationLaneStatus;
typedef struct {
    int64_t selected;
    R2CIPreparedFormationStatus visit;
    R2CIFormationState disposition;
    R2CIPreparedDeliveryResult delivery;
    R2CIPreparedGroup group;
    R2CIFormationResult replayed;
} R2CIPreparedFormationLaneReport;

/* Queue selection uses the same finite identity-only query as legacy,
 * but reads the prepared queue identity and bound in one snapshot.
 * Only a successful released snapshot advances the cursor. */
static inline int r2_ci_prepared_formation_select(R2CIPreparedConnections *p,R2CIPreparedFormationCursor *cursor,int64_t *selected)
{
    if(!cursor || !selected) return -1;
    *selected=0;
    if(!r2_ci_prepared_formation_connections(p) || sqlite3_exec(p->queue,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIPreparedFormationCursor next=*cursor;int64_t id=0;
    int n=r2_ci_prepared_queue_bound_tx(p->queue,&p->manifest)?
        r2_ci_formation_visit_query(p->queue,&next.after,&next.through,&id):-1;
    if(r2_ci_prepared_rollback_owned(p->queue)) return -2;
    if(n<0) return -1;
    *cursor=next;*selected=id;return n;
}
typedef struct {
    const R2CIPreparedManifest *manifest;
    const R2CIFormationOffer *offer;
    R2CIFormationState requested,committed;
    const R2CIPreparedFormationWitness *witness;
    R2CIFormationResult result;
} R2CIPreparedFormationTerminal;
/* The source cut and knowledge snapshot stay pinned through queue commit.
 * A committed result always wins over stale/deferred disposition. Never
 * convert a missing/corrupt receipt into a DECIDED result or overwrite a
 * terminal candidate. Exact already-terminal replay is idempotent. */
static inline int r2_ci_prepared_formation_terminal_callback(sqlite3 *queue,sqlite3 *knowledge,void *context)
{
    R2CIPreparedFormationTerminal *c=context;R2CIFormationOffer actual={0};
    if(r2_ci_formation_offer_read_tx(queue,c->offer->id,0,&actual)!=1 ||
        !r2_ci_formation_offer_same(c->offer,&actual)) return -1;
    R2EvidenceGeneration target={0};memcpy(target.bytes,c->manifest->token[R2_CI_PREPARED_TARGET_TOKEN],16);
    int n=r2_ci_formation_result_read_owned_tx(knowledge,c->offer,r2_ci_prepared_knowledge_bound_tx,c->manifest,&target,&c->result);
    if(n<0) return -1;
    if(n) {
        if(r2_ci_formation_ack_projected_tx(queue,knowledge,c->offer,r2_ci_prepared_knowledge_bound_tx,c->manifest,&target,&c->result)!=1) return -1;
        c->committed=R2_CI_FORM_DECIDED;return 1;
    }
    if(actual.state==c->requested && !actual.candidate) {c->committed=c->requested;return 1;}
    if(actual.state!=R2_CI_FORM_PENDING) return -1;
    /* A new terminal non-result requires the original observation.
       A replay without that observation may ACK a result or verify a
       previous terminal state, but cannot invent a new disposition. */
    const R2CIPreparedFormationWitness *w=c->witness;
    if(!w || !w->valid || w->key.owner!=R2_EVIDENCE_LIFE_LOG ||
        memcmp(w->key.generation.bytes,c->offer->generation.bytes,16) ||
        (w->key.id!=c->offer->prior && w->key.id!=c->offer->turn) ||
        (c->requested==R2_CI_FORM_OBSOLETE?w->reason!=R2_CI_FORMATION_STALE:
         w->reason!=R2_CI_FORMATION_TOO_LARGE)) return -1;
    const R2CIPreparedEvidence *v=&w->observed;
    if(v->resolution==R2_CI_RESOLVED) {
        if(!v->ref) return -1;
    } else if(c->requested==R2_CI_FORM_DEFERRED ||
        (v->resolution!=R2_CI_MISSING && v->resolution!=R2_CI_GENERATION_CHANGED)) return -1;
    n=r2_ci_prepared_evidence_current_tx(knowledge,&w->key,v);
    if(n!=1) return n;
    if(r2_ci_formation_offer_finish_using_tx(queue,r2_ci_queue_legacy_identity,NULL,c->offer,c->requested,0)) return -1;
    c->committed=c->requested;return 1;
}
static inline R2CIPreparedAckResult r2_ci_prepared_formation_terminal_observed(R2CIPreparedConnections *p,
    const R2CIFormationOffer *offer,R2CIFormationState requested,const R2CIPreparedFormationWitness *witness,
    R2CIFormationState *committed,R2CIFormationResult *out)
{
    if(!committed || !out) return R2_CI_PREPARED_ACK_FAILED;
    *committed=0;*out=(R2CIFormationResult){0};
    if(!r2_ci_prepared_formation_connections(p) || !r2_ci_prepared_formation_offer_bound(&p->manifest,offer) ||
        (requested!=R2_CI_FORM_OBSOLETE && requested!=R2_CI_FORM_DEFERRED)) return R2_CI_PREPARED_ACK_FAILED;
    R2CIPreparedFormationTerminal c={.manifest=&p->manifest,.offer=offer,.requested=requested,.witness=witness};
    R2CIPreparedAckResult rc=r2_ci_prepared_formation_disposition_current_proof(p->episodic,p->knowledge,p->queue,
        &p->manifest,&p->cut_proof,offer->id,r2_ci_prepared_formation_terminal_callback,&c);
    if(rc==R2_CI_PREPARED_ACK_COMMITTED) {*committed=c.committed;*out=c.result;}
    return rc;
}
/* Existing explicit replay interface: no witness means no new non-result. */
static inline R2CIPreparedAckResult r2_ci_prepared_formation_terminal(R2CIPreparedConnections *p,
    const R2CIFormationOffer *offer,R2CIFormationState requested,R2CIFormationState *committed,R2CIFormationResult *out)
{return r2_ci_prepared_formation_terminal_observed(p,offer,requested,NULL,committed,out);}

/* One bounded projection recovery OR one finite offer visit per call.
 * A blocked/invalid offer advances the disposable round. Foreground
 * yield restores its position as in the existing scheduler, never
 * reversing durable observations. Recovery does not consume an offer.
 * The caller invokes the model only on INPUT and outside all locks. */
static inline R2CIPreparedFormationLaneStatus r2_ci_prepared_formation_next_probed(R2CIPreparedConnections *p,
    R2CIPreparedFormationCursor *cursor,R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,
    R2CIFormationProbe probe,void *probe_ctx,R2CIFormationInput *out,R2CIPreparedFormationLaneReport *report)
{
    if(!out || !report) return R2_CI_PREPARED_LANE_ERROR;
    *out=(R2CIFormationInput){0};*report=(R2CIPreparedFormationLaneReport){0};
    if(!cursor || cursor->after<0 || cursor->through<cursor->after || !read || !r2_ci_prepared_formation_connections(p)) return R2_CI_PREPARED_LANE_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_LANE_YIELDED;
    R2CIPreparedOpenState state=r2_ci_prepared_connections_state(p);
    if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_formation_connections(p)?
        R2_CI_PREPARED_LANE_ERROR:R2_CI_PREPARED_LANE_RECOVERY_REQUIRED;
    if(state!=R2_CI_PREPARED_OPEN_CURRENT) {
        if(yield && yield(yield_context)) return R2_CI_PREPARED_LANE_YIELDED;
        report->delivery=r2_ci_prepared_recover_one_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,&report->group);
        if(report->delivery==R2_CI_PREPARED_DELIVERY_COMMITTED_RELEASE_FAILED || report->delivery==R2_CI_PREPARED_DELIVERY_CLEANUP_FAILED) return R2_CI_PREPARED_LANE_RECOVERY_REQUIRED;
        return report->delivery<0?R2_CI_PREPARED_LANE_ERROR:R2_CI_PREPARED_LANE_PROGRESS;
    }
    R2CIPreparedFormationCursor saved=*cursor;int64_t selected=0;
    int n=r2_ci_prepared_formation_select(p,cursor,&selected);
    if(n==-2) return R2_CI_PREPARED_LANE_RECOVERY_REQUIRED;
    if(n<0) return R2_CI_PREPARED_LANE_ERROR;
    if(yield && yield(yield_context)) {*cursor=saved;return R2_CI_PREPARED_LANE_YIELDED;}
    if(!n) return R2_CI_PREPARED_LANE_IDLE;
    report->selected=selected;
    R2CIFormationOffer offer={0};n=r2_ci_prepared_formation_offer_read(p,selected,&offer);
    if(n==-2) {*cursor=saved;return R2_CI_PREPARED_LANE_RECOVERY_REQUIRED;}
    if(n<0) return R2_CI_PREPARED_LANE_ERROR;
    if(!n || offer.state!=R2_CI_FORM_PENDING) return R2_CI_PREPARED_LANE_PROGRESS;
    R2CIPreparedFormationWitness witness={0};R2CIFormationOffer observed={0};
    R2CIPreparedFormationStatus visit=r2_ci_prepared_formation_visit_probed(p,selected,read,context,yield,yield_context,
        probe,probe_ctx,out,&report->replayed,&observed,&witness);
    report->visit=visit;
    if(visit==R2_CI_PREPARED_FORM_YIELDED) {*cursor=saved;report->selected=0;return R2_CI_PREPARED_LANE_YIELDED;}
    if(visit==R2_CI_PREPARED_FORM_ERROR) return R2_CI_PREPARED_LANE_ERROR;
    if(visit==R2_CI_PREPARED_FORM_RECOVERY_REQUIRED) {*cursor=saved;return R2_CI_PREPARED_LANE_RECOVERY_REQUIRED;}
    if(visit==R2_CI_PREPARED_FORM_CONTEXT_DEFERRED)
        return r2_ci_formation_offer_same(&offer,&observed)?
            R2_CI_PREPARED_LANE_CONTEXT_DEFERRED:R2_CI_PREPARED_LANE_ERROR;
    if(visit==R2_CI_PREPARED_FORM_INPUT) {
        if(!r2_ci_formation_offer_same(&offer,&out->offer)) {*out=(R2CIFormationInput){0};return R2_CI_PREPARED_LANE_ERROR;}
        return R2_CI_PREPARED_LANE_INPUT;
    }
    if(visit==R2_CI_PREPARED_FORM_ACKED) report->disposition=R2_CI_FORM_DECIDED;
    if(visit==R2_CI_PREPARED_FORM_STALE || visit==R2_CI_PREPARED_FORM_TOO_LARGE) {
        R2CIFormationState requested=visit==R2_CI_PREPARED_FORM_STALE?R2_CI_FORM_OBSOLETE:R2_CI_FORM_DEFERRED;
        if(!r2_ci_formation_offer_same(&offer,&observed) || !witness.valid) return R2_CI_PREPARED_LANE_ERROR;
        if(yield && yield(yield_context)) {*cursor=saved;report->selected=0;return R2_CI_PREPARED_LANE_YIELDED;}
        R2CIPreparedAckResult rc=r2_ci_prepared_formation_terminal_observed(p,&offer,requested,&witness,&report->disposition,&report->replayed);
        if(rc==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || rc==R2_CI_PREPARED_ACK_CLEANUP_FAILED) {
            *cursor=saved;return R2_CI_PREPARED_LANE_RECOVERY_REQUIRED;
        }
        if(rc==R2_CI_PREPARED_ACK_NO_RECEIPT) {report->visit=R2_CI_PREPARED_FORM_WAIT;return R2_CI_PREPARED_LANE_PROGRESS;}
        if(rc!=R2_CI_PREPARED_ACK_COMMITTED) return R2_CI_PREPARED_LANE_ERROR;
    }
    return R2_CI_PREPARED_LANE_PROGRESS;
}
static inline R2CIPreparedFormationLaneStatus r2_ci_prepared_formation_next_mode(R2CIPreparedConnections *p,
    R2CIPreparedFormationCursor *cursor,R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,
    R2CIFormationInput *out,R2CIPreparedFormationLaneReport *report)
{return r2_ci_prepared_formation_next_probed(p,cursor,read,context,yield,yield_context,NULL,NULL,out,report);}
#endif
