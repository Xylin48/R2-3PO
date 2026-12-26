#ifndef R2_CI_PREPARED_TURN_CONTEXT_H
#define R2_CI_PREPARED_TURN_CONTEXT_H
#include "r2_ci_prepared_knowledge_delivery.h"
#include "r2_ci_prepared_read.h"
#include "r2_ci_turn_context.h"
#ifdef R2_TEST_PREPARED_LAYOUT
#include <stdio.h>
#endif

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
static inline int r2_ci_prepared_turn_verify_cut(R2CIPreparedConnections *p,
    R2CIPreparedTurnContextBinding *binding,const char *phase)
{
#ifdef R2_TEST_PREPARED_LAYOUT
    R2CIPreparedForegroundCutWitness witness={0};
    R2CIPreparedForegroundCutWitness *prior=r2_ci_foreground_cut_witness;
    r2_ci_foreground_cut_witness=&witness;
#else
    (void)phase;
#endif
    int rc=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        r2_ci_prepared_turn_cut_read,binding);
#ifdef R2_TEST_PREPARED_LAYOUT
    r2_ci_foreground_cut_witness=prior;
    if(rc)
        fprintf(stderr,"[R2 Foreground Cut] phase=%s rc=%d roles=%d ack=%lld applied=%lld head=%lld\n",
                phase,rc,witness.roles_verified,(long long)witness.source_ack,
                (long long)witness.target_applied,(long long)witness.source_head);
#endif
    return rc;
}
static inline int r2_ci_prepared_turn_context(R2CIPreparedConnections *p,
    const R2EvidenceGeneration *generation,const int64_t *ids,size_t count,
    const R2CITurnCueReceipt *observed,R2CISourceReader read,void *source,R2CITurnConceptContext *out)
{
    if(!out) return -1;
    *out=(R2CITurnConceptContext){0};
    if(!r2_ci_prepared_aux_connections(p) || !observed || !count ||
        count>R2_CI_CONTEXT_OBSERVED_CUES || !read) return -1;
    R2CIPreparedTurnContextBinding before={.manifest=&p->manifest},after={.manifest=&p->manifest};
    if(r2_ci_prepared_turn_verify_cut(p,&before,"before-native-read")) return -1;
    R2CIIndexTokens tokens=r2_ci_prepared_knowledge_tokens(&p->manifest);
    R2CITurnConceptContext v={0};
    int n=r2_ci_turn_concept_context_observed_limit_named_using(p->knowledge,&tokens.target,&tokens.journal,
        generation,ids,count,observed,count,read,source,r2_ci_prepared_turn_cut_bound_tx,&before,
        R2_CI_MANIFEST_NAMES_LEGACY,&tokens,&v);
    if(n<0 || !r2_ci_prepared_aux_connections(p)) {
#ifdef R2_TEST_PREPARED_LAYOUT
        fprintf(stderr,"[R2 Foreground Cut] phase=native-read rc=%d\n",n);
#endif
        return -1;
    }
    if(r2_ci_prepared_turn_verify_cut(p,&after,"after-native-read")) return -1;
    if(!r2_ci_prepared_cursor_equal(&before.cut,&after.cut)) return 0;
    if(n==1) *out=v;
    return n;
}
#endif
