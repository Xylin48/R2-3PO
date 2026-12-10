#ifndef R2_CI_WORKSPACE_REFRESH_H
#define R2_CI_WORKSPACE_REFRESH_H
#include "r2_ci_coordinator.h"
#include "r2_ci_page_fault.h"

/* Mutable evidence may change without a new Life Log ID. Re-observe one
 * selected active source per unit, through its actual owner. The existing
 * registry and change journal publish any observed dependency changes.
 * Do not rebind, suspend, retire or replace the cache activation here:
 * its original receipt remains available for the owner's reconsideration.
 * A corrected complete conversation also enters the existing consolidation
 * queue by its new revision; no second observation or episode is created. */
typedef struct {
    R2EvidenceGeneration workspace,target;
    int64_t workspace_generation,activation,job;
    R2CIRevision expected,latest;
    R2CIResolution observed;
} R2CICueRefresh;

/* 1 observed one cue; 0 no active cue in the finite range; -1 error.
 * Source unavailability is an observation, not a failed unit. No source
 * payload escapes this interface and no workspace transaction is held
 * while calling a native owner. A result does not establish present truth
 * or authorize resumption. The caller serializes derived connections. */
static inline int r2_ci_workspace_refresh_next_observed(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t after,int64_t through,
    R2CISourceReader read,void *source,R2CICueRefresh *out,R2CIPageFault *fault)
{
    if(fault) *fault=(R2CIPageFault){0};
    if(!out) return -1;
    *out=(R2CICueRefresh){0};
    R2CICoordinator actual={0};
    if(!binding || !read || after<0 || through<after ||
        r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(binding,&actual)) return -1;
    R2CIWorkspace w={0};
    if(r2_ci_workspace_load(work,&w) || memcmp(w.store.bytes,binding->workspace.bytes,16)) return -1;
    R2CICueRefresh v={.workspace=w.store,.target=binding->target,.workspace_generation=w.generation};
    const R2CIActivation *a=NULL;
    for(size_t i=0;i<w.count;i++) {
        const R2CIActivation *p=&w.items[i];
        if(p->state==R2_CI_ACTIVE && p->id>after && p->id<=through && (!a || p->id<a->id)) a=p;
    }
    if(!a) {*out=v;return 0;}
    v.activation=a->id;v.expected=a->receipt;
    if(fault) fault->id=a->id;
    R2CIRegistryOwner owner={0};
    if(r2_ci_registry_probe(index,a->receipt.key.owner,read,source,&owner)) return -1;
    if(owner.status!=R2_CI_RESOLVED) v.observed=owner.status;
    else if(memcmp(owner.last_generation.bytes,a->receipt.key.generation.bytes,16))
        v.observed=R2_CI_GENERATION_CHANGED;
    else {
        R2EvidenceScopedPage p={0};
        int rc=r2_ci_revision_refresh(index,&a->receipt.key,read,source,&v.latest,&p);
        int revised_turn=!rc && v.latest.key.owner==R2_EVIDENCE_LIFE_LOG &&
            v.latest.status==R2_CI_RESOLVED && p.page.count==1 &&
            r2_ci_turn_valid(p.page.records) && !r2_ci_revision_matches(&a->receipt,&v.latest);
        r2_evidence_scoped_release(&p);
        if(rc || r2_ci_registry_dependencies(index,&a->receipt,1,&v.observed)) return -1;
        if(revised_turn) {
            R2CIResolution current=R2_CI_NOT_REQUESTED;
            /* Binding replacement is a global lane failure, not a
               bad activation. Do not skip its disposable visit on that
               basis. Preserve the original registry observation. */
            R2EvidenceGeneration q={0},target={0},journal={0};
            if(!r2_ci_handoff_binding(queue,index,&q,&target) ||
                memcmp(q.bytes,binding->queue.bytes,16) ||
                memcmp(target.bytes,binding->target.bytes,16) ||
                r2_ci_delivery_token(index,&journal) ||
                memcmp(journal.bytes,binding->journal.bytes,16)) {
                if(fault) *fault=(R2CIPageFault){0};
                return -1;
            }
            if(r2_ci_registry_dependencies(index,&v.latest,1,&current) ||
                current!=R2_CI_RESOLVED ||
                r2_ci_job_enqueue_bound(queue,&binding->queue,&binding->target,&v.latest,&v.job)) return -1;
        }
    }
    if(fault) *fault=(R2CIPageFault){0};
    *out=v;return 1;
}
static inline int r2_ci_workspace_refresh_next(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t after,int64_t through,
    R2CISourceReader read,void *source,R2CICueRefresh *out)
{
    return r2_ci_workspace_refresh_next_observed(binding,work,queue,index,after,through,read,source,out,NULL);
}
#endif
