#ifndef R2_CI_PREPARED_KNOWLEDGE_SWEEP_H
#define R2_CI_PREPARED_KNOWLEDGE_SWEEP_H
#include "r2_ci_prepared_knowledge_dependency.h"

/* Disposable continuation: no native payload, transactions or durable
 * progress marker. The expanded digest identifies the complete original
 * manifest; the bounded source slots also retain exact receipt identity. */
typedef struct {
    R2EvidenceGeneration workspace,target,journal;
    int64_t receipt,thread,version,candidate;
    unsigned char review[32],expanded_digest[32];
    R2CIKnowledgeIntent decision;
    R2CIRevision sources[3];
    size_t count,total,next,negative;
    int expanded,unavailable;
    R2CIPreparedKnowledgeDependency witnesses[R2_CI_CONCEPT_SOURCE_MAX];
} R2CIPreparedKnowledgeSweep;
typedef enum {
    R2_CI_PREPARED_KSWEEP_ERROR=-1,R2_CI_PREPARED_KSWEEP_WAIT=0,
    R2_CI_PREPARED_KSWEEP_ADVANCED,R2_CI_PREPARED_KSWEEP_READY,
    R2_CI_PREPARED_KSWEEP_OBSOLETE,R2_CI_PREPARED_KSWEEP_YIELDED,
    R2_CI_PREPARED_KSWEEP_RECOVERY_REQUIRED
} R2CIPreparedKnowledgeSweepStatus;
static inline void r2_ci_prepared_knowledge_sweep_reset(R2CIPreparedKnowledgeSweep *s)
{memset(s,0,sizeof(*s));}
static inline size_t r2_ci_prepared_knowledge_sweep_count(const R2CIKnowledgeOperation *o)
{return o->expanded.receipt?o->expanded.manifest.count:o->count;}
static inline int r2_ci_prepared_knowledge_sweep_same(const R2CIPreparedKnowledgeSweep *s,const R2CIKnowledgeOperation *o)
{
    if(!s || !r2_ci_knowledge_operation_valid(o) || s->receipt!=o->receipt || s->thread!=o->thread ||
        s->version!=o->version || s->candidate!=o->review.candidate || s->count!=o->count ||
        s->total!=r2_ci_prepared_knowledge_sweep_count(o) || !s->total || s->total>R2_CI_CONCEPT_SOURCE_MAX ||
        s->next>s->total || s->negative>s->next ||
        memcmp(s->workspace.bytes,o->workspace.bytes,16) || memcmp(s->target.bytes,o->review.target.bytes,16) ||
        memcmp(s->journal.bytes,o->review.journal.bytes,16) || memcmp(s->review,o->review.digest,32) ||
        s->expanded!=!!o->expanded.receipt ||
        (s->expanded && memcmp(s->expanded_digest,o->expanded.digest,32)) ||
        s->decision.kind!=o->decision.kind ||
        memcmp(s->decision.slot,o->decision.slot,sizeof(s->decision.slot)) ||
        memcmp(s->decision.offset,o->decision.offset,sizeof(s->decision.offset)) ||
        memcmp(s->decision.length,o->decision.length,sizeof(s->decision.length))) return 0;
    for(size_t i=0;i<s->count;i++)
        if(!r2_ci_prepared_revision_equal(&s->sources[i],&o->sources[i])) return 0;
    return 1;
}
static inline void r2_ci_prepared_knowledge_sweep_start(R2CIPreparedKnowledgeSweep *s,const R2CIKnowledgeOperation *o)
{
    r2_ci_prepared_knowledge_sweep_reset(s);
    s->workspace=o->workspace;s->target=o->review.target;s->journal=o->review.journal;
    s->receipt=o->receipt;s->thread=o->thread;s->version=o->version;s->candidate=o->review.candidate;
    s->count=o->count;s->total=r2_ci_prepared_knowledge_sweep_count(o);s->decision=o->decision;
    s->expanded=!!o->expanded.receipt;
    memcpy(s->review,o->review.digest,32);
    if(s->expanded) memcpy(s->expanded_digest,o->expanded.digest,32);
    memcpy(s->sources,o->sources,o->count*sizeof(*o->sources));
}
/* Publication must check every positive witness under ONE current cut.
 * A negative witness authorizes only its exact still-current observation. */
static inline R2CIPreparedKnowledgeSweepStatus r2_ci_prepared_knowledge_sweep_tx(sqlite3 *knowledge,
    const R2CIPreparedManifest *m,const R2CIKnowledgeOperation *o,const R2CIPreparedKnowledgeSweep *s)
{
    if(!r2_ci_prepared_knowledge_operation_bound(m,o) || !r2_ci_prepared_knowledge_sweep_same(s,o))
        return R2_CI_PREPARED_KSWEEP_ERROR;
    if(s->negative) {
        const R2CIPreparedKnowledgeDependency *w=&s->witnesses[s->negative-1];
        if(w->slot!=s->negative-1) return R2_CI_PREPARED_KSWEEP_ERROR;
        R2CIPreparedKnowledgeDependencyStatus n=r2_ci_prepared_knowledge_dependency_tx(knowledge,m,o,w);
        return n==R2_CI_PREPARED_KDEP_OBSOLETE?R2_CI_PREPARED_KSWEEP_OBSOLETE:
            n==R2_CI_PREPARED_KDEP_WAIT?R2_CI_PREPARED_KSWEEP_WAIT:R2_CI_PREPARED_KSWEEP_ERROR;
    }
    if(s->unavailable || s->next!=s->total) return R2_CI_PREPARED_KSWEEP_WAIT;
    for(size_t i=0;i<s->total;i++) {
        if(s->witnesses[i].slot!=i) return R2_CI_PREPARED_KSWEEP_ERROR;
        R2CIPreparedKnowledgeDependencyStatus n=r2_ci_prepared_knowledge_dependency_tx(knowledge,m,o,&s->witnesses[i]);
        if(n==R2_CI_PREPARED_KDEP_WAIT) return R2_CI_PREPARED_KSWEEP_WAIT;
        if(n!=R2_CI_PREPARED_KDEP_READY) return R2_CI_PREPARED_KSWEEP_ERROR;
    }
    return R2_CI_PREPARED_KSWEEP_READY;
}
/* Exactly one native dependency per opportunity. An unavailable
 * cumulative source restarts the sweep (original semantics); bounded
 * operations still inspect later sources for a known obsolete witness.
 * A yield/recovery does not consume the current slot. */
static inline R2CIPreparedKnowledgeSweepStatus r2_ci_prepared_knowledge_sweep_step_proof(sqlite3 *source,
    sqlite3 *knowledge,const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,const R2CIKnowledgeOperation *o,R2CIPreparedKnowledgeSweep *s,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context)
{
    if(!s || !read || !r2_ci_prepared_knowledge_operation_bound(m,o) ||
        r2_ci_prepared_knowledge_sweep_count(o)>R2_CI_CONCEPT_SOURCE_MAX) return R2_CI_PREPARED_KSWEEP_ERROR;
    if(!r2_ci_prepared_knowledge_sweep_same(s,o)) r2_ci_prepared_knowledge_sweep_start(s,o);
    if(s->negative) return R2_CI_PREPARED_KSWEEP_OBSOLETE;
    if(s->next==s->total) {
        if(!s->unavailable) return R2_CI_PREPARED_KSWEEP_READY;
        r2_ci_prepared_knowledge_sweep_reset(s);return R2_CI_PREPARED_KSWEEP_WAIT;
    }
    R2CIPreparedKnowledgeDependency w={0};
    R2CIPreparedKnowledgeDependencyStatus rc=r2_ci_prepared_knowledge_dependency_refresh_proof(source,knowledge,m,proof,o,
        s->next,read,context,yield,yield_context,&w);
    switch(rc) {
        case R2_CI_PREPARED_KDEP_READY:
            s->witnesses[s->next++]=w;break;
        case R2_CI_PREPARED_KDEP_OBSOLETE:
            s->witnesses[s->next++]=w;s->negative=s->next;return R2_CI_PREPARED_KSWEEP_OBSOLETE;
        case R2_CI_PREPARED_KDEP_WAIT:
            if(s->expanded) {r2_ci_prepared_knowledge_sweep_reset(s);return R2_CI_PREPARED_KSWEEP_WAIT;}
            s->unavailable=1;s->next++;break;
        case R2_CI_PREPARED_KDEP_YIELDED: return R2_CI_PREPARED_KSWEEP_YIELDED;
        case R2_CI_PREPARED_KDEP_RECOVERY_REQUIRED: return R2_CI_PREPARED_KSWEEP_RECOVERY_REQUIRED;
        default: r2_ci_prepared_knowledge_sweep_reset(s);return R2_CI_PREPARED_KSWEEP_ERROR;
    }
    if(s->next<s->total) return R2_CI_PREPARED_KSWEEP_ADVANCED;
    if(!s->unavailable) return R2_CI_PREPARED_KSWEEP_READY;
    r2_ci_prepared_knowledge_sweep_reset(s);return R2_CI_PREPARED_KSWEEP_WAIT;
}
static inline R2CIPreparedKnowledgeSweepStatus r2_ci_prepared_knowledge_sweep_step(sqlite3 *source,
    sqlite3 *knowledge,const R2CIPreparedManifest *m,const R2CIKnowledgeOperation *o,R2CIPreparedKnowledgeSweep *s,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context)
{return r2_ci_prepared_knowledge_sweep_step_proof(source,knowledge,m,NULL,o,s,read,context,yield,yield_context);}
#endif
