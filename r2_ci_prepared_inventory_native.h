#ifndef R2_CI_PREPARED_INVENTORY_NATIVE_H
#define R2_CI_PREPARED_INVENTORY_NATIVE_H
#include "r2_ci_prepared_maintenance.h"

/* One original inventory unit. The frozen catalog is a pass boundary,
 * not a second authoritative inventory. Native evidence delivery is
 * separate from coverage recording and no raw payload survives a visit. */
typedef struct {
    const R2CIPreparedManifest *manifest;
    int64_t candidate,now;
    R2CIInventorySweepResult semantic;
    R2CIInventoryNativeState prior,next;
    R2CIInventoryItem item;
    R2CIInventoryNativeObservation observation;
    R2CIPreparedEvidence witness;
} R2CIPreparedInventoryNative;
static inline int r2_ci_prepared_inventory_native_prepare(sqlite3 *index,void *context)
{
    R2CIPreparedInventoryNative *c=context;
    R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(c->manifest);
    sqlite3_int64 prior=sqlite3_total_changes64(index);
    c->semantic=r2_ci_inventory_native_prepare_owned_tx(index,c->candidate,c->now,
        r2_ci_prepared_knowledge_bound_tx,c->manifest,&tokens,&c->prior,&c->item);
    if(c->semantic<0) return -1;
    return sqlite3_total_changes64(index)-prior==(c->semantic==R2_CI_INV_SWEEP_PROGRESS)?0:-1;
}
static inline int r2_ci_prepared_inventory_native_record(sqlite3 *index,void *context)
{
    R2CIPreparedInventoryNative *c=context;
    int n=r2_ci_prepared_maint_observed_tx(index,&c->item.key,&c->witness);
    if(n!=1) {
        c->semantic=n<0?R2_CI_INV_SWEEP_ERROR:R2_CI_INV_SWEEP_RETRY;
        return n==0?R2_CI_PREPARED_WRITE_CALLBACK_RETRY:-1;
    }
    R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(c->manifest);
    sqlite3_int64 prior=sqlite3_total_changes64(index);
    c->semantic=r2_ci_inventory_native_record_owned_tx(index,&c->prior,&c->item,&c->observation,
        r2_ci_prepared_knowledge_bound_tx,c->manifest,&tokens,&c->next);
    sqlite3_int64 modified=sqlite3_total_changes64(index)-prior;
    /* The original record owner returns RETRY before any writes when
       the frozen pass or membership changed. Retain the exact cut only
       through the guarded no-change rollback, not a generic failure. */
    if(c->semantic==R2_CI_INV_SWEEP_RETRY && !modified)
        return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;
    if(c->semantic==R2_CI_INV_SWEEP_RETRY) c->semantic=R2_CI_INV_SWEEP_ERROR;
    return c->semantic==R2_CI_INV_SWEEP_PROGRESS && modified==2?0:-1;
}
static inline R2CIPreparedMaintenanceStatus r2_ci_prepared_inventory_native_step(R2CIPreparedConnections *p,
    int64_t candidate,int64_t now,R2CISourceReader read,void *native,R2CIYield yield,void *yield_ctx,
    R2CIInventoryNativeState *out)
{
    if(!out) return R2_CI_PREPARED_MAINT_ERROR;
    *out=(R2CIInventoryNativeState){0};
    if(candidate<=0 || now<0 || !read || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_MAINT_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_MAINT_YIELDED;
    R2CIPreparedMaintenanceStatus s=r2_ci_prepared_maint_cut(p);
    if(s!=R2_CI_PREPARED_MAINT_PROGRESS) return s;
    R2CIPreparedInventoryNative c={.manifest=&p->manifest,.candidate=candidate,.now=now,.semantic=R2_CI_INV_SWEEP_ERROR};
    R2CIPreparedWriteResult n=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        r2_ci_prepared_inventory_native_prepare,&c);
    if(n==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || n==R2_CI_PREPARED_WRITE_CLEANUP_FAILED)
        return R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED;
    if(n!=R2_CI_PREPARED_WRITE_COMMITTED) return R2_CI_PREPARED_MAINT_ERROR;
    if(c.semantic!=R2_CI_INV_SWEEP_READ_REQUIRED) {
        *out=c.prior;
        switch(c.semantic) {
        case R2_CI_INV_SWEEP_IDLE:return R2_CI_PREPARED_MAINT_IDLE;
        case R2_CI_INV_SWEEP_NEED_CATALOG:return R2_CI_PREPARED_MAINT_NEED_CATALOG;
        case R2_CI_INV_SWEEP_PROGRESS:return out->phase==R2_CI_INV_NATIVE_COMPLETE?
            R2_CI_PREPARED_MAINT_COMPLETE:R2_CI_PREPARED_MAINT_PROGRESS;
        case R2_CI_INV_SWEEP_RETRY:return R2_CI_PREPARED_MAINT_RETRY;
        default:return R2_CI_PREPARED_MAINT_ERROR;
        }
    }
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_MAINT_YIELDED;
    R2EvidenceScopedPage page={0};
    R2CIPreparedEvidenceStatus observed=r2_ci_prepared_evidence_observe_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        &c.item.key,read,native,0,&c.witness,&page);
    s=r2_ci_prepared_maint_evidence_status(observed);
    if(s==R2_CI_PREPARED_MAINT_PROGRESS) {
        c.observation.status=c.witness.resolution;
        if(c.witness.resolution==R2_CI_RESOLVED) {
            if(!c.witness.has_revision || page.page.count!=1 || !page.page.records) s=R2_CI_PREPARED_MAINT_ERROR;
            else {
                c.observation.receipt=c.witness.revision;
                c.observation.admissible=c.item.key.owner==R2_EVIDENCE_LIFE_LOG &&
                    r2_ci_reasoning_admissible_user(r2_ci_reasoning_user(page.page.records));
            }
        }
        if(!r2_ci_inventory_native_observation_valid(&c.item,&c.observation)) s=R2_CI_PREPARED_MAINT_ERROR;
    }
    r2_evidence_scoped_release(&page);
    if(s!=R2_CI_PREPARED_MAINT_PROGRESS) return s;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_MAINT_YIELDED;
    c.semantic=R2_CI_INV_SWEEP_ERROR;
    n=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        r2_ci_prepared_inventory_native_record,&c);
    if(n==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || n==R2_CI_PREPARED_WRITE_CLEANUP_FAILED)
        return R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED;
    if(n==R2_CI_PREPARED_WRITE_FAILED && c.semantic==R2_CI_INV_SWEEP_RETRY)
        return R2_CI_PREPARED_MAINT_RETRY;
    if(n!=R2_CI_PREPARED_WRITE_COMMITTED) return R2_CI_PREPARED_MAINT_ERROR;
    *out=c.next;return R2_CI_PREPARED_MAINT_PROGRESS;
}
#endif
