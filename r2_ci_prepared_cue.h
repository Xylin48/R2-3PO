#ifndef R2_CI_PREPARED_CUE_H
#define R2_CI_PREPARED_CUE_H
#include "r2_ci_prepared_formation.h"

/* Existing cue reconciliation is two distinct knowledge commits. The
 * first advances only the fair visit cursor (or a bounded bootstrap
 * chunk). The second materializes cues and advances the candidate's own
 * event cursor atomically. Neither callback may allocate mirrored refs. */
typedef enum {
    R2_CI_PREPARED_CUE_ERROR=-1,R2_CI_PREPARED_CUE_IDLE=0,
    R2_CI_PREPARED_CUE_PROGRESS,R2_CI_PREPARED_CUE_RETRY,
    R2_CI_PREPARED_CUE_YIELDED,R2_CI_PREPARED_CUE_WAIT,
    R2_CI_PREPARED_CUE_RECOVERY_REQUIRED
} R2CIPreparedCueStatus;
typedef struct {
    R2CICueReconcile selected,applied;
    int selection_committed,application_committed;
} R2CIPreparedCueReport;
typedef struct {
    const R2CIPreparedManifest *manifest;
    R2CICueReconcile value;
    int64_t candidate;
    int semantic;
} R2CIPreparedCueContext;
static inline int r2_ci_prepared_cue_select_callback(sqlite3 *knowledge,void *context)
{
    R2CIPreparedCueContext *c=context;c->semantic=-1;
    if(!r2_ci_prepared_knowledge_bound_tx(knowledge,c->manifest)) return -1;
    c->semantic=r2_ci_cue_reconcile_select_tx(knowledge,&c->value);
    return c->semantic<0?-1:0;
}
static inline int r2_ci_prepared_cue_apply_callback(sqlite3 *knowledge,void *context)
{
    R2CIPreparedCueContext *c=context;c->semantic=-1;
    if(!r2_ci_prepared_knowledge_bound_tx(knowledge,c->manifest)) return -1;
    c->semantic=r2_ci_cue_reconcile_apply_tx(knowledge,c->candidate,1,&c->value);
    return c->semantic;
}
/* One cooperative comparison visit. A successful selection followed by a
 * failed application still advances the durable scheduling position. A
 * missing historical reference is a retry, never a fabricated source or
 * a completed cue. Projection backlog is left to its own recovery lane.
 * Foreground yield after selection does not undo a committed cursor. */
static inline R2CIPreparedCueStatus r2_ci_prepared_cue_step(R2CIPreparedConnections *p,
    int (*yield)(void *),void *yield_context,R2CIPreparedCueReport *out)
{
    if(!out) return R2_CI_PREPARED_CUE_ERROR;
    *out=(R2CIPreparedCueReport){0};
    if(!r2_ci_prepared_formation_connections(p)) return R2_CI_PREPARED_CUE_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_CUE_YIELDED;
    R2CIPreparedOpenState state=r2_ci_prepared_connections_state(p);
    if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_formation_connections(p)?
        R2_CI_PREPARED_CUE_ERROR:R2_CI_PREPARED_CUE_RECOVERY_REQUIRED;
    if(state!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_CUE_WAIT;
    R2CIPreparedCueContext select={.manifest=&p->manifest,.semantic=-1};
    R2CIPreparedWriteResult rc=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        r2_ci_prepared_cue_select_callback,&select);
    if(rc==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || rc==R2_CI_PREPARED_WRITE_CLEANUP_FAILED)
        return R2_CI_PREPARED_CUE_RECOVERY_REQUIRED;
    if(rc!=R2_CI_PREPARED_WRITE_COMMITTED) return R2_CI_PREPARED_CUE_ERROR;
    out->selection_committed=1;out->selected=select.value;
    if(select.value.bootstrap) return R2_CI_PREPARED_CUE_PROGRESS;
    if(!select.value.candidate) return R2_CI_PREPARED_CUE_IDLE;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_CUE_YIELDED;
    R2CIPreparedCueContext apply={.manifest=&p->manifest,.candidate=select.value.candidate,.semantic=-1};
    rc=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_cue_apply_callback,&apply);
    if(rc==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || rc==R2_CI_PREPARED_WRITE_CLEANUP_FAILED)
        return R2_CI_PREPARED_CUE_RECOVERY_REQUIRED;
    if(rc==R2_CI_PREPARED_WRITE_FAILED && apply.semantic==1) return R2_CI_PREPARED_CUE_RETRY;
    if(rc!=R2_CI_PREPARED_WRITE_COMMITTED) return R2_CI_PREPARED_CUE_ERROR;
    out->application_committed=1;out->applied=apply.value;return R2_CI_PREPARED_CUE_PROGRESS;
}
#endif
