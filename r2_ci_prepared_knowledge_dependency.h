#ifndef R2_CI_PREPARED_KNOWLEDGE_DEPENDENCY_H
#define R2_CI_PREPARED_KNOWLEDGE_DEPENDENCY_H
#include "r2_ci_prepared_knowledge_delivery.h"
#include "r2_ci_prepared_read.h"

/* One bounded native dependency observation, shared by ordinary and
 * cumulative knowledge delivery. A sensory mirror is not a user turn.
 * Retain identity and observation receipts only, not native text.
 * Neither this unit nor its revalidation changes an intent disposition. */
typedef enum {
    R2_CI_PREPARED_KDEP_ERROR=-1,R2_CI_PREPARED_KDEP_WAIT=0,
    R2_CI_PREPARED_KDEP_READY,R2_CI_PREPARED_KDEP_OBSOLETE,
    R2_CI_PREPARED_KDEP_YIELDED,R2_CI_PREPARED_KDEP_RECOVERY_REQUIRED
} R2CIPreparedKnowledgeDependencyStatus;
typedef struct {
    R2EvidenceGeneration workspace;
    int64_t receipt,thread,version;
    unsigned char review[32],expanded_digest[32];
    R2CIKnowledgeIntent decision;
    size_t slot;
    int expanded,invalid_input;
    R2CIRevision retained;
    R2CIPreparedEvidence observed;
} R2CIPreparedKnowledgeDependency;
static inline const R2CIRevision *r2_ci_prepared_knowledge_dependency_source(const R2CIKnowledgeOperation *o,size_t i)
{
    if(!r2_ci_knowledge_operation_valid(o)) return NULL;
    if(o->expanded.receipt) return i<o->expanded.manifest.count?&o->expanded.manifest.sources[i].source:NULL;
    return i<o->count?&o->sources[i]:NULL;
}
static inline int r2_ci_prepared_knowledge_dependency_same(const R2CIKnowledgeOperation *o,
    const R2CIPreparedKnowledgeDependency *d)
{
    if(!d) return 0;
    const R2CIRevision *r=r2_ci_prepared_knowledge_dependency_source(o,d->slot);
    return r && d->receipt==o->receipt && d->thread==o->thread && d->version==o->version &&
        !memcmp(d->workspace.bytes,o->workspace.bytes,16) && !memcmp(d->review,o->review.digest,32) &&
        d->expanded==!!o->expanded.receipt &&
        (!d->expanded || !memcmp(d->expanded_digest,o->expanded.digest,32)) &&
        d->decision.kind==o->decision.kind &&
        !memcmp(d->decision.slot,o->decision.slot,sizeof(d->decision.slot)) &&
        !memcmp(d->decision.offset,o->decision.offset,sizeof(d->decision.offset)) &&
        !memcmp(d->decision.length,o->decision.length,sizeof(d->decision.length)) &&
        r2_ci_prepared_revision_equal(&d->retained,r);
}
/* A positive observation may be superseded by identical bytes at a later
 * observation. A negative witness must remain exact: never use an old
 * negative observation to authorize a terminal ACK after another probe. */
static inline R2CIPreparedKnowledgeDependencyStatus r2_ci_prepared_knowledge_dependency_tx(sqlite3 *knowledge,
    const R2CIPreparedManifest *m,const R2CIKnowledgeOperation *o,const R2CIPreparedKnowledgeDependency *d)
{
    if(!r2_ci_prepared_knowledge_operation_bound(m,o) || !r2_ci_prepared_knowledge_dependency_same(o,d) ||
        !r2_ci_prepared_knowledge_bound_tx(knowledge,m)) return R2_CI_PREPARED_KDEP_ERROR;
    const R2CIRevision *r=&d->retained;const R2CIPreparedEvidence *v=&d->observed;
    if(v->owner.owner!=r->key.owner || v->owner.status!=R2_CI_RESOLVED || v->ref) return R2_CI_PREPARED_KDEP_ERROR;
    if(v->resolution==R2_CI_GENERATION_CHANGED && !v->has_revision) {
        if(d->invalid_input || !memcmp(v->owner.last_generation.bytes,r->key.generation.bytes,16)) return R2_CI_PREPARED_KDEP_ERROR;
    } else {
        if(!v->has_revision || !r2_evidence_key_equal(&v->revision.key,&r->key) ||
            v->revision.observation<r->observation || v->revision.revision<r->revision ||
            v->revision.status!=v->resolution || memcmp(v->owner.last_generation.bytes,r->key.generation.bytes,16))
            return R2_CI_PREPARED_KDEP_ERROR;
        if(v->resolution==R2_CI_RESOLVED && !d->invalid_input && r2_ci_revision_matches(r,&v->revision))
            return r2_ci_registry_dependency_tx(knowledge,&v->revision)==R2_CI_RESOLVED?
                R2_CI_PREPARED_KDEP_READY:R2_CI_PREPARED_KDEP_WAIT;
        if(v->resolution!=R2_CI_RESOLVED && v->resolution!=R2_CI_MISSING && v->resolution!=R2_CI_GENERATION_CHANGED)
            return R2_CI_PREPARED_KDEP_ERROR;
        if(d->invalid_input && v->resolution!=R2_CI_RESOLVED) return R2_CI_PREPARED_KDEP_ERROR;
    }
    R2CIRegistryOwner owner={0};int n=r2_ci_registry_read_tx(knowledge,r->key.owner,&owner);
    if(n<0) return R2_CI_PREPARED_KDEP_ERROR;
    if(n!=1 || !r2_ci_prepared_owner_equal(&owner,&v->owner)) return R2_CI_PREPARED_KDEP_WAIT;
    if(v->has_revision) {
        R2CIRevision latest={0};n=r2_ci_revision_read_tx(knowledge,&r->key,&latest);
        if(n<0) return R2_CI_PREPARED_KDEP_ERROR;
        if(n!=1 || !r2_ci_prepared_revision_equal(&latest,&v->revision)) return R2_CI_PREPARED_KDEP_WAIT;
    }
    return R2_CI_PREPARED_KDEP_OBSOLETE;
}
typedef struct {
    const R2CIPreparedManifest *manifest;
    const R2CIKnowledgeOperation *operation;
    const R2CIPreparedKnowledgeDependency *dependency;
    R2CIPreparedKnowledgeDependencyStatus status;
} R2CIPreparedKnowledgeDependencyCheck;
static inline int r2_ci_prepared_knowledge_dependency_check(sqlite3 *knowledge,void *context)
{
    R2CIPreparedKnowledgeDependencyCheck *c=context;
    c->status=r2_ci_prepared_knowledge_dependency_tx(knowledge,c->manifest,c->operation,c->dependency);
    return c->status<0?-1:c->status==R2_CI_PREPARED_KDEP_WAIT?1:0;
}
/* The original operation distinguishes bounded complete-turn/quote
 * validation from cumulative mirror validation. A single call observes
 * at most one retained dependency and allocates no canonical reference.
 * A later publication must recheck all witnesses under one current cut. */
static inline R2CIPreparedKnowledgeDependencyStatus r2_ci_prepared_knowledge_dependency_refresh_proof(sqlite3 *source,
    sqlite3 *knowledge,const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,const R2CIKnowledgeOperation *o,size_t slot,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,R2CIPreparedKnowledgeDependency *out)
{
    if(!out) return R2_CI_PREPARED_KDEP_ERROR;
    *out=(R2CIPreparedKnowledgeDependency){0};
    const R2CIRevision *r=r2_ci_prepared_knowledge_dependency_source(o,slot);
    if(!r || !read || !r2_ci_prepared_knowledge_operation_bound(m,o) ||
        !r2_ci_prepared_delivery_connections(source,knowledge)) return R2_CI_PREPARED_KDEP_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_KDEP_YIELDED;
    R2CIPreparedKnowledgeDependency d={.workspace=o->workspace,.receipt=o->receipt,.thread=o->thread,
        .version=o->version,.decision=o->decision,.slot=slot,.expanded=!!o->expanded.receipt,.retained=*r};
    memcpy(d.review,o->review.digest,32);
    if(d.expanded) memcpy(d.expanded_digest,o->expanded.digest,32);
    R2EvidenceScopedPage page={0};
    /* Give an accepted decision the same retry semantics as extended delivery. */
    R2CIPreparedEvidenceStatus rc=r2_ci_prepared_evidence_observe_proof_using(source,knowledge,m,proof,
        &r->key,read,context,0,1,&d.observed,&page);
    const R2CIPreparedEvidence *v=&d.observed;
    int malformed=0;
    if(rc==R2_CI_PREPARED_EVIDENCE_RECORDED && v->resolution==R2_CI_RESOLVED &&
        v->has_revision && r2_ci_revision_matches(r,&v->revision)) {
        if(d.expanded && page.page.count!=1) malformed=1;
        else if(r->key.owner==R2_EVIDENCE_LIFE_LOG) {
            const R2EvidenceField *f=page.page.count==1?r2_ci_reasoning_user(page.page.records):NULL;
            int valid=r2_ci_reasoning_admissible_user(f);
            if(valid && !d.expanded && o->decision.kind==R2_CI_KNOWLEDGE_REAFFIRM)
                for(size_t j=0;j<2;j++) if(o->decision.slot[j]==slot+1)
                    valid=o->decision.offset[j]<=f->length && o->decision.length[j]<=f->length-o->decision.offset[j];
            d.invalid_input=!valid;
        }
    }
    r2_evidence_scoped_release(&page);
    if(rc==R2_CI_PREPARED_EVIDENCE_ERROR || malformed ||
        (rc==R2_CI_PREPARED_EVIDENCE_RECORDED && v->resolution==R2_CI_INVALID))
        return R2_CI_PREPARED_KDEP_ERROR;
    if(rc==R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED) return R2_CI_PREPARED_KDEP_RECOVERY_REQUIRED;
    if(rc!=R2_CI_PREPARED_EVIDENCE_RECORDED ||
        (v->resolution!=R2_CI_RESOLVED && v->resolution!=R2_CI_MISSING && v->resolution!=R2_CI_GENERATION_CHANGED) ||
        (v->has_revision && (v->revision.observation<r->observation || v->revision.revision<r->revision)))
        return R2_CI_PREPARED_KDEP_WAIT;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_KDEP_YIELDED;
    R2CIPreparedKnowledgeDependencyCheck c={m,o,&d,R2_CI_PREPARED_KDEP_ERROR};
    int n=r2_ci_prepared_read_current_proof(source,knowledge,m,proof,r2_ci_prepared_knowledge_dependency_check,&c);
    if(n) return n==-2?R2_CI_PREPARED_KDEP_RECOVERY_REQUIRED:
        n==1?R2_CI_PREPARED_KDEP_WAIT:R2_CI_PREPARED_KDEP_ERROR;
    *out=d;return c.status;
}
static inline R2CIPreparedKnowledgeDependencyStatus r2_ci_prepared_knowledge_dependency_refresh(sqlite3 *source,
    sqlite3 *knowledge,const R2CIPreparedManifest *m,const R2CIKnowledgeOperation *o,size_t slot,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,R2CIPreparedKnowledgeDependency *out)
{return r2_ci_prepared_knowledge_dependency_refresh_proof(source,knowledge,m,NULL,o,slot,read,context,yield,yield_context,out);}
#endif
