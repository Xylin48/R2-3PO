#ifndef R2_CI_FORMATION_CONTRACT_H
#define R2_CI_FORMATION_CONTRACT_H
#include "r2_ci_registry.h"
#include "r2_input.h"

/* A retrieval opportunity is not a relationship or a native experience.
 * The two IDs name actual historical conversation records in the same
 * source generation. The owner will freshly resolve them before forming
 * any concept. This additive metadata lives in the existing derived queue.
 * No text, model result or source payload is stored here. */
typedef enum {
    R2_CI_FORM_PENDING=1,R2_CI_FORM_DECIDED,R2_CI_FORM_OBSOLETE,
    R2_CI_FORM_DEFERRED
} R2CIFormationState;
typedef struct {
    R2EvidenceGeneration queue,target,generation;
    int64_t id,prior,turn,candidate;
    R2CIFormationState state;
} R2CIFormationOffer;
static inline int r2_ci_formation_offer_valid(const R2CIFormationOffer *v)
{
    return v && v->id>0 && v->prior>0 && v->turn>v->prior &&
        r2_evidence_generation_valid(&v->queue) &&
        r2_evidence_generation_valid(&v->target) &&
        r2_evidence_generation_valid(&v->generation) &&
        v->state>=R2_CI_FORM_PENDING && v->state<=R2_CI_FORM_DEFERRED &&
        v->candidate>=0 && (v->state==R2_CI_FORM_DECIDED || !v->candidate);
}
static inline int r2_ci_formation_offer_same(const R2CIFormationOffer *a,const R2CIFormationOffer *b)
{
    return r2_ci_formation_offer_valid(a) && r2_ci_formation_offer_valid(b) &&
        a->id==b->id && a->prior==b->prior && a->turn==b->turn &&
        !memcmp(a->queue.bytes,b->queue.bytes,16) && !memcmp(a->target.bytes,b->target.bytes,16) &&
        !memcmp(a->generation.bytes,b->generation.bytes,16);
}

/* Capacity admission is a read-only, retryable scheduling decision,
 * never a native observation, terminal disposition or model result. */
typedef enum {
    R2_CI_FORM_PROBE_ERROR=-1,R2_CI_FORM_PROBE_ALLOW=0,
    R2_CI_FORM_PROBE_DEFER,R2_CI_FORM_PROBE_YIELD
} R2CIFormationProbeResult;
typedef R2CIFormationProbeResult (*R2CIFormationProbe)(const R2CIFormationOffer *,
    R2CISourceReader,void *,int (*)(void *),void *,void *);

#define R2_CI_FORMATION_TEXT_BYTES 1536
typedef enum {
    R2_CI_FORMATION_ERROR=-1,R2_CI_FORMATION_READY=0,
    R2_CI_FORMATION_WAIT,R2_CI_FORMATION_STALE,R2_CI_FORMATION_TOO_LARGE,
    R2_CI_FORMATION_YIELDED,R2_CI_FORMATION_RECOVERY_REQUIRED
} R2CIFormationPreparation;
typedef struct {
    R2CIFormationOffer offer;
    R2CIRevision receipts[2];
    size_t lengths[2];
    char user[2][R2_CI_FORMATION_TEXT_BYTES+1];
} R2CIFormationInput;
typedef struct {
    int propose;
    char predicate[257],scope[513];
    size_t offset[2],length[2];
} R2CIFormationDecision;
typedef struct {
    int64_t candidate;
    R2CIRevision receipts[2];
    size_t offset[2],length[2];
} R2CIFormationResult;

static inline int r2_ci_formation_input_valid(const R2CIFormationInput *in)
{
    if(!in || !r2_ci_formation_offer_valid(&in->offer) || in->offer.state!=R2_CI_FORM_PENDING) return 0;
    for(size_t i=0;i<2;i++) {
        const R2CIRevision *r=&in->receipts[i];
        if(!r2_evidence_key_valid(&r->key) || r->key.owner!=R2_EVIDENCE_LIFE_LOG ||
            r->key.id!=(i?in->offer.turn:in->offer.prior) ||
            memcmp(r->key.generation.bytes,in->offer.generation.bytes,16) ||
            r->revision<=0 || r->observation<r->revision || r->status!=R2_CI_RESOLVED ||
            r->known!=R2_CI_REV_PRESENT || !in->lengths[i] || in->lengths[i]>R2_CI_FORMATION_TEXT_BYTES ||
            in->user[i][in->lengths[i]] || memchr(in->user[i],0,in->lengths[i]) ||
            !r2_input_is_utf8(in->user[i])) return 0;
    }
    return 1;
}
/* Both endpoints belong to one observed registry snapshot. Distinguish
 * an ordinary superseded/unavailable receipt (0) from a malformed
 * observation or database read failure (-1). A newer observation of
 * unchanged bytes remains valid; a regressed observation does not. */
static inline int r2_ci_formation_basis_current_tx(sqlite3 *index,const R2CIFormationInput *in)
{
    if(!index || sqlite3_get_autocommit(index) || !r2_ci_formation_input_valid(in)) return -1;
    R2CIRegistryOwner owner={0};
    int n=r2_ci_registry_read_tx(index,R2_EVIDENCE_LIFE_LOG,&owner);
    if(n<0 || (n==1 && owner.status==R2_CI_INVALID)) return -1;
    if(!n || owner.status!=R2_CI_RESOLVED ||
        memcmp(owner.last_generation.bytes,in->offer.generation.bytes,16)) return 0;
    for(size_t i=0;i<2;i++) {
        const R2CIRevision *r=&in->receipts[i];
        R2CIRevision current={0};
        n=r2_ci_revision_read_tx(index,&r->key,&current);
        if(n<0 || (n==1 && current.status==R2_CI_INVALID)) return -1;
        if(!n || !r2_ci_revision_matches(r,&current) ||
            current.observation<r->observation) return 0;
    }
    return 1;
}
static inline int r2_ci_formation_decision_valid(const R2CIFormationInput *in,const R2CIFormationDecision *d)
{
    if(!r2_ci_formation_input_valid(in) || !d || (d->propose!=0 && d->propose!=1) ||
        !memchr(d->predicate,0,sizeof(d->predicate)) || !memchr(d->scope,0,sizeof(d->scope))) return 0;
    if(!d->propose) return !d->predicate[0] && !d->scope[0] &&
        !d->offset[0] && !d->offset[1] && !d->length[0] && !d->length[1];
    if(!d->predicate[0] || !d->scope[0] || !r2_input_is_utf8(d->predicate) || !r2_input_is_utf8(d->scope)) return 0;
    for(size_t i=0;i<2;i++) if(!d->length[i] || d->length[i]>512 ||
        d->offset[i]>in->lengths[i] || d->length[i]>in->lengths[i]-d->offset[i]) return 0;
    return 1;
}
#endif
