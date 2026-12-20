#ifndef R2_CI_PREPARED_CUE_RECONCILE_H
#define R2_CI_PREPARED_CUE_RECONCILE_H
#include "r2_ci_prepared_write.h"
#include "r2_ci_prepared_aux_binding.h"
#include "r2_ci_cue_reconcile.h"
#include "r2_ci_prepared_cue_repair_core.h"

typedef enum {
    R2_CI_PREPARED_CUE_ERROR=-1,R2_CI_PREPARED_CUE_IDLE=0,
    R2_CI_PREPARED_CUE_PROGRESS,R2_CI_PREPARED_CUE_WAIT,
    R2_CI_PREPARED_CUE_YIELDED,R2_CI_PREPARED_CUE_RECOVERY_REQUIRED
} R2CIPreparedCueStatus;
typedef struct {
    R2CICueReconcile report;
    int selected,applied;
    int selection_committed,repair_attempted;
    R2CIPreparedCueRepair repair;
} R2CIPreparedCueReport;
typedef struct { R2CICueReconcile value; int result; } R2CIPreparedCueWrite;

static inline int r2_ci_prepared_cue_select_write(sqlite3 *index,void *context)
{
    R2CIPreparedCueWrite *c=context;
    c->result=r2_ci_cue_reconcile_select_tx(index,&c->value);
    return c->result<0?-1:0;
}
static inline int r2_ci_prepared_cue_apply_write(sqlite3 *index,void *context)
{
    R2CIPreparedCueWrite *c=context;
    c->result=r2_ci_cue_reconcile_apply_tx(index,c->value.candidate,1,&c->value);
    return c->result==1?R2_CI_PREPARED_WRITE_CALLBACK_RETRY:c->result;
}

/* Preserve original independent scheduling and publication commits.
 * Only the prepared knowledge role may materialize derived cues;
 * missing canonical references are a retry, not permission to mint
 * a reference in the mirror. A failed candidate cannot pin the round. */
static inline R2CIPreparedCueStatus r2_ci_prepared_cue_reconcile(R2CIPreparedConnections *p,
    int (*yield)(void *),void *yield_ctx,R2CIPreparedCueReport *out)
{
    if(!out) return R2_CI_PREPARED_CUE_ERROR;
    *out=(R2CIPreparedCueReport){0};
    if(!r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_CUE_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_CUE_YIELDED;
    R2CIPreparedOpenState open=r2_ci_prepared_connections_state(p);
    if(open==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_aux_connections(p)?R2_CI_PREPARED_CUE_ERROR:R2_CI_PREPARED_CUE_RECOVERY_REQUIRED;
    if(open!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_CUE_WAIT;
    R2CIPreparedCueWrite c={0};
    R2CIPreparedWriteResult n=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        r2_ci_prepared_cue_select_write,&c);
    if(n==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || n==R2_CI_PREPARED_WRITE_CLEANUP_FAILED)
        return R2_CI_PREPARED_CUE_RECOVERY_REQUIRED;
    if(n!=R2_CI_PREPARED_WRITE_COMMITTED) return R2_CI_PREPARED_CUE_ERROR;
    out->selection_committed=1;out->selected=c.result!=0;
    out->report=c.value;
    if(c.value.bootstrap) return R2_CI_PREPARED_CUE_PROGRESS;
    if(!c.value.candidate) return R2_CI_PREPARED_CUE_IDLE;
    /* Selection already committed. Do not rewind it on foreground yield. */
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_CUE_PROGRESS;
    c.result=-1;
    n=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_cue_apply_write,&c);
    if(n==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || n==R2_CI_PREPARED_WRITE_CLEANUP_FAILED)
        return R2_CI_PREPARED_CUE_RECOVERY_REQUIRED;
    if(n!=R2_CI_PREPARED_WRITE_COMMITTED) return c.result==1?R2_CI_PREPARED_CUE_WAIT:R2_CI_PREPARED_CUE_ERROR;
    out->applied=1;out->report=c.value;return R2_CI_PREPARED_CUE_PROGRESS;
}
/* The actual bound scheduler has the native reader. After an exact
 * historical-reference retry, use the existing authoritative repair owner
 * outside all derived transactions. Selection has already committed;
 * neither reference repair nor unavailable native evidence may advance
 * the candidate's event cursor or masquerade as cue materialization. */
static inline R2CIPreparedCueStatus r2_ci_prepared_cue_reconcile_using(R2CIPreparedConnections *p,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_ctx,R2CIPreparedCueReport *out)
{
    if(!out) return R2_CI_PREPARED_CUE_ERROR;
    *out=(R2CIPreparedCueReport){0};
    if(!read) return R2_CI_PREPARED_CUE_ERROR;
    R2CIPreparedCueStatus rc=r2_ci_prepared_cue_reconcile(p,yield,yield_ctx,out);
    if(rc!=R2_CI_PREPARED_CUE_WAIT || !out->selection_committed || !out->report.candidate) return rc;
    out->repair_attempted=1;
    R2CIPreparedCueRepairStatus fixed=r2_ci_prepared_cue_repair_visit(p,out->report.candidate,
        read,context,yield,yield_ctx,&out->repair);
    if(fixed==R2_CI_PREPARED_CUE_REPAIR_ERROR) return R2_CI_PREPARED_CUE_ERROR;
    if(fixed==R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED) return R2_CI_PREPARED_CUE_RECOVERY_REQUIRED;
    /* A later yield does not rewind the already durable visit selection. */
    if(fixed==R2_CI_PREPARED_CUE_REPAIR_YIELDED || fixed==R2_CI_PREPARED_CUE_REPAIR_RECORDED || fixed==R2_CI_PREPARED_CUE_REPAIR_RETAINED)
        return R2_CI_PREPARED_CUE_PROGRESS;
    return R2_CI_PREPARED_CUE_WAIT;
}
#endif
