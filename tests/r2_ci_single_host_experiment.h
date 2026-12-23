#ifndef R2_CI_SINGLE_HOST_EXPERIMENT_H
#define R2_CI_SINGLE_HOST_EXPERIMENT_H
#if !defined(R2_TEST_SINGLE_LAYOUT) || !defined(R2_ENABLE_COGNITIVE_INTEGRATION)
#error "The single-file host is an explicit offline cognitive fixture build"
#endif
#include "r2_ci_single_file_scheduler_experiment.h"
#include "r2_ci_single_file_foreground_experiment.h"
#include "r2_ci_prepared_native_open.h"
#include "r2_ci_host_delivery_fence.h"

/* Existing-only placement. The assembly report supplies the independently
 * sealed identities, never the database whose binding is being checked.
 * The native host owns its original directory lease and persistent worker. */
typedef struct {
    sqlite3 *db;
    R2CIStoreLocks locks;
    R2CISingleFileExpected expected;
    R2CISingleScheduler scheduler;
    R2CISingleSelection selected;
    R2SQLiteProfile profile;
    int reasoning,attempted,formation_first,maintenance_due;
    R2CIHostDeliveryFence delivery_fence;
    unsigned source_left;
    int source_burst_interrupted;
    unsigned extended_slices_left;
    uint64_t last_attempt,steps,progress,blocked,yielded,optional,model_attempts;
    uint64_t work_ms,foreground_reads,foreground_offers,recent_visits,recent_offers;
    uint64_t slices,fast_slices,foreground_skips;
    R2CILaneMetrics dispatch;
} R2SingleHostExperiment;
static R2SingleHostExperiment single_host;
static pthread_mutex_t single_host_lock=PTHREAD_MUTEX_INITIALIZER;

static int r2_single_host_expectation(const char *path,R2CISingleFileExpected *out)
{
    unsigned char bytes[232],extra;
    struct stat a,b;
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
    if(fd<0) return -1;
    size_t used=0;
    int ok=!fstat(fd,&a) && S_ISREG(a.st_mode) && a.st_nlink==1 && a.st_size==(off_t)sizeof(bytes);
    while(ok && used<sizeof(bytes)) {
        ssize_t n=read(fd,bytes+used,sizeof(bytes)-used);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) {ok=0;break;}
        used+=(size_t)n;
    }
    ssize_t n=-1;
    if(ok) {do {n=read(fd,&extra,1);} while(n<0 && errno==EINTR);}
    ok=ok && n==0 && !fstat(fd,&b) && r2_ci_store_same_file(&a,&b) &&
        a.st_size==b.st_size && a.st_mtim.tv_sec==b.st_mtim.tv_sec &&
        a.st_mtim.tv_nsec==b.st_mtim.tv_nsec && !memcmp(bytes,"R2SINGL1",8);
    if(close(fd)) ok=0;
    if(!ok) return -1;
    R2CISingleFileExpected e={0};
    memcpy(e.source_manifest,bytes+8,32);memcpy(e.catalog,bytes+40,32);
    memcpy(e.source_schema,bytes+72,96);
    memcpy(e.lineage.workspace.bytes,bytes+168,16);
    memcpy(e.lineage.queue.bytes,bytes+184,16);
    memcpy(e.lineage.target.bytes,bytes+200,16);
    memcpy(e.lineage.journal.bytes,bytes+216,16);
    *out=e;return 0;
}

static int r2_single_host_ready_locked(void)
{return single_host.db && single_host.scheduler.db==single_host.db && atomic_load(&cognitive_context_ready);}

static int r2_layout_host_context(const R2EvidenceGeneration *generation,
    const int64_t *ids,size_t count,const R2CITurnCueReceipt *cues,R2CITurnConceptContext *out)
{
    if(!out) return -1;
    *out=(R2CITurnConceptContext){0};
    pthread_mutex_lock(&single_host_lock);
    int rc=-1;
    if(!shutting_down && r2_single_host_ready_locked()) {
        single_host.foreground_reads++;
        rc=r2_ci_single_file_turn_context(single_host.db,&single_host.expected,generation,
            ids,count,cues,r2_ci_owner_reader,NULL,out);
    }
    pthread_mutex_unlock(&single_host_lock);return rc;
}

static int r2_layout_host_admit_formation(const R2EvidenceGeneration *generation,
    int64_t prior,int64_t turn,int64_t *offer)
{
    if(!offer) return -1;
    *offer=0;
    pthread_mutex_lock(&single_host_lock);
    int rc=-1;
    if(!shutting_down && r2_single_host_ready_locked() && single_host.reasoning) {
        rc=r2_ci_single_file_formation_add(single_host.db,&single_host.expected,generation,prior,turn,offer);
        if(!rc) single_host.foreground_offers++;
    }
    pthread_mutex_unlock(&single_host_lock);return rc;
}

static int r2_single_host_close_locked(R2SingleHostExperiment *h)
{
    if(h->db && (!sqlite3_get_autocommit(h->db) || sqlite3_next_stmt(h->db,NULL) ||
        sqlite3_close(h->db)!=SQLITE_OK)) return -1;
    r2_ci_store_locks_release(&h->locks);*h=(R2SingleHostExperiment){0};return 0;
}

static void r2_layout_host_open(void)
{
    const char *opt=getenv("R2_TEST_SINGLE_LAYOUT");
    char *cwd=getcwd(NULL,0);
    int private_root=opt && !strcmp(opt,"1") && cwd && !strcmp(cwd,R2_WORKSPACE);
    free(cwd);
    if(!private_root) goto refused;
    const char *const path=R2_WORKSPACE "/cognitive-single/roles.db";
    const char *const paths[]={path};
    R2CIStorePath checked[1],current[1];
    R2CICoordinator native={0},again={0};
    R2EvidenceGeneration owner={0};
    pthread_mutex_lock(&single_host_lock);
    R2SingleHostExperiment *h=&single_host;
    if(h->db || h->locks.count) {pthread_mutex_unlock(&single_host_lock);goto refused;}
    if(r2_ci_store_paths_check_count(paths,checked,1) || !checked[0].present[0] ||
       r2_ci_native_paths_exclude(core_storage_lock,checked,1) ||
       r2_ci_store_locks_acquire_count(paths,checked,1,core_storage_lock,&h->locks) ||
       r2_ci_store_paths_check_count(paths,current,1) ||
       !r2_ci_store_paths_same_main(checked,current,0) ||
       r2_single_host_expectation(R2_WORKSPACE "/cognitive-single/expectation.bin",&h->expected) ||
       r2_ci_native_set_read(core_storage_lock,&native)!=1 ||
       !r2_ci_coordinator_same(&native,&h->expected.lineage) ||
       r2_ci_scheduler_lock_identity(core_storage_lock,&owner)) goto fail;
    if(sqlite3_open_v2(path,&h->db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_FULLMUTEX|SQLITE_OPEN_NOFOLLOW,NULL)!=SQLITE_OK ||
       sqlite3_busy_timeout(h->db,2000)!=SQLITE_OK ||
       sqlite3_exec(h->db,"PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;PRAGMA synchronous=FULL;",NULL,NULL,NULL)!=SQLITE_OK ||
       !r2_ci_prepared_open_check(h->db) ||
       r2_ci_store_paths_check_count(paths,current,1) ||
       !r2_ci_store_paths_same_main(checked,current,0) ||
       r2_ci_native_set_read(core_storage_lock,&again)!=1 || !r2_ci_coordinator_same(&again,&native) ||
       r2_ci_single_file_scheduler_init(&h->scheduler,h->db,&h->expected,&owner)) goto fail;
    const char *reasoning=getenv("R2_COGNITIVE_REASONING");
    h->reasoning=reasoning && !strcmp(reasoning,"1");h->formation_first=1;
    h->scheduler.host_recent=1;
    R2EvidenceBounds initial={0};int64_t scan=0;
    if(!r2_cognitive_scheduler_yield(NULL) && !r2_cognitive_scheduler_bounds(NULL,&initial)) {
        R2CIFeedResult feed=r2_ci_single_file_host_feed(&h->scheduler,&initial,&scan);
        if(feed==R2_CI_FEED_ATTACH || feed==R2_CI_FEED_IDLE) h->scheduler.recent_due=1;
    }
    if(r2_sqlite_profile_requested()) r2_sqlite_profile_begin(&h->profile,h->db,1);
    cognitive_context_target=native.target;cognitive_context_journal=native.journal;cognitive_context_queue=native.queue;
    atomic_store(&cognitive_formation_ready,h->reasoning);atomic_store(&cognitive_context_ready,1);
    pthread_mutex_unlock(&single_host_lock);
    fprintf(stderr,"[R2 Cognitive] Recurrent storage coordinator attached (single-file offline fixture).\n");
    return;
fail:
    if(r2_single_host_close_locked(h)) fprintf(stderr,"[R2 Cognitive] Single fixture close failed; owner retained.\n");
    pthread_mutex_unlock(&single_host_lock);
refused:
    fprintf(stderr,"[R2 Cognitive] Derived store preparation failed (single-file fixture).\n");
}

static int r2_single_host_due(const R2SingleHostExperiment *h,uint64_t now)
{
    const uint64_t interval=(uint64_t)R2_CI_MODEL_ATTEMPT_INTERVAL*1000U;
    return h->reasoning && (!h->attempted || (now>=h->last_attempt && now-h->last_attempt>=interval));
}

static int r2_single_host_formation_tick_impl(R2SingleHostExperiment *h,uint64_t now)
{
    R2CIOptionalCount *metric=&h->scheduler.observation.optional[R2_CI_OPTIONAL_FORMATION];
    if(!r2_single_host_due(h,now) || r2_cognitive_scheduler_yield(NULL)) return 0;
    R2CIFormationInput in={0};
    pthread_mutex_lock(&single_host_lock);
    int64_t after=h->scheduler.formation_after,through=h->scheduler.formation_through;
    R2CIFormationNext n=r2_ci_single_file_formation_next_probed(&h->scheduler,r2_ci_owner_reader,NULL,
        r2_cognitive_scheduler_yield,NULL,r2_cognitive_formation_context_probe,NULL,&in);
    pthread_mutex_unlock(&single_host_lock);
    if(n==R2_CI_FORM_NEXT_CONTEXT_DEFERRED) {metric->context_deferrals++;return 1;}
    if(n!=R2_CI_FORM_NEXT_INPUT) {
        if(n==R2_CI_FORM_NEXT_PROGRESS) metric->preparation_progress++;
        return n==R2_CI_FORM_NEXT_PROGRESS || n==R2_CI_FORM_NEXT_YIELDED;
    }
    char *data=r2_ci_formation_json(&in);int predict=512;
    if(!data) return 1;
    if(r2_fit_complete_input(strlen(R2_CI_FORMATION_SYSTEM)+strlen(data),
        r2_ollama_context_tokens(),&predict)) {
        if(errno==E2BIG) metric->context_deferrals++;
        free(data);return 1;
    }
    if(r2_cognitive_scheduler_yield(NULL)) {
        pthread_mutex_lock(&single_host_lock);
        h->scheduler.formation_after=after;h->scheduler.formation_through=through;
        pthread_mutex_unlock(&single_host_lock);free(data);return 1;
    }
    h->attempted=1;h->last_attempt=now;h->model_attempts++;metric->model_attempts++;
    char *answer=r2_model_generate(R2_CI_FORMATION_SYSTEM,data,predict);free(data);
    struct json_object *root=answer?r2_parse_complete_json_object(answer,strlen(answer),NULL,NULL):NULL;
    R2CIFormationDecision decision={0};R2CIFormationResult result={0};
    if(root && !shutting_down && !r2_ci_formation_parse(&in,root,&decision)) {
        pthread_mutex_lock(&single_host_lock);
        if(!r2_cognitive_scheduler_yield(NULL)) {
            int rc=r2_ci_single_file_formation_accept(h->db,&h->expected,&in,&decision,r2_ci_owner_reader,NULL,&result);
            if(!rc) {metric->accepted++;fprintf(stderr,"[R2 Cognitive] Formation opportunity %" PRId64 " decided (provisional candidate %" PRId64 ").\n",
                in.offer.id,result.candidate);}
        }
        pthread_mutex_unlock(&single_host_lock);
    }
    if(root) json_object_put(root);
    free(answer);return 1;
}

static int r2_single_host_reasoning_tick_impl(R2SingleHostExperiment *h,uint64_t now)
{
    R2CIOptionalCount *metric=&h->scheduler.observation.optional[R2_CI_OPTIONAL_REASONING];
    if(!h->reasoning || r2_cognitive_scheduler_yield(NULL)) return 0;
    pthread_mutex_lock(&single_host_lock);
    R2CISingleSelection *v=&h->selected;
    if(!v->selection.thread || v->selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        pthread_mutex_unlock(&single_host_lock);return 0;
    }
    if(v->selection.result!=R2_CI_CONCEPT_REFRESH_COMPLETE) goto idle_release;
    R2CIConceptContinuation continuation={0};
    if(r2_ci_single_file_reasoning_preflight(h->db,&h->expected,v->selection.thread,
        v->selection.version,&continuation)!=1) goto idle_release;
    if(r2_cognitive_scheduler_yield(NULL)) {pthread_mutex_unlock(&single_host_lock);return 0;}
    const R2CIExtendedProgress *ext=&v->selection.extended.progress;
    if(ext->session.start && !ext->gaps && ext->done==ext->session.total) {
        R2CIExtendedOffer offer={0};int offered=r2_ci_single_file_selection_offer(v,&offer);
        if(!offered) {
            int advanced=0;unsigned char manifest[32];
            R2CIExtendedAuditResult audit=r2_ci_single_file_audit_step(h->db,&h->expected,
                v->selection.thread,v->selection.version,&advanced);
            if(!advanced && audit==R2_CI_EXT_AUDIT_COMPLETE)
                advanced=r2_ci_single_file_stage_build(h->db,&h->expected,v->selection.thread,
                    v->selection.version,manifest)==1;
            if(advanced) {
                metric->preparation_progress++;
                if(r2_ci_concept_preparation_rotate(&v->selection)) goto release;
                pthread_mutex_unlock(&single_host_lock);return 1;
            }
        }
    }
    if(continuation.thread.stage>0 && continuation.thread.state!=R2_CI_THREAD_SUSPENDED &&
        !continuation.checkpoint_changed && !continuation.review_changed) goto idle_release;
    if(!r2_single_host_due(h,now) || r2_cognitive_scheduler_yield(NULL)) {
        pthread_mutex_unlock(&single_host_lock);return 0;
    }
    R2CIReasoningInput in={0};
    int n=r2_ci_single_file_reasoning_input(v,r2_ci_owner_reader,NULL,r2_cognitive_scheduler_yield,NULL,&in);
    if(n!=1) {
        r2_ci_reasoning_input_release(&in);
        if(n==R2_CI_REASON_YIELDED) {pthread_mutex_unlock(&single_host_lock);return 1;}
        if(n==R2_CI_REASON_GAP_COMMITTED) metric->preparation_progress++;
        goto release;
    }
    pthread_mutex_unlock(&single_host_lock);
    int predict=512;
    if(r2_cognitive_scheduler_yield(NULL)) {r2_ci_reasoning_input_release(&in);return 1;}
    if(!in.json || r2_fit_complete_input(strlen(R2_CI_REASONING_SYSTEM)+(in.json?strlen(in.json):0),
        r2_ollama_context_tokens(),&predict)) {
        r2_ci_reasoning_input_release(&in);pthread_mutex_lock(&single_host_lock);goto release;
    }
    h->attempted=1;h->last_attempt=now;h->model_attempts++;metric->model_attempts++;
    char *answer=r2_model_generate(R2_CI_REASONING_SYSTEM,in.json,predict);
    struct json_object *root=answer?r2_parse_complete_json_object(answer,strlen(answer),NULL,NULL):NULL;
    pthread_mutex_lock(&single_host_lock);
    if(root && !shutting_down && !r2_cognitive_scheduler_yield(NULL)) {
        R2CIThread saved={0};
        R2CIConceptResult rc=r2_ci_single_file_reasoning_parse_save_mode(v,&in,root,r2_ci_owner_reader,NULL,
            r2_cognitive_scheduler_yield,NULL,&saved);
        if(rc==R2_CI_CONCEPT_OK) {
            metric->accepted++;
            if(r2_cognitive_extended_review_continues(&in,&saved)) h->extended_slices_left=R2_CI_TICK_MAX;
            fprintf(stderr,"[R2 Cognitive] Concept thread %" PRId64 " checkpoint %" PRId64 " committed.\n",
                saved.id,saved.version);
        }
    }
    if(root) json_object_put(root);
    free(answer);r2_ci_reasoning_input_release(&in);
release:
    *v=(R2CISingleSelection){0};pthread_mutex_unlock(&single_host_lock);return 1;
idle_release:
    *v=(R2CISingleSelection){0};pthread_mutex_unlock(&single_host_lock);return 0;
}

static int r2_single_host_formation_tick(R2SingleHostExperiment *h,uint64_t now)
{
    int used=r2_single_host_formation_tick_impl(h,now);
    return r2_ci_optional_observe(&h->scheduler.observation.optional[R2_CI_OPTIONAL_FORMATION],used);
}
static int r2_single_host_reasoning_tick(R2SingleHostExperiment *h,uint64_t now)
{
    int used=r2_single_host_reasoning_tick_impl(h,now);
    return r2_ci_optional_observe(&h->scheduler.observation.optional[R2_CI_OPTIONAL_REASONING],used);
}

static int r2_single_host_backlog_locked(const R2SingleHostExperiment *h)
{
    int64_t pending=0;
    return h->scheduler.recurrent.turn_scan ||
        (h->scheduler.recent.id && h->scheduler.recent.after<h->scheduler.recent.through) ||
        (!r2_ci_scalar(h->db,"SELECT EXISTS(SELECT 1 FROM main.ci_job WHERE state=1);",&pending) && pending==1);
}

/* Preserve the detached scheduler's lane order. Formation input is owned
 * by the optional model interval rather than discarded by a maintenance
 * visit. Concept selection is bounded to a single actual discovered cue.
 * Recent work uses the original supplemental window and bounded paired
 * maintenance; measured cadence parity remains an acceptance test. */
static void r2_single_host_cancel_burst_locked(R2SingleHostExperiment *h)
{
    h->source_left=0;
    h->scheduler.host_burst_due=0;
    h->source_burst_interrupted=0;
}

static unsigned r2_layout_host_tick(uint64_t now)
{
    R2SingleHostExperiment *h=&single_host;
    if(!atomic_load(&cognitive_context_ready)) {
        h->source_burst_interrupted=1;return R2_CI_IDLE_PAUSE_MS;
    }
    if(r2_cognitive_scheduler_yield(NULL)) {
        h->source_burst_interrupted=1;h->foreground_skips++;return R2_CI_IDLE_PAUSE_MS;
    }
    uint64_t started=r2_log_elapsed_ms();
    if(h->extended_slices_left) h->extended_slices_left--;
    const R2CIOptionalCount *reasoning=&h->scheduler.observation.optional[R2_CI_OPTIONAL_REASONING];
    const uint64_t before_preparation=reasoning->preparation_progress;
    if(!h->maintenance_due) {
        int first=h->formation_first;
        int used=first?r2_single_host_formation_tick(h,now):r2_single_host_reasoning_tick(h,now);
        if(!used) {
            first=!first;
            used=first?r2_single_host_formation_tick(h,now):r2_single_host_reasoning_tick(h,now);
        }
        /* Rotate after the lane that actually consumed the opportunity,
         * including a successful fallback, as in the original scheduler. */
        if(used) {h->maintenance_due=1;h->optional++;h->formation_first=!first;}
    }
    if(r2_cognitive_scheduler_yield(NULL)) {
        h->source_burst_interrupted=1;
        h->foreground_skips++;
        const uint64_t finished=r2_log_elapsed_ms();
        if(finished>=started) h->work_ms+=finished-started;
        return R2_CI_IDLE_PAUSE_MS;
    }
    time_t wall=time(NULL);uint64_t slice=r2_log_elapsed_ms();
    int advanced=0,interrupted=0,backlog=0,source_pending=0;
    for(unsigned unit=0;wall!=(time_t)-1 && unit<R2_CI_TICK_MAX;unit++) {
        R2CISingleSchedulerReport report={0};
        pthread_mutex_lock(&single_host_lock);
        if(!r2_single_host_ready_locked() || r2_cognitive_scheduler_yield(NULL)) {
            r2_single_host_cancel_burst_locked(h);
            pthread_mutex_unlock(&single_host_lock);interrupted=1;break;
        }
        R2CISingleScheduler *s=&h->scheduler;
        if(h->source_burst_interrupted || !s->recent.id || s->recent.after!=s->recent.through ||
            s->recurrent.recent_queue_work || !r2_ci_concept_source_pending(&h->selected.selection))
            r2_single_host_cancel_burst_locked(h);
        s->next=r2_ci_single_file_host_next(s->next,h->reasoning,h->selected.selection.thread!=0);
        s->recurrent.pair_maintenance=r2_single_host_backlog_locked(h);
        int rc=r2_ci_single_file_scheduler_step_select(s,&h->selected,h->reasoning,
            r2_ci_owner_reader,r2_cognitive_turn_discovery,r2_cognitive_scheduler_bounds,NULL,
            (int64_t)wall,1,r2_cognitive_scheduler_yield,NULL,&report);
        if(report.lane==R2_CI_SINGLE_LANE_EXTENDED && report.receipt && report.status!=R2_CI_RECURRENT_YIELDED)
            h->extended_slices_left=!rc && report.status==R2_CI_RECURRENT_PROGRESS?R2_CI_TICK_MAX:0;
        if(report.selection_thread && report.selection_result==R2_CI_CONCEPT_REFRESH_ERROR)
            fprintf(stderr,"[R2 Cognitive] Single concept selection failed for thread %" PRId64 ".\n",
                report.selection_thread);
        backlog=r2_single_host_backlog_locked(h);
        source_pending=r2_ci_concept_source_pending(&h->selected.selection);
        /* Only ordinary progress can open a new bounded run. A
         * projection, yield or other intervening lane ends the burst. */
        if(report.recent_offered) h->delivery_fence=(R2CIHostDeliveryFence){0};
        const int ordinary=!rc && report.lane>=R2_CI_SINGLE_LANE_MAINTENANCE &&
            report.lane<=R2_CI_SINGLE_LANE_CUES &&
            (report.status==R2_CI_RECURRENT_IDLE || report.status==R2_CI_RECURRENT_PROGRESS);
        const int progress=!rc && report.lane==R2_CI_SINGLE_LANE_CONCEPT_SOURCE &&
            report.status==R2_CI_RECURRENT_PROGRESS;
        const int debt=!s->recent.id || s->recent.after!=s->recent.through ||
            s->recurrent.recent_queue_work || r2_cognitive_scheduler_yield(NULL);
        const int clear=ordinary && source_pending && !debt &&
            r2_ci_host_delivery_clear(h->db,&h->delivery_fence,
                s->recent.after,s->recent.through,s->recurrent.recent_queue_work);
        r2_ci_host_continue_source_credit(&h->source_left,&s->host_burst_due,
            source_pending,progress,clear,debt);
        h->recent_visits+=report.recent_visited;h->recent_offers+=report.recent_offered;
        int extended=0;
        for(unsigned i=0;i<R2_CI_EXTENDED_FLIGHTS;i++) if(s->flights[i].freshness.receipt) extended=1;
        pthread_mutex_unlock(&single_host_lock);h->steps++;
        unsigned lane=report.lane>=R2_CI_SINGLE_LANE_MAINTENANCE && report.lane<=R2_CI_SINGLE_LANE_CONCEPT_SOURCE?
            (unsigned)report.lane:0;
        r2_ci_lane_metrics_record(&h->dispatch,lane,!rc && report.status==R2_CI_RECURRENT_PROGRESS,
            rc || report.status==R2_CI_RECURRENT_BLOCKED,!rc && report.status==R2_CI_RECURRENT_YIELDED);
        if(!rc && report.status==R2_CI_RECURRENT_YIELDED) {h->yielded++;interrupted=1;break;}
        h->maintenance_due=0;
        if(rc || report.status==R2_CI_RECURRENT_BLOCKED) {h->blocked++;interrupted=1;break;}
        if(report.status==R2_CI_RECURRENT_PROGRESS) h->progress++;
        if(report.lane) advanced=1;
        uint64_t elapsed=r2_log_elapsed_ms();
        if(elapsed<slice || elapsed-slice>=R2_CI_TURN_SLICE_MS ||
            (!backlog && !extended && !h->extended_slices_left && !source_pending)) break;
    }
    uint64_t ended=r2_log_elapsed_ms();
    h->slices++;
    if(ended<started) return R2_CI_IDLE_PAUSE_MS;
    h->work_ms+=ended-started;
    const unsigned pause=r2_ci_scheduler_pause_ms(ended-started,
        backlog || source_pending || h->extended_slices_left ||
        reasoning->preparation_progress!=before_preparation,advanced,
        interrupted || r2_cognitive_scheduler_yield(NULL));
    h->fast_slices+=pause<R2_CI_IDLE_PAUSE_MS;
    return pause;
}

static void r2_layout_host_close(void)
{
    pthread_mutex_lock(&single_host_lock);R2SingleHostExperiment *h=&single_host;
    atomic_store(&cognitive_formation_ready,0);atomic_store(&cognitive_context_ready,0);
    if(h->db) {
        r2_sqlite_profile_emit(&h->profile,"derived-single");
        fprintf(stderr,"[R2 Single Scheduler] units=%" PRIu64 " progress=%" PRIu64 " blocked=%" PRIu64
            " yielded=%" PRIu64 " optional=%" PRIu64 " model_attempts=%" PRIu64 " work_ms=%" PRIu64
            " foreground_reads=%" PRIu64 " foreground_offers=%" PRIu64 " recent=%" PRIu64 " recent_offers=%" PRIu64
            " slices=%" PRIu64 " fast_slices=%" PRIu64 " foreground_skips=%" PRIu64 "\n",h->steps,h->progress,h->blocked,
            h->yielded,h->optional,h->model_attempts,h->work_ms,h->foreground_reads,h->foreground_offers,h->recent_visits,h->recent_offers,
            h->slices,h->fast_slices,h->foreground_skips);
        r2_ci_lane_metrics_emit(&h->dispatch,"one-file",R2_CI_SINGLE_LANE_CONCEPT_SOURCE);
        r2_ci_scheduler_aux_emit(&h->scheduler.observation,"one-file");
    }
    if(r2_single_host_close_locked(h)) fprintf(stderr,"[R2 Cognitive] Single fixture close failed; owner retained.\n");
    pthread_mutex_unlock(&single_host_lock);
}
#endif
