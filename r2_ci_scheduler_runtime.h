#ifndef R2_CI_SCHEDULER_RUNTIME_H
#define R2_CI_SCHEDULER_RUNTIME_H
#include <stdio.h>
#include <inttypes.h>
#include <sys/stat.h>
#include "r2_ci_runtime.h"
#include "r2_ci_store_paths.h"
#include "r2_ci_native_paths.h"
#include "r2_ci_native_set.h"
#include "r2_native_provision.h"
#include "r2_ci_reasoning_pending.h"
#include "r2_ci_knowledge_pending.h"
#include "r2_ci_extended_transfer.h"
#include "r2_ci_inventory_native.h"
#include "r2_ci_formation_visit.h"
#include "r2_ci_reasoning_visit.h"

/* Owner of three explicitly supplied derived connections. This object is
 * used only by the existing post-turn scheduler, never by a new worker.
 * Paths and quotas are deployment choices, not native owner paths.
 * Opening the extension does not enroll native databases. */
typedef int (*R2CIBoundsReader)(void *context,R2EvidenceBounds *out);

/* Observations only: the worker owns these counters. Consumed optional
 * opportunities are not synonymous with accepted reasoning or model calls.
 * Preparation progress is the owner's returned progress status; accepted
 * means a successful formation ACK or reasoning save, not generated text.
 * Idle probes are counted at the actual fall-through boundary, not by
 * guessing from the final dispatched lane. */
typedef struct {
    uint64_t visits,consumed,preparation_progress,model_attempts,accepted,context_deferrals;
} R2CIOptionalCount;
enum {R2_CI_OPTIONAL_FORMATION=0,R2_CI_OPTIONAL_REASONING=1,R2_CI_OPTIONAL_COUNT=2};
typedef struct {
    uint64_t recent_idle,gap_idle,resume_empty,projection_idle,reasoning_projection_idle;
    uint64_t knowledge_fallback,extended_fallback,discovery_fallback;
} R2CIProbeMetrics;
typedef struct {
    R2CIOptionalCount optional[R2_CI_OPTIONAL_COUNT];
    R2CIProbeMetrics probes;
} R2CISchedulerAuxMetrics;
static inline int r2_ci_optional_observe(R2CIOptionalCount *m,int used)
{
    m->visits++;m->consumed+=used!=0;return used;
}
static inline void r2_ci_scheduler_aux_emit(const R2CISchedulerAuxMetrics *m,const char *layout)
{
    static const char *const names[]={"formation","reasoning"};
    for(unsigned i=0;i<R2_CI_OPTIONAL_COUNT;i++) {
        const R2CIOptionalCount *c=&m->optional[i];
        fprintf(stderr,"[R2 Scheduler Optional] layout=%s lane=%s visits=%" PRIu64
            " consumed=%" PRIu64 " preparation_progress=%" PRIu64 " model_attempts=%" PRIu64
            " accepted=%" PRIu64 "\n",layout,names[i],c->visits,c->consumed,
            c->preparation_progress,c->model_attempts,c->accepted);
        if(i==R2_CI_OPTIONAL_FORMATION)
            fprintf(stderr,"[R2 Scheduler Formation Capacity] layout=%s context_deferrals=%" PRIu64 "\n",
                layout,c->context_deferrals);
    }
    const R2CIProbeMetrics *p=&m->probes;
    fprintf(stderr,"[R2 Scheduler Probes] layout=%s recent_idle=%" PRIu64 " gap_idle=%" PRIu64
        " resume_empty=%" PRIu64 " projection_idle=%" PRIu64 " reasoning_projection_idle=%" PRIu64
        " knowledge_fallback=%" PRIu64 " extended_fallback=%" PRIu64 " discovery_fallback=%" PRIu64 "\n",
        layout,p->recent_idle,p->gap_idle,p->resume_empty,p->projection_idle,p->reasoning_projection_idle,
        p->knowledge_fallback,p->extended_fallback,p->discovery_fallback);
}
/* Bounded, disposable in-flight freshness cursors. No source text,
 * transaction, new worker or durable inference state lives here.
 * Waiters are discovered by the existing finite receipt round. */
typedef struct {
    R2CIExtendedFreshness slot[R2_CI_EXTENDED_FLIGHTS];
    int64_t staging[R2_CI_EXTENDED_FLIGHTS]; /* disposable progress tickets, not freshness proofs */
    unsigned next;
    int discover_first;
} R2CIExtendedFlights;
static inline int64_t r2_ci_scheduler_extended_slot_receipt(const R2CIExtendedFlights *f,unsigned slot)
{
    return f->slot[slot].receipt?f->slot[slot].receipt:f->staging[slot];
}
typedef struct {
    sqlite3 *work,*queue,*index;
    R2CIStoreLocks derived_locks; /* production only; native directory borrowed */
    R2CIRecurrent recurrent;
    int ready;
    unsigned ticks_until_feed,ticks_until_gap;
    int recent_turns_enabled,recent_turn_due;
    R2CITurnScan recent_turns; /* disposable window; retains its position across feed ranges */
    int recent_manual; /* explicitly attached independent scan, not the append feed */
    int reasoning_enabled;
    unsigned ticks_until_intent,intent_lane;
    int64_t pending_after,pending_through,formation_after,formation_through,knowledge_after,knowledge_through;
    R2CIRecurrentCursor candidates,history_candidates,inventory_candidates;
    int epoch_drain_turn; /* alternate a pending-stamp page with normal history work */
    R2CIKnowledgeSweep knowledge_sweep;
    int64_t extended_after,extended_through;
    int extended_turn, resume_extended_enabled, resume_extended_due;
    unsigned extended_slices_left;
    R2CIExtendedFlights extended_flights;
    R2CISchedulerAuxMetrics observation;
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
    unsigned intent_lane; /* 1 pending classification, 2 candidate admission, 3 history, 4 knowledge, 5 comparison reconciliation, 6 extended inventory */
    int64_t intent_id;
    R2CIReasoningState intent_state;
    R2CIKnowledgeIntentState knowledge_state;
    int epoch_drain,epoch_certified; /* invalidation/proof page, not native/history coverage */
    R2CIHistoryResult history_result;
    R2CIHistoryScan history;
    R2CIHistoryReduceResult reduction_result;
    R2CIHistoryReduction reduction;
    R2CICueReconcile comparisons;
    R2CIInventoryState inventory;
    R2CIInventoryNativeState native_inventory;
    R2CIInventorySweepResult inventory_sweep;
    int64_t selection_thread; /* nonzero only when a concept offer was attempted */
    R2CIConceptRefreshResult selection_result;
    int recent_visited,recent_offered;
    unsigned metrics_lane; /* explicit nonrecurrent dispatch, zero otherwise */
    int metrics_progress; /* nonrecurrent owner-reported progress, not nominal UNIT */
    int metrics_blocked; /* a retry can rotate without completing a unit */
    int extended_progress; /* 0 no receipt visited, 1 pending progress, -1 stalled or finished */
} R2CISchedulerReport;

/* Layout-specific dispatch observations. Slot zero retains pre-dispatch
 * failures/yields instead of attributing them to a lane that never ran.
 * The original and prepared layouts share recurrent and outer lane IDs;
 * the single-file layout retains its own native lane enumeration.
 * A returned dispatch is not a count of every internal fallback/probe. */
enum {
    R2_CI_METRIC_FEED=R2_CI_RECURRENT_CONCEPT_SOURCE+1,
    R2_CI_METRIC_RECENT,R2_CI_METRIC_GAP,R2_CI_METRIC_EXTENDED,
    R2_CI_METRIC_INTENT_FIRST,R2_CI_METRIC_INTENT_LAST=R2_CI_METRIC_INTENT_FIRST+5,
    R2_CI_METRIC_PROJECTION,R2_CI_METRIC_MAX=R2_CI_METRIC_PROJECTION
};
typedef struct {uint64_t attempts,progress,blocked,yielded;} R2CILaneCount;
typedef struct {R2CILaneCount slot[R2_CI_METRIC_MAX+1];} R2CILaneMetrics;
static inline void r2_ci_lane_metrics_record(R2CILaneMetrics *m,unsigned lane,int progress,int blocked,int yielded)
{
    if(!m) return;
    if(lane>R2_CI_METRIC_MAX) lane=0;
    R2CILaneCount *c=&m->slot[lane];
    c->attempts++;
    if(yielded) c->yielded++;
    else if(blocked) c->blocked++;
    else if(progress && lane) c->progress++;
}
static inline void r2_ci_lane_metrics_emit(const R2CILaneMetrics *m,const char *layout,unsigned last)
{
    if(!m || !layout || last>R2_CI_METRIC_MAX) return;
    for(unsigned lane=0;lane<=last;lane++) {
        const R2CILaneCount *c=&m->slot[lane];
        fprintf(stderr,"[R2 Scheduler Lane] layout=%s lane=%u attempts=%" PRIu64
            " progress=%" PRIu64 " blocked=%" PRIu64 " yielded=%" PRIu64 "\n",
            layout,lane,c->attempts,c->progress,c->blocked,c->yielded);
    }
}

/* Optional diagnostics are bounded aggregate counters, not a second
 * observer, a durable receipt or a measurement of SQLite lock time. */
typedef struct {
    uint64_t units,lanes[R2_CI_RECURRENT_CONCEPT_SOURCE+1];
    uint64_t recent_visits,recent_offers,feed_attaches;
    uint64_t delivery,acknowledged,deferred,superseded;
    uint64_t blocked,yielded,foreground_skips,optional_units;
    uint64_t slices,fast_slices,work_ms;
    R2CILaneMetrics dispatch;
} R2CISchedulerMetrics;
static inline void r2_ci_scheduler_metrics_record(R2CISchedulerMetrics *m,
    R2CISchedulerStatus status,const R2CISchedulerReport *r)
{
    if(!m || !r) return;
    m->units++;
    if(r->step.lane>=R2_CI_RECURRENT_MAINTENANCE &&
        r->step.lane<=R2_CI_RECURRENT_CONCEPT_SOURCE) m->lanes[r->step.lane]++;
    m->recent_visits+=r->recent_visited!=0;
    m->recent_offers+=r->recent_offered!=0;
    m->feed_attaches+=r->feed==R2_CI_FEED_ATTACH;
    int yielded=status==R2_CI_SCHED_YIELDED;
    if(r->step.lane==R2_CI_RECURRENT_MAINTENANCE) {
        const R2CITick *t=&r->step.page.maintenance;
        m->delivery+=t->delivery_steps;m->acknowledged+=t->acknowledged;
        m->deferred+=t->deferred;m->superseded+=t->superseded;
        yielded|=t->yielded!=0;
    }
    m->yielded+=yielded!=0;
    int blocked=r->metrics_blocked || status==R2_CI_SCHED_ERROR || status==R2_CI_SCHED_FEED_BLOCKED ||
        r->step.status==R2_CI_RECURRENT_BLOCKED;
    m->blocked+=blocked!=0;
    unsigned lane=r->metrics_lane;
    int progress=r->metrics_progress;
    if(!lane && r->step.lane>=R2_CI_RECURRENT_MAINTENANCE && r->step.lane<=R2_CI_RECURRENT_CONCEPT_SOURCE) {
        lane=(unsigned)r->step.lane;progress=r->step.status==R2_CI_RECURRENT_PROGRESS;
    }
    r2_ci_lane_metrics_record(&m->dispatch,lane,progress,blocked,yielded);
}

/* Native callbacks run outside derived-store transactions. Keep their
 * results tied to the same coordinator before the next operation. */
static inline int r2_ci_scheduler_binding_matches(const R2CISchedulerRuntime *s)
{
    R2CICoordinator actual={0};
    return s && !r2_ci_coordinator_binding(s->work,s->queue,s->index,&actual) &&
        r2_ci_coordinator_same(&s->recurrent.maintenance,&actual);
}

static inline void r2_ci_scheduler_close(R2CISchedulerRuntime *s)
{
    if(!s) return;
    if(s->work) sqlite3_close_v2(s->work);
    if(s->queue) sqlite3_close_v2(s->queue);
    if(s->index) sqlite3_close_v2(s->index);
    r2_ci_store_locks_release(&s->derived_locks);
    *s=(R2CISchedulerRuntime){0};
}
/* Inspect existing files read-only before any missing role is created.
 * SQLite's read-only WAL support may use normal sidecars; no table, row
 * or application identity is written. */
static inline int r2_ci_scheduler_readonly_quick_check(sqlite3 *db)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"PRAGMA quick_check(1);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    const unsigned char *p=rc==SQLITE_ROW?sqlite3_column_text(st,0):NULL;
    int ok=p && !strcmp((const char *)p,"ok") && sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}
/* An older installation may predate the identity witness. If its
 * scheduler feed or pending jobs survive, an empty replacement workspace
 * is ambiguous and must not silently become the established workspace.
 * Standalone component initialization does not impose this startup rule. */
static inline int r2_ci_scheduler_legacy_workspace(sqlite3 *work,sqlite3 *queue,sqlite3 *index)
{
    int existing=0;
    if(r2_ci_runtime_classify_store(work,R2_CI_WORKSPACE_APPLICATION_ID,1,&existing)) return -1;
    if(existing) return 0;
    static const struct {int queue;const char *table,*query;} checks[]={
        {0,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_turn_feed' COLLATE NOCASE;",
           "SELECT EXISTS(SELECT 1 FROM main.ci_turn_feed);"},
        {1,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_job' COLLATE NOCASE;",
           "SELECT EXISTS(SELECT 1 FROM main.ci_job);"},
        {1,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_formation_offer' COLLATE NOCASE;",
           "SELECT EXISTS(SELECT 1 FROM main.ci_formation_offer);"}
    };
    for(size_t i=0;i<sizeof(checks)/sizeof(checks[0]);i++) {
        sqlite3 *db=checks[i].queue?queue:index;
        int64_t present=0,history=0;
        if(r2_ci_scalar(db,checks[i].table,&present) ||
            (present && (r2_ci_scalar(db,checks[i].query,&history) || history))) return -1;
    }
    return 0;
}
/* A selected feed is the durable append-discovery lineage for this
 * exact queue, including a completed empty range. Check it BEFORE
 * attaching a native source or publishing a new native witness.
 * No selected feed is a valid legacy/un-enrolled state; historical
 * observations outside the selected feed are not treated as deletion. */
static inline int r2_ci_scheduler_native_feed(sqlite3 *queue,sqlite3 *index,
    const R2EvidenceBounds *bounds)
{
    int existing=0;
    int64_t present=0;
    if(r2_ci_runtime_classify_store(queue,R2_CI_QUEUE_APP_ID,1,&existing) ||
        r2_ci_scalar(index,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_turn_feed' COLLATE NOCASE;",&present))
        return -1;
    if(!existing || !present) return 0;
    if(present!=1) return -1;
    R2EvidenceGeneration token={0},target={0};
    if(r2_ci_queue_token(queue,&token,&target) ||
        sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t selected=0;
    int found=r2_ci_turn_feed_selected_tx(index,&token,&selected);
    int ok=found>=0;
    if(found==1) {
        R2CITurnScan scan={0};
        ok=bounds && bounds->owner==R2_EVIDENCE_LIFE_LOG && bounds->through>=0 &&
            bounds->excluded_nonpositive>=0 && r2_evidence_generation_valid(&bounds->generation) &&
            r2_ci_turn_feed_cursor_tx(index,selected,&scan)==1 &&
            !memcmp(scan.generation.bytes,bounds->generation.bytes,16) && scan.through<=bounds->through;
    }
    return r2_ci_finish(index,ok);
}

static inline R2CIPrepare r2_ci_scheduler_path_preflight(
    const char *const paths[R2_CI_STORE_ROLES],const R2CIStorePath checked[R2_CI_STORE_ROLES],
    const size_t quota[R2_CI_WORKSPACE_CLASSES],const R2CICoordinator *expected,
    int check_source,const R2EvidenceBounds *bounds)
{
    sqlite3 *db[R2_CI_STORE_ROLES]={0};R2CIPrepare rc=R2_CI_PREPARE_PREFLIGHT;
    for(size_t i=0;i<R2_CI_STORE_ROLES;i++) {
        int opened=checked[i].present[0]?
            sqlite3_open_v2(paths[i],&db[i],SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW|SQLITE_OPEN_FULLMUTEX,NULL):
            sqlite3_open(":memory:",&db[i]);
        if(opened!=SQLITE_OK || sqlite3_busy_timeout(db[i],2000)!=SQLITE_OK ||
            r2_ci_scheduler_readonly_quick_check(db[i])) goto done;
    }
    rc=r2_ci_runtime_preflight(db[0],db[1],db[2],quota);
    if(rc==R2_CI_PREPARE_OK && r2_ci_scheduler_legacy_workspace(db[0],db[1],db[2]))
        rc=R2_CI_PREPARE_PREFLIGHT;
    if(rc==R2_CI_PREPARE_OK && check_source && r2_ci_scheduler_native_feed(db[1],db[2],bounds))
        rc=R2_CI_PREPARE_PREFLIGHT;
    if(rc==R2_CI_PREPARE_OK && expected) {
        R2CICoordinator actual={0};
        if(r2_ci_coordinator_binding(db[0],db[1],db[2],&actual) ||
            !r2_ci_coordinator_same(expected,&actual)) rc=R2_CI_PREPARE_PREFLIGHT;
    }
done:
    for(size_t i=0;i<R2_CI_STORE_ROLES;i++) if(db[i]) sqlite3_close(db[i]);
    return rc;
}
static inline R2CIPrepare r2_ci_scheduler_open_checked(R2CISchedulerRuntime *s,
    const char *work,const char *queue,const char *index,
    const size_t quota[R2_CI_WORKSPACE_CLASSES],const R2CICoordinator *expected,
    const R2CIStorePath *locked_paths,int check_source,const R2EvidenceBounds *bounds)
{
    if(!s || s->ready || s->work || s->queue || s->index ||
        !work || work[0]!='/' || !queue || queue[0]!='/' || !index || index[0]!='/' ||
        !strcmp(work,queue) || !strcmp(work,index) || !strcmp(queue,index))
        return R2_CI_PREPARE_ARGUMENT;
    const char *paths[R2_CI_STORE_ROLES]={work,queue,index};
    R2CIStorePath initial[R2_CI_STORE_ROLES],current[R2_CI_STORE_ROLES];
    if(r2_ci_store_paths_check(paths,initial)) return R2_CI_PREPARE_PREFLIGHT;
    if(locked_paths)
        for(size_t i=0;i<R2_CI_STORE_ROLES;i++)
            if(!r2_ci_store_paths_same_main(&locked_paths[i],&initial[i],0)) return R2_CI_PREPARE_PREFLIGHT;
    R2CIPrepare preflight=r2_ci_scheduler_path_preflight(paths,initial,quota,expected,check_source,bounds);
    if(preflight!=R2_CI_PREPARE_OK) return preflight;
    if(r2_ci_store_paths_check(paths,current)) return R2_CI_PREPARE_PREFLIGHT;
    for(size_t i=0;i<R2_CI_STORE_ROLES;i++)
        if(!r2_ci_store_paths_same_main(&initial[i],&current[i],0)) return R2_CI_PREPARE_PREFLIGHT;
    /* No URI options, no attached schemas or replacement of existing
       stores. Repeat preflight after opening the final writable handles. */
    const int flags=SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX|SQLITE_OPEN_NOFOLLOW;
    if(sqlite3_open_v2(work,&s->work,flags,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(queue,&s->queue,flags,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(index,&s->index,flags,NULL)!=SQLITE_OK) {
        r2_ci_scheduler_close(s);return R2_CI_PREPARE_PREFLIGHT;
    }
    if(r2_ci_store_paths_check(paths,current)) {
        r2_ci_scheduler_close(s);return R2_CI_PREPARE_PREFLIGHT;
    }
    for(size_t i=0;i<R2_CI_STORE_ROLES;i++)
        if(!current[i].present[0] || !r2_ci_store_paths_same_main(&initial[i],&current[i],1)) {
            r2_ci_scheduler_close(s);return R2_CI_PREPARE_PREFLIGHT;
        }
    if(r2_ci_scheduler_legacy_workspace(s->work,s->queue,s->index)) {
        r2_ci_scheduler_close(s);return R2_CI_PREPARE_PREFLIGHT;
    }
    if(expected) {
        R2CICoordinator actual={0};
        /* Writable connections have their own FK settings. The read-only
           binding was checked before any missing file could be created. */
        if(sqlite3_exec(s->index,"PRAGMA foreign_keys=ON;",NULL,NULL,NULL)!=SQLITE_OK ||
            sqlite3_exec(s->work,"PRAGMA foreign_keys=ON;",NULL,NULL,NULL)!=SQLITE_OK ||
            sqlite3_exec(s->queue,"PRAGMA foreign_keys=ON;",NULL,NULL,NULL)!=SQLITE_OK ||
            r2_ci_coordinator_binding(s->work,s->queue,s->index,&actual) ||
            !r2_ci_coordinator_same(expected,&actual)) {
            r2_ci_scheduler_close(s);return R2_CI_PREPARE_PREFLIGHT;
        }
    }
    if(check_source && (sqlite3_exec(s->index,"PRAGMA foreign_keys=ON;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_scheduler_native_feed(s->queue,s->index,bounds))) {
        r2_ci_scheduler_close(s);return R2_CI_PREPARE_PREFLIGHT;
    }
    R2CIPrepare rc=r2_ci_runtime_prepare(&s->recurrent,s->work,s->queue,s->index,quota);
    if(rc!=R2_CI_PREPARE_OK || r2_ci_recurrent_enable_concepts(&s->recurrent,s->work,s->queue,s->index) ||
        r2_ci_runtime_set_publish(s->work,s->queue,s->index,&s->recurrent.maintenance)) {
        r2_ci_scheduler_close(s);return rc==R2_CI_PREPARE_OK?R2_CI_PREPARE_BINDING:rc;
    }
    s->recurrent.maintenance.retry_deferred=1;
    s->recurrent.maintenance.deferred_wait=R2_CI_DEFERRED_INTERVAL-1;
    s->ready=1;return R2_CI_PREPARE_OK;
}

static inline R2CIPrepare r2_ci_scheduler_open_expected(R2CISchedulerRuntime *s,
    const char *work,const char *queue,const char *index,
    const size_t quota[R2_CI_WORKSPACE_CLASSES],const R2CICoordinator *expected)
{return r2_ci_scheduler_open_checked(s,work,queue,index,quota,expected,NULL,0,NULL);}

static inline R2CIPrepare r2_ci_scheduler_open(R2CISchedulerRuntime *s,
    const char *work,const char *queue,const char *index,
    const size_t quota[R2_CI_WORKSPACE_CLASSES])
{return r2_ci_scheduler_open_expected(s,work,queue,index,quota,NULL);}

/* A derived main or sidecar must not take a reserved native pathname,
 * even if that native sidecar or marker has not been created yet. */
static inline int r2_ci_scheduler_native_paths(int dir,const char *const paths[R2_CI_STORE_ROLES],
    R2CIStorePath checked[R2_CI_STORE_ROLES])
{
    return r2_ci_store_paths_check(paths,checked) ||
        r2_ci_native_paths_exclude(dir,checked,R2_CI_STORE_ROLES)?-1:0;
}

/* Native production entry point; optional builds without configured paths
 * never call it. The native lock must be held for the core lifetime. */
static inline R2CIPrepare r2_ci_scheduler_open_native_bound(R2CISchedulerRuntime *s,
    const char *work,const char *queue,const char *index,
    const size_t quota[R2_CI_WORKSPACE_CLASSES],int locked_dir,R2CIBoundsReader read,void *context)
{
    R2CICoordinator saved={0};
    const char *paths[R2_CI_STORE_ROLES]={work,queue,index};
    R2CIStorePath checked[R2_CI_STORE_ROLES];
    R2CIStoreLocks locks={0};
    if(!s || s->ready || s->work || s->queue || s->index || s->derived_locks.count)
        return R2_CI_PREPARE_ARGUMENT;
    int state=r2_ci_native_set_read(locked_dir,&saved);
    if(state<0 || r2_ci_scheduler_native_paths(locked_dir,paths,checked) ||
        r2_ci_store_locks_acquire(paths,checked,locked_dir,&locks)) return R2_CI_PREPARE_PREFLIGHT;
    /* The source owner supplies generation and high-water in one native
       snapshot, outside all derived transactions. Explicit enrollment
       still occurs later; lack of generation cannot authorize a feed. */
    R2EvidenceBounds bounds={0};
    int have_bounds=read && !read(context,&bounds);
    R2CIPrepare rc=r2_ci_scheduler_open_checked(s,work,queue,index,quota,state?&saved:NULL,checked,
        read!=NULL,have_bounds?&bounds:NULL);
    if(rc!=R2_CI_PREPARE_OK) {r2_ci_store_locks_release(&locks);return rc;}
    s->derived_locks=locks;
    if(r2_ci_native_set_publish(locked_dir,&s->recurrent.maintenance)) {
        r2_ci_scheduler_close(s);return R2_CI_PREPARE_BINDING;
    }
    return R2_CI_PREPARE_OK;
}

/* Standalone component entry point without a native source callback.
 * Actual core startup uses the source-bound entry point above. */
static inline R2CIPrepare r2_ci_scheduler_open_native(R2CISchedulerRuntime *s,
    const char *work,const char *queue,const char *index,
    const size_t quota[R2_CI_WORKSPACE_CLASSES],int locked_dir)
{return r2_ci_scheduler_open_native_bound(s,work,queue,index,quota,locked_dir,NULL,NULL);}

/* The caller already exclusively holds this directory descriptor for
 * the whole native core lifetime. Only attempts marked under that same
 * lock can be released on a later instance. Legacy attempts stay manual. */
static inline int r2_ci_scheduler_lock_identity(int locked_dir,R2EvidenceGeneration *out)
{
    if(!out) return -1;
    *out=(R2EvidenceGeneration){0};
    struct stat binding;
    if(locked_dir<0 || fstat(locked_dir,&binding) || !S_ISDIR(binding.st_mode)) return -1;
    /* Device/inode numbers identify a lock within this running kernel.
     * A copy on another host or a boot with a new lock domain must not
     * authorize takeover of an earlier claim. */
    char boot[48]={0};
    FILE *identity=fopen("/proc/sys/kernel/random/boot_id","r");
    if(!identity) return -1;
    int got=fgets(boot,sizeof(boot),identity)!=NULL;
    if(fclose(identity) || !got || strlen(boot)!=37 || boot[36]!='\n') return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    const char tag[]="R2 consolidation core lock v1";
    unsigned char digest[R2_CI_DIGEST_BYTES];
    unsigned int n=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        EVP_DigestUpdate(ctx,tag,sizeof(tag)-1)==1 && EVP_DigestUpdate(ctx,boot,36)==1 &&
        r2_ci_digest_u64(ctx,(uint64_t)binding.st_dev) && r2_ci_digest_u64(ctx,(uint64_t)binding.st_ino) &&
        EVP_DigestFinal_ex(ctx,digest,&n)==1 && n==sizeof(digest);
    EVP_MD_CTX_free(ctx);
    R2EvidenceGeneration owner={0};
    if(ok) memcpy(owner.bytes,digest,sizeof(owner.bytes));
    if(!r2_evidence_generation_valid(&owner)) return -1;
    *out=owner;
    return 0;
}

static inline int r2_ci_scheduler_claim_owner(R2CISchedulerRuntime *s,int locked_dir)
{
    if(!s || !s->ready) return -1;
    R2EvidenceGeneration owner={0};
    if(r2_ci_scheduler_lock_identity(locked_dir,&owner)) return -1;
    s->recurrent.maintenance.claim_owner=owner;
    return 0;
}

/* Explicit reasoning opt-in. Maintenance and request-local metadata
 * remain usable without additional model calls. Admission is an observed
 * candidate checkpoint, not a model assertion or automatic promotion. */
static inline int r2_ci_scheduler_enable_reasoning(R2CISchedulerRuntime *s)
{
    if(!s || !s->ready) return -1;
    s->reasoning_enabled=1;
    return 0;
}

/* Keep the selected thread out of inference while one of its accepted
 * decisions still owns delivery. Other threads and the delivery lane
 * remain eligible, including after a scheduler restart. */
static inline int r2_ci_scheduler_thread_pending(const R2CISchedulerRuntime *s,int64_t thread)
{
    if(!s || !s->ready || !s->work || thread<=0) return -1;
    return r2_ci_decision_thread_pending_query(s->work,thread);
}

/* Capture the candidate high-water mark at the start of each round.
 * Native progress for each candidate is durable elsewhere. Advancing
 * this visit cursor before processing isolates a failed candidate and
 * revisits it in the next round. */
static inline int r2_ci_scheduler_candidate_visit(sqlite3 *index,R2CIRecurrentCursor *cursor,int64_t *id)
{
    *id=0;
    R2CIRecurrentCursor next=*cursor;
    if(!r2_ci_recurrent_cursor_valid(next) ||
        (!next.through && r2_ci_scalar(index,"SELECT coalesce(max(id),0) FROM main.ci_candidate;",&next.through)))
        return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,"SELECT id FROM main.ci_candidate "
        "WHERE id>?1 AND id<=?2 ORDER BY id LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,next.after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,next.through);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        *id=sqlite3_column_int64(st,0);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && *id>next.after && *id<=next.through?
            sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    r2_ci_recurrent_advance(&next,*id,found && *id<next.through);
    *cursor=next;
    return found;
}

/* Internal result shared by intent dispatch and interruptible units. */
enum { R2_CI_INTENT_RETRY=-3, R2_CI_INTENT_YIELDED=-2 };

static inline int r2_ci_scheduler_candidate_visit_mode(sqlite3 *index,R2CIRecurrentCursor *cursor,
    int64_t *id,R2CIYield yield,void *yield_ctx)
{
    R2CIRecurrentCursor before=*cursor;
    *id=0;
    if(yield && yield(yield_ctx)) return R2_CI_INTENT_YIELDED;
    int rc=r2_ci_scheduler_candidate_visit(index,cursor,id);
    if(rc>=0 && yield && yield(yield_ctx)) {
        *cursor=before;*id=0;
        return R2_CI_INTENT_YIELDED;
    }
    return rc;
}

static inline int r2_ci_scheduler_candidate_next_mode(R2CISchedulerRuntime *s,
    R2CIYield yield,void *yield_ctx,int64_t *id)
{
    *id=0;
    R2CIRecurrentCursor before=s->candidates;
    int64_t candidate=0;
    int rc=r2_ci_scheduler_candidate_visit_mode(s->index,&s->candidates,&candidate,yield,yield_ctx);
    if(rc!=1) return rc;
    R2CIConceptReview v={0};
    rc=r2_ci_concept_review(s->index,candidate,&v);
    if(rc<0) return -1;
    if(yield && yield(yield_ctx)) {
        s->candidates=before;return R2_CI_INTENT_YIELDED;
    }
    if(!rc) return 0;
    R2CIThread t={0};
    sqlite3_int64 before_changes=sqlite3_total_changes64(s->work);
    R2CIConceptResult result=r2_ci_concept_thread_begin(&s->recurrent.maintenance,s->work,s->queue,s->index,&v,&t);
    if(result==R2_CI_CONCEPT_RETRY) return R2_CI_INTENT_RETRY;
    if(result!=R2_CI_CONCEPT_OK) return -1;
    *id=t.id;
    return sqlite3_total_changes64(s->work)>before_changes;
}
static inline int r2_ci_scheduler_candidate_next(R2CISchedulerRuntime *s,int64_t *id)
{
    int rc=r2_ci_scheduler_candidate_next_mode(s,NULL,NULL,id);
    /* The detached visit API reports whether it found a thread. Only
       scheduler accounting distinguishes an existing thread from creation. */
    return rc==R2_CI_INTENT_RETRY?0:rc==0 && *id>0?1:rc;
}

/* Visit one candidate per history opportunity. A long history cannot
 * monopolize the scheduler. Its own cursor survives round-robin visits
 * and restarts. Completed histories are revisited after a provisional
 * 900-second interval or a new append; backward clocks wait for their
 * former timestamp instead of repeatedly forcing a scan. */
static inline int r2_ci_scheduler_history_next(R2CISchedulerRuntime *s,R2CISourceReader read,void *source,
    int64_t now,R2CIYield yield,void *yield_ctx,R2CISchedulerReport *out)
{
    if(yield && yield(yield_ctx)) return R2_CI_INTENT_YIELDED;
    if(!s->epoch_drain_turn) {
        int pending=r2_ci_epoch_pending_has(s->index);
        if(pending<0) return -1;
        if(pending) {
            if(yield && yield(yield_ctx)) return R2_CI_INTENT_YIELDED;
            /* The ordinary scheduler owns this index and has already
               established its binding. Fence it again before the write. */
            R2CITurnIndexBinding owner={.target=&s->recurrent.maintenance.target,
                .journal=&s->recurrent.maintenance.journal};
            int n=r2_ci_epoch_drain_using(s->index,r2_ci_turn_index_bound,&owner);
            if(n<0) return -1;
            if(n) {s->epoch_drain_turn=1;out->epoch_drain=1;return 1;}
        }
    }
    s->epoch_drain_turn=0;
    int64_t id=0;
    R2CIRecurrentCursor before=s->history_candidates;
    int visit=r2_ci_scheduler_candidate_visit(s->index,&s->history_candidates,&id);
    if(visit!=1) return visit;
    out->intent_id=id;
    /* Give this candidate its own bounded absence-proof opportunity.
       Do not let unrelated pending changes force a new review epoch. */
    int pending=r2_ci_epoch_pending_has(s->index);
    if(pending<0) return -1;
    if(pending) {
        if(yield && yield(yield_ctx)) {
            s->history_candidates=before;return R2_CI_INTENT_YIELDED;
        }
        R2CITurnIndexBinding owner={.target=&s->recurrent.maintenance.target,
            .journal=&s->recurrent.maintenance.journal};
        int certified=r2_ci_epoch_candidate_certify_using(s->index,id,r2_ci_turn_index_bound,&owner);
        if(certified<0) return -1;
        if(certified) {out->epoch_certified=1;return 1;}
    }
    R2CIHistoryScan last={0};
    int n=r2_ci_history_completed_read(s->work,&s->recurrent.maintenance,id,&last);
    if(n<0) return -1;
    /* First finish the captured source pass. Then reduce the entire
       observed ledger, without native callbacks. A periodic rescan may
       begin after a complete epoch-current reduction. A new append
       still starts a new source pass through scan_step's own boundary. */
    /* A legacy completed aggregate may still require a bounded inventory replay. */
    int complete=r2_ci_history_reduce_rotation_ready(s->index,id);
    if(complete<0) return -1;
    int repeat=n==1 && complete==1 && now>=last.completed_at && now-last.completed_at>=900;
    out->history_result=r2_ci_history_scan_step(&s->recurrent.maintenance,s->work,s->queue,s->index,
        id,now,repeat,read,source,yield,yield_ctx,&out->history);
    if(out->history_result==R2_CI_HISTORY_ERROR) return -1;
    if(out->history_result==R2_CI_HISTORY_RETRY) return R2_CI_INTENT_RETRY;
    int reduce=out->history_result==R2_CI_HISTORY_IDLE && n==1 && complete==0;
    if(out->history_result==R2_CI_HISTORY_YIELDED || (reduce && yield && yield(yield_ctx))) {
        s->history_candidates=before;
        return R2_CI_INTENT_YIELDED;
    }
    if(reduce) {
        out->reduction_result=r2_ci_history_reduce_step(s->index,id,&out->reduction);
        if(out->reduction_result==R2_CI_REDUCE_ERROR) return -1;
        return out->reduction_result!=R2_CI_REDUCE_IDLE;
    }
    return out->history_result!=R2_CI_HISTORY_IDLE;
}
/* One candidate per opportunity, independently of history reduction.
 * Catalog construction performs no native callback; the separate sweep
 * performs at most one owner probe and exact source read per unit. */
static inline int r2_ci_scheduler_inventory_next_mode(R2CISchedulerRuntime *s,R2CISourceReader read,void *source,
    int64_t now,R2CIYield yield,void *yield_ctx,R2CISchedulerReport *out)
{
    int64_t id=0;
    R2CIRecurrentCursor before=s->inventory_candidates;
    out->intent_id=0;
    int visit=r2_ci_scheduler_candidate_visit_mode(s->index,&s->inventory_candidates,&id,yield,yield_ctx);
    if(visit!=1) return visit;
    out->inventory_sweep=r2_ci_inventory_native_step(s->index,id,now,read,source,&out->native_inventory);
    int n=out->inventory_sweep==R2_CI_INV_SWEEP_ERROR?-1:
        out->inventory_sweep==R2_CI_INV_SWEEP_PROGRESS?1:0;
    if(out->inventory_sweep==R2_CI_INV_SWEEP_NEED_CATALOG) {
        /* NEED_CATALOG is a read-only outcome: no native cursor or
         * owner observation was advanced. Yield before catalog work. */
        if(yield && yield(yield_ctx)) {
            s->inventory_candidates=before;return R2_CI_INTENT_YIELDED;
        }
        n=r2_ci_inventory_step(s->index,id,&out->inventory);
    }
    if(n==1) out->intent_id=id;
    return n;
}
static inline int r2_ci_scheduler_inventory_next(R2CISchedulerRuntime *s,R2CISourceReader read,void *source,
    int64_t now,R2CISchedulerReport *out)
{
    return r2_ci_scheduler_inventory_next_mode(s,read,source,now,NULL,NULL,out);
}
/* Select only the receipt identity before parsing or delivering its
 * contents. The finite bound comes from the monotonic reasoning receipt
 * or formation offer ID; each lane keeps its own disposable round. A corrupt
 * payload or failed owner operation cannot pin this visit cursor.
 * The delivery readers are bounded to the exact chosen ID. */
typedef enum {
    R2_CI_VISIT_CLASSIFICATION=1,R2_CI_VISIT_KNOWLEDGE,R2_CI_VISIT_EXTENDED,R2_CI_VISIT_FORMATION
} R2CIPendingVisit;

static inline int r2_ci_scheduler_receipt_visit_query(sqlite3 *work,R2CIPendingVisit kind,
    const R2EvidenceGeneration *workspace,int64_t *after,int64_t *through,int64_t *receipt,
    const R2CIExtendedFlights *flights)
{
    if(!receipt || !after || !through) return -1;
    *receipt=0;
    if(!work || *after<0 || *through<*after ||
        (flights && kind!=R2_CI_VISIT_EXTENDED)) return -1;
    if(kind==R2_CI_VISIT_FORMATION) return r2_ci_formation_visit_query(work,after,through,receipt);
    if(kind==R2_CI_VISIT_CLASSIFICATION || kind==R2_CI_VISIT_KNOWLEDGE)
        return r2_ci_reasoning_visit_query(work,kind==R2_CI_VISIT_CLASSIFICATION?R2_CI_REASON_VISIT_CLASSIFICATION:R2_CI_REASON_VISIT_KNOWLEDGE,after,through,receipt);
    if(kind!=R2_CI_VISIT_EXTENDED) return -1;
    int64_t excluded[R2_CI_EXTENDED_FLIGHTS]={0};
    if(flights) for(unsigned i=0;i<R2_CI_EXTENDED_FLIGHTS;i++) excluded[i]=r2_ci_scheduler_extended_slot_receipt(flights,i);
    return r2_ci_reasoning_visit_query_excluding(work,R2_CI_REASON_VISIT_EXTENDED,workspace,excluded,
        after,through,receipt);
}

static inline int r2_ci_scheduler_receipt_visit_excluding(sqlite3 *work,R2CIPendingVisit kind,
    const R2EvidenceGeneration *workspace,int64_t *after,int64_t *through,int64_t *receipt,
    const R2CIExtendedFlights *flights)
{
    if(receipt) *receipt=0;
    if(!work || !sqlite3_get_autocommit(work)) return -1;
    return r2_ci_scheduler_receipt_visit_query(work,kind,workspace,after,through,receipt,flights);
}

static inline int r2_ci_scheduler_receipt_visit(sqlite3 *work,R2CIPendingVisit kind,
    const R2EvidenceGeneration *workspace,int64_t *after,int64_t *through,int64_t *receipt)
{
    return r2_ci_scheduler_receipt_visit_excluding(work,kind,workspace,after,through,receipt,NULL);
}

/* A receipt lookup consumes only a disposable scan position. If a
 * foreground request arrives before processing the chosen receipt,
 * restore that position; never rewind after a durable unit begins. */
static inline int r2_ci_scheduler_receipt_visit_mode_excluding(sqlite3 *work,R2CIPendingVisit kind,
    const R2EvidenceGeneration *workspace,int64_t *after,int64_t *through,int64_t *receipt,
    R2CIYield yield,void *yield_ctx,const R2CIExtendedFlights *flights)
{
    int64_t saved_after=*after,saved_through=*through;
    *receipt=0;
    if(yield && yield(yield_ctx)) return R2_CI_INTENT_YIELDED;
    int n=r2_ci_scheduler_receipt_visit_excluding(work,kind,workspace,after,through,receipt,flights);
    if(n>=0 && yield && yield(yield_ctx)) {
        *after=saved_after;*through=saved_through;*receipt=0;
        return R2_CI_INTENT_YIELDED;
    }
    return n;
}

static inline int r2_ci_scheduler_receipt_visit_mode(sqlite3 *work,R2CIPendingVisit kind,
    const R2EvidenceGeneration *workspace,int64_t *after,int64_t *through,int64_t *receipt,
    R2CIYield yield,void *yield_ctx)
{
    return r2_ci_scheduler_receipt_visit_mode_excluding(work,kind,workspace,after,through,receipt,yield,yield_ctx,NULL);
}

static inline int r2_ci_scheduler_classification_next_mode(R2CISchedulerRuntime *s,R2CISourceReader read,
    void *source,R2CIYield yield,void *yield_ctx,R2CISchedulerReport *out)
{
    out->intent_id=0;
    int64_t selected=0;
    int n=r2_ci_scheduler_receipt_visit_mode(s->work,R2_CI_VISIT_CLASSIFICATION,NULL,
        &s->pending_after,&s->pending_through,&selected,yield,yield_ctx);
    if(n!=1) return n;
    out->intent_id=selected;
    R2CIReasoningReceipt r={0};
    n=r2_ci_reasoning_pending_step_range(&s->recurrent.maintenance,s->work,s->queue,s->index,
        selected-1,selected,read,source,&r);
    if(n==1) {
        if(r.id!=selected) return -1;
        out->intent_state=r.state;
    }
    return n;
}

static inline int r2_ci_scheduler_classification_next(R2CISchedulerRuntime *s,R2CISourceReader read,
    void *source,R2CISchedulerReport *out)
{
    return r2_ci_scheduler_classification_next_mode(s,read,source,NULL,NULL,out);
}

static inline int r2_ci_scheduler_knowledge_next_mode(R2CISchedulerRuntime *s,R2CISourceReader read,
    void *source,R2CIYield yield,void *yield_ctx,R2CISchedulerReport *out)
{
    out->intent_id=0;out->knowledge_state=R2_CI_KINTENT_PENDING;
    int64_t selected=0,receipt=0;
    int n=r2_ci_scheduler_receipt_visit_mode(s->work,R2_CI_VISIT_KNOWLEDGE,NULL,
        &s->knowledge_after,&s->knowledge_through,&selected,yield,yield_ctx);
    if(n!=1) {
        if(!n) s->knowledge_sweep=(R2CIKnowledgeSweep){0};
        return n;
    }
    out->intent_id=selected;
    R2CIKnowledgeSweep before=s->knowledge_sweep;
    n=r2_ci_knowledge_pending_step_sweep_range(&s->recurrent.maintenance,s->work,s->queue,s->index,
        selected-1,selected,read,source,&s->knowledge_sweep,&receipt,&out->knowledge_state);
    if(n==1 && receipt!=selected) n=-1;
    if(n!=1) s->knowledge_sweep=(R2CIKnowledgeSweep){0};
    else if(s->knowledge_sweep.receipt==selected) {
        /* Continue a progressing bounded sweep, but a reset is not new
           progress and must allow later pending decisions a visit. */
        if(before.receipt!=selected || s->knowledge_sweep.next>before.next)
            s->knowledge_after=selected-1;
        else s->knowledge_sweep=(R2CIKnowledgeSweep){0};
    }
    return n;
}

static inline int r2_ci_scheduler_knowledge_next(R2CISchedulerRuntime *s,R2CISourceReader read,
    void *source,R2CISchedulerReport *out)
{
    return r2_ci_scheduler_knowledge_next_mode(s,read,source,NULL,NULL,out);
}

/* Progressing freshness sweeps use independent slots. A blocked,
 * completed, missing or reset sweep releases its slot; its durable
 * intent is unchanged except by the original transfer operation.
 * Waiting receipts never borrow or evict a progressing proof. */
static inline int r2_ci_scheduler_extended_flight_valid(const R2CIExtendedFlights *f)
{
    if(f->next>=R2_CI_EXTENDED_FLIGHTS || (f->discover_first!=0 && f->discover_first!=1)) return 0;
    for(unsigned i=0;i<R2_CI_EXTENDED_FLIGHTS;i++) {
        const R2CIExtendedFreshness *a=&f->slot[i];
        if(a->receipt<0 || (a->receipt? a->position<=0:a->position!=0)) return 0;
        if(f->staging[i]<0 || (a->receipt && f->staging[i])) return 0;
        int64_t receipt=r2_ci_scheduler_extended_slot_receipt(f,i);
        if(receipt) for(unsigned j=0;j<i;j++) if(r2_ci_scheduler_extended_slot_receipt(f,j)==receipt) return 0;
    }
    return 1;
}
static inline int r2_ci_scheduler_extended_flight_step(R2CISchedulerRuntime *s,int64_t selected,
    unsigned slot,R2CISourceReader read,void *source,R2CISchedulerReport *out)
{
    if(selected<=0 || slot>=R2_CI_EXTENDED_FLIGHTS) return -1;
    R2CIExtendedFreshness *saved=&s->extended_flights.slot[slot];
    int64_t *staging=&s->extended_flights.staging[slot];
    int64_t occupied=r2_ci_scheduler_extended_slot_receipt(&s->extended_flights,slot);
    if(occupied && occupied!=selected) return -1;
    R2CIExtendedFreshness fresh=*saved;
    int64_t local_after=selected-1,receipt=0;
    int stage_progress=0;
    out->intent_id=selected;
    int n=r2_ci_extended_transfer_step_range_observed(&s->recurrent.maintenance,s->work,s->queue,s->index,
        &local_after,selected,&receipt,&fresh,read,source,&out->knowledge_state,&stage_progress);
    if(n==1 && receipt!=selected) n=-1;
    out->extended_progress=n==1 && out->knowledge_state==R2_CI_KINTENT_PENDING?1:-1;
    if(n==1 && local_after==selected-1 && out->knowledge_state==R2_CI_KINTENT_PENDING &&
        fresh.receipt==selected && fresh.position>saved->position)
        *saved=fresh;
    else *saved=(R2CIExtendedFreshness){0};
    /* Reuse the already bounded maintenance interleave for admitted
     * staging. A ticket carries only a receipt, never a freshness claim.
     * Each visit independently checks the original durable owners. */
    *staging=s->resume_extended_enabled && n==1 &&
        out->knowledge_state==R2_CI_KINTENT_PENDING && stage_progress && !saved->receipt?selected:0;
    return n;
}

static inline int r2_ci_scheduler_extended_next_mode(R2CISchedulerRuntime *s,R2CISourceReader read,
    void *source,R2CIYield yield,void *yield_ctx,R2CISchedulerReport *out)
{
    out->intent_id=0;out->knowledge_state=R2_CI_KINTENT_PENDING;
    R2CIExtendedFlights *f=&s->extended_flights;
    if(!r2_ci_scheduler_extended_flight_valid(f)) return -1;
    unsigned active,free_slot;
    int64_t ids[R2_CI_EXTENDED_FLIGHTS];
    for(unsigned i=0;i<R2_CI_EXTENDED_FLIGHTS;i++) ids[i]=r2_ci_scheduler_extended_slot_receipt(f,i);
    if(r2_ci_reasoning_flight_order(ids,f->next,&active,&free_slot)) return -1;
    int64_t before_after=s->extended_after,before_through=s->extended_through;
    if(free_slot<R2_CI_EXTENDED_FLIGHTS && (active==R2_CI_EXTENDED_FLIGHTS || f->discover_first)) {
        int64_t selected=0;
        int n=r2_ci_scheduler_receipt_visit_mode_excluding(s->work,R2_CI_VISIT_EXTENDED,
            &s->recurrent.maintenance.workspace,&s->extended_after,&s->extended_through,
            &selected,yield,yield_ctx,f);
        if(n<0) return n;
        if(n==1) {
            f->discover_first=0;
            return r2_ci_scheduler_extended_flight_step(s,selected,free_slot,read,source,out);
        }
        if(active==R2_CI_EXTENDED_FLIGHTS) return 0;
        s->observation.probes.discovery_fallback++;
    }
    if(active==R2_CI_EXTENDED_FLIGHTS) return -1;
    if(yield && yield(yield_ctx)) {
        /* An empty discovery fallback has not attempted a receipt. */
        s->extended_after=before_after;s->extended_through=before_through;
        return R2_CI_INTENT_YIELDED;
    }
    int n=r2_ci_scheduler_extended_flight_step(s,r2_ci_scheduler_extended_slot_receipt(f,active),active,read,source,out);
    f->next=(active+1)%R2_CI_EXTENDED_FLIGHTS;f->discover_first=1;
    return n;
}

static inline int r2_ci_scheduler_extended_next(R2CISchedulerRuntime *s,R2CISourceReader read,
    void *source,R2CISchedulerReport *out)
{
    return r2_ci_scheduler_extended_next_mode(s,read,source,NULL,NULL,out);
}

static inline int r2_ci_scheduler_intent(R2CISchedulerRuntime *s,R2CISourceReader read,void *source,
    int64_t now,R2CIYield yield,void *yield_ctx,R2CISchedulerReport *out)
{
    if(yield && yield(yield_ctx)) return R2_CI_INTENT_YIELDED;
    if(!s->intent_lane) {
        out->intent_lane=1;
        int rc=r2_ci_scheduler_classification_next_mode(s,read,source,yield,yield_ctx,out);
        if(rc!=R2_CI_INTENT_YIELDED) s->intent_lane=1;
        return rc;
    }
    if(s->intent_lane==1) {
        out->intent_lane=2;
        int rc=r2_ci_scheduler_candidate_next_mode(s,yield,yield_ctx,&out->intent_id);
        if(rc!=R2_CI_INTENT_YIELDED) s->intent_lane=2;
        return rc;
    }
    if(s->intent_lane==2) {
        out->intent_lane=3;
        int rc=r2_ci_scheduler_history_next(s,read,source,now,yield,yield_ctx,out);
        if(rc!=R2_CI_INTENT_YIELDED) s->intent_lane=3;
        return rc;
    }
    if(s->intent_lane==3) {
        out->intent_lane=4;
        /* One shared opportunity may fall back to the other kind only
         * when the first had no selected receipt. An extended native
         * outage returns zero even though a receipt was examined. Do
         * not start a second operation or rewind the consumed visit. */
        out->knowledge_state=R2_CI_KINTENT_PENDING;
        int extended_first=s->extended_turn;
        int64_t knowledge_after=s->knowledge_after,knowledge_through=s->knowledge_through;
        int64_t extended_after=s->extended_after,extended_through=s->extended_through;
        R2CIKnowledgeSweep sweep=s->knowledge_sweep;
        R2CIExtendedFlights flights=s->extended_flights;
        int rc=extended_first?r2_ci_scheduler_extended_next_mode(s,read,source,yield,yield_ctx,out):
            r2_ci_scheduler_knowledge_next_mode(s,read,source,yield,yield_ctx,out);
        if(!rc && !out->intent_id) {
            if(extended_first) s->observation.probes.extended_fallback++;
            else s->observation.probes.knowledge_fallback++;
            rc=extended_first?r2_ci_scheduler_knowledge_next_mode(s,read,source,yield,yield_ctx,out):
                r2_ci_scheduler_extended_next_mode(s,read,source,yield,yield_ctx,out);
        }
        if(rc==R2_CI_INTENT_YIELDED) {
            /* The first kind may have reached the end of an empty
             * round before the second yielded. Neither attempted a
             * receipt, so preserve both disposable positions. */
            s->knowledge_after=knowledge_after;s->knowledge_through=knowledge_through;
            s->extended_after=extended_after;s->extended_through=extended_through;
            s->knowledge_sweep=sweep;s->extended_flights=flights;
        } else {
            s->intent_lane=4;s->extended_turn=!extended_first;
        }
        /* A recoverable outage examined a receipt and consumed its
         * opportunity, even though no destination progress was made. */
        out->metrics_progress=rc>0;
        return !rc && out->intent_id?1:rc;
    }
    if(s->intent_lane==4) {
        out->intent_lane=5;s->intent_lane=5;
        int rc=r2_ci_cue_reconcile_step(s->index,&out->comparisons);
        out->intent_id=out->comparisons.candidate;
        return rc;
    }
    out->intent_lane=6;
    int rc=r2_ci_scheduler_inventory_next_mode(s,read,source,now,yield,yield_ctx,out);
    if(rc!=R2_CI_INTENT_YIELDED) s->intent_lane=0;
    return rc;
}

/* One formation opportunity per call. Reconcile a committed result
 * before resolving sources or invoking the model again. A temporary
 * outage advances the disposable cursor, not the durable offer state.
 * No inference runs inside this interface or a SQLite transaction. */
typedef enum {
    R2_CI_FORM_NEXT_ERROR=-1,R2_CI_FORM_NEXT_IDLE=0,
    R2_CI_FORM_NEXT_PROGRESS,R2_CI_FORM_NEXT_INPUT,R2_CI_FORM_NEXT_YIELDED,
    R2_CI_FORM_NEXT_CONTEXT_DEFERRED
} R2CIFormationNext;
static inline R2CIFormationNext r2_ci_scheduler_formation_next_probed(
    R2CISchedulerRuntime *s,R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,
    R2CIFormationProbe probe,void *probe_ctx,R2CIFormationInput *out)
{
    if(!out) return R2_CI_FORM_NEXT_ERROR;
    *out=(R2CIFormationInput){0};
    if(!s || !s->ready || !s->reasoning_enabled || !read) return R2_CI_FORM_NEXT_ERROR;
    int64_t before_after=s->formation_after,before_through=s->formation_through;
    int64_t selected=0;
    int n=r2_ci_scheduler_receipt_visit_mode(s->queue,R2_CI_VISIT_FORMATION,NULL,
        &s->formation_after,&s->formation_through,&selected,yield,yield_ctx);
    if(n==R2_CI_INTENT_YIELDED) return R2_CI_FORM_NEXT_YIELDED;
    if(n<0) return R2_CI_FORM_NEXT_ERROR;
    if(!n) return R2_CI_FORM_NEXT_IDLE;
    R2CIFormationOffer offer={0};
    n=r2_ci_formation_offer_read_tx(s->queue,selected,0,&offer);
    if(n<0) return R2_CI_FORM_NEXT_ERROR;
    if(!n || offer.state!=R2_CI_FORM_PENDING) return R2_CI_FORM_NEXT_PROGRESS;
    if(memcmp(offer.queue.bytes,s->recurrent.maintenance.queue.bytes,16) ||
        memcmp(offer.target.bytes,s->recurrent.maintenance.target.bytes,16) ||
        !r2_ci_scheduler_binding_matches(s))
        return R2_CI_FORM_NEXT_ERROR;
    R2CIFormationResult result={0};
    n=r2_ci_formation_result_read_tx(s->index,&offer,&result);
    if(n<0) return R2_CI_FORM_NEXT_ERROR;
    if(n) return r2_ci_formation_offer_finish(s->queue,&offer,R2_CI_FORM_DECIDED,result.candidate)?
        R2_CI_FORM_NEXT_ERROR:R2_CI_FORM_NEXT_PROGRESS;
    if(probe) {
        R2CIFormationProbeResult capacity=probe(&offer,read,source,yield,yield_ctx,probe_ctx);
        if(capacity==R2_CI_FORM_PROBE_YIELD || (yield && yield(yield_ctx))) {
            s->formation_after=before_after;s->formation_through=before_through;
            return R2_CI_FORM_NEXT_YIELDED;
        }
        R2CIFormationOffer current={0};
        if(!r2_ci_scheduler_binding_matches(s) ||
            r2_ci_formation_offer_read_tx(s->queue,offer.id,0,&current)!=1 ||
            current.state!=R2_CI_FORM_PENDING || !r2_ci_formation_offer_same(&offer,&current))
            return R2_CI_FORM_NEXT_ERROR;
        if(yield && yield(yield_ctx)) {
            s->formation_after=before_after;s->formation_through=before_through;
            return R2_CI_FORM_NEXT_YIELDED;
        }
        if(capacity==R2_CI_FORM_PROBE_DEFER) return R2_CI_FORM_NEXT_CONTEXT_DEFERRED;
        if(capacity!=R2_CI_FORM_PROBE_ALLOW) return R2_CI_FORM_NEXT_ERROR;
    }
    R2CIFormationPreparation rc=r2_ci_formation_prepare_bound(s->index,&offer,
        &s->recurrent.maintenance.journal,read,source,yield,yield_ctx,out);
    if(rc==R2_CI_FORMATION_YIELDED) {
        s->formation_after=before_after;s->formation_through=before_through;
        return R2_CI_FORM_NEXT_YIELDED;
    }
    if(rc==R2_CI_FORMATION_ERROR || !r2_ci_scheduler_binding_matches(s)) {
        *out=(R2CIFormationInput){0};
        return R2_CI_FORM_NEXT_ERROR;
    }
    if(rc==R2_CI_FORMATION_READY) return R2_CI_FORM_NEXT_INPUT;
    if(rc==R2_CI_FORMATION_STALE || rc==R2_CI_FORMATION_TOO_LARGE) {
        R2CIFormationState state=rc==R2_CI_FORMATION_STALE?R2_CI_FORM_OBSOLETE:R2_CI_FORM_DEFERRED;
        if(r2_ci_formation_offer_finish(s->queue,&offer,state,0)) return R2_CI_FORM_NEXT_ERROR;
    }
    return R2_CI_FORM_NEXT_PROGRESS;
}
static inline R2CIFormationNext r2_ci_scheduler_formation_next_mode(
    R2CISchedulerRuntime *s,R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,R2CIFormationInput *out)
{return r2_ci_scheduler_formation_next_probed(s,read,source,yield,yield_ctx,NULL,NULL,out);}
static inline R2CIFormationNext r2_ci_scheduler_formation_next(
    R2CISchedulerRuntime *s,R2CISourceReader read,void *source,R2CIFormationInput *out)
{
    return r2_ci_scheduler_formation_next_mode(s,read,source,NULL,NULL,out);
}
/* Return 0 acknowledged, 1 changed input, -1 error (including a
 * committed index decision whose queue acknowledgment failed).
 * Replay of the latter never calls the model a second time. */
static inline int r2_ci_scheduler_formation_accept(R2CISchedulerRuntime *s,
    const R2CIFormationInput *input,const R2CIFormationDecision *decision,
    R2CISourceReader read,void *source,R2CIFormationResult *out)
{
    if(!out) return -1;
    *out=(R2CIFormationResult){0};
    if(!s || !s->ready || !s->reasoning_enabled || !r2_ci_formation_input_valid(input) || !read) return -1;
    R2CIFormationOffer offer={0};
    if(r2_ci_formation_offer_read_tx(s->queue,input->offer.id,0,&offer)!=1 ||
        !r2_ci_formation_offer_same(&input->offer,&offer) || offer.state!=R2_CI_FORM_PENDING ||
        memcmp(offer.queue.bytes,s->recurrent.maintenance.queue.bytes,16) ||
        memcmp(offer.target.bytes,s->recurrent.maintenance.target.bytes,16) ||
        !r2_ci_scheduler_binding_matches(s)) return -1;
    int rc=r2_ci_formation_commit_bound(s->index,input,decision,&s->recurrent.maintenance.journal,
        read,source,out);
    if(rc) return rc;
    if(!r2_ci_scheduler_binding_matches(s)) return -1;
    return r2_ci_formation_offer_finish(s->queue,&offer,R2_CI_FORM_DECIDED,out->candidate);
}

/* Already admitted delivery can share the cooperative slice. Discovery
 * and ordinary intent rotation still occur through their usual lane. */
static inline unsigned r2_ci_scheduler_active_extended_slot(const R2CISchedulerRuntime *s)
{
    if(s && s->resume_extended_enabled) {
        const R2CIExtendedFlights *flights=&s->extended_flights;
        for(unsigned i=0;i<R2_CI_EXTENDED_FLIGHTS;i++) {
            unsigned slot=(flights->next+i)%R2_CI_EXTENDED_FLIGHTS;
            if(r2_ci_scheduler_extended_slot_receipt(flights,slot)) return slot;
        }
    }
    return R2_CI_EXTENDED_FLIGHTS;
}

static inline int r2_ci_scheduler_has_extended_delivery(const R2CISchedulerRuntime *s)
{
    return r2_ci_scheduler_active_extended_slot(s)<R2_CI_EXTENDED_FLIGHTS;
}

/* The ordinary native worker still checks at its original one-second
 * cadence. Known turn or reasoning work may receive another bounded cognitive slice
 * after a shorter pause, only when the previous slice advanced the
 * scheduler without a failure or foreground yield. This is a provisional
 * idle duty policy, not a real-time CPU limit: an in-flight SQLite unit
 * cannot be preempted. Keep the full idle delay for slow/blocked work. */
enum {
    R2_CI_IDLE_PAUSE_MS=1000,
    R2_CI_TURN_SLICE_MS=20,
    R2_CI_BACKLOG_MIN_PAUSE_MS=80
};
static inline unsigned r2_ci_scheduler_pause_ms(uint64_t elapsed_ms,
    int backlog,int advanced,int interrupted)
{
    if(!backlog || !advanced || interrupted ||
        elapsed_ms>=R2_CI_IDLE_PAUSE_MS/4) return R2_CI_IDLE_PAUSE_MS;
    unsigned pause=(unsigned)elapsed_ms*4;
    return pause<R2_CI_BACKLOG_MIN_PAUSE_MS?R2_CI_BACKLOG_MIN_PAUSE_MS:pause;
}

/* The existing ready index makes this an existence probe, even with a
 * long retained history. Claim recovery and deferred retries keep their
 * ordinary pacing when no turn scan or pending consolidation remains. */
static inline int r2_ci_scheduler_has_turn_backlog(const R2CISchedulerRuntime *s)
{
    if(!s || !s->ready) return 0;
    int64_t pending=0;
    return s->recurrent.turn_scan ||
        (s->recent_turns_enabled && s->recent_turns.id && s->recent_turns.after<s->recent_turns.through) ||
        (!r2_ci_scalar(s->queue,"SELECT EXISTS(SELECT 1 FROM main.ci_job WHERE state=1);",&pending) && pending==1);
}

/* Bind the supplemental reader to the current durable feed selection,
 * including a completed (or initially empty) range. The first selection
 * in a process establishes the historical boundary. Later selections
 * carry unexamined recent work forward rather than treating a newly
 * pinned high-water mark as coverage. Only the historical scan can
 * certify coverage or write gaps. Never regress either position. */
static inline int r2_ci_scheduler_recent_anchor(R2CISchedulerRuntime *s,R2CITurnScan *out,
    int *manual_out)
{
    if(!s || !out || !manual_out || !r2_ci_scheduler_binding_matches(s)) return -1;
    int64_t selected=0;
    int found=r2_ci_turn_feed_selected_tx(s->index,&s->recurrent.maintenance.queue,&selected);
    if(found<0) return -1;
    /* Explicitly attached historical rescans remain supported. Their
       independent coverage does not become the normal append watermark. */
    int64_t id=s->recurrent.turn_scan?s->recurrent.turn_scan:
        found?selected:s->recent_turns.id;
    if(id<=0) return -1;
    int manual=!found || id!=selected;
    R2CITurnScan durable={0};
    if(r2_ci_turn_scan_read(s->index,id,&durable)!=1 ||
        r2_ci_turn_scan_mode(s->index,id,&s->recurrent.maintenance.queue)) return -1;
    if(r2_ci_turn_recent_anchor(&s->recent_turns,s->recent_manual,&durable,manual,out)) return -1;
    *manual_out=manual;return 0;
}

/* Seed the recent boundary even if the native feed is empty. The native
 * bounds callback precedes this call; reject rewind or lineage change of
 * either the durable selection or already observed supplemental window. */
static inline R2CIFeedResult r2_ci_scheduler_feed_attach(R2CISchedulerRuntime *s,
    const R2EvidenceBounds *bounds)
{
    if(!s || !bounds || !r2_ci_scheduler_binding_matches(s)) return R2_CI_FEED_ERROR;
    if(s->recent_turns_enabled && s->recent_turns.id) {
        if(bounds->owner!=R2_EVIDENCE_LIFE_LOG || bounds->excluded_nonpositive<0 ||
            bounds->through<0 || !r2_evidence_generation_valid(&bounds->generation))
            return R2_CI_FEED_ERROR;
        if(memcmp(bounds->generation.bytes,s->recent_turns.generation.bytes,16))
            return R2_CI_FEED_SOURCE_CHANGED;
        if(bounds->through<s->recent_turns.through) return R2_CI_FEED_REWOUND;
    }
    R2CIFeedResult result=r2_ci_turn_feed_attach(&s->recurrent,s->work,s->queue,s->index,bounds);
    if(s->recent_turns_enabled && (result==R2_CI_FEED_ATTACH || result==R2_CI_FEED_IDLE)) {
        R2CITurnScan current={0};int manual=0;
        if(r2_ci_scheduler_recent_anchor(s,&current,&manual) || manual ||
            memcmp(current.generation.bytes,bounds->generation.bytes,16) ||
            current.through>bounds->through) return R2_CI_FEED_ERROR;
        s->recent_turns=current;s->recent_manual=manual;
    }
    return result;
}

/* Visit one supplemental row after a historical source opportunity, or
 * after the prospective lane when the historical feed has no work.
 * This lane never writes the durable scan checkpoint. */
static inline R2CISchedulerStatus r2_ci_scheduler_recent_turn(R2CISchedulerRuntime *s,
    R2CIBoundsReader bounds,R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,
    R2CISchedulerReport *out)
{
    R2CITurnScan current={0};int manual=0;
    if(r2_ci_scheduler_recent_anchor(s,&current,&manual)) return R2_CI_SCHED_ERROR;
    if(current.after==current.through) {
        R2EvidenceBounds native={0};
        out->bounds_status=bounds(source,&native);
        if(yield && yield(yield_ctx)) return R2_CI_SCHED_YIELDED;
        if(out->bounds_status || !r2_ci_scheduler_binding_matches(s) ||
            native.owner!=R2_EVIDENCE_LIFE_LOG || native.excluded_nonpositive<0 ||
            native.through<0 || !r2_evidence_generation_valid(&native.generation)) {
            out->feed=R2_CI_FEED_ERROR;return R2_CI_SCHED_FEED_BLOCKED;
        }
        if(memcmp(native.generation.bytes,current.generation.bytes,16)) {
            out->feed=R2_CI_FEED_SOURCE_CHANGED;return R2_CI_SCHED_FEED_BLOCKED;
        }
        if(native.through<current.through) {
            out->feed=R2_CI_FEED_REWOUND;return R2_CI_SCHED_FEED_BLOCKED;
        }
        current.through=native.through;
    }
    if(current.after==current.through) {
        s->recent_turns=current;s->recent_manual=manual;
        return R2_CI_SCHED_IDLE;
    }
    if(yield && yield(yield_ctx)) return R2_CI_SCHED_YIELDED;
    int offered=r2_ci_turn_queue_recent_step_readers(s->queue,s->index,&s->recurrent.maintenance,
        &current,read,s->recurrent.turn_discovery,source);
    if(offered<0 || !r2_ci_scheduler_binding_matches(s)) {
        out->feed=R2_CI_FEED_ERROR;return R2_CI_SCHED_FEED_BLOCKED;
    }
    s->recent_turns=current;s->recent_manual=manual;
    out->recent_visited=1;out->recent_offered=offered!=0;
    if(offered) s->recurrent.recent_queue_work=1;
    return R2_CI_SCHED_UNIT;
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
        out->metrics_lane=R2_CI_METRIC_FEED;
        R2EvidenceBounds b={0};
        out->bounds_status=bounds(source,&b);
        if(yield && yield(yield_ctx)) {
            *out=(R2CISchedulerReport){.status=R2_CI_SCHED_YIELDED,.metrics_lane=R2_CI_METRIC_FEED};
            return out->status;
        }
        s->ticks_until_feed=feed_interval;
        if(out->bounds_status) {out->status=R2_CI_SCHED_FEED_BLOCKED;return out->status;}
        out->feed=r2_ci_scheduler_feed_attach(s,&b);
        out->metrics_progress=out->feed==R2_CI_FEED_ATTACH;
        out->status=out->feed==R2_CI_FEED_IDLE || out->feed==R2_CI_FEED_ATTACH?
            R2_CI_SCHED_UNIT:R2_CI_SCHED_FEED_BLOCKED;
        return out->status;
    }
    if(s->recent_turns_enabled && s->recent_turn_due &&
        (s->recent_turns.id || s->recurrent.turn_scan)) {
        R2CISchedulerStatus recent=r2_ci_scheduler_recent_turn(s,bounds,read,source,yield,yield_ctx,out);
        if(recent==R2_CI_SCHED_YIELDED) {
            *out=(R2CISchedulerReport){.status=recent,.metrics_lane=R2_CI_METRIC_RECENT};return out->status;
        }
        s->recent_turn_due=0;
        if(recent!=R2_CI_SCHED_IDLE) {
            out->metrics_lane=R2_CI_METRIC_RECENT;out->metrics_progress=out->recent_visited!=0;
            out->status=recent;return out->status;
        }
        s->observation.probes.recent_idle++;
    }
    if(s->resume_extended_due) {
        unsigned slot=r2_ci_scheduler_active_extended_slot(s);
        if(slot<R2_CI_EXTENDED_FLIGHTS && yield && yield(yield_ctx)) {
            *out=(R2CISchedulerReport){.status=R2_CI_SCHED_YIELDED,.metrics_lane=R2_CI_METRIC_EXTENDED};return out->status;
        }
        s->resume_extended_due=0;
        if(slot<R2_CI_EXTENDED_FLIGHTS) {
            out->metrics_lane=R2_CI_METRIC_EXTENDED;
            R2CIExtendedFlights *flights=&s->extended_flights;
            if(!r2_ci_scheduler_extended_flight_valid(flights)) return out->status;
            int rc=r2_ci_scheduler_extended_flight_step(s,r2_ci_scheduler_extended_slot_receipt(flights,slot),slot,read,source,out);
            flights->next=(slot+1)%R2_CI_EXTENDED_FLIGHTS;
            out->intent_lane=4;out->metrics_progress=rc>0;
            if(rc>=0) out->status=R2_CI_SCHED_UNIT;
            return out->status;
        }
        s->observation.probes.resume_empty++;
    }
    int idle_gap_probe=0;
    if(!s->ticks_until_gap) {
        out->metrics_lane=R2_CI_METRIC_GAP;
        s->ticks_until_gap=feed_interval;
        int pending=r2_ci_turn_gap_pending(s->index);
        if(pending<0) return out->status;
        idle_gap_probe=!pending;
        if(pending) {
            R2EvidenceBounds b={0};
            out->bounds_status=bounds(source,&b);
            if(yield && yield(yield_ctx)) {
                s->ticks_until_gap=0;
                *out=(R2CISchedulerReport){.status=R2_CI_SCHED_YIELDED,.metrics_lane=R2_CI_METRIC_GAP};
                return out->status;
            }
            if(out->bounds_status) {
                out->status=R2_CI_SCHED_FEED_BLOCKED;
                return out->status;
            }
            if(!r2_ci_scheduler_binding_matches(s)) {
                out->feed=R2_CI_FEED_ERROR;
                out->status=R2_CI_SCHED_FEED_BLOCKED;
                return out->status;
            }
            R2CITurnGapCursor gap_cursor={0};
            int gap=r2_ci_turn_gap_visit(s->index,&s->recurrent.maintenance,&b,&out->feed,&gap_cursor);
            if(gap<0) return out->status;
            if(out->feed!=R2_CI_FEED_IDLE) {
                out->status=R2_CI_SCHED_FEED_BLOCKED;
                return out->status;
            }
            if(gap) {
                if(!r2_ci_turn_gap_repair_observed(s->queue,s->index,&s->recurrent.maintenance,
                        &gap_cursor,&b,read,source,&out->metrics_progress)) out->status=R2_CI_SCHED_UNIT;
                return out->status;
            }
        }
        s->observation.probes.gap_idle++;
    }
    out->metrics_lane=0; /* an idle gap probe can fall through */
    if(s->reasoning_enabled && !s->ticks_until_intent) {
        /* Rotate delivery and initial admission, even if a source is
           temporarily unavailable. Do not replace recurrent maintenance. */
        unsigned observed_lane=s->intent_lane<6?R2_CI_METRIC_INTENT_FIRST+s->intent_lane:0;
        int rc=r2_ci_scheduler_intent(s,read,source,now,yield,yield_ctx,out);
        out->metrics_lane=observed_lane;
        if(out->intent_lane!=4) out->metrics_progress=rc>0;
        if(rc==R2_CI_INTENT_YIELDED) {
            if(idle_gap_probe) s->ticks_until_gap=0;
            *out=(R2CISchedulerReport){.status=R2_CI_SCHED_YIELDED,.metrics_lane=observed_lane};
            return out->status;
        }
        s->ticks_until_intent=4;
        if(rc==R2_CI_INTENT_RETRY) {
            out->metrics_blocked=1;
            out->status=R2_CI_SCHED_IDLE;
        } else if(rc>=0) out->status=rc?R2_CI_SCHED_UNIT:R2_CI_SCHED_IDLE;
        return out->status;
    }
    /* A production selection consumes one concept from a page. Do not
       advance past a second candidate that the owner did not consider. */
    size_t page_limit=s->reasoning_enabled && s->recurrent.next==R2_CI_RECURRENT_CONCEPT?1:limit;
    if(r2_ci_recurrent_step(&s->recurrent,s->work,s->queue,s->index,read,source,now,
        page_limit,yield,yield_ctx,&out->step)) return out->status;
    if(out->step.status==R2_CI_RECURRENT_YIELDED) {
        if(idle_gap_probe) s->ticks_until_gap=0;
        out->status=R2_CI_SCHED_YIELDED;
    } else {
        if(out->step.lane==R2_CI_RECURRENT_SOURCE ||
            (out->step.lane==R2_CI_RECURRENT_PROSPECTIVE && !s->recurrent.turn_scan))
            s->recent_turn_due=s->recent_turns_enabled &&
                (s->recent_turns.id || s->recurrent.turn_scan);
        if(out->step.lane==R2_CI_RECURRENT_MAINTENANCE)
            s->resume_extended_due=r2_ci_scheduler_has_extended_delivery(s);
        if(s->ticks_until_feed) s->ticks_until_feed--;
        if(s->ticks_until_gap) s->ticks_until_gap--;
        if(s->ticks_until_intent) s->ticks_until_intent--;
        out->status=out->step.status==R2_CI_RECURRENT_IDLE?R2_CI_SCHED_IDLE:R2_CI_SCHED_UNIT;
    }
    return out->status;
}
/* A model attempt is not the only consumed cognitive opportunity.
 * Formation preparation and deterministic historical verification can
 * each take arbitrarily many visits before inference becomes available.
 * Rotate after every used optional unit, retaining the shared inference
 * interval in the two callers and the ordinary maintenance interleave. */
typedef int (*R2CIOptionalTick)(R2CISchedulerRuntime *,uint64_t,uint64_t *,int *);
static inline int r2_ci_scheduler_optional_tick(R2CISchedulerRuntime *s,uint64_t now,
    uint64_t *last_attempt,int *attempted,int *formation_first,
    R2CIOptionalTick formation,R2CIOptionalTick reasoning)
{
    if(!s || !last_attempt || !attempted || !formation_first || !formation || !reasoning ||
        (*formation_first!=0 && *formation_first!=1)) return 0;
    int first=*formation_first;
    int used=first?formation(s,now,last_attempt,attempted):reasoning(s,now,last_attempt,attempted);
    if(!used) {
        first=!first;
        used=first?formation(s,now,last_attempt,attempted):reasoning(s,now,last_attempt,attempted);
    }
    if(used) *formation_first=!first;
    return used;
}

/* Production consumes a one-candidate discovery page as part of the
 * same cooperative opportunity. A foreground request arriving between
 * discovery and the actual selection must not silently consume that
 * candidate. Concept discovery is read-only; restore exactly its
 * disposable scheduler position and tick counters before yielding.
 * A completed selection attempt (including a partial durable proof)
 * is a real unit and must never be rewound. */
static inline R2CISchedulerStatus r2_ci_scheduler_step_select(R2CISchedulerRuntime *s,
    R2CIBoundsReader bounds,R2CISourceReader read,void *source,int64_t now,
    unsigned feed_interval,size_t limit,R2CIYield yield,void *yield_ctx,R2CISchedulerReport *out)
{
    if(!s || !out) return R2_CI_SCHED_ERROR;
    R2CIRecurrentCursor before=s->recurrent.concepts;
    R2CIRecurrentLane lane=s->recurrent.next;
    unsigned narrow=s->recurrent.narrow_discovery,incomplete=s->recurrent.incomplete_discovery;
    unsigned feed=s->ticks_until_feed,gap=s->ticks_until_gap,intent=s->ticks_until_intent;
    R2CISchedulerStatus status=r2_ci_scheduler_step(s,bounds,read,source,now,feed_interval,
        limit,yield,yield_ctx,out);
    if(status!=R2_CI_SCHED_UNIT || !s->reasoning_enabled || s->recurrent.selection.thread ||
        out->step.lane!=R2_CI_RECURRENT_CONCEPT || out->step.status!=R2_CI_RECURRENT_PROGRESS)
        return status;
    if(out->step.page.concepts.count!=1) {
        out->status=R2_CI_SCHED_ERROR;return out->status;
    }
    const R2CIConceptCue *cue=&out->step.page.concepts.items[0];
    if(yield && yield(yield_ctx)) goto interrupted;
    if(cue->candidate_missing) return status;
    int pending=r2_ci_scheduler_thread_pending(s,cue->thread);
    if(yield && yield(yield_ctx)) goto interrupted;
    if(pending<0) {
        out->selection_thread=cue->thread;out->selection_result=R2_CI_CONCEPT_REFRESH_ERROR;
        return status;
    }
    if(pending) return status;
    out->selection_thread=cue->thread;
    out->selection_result=r2_ci_recurrent_select_concept(&s->recurrent,s->work,s->queue,s->index,
        cue->thread,cue->version);
    return status;
interrupted:
    s->recurrent.concepts=before;s->recurrent.next=lane;
    s->recurrent.narrow_discovery=narrow;s->recurrent.incomplete_discovery=incomplete;
    s->ticks_until_feed=feed;s->ticks_until_gap=gap;s->ticks_until_intent=intent;
    *out=(R2CISchedulerReport){.status=R2_CI_SCHED_YIELDED,.metrics_lane=R2_CI_RECURRENT_CONCEPT};
    return out->status;
}
#endif
