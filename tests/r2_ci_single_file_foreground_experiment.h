#ifndef R2_CI_SINGLE_FILE_FOREGROUND_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_FOREGROUND_EXPERIMENT_H
#include "r2_ci_single_file_operations_experiment.h"
#include "r2_ci_workspace_refresh.h"
#include "r2_ci_turn_bridge.h"
#include "r2_ci_turn_context.h"

/* Detached foreground adapters reuse the same native reader, revision,
 * receipt and bounded workspace semantics. No payload or native callback
 * is obtained inside a SQLite write transaction. No scheduler enrollment. */
static inline int r2_ci_single_file_activation_equal(const R2CIActivation *a,const R2CIActivation *b)
{
    return a && b && a->id==b->id && a->state==b->state && a->priority==b->priority &&
        a->receipt.observation==b->receipt.observation && r2_ci_revision_matches(&a->receipt,&b->receipt);
}

static inline int r2_ci_single_file_current_revision_tx(sqlite3 *db,const R2CIRevision *receipt,R2CIRevision *out)
{
    if(!db || sqlite3_get_autocommit(db) || !receipt || !out) return 0;
    return r2_ci_revision_read_tx(db,&receipt->key,out)==1 &&
        r2_ci_revision_matches(receipt,out) && out->observation>=receipt->observation;
}

static inline int r2_ci_single_file_acked_equal(const R2CIJob *a,const R2CIJob *b)
{
    return a && b && a->id==b->id && a->state==R2_CI_JOB_ACKED && b->state==R2_CI_JOB_ACKED &&
        a->attempt==b->attempt && a->episode>0 && a->episode==b->episode &&
        !memcmp(a->queue.bytes,b->queue.bytes,16) && !memcmp(a->target.bytes,b->target.bytes,16) &&
        a->input.observation==b->input.observation && r2_ci_revision_matches(&a->input,&b->input);
}

static inline int r2_ci_single_file_acked_tx(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t job,R2CIJob *out)
{
    if(!out) return -1;
    *out=(R2CIJob){0};
    if(!db || !expected || job<=0 || sqlite3_get_autocommit(db)) return -1;
    R2CIJob j={0};
    int n=r2_ci_job_read_using_tx(db,job,r2_ci_single_file_queue_identity,expected,&j);
    if(n!=1) return n;
    if(j.state!=R2_CI_JOB_ACKED) return 0;
    int64_t episode=0;
    n=r2_ci_receipt_tx(db,&j.input,&episode);
    if(n<0) return -1;
    if(!n || episode!=j.episode) return 0;
    *out=j;return 1;
}

static inline int r2_ci_single_file_acked_read(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t job,R2CIJob *out,R2CIWorkspace *workspace)
{
    if(workspace) *workspace=(R2CIWorkspace){0};
    if(!out) return -1;
    *out=(R2CIJob){0};
    if(!db || !expected || job<=0 || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIJob current={0};R2CICoordinator actual={0};R2CIWorkspace w={0};
    int n=!r2_ci_single_file_binding_tx(db,expected,&actual,&w)?
        r2_ci_single_file_acked_tx(db,expected,job,&current):-1;
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n==1) {
        *out=current;
        if(workspace) *workspace=w;
    }
    return n;
}

static inline R2CITurnResult r2_ci_single_file_turn_publish(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2EvidenceKey *key,R2CISourceReader read,void *source,R2CITurnBridge *out)
{
    if(!out) return R2_CI_TURN_ERROR;
    *out=(R2CITurnBridge){0};
    R2CITurnBridge result={0};
    R2CITurnResult n=r2_ci_turn_refresh_using(db,NULL,key,read,source,
        r2_ci_single_file_index_layout,expected,&result.receipt);
    if(n!=R2_CI_TURN_OK) return n;
    R2CISingleOwnedPrefix cut={0};
    if(r2_ci_single_file_begin_prefix(db,expected,&cut)) return R2_CI_TURN_ERROR;
    R2CIRevision current={0};
    int ok=r2_ci_single_file_current_revision_tx(db,&result.receipt,&current) &&
        r2_ci_registry_dependency_tx(db,&result.receipt)==R2_CI_RESOLVED &&
        !r2_ci_job_enqueue_using_tx(db,r2_ci_single_file_owned_prefix_queue,&cut,
            &expected->lineage.queue,&expected->lineage.target,&result.receipt,&result.job);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return R2_CI_TURN_ERROR;
    *out=result;return R2_CI_TURN_OK;
}

static inline R2CITurnResult r2_ci_single_file_turn_reactivate(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t job,R2CIFocusClass priority,R2CISourceReader read,void *source,R2CITurnBridge *out)
{
    if(!out) return R2_CI_TURN_ERROR;
    *out=(R2CITurnBridge){0};
    if(!read || priority<1 || priority>R2_CI_WORKSPACE_CLASSES) return R2_CI_TURN_ERROR;
    R2CIJob original={0};
    int found=r2_ci_single_file_acked_read(db,expected,job,&original,NULL);
    if(found!=1) return found<0?R2_CI_TURN_ERROR:R2_CI_TURN_INCOMPLETE;
    R2CITurnBridge result={.job=job,.episode=original.episode};
    R2CITurnResult n=r2_ci_turn_refresh_using(db,NULL,&original.input.key,read,source,
        r2_ci_single_file_index_layout,expected,&result.receipt);
    if(n!=R2_CI_TURN_OK) return n;
    if(!r2_ci_revision_matches(&original.input,&result.receipt) ||
        result.receipt.observation<original.input.observation) return R2_CI_TURN_STALE;
    if(r2_ci_single_file_begin_write(db,expected)) return R2_CI_TURN_ERROR;
    R2CIWorkspace w={0};R2CIJob checked={0};R2CIRevision current={0};
    int ok=r2_ci_single_file_acked_tx(db,expected,job,&checked)==1 &&
        r2_ci_single_file_acked_equal(&original,&checked) && !r2_ci_workspace_load_tx(db,&w) &&
        r2_ci_single_file_current_revision_tx(db,&result.receipt,&current) &&
        r2_ci_registry_dependency_tx(db,&result.receipt)==R2_CI_RESOLVED;
    int activated=ok?r2_ci_workspace_activate_observed(&w,&result.receipt,&current,priority,&result.activation):-1;
    if(activated==0) ok=!r2_ci_workspace_checkpoint_tx(db,&w);
    else ok=activated==1;
    if(r2_ci_single_file_finish_write(db,expected,ok)) return R2_CI_TURN_RETRY;
    if(activated==1) return R2_CI_TURN_CAPACITY;
    *out=result;return R2_CI_TURN_OK;
}

/* Explicit submission and retirement retain the selected activation and
 * acknowledged receipt identity across owner I/O. No implicit eviction. */
static inline R2CIHandoffResult r2_ci_single_file_submit_turn(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t activation,R2CISourceReader read,void *source,int64_t *job)
{
    if(!job) return R2_CI_HANDOFF_ERROR;
    *job=0;
    R2CICoordinator binding={0};R2CIWorkspace before={0};
    if(!read || r2_ci_single_file_binding_snapshot(db,expected,&binding,&before)) return R2_CI_HANDOFF_ERROR;
    const R2CIActivation *a=r2_ci_workspace_find(&before,activation);
    R2CIRevision receipt={0};
    R2CIHandoffResult rc=r2_ci_handoff_refresh_using(db,NULL,a,read,source,
        r2_ci_single_file_index_layout,expected,&receipt);
    if(rc!=R2_CI_HANDOFF_OK) return rc;
    if(r2_ci_single_file_begin_write(db,expected)) return R2_CI_HANDOFF_ERROR;
    R2CIWorkspace now={0};R2CIRevision current={0};int64_t id=0;
    int ok=!r2_ci_workspace_load_tx(db,&now) &&
        r2_ci_single_file_activation_equal(a,r2_ci_workspace_find(&now,activation)) &&
        r2_ci_single_file_current_revision_tx(db,&receipt,&current) &&
        !r2_ci_job_enqueue_using_tx(db,r2_ci_single_file_queue_identity,expected,
            &binding.queue,&binding.target,&receipt,&id);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return R2_CI_HANDOFF_ERROR;
    *job=id;return R2_CI_HANDOFF_OK;
}

static inline R2CIHandoffResult r2_ci_single_file_retire_turn(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t activation,int64_t job,R2CISourceReader read,void *source)
{
    R2CIWorkspace before={0};R2CIJob original={0};
    if(!read) return R2_CI_HANDOFF_ERROR;
    int found=r2_ci_single_file_acked_read(db,expected,job,&original,&before);
    if(found!=1) return found<0?R2_CI_HANDOFF_ERROR:R2_CI_HANDOFF_INCOMPLETE;
    const R2CIActivation *a=r2_ci_workspace_find(&before,activation);
    if(!a) return R2_CI_HANDOFF_ERROR;
    if(!r2_ci_revision_matches(&a->receipt,&original.input)) return R2_CI_HANDOFF_STALE;
    R2CIRevision receipt={0};
    R2CIHandoffResult rc=r2_ci_handoff_refresh_using(db,NULL,a,read,source,
        r2_ci_single_file_index_layout,expected,&receipt);
    if(rc!=R2_CI_HANDOFF_OK) return rc;
    if(receipt.observation<original.input.observation) return R2_CI_HANDOFF_STALE;
    if(r2_ci_single_file_begin_write(db,expected)) return R2_CI_HANDOFF_ERROR;
    R2CIWorkspace now={0};R2CIJob checked={0};R2CIRevision current={0};
    int ok=r2_ci_single_file_acked_tx(db,expected,job,&checked)==1 &&
        r2_ci_single_file_acked_equal(&original,&checked) &&
        !r2_ci_workspace_load_tx(db,&now) &&
        r2_ci_single_file_activation_equal(a,r2_ci_workspace_find(&now,activation)) &&
        r2_ci_single_file_current_revision_tx(db,&receipt,&current) &&
        !r2_ci_workspace_deactivate(&now,activation,1) && !r2_ci_workspace_checkpoint_tx(db,&now);
    return r2_ci_single_file_finish_write(db,expected,ok)?R2_CI_HANDOFF_ERROR:R2_CI_HANDOFF_OK;
}

/* Recheck the selected active receipt in a single snapshot after source
 * resolution. Release the page on every failure; do not expose payload
 * against a retired, suspended or rebound activation. */
static inline R2CIWorkspaceResult r2_ci_single_file_workspace_resolve(sqlite3 *db,
    const R2CISingleFileExpected *expected,int64_t activation,R2CISourceReader read,void *source,
    R2EvidenceScopedPage *out)
{
    if(!out) return R2_CI_WORKSPACE_ERROR;
    *out=(R2EvidenceScopedPage){0};
    R2CICoordinator binding={0};R2CIWorkspace before={0};
    if(r2_ci_single_file_binding_snapshot(db,expected,&binding,&before)) return R2_CI_WORKSPACE_ERROR;
    R2CIWorkspaceResult n=r2_ci_workspace_resolve_using(&before,db,activation,read,source,
        r2_ci_single_file_index_layout,expected,out);
    if(n!=R2_CI_WORKSPACE_READY) return n;
    if(sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) {
        r2_evidence_scoped_release(out);return R2_CI_WORKSPACE_ERROR;
    }
    R2CIWorkspace now={0};R2CIRevision current={0};
    const R2CIActivation *a=r2_ci_workspace_find(&before,activation);
    int ok=!r2_ci_single_file_binding_tx(db,expected,&binding,&now) &&
        r2_ci_single_file_activation_equal(a,r2_ci_workspace_find(&now,activation)) &&
        r2_ci_single_file_current_revision_tx(db,&a->receipt,&current);
    if(r2_ci_finish(db,ok)) {
        r2_evidence_scoped_release(out);return R2_CI_WORKSPACE_RETRY;
    }
    return R2_CI_WORKSPACE_READY;
}

static inline int r2_ci_single_file_refresh_cue(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t after,int64_t through,R2CISourceReader read,void *source,R2CICueRefresh *out,R2CIPageFault *fault)
{
    if(fault) *fault=(R2CIPageFault){0};
    if(!out) return -1;
    *out=(R2CICueRefresh){0};
    R2CICoordinator binding={0};R2CIWorkspace before={0};
    if(!read || after<0 || through<after || r2_ci_single_file_binding_snapshot(db,expected,&binding,&before)) return -1;
    R2CICueRefresh v={.workspace=before.store,.target=binding.target,.workspace_generation=before.generation};
    const R2CIActivation *a=NULL;
    for(size_t i=0;i<before.count;i++) {
        const R2CIActivation *p=&before.items[i];
        if(p->state==R2_CI_ACTIVE && p->id>after && p->id<=through && (!a || p->id<a->id)) a=p;
    }
    if(!a) {*out=v;return 0;}
    v.activation=a->id;v.expected=a->receipt;
    int revised=0;
    int rc=r2_ci_workspace_refresh_observe_using(db,&binding,r2_ci_single_file_index_layout,expected,
        read,source,&v,&revised);
    if(rc) {
        R2CICoordinator confirmed={0};
        if(fault && !r2_ci_single_file_binding_snapshot(db,expected,&confirmed,NULL)) fault->id=v.activation;
        return -1;
    }
    if(r2_ci_single_file_begin_write(db,expected)) return -1;
    R2CIWorkspace now={0};R2CIRevision current={0};
    int ok=!r2_ci_workspace_load_tx(db,&now) &&
        r2_ci_single_file_activation_equal(a,r2_ci_workspace_find(&now,v.activation));
    if(ok && revised) ok=r2_ci_single_file_current_revision_tx(db,&v.latest,&current) &&
        r2_ci_registry_dependency_tx(db,&v.latest)==R2_CI_RESOLVED &&
        !r2_ci_job_enqueue_using_tx(db,r2_ci_single_file_queue_identity,expected,
            &binding.queue,&binding.target,&v.latest,&v.job);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;
    *out=v;return 1;
}

/* Counted native retrieval receipts are the only input to the detached
 * foreground context. The original text builder supplies exactly the
 * same metadata and feedback anchor, not a new retrieval policy. */
static inline int r2_ci_single_file_turn_context(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2EvidenceGeneration *generation,const int64_t *ids,size_t count,
    const R2CITurnCueReceipt *observed,R2CISourceReader read,void *source,R2CITurnConceptContext *out)
{
    if(!out) return -1;
    *out=(R2CITurnConceptContext){0};
    if(!expected || !observed || !count || count>R2_CI_CONTEXT_OBSERVED_CUES) return -1;
    return r2_ci_turn_concept_context_observed_limit_using(db,&expected->lineage.target,
        &expected->lineage.journal,generation,ids,count,observed,count,read,source,
        r2_ci_single_file_index_layout,expected,out);
}
#endif
