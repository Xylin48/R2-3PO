#ifndef R2_CI_PREPARED_MAINTENANCE_H
#define R2_CI_PREPARED_MAINTENANCE_H
#include "r2_ci_prepared_candidate.h"
#include "r2_ci_inventory_native.h"

/* Historical coverage is sequential observation, never a simultaneous
 * native snapshot or permission to adopt a relation. Keep pending
 * projection, stale selection and committed-release failure distinct. */
typedef enum {
    R2_CI_PREPARED_MAINT_ERROR=-1,R2_CI_PREPARED_MAINT_IDLE=0,
    R2_CI_PREPARED_MAINT_PROGRESS,R2_CI_PREPARED_MAINT_COMPLETE,
    R2_CI_PREPARED_MAINT_RETRY,R2_CI_PREPARED_MAINT_NEED_CATALOG,
    R2_CI_PREPARED_MAINT_PENDING,R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED,
    R2_CI_PREPARED_MAINT_YIELDED
} R2CIPreparedMaintenanceStatus;
static inline R2CIPreparedMaintenanceStatus r2_ci_prepared_maint_cut(R2CIPreparedConnections *p)
{
    R2CIPreparedConceptStatus s=r2_ci_prepared_concept_cut(p);
    return s==R2_CI_PREPARED_CONCEPT_PROGRESS?R2_CI_PREPARED_MAINT_PROGRESS:
        s==R2_CI_PREPARED_CONCEPT_PENDING?R2_CI_PREPARED_MAINT_PENDING:s==R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED?
        R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED:R2_CI_PREPARED_MAINT_ERROR;
}
static inline R2CIPreparedMaintenanceStatus r2_ci_prepared_maint_evidence_status(R2CIPreparedEvidenceStatus s)
{
    switch(s) {
    case R2_CI_PREPARED_EVIDENCE_RECORDED:return R2_CI_PREPARED_MAINT_PROGRESS;
    case R2_CI_PREPARED_EVIDENCE_RETRY:return R2_CI_PREPARED_MAINT_RETRY;
    case R2_CI_PREPARED_EVIDENCE_PENDING:return R2_CI_PREPARED_MAINT_PENDING;
    case R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED:return R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED;
    default:return R2_CI_PREPARED_MAINT_ERROR;
    }
}
/* A later identical resolved observation does not invalidate coverage.
 * A negative observation is exact: it may not be used after another
 * registry or revision observation supersedes it. No native payload or
 * new canonical reference is needed to perform this check. */
static inline int r2_ci_prepared_maint_observed_tx(sqlite3 *index,
    const R2EvidenceKey *key,const R2CIPreparedEvidence *v)
{
    if(!v || v->ref) return -1;
    return r2_ci_prepared_evidence_current_tx(index,key,v);
}

typedef struct {
    const R2CIPreparedManifest *manifest;
    int64_t candidate;
    int catalog,semantic;
    R2CIInventoryState inventory;
    R2CIHistoryReduction history;
} R2CIPreparedDerivedStep;
static inline int r2_ci_prepared_derived_callback(sqlite3 *index,void *context)
{
    R2CIPreparedDerivedStep *c=context;
    if(!r2_ci_prepared_knowledge_bound_tx(index,c->manifest)) return -1;
    if(c->catalog) {
        R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(c->manifest);
        c->semantic=r2_ci_inventory_step_owned_tx(index,c->candidate,
            r2_ci_prepared_knowledge_bound_tx,c->manifest,&tokens,&c->inventory);
    } else c->semantic=r2_ci_history_reduce_step_owned_tx(index,c->candidate,
        r2_ci_prepared_knowledge_bound_tx,c->manifest,&c->history);
    return c->semantic<0?-1:0;
}
static inline R2CIPreparedMaintenanceStatus r2_ci_prepared_derived_step(R2CIPreparedConnections *p,
    int64_t candidate,int catalog,R2CIYield yield,void *yield_ctx,
    R2CIHistoryReduction *history,R2CIInventoryState *inventory)
{
    if(history) *history=(R2CIHistoryReduction){0};
    if(inventory) *inventory=(R2CIInventoryState){0};
    if(candidate<=0 || (catalog!=0 && catalog!=1) || (catalog?!inventory:!history) ||
        !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_MAINT_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_MAINT_YIELDED;
    R2CIPreparedMaintenanceStatus s=r2_ci_prepared_maint_cut(p);
    if(s!=R2_CI_PREPARED_MAINT_PROGRESS) return s;
    R2CIPreparedDerivedStep c={.manifest=&p->manifest,.candidate=candidate,.catalog=catalog,.semantic=-1};
    R2CIPreparedWriteResult n=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        r2_ci_prepared_derived_callback,&c);
    if(n==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || n==R2_CI_PREPARED_WRITE_CLEANUP_FAILED)
        return R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED;
    if(n!=R2_CI_PREPARED_WRITE_COMMITTED) return R2_CI_PREPARED_MAINT_ERROR;
    if(catalog) {
        *inventory=c.inventory;
        return !c.semantic?R2_CI_PREPARED_MAINT_IDLE:
            c.inventory.complete?R2_CI_PREPARED_MAINT_COMPLETE:R2_CI_PREPARED_MAINT_PROGRESS;
    }
    *history=c.history;
    return c.semantic==R2_CI_REDUCE_IDLE?R2_CI_PREPARED_MAINT_IDLE:
        c.semantic==R2_CI_REDUCE_COMPLETE?R2_CI_PREPARED_MAINT_COMPLETE:R2_CI_PREPARED_MAINT_PROGRESS;
}
#endif
