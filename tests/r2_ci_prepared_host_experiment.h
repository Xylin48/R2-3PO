#ifndef R2_CI_PREPARED_HOST_EXPERIMENT_H
#define R2_CI_PREPARED_HOST_EXPERIMENT_H
#if !defined(R2_TEST_PREPARED_LAYOUT) || !defined(R2_ENABLE_COGNITIVE_INTEGRATION)
#error "The prepared host experiment is an explicit offline cognitive fixture build"
#endif
#include "r2_ci_prepared_scheduler.h"
#include "r2_ci_prepared_turn_context.h"
#include "r2_ci_host_delivery_fence.h"

/* Included only by the original host's offline fixture build, after its
 * native readers, model gate, priority callback and context budget functions.
 * No production path selection, migration, enrollment or new worker.
 * The persistent scheduler holds all directory locks. Foreground callbacks
 * serialize only an individual owner operation; no model call runs while
 * this mutex or any derived SQLite transaction is held. */
typedef struct {
    R2CIPreparedGroup group;
    struct timespec deadline;
    int waiting,acknowledged;
} R2PreparedForegroundProjection;

typedef struct {
    R2CIPreparedConnections placement;
    R2PreparedForegroundProjection foreground_projection;
    R2CIPreparedScheduler scheduler;
    R2SQLiteProfile profiles[4];
    int reasoning,attempted,formation_first,maintenance_due;
    int recovery_pause; /* one scheduler slice, not a durable recovery state */
    R2CIHostDeliveryFence delivery_fence;
    unsigned source_left;
    int source_burst_interrupted; /* worker-owned cancellation before next locked visit */
    unsigned extended_slices_left;
    uint64_t last_attempt,steps,progress,blocked,yielded,optional,model_attempts;
    uint64_t work_ms,foreground_reads,foreground_offers,recent_visits,recent_offers;
    uint64_t slices,fast_slices,foreground_skips;
    R2CILaneMetrics dispatch;
} R2PreparedHostExperiment;
static R2PreparedHostExperiment prepared_host;
static pthread_mutex_t prepared_host_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t prepared_projection_changed=PTHREAD_COND_INITIALIZER;

static int r2_prepared_host_deadline(struct timespec *deadline,unsigned ms)
{
    if(clock_gettime(CLOCK_MONOTONIC,deadline)) return -1;
    deadline->tv_sec+=ms/1000;
    deadline->tv_nsec+=(long)(ms%1000)*1000000L;
    if(deadline->tv_nsec>=1000000000L) {
        deadline->tv_sec++;deadline->tv_nsec-=1000000000L;
    }
    return 0;
}

static int r2_prepared_host_before(const struct timespec *deadline)
{
    struct timespec now;
    return !clock_gettime(CLOCK_MONOTONIC,&now) &&
        (now.tv_sec<deadline->tv_sec ||
            (now.tv_sec==deadline->tv_sec && now.tv_nsec<deadline->tv_nsec));
}

/* Foreground may wait for the one authenticated tail group already
 * committed by the scheduler. The condition releases the host lock;
 * neither foreground snapshots nor native evidence survive the wait. */
static int r2_prepared_host_await_projection_locked(R2PreparedHostExperiment *h)
{
    R2PreparedForegroundProjection *request=&h->foreground_projection;
    const R2CIPreparedCutProof *proof=&h->placement.cut_proof;
    if(request->waiting || !proof->valid || !proof->phase ||
        proof->pending.first<=0 || proof->pending.last!=proof->head) return 0;
    struct timespec deadline;
    if(r2_prepared_host_deadline(&deadline,R2_CI_TURN_SLICE_MS)) return 0;
    *request=(R2PreparedForegroundProjection){.group=proof->pending,.deadline=deadline,.waiting=1};
    pthread_cond_broadcast(&prepared_projection_changed);
    while(request->waiting && !shutting_down) {
        if(pthread_cond_clockwait(&prepared_projection_changed,&prepared_host_lock,CLOCK_MONOTONIC,&deadline)) break;
    }
    const int acknowledged=request->acknowledged && !shutting_down;
    *request=(R2PreparedForegroundProjection){0};
    return acknowledged;
}

static int r2_prepared_host_ready_locked(void)
{
    return prepared_host.placement.opened && prepared_host.scheduler.core.ready &&
        atomic_load(&cognitive_context_ready) &&
        r2_ci_prepared_aux_connections(&prepared_host.placement);
}

static int r2_layout_host_context(const R2EvidenceGeneration *generation,
    const int64_t *ids,size_t count,const R2CITurnCueReceipt *cues,R2CITurnConceptContext *out)
{
    if(!out) return -1;
    *out=(R2CITurnConceptContext){0};
    pthread_mutex_lock(&prepared_host_lock);
    int rc=-1;
    if(!shutting_down && r2_prepared_host_ready_locked()) {
        prepared_host.foreground_reads++;
        rc=r2_ci_prepared_turn_context_mode(&prepared_host.placement,generation,ids,count,cues,
            r2_ci_owner_reader,NULL,out,1);
        if(rc==R2_CI_PREPARED_READ_PENDING) {
            rc=-1;
            if(r2_prepared_host_await_projection_locked(&prepared_host) && r2_prepared_host_ready_locked())
                rc=r2_ci_prepared_turn_context(&prepared_host.placement,generation,ids,count,cues,
                    r2_ci_owner_reader,NULL,out);
        }
    }
    pthread_mutex_unlock(&prepared_host_lock);
    return rc;
}

static int r2_layout_host_admit_formation(const R2EvidenceGeneration *generation,
    int64_t prior,int64_t turn,int64_t *offer)
{
    if(!offer) return -1;
    *offer=0;
    pthread_mutex_lock(&prepared_host_lock);
    int rc=-1;
    if(!shutting_down && r2_prepared_host_ready_locked() && prepared_host.reasoning) {
        /* The same independent queue owner and original identity-bound
         * offer transaction as the legacy foreground. No projection write. */
        rc=r2_ci_prepared_formation_offer_add(&prepared_host.placement,
            &cognitive_context_queue,&cognitive_context_target,generation,prior,turn,offer);
        if(!rc) prepared_host.foreground_offers++;
    }
    pthread_mutex_unlock(&prepared_host_lock);
    return rc;
}

static void r2_layout_host_open(void)
{
    const char *opt=getenv("R2_TEST_PREPARED_LAYOUT");
    char *cwd=getcwd(NULL,0);
    int private_root=opt && !strcmp(opt,"1") && cwd && !strcmp(cwd,R2_WORKSPACE);
    free(cwd);
    if(!private_root) {
        fprintf(stderr,"[R2 Cognitive] Derived store preparation failed (prepared fixture requires explicit private root).\n");
        return;
    }
    /* All paths are compiled beneath the private fixture workspace, not
       read from host layout variables. The existing-only opener verifies
       the independent manifest and already published native witness. */
    const char *const paths[4]={
        R2_WORKSPACE "/cognitive-workspace.db",R2_WORKSPACE "/cognitive-queue.db",
        R2_WORKSPACE "/cognitive-prepared/episodic.db",R2_WORKSPACE "/cognitive-prepared/knowledge.db"
    };
    const size_t quota[R2_CI_WORKSPACE_CLASSES]={16,16,8,8,8};
    R2CIPreparedAuxBinding aux={0};
    pthread_mutex_lock(&prepared_host_lock);
    R2PreparedHostExperiment *h=&prepared_host;
    if(h->placement.opened || h->placement.locks.count ||
        r2_ci_prepared_connections_open_semantic_native(&h->placement,paths,core_storage_lock,
            R2_WORKSPACE "/cognitive-prepared/split-projection.json",quota,&aux) ||
        r2_ci_prepared_scheduler_init_locked(&h->placement,quota,core_storage_lock,&h->scheduler)) {
        if(r2_ci_prepared_connections_close(&h->placement))
            fprintf(stderr,"[R2 Cognitive] Prepared fixture close failed; owner retained.\n");
        fprintf(stderr,"[R2 Cognitive] Derived store preparation failed (prepared fixture).\n");
        pthread_mutex_unlock(&prepared_host_lock);
        return;
    }
    const char *reasoning=getenv("R2_COGNITIVE_REASONING");
    h->reasoning=reasoning && !strcmp(reasoning,"1");
    /* Keep original read-only concept discovery available, but do not
       start semantic intent/selection work without the original opt-in. */
    h->scheduler.core.host_reasoning_disabled=!h->reasoning;
    h->formation_first=1;
    R2CIPreparedSourceReport initial={0};
    R2CIPreparedSourceLaneStatus feed=r2_ci_prepared_source_feed(&h->placement,&h->scheduler.core.recurrent.maintenance,
        &h->scheduler.core.source,r2_cognitive_scheduler_bounds,NULL,r2_cognitive_scheduler_yield,NULL,&initial);
    if(feed==R2_CI_PREPARED_SOURCE_LANE_PROGRESS) {
        h->scheduler.recent_due=1;h->scheduler.ticks_until_feed=30;
    }
    if(!r2_ci_prepared_aux_connections(&h->placement)) {
        fprintf(stderr,"[R2 Cognitive] Prepared startup retained unreleased owner state; scheduler unavailable.\n");
        pthread_mutex_unlock(&prepared_host_lock);
        return;
    }
    if(r2_sqlite_profile_requested()) {
        sqlite3 *dbs[]={h->placement.work,h->placement.queue,h->placement.episodic,h->placement.knowledge};
        for(size_t i=0;i<4;i++) r2_sqlite_profile_begin(&h->profiles[i],dbs[i],1);
    }
    const R2CICoordinator *owner=&h->scheduler.core.recurrent.maintenance;
    cognitive_context_target=owner->target;cognitive_context_journal=owner->journal;cognitive_context_queue=owner->queue;
    atomic_store(&cognitive_formation_ready,h->reasoning);
    atomic_store(&cognitive_context_ready,1);
    pthread_mutex_unlock(&prepared_host_lock);
    fprintf(stderr,"[R2 Cognitive] Recurrent storage coordinator attached (prepared four-role offline fixture).\n");
}

static int r2_prepared_host_model_due(const R2PreparedHostExperiment *h,uint64_t now)
{
    const uint64_t interval=(uint64_t)R2_CI_MODEL_ATTEMPT_INTERVAL*1000U;
    return h->reasoning && (!h->attempted || (now>=h->last_attempt && now-h->last_attempt>=interval));
}

/* Only the serialized scheduler worker changes optional cursors and model
 * cadence. Foreground may admit an offer or read a context during model
 * inference. Exact input/offer readback by the original prepared owners
 * rejects any stale return; neither operation treats text as an action. */
static int r2_prepared_host_formation_tick_impl(R2PreparedHostExperiment *h,uint64_t now)
{
    R2CIOptionalCount *metric=&h->scheduler.observation.optional[R2_CI_OPTIONAL_FORMATION];
    if(!r2_prepared_host_model_due(h,now) || r2_cognitive_scheduler_yield(NULL)) return 0;
    R2CIFormationInput in={0};R2CIPreparedFormationLaneReport report={0};
    pthread_mutex_lock(&prepared_host_lock);
    if(!r2_prepared_host_ready_locked()) {
        h->recovery_pause=1;
        pthread_mutex_unlock(&prepared_host_lock);return 0;
    }
    R2CIPreparedFormationCursor before=h->scheduler.formation;
    R2CIPreparedTickStatus n=r2_ci_prepared_scheduler_formation_input_probed(&h->placement,&h->scheduler,
        r2_ci_owner_reader,NULL,r2_cognitive_scheduler_yield,NULL,
        r2_cognitive_formation_context_probe,NULL,&in,&report);
    if(n==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED || !r2_ci_prepared_aux_connections(&h->placement))
        h->recovery_pause=1;
    pthread_mutex_unlock(&prepared_host_lock);
    if(h->recovery_pause) {
        fprintf(stderr,"[R2 Cognitive] Prepared formation recovery required.\n");
        return 0;
    }
    if(n==R2_CI_PREPARED_TICK_CONSUMED && report.visit==R2_CI_PREPARED_FORM_CONTEXT_DEFERRED) {
        metric->context_deferrals++;return 1;
    }
    if(n!=R2_CI_PREPARED_TICK_INPUT) {
        if(n==R2_CI_PREPARED_TICK_PROGRESS) metric->preparation_progress++;
        if(n==R2_CI_PREPARED_TICK_BLOCKED || n==R2_CI_PREPARED_TICK_ERROR ||
            n==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED)
            fprintf(stderr,"[R2 Cognitive] Prepared formation opportunity incomplete (%d).\n",(int)n);
        return n==R2_CI_PREPARED_TICK_PROGRESS || n==R2_CI_PREPARED_TICK_YIELDED;
    }
    char *data=r2_ci_formation_json(&in);
    int predict=512;
    if(!data) return 1;
    if(r2_fit_complete_input(strlen(R2_CI_FORMATION_SYSTEM)+strlen(data),
        r2_ollama_context_tokens(),&predict)) {
        if(errno==E2BIG) metric->context_deferrals++;
        free(data);return 1;
    }
    if(r2_cognitive_scheduler_yield(NULL)) {
        pthread_mutex_lock(&prepared_host_lock);
        h->scheduler.formation=before;
        pthread_mutex_unlock(&prepared_host_lock);
        free(data);return 1;
    }
    h->attempted=1;h->last_attempt=now;h->model_attempts++;metric->model_attempts++;
    char *answer=r2_model_generate(R2_CI_FORMATION_SYSTEM,data,predict);
    free(data);
    if(answer && !shutting_down && !r2_cognitive_scheduler_yield(NULL)) {
        struct json_object *root=r2_parse_complete_json_object(answer,strlen(answer),NULL,NULL);
        R2CIFormationDecision decision={0};R2CIFormationResult result={0};
        if(root && !r2_ci_formation_parse(&in,root,&decision)) {
            pthread_mutex_lock(&prepared_host_lock);
            R2CIPreparedFormationStatus rc=R2_CI_PREPARED_FORM_WAIT;
            if(r2_prepared_host_ready_locked() && !r2_cognitive_scheduler_yield(NULL))
                rc=r2_ci_prepared_scheduler_formation_accept(&h->placement,&h->scheduler,&in,&decision,
                    r2_ci_owner_reader,NULL,&result);
            if(rc==R2_CI_PREPARED_FORM_RECOVERY_REQUIRED || !r2_ci_prepared_aux_connections(&h->placement))
                h->recovery_pause=1;
            pthread_mutex_unlock(&prepared_host_lock);
            if(rc==R2_CI_PREPARED_FORM_ACKED) {
                metric->accepted++;
                fprintf(stderr,"[R2 Cognitive] Formation opportunity %" PRId64 " decided (provisional candidate %" PRId64 ").\n",
                    in.offer.id,result.candidate);
            } else fprintf(stderr,"[R2 Cognitive] Prepared formation return incomplete (result %d); opportunity retained.\n",(int)rc);
        } else fprintf(stderr,"[R2 Cognitive] No valid formation decision; opportunity retained.\n");
        if(root) json_object_put(root);
    }
    free(answer);return 1;
}

static int r2_prepared_host_reasoning_tick_impl(R2PreparedHostExperiment *h,uint64_t now)
{
    R2CIOptionalCount *metric=&h->scheduler.observation.optional[R2_CI_OPTIONAL_REASONING];
    if(!h->reasoning || r2_cognitive_scheduler_yield(NULL)) return 0;
    R2CIReasoningInput in={0};
    pthread_mutex_lock(&prepared_host_lock);
    if(!r2_prepared_host_ready_locked()) {
        h->recovery_pause=1;
        pthread_mutex_unlock(&prepared_host_lock);return 0;
    }
    R2CIPreparedTickStatus n=r2_ci_prepared_scheduler_reasoning_input_mode(&h->placement,&h->scheduler,
        r2_ci_owner_reader,NULL,r2_cognitive_scheduler_yield,NULL,1,r2_prepared_host_model_due(h,now),&in);
    if(n==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED || !r2_ci_prepared_aux_connections(&h->placement))
        h->recovery_pause=1;
    pthread_mutex_unlock(&prepared_host_lock);
    if(h->recovery_pause) {
        fprintf(stderr,"[R2 Cognitive] Prepared reasoning recovery required.\n");
        r2_ci_reasoning_input_release(&in);return 0;
    }
    if(n!=R2_CI_PREPARED_TICK_INPUT) {
        if(n==R2_CI_PREPARED_TICK_PROGRESS) metric->preparation_progress++;
        r2_ci_reasoning_input_release(&in);
        return n==R2_CI_PREPARED_TICK_PROGRESS || n==R2_CI_PREPARED_TICK_YIELDED ||
            n==R2_CI_PREPARED_TICK_CONSUMED;
    }
    if(r2_cognitive_scheduler_yield(NULL)) {r2_ci_reasoning_input_release(&in);return 1;}
    int predict=512;
    if(!in.json || r2_fit_complete_input(strlen(R2_CI_REASONING_SYSTEM)+(in.json?strlen(in.json):0),
        r2_ollama_context_tokens(),&predict)) {
        pthread_mutex_lock(&prepared_host_lock);
        r2_ci_recurrent_release_concept(&h->scheduler.core.recurrent);
        pthread_mutex_unlock(&prepared_host_lock);
        r2_ci_reasoning_input_release(&in);return 1;
    }
    h->attempted=1;h->last_attempt=now;h->model_attempts++;metric->model_attempts++;
    char *answer=r2_model_generate(R2_CI_REASONING_SYSTEM,in.json,predict);
    struct json_object *root=answer?r2_parse_complete_json_object(answer,strlen(answer),NULL,NULL):NULL;
    pthread_mutex_lock(&prepared_host_lock);
    if(root && !shutting_down && r2_prepared_host_ready_locked() && !r2_cognitive_scheduler_yield(NULL)) {
        R2CIThread saved={0};
        R2CIPreparedReasonSaveStatus rc=r2_ci_prepared_scheduler_reasoning_accept(&h->placement,&h->scheduler,
            &in,root,r2_ci_owner_reader,NULL,r2_cognitive_scheduler_yield,NULL,&saved);
        if(rc==R2_CI_PREPARED_REASON_SAVE_RECOVERY_REQUIRED || !r2_ci_prepared_aux_connections(&h->placement))
            h->recovery_pause=1;
        if(rc==R2_CI_PREPARED_REASON_SAVE_COMMITTED) {
            metric->accepted++;
            if(r2_cognitive_extended_review_continues(&in,&saved)) {
                h->extended_slices_left=R2_CI_TICK_MAX;
                h->scheduler.host_discovery_wait=1;
            }
            fprintf(stderr,"[R2 Cognitive] Concept thread %" PRId64 " checkpoint %" PRId64 " committed.\n",saved.id,saved.version);
        } else fprintf(stderr,"[R2 Cognitive] Prepared concept reasoning checkpoint not committed (result %d).\n",(int)rc);
    }
    if(!r2_ci_prepared_aux_connections(&h->placement)) h->recovery_pause=1;
    if(!h->recovery_pause)
        r2_ci_recurrent_release_concept(&h->scheduler.core.recurrent);
    pthread_mutex_unlock(&prepared_host_lock);
    if(root) json_object_put(root);
    free(answer);r2_ci_reasoning_input_release(&in);return 1;
}

static int r2_prepared_host_formation_tick(R2PreparedHostExperiment *h,uint64_t now)
{
    int used=r2_prepared_host_formation_tick_impl(h,now);
    return r2_ci_optional_observe(&h->scheduler.observation.optional[R2_CI_OPTIONAL_FORMATION],used);
}
static int r2_prepared_host_reasoning_tick(R2PreparedHostExperiment *h,uint64_t now)
{
    int used=r2_prepared_host_reasoning_tick_impl(h,now);
    return r2_ci_optional_observe(&h->scheduler.observation.optional[R2_CI_OPTIONAL_REASONING],used);
}

static int r2_prepared_host_backlog_locked(const R2PreparedHostExperiment *h)
{
    int64_t pending=0;
    const R2CIPreparedSourceState *s=&h->scheduler.core.source;
    return s->attached || (s->recent.id && s->recent.after<s->recent.through) ||
        (!r2_ci_scalar(h->placement.queue,"SELECT EXISTS(SELECT 1 FROM main.ci_job WHERE state=1);",&pending) && pending==1);
}

/* Keep the original native periodic worker and bounded idle-slice
 * policy. The prepared owner retains its own legal projection, feed,
 * recurrent and intent lane sequence. Physical parity must be measured,
 * not inferred from sharing these bounds. */
static unsigned r2_prepared_host_metrics_lane(const R2CIPreparedSchedulerReport *report)
{
    switch(report->lane) {
    case R2_CI_PREPARED_SCHED_RECURRENT:
        return report->recurrent.step.lane>=R2_CI_RECURRENT_MAINTENANCE &&
            report->recurrent.step.lane<=R2_CI_RECURRENT_CONCEPT_SOURCE?
            (unsigned)report->recurrent.step.lane:0;
    case R2_CI_PREPARED_SCHED_PROJECTION:return R2_CI_METRIC_PROJECTION;
    case R2_CI_PREPARED_SCHED_FEED:return R2_CI_METRIC_FEED;
    case R2_CI_PREPARED_SCHED_RECENT:return R2_CI_METRIC_RECENT;
    case R2_CI_PREPARED_SCHED_GAP:return R2_CI_METRIC_GAP;
    case R2_CI_PREPARED_SCHED_EXTENDED:return R2_CI_METRIC_EXTENDED;
    case R2_CI_PREPARED_SCHED_INTENT:
        return report->intent_lane>=1 && report->intent_lane<=6?
            R2_CI_METRIC_INTENT_FIRST+report->intent_lane-1:0;
    default:return 0;
    }
}

static void r2_prepared_host_cancel_source_burst_locked(R2PreparedHostExperiment *h)
{
    h->source_left=0;
    h->scheduler.host_burst_due=0;
    h->source_burst_interrupted=0;
}

/* Scheduler thread only. During its ordinary pause it may service a
 * foreground read dependency without dispatching discovery, native I/O
 * or inference. Publication and source ACK keep their separate commits.
 * An expired request, unrelated debt or ambiguous result fails closed. */
static void r2_prepared_host_finish_projection_locked(R2PreparedHostExperiment *h)
{
    R2PreparedForegroundProjection *request=&h->foreground_projection;
    R2CIPreparedConnections *p=&h->placement;
    uint64_t started=r2_log_elapsed_ms();
    if(!shutting_down && r2_prepared_host_ready_locked() &&
        r2_prepared_host_before(&request->deadline)) {
        const R2CIPreparedCutProof *proof=&p->cut_proof;
        if(proof->valid && proof->phase && proof->head==request->group.last &&
            r2_ci_prepared_group_equal(&proof->pending,&request->group)) {
            /* Do not inherit the ordinary two-second SQLite busy wait
             * while serving a foreground dependency. */
            sqlite3_busy_timeout(p->episodic,0);
            sqlite3_busy_timeout(p->knowledge,0);
            unsigned units=0,completed=0;
            int replay=proof->phase==2;
            if(!replay && r2_prepared_host_before(&request->deadline)) {
                R2CIPreparedGroup applied={0};
                R2CIPreparedDeliveryResult result=r2_ci_prepared_project_next_proof(
                    p->episodic,p->knowledge,&p->manifest,&p->cut_proof,&applied);
                ++units;
                replay=(result==R2_CI_PREPARED_DELIVERY_APPLIED || result==R2_CI_PREPARED_DELIVERY_REPLAY) &&
                    r2_ci_prepared_group_equal(&applied,&request->group);
                completed+=replay;
            }
            if(replay && !shutting_down && r2_prepared_host_before(&request->deadline)) {
                R2CIPreparedGroup ack={0};
                R2CIPreparedDeliveryResult result=r2_ci_prepared_ack_next_proof(
                    p->episodic,p->knowledge,&p->manifest,&p->cut_proof,&ack);
                ++units;
                request->acknowledged=result==R2_CI_PREPARED_DELIVERY_ACKED &&
                    r2_ci_prepared_group_equal(&ack,&request->group);
                completed+=request->acknowledged;
            }
            sqlite3_busy_timeout(p->episodic,2000);
            sqlite3_busy_timeout(p->knowledge,2000);
            h->steps+=units;h->progress+=completed;h->blocked+=units-completed;
            for(unsigned unit=0;unit<units;unit++)
                r2_ci_lane_metrics_record(&h->dispatch,R2_CI_METRIC_PROJECTION,unit<completed,unit>=completed,0);
        }
    }
    uint64_t ended=r2_log_elapsed_ms();
    if(ended>=started) h->work_ms+=ended-started;
    request->waiting=0;
    pthread_cond_broadcast(&prepared_projection_changed);
}

static void r2_layout_host_pause(unsigned ms)
{
    struct timespec deadline;
    if(r2_prepared_host_deadline(&deadline,ms)) {
        const struct timespec pause={.tv_sec=ms/1000,.tv_nsec=(long)(ms%1000)*1000000L};
        (void)nanosleep(&pause,NULL);
        return;
    }
    pthread_mutex_lock(&prepared_host_lock);
    while(!shutting_down && r2_prepared_host_before(&deadline)) {
        if(prepared_host.foreground_projection.waiting)
            r2_prepared_host_finish_projection_locked(&prepared_host);
        else if(pthread_cond_clockwait(&prepared_projection_changed,&prepared_host_lock,
            CLOCK_MONOTONIC,&deadline)) break;
    }
    pthread_mutex_unlock(&prepared_host_lock);
}

static unsigned r2_layout_host_tick(uint64_t now)
{
    R2PreparedHostExperiment *h=&prepared_host;
    if(!atomic_load(&cognitive_context_ready)) {
        h->source_burst_interrupted=1;return R2_CI_IDLE_PAUSE_MS;
    }
    if(r2_cognitive_scheduler_yield(NULL)) {
        h->source_burst_interrupted=1;h->foreground_skips++;return R2_CI_IDLE_PAUSE_MS;
    }
    pthread_mutex_lock(&prepared_host_lock);
    if(h->source_burst_interrupted) {
        h->scheduler.host_recent_maintenance_left=0;r2_prepared_host_cancel_source_burst_locked(h);
    }
    int ready=r2_prepared_host_ready_locked();
    if(!ready) {h->scheduler.host_recent_maintenance_left=0;r2_prepared_host_cancel_source_burst_locked(h);}
    pthread_mutex_unlock(&prepared_host_lock);
    if(!ready) return R2_CI_IDLE_PAUSE_MS;
    h->recovery_pause=0;
    uint64_t started=r2_log_elapsed_ms();
    if(h->extended_slices_left) h->extended_slices_left--;
    const R2CIOptionalCount *reasoning=&h->scheduler.observation.optional[R2_CI_OPTIONAL_REASONING];
    const uint64_t before_preparation=reasoning->preparation_progress;
    if(!h->maintenance_due) {
        int first=h->formation_first;
        int used=first?r2_prepared_host_formation_tick(h,now):r2_prepared_host_reasoning_tick(h,now);
        if(!used && !h->recovery_pause) {
            first=!first;
            used=first?r2_prepared_host_formation_tick(h,now):r2_prepared_host_reasoning_tick(h,now);
        }
        /* Rotate after the lane that actually consumed the opportunity,
         * including a successful fallback, as in the original scheduler. */
        if(used) {h->maintenance_due=1;h->optional++;h->formation_first=!first;}
    }
    if(h->recovery_pause) {
        /* The next clean slice must give recovery/maintenance its turn
         * before another optional attempt. Do not count this as a
         * recurrent blocked unit: no recurrent step ran. */
        h->maintenance_due=1;
        h->source_burst_interrupted=1;
        const uint64_t finished=r2_log_elapsed_ms();
        if(finished>=started) h->work_ms+=finished-started;
        return R2_CI_IDLE_PAUSE_MS;
    }
    if(r2_cognitive_scheduler_yield(NULL)) {
        h->source_burst_interrupted=1;
        h->foreground_skips++;
        const uint64_t finished=r2_log_elapsed_ms();
        if(finished>=started) h->work_ms+=finished-started;
        return R2_CI_IDLE_PAUSE_MS;
    }
    const time_t wall=time(NULL);
    uint64_t slice=r2_log_elapsed_ms();
    int advanced=0,interrupted=0,backlog=0,source_pending=0;
    for(unsigned unit=0;wall!=(time_t)-1 && unit<R2_CI_TICK_MAX;unit++) {
        R2CIPreparedSchedulerReport report={0};
        pthread_mutex_lock(&prepared_host_lock);
        if(!r2_prepared_host_ready_locked() || r2_cognitive_scheduler_yield(NULL)) {
            h->scheduler.host_recent_maintenance_left=0;r2_prepared_host_cancel_source_burst_locked(h);
            pthread_mutex_unlock(&prepared_host_lock);interrupted=1;break;
        }
        /* Clear both the issued burst and its remainder before the owner
         * checks outer lanes. A successful recent visit can change the debt
         * flags again before the post-dispatch accounting runs. */
        if(!h->scheduler.core.source.recent.id ||
            h->scheduler.core.source.recent.after!=h->scheduler.core.source.recent.through ||
            h->scheduler.core.recurrent.recent_queue_work ||
            !r2_ci_concept_source_pending(&h->scheduler.core.recurrent.selection))
            r2_prepared_host_cancel_source_burst_locked(h);
        backlog=r2_prepared_host_backlog_locked(h);
        h->scheduler.core.recurrent.pair_maintenance=backlog;
        R2CIPreparedTickStatus status=r2_ci_prepared_scheduler_step_mode(&h->placement,&h->scheduler,
            r2_cognitive_scheduler_bounds,r2_ci_owner_reader,r2_cognitive_turn_discovery,NULL,
            (int64_t)wall,30,2,r2_cognitive_scheduler_yield,NULL,h->reasoning,&report);
        if(!r2_ci_prepared_aux_connections(&h->placement))
            status=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED;
        if(report.extended_progress) h->extended_slices_left=report.extended_progress>0?R2_CI_TICK_MAX:0;
        if(status!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED)
            backlog=r2_prepared_host_backlog_locked(h);
        source_pending=r2_ci_concept_source_pending(&h->scheduler.core.recurrent.selection);
        /* Only ordinary progress can open a new bounded run. An
         * outer visit is separate from the ordinary rotation. */
        if(report.source.recent_offered) h->delivery_fence=(R2CIHostDeliveryFence){0};
        const int ordinary=!report.maintenance_extra && report.lane==R2_CI_PREPARED_SCHED_RECURRENT &&
            report.recurrent.step.lane && report.recurrent.step.lane!=R2_CI_RECURRENT_CONCEPT_SOURCE &&
            (status==R2_CI_PREPARED_TICK_IDLE || status==R2_CI_PREPARED_TICK_PROGRESS);
        const int progress=report.lane==R2_CI_PREPARED_SCHED_RECURRENT &&
            report.recurrent.step.lane==R2_CI_RECURRENT_CONCEPT_SOURCE &&
            status==R2_CI_PREPARED_TICK_PROGRESS;
        const int debt=!h->scheduler.core.source.recent.id || h->scheduler.core.source.recent.after!=h->scheduler.core.source.recent.through ||
            h->scheduler.core.recurrent.recent_queue_work || r2_cognitive_scheduler_yield(NULL);
        const int clear=ordinary && (source_pending || h->scheduler.host_discovery_wait) && !debt &&
            r2_ci_host_delivery_clear(h->placement.queue,&h->delivery_fence,
                h->scheduler.core.source.recent.after,h->scheduler.core.source.recent.through,h->scheduler.core.recurrent.recent_queue_work);
        const int outer=report.lane!=R2_CI_PREPARED_SCHED_RECURRENT &&
            (status==R2_CI_PREPARED_TICK_IDLE || status==R2_CI_PREPARED_TICK_PROGRESS);
        if(debt || source_pending || (ordinary && report.recurrent.step.lane==R2_CI_RECURRENT_CONCEPT))
            h->scheduler.host_discovery_wait=0;
        else if(clear && h->scheduler.host_discovery_wait==1)
            h->scheduler.host_discovery_wait=2;
        r2_ci_host_split_source_credit(&h->source_left,&h->scheduler.host_burst_due,
            source_pending,progress,clear,outer,debt);
        h->recent_visits+=report.source.recent_visited;h->recent_offers+=report.source.recent_offered;
        if(status==R2_CI_PREPARED_TICK_YIELDED || status==R2_CI_PREPARED_TICK_ERROR ||
            status==R2_CI_PREPARED_TICK_BLOCKED || status==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED ||
            (report.recurrent.step.lane==R2_CI_RECURRENT_MAINTENANCE && report.recurrent.step.page.maintenance.yielded))
            h->scheduler.host_recent_maintenance_left=0;
        int active=r2_ci_prepared_extended_pool_active(&h->scheduler.extended);
        pthread_mutex_unlock(&prepared_host_lock);
        h->steps++;
        r2_ci_lane_metrics_record(&h->dispatch,r2_prepared_host_metrics_lane(&report),
            status==R2_CI_PREPARED_TICK_PROGRESS,
            status==R2_CI_PREPARED_TICK_ERROR || status==R2_CI_PREPARED_TICK_BLOCKED ||
                status==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED || active<0,
            status==R2_CI_PREPARED_TICK_YIELDED);
        if(status==R2_CI_PREPARED_TICK_YIELDED) {h->yielded++;interrupted=1;break;}
        if(status==R2_CI_PREPARED_TICK_ERROR || status==R2_CI_PREPARED_TICK_BLOCKED ||
            status==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED || active<0) {
            h->blocked++;interrupted=1;h->maintenance_due=0;break;
        }
        h->maintenance_due=0;
        if(status==R2_CI_PREPARED_TICK_PROGRESS) h->progress++;
        if(report.lane) advanced=1;
        uint64_t elapsed=r2_log_elapsed_ms();
        if(elapsed<slice || elapsed-slice>=R2_CI_TURN_SLICE_MS ||
            (!backlog && !active && !h->extended_slices_left && !source_pending)) break;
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
    pthread_mutex_lock(&prepared_host_lock);
    R2PreparedHostExperiment *h=&prepared_host;
    atomic_store(&cognitive_formation_ready,0);atomic_store(&cognitive_context_ready,0);
    if(h->placement.opened) {
        const char *names[]={"derived-workspace","derived-queue","derived-episodic","derived-knowledge"};
        for(size_t i=0;i<4;i++) r2_sqlite_profile_emit(&h->profiles[i],names[i]);
        fprintf(stderr,"[R2 Prepared Scheduler] units=%" PRIu64 " progress=%" PRIu64 " blocked=%" PRIu64
            " yielded=%" PRIu64 " optional=%" PRIu64 " model_attempts=%" PRIu64 " work_ms=%" PRIu64
            " foreground_reads=%" PRIu64 " foreground_offers=%" PRIu64 " recent=%" PRIu64 " recent_offers=%" PRIu64
            " slices=%" PRIu64 " fast_slices=%" PRIu64 " foreground_skips=%" PRIu64 "\n",
            h->steps,h->progress,h->blocked,h->yielded,h->optional,h->model_attempts,h->work_ms,
            h->foreground_reads,h->foreground_offers,h->recent_visits,h->recent_offers,
            h->slices,h->fast_slices,h->foreground_skips);
        r2_ci_lane_metrics_emit(&h->dispatch,"four-file",R2_CI_METRIC_PROJECTION);
        R2CISchedulerAuxMetrics observation=h->scheduler.observation;
        observation.probes.projection_idle+=h->scheduler.core.projection_idle_probes;
        observation.probes.discovery_fallback=h->scheduler.extended.discovery_fallbacks;
        r2_ci_scheduler_aux_emit(&observation,"four-file");
    }
    if(r2_ci_prepared_connections_close(&h->placement))
        fprintf(stderr,"[R2 Cognitive] Prepared fixture close failed; owner retained.\n");
    else *h=(R2PreparedHostExperiment){0};
    pthread_mutex_unlock(&prepared_host_lock);
}
#endif
