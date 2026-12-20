#ifndef R2_CI_PREPARED_MAINTENANCE_VISIT_H
#define R2_CI_PREPARED_MAINTENANCE_VISIT_H
#include "r2_ci_prepared_history_scan.h"
#include "r2_ci_prepared_inventory_native.h"

/* Three independent finite candidate rounds. History coverage remains
 * separate from reduction, and the catalog is rebuilt only when the
 * native pass requests it. The original 900-second cadence is retained. */
typedef struct {
    R2CIRecurrentCursor candidates,history,inventory;
    int epoch_drain_turn;
} R2CIPreparedMaintenanceVisits;
typedef enum {
    R2_CI_PREPARED_MAINT_CANDIDATE=1,R2_CI_PREPARED_MAINT_HISTORY,R2_CI_PREPARED_MAINT_INVENTORY
} R2CIPreparedMaintenanceLane;
typedef struct {
    int64_t candidate;
    R2CIThread thread;
    R2CIHistoryScan history;
    R2CIHistoryReduction reduction;
    R2CIInventoryState catalog;
    R2CIInventoryNativeState inventory;
    int created,existing,reduced,catalogued,epoch_drain,epoch_certified;
} R2CIPreparedMaintenanceReport;
typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    int64_t candidate,now;
    int complete,repeat,cleanup,proof_needed;
} R2CIPreparedHistoryDue;
static inline int r2_ci_prepared_history_due_read(sqlite3 *index,void *context)
{
    R2CIPreparedHistoryDue *c=context;R2CIPreparedConnections *p=c->p;
    if(index!=p->knowledge) return -1;
    int64_t base=0;
    int proof=r2_ci_epoch_candidate_proof_needed_tx(index,c->candidate,&base);
    if(proof<0) return -1;
    if(proof) {c->proof_needed=1;return 0;}
    if(sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIPreparedAuxBinding aux={0};R2CIHistoryScan last={0};
    R2CICoordinator b=r2_ci_prepared_extended_binding(&p->manifest);
    R2CIHistoryReduction reduction={0};int found=-1,n=-1;
    if(!r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&aux)) {
        found=r2_ci_history_completed_read(p->work,&b,c->candidate,&last);
        n=r2_ci_history_reduce_observed_tx(index,c->candidate,&reduction);
        if(n==1) n=r2_ci_history_rotation_match_tx(index,c->candidate,reduction.epoch,reduction.through,
            reduction.root,reduction.row,reduction.visited,reduction.complete);
    }
    if(r2_ci_prepared_rollback_owned(p->work)) {p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};c->cleanup=1;return -1;}
    if(found<0 || n<0) return -1;
    c->complete=n==1;
    c->repeat=found==1 && c->complete && c->now>=last.completed_at && c->now-last.completed_at>=900;
    return 0;
}
typedef struct {const R2CIPreparedManifest *manifest;int64_t candidate;int result;} R2CIPreparedEpochDrain;
static inline int r2_ci_prepared_epoch_drain_callback(sqlite3 *db,void *context)
{
    R2CIPreparedEpochDrain *c=context;
    if(!r2_ci_prepared_knowledge_bound_tx(db,c->manifest)) return -1;
    c->result=c->candidate?r2_ci_epoch_candidate_certify_owned_tx(db,c->candidate):r2_ci_epoch_drain_owned_tx(db);
    return c->result<0?-1:0;
}
static inline R2CIPreparedMaintenanceStatus r2_ci_prepared_maintenance_next(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedMaintenanceVisits *visits,R2CIPreparedMaintenanceLane lane,
    int64_t now,R2CISourceReader read,void *native,R2CIYield yield,void *yield_ctx,R2CIPreparedMaintenanceReport *out)
{
    if(!out) return R2_CI_PREPARED_MAINT_ERROR;
    *out=(R2CIPreparedMaintenanceReport){0};
    if(!quota || !visits || now<0 || !read || lane<R2_CI_PREPARED_MAINT_CANDIDATE ||
        lane>R2_CI_PREPARED_MAINT_INVENTORY || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_MAINT_ERROR;
    if(lane==R2_CI_PREPARED_MAINT_HISTORY) {
        if(yield && yield(yield_ctx)) return R2_CI_PREPARED_MAINT_YIELDED;
        if(!visits->epoch_drain_turn) {
            int pending=r2_ci_epoch_pending_has(p->knowledge);
            if(pending<0) return R2_CI_PREPARED_MAINT_ERROR;
            if(pending) {
                R2CIPreparedMaintenanceStatus cut=r2_ci_prepared_maint_cut(p);
                if(cut!=R2_CI_PREPARED_MAINT_PROGRESS) return cut;
                if(yield && yield(yield_ctx)) return R2_CI_PREPARED_MAINT_YIELDED;
                R2CIPreparedEpochDrain drain={.manifest=&p->manifest,.result=-1};
                R2CIPreparedWriteResult n=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
                    r2_ci_prepared_epoch_drain_callback,&drain);
                if(n==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED ||
                    n==R2_CI_PREPARED_WRITE_CLEANUP_FAILED) return R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED;
                if(n!=R2_CI_PREPARED_WRITE_COMMITTED) return R2_CI_PREPARED_MAINT_ERROR;
                if(drain.result) {visits->epoch_drain_turn=1;out->epoch_drain=1;return R2_CI_PREPARED_MAINT_PROGRESS;}
            }
        }
        visits->epoch_drain_turn=0;
    }
    R2CIRecurrentCursor *cursor=lane==R2_CI_PREPARED_MAINT_CANDIDATE?&visits->candidates:
        lane==R2_CI_PREPARED_MAINT_HISTORY?&visits->history:&visits->inventory;
    R2CIRecurrentCursor before=*cursor;
    int64_t candidate=0;
    R2CIPreparedCandidateStatus selected=r2_ci_prepared_candidate_visit(p,cursor,yield,yield_ctx,&candidate);
    if(selected!=R2_CI_PREPARED_CANDIDATE_SELECTED)
        return selected==R2_CI_PREPARED_CANDIDATE_IDLE?R2_CI_PREPARED_MAINT_IDLE:
            selected==R2_CI_PREPARED_CANDIDATE_YIELDED?R2_CI_PREPARED_MAINT_YIELDED:
            selected==R2_CI_PREPARED_CANDIDATE_PENDING?R2_CI_PREPARED_MAINT_PENDING:
            selected==R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED?R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED:
            R2_CI_PREPARED_MAINT_ERROR;
    out->candidate=candidate;
    R2CIPreparedMaintenanceStatus s=R2_CI_PREPARED_MAINT_ERROR;
    if(lane==R2_CI_PREPARED_MAINT_CANDIDATE) {
        selected=r2_ci_prepared_candidate_create(p,quota,candidate,yield,yield_ctx,&out->thread);
        switch(selected) {
        case R2_CI_PREPARED_CANDIDATE_CREATED:out->created=1;s=R2_CI_PREPARED_MAINT_PROGRESS;break;
        case R2_CI_PREPARED_CANDIDATE_EXISTING:out->existing=1;s=R2_CI_PREPARED_MAINT_IDLE;break;
        case R2_CI_PREPARED_CANDIDATE_RETRY:s=R2_CI_PREPARED_MAINT_RETRY;break;
        case R2_CI_PREPARED_CANDIDATE_PENDING:s=R2_CI_PREPARED_MAINT_PENDING;break;
        case R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED:s=R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED;break;
        case R2_CI_PREPARED_CANDIDATE_YIELDED:s=R2_CI_PREPARED_MAINT_YIELDED;break;
        default:break;
        }
    } else if(lane==R2_CI_PREPARED_MAINT_HISTORY) {
        R2CIPreparedHistoryDue due={.p=p,.quota=quota,.candidate=candidate,.now=now};
        int n=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_history_due_read,&due);
        if(n || due.cleanup){
            if(n==-2 || due.cleanup){*cursor=before;return R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED;}
            return R2_CI_PREPARED_MAINT_ERROR;
        }
        if(due.proof_needed) {
            if(yield && yield(yield_ctx)) {*cursor=before;return R2_CI_PREPARED_MAINT_YIELDED;}
            R2CIPreparedEpochDrain proof={.manifest=&p->manifest,.candidate=candidate,.result=-1};
            R2CIPreparedWriteResult w=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
                r2_ci_prepared_epoch_drain_callback,&proof);
            if(w==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || w==R2_CI_PREPARED_WRITE_CLEANUP_FAILED) {
                *cursor=before;return R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED;
            }
            if(w!=R2_CI_PREPARED_WRITE_COMMITTED) return R2_CI_PREPARED_MAINT_ERROR;
            out->epoch_certified=proof.result==1;
            return proof.result==1?R2_CI_PREPARED_MAINT_PROGRESS:R2_CI_PREPARED_MAINT_RETRY;
        }
        s=r2_ci_prepared_history_scan(p,quota,candidate,now,due.repeat,read,native,yield,yield_ctx,&out->history);
        if(s==R2_CI_PREPARED_MAINT_IDLE && out->history.complete && !due.complete) {
            s=r2_ci_prepared_derived_step(p,candidate,0,yield,yield_ctx,&out->reduction,NULL);
            out->reduced=s==R2_CI_PREPARED_MAINT_PROGRESS || s==R2_CI_PREPARED_MAINT_COMPLETE;
        }
    } else {
        s=r2_ci_prepared_inventory_native_step(p,candidate,now,read,native,yield,yield_ctx,&out->inventory);
        if(s==R2_CI_PREPARED_MAINT_NEED_CATALOG) {
            s=r2_ci_prepared_derived_step(p,candidate,1,yield,yield_ctx,NULL,&out->catalog);
            out->catalogued=s==R2_CI_PREPARED_MAINT_PROGRESS || s==R2_CI_PREPARED_MAINT_COMPLETE;
        }
    }
    /* A foreground interruption did not complete a semantic unit.
       Restore scheduling position; durable native observations, if any,
       remain valid. Other blocked visits advance to preserve fairness. */
    if(s==R2_CI_PREPARED_MAINT_YIELDED || s==R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED) *cursor=before;
    return s;
}
#endif
