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
/* Allow at most four source dispatches per completed ordinary visit
 * after recent delivery. No carry across a new ordinary turn, new
 * recent work or a completed selection. The first dispatch is already
 * scheduled by the caller. Each successor re-enters all owner checks. */
static inline int r2_ci_host_continue_source(unsigned *left,int pending,
    int source_progress,int ordinary_clear,int recent_debt)
{
    if(!pending || recent_debt) {*left=0;return 0;}
    if(ordinary_clear) {*left=3;return 1;}
    if(source_progress && *left) {--*left;return 1;}
    if(!source_progress) *left=0;
    return 0;
}
/* Single-file policy cancels a burst across every intervening lane.
 * Synchronize the issued flag as well as its unissued remainder. */
static inline void r2_ci_host_continue_source_credit(unsigned *left,int *due,int pending,
    int source_progress,int ordinary_clear,int recent_debt)
{
    *due=r2_ci_host_continue_source(left,pending,source_progress,ordinary_clear,recent_debt);
}

/* The split scheduler has independent outer dispatches. Preserve a
 * bounded remainder across those checks without replenishing it.
 * Recent debt, an interrupted unit or lost selection cancels it. */
static inline int r2_ci_host_split_source(unsigned *left,int pending,
    int source_progress,int ordinary_clear,int outer_idle_or_progress,int debt)
{
    if(!pending || debt) {*left=0;return 0;}
    if(ordinary_clear) {*left=7;return 1;}
    if(source_progress && *left) {--*left;return 1;}
    if(!outer_idle_or_progress) *left=0;
    return 0;
}
/* Keep an already issued burst credit across a successful outer check,
 * but cancel both the remainder and issued credit on debt, loss or interruption.
 * This flag must not be the scheduler's ordinary maintenance credit. */
static inline void r2_ci_host_split_source_credit(unsigned *left,int *due,int pending,
    int source_progress,int ordinary_clear,int outer_idle_or_progress,int debt)
{
    if(r2_ci_host_split_source(left,pending,source_progress,ordinary_clear,
        outer_idle_or_progress,debt)) *due=1;
    else if(!pending || debt || !outer_idle_or_progress) *due=0;
}
#endif
