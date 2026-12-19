#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t v=-1;assert(!r2_ci_scalar(db,s,&v));return v;}
static int read_source(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_detail_sqlite(ctx,owner,after,through,limit,1,out);}
static int bounds(void *ctx,R2EvidenceBounds *out)
{return r2_evidence_read_bounds_sqlite(ctx,R2_EVIDENCE_LIFE_LOG,out);}
typedef struct {sqlite3 *db;int fail_history,unavailable,fail_exact,exact_outages,edited_outage;} SchedulerSource;
static int scheduler_read(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    SchedulerSource *source=ctx;
    if(source->fail_history && owner==R2_EVIDENCE_LIFE_LOG && through-after>1) {
        *out=(R2EvidenceScopedPage){0};
        source->unavailable++;
        return -1;
    }
    if(source->fail_exact && source->exact_outages<3 && owner==R2_EVIDENCE_LIFE_LOG &&
        through==34 && after==33) {
        *out=(R2EvidenceScopedPage){0};
        source->exact_outages++;
        return -1;
    }
    if(source->fail_exact && !source->edited_outage && owner==R2_EVIDENCE_LIFE_LOG &&
        through==56 && after==55) {
        *out=(R2EvidenceScopedPage){0};
        source->edited_outage=1;
        return -1;
    }
    return read_source(source->db,owner,after,through,limit,out);
}
static int scheduler_bounds(void *ctx,R2EvidenceBounds *out)
{return bounds(((SchedulerSource *)ctx)->db,out);}
static int yield_now(void *ctx){return *(int *)ctx;}
static int yield_on_check(void *ctx){return --*(int *)ctx==0;}
/* Drive the actual production discovery-to-selection wrapper. A held
 * selection may span many discovery rounds (native refresh and model
 * cooldown); none of those rounds may silently consume another thread. */
static void concept_rounds(R2CISchedulerRuntime *s,sqlite3 *src)
{
    R2CIRecurrent saved=s->recurrent;
    unsigned old_feed=s->ticks_until_feed,old_gap=s->ticks_until_gap,old_intent=s->ticks_until_intent;
    int enabled=s->reasoning_enabled;
    assert(!saved.selection.thread && !r2_ci_scheduler_enable_reasoning(s));
    s->ticks_until_feed=s->ticks_until_gap=s->ticks_until_intent=1000;
    s->recurrent.concepts=(R2CIRecurrentCursor){0};
    int64_t ids[3]={
        scalar(s->work,"SELECT min(thread) FROM ci_concept_checkpoint;"),
        scalar(s->work,"SELECT thread FROM ci_concept_checkpoint GROUP BY thread ORDER BY thread LIMIT 1 OFFSET 1;"),
        scalar(s->work,"SELECT max(thread) FROM ci_concept_checkpoint;")};
    assert(ids[0]>0 && ids[0]<ids[1] && ids[1]<ids[2] &&
        scalar(s->work,"SELECT count(DISTINCT thread) FROM ci_concept_checkpoint;")==3);
    R2CISchedulerReport report={0};
    for(int visit=0;visit<9;visit++) {
        s->recurrent.next=R2_CI_RECURRENT_CONCEPT;
        R2CIRecurrentCursor before=s->recurrent.concepts;
        unsigned feed=s->ticks_until_feed,gap=s->ticks_until_gap,intent=s->ticks_until_intent;
        unsigned narrow=s->recurrent.narrow_discovery,incomplete=s->recurrent.incomplete_discovery;
        int work_writes=sqlite3_total_changes(s->work),index_writes=sqlite3_total_changes(s->index);
        /* Checks 1-3 occur in the base scheduler/recurrent step.
           Checks 4 and 5 exercise the two late foreground boundaries. */
        for(int at=4;at<=5;at++) {
            int stop=at;
            assert(r2_ci_scheduler_step_select(s,bounds,read_source,src,100,30,2,
                yield_on_check,&stop,&report)==R2_CI_SCHED_YIELDED &&
                !report.selection_thread && !report.step.lane && !s->recurrent.selection.thread &&
                s->recurrent.next==R2_CI_RECURRENT_CONCEPT &&
                s->recurrent.concepts.after==before.after && s->recurrent.concepts.through==before.through &&
                s->recurrent.narrow_discovery==narrow && s->recurrent.incomplete_discovery==incomplete &&
                s->ticks_until_feed==feed && s->ticks_until_gap==gap && s->ticks_until_intent==intent &&
                sqlite3_total_changes(s->work)==work_writes && sqlite3_total_changes(s->index)==index_writes);
        }
        assert(r2_ci_scheduler_step_select(s,bounds,read_source,src,100,30,2,NULL,NULL,&report)==R2_CI_SCHED_UNIT &&
            report.selection_thread==ids[visit%3] && report.selection_result==R2_CI_CONCEPT_REFRESH_PROGRESS &&
            s->recurrent.selection.thread==ids[visit%3]);
        R2CIRecurrentCursor held=s->recurrent.concepts;
        for(int hold=0;hold<12;hold++) {
            s->recurrent.next=R2_CI_RECURRENT_CONCEPT;
            assert(r2_ci_scheduler_step_select(s,bounds,read_source,src,100,30,2,NULL,NULL,&report)==R2_CI_SCHED_IDLE &&
                report.step.lane==R2_CI_RECURRENT_CONCEPT && !report.selection_thread &&
                !report.step.page.concepts.count && s->recurrent.selection.thread==ids[visit%3] &&
                s->recurrent.concepts.after==held.after && s->recurrent.concepts.through==held.through);
            if(s->recurrent.selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS) {
                assert(s->recurrent.next==R2_CI_RECURRENT_CONCEPT_SOURCE &&
                    r2_ci_scheduler_step_select(s,bounds,read_source,src,100,30,2,NULL,NULL,&report)==R2_CI_SCHED_UNIT &&
                    report.step.lane==R2_CI_RECURRENT_CONCEPT_SOURCE &&
                    report.step.status==R2_CI_RECURRENT_PROGRESS);
            } else assert(s->recurrent.next==R2_CI_RECURRENT_MAINTENANCE);
        }
        assert(s->recurrent.selection.result==R2_CI_CONCEPT_REFRESH_COMPLETE);
        r2_ci_recurrent_release_concept(&s->recurrent);
    }
    s->recurrent=saved;s->reasoning_enabled=enabled;
    s->ticks_until_feed=old_feed;s->ticks_until_gap=old_gap;s->ticks_until_intent=old_intent;
}
static int optional_formation_calls,optional_reasoning_calls,optional_formation_ready,optional_reasoning_ready;
static int optional_formation(R2CISchedulerRuntime *s,uint64_t now,uint64_t *last,int *attempted)
{
    (void)s;(void)now;(void)last;(void)attempted;
    optional_formation_calls++;return optional_formation_ready;
}
static int optional_reasoning(R2CISchedulerRuntime *s,uint64_t now,uint64_t *last,int *attempted)
{
    (void)s;(void)now;(void)last;(void)attempted;
    optional_reasoning_calls++;return optional_reasoning_ready;
}
static void optional_rounds(R2CISchedulerRuntime *s)
{
    int first=1,attempted=0;uint64_t last=0;
    optional_formation_ready=optional_reasoning_ready=1;
    for(int i=0;i<1000;i++)
        assert(r2_ci_scheduler_optional_tick(s,(uint64_t)i,&last,&attempted,&first,
            optional_formation,optional_reasoning)==1);
    assert(optional_formation_calls==500 && optional_reasoning_calls==500 && !attempted && !last && first);
    optional_formation_ready=0;
    assert(r2_ci_scheduler_optional_tick(s,1001,&last,&attempted,&first,optional_formation,optional_reasoning)==1 &&
        optional_formation_calls==501 && optional_reasoning_calls==501 && first);
    optional_reasoning_ready=0;
    assert(!r2_ci_scheduler_optional_tick(s,1002,&last,&attempted,&first,optional_formation,optional_reasoning) &&
        optional_formation_calls==502 && optional_reasoning_calls==502 && first);
}

static void candidate_rounds(R2CISchedulerRuntime *s,sqlite3 *src,R2EvidenceGeneration generation)
{
    R2EvidenceKey key={generation,R2_EVIDENCE_LIFE_LOG,1};
    R2EvidenceKey other={generation,R2_EVIDENCE_LIFE_LOG,2};
    int64_t first=0,second=0,newer=0,visited=0;
    assert(!r2_ci_candidate_create(s->index,&key,&other,"first","rotating",read_source,src,&first));
    assert(!r2_ci_candidate_create(s->index,&key,&other,"second","rotating",read_source,src,&second));
    assert(first<second);
    int reasoning_enabled=s->reasoning_enabled;
    assert(!r2_ci_scheduler_enable_reasoning(s));
    unsigned old_feed=s->ticks_until_feed,old_gap=s->ticks_until_gap;
    unsigned old_intent=s->ticks_until_intent,old_lane=s->intent_lane;
    s->ticks_until_feed=s->ticks_until_gap=1;
    s->ticks_until_intent=0;
    int work_writes=sqlite3_total_changes(s->work),index_writes=sqlite3_total_changes(s->index);
    for(unsigned lane=0;lane<6;lane++) {
        s->intent_lane=lane;
        int stop=2;
        R2CISchedulerReport report={0};
        assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,yield_on_check,&stop,
            &report)==R2_CI_SCHED_YIELDED && s->intent_lane==lane && !s->ticks_until_intent);
    }
    /* Candidate admission and inventory catalog discovery are read
       only until the selected unit is actually started. */
    for(unsigned lane=1;lane<=5;lane+=4) {
        s->intent_lane=lane;
        R2CIRecurrentCursor before=lane==1?s->candidates:s->inventory_candidates;
        for(int check=3;check<=(lane==1?5:4);check++) {
            int stop=check;R2CISchedulerReport report={0};
            assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,yield_on_check,&stop,&report)==
                R2_CI_SCHED_YIELDED && s->intent_lane==lane && !s->ticks_until_intent);
            R2CIRecurrentCursor after=lane==1?s->candidates:s->inventory_candidates;
            assert(after.after==before.after && after.through==before.through &&
                sqlite3_total_changes(s->work)==work_writes && sqlite3_total_changes(s->index)==index_writes);
        }
    }
    /* A read-only empty gap probe must not consume its timer when an
       immediately following intent yields before processing. */
    s->intent_lane=1;s->ticks_until_gap=0;
    if(!r2_ci_turn_gap_pending(s->index)) {
        int stop=4;R2CISchedulerReport report={0};
        assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,yield_on_check,&stop,&report)==
            R2_CI_SCHED_YIELDED && !s->ticks_until_gap && s->intent_lane==1 && !s->ticks_until_intent);
    }
    s->ticks_until_gap=1;
    s->intent_lane=2;
    int history_stop=3;
    R2CISchedulerReport yielded={0};
    assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,yield_on_check,&history_stop,
        &yielded)==R2_CI_SCHED_YIELDED && !s->history_candidates.after &&
        !s->history_candidates.through && s->intent_lane==2 && !s->ticks_until_intent);
    assert(sqlite3_total_changes(s->work)==work_writes && sqlite3_total_changes(s->index)==index_writes);
    assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,NULL,NULL,&yielded)>=R2_CI_SCHED_IDLE &&
        yielded.intent_id==first && s->intent_lane==3 && s->ticks_until_intent==4);
    s->reasoning_enabled=reasoning_enabled;
    s->history_candidates=(R2CIRecurrentCursor){0};
    s->ticks_until_feed=old_feed;s->ticks_until_gap=old_gap;
    s->ticks_until_intent=old_intent;s->intent_lane=old_lane;
    R2CIRecurrentCursor round={0};
    assert(r2_ci_scheduler_candidate_visit(s->index,&round,&visited)==1 && visited==first && round.through==second);
    assert(!r2_ci_candidate_create(s->index,&key,&other,"new","rotating",read_source,src,&newer) && newer>second);
    assert(r2_ci_scheduler_candidate_visit(s->index,&round,&visited)==1 && visited==second && !round.through);
    assert(r2_ci_scheduler_candidate_visit(s->index,&round,&visited)==1 && visited==first && round.through==newer);
    assert(r2_ci_scheduler_candidate_visit(s->index,&round,&visited)==1 && visited==second);
    assert(r2_ci_scheduler_candidate_visit(s->index,&round,&visited)==1 && visited==newer);

    /* A malformed first review must report failure while later candidates
     * remain eligible for admission. A repaired first row is revisited. */
    sql(s->index,"UPDATE ci_candidate SET scope=zeroblob(1) WHERE predicate='first';");
    assert(r2_ci_scheduler_candidate_next(s,&visited)==-1);
    assert(r2_ci_scheduler_candidate_next(s,&visited)==1 && visited>0);
    assert(r2_ci_scheduler_candidate_next(s,&visited)==1 && visited>0);
    sql(s->index,"UPDATE ci_candidate SET scope='rotating' WHERE predicate='first';");
    assert(r2_ci_scheduler_candidate_next(s,&visited)==1 && visited>0);
    /* The next round finds an existing continuation without counting
       another durable admission. The returned thread remains available. */
    assert(r2_ci_scheduler_candidate_next_mode(s,NULL,NULL,&visited)==0 && visited>0);
    optional_rounds(s);
    concept_rounds(s,src);

    for(int id=3;id<=35;id++) {
        R2EvidenceKey root={generation,R2_EVIDENCE_LIFE_LOG,id};
        assert(!r2_ci_candidate_add(s->index,first,&root,1,read_source,src));
        assert(!r2_ci_candidate_add(s->index,second,&root,1,read_source,src));
    }
    /* Both candidates now require catalog construction. The native
       discovery step returns NEED_CATALOG without a write. */
    int catalog_stop=3;
    R2CIRecurrentCursor before_catalog=s->inventory_candidates;
    int catalog_writes=sqlite3_total_changes(s->index);
    R2CISchedulerReport catalog_report={0};
    assert(r2_ci_scheduler_inventory_next_mode(s,read_source,src,100,yield_on_check,&catalog_stop,&catalog_report)==
        R2_CI_INTENT_YIELDED && catalog_report.inventory_sweep==R2_CI_INV_SWEEP_NEED_CATALOG &&
        !catalog_report.intent_id && s->inventory_candidates.after==before_catalog.after &&
        s->inventory_candidates.through==before_catalog.through &&
        sqlite3_total_changes(s->index)==catalog_writes);
    sql(s->index,"CREATE TEMP TRIGGER fail_inventory BEFORE INSERT ON main.ci_inventory_pass "
        "WHEN new.candidate=(SELECT min(id) FROM ci_candidate) "
        "BEGIN SELECT RAISE(ABORT,'injected catalog failure'); END;");
    R2CISchedulerReport result={0};
    assert(r2_ci_scheduler_inventory_next(s,read_source,src,100,&result)==-1);
    assert(r2_ci_scheduler_inventory_next(s,read_source,src,100,&result)==1 && result.intent_id==second);
    assert(r2_ci_scheduler_inventory_next(s,read_source,src,100,&result)==0);
    sql(s->index,"DROP TRIGGER temp.fail_inventory;");
    assert(r2_ci_scheduler_inventory_next(s,read_source,src,100,&result)==1 && result.intent_id==first);
}

typedef struct { int started,release; } InterruptedWorker;
static int interrupt_claim(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    (void)owner;(void)after;(void)through;(void)limit;(void)out;
    InterruptedWorker *worker=ctx;
    char signal='C';
    assert(write(worker->started,&signal,1)==1 && read(worker->release,&signal,1)==1);
    _exit(83);
}

static void recover_owned_claim(R2CISchedulerRuntime *s,sqlite3 *src,R2EvidenceGeneration generation,
    const char *dir,const char *work,const char *queue,const char *index,const size_t q[5])
{
    R2EvidenceKey key={generation,R2_EVIDENCE_LIFE_LOG,57},legacy={generation,R2_EVIDENCE_LIFE_LOG,58};
    R2CIRevision original={0};
    int64_t original_episode=0;
    assert(r2_ci_revision_read(s->index,&key,&original)==1 &&
        r2_ci_receipt_read(s->index,&original,&original_episode)==1);
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='before worker interruption' WHERE event_id IN (57,58);");
    R2CITurnBridge managed={0},unmarked={0};
    R2CIJob claim={0};
    assert(r2_ci_turn_publish(s->queue,s->index,&key,read_source,src,&managed)==R2_CI_TURN_OK &&
        r2_ci_turn_publish(s->queue,s->index,&legacy,read_source,src,&unmarked)==R2_CI_TURN_OK &&
        !r2_ci_job_claim(s->queue,unmarked.job,&claim));
    r2_ci_scheduler_close(s);

    int started[2],release[2];
    assert(!pipe(started) && !pipe(release));
    pid_t child=fork();
    assert(child>=0);
    if(!child) {
        assert(!close(started[0]) && !close(release[1]));
        int lock=open(dir,O_RDONLY|O_DIRECTORY);
        R2CISchedulerRuntime worker={0};
        assert(lock>=0 && !flock(lock,LOCK_EX|LOCK_NB) &&
            r2_ci_scheduler_open(&worker,work,queue,index,q)==R2_CI_PREPARE_OK &&
            !r2_ci_scheduler_claim_owner(&worker,lock));
        worker.recurrent.maintenance.next_lane=R2_CI_LANE_CONSOLIDATION;
        InterruptedWorker signals={started[1],release[0]};
        R2CITick result={0};
        (void)r2_ci_coordinator_tick(&worker.recurrent.maintenance,worker.work,worker.queue,
            worker.index,interrupt_claim,&signals,1,NULL,NULL,&result);
        _exit(94);
    }
    assert(!close(started[1]) && !close(release[0]));
    char signal=0;
    assert(read(started[0],&signal,1)==1 && signal=='C');
    int lock=open(dir,O_RDONLY|O_DIRECTORY);
    assert(lock>=0 && flock(lock,LOCK_EX|LOCK_NB)==-1 && errno==EWOULDBLOCK);
    assert(write(release[1],&signal,1)==1 && !close(started[0]) && !close(release[1]));
    int status=0;
    assert(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==83);

    char foreign_dir[]="/tmp/r2-ci-foreign-lock-XXXXXX";assert(mkdtemp(foreign_dir));
    int foreign=open(foreign_dir,O_RDONLY|O_DIRECTORY);
    assert(foreign>=0 && !flock(foreign,LOCK_EX|LOCK_NB));
    assert(r2_ci_scheduler_open(s,work,queue,index,q)==R2_CI_PREPARE_OK &&
        !r2_ci_scheduler_claim_owner(s,foreign));
    R2CIJob inherited={0};int64_t absent_episode=0;
    assert(r2_ci_job_read(s->queue,managed.job,&inherited)==1 &&
        inherited.state==R2_CI_JOB_CLAIMED && inherited.attempt==1 &&
        !r2_ci_receipt_read(s->index,&inherited.input,&absent_episode));
    R2CITick result={0};
    s->recurrent.maintenance.next_lane=R2_CI_LANE_CONSOLIDATION;
    s->recurrent.maintenance.replay_first=1;
    assert(!r2_ci_coordinator_tick(&s->recurrent.maintenance,s->work,s->queue,s->index,
        read_source,src,1,NULL,NULL,&result) && !result.deferred && !result.blocked &&
        r2_ci_job_read(s->queue,managed.job,&claim)==1 && r2_ci_job_same_claim(&claim,&inherited));
    r2_ci_scheduler_close(s);
    assert(!close(foreign) && !rmdir(foreign_dir));

    assert(!flock(lock,LOCK_EX|LOCK_NB) &&
        r2_ci_scheduler_open(s,work,queue,index,q)==R2_CI_PREPARE_OK &&
        !r2_ci_scheduler_claim_owner(s,lock));
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='repaired after worker exit' WHERE event_id=57;");
    int64_t finished=0;
    for(int i=0;i<256 && !finished;i++) {
        R2CISchedulerReport step={0};
        assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,NULL,NULL,&step)>=0 &&
            step.step.status!=R2_CI_RECURRENT_BLOCKED);
        finished=scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id=57 AND revision=3 AND state=5;");
    }
    assert(finished==1 && r2_ci_job_read(s->queue,managed.job,&claim)==1 &&
        claim.state==R2_CI_JOB_SUPERSEDED && claim.attempt==2 &&
        r2_ci_job_ack(s->queue,s->index,&inherited)==-1);
    assert(r2_ci_job_read(s->queue,unmarked.job,&claim)==1 &&
        claim.state==R2_CI_JOB_CLAIMED && claim.attempt==1);
    R2CIRevision repaired={0};int64_t repaired_episode=0;
    assert(r2_ci_revision_read(s->index,&key,&repaired)==1 &&
        r2_ci_receipt_read(s->index,&repaired,&repaired_episode)==1 && repaired_episode==original_episode);
    assert(scalar(s->index,"SELECT count(*) FROM ci_turn_receipt WHERE native_id=57;")==2 &&
        scalar(s->index,"SELECT count(DISTINCT episode) FROM ci_turn_receipt WHERE native_id=57;")==1);
    r2_ci_scheduler_close(s);
    assert(!close(lock));
}

typedef struct { sqlite3 *db; int visited; } ShortGapRun;
static int short_gap_read(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    ShortGapRun *run=ctx;
    if(owner==R2_EVIDENCE_LIFE_LOG && through==after+1 && (through==3001 || through==3002))
        run->visited=1;
    return read_source(run->db,owner,after,through,limit,out);
}
static int short_gap_bounds(void *ctx,R2EvidenceBounds *out)
{return bounds(((ShortGapRun *)ctx)->db,out);}

static int unavailable_bounds(void *ctx,R2EvidenceBounds *out)
{
    (void)ctx;
    *out=(R2EvidenceBounds){0};
    return -1;
}

static int replacement_bounds(void *ctx,R2EvidenceBounds *out)
{
    int rc=bounds(ctx,out);
    if(!rc) {
        out->generation.bytes[0]^=128;
        if(!r2_evidence_generation_valid(&out->generation)) out->generation.bytes[1]=1;
    }
    return rc;
}

typedef struct {
    sqlite3 *source,*changed;
    const char *update;
    R2EvidenceGeneration original;
    int bounds_calls,read_calls;
} BoundsIdentityRace;

static void set_identity(sqlite3 *db,const char *query,const R2EvidenceGeneration *token)
{
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(db,query,-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_blob(st,1,token->bytes,16,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(db)==1 &&
        sqlite3_finalize(st)==SQLITE_OK);
}
static int changed_bounds(void *ctx,R2EvidenceBounds *out)
{
    BoundsIdentityRace *race=ctx;
    int rc=bounds(race->source,out);
    race->bounds_calls++;
    if(!rc) {
        R2EvidenceGeneration replacement=race->original;
        replacement.bytes[0]^=128;
        if(!r2_evidence_generation_valid(&replacement)) replacement.bytes[1]=1;
        set_identity(race->changed,race->update,&replacement);
    }
    return rc;
}
static int counted_bounds_read(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    BoundsIdentityRace *race=ctx;race->read_calls++;
    return read_source(race->source,owner,after,through,limit,out);
}
static void bounds_identity_races(R2CISchedulerRuntime *s,sqlite3 *src,int recent)
{
    BoundsIdentityRace races[]={
        { .source=src,.changed=s->work,.update="UPDATE ci_workspace_meta SET store=?1 WHERE id=1;",
          .original=s->recurrent.maintenance.workspace },
        { .source=src,.changed=s->queue,.update="UPDATE ci_queue_meta SET token=?1 WHERE id=1;",
          .original=s->recurrent.maintenance.queue },
        { .source=src,.changed=s->index,.update="UPDATE ci_change_meta SET token=?1 WHERE id=1;",
          .original=s->recurrent.maintenance.journal },
        { .source=src,.changed=s->index,.update="UPDATE ci_consolidation_meta SET token=?1 WHERE id=1;",
          .original=s->recurrent.maintenance.target }
    };
    int64_t jobs=scalar(s->queue,"SELECT count(*) FROM ci_job;");
    int64_t visits=scalar(s->index,"SELECT count(*) FROM ci_turn_gap_progress;");
    int64_t native=scalar(src,"SELECT count(*) FROM r2_log_events;");
    R2CITurnScan window=s->recent_turns;
    unsigned feed=s->ticks_until_feed,gap=s->ticks_until_gap;
    int due=s->recent_turn_due;
    for(size_t i=0;i<sizeof(races)/sizeof(races[0]);i++) {
        BoundsIdentityRace *race=&races[i];R2CISchedulerReport report={0};
        s->ticks_until_feed=1;s->ticks_until_gap=0;
        s->recent_turn_due=recent;
        assert(r2_ci_scheduler_step(s,changed_bounds,counted_bounds_read,race,100,3,2,NULL,NULL,&report)==
            R2_CI_SCHED_FEED_BLOCKED && report.feed==R2_CI_FEED_ERROR &&
            race->bounds_calls==1 && !race->read_calls);
        assert(scalar(s->queue,"SELECT count(*) FROM ci_job;")==jobs &&
            scalar(s->index,"SELECT count(*) FROM ci_turn_gap_progress;")==visits &&
            scalar(src,"SELECT count(*) FROM r2_log_events;")==native &&
            s->recent_turns.id==window.id && s->recent_turns.after==window.after &&
            s->recent_turns.through==window.through);
        set_identity(race->changed,race->update,&race->original);
        R2CICoordinator actual={0};
        assert(!r2_ci_coordinator_binding(s->work,s->queue,s->index,&actual) &&
            r2_ci_coordinator_same(&s->recurrent.maintenance,&actual));
    }
    s->ticks_until_feed=feed;s->ticks_until_gap=gap;s->recent_turn_due=due;
}

static void repair_historical_gap(R2CISchedulerRuntime *s,sqlite3 *src,const char *work,
    const char *queue,const char *index,const size_t q[5])
{
    sql(src,"INSERT INTO r2_log_events VALUES"
        "(3001,'a','a',3001,1,'conversation','conversation_turn','still incomplete',NULL,'r2_talk',NULL,0),"
        "(3002,'a','a',3002,1,'conversation','conversation_turn','restored later',NULL,'r2_talk',NULL,0),"
        "(3003,'a','a',3003,1,'conversation','conversation_turn','independent turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(3003,'independent turn','reply');");
    for(int i=0;i<256 && !scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id=3003 AND state=5;");i++) {
        R2CISchedulerReport report={0};
        assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,NULL,NULL,&report)>=0);
    }
    assert(!s->recurrent.turn_scan && scalar(s->index,"SELECT count(*) FROM ci_turn_scan_gap WHERE native_id IN(3001,3002);")==2 &&
        scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id=3003 AND state=5;")==1);
    int64_t feed=scalar(s->index,"SELECT scan_id FROM ci_turn_feed;");
    sql(s->index,"DELETE FROM ci_turn_gap_progress;");
    s->ticks_until_feed=1;
    s->ticks_until_gap=0;
    R2CISchedulerReport blocked_bounds={0};
    bounds_identity_races(s,src,0);
    int gap_stop=2,gap_index_writes=sqlite3_total_changes(s->index),gap_queue_writes=sqlite3_total_changes(s->queue);
    assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,yield_on_check,&gap_stop,&blocked_bounds)==
        R2_CI_SCHED_YIELDED && !s->ticks_until_gap && s->ticks_until_feed==1 &&
        !scalar(s->index,"SELECT count(*) FROM ci_turn_gap_progress;") &&
        sqlite3_total_changes(s->index)==gap_index_writes && sqlite3_total_changes(s->queue)==gap_queue_writes);
    assert(r2_ci_scheduler_step(s,unavailable_bounds,read_source,src,100,3,2,NULL,NULL,&blocked_bounds)==
        R2_CI_SCHED_FEED_BLOCKED && blocked_bounds.bounds_status<0 &&
        !scalar(s->index,"SELECT count(*) FROM ci_turn_gap_progress;"));
    assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,NULL,NULL,&blocked_bounds)>=R2_CI_SCHED_IDLE &&
        blocked_bounds.step.lane);
    s->ticks_until_feed=1;
    s->ticks_until_gap=0;
    assert(r2_ci_scheduler_step(s,replacement_bounds,read_source,src,100,3,2,NULL,NULL,&blocked_bounds)==
        R2_CI_SCHED_FEED_BLOCKED && blocked_bounds.feed==R2_CI_FEED_SOURCE_CHANGED &&
        !scalar(s->index,"SELECT count(*) FROM ci_turn_gap_progress;"));
    sql(src,"INSERT INTO r2_log_pending_conversations VALUES(3002,'repaired historical turn','complete reply');"
        "DELETE FROM r2_log_events WHERE id=3003;");
    s->ticks_until_feed=1;
    s->ticks_until_gap=0;
    assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,NULL,NULL,&blocked_bounds)==
        R2_CI_SCHED_FEED_BLOCKED && blocked_bounds.feed==R2_CI_FEED_REWOUND &&
        blocked_bounds.metrics_lane==R2_CI_METRIC_GAP && !blocked_bounds.metrics_progress &&
        !scalar(s->index,"SELECT count(*) FROM ci_turn_gap_progress;"));
    for(int i=0;i<40;i++) {
        R2CISchedulerReport report={0};
        assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,NULL,NULL,&report)>=0);
    }
    assert(!scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id=3002;") &&
        scalar(s->index,"SELECT scan_id FROM ci_turn_feed;")==feed);
    sql(src,"INSERT INTO r2_log_events VALUES"
        "(3003,'a','a',3003,1,'conversation','conversation_turn','independent turn',NULL,'r2_talk',NULL,0);");
    /* Starting from a migrated feed with no saved repair position, an
       injected destination change must roll back the provisional bookmark. */
    sql(s->index,"DELETE FROM ci_turn_gap_progress;"
        "CREATE TEMP TRIGGER replace_gap_target AFTER INSERT ON main.ci_turn_gap_progress "
        "BEGIN UPDATE ci_consolidation_meta SET token=randomblob(16); END;");
    R2CITurnGapCursor rejected={0};
    assert(r2_ci_turn_gap_next(s->index,&s->recurrent.maintenance,&rejected)==-1 &&
        !rejected.scan && !scalar(s->index,"SELECT count(*) FROM ci_turn_gap_progress;") &&
        r2_ci_target_bound(s->index,&s->recurrent.maintenance.target));
    sql(s->index,"DROP TRIGGER temp.replace_gap_target;"
        "CREATE TEMP TRIGGER replace_gap_journal AFTER INSERT ON main.ci_turn_gap_progress "
        "BEGIN UPDATE ci_change_meta SET token=randomblob(16); END;");
    assert(r2_ci_turn_gap_next(s->index,&s->recurrent.maintenance,&rejected)==-1 &&
        !rejected.scan && !scalar(s->index,"SELECT count(*) FROM ci_turn_gap_progress;") &&
        r2_ci_turn_gap_index_bound(s->index,&s->recurrent.maintenance));
    sql(s->index,"DROP TRIGGER temp.replace_gap_journal;");
    int blocked=0;
    /* Each process lasts for one gap visit. Restarting must not pin any
       later repair behind its first permanently incomplete native row. */
    for(int boot=0;boot<4 && !blocked;boot++) {
        r2_ci_scheduler_close(s);
        assert(r2_ci_scheduler_open(s,work,queue,index,q)==R2_CI_PREPARE_OK);
        sql(s->index,"CREATE TEMP TRIGGER reject_gap_repair BEFORE UPDATE OF repaired_job ON main.ci_turn_scan_gap "
            "WHEN new.native_id=3002 BEGIN SELECT RAISE(ABORT,'injected repair checkpoint failure'); END;");
        ShortGapRun run={.db=src};
        for(int i=0;i<32 && !run.visited;i++) {
            R2CISchedulerReport report={0};
            R2CISchedulerStatus status=r2_ci_scheduler_step(s,short_gap_bounds,short_gap_read,&run,100,3,2,NULL,NULL,&report);
            if(status==R2_CI_SCHED_ERROR) {
                assert(report.metrics_lane==R2_CI_METRIC_GAP && !report.metrics_progress);
                blocked=1;
            }
        }
        assert(run.visited);
    }
    assert(blocked && scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id=3002 AND state=1;")==1 &&
        scalar(s->index,"SELECT count(*) FROM ci_turn_scan_gap WHERE native_id=3002 AND repaired_job IS NULL;")==1);
    int64_t original_job=scalar(s->queue,"SELECT id FROM ci_job WHERE native_id=3002;");
    r2_ci_scheduler_close(s);
    assert(r2_ci_scheduler_open(s,work,queue,index,q)==R2_CI_PREPARE_OK);
    int observed_repairs=0;
    for(int i=0;i<256 && (!scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id=3002 AND state=5;") ||
        !scalar(s->index,"SELECT count(*) FROM ci_turn_scan_gap WHERE native_id=3002 AND repaired_job>0;"));i++) {
        R2CISchedulerReport report={0};
        assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,NULL,NULL,&report)>=0);
        if(report.metrics_lane==R2_CI_METRIC_GAP) observed_repairs+=report.metrics_progress!=0;
    }
    assert(observed_repairs==1);
    assert(!s->recurrent.turn_scan && scalar(s->index,"SELECT scan_id FROM ci_turn_feed;")==feed &&
        scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id=3002 AND state=5;")==1 &&
        !scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id=3001;") &&
        scalar(s->index,"SELECT count(*) FROM ci_turn_receipt WHERE native_id=3002;")==1 &&
        scalar(s->index,"SELECT repaired_job FROM ci_turn_scan_gap WHERE native_id=3002;")==original_job);
    int writes=sqlite3_total_changes(s->queue);
    int64_t repaired_observation=scalar(s->index,"SELECT observation FROM ci_source_revision WHERE native_id=3002;");
    for(int i=0;i<40;i++) {
        R2CISchedulerReport report={0};
        assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,3,2,NULL,NULL,&report)>=0);
    }
    assert(sqlite3_total_changes(s->queue)==writes &&
        scalar(s->index,"SELECT observation FROM ci_source_revision WHERE native_id=3002;")==repaired_observation);
    R2CITurnGapCursor remaining={0};
    assert(r2_ci_turn_gap_next(s->index,&s->recurrent.maintenance,&remaining)==1 && remaining.native==3001);
    int index_writes=sqlite3_total_changes(s->index);
    assert(r2_ci_turn_gap_next(s->index,&s->recurrent.maintenance,&remaining)==1 && remaining.native==3001 &&
        sqlite3_total_changes(s->index)==index_writes);
}
static void repair_oversized_turn(R2CISchedulerRuntime *s,sqlite3 *src,
    const char *work,const char *queue,const char *index,const size_t quota[5],
    const R2EvidenceGeneration *generation)
{
    sql(src,"INSERT INTO r2_log_events VALUES"
        "(4001,'a','a',4001,1,'conversation','conversation_turn','oversized original',"
            "hex(zeroblob(4194304)),'r2_talk',NULL,0),"
        "(4002,'a','a',4002,1,'system','oversized_diagnostic','irrelevant payload',"
            "hex(zeroblob(4194304)),'fixture',NULL,0),"
        "(4003,'a','a',4003,1,'conversation','conversation_turn','later turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES"
        "(4001,'original over budget','reply'),(4003,'later independent turn','reply');");

    R2EvidenceScopedPage observed={0};
    assert(r2_evidence_read_scoped_sqlite(src,R2_EVIDENCE_LIFE_LOG,4000,4003,1,&observed)==-1 &&
        !observed.page.count && !observed.oversized.id && !r2_evidence_generation_valid(&observed.generation));
    assert(read_source(src,R2_EVIDENCE_LIFE_LOG,4000,4003,1,&observed)==R2_EVIDENCE_PAYLOAD_TOO_LARGE &&
        !observed.page.count && !observed.page.records && observed.oversized.id==4001 &&
        observed.oversized.conversation_turn && !memcmp(observed.generation.bytes,generation->bytes,16));
    r2_evidence_scoped_release(&observed);

    for(int i=0;i<500 && !scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id=4003 AND state=5;");i++) {
        R2CISchedulerReport report={0};
        assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,8,2,NULL,NULL,&report)>=0);
    }
    assert(scalar(s->index,"SELECT count(*) FROM ci_turn_scan_gap WHERE native_id=4001 AND repaired_job IS NULL;")==1 &&
        !scalar(s->index,"SELECT count(*) FROM ci_turn_scan_gap WHERE native_id=4002;") &&
        !scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id IN (4001,4002);") &&
        scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id=4003 AND state=5;")==1 &&
        scalar(src,"SELECT length(details) FROM r2_log_events WHERE id=4001;")==8388608);
    int64_t feed=scalar(s->index,"SELECT scan_id FROM ci_turn_feed;");
    R2CITurnScan cursor={0};
    assert(r2_ci_turn_scan_read(s->index,feed,&cursor)==1 && cursor.done && cursor.after==4003 && cursor.through==4003);

    sql(src,"UPDATE r2_log_events SET details='complete original available' WHERE id=4001;");
    r2_ci_scheduler_close(s);
    assert(r2_ci_scheduler_open(s,work,queue,index,quota)==R2_CI_PREPARE_OK);
    for(int i=0;i<500 && !scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id=4001 AND state=5;");i++) {
        R2CISchedulerReport report={0};
        assert(r2_ci_scheduler_step(s,bounds,read_source,src,100,8,2,NULL,NULL,&report)>=0);
    }
    assert(scalar(s->index,"SELECT scan_id FROM ci_turn_feed;")==feed &&
        scalar(s->index,"SELECT count(*) FROM ci_turn_scan_gap WHERE native_id=4001 AND repaired_job>0;")==1 &&
        scalar(s->index,"SELECT count(*) FROM ci_turn_receipt WHERE native_id IN (4001,4003);")==2 &&
        scalar(s->queue,"SELECT count(*) FROM ci_job WHERE native_id IN (4001,4003) AND state=5;")==2);
}

static void create_fixture_log(sqlite3 *src)
{
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);");
}

static int replaced_bounds(void *source,R2EvidenceBounds *out)
{
    int result=bounds(source,out);
    out->generation.bytes[0]^=1;
    return result;
}

static void recent_turns_during_backfill(void)
{
    char dir[]="/tmp/r2-ci-recent-XXXXXX";
    assert(mkdtemp(dir));
    char work[256],queue[256],index[256];
    assert(snprintf(work,sizeof(work),"%s/work",dir)>0);
    assert(snprintf(queue,sizeof(queue),"%s/queue",dir)>0);
    assert(snprintf(index,sizeof(index),"%s/index",dir)>0);
    sqlite3 *src=NULL;
    assert(!sqlite3_open(":memory:",&src));
    create_fixture_log(src);
    sql(src,"WITH RECURSIVE ids(id) AS (VALUES(1) UNION ALL SELECT id+1 FROM ids WHERE id<20) "
        "INSERT INTO r2_log_events SELECT id,'a','a',id,1,'conversation','conversation_turn','turn',NULL,"
        "'r2_talk',NULL,0 FROM ids;"
        "INSERT INTO r2_log_pending_conversations SELECT id,'historical','reply' FROM r2_log_events;");
    R2EvidenceGeneration generation={0};
    assert(!r2_evidence_generation_ensure(src,&generation));
    size_t quota[5]={2,2,2,2,2};
    R2CISchedulerRuntime s={0};
    R2CISchedulerReport report={0};
    assert(r2_ci_scheduler_open(&s,work,queue,index,quota)==R2_CI_PREPARE_OK);
    s.recent_turns_enabled=s.recurrent.pair_maintenance=1;
#define RECENT_STEP() r2_ci_scheduler_step(&s,bounds,read_source,src,100,8,2,NULL,NULL,&report)
    assert(RECENT_STEP()==R2_CI_SCHED_UNIT && report.feed==R2_CI_FEED_ATTACH);
    int64_t scan=s.recurrent.turn_scan;
    sql(src,"WITH RECURSIVE ids(id) AS (VALUES(21) UNION ALL SELECT id+1 FROM ids WHERE id<23) "
        "INSERT INTO r2_log_events SELECT id,'b','b',id,1,'conversation','conversation_turn','turn',NULL,"
        "'r2_talk',NULL,0 FROM ids;"
        "INSERT INTO r2_log_pending_conversations VALUES(21,'new turn','reply'),(23,'later turn','reply');");
    for(int i=0;i<16 && !s.recent_turn_due;i++) assert(RECENT_STEP()>=0);
    assert(s.recent_turn_due && s.recent_turns.id==scan &&
        s.recent_turns.after==20 && s.recent_turns.through==20);
    bounds_identity_races(&s,src,1);
    R2CITurnScan initial={0},saved={0};
    assert(r2_ci_turn_scan_read(s.index,scan,&initial)==1 && initial.after==1 && initial.through==20);
    int stop=2;
    assert(r2_ci_scheduler_step(&s,bounds,read_source,src,100,8,2,yield_on_check,&stop,&report)==
        R2_CI_SCHED_YIELDED && s.recent_turn_due && s.recent_turns.id==scan &&
        s.recent_turns.after==20 && s.recent_turns.through==20);
    assert(r2_ci_scheduler_step(&s,replaced_bounds,read_source,src,100,8,2,NULL,NULL,&report)==
        R2_CI_SCHED_FEED_BLOCKED && report.feed==R2_CI_FEED_SOURCE_CHANGED &&
        s.recent_turns.id==scan && s.recent_turns.after==20 && s.recent_turns.through==20);
    assert(r2_ci_turn_scan_read(s.index,scan,&saved)==1 && saved.after==initial.after &&
        !scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id>20;"));
    int extra_maintenance=0;
    for(int i=0;i<128 && !scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=21 AND state=5;");i++) {
        assert(RECENT_STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED);
        if(report.step.lane==R2_CI_RECURRENT_MAINTENANCE && report.step.page.maintenance.acknowledged>=2)
            extra_maintenance=1;
    }
    assert(extra_maintenance);
    int64_t first_job=scalar(s.queue,"SELECT id FROM ci_job WHERE native_id=21 AND state=5;");
    int64_t first_episode=scalar(s.index,"SELECT episode FROM ci_turn_receipt WHERE native_id=21;");
    assert(first_job>0 && first_episode>0 && r2_ci_turn_scan_read(s.index,scan,&saved)==1 &&
        saved.after<saved.through && !scalar(s.index,"SELECT count(*) FROM ci_turn_scan_gap;"));
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open(&s,work,queue,index,quota)==R2_CI_PREPARE_OK);
    s.recent_turns_enabled=s.recurrent.pair_maintenance=1;
    assert(!s.recent_turns.id && RECENT_STEP()==R2_CI_SCHED_UNIT && s.recurrent.turn_scan==scan);
    assert(s.recent_turns.id==scan && s.recent_turns.after==20 && s.recent_turns.through==20);
    for(int i=0;i<128 && !scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=23 AND state=5;");i++)
        assert(RECENT_STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED);
    assert(scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=23 AND state=5;")==1 &&
        r2_ci_turn_scan_read(s.index,scan,&saved)==1 && saved.after<saved.through &&
        !scalar(s.index,"SELECT count(*) FROM ci_turn_scan_gap;"));
    for(int i=0;i<512 && (r2_ci_scheduler_has_turn_backlog(&s) ||
        !scalar(s.index,"SELECT count(*) FROM ci_turn_scan_gap WHERE native_id=22;"));i++)
        assert(RECENT_STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED);
    assert(scalar(s.queue,"SELECT count(*) FROM ci_job WHERE state=5;")==22 &&
        scalar(s.index,"SELECT count(*) FROM ci_turn_receipt;")==22 &&
        scalar(s.queue,"SELECT id FROM ci_job WHERE native_id=21;")==first_job &&
        scalar(s.index,"SELECT episode FROM ci_turn_receipt WHERE native_id=21;")==first_episode &&
        scalar(s.index,"SELECT count(*) FROM ci_turn_scan_gap WHERE native_id=22;")==1);
    r2_ci_scheduler_close(&s);
    assert(!sqlite3_close(src) && !unlink(work) && !unlink(queue) && !unlink(index) && !rmdir(dir));
#undef RECENT_STEP
}

static void recent_feed_rollover(void)
{
    char dir[]="/tmp/r2-ci-rollover-XXXXXX";assert(mkdtemp(dir));
    char work[256],queue[256],index[256];
    assert(snprintf(work,sizeof(work),"%s/work",dir)>0);
    assert(snprintf(queue,sizeof(queue),"%s/queue",dir)>0);
    assert(snprintf(index,sizeof(index),"%s/index",dir)>0);
    sqlite3 *src=NULL;assert(!sqlite3_open(":memory:",&src));
    create_fixture_log(src);
    R2EvidenceGeneration generation={0};assert(!r2_evidence_generation_ensure(src,&generation));
    size_t quota[5]={2,2,2,2,2};R2CISchedulerRuntime s={0};R2CISchedulerReport report={0};
    assert(r2_ci_scheduler_open(&s,work,queue,index,quota)==R2_CI_PREPARE_OK);
    s.recent_turns_enabled=s.recurrent.pair_maintenance=1;
#define ROLLOVER_STEP() r2_ci_scheduler_step(&s,bounds,read_source,src,100,30,2,NULL,NULL,&report)
    /* An initially empty feed establishes a boundary before a first
       conversation, rather than absorbing it into later backfill. */
    assert(ROLLOVER_STEP()==R2_CI_SCHED_UNIT && report.feed==R2_CI_FEED_IDLE);
    int64_t empty=s.recent_turns.id;assert(empty>0 && !s.recurrent.turn_scan && !s.recent_turns.after);
    sql(src,"INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'first live turn','reply');");
    s.ticks_until_feed=100;
    for(int i=0;i<32 && !scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=1;");i++)
        assert(ROLLOVER_STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED);
    assert(s.recent_turns.id==empty && s.recent_turns.after==1 && !s.recurrent.turn_scan);
    assert(scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=1;")==1);
    s.ticks_until_feed=0;
    assert(ROLLOVER_STEP()==R2_CI_SCHED_UNIT && report.feed==R2_CI_FEED_ATTACH);
    int64_t first=s.recurrent.turn_scan;assert(first>empty && s.recent_turns.id==first);
    sql(src,"WITH RECURSIVE ids(id) AS (VALUES(2) UNION ALL SELECT id+1 FROM ids WHERE id<20) "
        "INSERT INTO r2_log_events SELECT id,'b','b',id,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0 FROM ids;"
        "INSERT INTO r2_log_pending_conversations SELECT id,'later','reply' FROM r2_log_events WHERE id>1;");
    /* Finish the short historical range before another recent visit.
       The next range takes precedence in the scheduler's feed branch. */
    s.recent_turn_due=0;s.recurrent.next=R2_CI_RECURRENT_SOURCE;
    assert(ROLLOVER_STEP()==R2_CI_SCHED_UNIT && report.step.sweep_complete &&
        !s.recurrent.turn_scan && s.recent_turn_due);
    s.ticks_until_feed=0;
    assert(ROLLOVER_STEP()==R2_CI_SCHED_UNIT && report.feed==R2_CI_FEED_ATTACH);
    int64_t second=s.recurrent.turn_scan;R2CITurnScan durable={0};
    assert(second>first && s.recent_turns.id==second && s.recent_turns.after==1 &&
        s.recent_turns.through==20 && s.recent_turn_due);
    assert(r2_ci_turn_scan_read(s.index,second,&durable)==1 && durable.after==1);
    assert(ROLLOVER_STEP()==R2_CI_SCHED_UNIT && s.recent_turns.after==2);
    assert(scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=2;")==1 &&
        r2_ci_turn_scan_read(s.index,second,&durable)==1 && durable.after==1);
    /* Foreground yield and lineage rejection still cannot move the
       disposable boundary or the durable feed. */
    R2CITurnScan before=s.recent_turns;
    R2EvidenceBounds bad={0};assert(!bounds(src,&bad));
    bad.through=before.through-1;
    assert(r2_ci_scheduler_feed_attach(&s,&bad)==R2_CI_FEED_REWOUND &&
        s.recent_turns.after==before.after && s.recent_turns.id==before.id);
    for(int i=0;i<512 && r2_ci_scheduler_has_turn_backlog(&s);i++)
        assert(ROLLOVER_STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED);
    assert(scalar(s.queue,"SELECT count(*) FROM ci_job WHERE state=5;")==20 &&
        scalar(s.index,"SELECT count(*) FROM ci_turn_receipt;")==20);
    /* An explicit independent scan is not a replacement append-feed
       selection. Its supplemental lane still works, and returning to
       the older normal selection cannot duplicate a turn. */
    assert(!s.recurrent.turn_scan);
    int64_t manual=0;sql(s.index,"BEGIN IMMEDIATE;");
    assert(!r2_ci_turn_scan_begin_range_tx(s.index,&generation,19,20,&s.recurrent.maintenance.queue,&manual)
        && !r2_ci_finish(s.index,1));
    assert(!r2_ci_recurrent_attach_turn_scan(&s.recurrent,s.work,s.queue,s.index,manual));
    sql(src,"INSERT INTO r2_log_events VALUES(21,'a','a',21,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(21,'live after explicit scan','reply');");
    report=(R2CISchedulerReport){0};
    assert(r2_ci_scheduler_recent_turn(&s,bounds,read_source,src,NULL,NULL,&report)==R2_CI_SCHED_UNIT &&
        s.recent_manual && s.recent_turns.id==manual && s.recent_turns.after==21 &&
        report.recent_visited && report.recent_offered);
    s.recurrent.next=R2_CI_RECURRENT_SOURCE;s.recent_turn_due=0;
    assert(ROLLOVER_STEP()==R2_CI_SCHED_UNIT && !s.recurrent.turn_scan && s.recent_turn_due);
    s.ticks_until_feed=100;
    assert(ROLLOVER_STEP()==R2_CI_SCHED_UNIT && !s.recent_manual && s.recent_turns.id==second &&
        s.recent_turns.after==21 && scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=21;")==1);
    for(int i=0;i<128 && r2_ci_scheduler_has_turn_backlog(&s);i++)
        assert(ROLLOVER_STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED);
    assert(scalar(s.queue,"SELECT count(*) FROM ci_job WHERE state=5;")==21 &&
        scalar(s.index,"SELECT count(*) FROM ci_turn_receipt;")==21);
    r2_ci_scheduler_close(&s);
    assert(!sqlite3_close(src) && !unlink(work) && !unlink(queue) && !unlink(index) && !rmdir(dir));
#undef ROLLOVER_STEP
}

static void bounded_scheduler_pacing(void)
{
    assert(r2_ci_scheduler_pause_ms(0,1,1,0)==80);
    assert(r2_ci_scheduler_pause_ms(20,1,1,0)==80);
    assert(r2_ci_scheduler_pause_ms(21,1,1,0)==84);
    assert(r2_ci_scheduler_pause_ms(100,1,1,0)==400);
    assert(r2_ci_scheduler_pause_ms(250,1,1,0)==1000);
    assert(r2_ci_scheduler_pause_ms(UINT64_MAX,1,1,0)==1000);
    assert(r2_ci_scheduler_pause_ms(0,0,1,0)==1000);
    assert(r2_ci_scheduler_pause_ms(0,1,0,0)==1000);
    assert(r2_ci_scheduler_pause_ms(0,1,1,1)==1000);
    R2CIOptionalCount optional={0};
    assert(!r2_ci_optional_observe(&optional,0));
    assert(r2_ci_optional_observe(&optional,1)==1 && optional.visits==2 && optional.consumed==1);
    R2CISchedulerMetrics metrics={0};
    R2CISchedulerReport report={.recent_visited=1,.recent_offered=1,
        .metrics_lane=R2_CI_METRIC_RECENT,.metrics_progress=1};
    r2_ci_scheduler_metrics_record(&metrics,R2_CI_SCHED_UNIT,&report);
    report=(R2CISchedulerReport){.step={.lane=R2_CI_RECURRENT_MAINTENANCE,.status=R2_CI_RECURRENT_PROGRESS}};
    report.step.page.maintenance.acknowledged=2;
    report.step.page.maintenance.delivery_steps=1;
    report.step.page.maintenance.yielded=1;
    r2_ci_scheduler_metrics_record(&metrics,R2_CI_SCHED_UNIT,&report);
    report=(R2CISchedulerReport){.step={.lane=R2_CI_RECURRENT_SOURCE,.status=R2_CI_RECURRENT_BLOCKED}};
    r2_ci_scheduler_metrics_record(&metrics,R2_CI_SCHED_UNIT,&report);
    assert(metrics.units==3 && metrics.recent_visits==1 && metrics.recent_offers==1 &&
        metrics.acknowledged==2 && metrics.delivery==1 && metrics.yielded==1 && metrics.blocked==1 &&
        metrics.lanes[R2_CI_RECURRENT_MAINTENANCE]==1 && metrics.lanes[R2_CI_RECURRENT_SOURCE]==1);
    assert(metrics.dispatch.slot[R2_CI_METRIC_RECENT].attempts==1 &&
        metrics.dispatch.slot[R2_CI_METRIC_RECENT].progress==1 &&
        metrics.dispatch.slot[R2_CI_RECURRENT_MAINTENANCE].yielded==1 &&
        metrics.dispatch.slot[R2_CI_RECURRENT_MAINTENANCE].progress==0 &&
        metrics.dispatch.slot[R2_CI_RECURRENT_SOURCE].blocked==1);
    report=(R2CISchedulerReport){.metrics_lane=R2_CI_METRIC_FEED,.feed=R2_CI_FEED_IDLE};
    r2_ci_scheduler_metrics_record(&metrics,R2_CI_SCHED_UNIT,&report);
    report=(R2CISchedulerReport){.metrics_lane=R2_CI_METRIC_INTENT_FIRST+3,.intent_id=1};
    r2_ci_scheduler_metrics_record(&metrics,R2_CI_SCHED_UNIT,&report);
    assert(metrics.dispatch.slot[R2_CI_METRIC_FEED].attempts==1 &&
        !metrics.dispatch.slot[R2_CI_METRIC_FEED].progress &&
        metrics.dispatch.slot[R2_CI_METRIC_INTENT_FIRST+3].attempts==1 &&
        !metrics.dispatch.slot[R2_CI_METRIC_INTENT_FIRST+3].progress);
}

static void native_set_continuity(void)
{
    char dir[]="/tmp/r2-ci-native-set-XXXXXX";assert(mkdtemp(dir));
    char paths[3][256],saved[3][256],other[3][256],marker[256],pending[256];
    for(int i=0;i<3;i++) {
        assert(snprintf(paths[i],sizeof(paths[i]),"%s/role%d",dir,i)>0);
        assert(snprintf(saved[i],sizeof(saved[i]),"%s/saved%d",dir,i)>0);
        assert(snprintf(other[i],sizeof(other[i]),"%s/other%d",dir,i)>0);
    }
    assert(snprintf(marker,sizeof(marker),"%s/%s",dir,R2_CI_NATIVE_SET_MARKER)>0);
    assert(snprintf(pending,sizeof(pending),"%s/%s",dir,R2_CI_NATIVE_SET_PENDING)>0);
    int lock=open(dir,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
    assert(lock>=0 && !flock(lock,LOCK_EX|LOCK_NB));
    R2CISchedulerRuntime s={0};R2CICoordinator original={0},readback={0};
    size_t q[5]={2,2,2,2,2};
    assert(r2_ci_native_set_read(lock,&readback)==0);
    char reserved[256];assert(snprintf(reserved,sizeof(reserved),"%s/r2_memory.db-wal",dir)>0);
    assert(r2_ci_scheduler_open_native(&s,reserved,paths[1],paths[2],q,lock)==R2_CI_PREPARE_PREFLIGHT &&
        access(reserved,F_OK)!=0 && access(paths[2],F_OK)!=0);
    assert(r2_ci_scheduler_open_native(&s,paths[0],paths[1],paths[2],q,lock)==R2_CI_PREPARE_OK);
    original=s.recurrent.maintenance;
    assert(r2_ci_native_set_read(lock,&readback)==1 && r2_ci_coordinator_same(&original,&readback));
    r2_ci_scheduler_close(&s);
    for(int i=0;i<3;i++) assert(!rename(paths[i],saved[i]));
    assert(r2_ci_scheduler_open_native(&s,paths[0],paths[1],paths[2],q,lock)==R2_CI_PREPARE_PREFLIGHT);
    for(int i=0;i<3;i++) assert(access(paths[i],F_OK)!=0 && errno==ENOENT);
    assert(r2_ci_scheduler_open(&s,other[0],other[1],other[2],q)==R2_CI_PREPARE_OK);
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open_native(&s,other[0],other[1],other[2],q,lock)==R2_CI_PREPARE_PREFLIGHT);
    for(int i=0;i<3;i++) assert(!rename(saved[i],paths[i]));
    /* A complete pending witness is an exact continuation, including the
       two names left by an interruption after link and before unlink. */
    assert(!rename(marker,pending) && r2_ci_native_set_read(lock,&readback)==2);
    assert(r2_ci_scheduler_open_native(&s,paths[0],paths[1],paths[2],q,lock)==R2_CI_PREPARE_OK &&
        r2_ci_coordinator_same(&original,&s.recurrent.maintenance));
    r2_ci_scheduler_close(&s);
    assert(!link(marker,pending) && r2_ci_native_set_read(lock,&readback)==3);
    assert(r2_ci_scheduler_open_native(&s,paths[0],paths[1],paths[2],q,lock)==R2_CI_PREPARE_OK);
    r2_ci_scheduler_close(&s);
    assert(access(pending,F_OK)!=0 && r2_ci_native_set_read(lock,&readback)==1);
    assert(!rename(marker,pending));
    int fd=open(pending,O_WRONLY|O_TRUNC);assert(fd>=0 && write(fd,"partial",7)==7 && !close(fd));
    assert(r2_ci_native_set_read(lock,&readback)==-1 &&
        r2_ci_scheduler_open_native(&s,paths[0],paths[1],paths[2],q,lock)==R2_CI_PREPARE_PREFLIGHT);
    struct stat st;assert(!stat(pending,&st) && st.st_size==7 && access(marker,F_OK)!=0);
    assert(!unlink(pending));
    for(int i=0;i<3;i++) assert(!unlink(paths[i]) && !unlink(other[i]));
    assert(!close(lock) && !rmdir(dir));
}

static int fixed_source_bounds(void *ctx,R2EvidenceBounds *out)
{
    if(!ctx) return -1;
    *out=*(const R2EvidenceBounds *)ctx;
    return 0;
}

static void external_store_ownership(void)
{
    char root[]="/tmp/r2-ci-lock-root-XXXXXX",other[]="/tmp/r2-ci-lock-other-XXXXXX";
    char derived[]="/tmp/r2-ci-lock-derived-XXXXXX";
    assert(mkdtemp(root) && mkdtemp(other) && mkdtemp(derived));
    char paths[3][256];
    for(int i=0;i<3;i++) assert(snprintf(paths[i],sizeof(paths[i]),"%s/role%d",derived,i)>0);
    int a=open(root,O_RDONLY|O_DIRECTORY),b=open(other,O_RDONLY|O_DIRECTORY);
    assert(a>=0 && b>=0 && !flock(a,LOCK_EX|LOCK_NB) && !flock(b,LOCK_EX|LOCK_NB));
    R2CISchedulerRuntime first={0},second={0};
    size_t q[5]={2,2,2,2,2};
    assert(r2_ci_scheduler_open_native(&first,paths[0],paths[1],paths[2],q,a)==R2_CI_PREPARE_OK);
    assert(first.derived_locks.count==1);
    R2EvidenceBounds source={.owner=R2_EVIDENCE_LIFE_LOG,.through=12};
    memset(source.generation.bytes,7,16);
    int64_t scan=0;
    assert(r2_ci_turn_feed_select_bound(first.queue,first.index,&first.recurrent.maintenance,&source,&scan)==R2_CI_FEED_ATTACH);
    assert(scan>0);
    assert(r2_ci_scheduler_open_native(&second,paths[0],paths[1],paths[2],q,b)==R2_CI_PREPARE_PREFLIGHT);
    assert(!second.ready && !second.derived_locks.count);
    assert(r2_ci_native_set_read(b,&(R2CICoordinator){0})==0);
    int probe=open(derived,O_RDONLY|O_DIRECTORY);
    assert(probe>=0 && flock(probe,LOCK_EX|LOCK_NB)==-1 && errno==EWOULDBLOCK);
    r2_ci_scheduler_close(&first);
    assert(!flock(probe,LOCK_EX|LOCK_NB));
    assert(!close(probe));
    /* A sequential attach from another native generation or a rewind
       must fail before publishing a witness, even with no prior marker. */
    R2EvidenceBounds foreign=source;
    foreign.generation.bytes[0]^=1;
    assert(r2_ci_scheduler_open_native_bound(&second,paths[0],paths[1],paths[2],q,b,
        fixed_source_bounds,&foreign)==R2_CI_PREPARE_PREFLIGHT);
    foreign=source;foreign.through=11;
    assert(r2_ci_scheduler_open_native_bound(&second,paths[0],paths[1],paths[2],q,b,
        fixed_source_bounds,&foreign)==R2_CI_PREPARE_PREFLIGHT);
    assert(r2_ci_scheduler_open_native_bound(&second,paths[0],paths[1],paths[2],q,b,
        fixed_source_bounds,NULL)==R2_CI_PREPARE_PREFLIGHT);
    assert(r2_ci_native_set_read(b,&(R2CICoordinator){0})==0);
    /* A normal restart of the same native root can reacquire the lease
       and preserve the original selected scan with a later high-water. */
    source.through=13;
    assert(r2_ci_scheduler_open_native_bound(&first,paths[0],paths[1],paths[2],q,a,
        fixed_source_bounds,&source)==R2_CI_PREPARE_OK);
    assert(r2_ci_turn_feed_select_bound(first.queue,first.index,&first.recurrent.maintenance,&source,&scan)==R2_CI_FEED_ATTACH);
    assert(scan>0 && scalar(first.index,"SELECT count(*) FROM ci_turn_scan;")==1);
    r2_ci_scheduler_close(&first);
    for(int i=0;i<3;i++) assert(!unlink(paths[i]));
    assert(!unlinkat(a,R2_CI_NATIVE_SET_MARKER,0));
    assert(!close(a) && !close(b) && !rmdir(root) && !rmdir(other) && !rmdir(derived));
}

int main(void)
{
    external_store_ownership();
    native_set_continuity();
    bounded_scheduler_pacing();
    recent_feed_rollover();
    recent_turns_during_backfill();
    char dir[]="/tmp/r2-ci-scheduler-XXXXXX";assert(mkdtemp(dir));
    char work[256],queue[256],index[256],alias[256];
    assert(snprintf(work,sizeof(work),"%s/work",dir)>0);
    assert(snprintf(queue,sizeof(queue),"%s/queue",dir)>0);
    assert(snprintf(index,sizeof(index),"%s/index",dir)>0);
    assert(snprintf(alias,sizeof(alias),"%s/alias",dir)>0);
    sqlite3 *src=NULL,*empty=NULL;assert(!sqlite3_open(":memory:",&src));
    assert(!sqlite3_open(work,&empty) && !sqlite3_close(empty) && !link(work,alias));
    size_t q[5]={2,2,2,2,2};R2CISchedulerRuntime s={0};
    assert(r2_ci_scheduler_open(&s,work,alias,index,q)==R2_CI_PREPARE_PREFLIGHT && !s.ready && !s.work);
    assert(access(index,F_OK)!=0 && errno==ENOENT);
    assert(!unlink(alias));
    /* Aliased sidecar names, nonregular files and parent symlinks fail
       without creating the other two paths. */
    char sidecar[280],linked_parent[256],linked_queue[280];
    assert(snprintf(sidecar,sizeof(sidecar),"%s-wal",work)>0);
    assert(r2_ci_scheduler_open(&s,work,sidecar,index,q)==R2_CI_PREPARE_PREFLIGHT);
    assert(access(sidecar,F_OK)!=0 && access(index,F_OK)!=0);
    assert(!symlink(work,queue));
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_PREFLIGHT && !unlink(queue));
    assert(!mkfifo(queue,0600));
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_PREFLIGHT && !unlink(queue));
    assert(snprintf(linked_parent,sizeof(linked_parent),"%s/linked",dir)>0 &&
        !symlink(dir,linked_parent));
    assert(snprintf(linked_queue,sizeof(linked_queue),"%s/queue",linked_parent)>0);
    assert(r2_ci_scheduler_open(&s,work,linked_queue,index,q)==R2_CI_PREPARE_PREFLIGHT &&
        !unlink(linked_parent) && access(index,F_OK)!=0);
    int orphan=open(sidecar,O_WRONLY|O_CREAT|O_EXCL,0600);assert(orphan>=0 && !close(orphan));
    assert(!unlink(work));
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_PREFLIGHT &&
        access(work,F_OK)!=0 && access(queue,F_OK)!=0 && access(index,F_OK)!=0 && !unlink(sidecar));
    /* Wrong role or nonempty legacy data must not create any new path. */
    assert(!sqlite3_open(work,&empty));sql(empty,"CREATE TABLE memories(id INTEGER PRIMARY KEY);");
    assert(!sqlite3_close(empty));
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_PREFLIGHT &&
        access(queue,F_OK)!=0 && access(index,F_OK)!=0);
    assert(!sqlite3_open_v2(work,&empty,SQLITE_OPEN_READONLY,NULL) &&
        scalar(empty,"SELECT count(*) FROM memories;")==0 && !sqlite3_close(empty) && !unlink(work));
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK && s.ready);
    assert(scalar(s.work,"PRAGMA foreign_keys;")==1 && scalar(s.queue,"PRAGMA foreign_keys;")==1);
    R2CICoordinator established=s.recurrent.maintenance;
    assert(r2_ci_runtime_set_check(s.work,s.queue,s.index)==1 &&
        scalar(s.index,"SELECT count(*) FROM ci_runtime_set_v1;")==1);
    r2_ci_scheduler_close(&s);
    /* Even without any native work yet, the initialized set is no longer
       equivalent to a new workspace or queue with compatible targets. */
    assert(!rename(work,alias));
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_PREFLIGHT &&
        access(work,F_OK)!=0 && errno==ENOENT);
    assert(!rename(alias,work));
    assert(!sqlite3_open(work,&empty));
    sql(empty,"UPDATE ci_workspace_meta SET store=randomblob(16);");
    assert(!sqlite3_close(empty));
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_PREFLIGHT && !s.ready);
    assert(!sqlite3_open(work,&empty));
    set_identity(empty,"UPDATE ci_workspace_meta SET store=?1;",&established.workspace);
    assert(!sqlite3_close(empty));
    assert(!rename(queue,alias));
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_PREFLIGHT &&
        access(queue,F_OK)!=0 && errno==ENOENT);
    assert(!rename(alias,queue));
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK &&
        r2_ci_coordinator_same(&established,&s.recurrent.maintenance));
    create_fixture_log(src);
    sql(src,"INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'one','reply'),(2,'two','reply');");
    R2EvidenceGeneration generation={0};assert(!r2_evidence_generation_ensure(src,&generation));
    R2CISchedulerReport report={0};int stop=1;
    SchedulerSource source={.db=src};
#define STEP() r2_ci_scheduler_step(&s,scheduler_bounds,scheduler_read,&source,100,3,2,yield_now,&stop,&report)
    assert(STEP()==R2_CI_SCHED_YIELDED && !s.ticks_until_feed && !s.recurrent.turn_scan);
    int feed_stop=2,feed_index_writes=sqlite3_total_changes(s.index),feed_queue_writes=sqlite3_total_changes(s.queue);
    assert(r2_ci_scheduler_step(&s,scheduler_bounds,scheduler_read,&source,100,3,2,yield_on_check,&feed_stop,&report)==
        R2_CI_SCHED_YIELDED && !s.ticks_until_feed && !s.recurrent.turn_scan &&
        sqlite3_total_changes(s.index)==feed_index_writes && sqlite3_total_changes(s.queue)==feed_queue_writes);
    stop=0;assert(STEP()==R2_CI_SCHED_UNIT && report.feed==R2_CI_FEED_ATTACH && s.recurrent.turn_scan>0);
    int64_t scan=s.recurrent.turn_scan;
    int source_changes=sqlite3_total_changes(src),seen=0;
    for(int i=0;i<24 && !seen;i++) {
        assert(STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED && report.step.status!=R2_CI_RECURRENT_BLOCKED);
        if(report.step.lane==R2_CI_RECURRENT_SOURCE) seen=1;
    }
    assert(seen && s.recurrent.turn_scan==scan);
    R2CITurnScan cursor={0};assert(r2_ci_turn_scan_read(s.index,scan,&cursor)==1 && cursor.after==1);
    int64_t original_job=scalar(s.queue,"SELECT id FROM ci_job WHERE native_id=1;");
    R2EvidenceGeneration original_queue=s.recurrent.maintenance.queue;
    r2_ci_scheduler_close(&s);assert(!s.ready&&!s.work&&!s.queue&&!s.index);

    /* Keep a live feed cursor and its pending job while the queue file is
       temporarily away. Startup must not silently start a new lineage. */
    assert(original_job>0 && !rename(queue,alias));
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_PREFLIGHT && !s.ready);
    /* Read-only preflight now rejects the missing queue before any
       empty replacement path is created. */
    assert(access(queue,F_OK)!=0 && errno==ENOENT);
    assert(!rename(alias,queue));
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK);
    assert(!memcmp(original_queue.bytes,s.recurrent.maintenance.queue.bytes,16));
    assert(scalar(s.queue,"SELECT id FROM ci_job WHERE native_id=1;")==original_job);
    assert(scalar(s.index,"SELECT count(*) FROM ci_turn_feed;")==1);
    /* A pending job keeps the slice eligible even before the historical
       scan is reattached. A foreground arrival between paired units
       leaves consolidation for the next visit. */
    assert(!s.recurrent.turn_scan && r2_ci_scheduler_has_turn_backlog(&s));
    assert(STEP()==R2_CI_SCHED_UNIT && report.feed==R2_CI_FEED_ATTACH && s.recurrent.turn_scan==scan);
    s.recurrent.pair_maintenance=1;
    int between_units=6;
    assert(r2_ci_scheduler_step(&s,scheduler_bounds,scheduler_read,&source,100,3,2,
        yield_on_check,&between_units,&report)>=0 &&
        report.step.lane==R2_CI_RECURRENT_MAINTENANCE &&
        report.step.page.maintenance.attempted==1 && report.step.page.maintenance.yielded &&
        scalar(s.queue,"SELECT count(*) FROM ci_job WHERE state=1;")==1);
    s.recurrent.next=R2_CI_RECURRENT_MAINTENANCE;
    assert(STEP()==R2_CI_SCHED_UNIT && report.step.status==R2_CI_RECURRENT_PROGRESS &&
        report.step.page.maintenance.attempted==2 && report.step.page.maintenance.acknowledged==1);
    s.recurrent.pair_maintenance=0;
    int queue_only=0;
    for(int i=0;i<160;i++) {
        assert(STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED && report.step.status!=R2_CI_RECURRENT_BLOCKED);
        if(!s.recurrent.turn_scan) {
            if(scalar(s.queue,"SELECT count(*) FROM ci_job WHERE state=5;")==2) break;
            assert(r2_ci_scheduler_has_turn_backlog(&s));
            queue_only=1;
        }
        assert(i<159);
    }
    assert(queue_only && !r2_ci_scheduler_has_turn_backlog(&s));
    assert(scalar(s.index,"SELECT count(*) FROM ci_episode;")==2);
    assert(sqlite3_total_changes(src)==source_changes);
    /* Keep the real turn feed backlogged while the maintenance lanes
     * rotate. This measures scheduling opportunities, independent of
     * wall-clock jitter or model speed. */
    sql(src,"WITH RECURSIVE ids(id) AS (VALUES(3) UNION ALL SELECT id+1 FROM ids WHERE id<512) "
        "INSERT INTO r2_log_events SELECT id,'b','b',id,1,'conversation','conversation_turn','turn',NULL,"
        "'r2_talk',NULL,0 FROM ids;"
        "INSERT INTO r2_log_pending_conversations SELECT id,'later turn','reply' FROM r2_log_events WHERE id>=3;");
    source_changes=sqlite3_total_changes(src);
    assert(!r2_ci_scheduler_enable_reasoning(&s));
    unsigned visits=0;int attempts=0;
    for(;attempts<256 && visits<24;attempts++) {
        assert(STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED);
        if(report.intent_lane) assert(report.intent_lane==visits++%6+1);
    }
    assert(visits==24 && sqlite3_total_changes(src)==source_changes);
    int64_t episodes=scalar(s.index,"SELECT count(*) FROM ci_episode;");
    assert(episodes>2 && episodes<512);
    printf("Native feed backlog: %u intent visits in %d scheduler calls, %" PRId64 " episodes.\n",
        visits,attempts,episodes);
    /* Keep an active cue while native turns are arriving. A correction
     * must reach the same episode through refresh and consolidation. */
    R2EvidenceKey cue={generation,R2_EVIDENCE_LIFE_LOG,1};
    R2CIRevision original={0};R2CIWorkspace workspace={0};
    int64_t original_episode=0,activation=0;
    assert(r2_ci_revision_read(s.index,&cue,&original)==1 &&
        r2_ci_receipt_read(s.index,&original,&original_episode)==1);
    assert(!r2_ci_workspace_load(s.work,&workspace) &&
        !r2_ci_workspace_activate(&workspace,s.index,&original,R2_CI_FOCUS_DIALOGUE,&activation) &&
        !r2_ci_workspace_checkpoint(s.work,&workspace));
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='corrected under load' WHERE event_id=1;");
    /* Fail at the actual queue commit boundary, after the scheduler
     * has written a destination receipt. A new scheduler must recover
     * the original claim while the feed and healthy jobs remain active. */
    sql(s.queue,"CREATE TEMP TRIGGER fail_ack BEFORE UPDATE ON main.ci_job "
        "WHEN old.native_id=100 AND new.state=5 BEGIN SELECT RAISE(ABORT,'injected ack failure'); END;");
    sql(s.index,"CREATE TEMP TRIGGER fail_receipt BEFORE INSERT ON main.ci_turn_receipt "
        "WHEN new.native_id=45 BEGIN SELECT RAISE(ABORT,'injected receipt failure'); END;");
    int64_t interrupted_job=0,committed_episode=0;
    int rolled_back=0,saw_deferred=0,edit_after_outage=0;
    unsigned consolidation_visits=0,last_outage_visit=0;
    sqlite3 *competing_queue=NULL;
    assert(!sqlite3_open(queue,&competing_queue));
    int competed=0,unavailable_steps=0;
    /* Continue through the original high-water and a second range
     * while new native turns arrive. Restart twice under backlog.
     * Foreground yields may not consume work. */
    const int total=528;
    int changes=0,last_scan=0,restarted_initial=0,restarted_append=0;
    for(int i=0;i<25000;i++) {
        if(i<16*137 && i%137==0) {
            char append[512];
            int id=513+i/137;
            assert(snprintf(append,sizeof(append),
                "INSERT INTO r2_log_events VALUES(%d,'c','c',%d,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
                "INSERT INTO r2_log_pending_conversations VALUES(%d,'arrived while backlogged','reply');",id,id,id)>0);
            sql(src,append);
            changes=sqlite3_total_changes(src);
        }
        int append_scan=!restarted_append && i>=16*137 && i%8==0 &&
            scalar(s.index,"SELECT count(*) FROM ci_turn_scan WHERE id=(SELECT scan_id FROM ci_turn_feed) "
                "AND through_id=528 AND after_id>512 AND done=0;");
        int initial_restart=!restarted_initial && interrupted_job>0 && !append_scan;
        if(initial_restart || append_scan) {
            if(initial_restart) {
                R2CIJob interrupted={0};
                assert(interrupted_job>0 && r2_ci_job_read(s.queue,interrupted_job,&interrupted)==1 &&
                    interrupted.state==R2_CI_JOB_CLAIMED && interrupted.attempt==1 &&
                    r2_ci_receipt_read(s.index,&interrupted.input,&committed_episode)==1);
                restarted_initial=1;
            }
            int64_t before=scalar(s.index,"SELECT scan_id FROM ci_turn_feed;");
            R2CITurnScan prior={0},reopened={0};
            assert(r2_ci_turn_scan_read(s.index,before,&prior)==1 && !prior.done);
            r2_ci_scheduler_close(&s);
            assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK &&
                !r2_ci_scheduler_enable_reasoning(&s));
            assert(scalar(s.index,"SELECT scan_id FROM ci_turn_feed;")==before &&
                r2_ci_turn_scan_read(s.index,before,&reopened)==1 && reopened.after==prior.after &&
                reopened.through==prior.through && !reopened.done);
            if(append_scan) restarted_append=1;
        }
        if(i%19==0) {
            stop=1;
            unsigned feed=s.ticks_until_feed,intent=s.ticks_until_intent;
            int64_t active=s.recurrent.turn_scan;
            assert(STEP()==R2_CI_SCHED_YIELDED && s.ticks_until_feed==feed &&
                s.ticks_until_intent==intent && s.recurrent.turn_scan==active);
            stop=0;
        }
        int compete=!competed && i>400 && s.recurrent.next==R2_CI_RECURRENT_MAINTENANCE &&
            s.recurrent.maintenance.next_lane==R2_CI_LANE_CONSOLIDATION &&
            !s.recurrent.maintenance.replay_first && s.ticks_until_intent;
        if(compete) sql(competing_queue,"BEGIN IMMEDIATE;");
        source.fail_history=i>=220 && i<320;
        source.fail_exact=s.recurrent.next==R2_CI_RECURRENT_MAINTENANCE &&
            s.recurrent.maintenance.next_lane==R2_CI_LANE_CONSOLIDATION && s.ticks_until_intent;
        R2CITurnScan before_outage={0};
        int reads_before=source.unavailable;
        if(source.fail_history && s.recurrent.turn_scan)
            assert(r2_ci_turn_scan_read(s.index,s.recurrent.turn_scan,&before_outage)==1);
        assert(STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED);
        if(source.unavailable!=reads_before) {
            R2CITurnScan unchanged={0};
            assert(report.step.lane==R2_CI_RECURRENT_SOURCE && report.step.status==R2_CI_RECURRENT_BLOCKED &&
                s.recurrent.turn_scan>0 && r2_ci_turn_scan_read(s.index,s.recurrent.turn_scan,&unchanged)==1 &&
                unchanged.after==before_outage.after && unchanged.through==before_outage.through);
            unavailable_steps++;
        }
        if(compete) {
            sql(competing_queue,"ROLLBACK;");
            assert(report.step.lane==R2_CI_RECURRENT_MAINTENANCE &&
                report.step.status==R2_CI_RECURRENT_BLOCKED && report.step.page.maintenance.failed_job>0);
            competed=1;
        }
        if(!restarted_initial && report.step.lane==R2_CI_RECURRENT_MAINTENANCE &&
            report.step.page.maintenance.failed_job) {
            int64_t failed=report.step.page.maintenance.failed_job;
            R2CIJob state={0};
            assert(r2_ci_job_read(s.queue,failed,&state)==1);
            if(state.input.key.id==100) interrupted_job=failed;
            if(state.input.key.id==45) {
                int64_t absent=0;
                assert(!rolled_back && state.state==R2_CI_JOB_DEFERRED && state.attempt==1 &&
                    r2_ci_receipt_read(s.index,&state.input,&absent)==0 && !absent);
                rolled_back=1;
                sql(s.index,"DROP TRIGGER temp.fail_receipt;");
            }
        }
        if(report.step.lane==R2_CI_RECURRENT_MAINTENANCE &&
            s.recurrent.maintenance.next_lane==R2_CI_LANE_DELIVERY) consolidation_visits++;
        if(report.step.lane==R2_CI_RECURRENT_MAINTENANCE && report.step.page.maintenance.deferred &&
            source.edited_outage && !edit_after_outage) {
            assert(scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=56 AND state=3 AND attempt=1;")==1);
            assert(r2_ci_turn_scan_read(s.index,s.recurrent.turn_scan,&cursor)==1 && cursor.after>56);
            sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='corrected during exact outage' WHERE event_id=56;");
            changes=sqlite3_total_changes(src);
            edit_after_outage=1;
        } else if(report.step.lane==R2_CI_RECURRENT_MAINTENANCE && report.step.page.maintenance.deferred) {
            R2CIJob deferred={0};
            int64_t id=scalar(s.queue,"SELECT id FROM ci_job WHERE native_id=34;");
            assert(source.exact_outages==++saw_deferred &&
                r2_ci_job_read(s.queue,id,&deferred)==1 && deferred.state==R2_CI_JOB_DEFERRED &&
                deferred.attempt==saw_deferred);
            if(saw_deferred>=3) assert(consolidation_visits-last_outage_visit>=R2_CI_DEFERRED_INTERVAL);
            last_outage_visit=consolidation_visits;
        }
        if(i%32==0 && !s.recurrent.turn_scan &&
            scalar(s.queue,"SELECT count(*) FROM ci_job WHERE state=5;")==total+1) {
            last_scan=i+1;
            break;
        }
    }
    assert(last_scan && restarted_initial && restarted_append && competed && unavailable_steps>0 &&
        saw_deferred==3 && rolled_back && edit_after_outage && scalar(s.queue,
        "SELECT count(*) FROM ci_job WHERE state=5 AND ((native_id=34 AND attempt=4) OR (native_id=45 AND attempt=2));")==2 &&
        !sqlite3_close(competing_queue) &&
        sqlite3_total_changes(src)==changes);
    R2CIJob replayed={0};R2CIRevision corrected={0};int64_t corrected_episode=0;
    assert(r2_ci_job_read(s.queue,interrupted_job,&replayed)==1 &&
        replayed.state==R2_CI_JOB_ACKED && replayed.attempt==1 && replayed.episode==committed_episode);
    assert(r2_ci_revision_read(s.index,&cue,&corrected)==1 && corrected.revision==original.revision+1 &&
        r2_ci_receipt_read(s.index,&corrected,&corrected_episode)==1 && corrected_episode==original_episode);
    assert(scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=56 AND "
        "((revision=1 AND state=4 AND attempt=2) OR (revision=2 AND state=5 AND attempt=1));")==2 &&
        scalar(s.index,"SELECT count(*) FROM ci_turn_receipt WHERE native_id=56 AND revision=2;")==1 &&
        scalar(s.index,"SELECT count(*) FROM ci_turn_receipt WHERE native_id=56;")==1);
    assert(!scalar(s.queue,"SELECT count(*) FROM pragma_foreign_key_check;") &&
        !scalar(s.work,"SELECT count(*) FROM pragma_foreign_key_check;"));
    assert(scalar(s.index,"SELECT count(*) FROM ci_episode;")==total &&
        scalar(s.index,"SELECT after_id FROM ci_turn_scan WHERE id=(SELECT scan_id FROM ci_turn_feed);")==total &&
        !scalar(s.index,"SELECT count(*) FROM pragma_foreign_key_check;"));
    assert(scalar(s.index,"SELECT COUNT(DISTINCT native_id) FROM ci_episode e "
        "JOIN ci_ref a ON a.id=e.anchor_ref WHERE native_id BETWEEN 1 AND 528;")==total);
    printf("Sustained feed: %d turns acknowledged in %d scheduler calls after the first sample.\n",total,last_scan);
    /* A restoration can temporarily expose conflicting representations
       after the append cursor has passed both queued revisions. */
    R2EvidenceKey conflict={generation,R2_EVIDENCE_LIFE_LOG,56};
    R2CITurnBridge first={0},second={0};
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='queued correction one' WHERE event_id=56;");
    assert(r2_ci_turn_publish(s.queue,s.index,&conflict,read_source,src,&first)==R2_CI_TURN_OK);
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='queued correction two' WHERE event_id=56;");
    assert(r2_ci_turn_publish(s.queue,s.index,&conflict,read_source,src,&second)==R2_CI_TURN_OK &&
        second.job!=first.job && second.receipt.revision==first.receipt.revision+1);
    sql(src,"INSERT INTO r2_log_conversations VALUES(1,56,'later turn','different archived reply');");
    for(int i=0;i<256 && scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=56 AND state=3;")<2;i++)
        assert(STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED);
    assert(scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=56 AND state=3;")==2 &&
        scalar(s.index,"SELECT count(*) FROM ci_turn_receipt WHERE native_id=56;")==1);
    r2_ci_scheduler_close(&s);
    sql(src,"UPDATE r2_log_conversations SET assistant_text='queued correction two' WHERE event_id=56;");
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK);
    for(int i=0;i<512 && (scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=56 AND state=5;")<2 ||
        scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=56 AND state IN(1,2,3);"));i++)
        assert(STEP()>=0 && report.status!=R2_CI_SCHED_FEED_BLOCKED);
    assert(scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=56 AND state=5;")==2 &&
        scalar(s.queue,"SELECT count(*) FROM ci_job WHERE native_id=56 AND state=4;")==3 &&
        scalar(s.index,"SELECT count(*) FROM ci_turn_receipt WHERE native_id=56;")==2 &&
        scalar(s.index,"SELECT count(DISTINCT episode) FROM ci_turn_receipt WHERE native_id=56;")==1 &&
        scalar(s.index,"SELECT count(*) FROM ci_episode;")==total);
    candidate_rounds(&s,src,generation);
    repair_historical_gap(&s,src,work,queue,index,q);
    recover_owned_claim(&s,src,generation,dir,work,queue,index,q);
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK);
    repair_oversized_turn(&s,src,work,queue,index,q,&generation);
    r2_ci_scheduler_close(&s);r2_ci_scheduler_close(&s);
    assert(!sqlite3_close(src) && !unlink(work) && !unlink(queue) && !unlink(index) && !rmdir(dir));
    puts("Native cognitive scheduler lifecycle fixture passed.");return 0;
}
