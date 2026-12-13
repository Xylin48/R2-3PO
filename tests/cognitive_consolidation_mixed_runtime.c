#define _POSIX_C_SOURCE 200809L
/* Native component-scale fixture, not the R2 process or V40 acceptance.
 * The test chooses the interleaving and calls real scanner, registry,
 * revision, queue and episode APIs. It does not test production scheduling
 * policy, model inference, foreground latency or the active workspace.
 * --coordinator exercises real two-lane maintenance and thread delivery;
 * admissions are still fixture-directed, not the full R2 scheduler. */
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_consolidation.h"
#include "r2_ci_registry.h"
#include "r2_ci_turn_scan.h"
#include "r2_ci_coordinator.h"
#include <assert.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

enum { HISTORY=4096, BATCH=128, APPENDS_PER_BATCH=4, FOREGROUND=HISTORY/BATCH,
    APPENDED=FOREGROUND*APPENDS_PER_BATCH, TOTAL=HISTORY+APPENDED+FOREGROUND, CORRECTIONS=3 };
typedef struct {
    sqlite3 *native,*source,*queue,*index;
    R2EvidenceGeneration generation,token,target;
    char source_path[256],queue_path[256],index_path[256];
    int64_t reads,last_job;
    int coordinated;
    sqlite3 *work;
    char work_path[256];
    R2CICoordinator coordinator;
    size_t ticks,units,delivery,acks;
} Fixture;

static void sql(sqlite3 *db,const char *s)
{
    char *error=NULL;int rc=sqlite3_exec(db,s,NULL,NULL,&error);
    if(rc!=SQLITE_OK) fprintf(stderr,"SQLite: %s\n",error?error:"unknown");
    sqlite3_free(error);assert(rc==SQLITE_OK);
}
static int64_t scalar(sqlite3 *db,const char *s)
{int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static double now_seconds(void)
{
    struct timespec ts={0};assert(!clock_gettime(CLOCK_MONOTONIC,&ts));
    return (double)ts.tv_sec+(double)ts.tv_nsec/1000000000.0;
}
static void path(char *out,size_t size,const char *dir,const char *name)
{int n=snprintf(out,size,"%s/%s",dir,name);assert(n>0 && (size_t)n<size);}
static void wal(sqlite3 *db)
{sql(db,"PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA busy_timeout=5000;");}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=ctx;++f->reads;
    return r2_evidence_read_scoped_sqlite(f->source,owner,after,through,limit,out);
}
static void append_turns(Fixture *f,int64_t first,int count)
{
    assert(count>0);sql(f->native,"BEGIN IMMEDIATE;");
    sqlite3_stmt *event=NULL,*turn=NULL;
    assert(sqlite3_prepare_v2(f->native,"INSERT INTO r2_log_events VALUES(?1,'a','a',?1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);",-1,&event,NULL)==SQLITE_OK);
    assert(sqlite3_prepare_v2(f->native,"INSERT INTO r2_log_pending_conversations VALUES(?1,printf('original experience %lld',?1),'original reply');",-1,&turn,NULL)==SQLITE_OK);
    for(int i=0;i<count;i++) {
        int64_t id=first+i;
        assert(sqlite3_bind_int64(event,1,id)==SQLITE_OK && sqlite3_step(event)==SQLITE_DONE && sqlite3_reset(event)==SQLITE_OK);
        assert(sqlite3_bind_int64(turn,1,id)==SQLITE_OK && sqlite3_step(turn)==SQLITE_DONE && sqlite3_reset(turn)==SQLITE_OK);
    }
    assert(sqlite3_finalize(event)==SQLITE_OK && sqlite3_finalize(turn)==SQLITE_OK);
    sql(f->native,"COMMIT;");
}
static void open_derived(Fixture *f)
{
    assert(!sqlite3_open(f->index_path,&f->index) && !sqlite3_open(f->queue_path,&f->queue));
    wal(f->index);wal(f->queue);
    assert(!r2_ci_init(f->index) && !r2_ci_revision_init(f->index) && !r2_ci_registry_init(f->index) &&
        !r2_ci_consolidation_init(f->index) && !r2_ci_turn_scan_init(f->index) && !r2_ci_queue_init(f->queue,f->index));
    R2EvidenceGeneration q={0},t={0};assert(!r2_ci_queue_token(f->queue,&q,&t));
    if(r2_evidence_generation_valid(&f->token)) {
        assert(!memcmp(q.bytes,f->token.bytes,16) && !memcmp(t.bytes,f->target.bytes,16));
    } else {f->token=q;f->target=t;}
    if(f->coordinated) {
        assert(!r2_ci_delivery_init(f->index) && !sqlite3_open(f->work_path,&f->work));wal(f->work);
        size_t quota[5]={1,1,1,1,1};
        assert(!r2_ci_workspace_db_init(f->work,quota) && !r2_ci_thread_init(f->work) &&
            !r2_ci_thread_reconcile_init(f->work) && !r2_ci_delivery_workspace_init(f->work,f->index));
        R2CICoordinator actual={0};assert(!r2_ci_coordinator_init(&actual,f->work,f->queue,f->index));
        if(r2_evidence_generation_valid(&f->coordinator.workspace)) assert(r2_ci_coordinator_same(&f->coordinator,&actual));
        f->coordinator=actual;
    }
}
static int64_t publish(Fixture *f,const R2EvidenceKey *key)
{
    R2CIRegistryOwner owner={0};R2CIRevision r={0};R2EvidenceScopedPage p={0};R2CIResolution observed=R2_CI_NOT_REQUESTED;
    assert(!r2_ci_registry_probe_bound(f->index,R2_EVIDENCE_LIFE_LOG,reader,f,r2_ci_target_bound,&f->target,&owner) &&
        owner.status==R2_CI_RESOLVED && !memcmp(owner.last_generation.bytes,key->generation.bytes,16));
    assert(!r2_ci_revision_refresh_bound(f->index,key,reader,f,r2_ci_target_bound,&f->target,&r,&p) &&
        r.status==R2_CI_RESOLVED && p.page.count==1 && r2_ci_turn_valid(p.page.records));
    r2_evidence_scoped_release(&p);
    assert(!r2_ci_registry_dependencies(f->index,&r,1,&observed) && observed==R2_CI_RESOLVED);
    int64_t job=0;assert(!r2_ci_job_enqueue_bound(f->queue,&f->token,&f->target,&r,&job) && job>0);
    return job;
}
static int visit(sqlite3 *index,const R2EvidenceScopedPage *turn,void *context)
{
    Fixture *f=context;assert(index==f->index && turn->page.count==1 && r2_ci_turn_valid(turn->page.records));
    R2EvidenceKey key={turn->generation,R2_EVIDENCE_LIFE_LOG,turn->page.records[0].id};
    f->last_job=publish(f,&key);return 0;
}
static int64_t scan_range(Fixture *f,int64_t after,int64_t through)
{
    int64_t id=0;sql(f->index,"BEGIN IMMEDIATE;");
    assert(r2_ci_target_bound(f->index,&f->target) &&
        !r2_ci_turn_scan_begin_range_tx(f->index,&f->generation,after,through,&f->token,&id) &&
        r2_ci_target_bound(f->index,&f->target) && !r2_ci_finish(f->index,1));
    return id;
}
static int64_t scan_step(Fixture *f,int64_t scan,int done,int64_t event)
{
    f->last_job=0;
    assert(r2_ci_turn_scan_step_mode(f->index,scan,&f->token,reader,f,visit,f,r2_ci_target_bound,&f->target)==done && f->last_job>0);
    R2CITurnScan s={0};R2CIJob job={0};
    assert(r2_ci_turn_scan_read(f->index,scan,&s)==1 && s.after==event && s.done==done &&
        r2_ci_job_read(f->queue,f->last_job,&job)==1 && job.input.key.id==event);
    return f->last_job;
}
static R2CITick tick(Fixture *f,size_t budget)
{
    R2CITick t={0};assert(!r2_ci_coordinator_tick(&f->coordinator,f->work,f->queue,f->index,reader,f,budget,NULL,NULL,&t));
    assert(t.attempted<=budget && !t.deferred && !t.superseded);
    ++f->ticks;f->units+=t.attempted;f->delivery+=t.delivery_steps;f->acks+=t.acknowledged;
    return t;
}
static void drain(Fixture *f)
{
    for(int i=0;i<TOTAL*4;i++) {
        R2CITick t=tick(f,R2_CI_TICK_MAX);assert(!t.blocked);
        if(t.idle==3) {
            assert(!scalar(f->queue,"SELECT count(*) FROM ci_job WHERE state<>5;") &&
                scalar(f->work,"SELECT active FROM ci_delivery;")==0 &&
                scalar(f->work,"SELECT done FROM ci_delivery;")==scalar(f->index,"SELECT COALESCE(max(id),0) FROM ci_change;"));
            return;
        }
    }
    assert(!"coordinator failed to drain within fixture bound");
}
static void interrupt_ack(Fixture *f,int64_t id)
{
    char *sqltext=sqlite3_mprintf("CREATE TEMP TRIGGER block_ack BEFORE UPDATE ON main.ci_job WHEN new.id=%lld AND new.state=5 BEGIN SELECT RAISE(ABORT,'fixture'); END;",(long long)id);
    assert(sqltext);sql(f->queue,sqltext);sqlite3_free(sqltext);
    R2CITick t=tick(f,R2_CI_TICK_MAX);
    assert(t.blocked==R2_CI_LANE_CONSOLIDATION && t.failed_job==id);
    R2CIJob old={0};int64_t episode=0;
    assert(r2_ci_job_read(f->queue,id,&old)==1 && old.state==R2_CI_JOB_CLAIMED &&
        r2_ci_receipt_read_bound(f->index,&f->target,&old.input,&episode)==1 && episode>0);
    assert(!sqlite3_close(f->work) && !sqlite3_close(f->queue) && !sqlite3_close(f->index));
    f->work=f->queue=f->index=NULL;open_derived(f);
    R2CIJob pending={0};assert(r2_ci_job_read(f->queue,id,&pending)==1 && r2_ci_job_same_claim(&old,&pending));
    /* Test the coordinator's replay lane in isolation once after restart. */
    f->coordinator.next_lane=R2_CI_LANE_CONSOLIDATION;f->coordinator.replay_first=1;
    int64_t reads=f->reads,writes=sqlite3_total_changes64(f->index);
    t=tick(f,1);assert(t.acknowledged==1 && !t.blocked && f->reads==reads && sqlite3_total_changes64(f->index)==writes);
    assert(r2_ci_job_read(f->queue,id,&pending)==1 && pending.state==R2_CI_JOB_ACKED && pending.episode==episode && pending.attempt==old.attempt);
}
static R2CIJob complete(Fixture *f,int64_t id,int interrupt)
{
    R2CIJob job={0};assert(r2_ci_job_read(f->queue,id,&job)==1);
    if(job.state==R2_CI_JOB_ACKED) {
        int64_t receipt=0;assert(r2_ci_receipt_read_bound(f->index,&f->target,&job.input,&receipt)==1 && receipt==job.episode);
        return job;
    }
    if(f->coordinated) {
        assert(!interrupt && job.state==R2_CI_JOB_PENDING);drain(f);
        assert(r2_ci_job_read(f->queue,id,&job)==1 && job.state==R2_CI_JOB_ACKED && job.episode>0);return job;
    }
    assert(job.state==R2_CI_JOB_PENDING && !r2_ci_job_claim_owned(f->queue,id,&f->token,&f->target,R2_CI_JOB_PENDING,&f->token,&job));
    if(interrupt) {
        int64_t episode=0;R2CIRevision replacement={0};
        assert(r2_ci_bind_turn_result(f->index,&f->target,&job.input,reader,f,&episode,&replacement)==R2_CI_BIND_COMMITTED && episode>0 && !replacement.revision);
        assert(!sqlite3_close(f->queue) && !sqlite3_close(f->index));f->queue=NULL;f->index=NULL;
        open_derived(f);
        R2CIJob pending={0};assert(r2_ci_job_read(f->queue,id,&pending)==1 && r2_ci_job_same_claim(&job,&pending));
        int64_t reads=f->reads,writes=sqlite3_total_changes64(f->index);
        assert(r2_ci_job_replay_ack(f->queue,f->index,&pending)==1 && f->reads==reads && sqlite3_total_changes64(f->index)==writes);
    } else assert(!r2_ci_job_process_revised(f->queue,f->index,&job,reader,f,1));
    assert(r2_ci_job_read(f->queue,id,&job)==1 && job.state==R2_CI_JOB_ACKED && job.episode>0);return job;
}
static void correct(Fixture *f,int64_t event)
{
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(f->queue,"SELECT id FROM ci_job WHERE native_id=?1 AND revision=1;",-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_int64(st,1,event)==SQLITE_OK && sqlite3_step(st)==SQLITE_ROW);
    int64_t id=sqlite3_column_int64(st,0);assert(id>0 && sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
    R2CIJob old={0};assert(r2_ci_job_read(f->queue,id,&old)==1 && old.state==R2_CI_JOB_ACKED);
    st=NULL;assert(sqlite3_prepare_v2(f->native,"UPDATE r2_log_pending_conversations SET assistant_text='corrected reply' WHERE event_id=?1;",-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_int64(st,1,event)==SQLITE_OK && sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(f->native)==1 && sqlite3_finalize(st)==SQLITE_OK);
    int64_t successor=publish(f,&old.input.key);assert(successor!=id);
    R2CIJob next=complete(f,successor,0);int64_t historical=0;
    assert(next.input.revision==old.input.revision+1 && next.episode==old.episode &&
        r2_ci_receipt_read_bound(f->index,&f->target,&old.input,&historical)==1 && historical==old.episode);
}
static R2CIThread active_thread(Fixture *f,int64_t event)
{
    R2CIThread t={0};assert(!r2_ci_thread_prepare(f->work,f->index,&t));
    R2EvidenceKey key={f->generation,R2_EVIDENCE_LIFE_LOG,event};
    assert(r2_ci_revision_read(f->index,&key,&t.deps[0])==1);
    t.count=1;t.stage=3;t.state=R2_CI_THREAD_ACTIVE;strcpy(t.note,"unfinished native comparison");
    assert(!r2_ci_thread_save(f->work,f->index,&t,reader,f));return t;
}
int main(int argc,char **argv)
{
    assert(argc==1 || (argc==2 && !strcmp(argv[1],"--coordinator")));
    Fixture f={.coordinated=argc==2};char dir[]="/tmp/r2-ci-mixed-XXXXXX";assert(mkdtemp(dir));
    path(f.source_path,sizeof(f.source_path),dir,"source.db");path(f.queue_path,sizeof(f.queue_path),dir,"queue.db");path(f.index_path,sizeof(f.index_path),dir,"index.db");
    if(f.coordinated) path(f.work_path,sizeof(f.work_path),dir,"work.db");
    assert(!sqlite3_open(f.source_path,&f.native));wal(f.native);
    sql(f.native,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);");
    assert(!r2_evidence_generation_ensure(f.native,&f.generation));append_turns(&f,1,HISTORY);
    assert(!sqlite3_open_v2(f.source_path,&f.source,SQLITE_OPEN_READONLY,NULL));open_derived(&f);
    R2EvidenceBounds bounds={0};assert(!r2_evidence_read_bounds_sqlite(f.source,R2_EVIDENCE_LIFE_LOG,&bounds) && bounds.through==HISTORY && !memcmp(bounds.generation.bytes,f.generation.bytes,16));
    int64_t history_scan=scan_range(&f,0,bounds.through),next=HISTORY+1;
    double start=now_seconds();
    for(int batch=0;batch<FOREGROUND;batch++) {
        int64_t jobs[BATCH];
        for(int j=0;j<BATCH;j++) {
            int64_t event=(int64_t)batch*BATCH+j+1;
            jobs[j]=scan_step(&f,history_scan,event==HISTORY,event);
        }
        int64_t queued=scalar(f.queue,"SELECT count(*) FROM ci_job WHERE state=1;");
        assert(f.coordinated?queued>=BATCH:queued==BATCH);
        /* New native records arrive while historical work is queued. */
        append_turns(&f,next,APPENDS_PER_BATCH+1);next+=APPENDS_PER_BATCH;
        R2EvidenceKey foreground={f.generation,R2_EVIDENCE_LIFE_LOG,next++};
        int64_t id=publish(&f,&foreground);
        if(f.coordinated) {
            if(!batch) interrupt_ack(&f,jobs[0]);
            else {R2CITick t=tick(&f,R2_CI_TICK_MAX);assert(!t.blocked && t.delivery_steps && t.acknowledged);}
        } else {
            R2CIJob done=complete(&f,id,0);
            assert(done.input.key.id==foreground.id && scalar(f.queue,"SELECT count(*) FROM ci_job WHERE state=1;")==BATCH);
            for(int j=0;j<BATCH;j++) (void)complete(&f,jobs[j],batch==FOREGROUND/2 && j==0);
        }
    }
    double history_seconds=now_seconds()-start;start=now_seconds();
    assert(next==TOTAL+1 && !r2_evidence_read_bounds_sqlite(f.source,R2_EVIDENCE_LIFE_LOG,&bounds) && bounds.through==TOTAL);
    int64_t tail_scan=scan_range(&f,HISTORY,bounds.through);
    for(int64_t event=HISTORY+1;event<=TOTAL;event++) {
        int64_t id=scan_step(&f,tail_scan,event==TOTAL,event);
        if(!f.coordinated) (void)complete(&f,id,0);
    }
    if(f.coordinated) drain(&f);
    assert(scalar(f.queue,"SELECT count(*) FROM ci_job;")==TOTAL && scalar(f.index,"SELECT count(*) FROM ci_episode;")==TOTAL &&
        scalar(f.index,"SELECT count(*) FROM ci_turn_receipt;")==TOTAL);
    double tail_seconds=now_seconds()-start;start=now_seconds();
    const int64_t changes[]={1,HISTORY+1,HISTORY+APPENDS_PER_BATCH+1};
    R2CIThread threads[4]={0};
    if(f.coordinated) {
        for(size_t i=0;i<3;i++) threads[i]=active_thread(&f,changes[i]);
        threads[3]=active_thread(&f,2);
    }
    for(size_t i=0;i<3;i++) correct(&f,changes[i]);
    if(f.coordinated) {
        drain(&f);
        for(size_t i=0;i<4;i++) {
            R2CIThread actual={0},expected=threads[i];
            if(i<3) {expected.state=R2_CI_THREAD_WAITING;++expected.version;}
            assert(r2_ci_thread_load(f.work,expected.id,&actual)==1 && r2_ci_thread_equal(&expected,&actual));
        }
        assert(f.acks==TOTAL+CORRECTIONS);
        printf("Coordinator ticks=%zu units=%zu delivery_steps=%zu acknowledgments=%zu corrected_threads=3 unaffected_threads=1\n",f.ticks,f.units,f.delivery,f.acks);
    }
    int64_t historical=0;
    for(int64_t id=1;id<=TOTAL+CORRECTIONS;id++) {
        R2CIJob job={0};R2CIRevision latest={0};int64_t episode=0;
        assert(r2_ci_job_read(f.queue,id,&job)==1 && job.state==R2_CI_JOB_ACKED &&
            r2_ci_receipt_read_bound(f.index,&f.target,&job.input,&episode)==1 && episode==job.episode &&
            r2_ci_revision_read(f.index,&job.input.key,&latest)==1 && latest.observation>=job.input.observation);
        if(!r2_ci_revision_matches(&latest,&job.input)) {assert(latest.revision==job.input.revision+1);historical++;}
    }
    assert(historical==CORRECTIONS && scalar(f.queue,"SELECT count(*) FROM ci_job;")==TOTAL+CORRECTIONS &&
        scalar(f.index,"SELECT count(*) FROM ci_turn_receipt;")==TOTAL+CORRECTIONS &&
        scalar(f.index,"SELECT count(*) FROM ci_episode;")==TOTAL && scalar(f.index,"SELECT count(*) FROM ci_turn_scan_gap;")==0 &&
        scalar(f.native,"SELECT count(*) FROM r2_log_events;")==TOTAL && scalar(f.native,"SELECT count(*) FROM r2_log_pending_conversations;")==TOTAL &&
        scalar(f.native,"SELECT count(*) FROM r2_log_pending_conversations WHERE user_text<>printf('original experience %lld',event_id);")==0 &&
        scalar(f.native,"SELECT count(*) FROM r2_log_pending_conversations WHERE assistant_text='corrected reply';")==CORRECTIONS &&
        scalar(f.native,"SELECT count(*) FROM r2_log_pending_conversations WHERE assistant_text='original reply';")==TOTAL-CORRECTIONS &&
        sqlite3_total_changes64(f.source)==0);
    double verify_seconds=now_seconds()-start;
    printf("Native mixed consolidation: history=%d appended=%d foreground=%d episodes=%d receipts=%d old_revisions=%lld source_reads=%lld\n",
        HISTORY,APPENDED,FOREGROUND,TOTAL,TOTAL+CORRECTIONS,(long long)historical,(long long)f.reads);
    printf("Fixture elapsed: history+foreground %.3fs, tail %.3fs, corrections+verification %.3fs\n",history_seconds,tail_seconds,verify_seconds);
    assert(!sqlite3_close(f.source) && !sqlite3_close(f.native) && !sqlite3_close(f.queue) && !sqlite3_close(f.index));
    if(f.coordinated) assert(!sqlite3_close(f.work) && !unlink(f.work_path));
    assert(!unlink(f.source_path) && !unlink(f.queue_path) && !unlink(f.index_path) && !rmdir(dir));
    puts("Native mixed consolidation component fixture passed.");return 0;
}
