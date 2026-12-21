#ifndef R2_CI_PREPARED_FORMATION_H
#define R2_CI_PREPARED_FORMATION_H
#include "r2_ci_prepared_formation_input.h"
#include "r2_ci_prepared_queue_ack.h"
#include "r2_ci_formation_result.h"

/* The existing serialized scheduler is the only disposition consumer.
 * Foreground admission may append offers, never alter a disposition.
 * No new worker, inference or host opt-in. A selected offer is one unit;
 * the caller owns the fair visit cursor and any stale/deferred policy. */
typedef enum {
    R2_CI_PREPARED_FORM_ERROR=-1,R2_CI_PREPARED_FORM_IDLE=0,
    R2_CI_PREPARED_FORM_INPUT,R2_CI_PREPARED_FORM_ACKED,R2_CI_PREPARED_FORM_WAIT,
    R2_CI_PREPARED_FORM_STALE,R2_CI_PREPARED_FORM_TOO_LARGE,R2_CI_PREPARED_FORM_YIELDED,
    R2_CI_PREPARED_FORM_RECONSIDER,R2_CI_PREPARED_FORM_RECOVERY_REQUIRED,
    R2_CI_PREPARED_FORM_CONTEXT_DEFERRED
} R2CIPreparedFormationStatus;

static inline int r2_ci_prepared_formation_connections(const R2CIPreparedConnections *p)
{
    return p && p->opened && r2_ci_prepared_manifest_valid(&p->manifest) && p->queue &&
        p->queue!=p->episodic && p->queue!=p->knowledge && sqlite3_get_autocommit(p->queue) &&
        !sqlite3_next_stmt(p->queue,NULL) && r2_ci_prepared_delivery_connections(p->episodic,p->knowledge);
}
/* Read the actual queue offer and its independent token in one snapshot.
 * An empty selection is not permission to create or reconstruct an offer. */
static inline int r2_ci_prepared_formation_offer_read(R2CIPreparedConnections *p,int64_t id,R2CIFormationOffer *out)
{
    if(!out) return -1;
    *out=(R2CIFormationOffer){0};
    if(!r2_ci_prepared_formation_connections(p) || id<=0 || sqlite3_exec(p->queue,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIFormationOffer value={0};
    int n=r2_ci_prepared_queue_bound_tx(p->queue,&p->manifest)?r2_ci_formation_offer_read_tx(p->queue,id,0,&value):-1;
    if(r2_ci_prepared_rollback_owned(p->queue)) return -2;
    if(n<0) return -1;
    if(n) *out=value;
    return n;
}
typedef struct {
    const R2CIPreparedManifest *manifest;
    const R2CIFormationOffer *offer;
    R2CIFormationResult result;
} R2CIPreparedFormationAckContext;
static inline int r2_ci_prepared_formation_ack_callback(sqlite3 *queue,sqlite3 *knowledge,void *context)
{
    R2CIPreparedFormationAckContext *c=context;R2CIFormationOffer actual={0};
    if(r2_ci_formation_offer_read_tx(queue,c->offer->id,0,&actual)!=1 ||
        !r2_ci_formation_offer_same(c->offer,&actual) ||
        (actual.state!=R2_CI_FORM_PENDING && actual.state!=R2_CI_FORM_DECIDED)) return -1;
    R2EvidenceGeneration target={0};memcpy(target.bytes,c->manifest->token[R2_CI_PREPARED_TARGET_TOKEN],16);
    int rc=r2_ci_formation_ack_projected_tx(queue,knowledge,c->offer,r2_ci_prepared_knowledge_bound_tx,
        c->manifest,&target,&c->result);
    return !rc && actual.state==R2_CI_FORM_DECIDED?-1:rc;
}
/* A committed result is replayed before a new native read or model call.
 * Do not return a result unless the independent queue commit succeeded. */
static inline R2CIPreparedAckResult r2_ci_prepared_formation_replay(R2CIPreparedConnections *p,
    const R2CIFormationOffer *offer,R2CIFormationResult *out)
{
    if(!out) return R2_CI_PREPARED_ACK_FAILED;
    *out=(R2CIFormationResult){0};
    if(!r2_ci_prepared_formation_connections(p) || !r2_ci_prepared_formation_offer_bound(&p->manifest,offer)) return R2_CI_PREPARED_ACK_FAILED;
    R2CIPreparedFormationAckContext c={.manifest=&p->manifest,.offer=offer};
    R2CIPreparedAckResult rc=r2_ci_prepared_formation_disposition_owned(p,offer->id,r2_ci_prepared_formation_ack_callback,&c);
    if(rc==R2_CI_PREPARED_ACK_COMMITTED) *out=c.result;
    return rc;
}
static inline R2CIPreparedFormationStatus r2_ci_prepared_formation_preparation_status(R2CIFormationPreparation rc)
{
    switch(rc) {
    case R2_CI_FORMATION_READY:return R2_CI_PREPARED_FORM_INPUT;
    case R2_CI_FORMATION_WAIT:return R2_CI_PREPARED_FORM_WAIT;
    case R2_CI_FORMATION_STALE:return R2_CI_PREPARED_FORM_STALE;
    case R2_CI_FORMATION_TOO_LARGE:return R2_CI_PREPARED_FORM_TOO_LARGE;
    case R2_CI_FORMATION_YIELDED:return R2_CI_PREPARED_FORM_YIELDED;
    case R2_CI_FORMATION_RECOVERY_REQUIRED:return R2_CI_PREPARED_FORM_RECOVERY_REQUIRED;
    default:return R2_CI_PREPARED_FORM_ERROR;
    }
}
static inline R2CIPreparedFormationStatus r2_ci_prepared_formation_visit_probed(R2CIPreparedConnections *p,int64_t id,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,
    R2CIFormationProbe probe,void *probe_ctx,R2CIFormationInput *out,R2CIFormationResult *replayed,R2CIFormationOffer *selected,R2CIPreparedFormationWitness *witness)
{
    if(!out || !replayed) return R2_CI_PREPARED_FORM_ERROR;
    *out=(R2CIFormationInput){0};*replayed=(R2CIFormationResult){0};
    if(selected) *selected=(R2CIFormationOffer){0};
    if(witness) *witness=(R2CIPreparedFormationWitness){0};
    if(!read || !r2_ci_prepared_formation_connections(p)) return R2_CI_PREPARED_FORM_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_FORM_YIELDED;
    R2CIPreparedOpenState state=r2_ci_prepared_connections_state(p);
    if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_formation_connections(p)?
        R2_CI_PREPARED_FORM_ERROR:R2_CI_PREPARED_FORM_RECOVERY_REQUIRED;
    if(state!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_FORM_WAIT;
    R2CIFormationOffer offer={0};int n=r2_ci_prepared_formation_offer_read(p,id,&offer);
    if(n==-2) return R2_CI_PREPARED_FORM_RECOVERY_REQUIRED;
    if(n<0) return R2_CI_PREPARED_FORM_ERROR;
    if(!n || offer.state==R2_CI_FORM_OBSOLETE || offer.state==R2_CI_FORM_DEFERRED) return R2_CI_PREPARED_FORM_IDLE;
    /* Exact decided replay uses the original pending offer identity; the
       semantic ACK verifies the actual terminal candidate on the queue. */
    offer.state=R2_CI_FORM_PENDING;offer.candidate=0;
    if(selected) *selected=offer;
    R2CIPreparedAckResult ack=r2_ci_prepared_formation_replay(p,&offer,replayed);
    if(ack==R2_CI_PREPARED_ACK_COMMITTED) return R2_CI_PREPARED_FORM_ACKED;
    if(ack==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || ack==R2_CI_PREPARED_ACK_CLEANUP_FAILED) return R2_CI_PREPARED_FORM_RECOVERY_REQUIRED;
    if(ack!=R2_CI_PREPARED_ACK_NO_RECEIPT) return R2_CI_PREPARED_FORM_ERROR;
    if(probe) {
        R2CIFormationProbeResult capacity=probe(&offer,read,context,yield,yield_context,probe_ctx);
        if(capacity==R2_CI_FORM_PROBE_YIELD || (yield && yield(yield_context)))
            return R2_CI_PREPARED_FORM_YIELDED;
        state=r2_ci_prepared_connections_state(p);
        if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_formation_connections(p)?
            R2_CI_PREPARED_FORM_ERROR:R2_CI_PREPARED_FORM_RECOVERY_REQUIRED;
        if(state!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_FORM_WAIT;
        R2CIFormationOffer current={0};
        n=r2_ci_prepared_formation_offer_read(p,id,&current);
        if(n==-2) return R2_CI_PREPARED_FORM_RECOVERY_REQUIRED;
        if(n!=1 || current.state!=R2_CI_FORM_PENDING ||
            !r2_ci_formation_offer_same(&offer,&current)) return R2_CI_PREPARED_FORM_ERROR;
        if(yield && yield(yield_context)) return R2_CI_PREPARED_FORM_YIELDED;
        if(capacity==R2_CI_FORM_PROBE_DEFER) return R2_CI_PREPARED_FORM_CONTEXT_DEFERRED;
        if(capacity!=R2_CI_FORM_PROBE_ALLOW) return R2_CI_PREPARED_FORM_ERROR;
    }
    R2CIFormationInput value={0};R2CIFormationPreparation prepared=r2_ci_prepared_formation_prepare_observed_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,&offer,read,context,yield,yield_context,&value,witness);
    if(prepared!=R2_CI_FORMATION_READY) return r2_ci_prepared_formation_preparation_status(prepared);
    R2CIFormationOffer actual={0};
    n=r2_ci_prepared_formation_offer_read(p,id,&actual);
    if(n==-2) return R2_CI_PREPARED_FORM_RECOVERY_REQUIRED;
    if(n!=1 || !r2_ci_formation_offer_same(&offer,&actual) ||
        actual.state!=R2_CI_FORM_PENDING) return R2_CI_PREPARED_FORM_ERROR;
    *out=value;return R2_CI_PREPARED_FORM_INPUT;
}
static inline R2CIPreparedFormationStatus r2_ci_prepared_formation_visit_observed(R2CIPreparedConnections *p,int64_t id,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,R2CIFormationInput *out,R2CIFormationResult *replayed,R2CIFormationOffer *selected,R2CIPreparedFormationWitness *witness)
{return r2_ci_prepared_formation_visit_probed(p,id,read,context,yield,yield_context,NULL,NULL,out,replayed,selected,witness);}
static inline R2CIPreparedFormationStatus r2_ci_prepared_formation_visit(R2CIPreparedConnections *p,int64_t id,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,R2CIFormationInput *out,R2CIFormationResult *replayed)
{return r2_ci_prepared_formation_visit_observed(p,id,read,context,yield,yield_context,out,replayed,NULL,NULL);}

typedef struct {
    const R2CIPreparedManifest *manifest;
    const R2CIFormationInput *input,*current;
    const R2CIFormationDecision *decision;
    R2CIFormationResult result;
    int semantic;
} R2CIPreparedFormationPublish;
/* An inference basis can legitimately age while the model runs outside
 * the placement lock. Recognize only a verified compatible advance.
 * A same-revision digest or payload disagreement is not that case. */
static inline int r2_ci_prepared_formation_advanced(const R2CIFormationInput *in,
    const R2CIFormationInput *current)
{
    int advanced=0;
    for(size_t i=0;i<2;i++) {
        const R2CIRevision *before=&in->receipts[i],*after=&current->receipts[i];
        if(!r2_ci_revision_continues(before,after)) return 0;
        if(after->revision>before->revision) advanced=1;
        else if(in->lengths[i]!=current->lengths[i] ||
            memcmp(in->user[i],current->user[i],in->lengths[i])) return 0;
    }
    return advanced;
}
static inline int r2_ci_prepared_formation_publish_callback(sqlite3 *knowledge,void *context)
{
    R2CIPreparedFormationPublish *c=context;R2EvidenceGeneration target={0};
    memcpy(target.bytes,c->manifest->token[R2_CI_PREPARED_TARGET_TOKEN],16);
    c->semantic=r2_ci_formation_publish_owned_tx(knowledge,c->input,c->decision,c->current,
        r2_ci_prepared_knowledge_bound_tx,c->manifest,&target,&c->result);
    /* Reconsideration has not published anything. Confirm that the
       refreshed pair still resolves in this pinned knowledge snapshot
       before asking the owner to retain its unchanged cut. */
    if(c->semantic==1 && r2_ci_prepared_formation_advanced(c->input,c->current) &&
        r2_ci_formation_basis_current_tx(knowledge,c->current)==1)
        return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;
    return c->semantic;
}
/* Revalidate both native records outside locks after inference, publish
 * the original inference-time receipts, and ACK separately. The queue
 * is re-read before publication; only this serialized disposition owner
 * can change it. A failed ACK must not cause another model operation. */
static inline R2CIPreparedFormationStatus r2_ci_prepared_formation_accept(R2CIPreparedConnections *p,
    const R2CIFormationInput *in,const R2CIFormationDecision *decision,R2CISourceReader read,void *context,R2CIFormationResult *out)
{
    if(!out) return R2_CI_PREPARED_FORM_ERROR;
    *out=(R2CIFormationResult){0};
    if(!r2_ci_prepared_formation_connections(p) || !read || !r2_ci_formation_decision_valid(in,decision) ||
        !r2_ci_prepared_formation_offer_bound(&p->manifest,&in->offer)) return R2_CI_PREPARED_FORM_ERROR;
    R2CIPreparedOpenState state=r2_ci_prepared_connections_state(p);
    if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_formation_connections(p)?
        R2_CI_PREPARED_FORM_ERROR:R2_CI_PREPARED_FORM_RECOVERY_REQUIRED;
    if(state!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_FORM_WAIT;
    R2CIPreparedAckResult ack=r2_ci_prepared_formation_replay(p,&in->offer,out);
    if(ack==R2_CI_PREPARED_ACK_COMMITTED) return R2_CI_PREPARED_FORM_ACKED;
    if(ack==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || ack==R2_CI_PREPARED_ACK_CLEANUP_FAILED) return R2_CI_PREPARED_FORM_RECOVERY_REQUIRED;
    if(ack!=R2_CI_PREPARED_ACK_NO_RECEIPT) return R2_CI_PREPARED_FORM_ERROR;
    R2CIFormationInput current={0};R2CIFormationPreparation prepared=r2_ci_prepared_formation_prepare_observed_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,&in->offer,read,context,NULL,NULL,&current,NULL);
    if(prepared!=R2_CI_FORMATION_READY) {
        if(prepared==R2_CI_FORMATION_STALE || prepared==R2_CI_FORMATION_TOO_LARGE) return R2_CI_PREPARED_FORM_RECONSIDER;
        return r2_ci_prepared_formation_preparation_status(prepared);
    }
    R2CIFormationOffer actual={0};
    int n=r2_ci_prepared_formation_offer_read(p,in->offer.id,&actual);
    if(n==-2) return R2_CI_PREPARED_FORM_RECOVERY_REQUIRED;
    if(n!=1 || !r2_ci_formation_offer_same(&in->offer,&actual) ||
        actual.state!=R2_CI_FORM_PENDING) return R2_CI_PREPARED_FORM_ERROR;
    R2CIPreparedFormationPublish publish={.manifest=&p->manifest,.input=in,.current=&current,.decision=decision,.semantic=-1};
    R2CIPreparedWriteResult written=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        r2_ci_prepared_formation_publish_callback,&publish);
    if(written==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || written==R2_CI_PREPARED_WRITE_CLEANUP_FAILED) return R2_CI_PREPARED_FORM_RECOVERY_REQUIRED;
    if(written==R2_CI_PREPARED_WRITE_FAILED && publish.semantic==1) return R2_CI_PREPARED_FORM_RECONSIDER;
    if(written!=R2_CI_PREPARED_WRITE_COMMITTED) return R2_CI_PREPARED_FORM_ERROR;
    ack=r2_ci_prepared_formation_replay(p,&in->offer,out);
    return ack==R2_CI_PREPARED_ACK_COMMITTED?R2_CI_PREPARED_FORM_ACKED:R2_CI_PREPARED_FORM_RECOVERY_REQUIRED;
}
#endif
