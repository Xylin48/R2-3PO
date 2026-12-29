#ifndef R2_CI_PREPARED_TURN_CONTEXT_H
#define R2_CI_PREPARED_TURN_CONTEXT_H
#include "r2_ci_prepared_knowledge_delivery.h"
#include "r2_ci_prepared_read.h"
#include "r2_ci_turn_context.h"

/* Detached foreground consumer. Projection locks are acquired in the
 * original source-before-target order, never across a native callback.
 * Both foreground snapshots must identify the same verified cut. */
typedef struct {
    const R2CIPreparedManifest *manifest;
    R2CIPreparedCursor cut;
} R2CIPreparedTurnContextBinding;

static inline int r2_ci_prepared_turn_cut_read(sqlite3 *knowledge,void *context)
{
    R2CIPreparedTurnContextBinding *b=context;
    return r2_ci_prepared_role_identity_tx(knowledge,b->manifest,R2_CI_PREPARED_KNOWLEDGE,&b->cut);
}
static inline int r2_ci_prepared_turn_cut_bound_tx(sqlite3 *knowledge,const void *context)
{
    const R2CIPreparedTurnContextBinding *b=context;R2CIPreparedCursor cut={0};
    return b && !r2_ci_prepared_role_identity_tx(knowledge,b->manifest,R2_CI_PREPARED_KNOWLEDGE,&cut) &&
        r2_ci_prepared_cursor_equal(&cut,&b->cut);
}
/* The classified entry point may identify authenticated projection debt
 * before any native read. The normal caller retains its original error
 * result; only the host scheduler can act on the classified status. */
static inline int r2_ci_prepared_turn_cut_read_scoped(sqlite3 *knowledge,void *context,
    const R2CIPreparedKnowledgeReadCut *cut)
{
    return r2_ci_prepared_knowledge_read_bound(knowledge,cut)?
        r2_ci_prepared_turn_cut_read(knowledge,context):-1;
}
static inline int r2_ci_prepared_turn_context_mode(R2CIPreparedConnections *p,
    const R2EvidenceGeneration *generation,const int64_t *ids,size_t count,
    const R2CITurnCueReceipt *observed,R2CISourceReader read,void *source,R2CITurnConceptContext *out,int classify)
{
    if(!out) return -1;
    *out=(R2CITurnConceptContext){0};
    if(!r2_ci_prepared_aux_connections(p) || !observed || !count ||
        count>R2_CI_CONTEXT_OBSERVED_CUES || !read) return -1;
    R2CIPreparedTurnContextBinding before={.manifest=&p->manifest},after={.manifest=&p->manifest};
    int first=classify?r2_ci_prepared_read_classified(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        r2_ci_prepared_turn_cut_read_scoped,&before):
        r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
            r2_ci_prepared_turn_cut_read,&before);
    if(first) return first==R2_CI_PREPARED_READ_PENDING?first:-1;
    R2CIIndexTokens tokens=r2_ci_prepared_knowledge_tokens(&p->manifest);
    R2CITurnConceptContext v={0};
    int n=r2_ci_turn_concept_context_observed_limit_named_using(p->knowledge,&tokens.target,&tokens.journal,
        generation,ids,count,observed,count,read,source,r2_ci_prepared_turn_cut_bound_tx,&before,
        R2_CI_MANIFEST_NAMES_LEGACY,&tokens,&v);
    if(n<0 || !r2_ci_prepared_aux_connections(p) ||
        r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
            r2_ci_prepared_turn_cut_read,&after)) return -1;
    if(!r2_ci_prepared_cursor_equal(&before.cut,&after.cut)) return 0;
    if(n==1) *out=v;
    return n;
}
static inline int r2_ci_prepared_turn_context(R2CIPreparedConnections *p,
    const R2EvidenceGeneration *generation,const int64_t *ids,size_t count,
    const R2CITurnCueReceipt *observed,R2CISourceReader read,void *source,R2CITurnConceptContext *out)
{
    return r2_ci_prepared_turn_context_mode(p,generation,ids,count,observed,read,source,out,0);
}
#endif
