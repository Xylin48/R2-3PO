#ifndef R2_CI_HOST_DELIVERY_FENCE_H
#define R2_CI_HOST_DELIVERY_FENCE_H
#include <sqlite3.h>
#include <stdint.h>

/* Disposable host scheduling hint only. A caught-up recent scan freezes
 * a queue prefix. Later historical admissions must not move its end.
 * No receipt or identity decision relies on this hint. */
typedef struct { int64_t through,last; } R2CIHostDeliveryFence;

static inline int r2_ci_host_delivery_clear(sqlite3 *db,R2CIHostDeliveryFence *f,
    int64_t after,int64_t through,int recent_work)
{
    if(!db || !f || !sqlite3_get_autocommit(db)) return 0;
    if(recent_work || through<=0 || after!=through) {
        *f=(R2CIHostDeliveryFence){0};
        return 0;
    }
    if(f->through!=through) {
        int64_t last=0;
        if(r2_ci_scalar(db,"SELECT coalesce(max(id),0) FROM main.ci_job;",&last) || last<=0) return 0;
        f->through=through;
        f->last=last;
    }
    /* Indexed probes for pending, claimed and deferred work. Superseded
     * jobs are terminal, but never counted as acknowledgements. */
    int64_t oldest=0;
    return !r2_ci_scalar(db,
        "SELECT coalesce(min(first_id),0) FROM ("
        "SELECT coalesce(min(id),0) AS first_id FROM main.ci_job WHERE state=1 "
        "UNION ALL SELECT coalesce(min(id),0) FROM main.ci_job WHERE state=2 "
        "UNION ALL SELECT coalesce(min(id),0) FROM main.ci_job WHERE state=3"
        ") WHERE first_id>0;",&oldest) && (oldest==0 || oldest>f->last);
}
#endif
