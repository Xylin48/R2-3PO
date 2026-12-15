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

/* Both identities belong to the observation transaction. A replaced
 * change journal must not receive notifications for an older binding. */
static inline int r2_ci_workspace_refresh_index_bound(sqlite3 *index,const void *expected)
{
    const R2CICoordinator *binding=expected;R2EvidenceGeneration journal={0};
    return binding && r2_ci_target_bound(index,&binding->target) &&
        !r2_ci_delivery_token(index,&journal) && !memcmp(journal.bytes,binding->journal.bytes,16);
}

/* Observation is shared between layouts; it never modifies the
 * activation or holds a destination transaction across a native read. */
static inline int r2_ci_workspace_refresh_observe_using(sqlite3 *index,const R2CICoordinator *binding,
    R2CIIndexBinding layout,const void *layout_expected,R2CISourceReader read,void *source,
    R2CICueRefresh *v,int *revised_turn)
{
    if(!v || !revised_turn || !binding || !read) return -1;
    R2CIRegistryOwner owner={0};
    int rc=r2_ci_registry_probe_using(index,v->expected.key.owner,read,source,layout,layout_expected,
        layout?NULL:r2_ci_workspace_refresh_index_bound,binding,&owner);
    *revised_turn=0;
    if(!rc) {
        if(owner.status!=R2_CI_RESOLVED) v->observed=owner.status;
        else if(memcmp(owner.last_generation.bytes,v->expected.key.generation.bytes,16))
            v->observed=R2_CI_GENERATION_CHANGED;
        else {
            R2EvidenceScopedPage p={0};
            rc=r2_ci_revision_refresh_using(index,&v->expected.key,read,source,layout,layout_expected,
                layout?NULL:r2_ci_workspace_refresh_index_bound,binding,&v->latest,&p);
            *revised_turn=!rc && v->latest.key.owner==R2_EVIDENCE_LIFE_LOG &&
                v->latest.status==R2_CI_RESOLVED && p.page.count==1 &&
                r2_ci_turn_valid(p.page.records) &&
                r2_ci_revision_continues(&v->expected,&v->latest) &&
                v->latest.revision>v->expected.revision;
            r2_evidence_scoped_release(&p);
            if(!rc) rc=r2_ci_registry_dependencies_using(index,&v->expected,1,layout,layout_expected,&v->observed);
        }
    }
    return rc;
}

/* The source read has no workspace transaction. Recheck the selected
 * snapshot, not just the persistent identities: a suspended or replaced
 * activation must not authorize consolidation or advance a visit. */
static inline int r2_ci_workspace_refresh_snapshot_same(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,const R2CIWorkspace *selected)
{
    R2CICoordinator actual={0};R2CIWorkspace current={0};
    return !r2_ci_coordinator_binding_snapshot(work,queue,index,&actual,&current) &&
        r2_ci_coordinator_same(binding,&actual) && r2_ci_workspace_equal(selected,&current);
}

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
    R2CICoordinator actual={0};R2CIWorkspace w={0};
    if(!binding || !read || after<0 || through<after ||
        r2_ci_coordinator_binding_snapshot(work,queue,index,&actual,&w) ||
        !r2_ci_coordinator_same(binding,&actual)) return -1;
    R2CICueRefresh v={.workspace=w.store,.target=binding->target,.workspace_generation=w.generation};
    const R2CIActivation *a=NULL;
    for(size_t i=0;i<w.count;i++) {
        const R2CIActivation *p=&w.items[i];
        if(p->state==R2_CI_ACTIVE && p->id>after && p->id<=through && (!a || p->id<a->id)) a=p;
    }
    if(!a) {*out=v;return 0;}
    v.activation=a->id;v.expected=a->receipt;
    if(fault) fault->id=a->id;
    int revised_turn=0;
    int rc=r2_ci_workspace_refresh_observe_using(index,binding,NULL,NULL,read,source,&v,&revised_turn);
    /* A replacement binding is a global lane failure, even when no
       revised conversation was produced or the native probe failed.
       Do not skip a disposable cue visit or report progress against
       another store. Retain any committed native registry observation. */
    if(!r2_ci_workspace_refresh_snapshot_same(binding,work,queue,index,&w)) {
        if(fault) *fault=(R2CIPageFault){0};
        return -1;
    }
    if(rc) return -1;
    if(revised_turn) {
        R2CIResolution current=R2_CI_NOT_REQUESTED;
        if(r2_ci_registry_dependencies(index,&v.latest,1,&current) ||
            current!=R2_CI_RESOLVED ||
            r2_ci_job_enqueue_bound(queue,&binding->queue,&binding->target,&v.latest,&v.job)) {
            /* The bound enqueue can discover a replacement after the
               preflight. Distinguish this from a local admission fault. */
            if(fault && !r2_ci_workspace_refresh_snapshot_same(binding,work,queue,index,&w))
                *fault=(R2CIPageFault){0};
            return -1;
        }
        /* The admitted job remains durable; it does not prove the
           selected activation still belongs to the current snapshot. */
        if(!r2_ci_workspace_refresh_snapshot_same(binding,work,queue,index,&w)) {
            if(fault) *fault=(R2CIPageFault){0};
            return -1;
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
