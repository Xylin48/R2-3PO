#ifndef R2_CI_PREPARED_CUE_REPAIR_H
#define R2_CI_PREPARED_CUE_REPAIR_H
#include "r2_ci_prepared_cue.h"
#include "r2_ci_prepared_cue_repair_core.h"

/* Cooperative integration: selection remains durable on retry; perform
 * at most one repair and leave the candidate cursor for a later round. */
static inline R2CIPreparedCueStatus r2_ci_prepared_cue_step_using(R2CIPreparedConnections *p,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,
    R2CIPreparedCueReport *out,R2CIPreparedCueRepair *repair)
{
    if(!out || !repair) return R2_CI_PREPARED_CUE_ERROR;
    *out=(R2CIPreparedCueReport){0};*repair=(R2CIPreparedCueRepair){0};
    if(!read || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_CUE_ERROR;
    R2CIPreparedCueStatus rc=r2_ci_prepared_cue_step(p,yield,yield_context,out);
    if(rc!=R2_CI_PREPARED_CUE_RETRY) return rc;
    R2CIPreparedCueRepairStatus fixed=r2_ci_prepared_cue_repair_visit(p,out->selected.candidate,read,context,yield,yield_context,repair);
    if(fixed==R2_CI_PREPARED_CUE_REPAIR_ERROR) return R2_CI_PREPARED_CUE_ERROR;
    if(fixed==R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED) return R2_CI_PREPARED_CUE_RECOVERY_REQUIRED;
    if(fixed==R2_CI_PREPARED_CUE_REPAIR_YIELDED) return R2_CI_PREPARED_CUE_YIELDED;
    if(fixed==R2_CI_PREPARED_CUE_REPAIR_RECORDED || fixed==R2_CI_PREPARED_CUE_REPAIR_RETAINED) return R2_CI_PREPARED_CUE_PROGRESS;
    return R2_CI_PREPARED_CUE_RETRY;
}
#endif
