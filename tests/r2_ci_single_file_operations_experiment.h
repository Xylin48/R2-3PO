#ifndef R2_CI_SINGLE_FILE_OPERATIONS_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_OPERATIONS_EXPERIMENT_H
#include "r2_ci_single_file_binding_experiment.h"

/* Detached operations only. One connection owns each complete unit.
 * These are not a scheduler, native ownership lease, or permission to
 * open a live R2 installation. The expected binding is independent of
 * the candidate file. No source reader is invoked under a transaction. */
static inline int r2_ci_single_file_current_tx(sqlite3 *db,const R2CISingleFileExpected *expected)
{
    R2CICoordinator current={0};
    return !r2_ci_single_file_binding_tx(db,expected,&current,NULL);
}

static inline int r2_ci_single_file_begin_write(sqlite3 *db,const R2CISingleFileExpected *expected)
{
    if(!db || !expected || sqlite3_db_readonly(db,"main")!=0 ||
        !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    if(sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE ||
        !r2_ci_single_file_current_tx(db,expected)) return r2_ci_finish(db,0);
    return 0;
}

static inline int r2_ci_single_file_finish_write(sqlite3 *db,const R2CISingleFileExpected *expected,int ok)
{
    return r2_ci_finish(db,ok && r2_ci_single_file_current_tx(db,expected));
}

static inline int r2_ci_single_file_workspace_checkpoint(sqlite3 *db,const R2CISingleFileExpected *expected,
    R2CIWorkspace *workspace)
{
    if(!workspace || !r2_ci_workspace_valid(workspace) ||
        r2_ci_single_file_begin_write(db,expected)) return -1;
    int ok=!r2_ci_workspace_checkpoint_tx(db,workspace);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;
    workspace->checkpoint=workspace->generation;
    return 0;
}

static inline int r2_ci_single_file_job_read(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t id,R2CIJob *out)
{
    if(!out) return -1;
    *out=(R2CIJob){0};
    if(!db || !expected || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIJob j={0};
    int n=r2_ci_job_read_using_tx(db,id,r2_ci_single_file_queue_identity,expected,&j);
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n==1) *out=j;
    return n;
}

static inline int r2_ci_single_file_job_enqueue(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIRevision *input,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!r2_ci_job_input_valid(input) || r2_ci_single_file_begin_write(db,expected)) return -1;
    int64_t id=0;
    int ok=!r2_ci_job_enqueue_using_tx(db,r2_ci_single_file_queue_identity,expected,
        &expected->lineage.queue,&expected->lineage.target,input,&id);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;
    *out=id;return 0;
}

/* The owner token is supplied by the serialized test owner. This does
 * not obtain or simulate the production native directory lock. */
static inline int r2_ci_single_file_job_claim(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t id,R2CIJobState state,const R2EvidenceGeneration *owner,R2CIJob *out)
{
    if(!out) return -1;
    *out=(R2CIJob){0};
    if(id<=0 || (state!=R2_CI_JOB_PENDING && state!=R2_CI_JOB_DEFERRED) ||
        !r2_evidence_generation_valid(owner) || r2_ci_single_file_begin_write(db,expected)) return -1;
    R2CIJob j={0};
    int ok=!r2_ci_job_claim_using_tx(db,r2_ci_single_file_queue_identity,expected,id,
        &expected->lineage.queue,&expected->lineage.target,state,owner,&j);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;
    *out=j;return 0;
}

/* Deferral requires the exact outstanding owned attempt. No arbitrary
 * ACKED or SUPERSEDED transition is exported by this adapter: those
 * need a checked destination receipt or a fresh owner revision. */
static inline int r2_ci_single_file_job_defer(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIJob *job,const R2EvidenceGeneration *owner)
{
    if(!job || !r2_evidence_generation_valid(owner) ||
        r2_ci_single_file_begin_write(db,expected)) return -1;
    int n=r2_ci_job_transition_using_tx(db,r2_ci_single_file_queue_identity,expected,
        job,R2_CI_JOB_DEFERRED,0,NULL,owner);
    return r2_ci_single_file_finish_write(db,expected,n>=0)?-1:n;
}
#endif
