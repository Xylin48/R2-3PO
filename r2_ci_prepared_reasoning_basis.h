#ifndef R2_CI_PREPARED_REASONING_BASIS_H
#define R2_CI_PREPARED_REASONING_BASIS_H
#include "r2_ci_prepared_evidence.h"
#include "r2_ci_prepared_read.h"
#include "r2_ci_reasoning_basis.h"

/* Retain only observation receipts, never native text. A stale result is
 * a witness for a subsequent fenced disposition, not permission to ACK
 * after another observation has changed the source. */
typedef enum {
    R2_CI_PREPARED_BASIS_ERROR=-1,R2_CI_PREPARED_BASIS_WAIT=0,
    R2_CI_PREPARED_BASIS_READY,R2_CI_PREPARED_BASIS_OBSOLETE,
    R2_CI_PREPARED_BASIS_YIELDED,R2_CI_PREPARED_BASIS_RECOVERY_REQUIRED
} R2CIPreparedBasisStatus;
typedef struct {
    size_t count,obsolete_slot;
    R2CIRevision retained[R2_CI_REASON_INPUT_MAX],fresh[R2_CI_REASON_INPUT_MAX];
    R2CIPreparedEvidence obsolete;
    int incomplete;
} R2CIPreparedReasonBasis;
static inline int r2_ci_prepared_reason_basis_valid(const R2CIRevision *v,size_t count)
{
    if(!v || !count || count>R2_CI_REASON_INPUT_MAX) return 0;
    for(size_t i=0;i<count;i++) {
        if(!r2_evidence_key_valid(&v[i].key) || v[i].key.owner!=R2_EVIDENCE_LIFE_LOG ||
            v[i].status!=R2_CI_RESOLVED || v[i].known!=R2_CI_REV_PRESENT ||
            v[i].revision<=0 || v[i].observation<v[i].revision) return 0;
        for(size_t j=0;j<i;j++) if(r2_evidence_key_equal(&v[i].key,&v[j].key)) return 0;
    }
    return 1;
}
/* Caller owns the current-cut fence. Recheck original operation identity
 * and all fresh revisions, or the single exact negative observation.
 * Newer identical positive observations are allowed; a changed negative
 * witness must be observed again before terminal disposition. */
static inline R2CIPreparedBasisStatus r2_ci_prepared_reason_basis_tx(sqlite3 *knowledge,
    const R2CIPreparedManifest *m,const R2CIRevision *retained,size_t count,const R2CIPreparedReasonBasis *b)
{
    if(!b || b->count!=count || !r2_ci_prepared_reason_basis_valid(retained,count) ||
        !r2_ci_prepared_knowledge_bound_tx(knowledge,m)) return R2_CI_PREPARED_BASIS_ERROR;
    for(size_t i=0;i<count;i++) if(!r2_ci_prepared_revision_equal(&retained[i],&b->retained[i])) return R2_CI_PREPARED_BASIS_ERROR;
    if(!b->obsolete_slot) {
        for(size_t i=0;i<count;i++) if(!r2_ci_revision_matches(&retained[i],&b->fresh[i]) ||
            b->fresh[i].observation<retained[i].observation) return R2_CI_PREPARED_BASIS_ERROR;
        int n=r2_ci_reasoning_basis_current_tx(knowledge,b->fresh,count);
        return n<0?R2_CI_PREPARED_BASIS_ERROR:n==1?R2_CI_PREPARED_BASIS_READY:R2_CI_PREPARED_BASIS_WAIT;
    }
    if(b->obsolete_slot>count) return R2_CI_PREPARED_BASIS_ERROR;
    const R2CIRevision *prior=&retained[b->obsolete_slot-1];const R2CIPreparedEvidence *v=&b->obsolete;
    if(v->owner.owner!=prior->key.owner || v->owner.status!=R2_CI_RESOLVED) return R2_CI_PREPARED_BASIS_ERROR;
    if(v->resolution==R2_CI_GENERATION_CHANGED && !v->has_revision) {
        if(!memcmp(v->owner.last_generation.bytes,prior->key.generation.bytes,16) || b->incomplete) return R2_CI_PREPARED_BASIS_ERROR;
    } else {
        if(!v->has_revision || !r2_evidence_key_equal(&v->revision.key,&prior->key) ||
            v->revision.observation<prior->observation || v->revision.revision<prior->revision ||
            v->revision.status!=v->resolution || memcmp(v->owner.last_generation.bytes,prior->key.generation.bytes,16)) return R2_CI_PREPARED_BASIS_ERROR;
        if(v->resolution!=R2_CI_MISSING && v->resolution!=R2_CI_GENERATION_CHANGED &&
            (v->resolution!=R2_CI_RESOLVED || (!b->incomplete && r2_ci_revision_matches(prior,&v->revision)))) return R2_CI_PREPARED_BASIS_ERROR;
    }
    R2CIRegistryOwner owner={0};int n=r2_ci_registry_read_tx(knowledge,prior->key.owner,&owner);
    if(n<0) return R2_CI_PREPARED_BASIS_ERROR;
    if(n!=1 || !r2_ci_prepared_owner_equal(&owner,&v->owner)) return R2_CI_PREPARED_BASIS_WAIT;
    if(v->has_revision) {
        R2CIRevision latest={0};n=r2_ci_revision_read_tx(knowledge,&prior->key,&latest);
        if(n<0) return R2_CI_PREPARED_BASIS_ERROR;
        if(n!=1 || !r2_ci_prepared_revision_equal(&latest,&v->revision)) return R2_CI_PREPARED_BASIS_WAIT;
    }
    return R2_CI_PREPARED_BASIS_OBSOLETE;
}
typedef struct {const R2CIPreparedManifest *manifest;const R2CIPreparedReasonBasis *basis;R2CIPreparedBasisStatus status;} R2CIPreparedBasisCheck;
static inline int r2_ci_prepared_reason_basis_check(sqlite3 *knowledge,void *context)
{
    R2CIPreparedBasisCheck *c=context;
    c->status=r2_ci_prepared_reason_basis_tx(knowledge,c->manifest,c->basis->retained,c->basis->count,c->basis);
    return c->status<0?-1:c->status==R2_CI_PREPARED_BASIS_WAIT?1:0;
}
/* Refresh every originally considered turn in receipt order. Use the
 * original complete-turn rule; a missing ref is NOT allocated by a
 * classification refresh. Stop on a known obsolete turn, but continue
 * past unavailable ones to discover later known changes. No payload is
 * retained, no disposition is written, and native I/O is outside locks. */
static inline R2CIPreparedBasisStatus r2_ci_prepared_reason_basis_refresh_proof(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,const R2CIRevision *retained,size_t count,R2CISourceReader read,void *context,
    int (*yield)(void *),void *yield_context,R2CIPreparedReasonBasis *out)
{
    if(!out) return R2_CI_PREPARED_BASIS_ERROR;
    *out=(R2CIPreparedReasonBasis){0};
    if(!read || !r2_ci_prepared_reason_basis_valid(retained,count) || !r2_ci_prepared_delivery_connections(source,knowledge)) return R2_CI_PREPARED_BASIS_ERROR;
    R2CIPreparedReasonBasis b={.count=count};int ready=1;
    memcpy(b.retained,retained,count*sizeof(*retained));
    for(size_t i=0;i<count;i++) {
        if(yield && yield(yield_context)) return R2_CI_PREPARED_BASIS_YIELDED;
        R2CIPreparedEvidence v={0};R2EvidenceScopedPage page={0};
        R2CIPreparedEvidenceStatus rc=r2_ci_prepared_evidence_observe_proof_using(source,knowledge,m,proof,
            &retained[i].key,read,context,0,1,&v,&page);
        int complete=v.has_revision && page.page.count==1 && r2_ci_turn_valid(page.page.records);
        r2_evidence_scoped_release(&page);
        if(rc==R2_CI_PREPARED_EVIDENCE_ERROR) return R2_CI_PREPARED_BASIS_ERROR;
        if(rc==R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED) return R2_CI_PREPARED_BASIS_RECOVERY_REQUIRED;
        if(rc==R2_CI_PREPARED_EVIDENCE_RETRY) {ready=0;continue;}
        if(rc!=R2_CI_PREPARED_EVIDENCE_RECORDED) return R2_CI_PREPARED_BASIS_WAIT;
        if(v.has_revision && (v.revision.observation<retained[i].observation || v.revision.revision<retained[i].revision)) return R2_CI_PREPARED_BASIS_WAIT;
        if(v.resolution==R2_CI_MISSING || v.resolution==R2_CI_GENERATION_CHANGED ||
            (v.resolution==R2_CI_RESOLVED && (!complete || !r2_ci_revision_matches(&retained[i],&v.revision)))) {
            b.obsolete_slot=i+1;b.obsolete=v;b.incomplete=v.resolution==R2_CI_RESOLVED && !complete;break;
        }
        if(v.resolution!=R2_CI_RESOLVED) ready=0;
        else b.fresh[i]=v.revision;
    }
    if(!ready && !b.obsolete_slot) return R2_CI_PREPARED_BASIS_WAIT;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_BASIS_YIELDED;
    R2CIPreparedBasisCheck c={m,&b,R2_CI_PREPARED_BASIS_ERROR};
    int rc=r2_ci_prepared_read_current_proof(source,knowledge,m,proof,r2_ci_prepared_reason_basis_check,&c);
    if(rc) return rc==-2?R2_CI_PREPARED_BASIS_RECOVERY_REQUIRED:
        rc==1?R2_CI_PREPARED_BASIS_WAIT:R2_CI_PREPARED_BASIS_ERROR;
    *out=b;return c.status;
}
static inline R2CIPreparedBasisStatus r2_ci_prepared_reason_basis_refresh(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,const R2CIRevision *retained,size_t count,R2CISourceReader read,void *context,
    int (*yield)(void *),void *yield_context,R2CIPreparedReasonBasis *out)
{return r2_ci_prepared_reason_basis_refresh_proof(source,knowledge,m,NULL,retained,count,read,context,yield,yield_context,out);}
#endif
