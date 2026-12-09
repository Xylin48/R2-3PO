#ifndef R2_CI_SCHEDULER_RUNTIME_H
#define R2_CI_SCHEDULER_RUNTIME_H
#include <sys/stat.h>
#include "r2_ci_runtime.h"

/* Owner of three explicitly supplied derived connections. This object is
 * used only by the existing post-turn scheduler, never by a new worker.
 * Paths and quotas are deployment choices, not native owner paths.
 * Opening the extension does not enroll native databases. */
typedef int (*R2CIBoundsReader)(void *context,R2EvidenceBounds *out);
typedef struct {
    sqlite3 *work,*queue,*index;
    R2CIRecurrent recurrent;
    int ready;
    unsigned ticks_until_feed;
} R2CISchedulerRuntime;
typedef enum {
    R2_CI_SCHED_ERROR=-1,R2_CI_SCHED_IDLE=0,R2_CI_SCHED_UNIT,
    R2_CI_SCHED_YIELDED,R2_CI_SCHED_FEED_BLOCKED
} R2CISchedulerStatus;
typedef struct {
    R2CISchedulerStatus status;
    int bounds_status;
    R2CIFeedResult feed;
    R2CIRecurrentStep step;
} R2CISchedulerReport;

static inline void r2_ci_scheduler_close(R2CISchedulerRuntime *s)
{
    if(!s) return;
    if(s->work) sqlite3_close_v2(s->work);
    if(s->queue) sqlite3_close_v2(s->queue);
    if(s->index) sqlite3_close_v2(s->index);
    *s=(R2CISchedulerRuntime){0};
}
static inline R2CIPrepare r2_ci_scheduler_open(R2CISchedulerRuntime *s,
    const char *work,const char *queue,const char *index,
    const size_t quota[R2_CI_WORKSPACE_CLASSES])
{
    if(!s || s->ready || s->work || s->queue || s->index ||
        !work || work[0]!='/' || !queue || queue[0]!='/' || !index || index[0]!='/' ||
        !strcmp(work,queue) || !strcmp(work,index) || !strcmp(queue,index))
        return R2_CI_PREPARE_ARGUMENT;
    /* No SQLite URI options, no attached schemas, no replacement of
       existing stores. runtime_prepare checks their application IDs. */
    const int flags=SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX;
    if(sqlite3_open_v2(work,&s->work,flags,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(queue,&s->queue,flags,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(index,&s->index,flags,NULL)!=SQLITE_OK) {
        r2_ci_scheduler_close(s);return R2_CI_PREPARE_PREFLIGHT;
    }
    /* Detect aliases of the same file before any schema initialization. */
    const char *paths[3]={sqlite3_db_filename(s->work,"main"),
        sqlite3_db_filename(s->queue,"main"),sqlite3_db_filename(s->index,"main")};
    struct stat files[3];
    for(size_t i=0;i<3;i++) {
        if(!paths[i] || !*paths[i] || stat(paths[i],&files[i]) || !S_ISREG(files[i].st_mode)) {
            r2_ci_scheduler_close(s);return R2_CI_PREPARE_PREFLIGHT;
        }
        for(size_t j=0;j<i;j++) if(files[i].st_dev==files[j].st_dev && files[i].st_ino==files[j].st_ino) {
            r2_ci_scheduler_close(s);return R2_CI_PREPARE_PREFLIGHT;
        }
    }
    R2CIPrepare rc=r2_ci_runtime_prepare(&s->recurrent,s->work,s->queue,s->index,quota);
    if(rc!=R2_CI_PREPARE_OK || r2_ci_recurrent_enable_concepts(&s->recurrent,s->work,s->queue,s->index)) {
        r2_ci_scheduler_close(s);return rc==R2_CI_PREPARE_OK?R2_CI_PREPARE_BINDING:rc;
    }
    s->ready=1;return R2_CI_PREPARE_OK;
}

/* Feed admission has a separate bounded unit. Existing unfinished
 * ranges are reattached by the durable feed selection; admission never
 * resets them to zero. A missing/rewound source does not prevent other
 * lanes from running on the following tick. Cadence counts opportunities,
 * not wall time. Foreground yield never consumes a tick. */
static inline R2CISchedulerStatus r2_ci_scheduler_step(R2CISchedulerRuntime *s,
    R2CIBoundsReader bounds,R2CISourceReader read,void *source,int64_t now,
    unsigned feed_interval,size_t limit,R2CIYield yield,void *yield_ctx,
    R2CISchedulerReport *out)
{
    if(!out) return R2_CI_SCHED_ERROR;
    *out=(R2CISchedulerReport){.status=R2_CI_SCHED_ERROR};
    if(!s || !s->ready || !bounds || !read || now<0 || !feed_interval ||
        !limit || limit>R2_CI_THREAD_PAGE_MAX || limit>R2_CI_TRIGGER_PAGE_MAX) return out->status;
    if(yield && yield(yield_ctx)) {out->status=R2_CI_SCHED_YIELDED;return out->status;}
    if(!s->recurrent.turn_scan && !s->ticks_until_feed) {
        R2EvidenceBounds b={0};
        out->bounds_status=bounds(source,&b);
        s->ticks_until_feed=feed_interval;
        if(out->bounds_status) {out->status=R2_CI_SCHED_FEED_BLOCKED;return out->status;}
        out->feed=r2_ci_turn_feed_attach(&s->recurrent,s->work,s->queue,s->index,&b);
        out->status=out->feed==R2_CI_FEED_IDLE || out->feed==R2_CI_FEED_ATTACH?
            R2_CI_SCHED_UNIT:R2_CI_SCHED_FEED_BLOCKED;
        return out->status;
    }
    if(r2_ci_recurrent_step(&s->recurrent,s->work,s->queue,s->index,read,source,now,
        limit,yield,yield_ctx,&out->step)) return out->status;
    if(out->step.status==R2_CI_RECURRENT_YIELDED) out->status=R2_CI_SCHED_YIELDED;
    else {
        if(s->ticks_until_feed) s->ticks_until_feed--;
        out->status=out->step.status==R2_CI_RECURRENT_IDLE?R2_CI_SCHED_IDLE:R2_CI_SCHED_UNIT;
    }
    return out->status;
}
#endif
