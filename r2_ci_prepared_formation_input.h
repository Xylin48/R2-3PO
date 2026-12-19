#ifndef R2_CI_PREPARED_FORMATION_INPUT_H
#define R2_CI_PREPARED_FORMATION_INPUT_H
#include "r2_ci_prepared_evidence.h"
#include "r2_ci_prepared_read.h"
#include "r2_ci_formation_contract.h"
#include "r2_ci_turn_text.h"

static inline int r2_ci_prepared_formation_offer_bound(const R2CIPreparedManifest *m,const R2CIFormationOffer *offer)
{
    return r2_ci_prepared_manifest_valid(m) && r2_ci_formation_offer_valid(offer) &&
        offer->state==R2_CI_FORM_PENDING && !memcmp(offer->queue.bytes,m->token[R2_CI_PREPARED_QUEUE_TOKEN],16) &&
        !memcmp(offer->target.bytes,m->token[R2_CI_PREPARED_TARGET_TOKEN],16);
}
/* Reuse the existing conversation validity, original user-field and UTF-8
 * rules. The payload belongs to the exact committed observation returned
 * by the prepared adapter, not a preview or a second unrelated read. */
typedef struct {
    R2EvidenceKey key;
    R2CIPreparedEvidence observed;
    R2CIFormationPreparation reason;
    int valid;
} R2CIPreparedFormationWitness;

static inline R2CIFormationPreparation r2_ci_prepared_formation_source_observed_proof(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,const R2EvidenceKey *key,R2CISourceReader read,void *context,
    R2CIRevision *out,char text[R2_CI_FORMATION_TEXT_BYTES+1],size_t *length,R2CIPreparedFormationWitness *witness)
{
    *out=(R2CIRevision){0};text[0]=0;*length=0;
    if(witness) *witness=(R2CIPreparedFormationWitness){0};
    R2CIPreparedEvidence v={0};R2EvidenceScopedPage p={0};
    R2CIPreparedEvidenceStatus status=r2_ci_prepared_evidence_observe_proof(source,knowledge,m,proof,key,read,context,1,&v,&p);
    R2CIFormationPreparation result=R2_CI_FORMATION_WAIT;
    if(status==R2_CI_PREPARED_EVIDENCE_ERROR) result=R2_CI_FORMATION_ERROR;
    else if(status==R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED) result=R2_CI_FORMATION_RECOVERY_REQUIRED;
    else if(status==R2_CI_PREPARED_EVIDENCE_RECORDED) {
        if(v.resolution==R2_CI_INVALID) result=R2_CI_FORMATION_ERROR;
        else if(v.resolution==R2_CI_MISSING || v.resolution==R2_CI_GENERATION_CHANGED) result=R2_CI_FORMATION_STALE;
        else if(v.resolution==R2_CI_RESOLVED) {
            const R2EvidenceField *f=p.page.count==1?r2_ci_reasoning_user(p.page.records):NULL;
            if(!f) result=R2_CI_FORMATION_STALE;
            else if(f->length>R2_CI_FORMATION_TEXT_BYTES) result=R2_CI_FORMATION_TOO_LARGE;
            else {
                memcpy(text,f->bytes,f->length);text[f->length]=0;
                if(r2_input_is_utf8(text)) {*out=v.revision;*length=f->length;result=R2_CI_FORMATION_READY;}
                else {text[0]=0;result=R2_CI_FORMATION_STALE;}
            }
        }
    }
    if(witness && status==R2_CI_PREPARED_EVIDENCE_RECORDED &&
        (result==R2_CI_FORMATION_STALE || result==R2_CI_FORMATION_TOO_LARGE))
        *witness=(R2CIPreparedFormationWitness){.key=*key,.observed=v,.reason=result,.valid=1};
    r2_evidence_scoped_release(&p);return result;
}

static inline R2CIFormationPreparation r2_ci_prepared_formation_source_observed(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,const R2EvidenceKey *key,R2CISourceReader read,void *context,
    R2CIRevision *out,char text[R2_CI_FORMATION_TEXT_BYTES+1],size_t *length,R2CIPreparedFormationWitness *witness)
{return r2_ci_prepared_formation_source_observed_proof(source,knowledge,m,NULL,key,read,context,out,text,length,witness);}
static inline R2CIFormationPreparation r2_ci_prepared_formation_source(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,const R2EvidenceKey *key,R2CISourceReader read,void *context,
    R2CIRevision *out,char text[R2_CI_FORMATION_TEXT_BYTES+1],size_t *length)
{return r2_ci_prepared_formation_source_observed(source,knowledge,m,key,read,context,out,text,length,NULL);}
typedef struct {const R2CIPreparedManifest *manifest;const R2CIFormationInput *input;} R2CIPreparedFormationCheck;
/* Both independent observations must still be usable in ONE current cut.
 * The later native read can invalidate the earlier one; never expose a
 * mixed pair. A newer observation of unchanged content is acceptable. */
static inline int r2_ci_prepared_formation_check_tx(sqlite3 *knowledge,void *context)
{
    R2CIPreparedFormationCheck *c=context;
    if(!r2_ci_prepared_knowledge_bound_tx(knowledge,c->manifest)) return -1;
    int basis=r2_ci_formation_basis_current_tx(knowledge,c->input);
    if(basis!=1) return basis<0?-1:1;
    for(size_t i=0;i<2;i++) {
        int64_t ref=0;const R2CIRevision *r=&c->input->receipts[i];
        int found=r2_ci_ref_read_tx(knowledge,&r->key,&ref);
        if(found<0) return -1;
        if(!found) return 1;
    }
    return 0;
}
/* The caller supplies an already selected exact queue offer. No queue
 * disposition or inference happens here. Yield only outside transactions;
 * partial observations can remain durable, but partial text never escapes. */
static inline R2CIFormationPreparation r2_ci_prepared_formation_prepare_observed_proof(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,const R2CIFormationOffer *offer,R2CISourceReader read,void *context,
    int (*yield)(void *),void *yield_context,R2CIFormationInput *out,R2CIPreparedFormationWitness *witness)
{
    if(!out) return R2_CI_FORMATION_ERROR;
    *out=(R2CIFormationInput){0};
    if(witness) *witness=(R2CIPreparedFormationWitness){0};
    if(!read || !r2_ci_prepared_formation_offer_bound(m,offer) ||
        !r2_ci_prepared_delivery_connections(source,knowledge)) return R2_CI_FORMATION_ERROR;
    R2CIFormationInput v={.offer=*offer};
    for(size_t i=0;i<2;i++) {
        if(yield && yield(yield_context)) return R2_CI_FORMATION_YIELDED;
        R2EvidenceKey key={offer->generation,R2_EVIDENCE_LIFE_LOG,i?offer->turn:offer->prior};
        R2CIFormationPreparation rc=r2_ci_prepared_formation_source_observed_proof(source,knowledge,m,proof,&key,read,context,&v.receipts[i],v.user[i],&v.lengths[i],witness);
        if(rc!=R2_CI_FORMATION_READY) return rc;
    }
    if(yield && yield(yield_context)) return R2_CI_FORMATION_YIELDED;
    R2CIPreparedFormationCheck check={m,&v};
    int rc=r2_ci_prepared_read_current_proof(source,knowledge,m,proof,r2_ci_prepared_formation_check_tx,&check);
    if(rc) return rc==-2?R2_CI_FORMATION_RECOVERY_REQUIRED:
        rc==1?R2_CI_FORMATION_WAIT:R2_CI_FORMATION_ERROR;
    *out=v;return R2_CI_FORMATION_READY;
}
static inline R2CIFormationPreparation r2_ci_prepared_formation_prepare_observed(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,const R2CIFormationOffer *offer,R2CISourceReader read,void *context,
    int (*yield)(void *),void *yield_context,R2CIFormationInput *out,R2CIPreparedFormationWitness *witness)
{return r2_ci_prepared_formation_prepare_observed_proof(source,knowledge,m,NULL,offer,read,context,yield,yield_context,out,witness);}
static inline R2CIFormationPreparation r2_ci_prepared_formation_prepare(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,const R2CIFormationOffer *offer,R2CISourceReader read,void *context,
    int (*yield)(void *),void *yield_context,R2CIFormationInput *out)
{return r2_ci_prepared_formation_prepare_observed(source,knowledge,m,offer,read,context,yield,yield_context,out,NULL);}
#endif
