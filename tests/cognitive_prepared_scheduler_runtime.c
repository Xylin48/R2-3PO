#define _GNU_SOURCE
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_scheduler.h"
#include "r2_ci_test_rollback.h"
#include <inttypes.h>
#include <stdlib.h>

/* Exercise the detached scheduler on a real assembled compatibility
 * seed, not a substitute scheduler or simulated database owner. The
 * only supplied decision is an explicit fixture response to actual
 * prepared reasoning input; no model or live R2 is invoked. */
typedef struct {
    R2CIPreparedConnections *p;
    sqlite3 *native;
    int reads,bounds,invalid;
} Fixture;
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) ||
        sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int bounds(void *context,R2EvidenceBounds *out)
{
    Fixture *f=context;f->bounds++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) ||
        sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_bounds_sqlite(f->native,R2_EVIDENCE_LIFE_LOG,out);
}
static int yield_now(void *context) {(void)context;return 1;}
/* SQLite itself denies the actual release; no fake scheduler status.
 * The caller restores the authorizer and releases the still-owned read
 * reservation before continuing. No durable row is changed by this test. */
static int deny_rollback(void *context,int action,const char *first,const char *second,
    const char *schema,const char *program)
{
    (void)second;(void)schema;(void)program;
    if(action==SQLITE_TRANSACTION && first && !sqlite3_stricmp(first,"ROLLBACK")) {
        (*(unsigned *)context)++;return SQLITE_DENY;
    }
    return SQLITE_OK;
}
static int release_fixture(R2CIPreparedConnections *p,sqlite3 *db,unsigned denied)
{
    int retained=!sqlite3_get_autocommit(db);
    if(sqlite3_set_authorizer(db,NULL,NULL)!=SQLITE_OK || r2_ci_prepared_rollback_owned(db)) return -1;
    return denied && retained && r2_ci_prepared_aux_connections(p)?0:-1;
}
/* Check the exact outcome policy used by the original-host adapter.
 * This is a status/selection regression, not a native payload failure test. */
static int reasoning_outcome_fixture(R2CIRecurrent *r)
{
    const struct {
        R2CIPreparedReasonInputStatus input;
        R2CIPreparedTickStatus detached,host;
        int retain;
    } cases[]={
        {R2_CI_PREPARED_REASON_INPUT_READY,R2_CI_PREPARED_TICK_INPUT,R2_CI_PREPARED_TICK_INPUT,1},
        {R2_CI_PREPARED_REASON_INPUT_YIELDED,R2_CI_PREPARED_TICK_YIELDED,R2_CI_PREPARED_TICK_YIELDED,1},
        {R2_CI_PREPARED_REASON_INPUT_PENDING,R2_CI_PREPARED_TICK_BLOCKED,R2_CI_PREPARED_TICK_BLOCKED,1},
        {R2_CI_PREPARED_REASON_INPUT_RECOVERY_REQUIRED,R2_CI_PREPARED_TICK_RECOVERY_REQUIRED,R2_CI_PREPARED_TICK_RECOVERY_REQUIRED,1},
        {R2_CI_PREPARED_REASON_INPUT_GAP_COMMITTED,R2_CI_PREPARED_TICK_PROGRESS,R2_CI_PREPARED_TICK_PROGRESS,0},
        {R2_CI_PREPARED_REASON_INPUT_EMPTY,R2_CI_PREPARED_TICK_IDLE,R2_CI_PREPARED_TICK_CONSUMED,0},
        {R2_CI_PREPARED_REASON_INPUT_RETRY,R2_CI_PREPARED_TICK_BLOCKED,R2_CI_PREPARED_TICK_CONSUMED,0},
        {R2_CI_PREPARED_REASON_INPUT_ERROR,R2_CI_PREPARED_TICK_BLOCKED,R2_CI_PREPARED_TICK_CONSUMED,0},
    };
    for(int host=0;host<=1;host++) for(size_t i=0;i<sizeof(cases)/sizeof(cases[0]);i++) {
        memset(r,0,sizeof(*r));
        r->selection.thread=41;
        r->selection.result=R2_CI_CONCEPT_REFRESH_COMPLETE;
        R2CIPreparedTickStatus actual=r2_ci_prepared_scheduler_reasoning_outcome(r,cases[i].input,host);
        if(actual!=(host?cases[i].host:cases[i].detached) ||
            r->selection.thread!=(cases[i].retain?41:0)) return -1;
        if(cases[i].retain && r->selection.result!=R2_CI_CONCEPT_REFRESH_COMPLETE) return -1;
    }
    return 0;
}

static int recovery_fixture(R2CIPreparedConnections *p,R2CIPreparedScheduler *s,
    R2CIPreparedScheduler *before,const size_t quota[5],Fixture *f)
{
    if(r2_ci_prepared_open_state(p->episodic,p->knowledge,&p->manifest)!=R2_CI_PREPARED_OPEN_CURRENT) return -1;
    for(int kind=R2_CI_REASON_VISIT_CLASSIFICATION;kind<=R2_CI_REASON_VISIT_EXTENDED;kind++) {
        R2CIPreparedReasonVisitCursor expected={0},actual={0},empty={0};
        int64_t eid=0,id=0;
        R2CIPreparedReasonVisitStatus good=r2_ci_prepared_reason_visit(p,quota,(R2CIReasoningVisitKind)kind,
            &expected,NULL,NULL,&eid);
        if(good!=R2_CI_PREPARED_REASON_VISIT_IDLE && good!=R2_CI_PREPARED_REASON_VISIT_SELECTED) return -1;
        unsigned denied=0;
        if(sqlite3_set_authorizer(p->work,deny_rollback,&denied)!=SQLITE_OK) return -1;
        R2CIPreparedReasonVisitStatus bad=r2_ci_prepared_reason_visit(p,quota,(R2CIReasoningVisitKind)kind,
            &actual,NULL,NULL,&id);
        if(release_fixture(p,p->work,denied) || bad!=R2_CI_PREPARED_REASON_VISIT_RECOVERY_REQUIRED ||
            id || memcmp(&actual,&empty,sizeof(actual))) return -1;
        if(r2_ci_prepared_reason_visit(p,quota,(R2CIReasoningVisitKind)kind,&actual,NULL,NULL,&id)!=good ||
            id!=eid || memcmp(&actual,&expected,sizeof(actual))) return -1;
    }
    /* Absent identity still uses the real owned snapshot and must never
       report clean absence after its release failed. */
    unsigned denied=0;
    R2CIReasoningReceipt classification={0};
    if(sqlite3_set_authorizer(p->work,deny_rollback,&denied)!=SQLITE_OK) return -1;
    int n=r2_ci_prepared_classification_read(p,quota,INT64_MAX,&classification);
    if(release_fixture(p,p->work,denied) || n!=-2 || classification.id) return -1;
    denied=0;R2CIKnowledgeOperation operation={0};R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    if(sqlite3_set_authorizer(p->work,deny_rollback,&denied)!=SQLITE_OK) return -1;
    n=r2_ci_prepared_knowledge_operation_read(p,quota,INT64_MAX,&operation,&state);
    if(release_fixture(p,p->work,denied) || n!=-2 || operation.receipt) return -1;
    denied=0;R2CIExtendedPending pending={0};R2CIExtendedStage stage={0};
    if(sqlite3_set_authorizer(p->work,deny_rollback,&denied)!=SQLITE_OK) return -1;
    n=r2_ci_prepared_extended_read(p,quota,INT64_MAX,&pending,&stage,&state);
    if(release_fixture(p,p->work,denied) || n!=-2 || pending.receipt || stage.position) return -1;
    denied=0;R2CIPreparedFormationCursor formation={0},empty={0};int64_t id=0;
    if(sqlite3_set_authorizer(p->queue,deny_rollback,&denied)!=SQLITE_OK) return -1;
    n=r2_ci_prepared_formation_select(p,&formation,&id);
    if(release_fixture(p,p->queue,denied) || n!=-2 || id || memcmp(&formation,&empty,sizeof(formation))) return -1;
    /* The shared concept cut must preserve failed-release classification
       through the candidate selector without advancing its cursor. */
    sqlite3 *cut_roles[]={p->episodic,p->knowledge};
    for(size_t i=0;i<2;i++) {
        R2CIRecurrentCursor candidate_cursor={0},candidate_empty={0};int64_t candidate=0;
        denied=0;
        if(sqlite3_set_authorizer(cut_roles[i],deny_rollback,&denied)!=SQLITE_OK) return -1;
        R2CIPreparedCandidateStatus selected=r2_ci_prepared_candidate_visit(p,&candidate_cursor,NULL,NULL,&candidate);
        if(release_fixture(p,cut_roles[i],denied) || selected!=R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED ||
            candidate || memcmp(&candidate_cursor,&candidate_empty,sizeof(candidate_cursor))) return -1;
    }
    /* Scheduler must not consume its intent opportunity or read native
       evidence when discovery could not release the workspace snapshot. */
    memcpy(before,s,sizeof(*s));R2CIPreparedSchedulerReport report={0};
    denied=0;
    if(sqlite3_set_authorizer(p->work,deny_rollback,&denied)!=SQLITE_OK) return -1;
    R2CIPreparedTickStatus status=r2_ci_prepared_scheduler_intent(p,s,reader,f,100,NULL,NULL,&report);
    if(release_fixture(p,p->work,denied) || status!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED ||
        report.receipt || memcmp(before,s,sizeof(*s)) || f->reads || f->bounds) return -1;
    /* Force each shared-intent order to exhaust a nonzero round first.
       The second actual workspace release fails before selecting work.
       Both original cursors and the lane preference must survive. */
    for(int first=0;first<2;first++) {
        s->intent_lane=3;s->extended_first=first;
        s->knowledge=(R2CIPreparedReasonVisitCursor){INT64_MAX,INT64_MAX};
        s->extended.visit=s->knowledge;
        memcpy(before,s,sizeof(*s));
        R2CITestRollbackFault fault={0};
        if(r2_ci_test_rollback_install(p->work,&fault,2)) return -1;
        status=r2_ci_prepared_scheduler_intent(p,s,reader,f,100,NULL,NULL,&report);
        /* The empty first probe really ran; only diagnostics may change.
           Retain the exact full-state comparison for all cursors and ownership. */
        if(first) before->observation.probes.extended_fallback++;
        else before->observation.probes.knowledge_fallback++;
        if(r2_ci_test_rollback_release(p->work,&fault) || status!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED ||
            report.receipt || report.intent_lane!=4 || memcmp(before,s,sizeof(*s)) || f->reads || f->bounds)
            return -1;
    }
    s->intent_lane=0;s->extended_first=0;
    s->knowledge=(R2CIPreparedReasonVisitCursor){0};s->extended.visit=s->knowledge;
    memcpy(before,s,sizeof(*s));
    /* Also fail the actual outer source and knowledge preflight release.
       All scheduler state and native callback counters remain unchanged. */
    sqlite3 *roles[]={p->episodic,p->knowledge};
    for(size_t i=0;i<2;i++) {
        denied=0;
        if(sqlite3_set_authorizer(roles[i],deny_rollback,&denied)!=SQLITE_OK) return -1;
        status=r2_ci_prepared_scheduler_step(p,s,bounds,reader,reader,f,100,4,4,NULL,NULL,&report);
        if(release_fixture(p,roles[i],denied) || status!=R2_CI_PREPARED_TICK_RECOVERY_REQUIRED ||
            report.lane!=R2_CI_PREPARED_SCHED_PROJECTION || memcmp(before,s,sizeof(*s)) ||
            f->reads || f->bounds) return -1;
    }
    return 0;
}
int main(int argc,char **argv)
{
    if(argc!=15) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    const char *mode=argv[8];unsigned ticks=(unsigned)strtoul(argv[9],NULL,10);
    if(!ticks || ticks>4096 || (strcmp(mode,"maintenance") && strcmp(mode,"reasoning") &&
        strcmp(mode,"bad-quote"))) return 2;
    size_t quota[5]={0};
    for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[10+i],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding)) return 2;
    sqlite3 *native=NULL;
    if(sqlite3_open_v2(argv[7],&native,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    Fixture f={.p=&p,.native=native};
    R2CIPreparedScheduler *s=calloc(1,sizeof(*s)),*before=calloc(1,sizeof(*before));
    if(!s || !before || r2_ci_prepared_scheduler_init_locked(&p,quota,dir,s)) return 2;
    if(reasoning_outcome_fixture(&before->core.recurrent)) {fputs("prepared reasoning outcome fixture failed\n",stderr);return 2;}
    if(recovery_fixture(&p,s,before,quota,&f)) {fputs("prepared cleanup fixture failed\n",stderr);return 2;}
    R2CIPreparedSchedulerReport report={0};
    /* A fresh reasoning-disabled host still examines original read-only
       concept metadata but must not select or dispatch a semantic intent. */
    memcpy(before,s,sizeof(*s));
    before->core.host_reasoning_disabled=1;
    before->core.recurrent.next=R2_CI_RECURRENT_CONCEPT;
    before->ticks_until_feed=before->ticks_until_gap=1;
    before->ticks_until_intent=0;
    before->recent_due=before->extended_due=0;
    int original_reads=f.reads,original_bounds=f.bounds;
    sqlite3 *off_roles[]={p.work,p.queue,p.episodic,p.knowledge};
    int original_changes[4];
    for(size_t i=0;i<4;i++) original_changes[i]=sqlite3_total_changes(off_roles[i]);
    R2CIPreparedTickStatus off=r2_ci_prepared_scheduler_step(&p,before,bounds,reader,reader,&f,
        100,4,4,NULL,NULL,&report);
    if((off!=R2_CI_PREPARED_TICK_PROGRESS && off!=R2_CI_PREPARED_TICK_IDLE) ||
        report.lane!=R2_CI_PREPARED_SCHED_RECURRENT ||
        report.recurrent.step.lane!=R2_CI_RECURRENT_CONCEPT || report.recurrent.selected_thread ||
        before->core.recurrent.selection.thread || before->intent_lane!=s->intent_lane ||
        before->ticks_until_intent || f.reads!=original_reads || f.bounds!=original_bounds) return 2;
    for(size_t i=0;i<4;i++)
        if(sqlite3_total_changes(off_roles[i])!=original_changes[i] || !sqlite3_get_autocommit(off_roles[i])) return 2;
    /* A mismatched prepared placement may not consume work or native IO. */
    unsigned char *identity=(unsigned char *)&s->core.identity;
    for(size_t i=0;i<sizeof(s->core.identity);i++) {
        identity[i]^=1;
        if(r2_ci_prepared_scheduler_step(&p,s,bounds,reader,reader,&f,100,4,4,NULL,NULL,&report)!=
            R2_CI_PREPARED_TICK_ERROR || f.reads || f.bounds) return 2;
        identity[i]^=1;
    }
    unsigned lanes=0,recurrent=0,intents=0,progress=0,blocked=0,yields=0,accepted=0,inputs=0,used=0;
    for(unsigned i=0;i<ticks;i++) {
        memcpy(before,s,sizeof(*s));
        int reads=f.reads,seen_bounds=f.bounds;
        if(r2_ci_prepared_scheduler_step(&p,s,bounds,reader,reader,&f,100,4,4,yield_now,NULL,&report)!=
            R2_CI_PREPARED_TICK_YIELDED || memcmp(before,s,sizeof(*s)) ||
            f.reads!=reads || f.bounds!=seen_bounds) return 2;
        yields++;
        R2CIPreparedTickStatus n=r2_ci_prepared_scheduler_step(&p,s,bounds,reader,reader,&f,100,4,4,NULL,NULL,&report);
        used++;
        if(f.invalid || !r2_ci_prepared_aux_connections(&p) || n==R2_CI_PREPARED_TICK_ERROR ||
            n==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED || n==R2_CI_PREPARED_TICK_YIELDED ||
            report.status!=n || report.lane<1 || report.lane>R2_CI_PREPARED_SCHED_EXTENDED) {
            fprintf(stderr,"scheduler tick %u lane %d status %d\n",i,report.lane,n);return 2;
        }
        if(report.lane==R2_CI_PREPARED_SCHED_RECURRENT &&
            report.recurrent.step.lane==R2_CI_RECURRENT_MAINTENANCE) {
            const R2CITick *t=&report.recurrent.step.page.maintenance;
            if(t->attempted>r2_ci_recurrent_maintenance_budget(&before->core.recurrent) ||
                report.recurrent.maintenance_claims>t->attempted ||
                t->delivery_steps+t->acknowledged+t->deferred+t->superseded>t->attempted) return 2;
        }
        lanes|=1u<<(unsigned)report.lane;
        if(report.lane==R2_CI_PREPARED_SCHED_RECURRENT && report.recurrent.step.lane>0)
            recurrent|=1u<<(unsigned)report.recurrent.step.lane;
        if(report.lane==R2_CI_PREPARED_SCHED_INTENT && report.intent_lane>=1 && report.intent_lane<=6)
            intents|=1u<<report.intent_lane;
        if(n==R2_CI_PREPARED_TICK_PROGRESS) progress++;
        if(n==R2_CI_PREPARED_TICK_BLOCKED) blocked++;
        if(!strcmp(mode,"maintenance") || accepted) continue;
        R2CIReasoningInput in={0};
        R2CIPreparedTickStatus q=r2_ci_prepared_scheduler_reasoning_input(&p,s,reader,&f,NULL,NULL,&in);
        if(q==R2_CI_PREPARED_TICK_ERROR || q==R2_CI_PREPARED_TICK_RECOVERY_REQUIRED || f.invalid ||
            !r2_ci_prepared_aux_connections(&p)) return 2;
        if(q!=R2_CI_PREPARED_TICK_INPUT) {r2_ci_reasoning_input_release(&in);continue;}
        inputs++;
        if(!in.extended_slot || in.extended_slot!=1 || !in.json || !in.count) return 2;
        R2CIThread old={0},saved={0},actual={0};
        if(r2_ci_thread_load(p.work,in.thread,&old)!=1 || old.version!=in.version) return 2;
        R2CIConceptContinuation continuation={0};
        int preflight_reads=f.reads,preflight_changes[4];
        for(size_t j=0;j<4;j++) preflight_changes[j]=sqlite3_total_changes(off_roles[j]);
        if(r2_ci_prepared_reasoning_preflight(&p,quota,in.thread,in.version+1,&continuation)!=
            R2_CI_PREPARED_REASON_INPUT_RETRY || continuation.thread.id ||
            r2_ci_prepared_reasoning_preflight(&p,quota,in.thread,in.version,&continuation)!=
            R2_CI_PREPARED_REASON_INPUT_READY || !r2_ci_thread_equal(&continuation.thread,&old) ||
            !r2_ci_prepared_aux_connections(&p)) return 2;
        unsigned denied=0;
        if(sqlite3_set_authorizer(p.work,deny_rollback,&denied)!=SQLITE_OK) return 2;
        R2CIPreparedReasonInputStatus preflight=r2_ci_prepared_reasoning_preflight(&p,quota,in.thread,in.version,&continuation);
        if(release_fixture(&p,p.work,denied) || preflight!=R2_CI_PREPARED_REASON_INPUT_RECOVERY_REQUIRED ||
            continuation.thread.id || f.reads!=preflight_reads) return 2;
        for(size_t j=0;j<4;j++) if(sqlite3_total_changes(off_roles[j])!=preflight_changes[j]) return 2;
        R2CIReasoningInput idle={0};memcpy(before,s,sizeof(*s));
        if(r2_ci_prepared_scheduler_reasoning_input_mode(&p,s,reader,&f,yield_now,NULL,1,1,&idle)!=
            R2_CI_PREPARED_TICK_IDLE || idle.json || idle.count || memcmp(before,s,sizeof(*s)) ||
            f.reads!=preflight_reads) return 2;
        const char *json=!strcmp(mode,"bad-quote")?
            "{\"wait\":false,\"note\":\"Wrong quote.\",\"classification\":{\"slot\":1,\"polarity\":1,\"quote\":\"absent fixture wording\"}}":
            "{\"wait\":false,\"note\":\"Read this root.\",\"classification\":null,\"extended_review\":{\"slot\":1,\"kind\":\"support\",\"note\":\"The original reported preference supports this scope.\"}}";
        struct json_object *obj=json_tokener_parse(json);
        if(!obj) return 2;
        R2CIPreparedReasonSaveStatus result=r2_ci_prepared_scheduler_reasoning_accept(&p,s,&in,obj,reader,&f,NULL,NULL,&saved);
        json_object_put(obj);r2_ci_reasoning_input_release(&in);
        if(r2_ci_thread_load(p.work,old.id,&actual)!=1 || f.invalid || !r2_ci_prepared_aux_connections(&p)) return 2;
        if(!strcmp(mode,"bad-quote")) {
            if(result!=R2_CI_PREPARED_REASON_SAVE_ERROR || saved.id || !r2_ci_thread_equal(&old,&actual)) return 2;
            break;
        }
        if(result!=R2_CI_PREPARED_REASON_SAVE_COMMITTED || saved.version!=old.version+1 ||
            !r2_ci_thread_equal(&saved,&actual)) return 2;
        accepted++;
    }
    if(!strcmp(mode,"maintenance")) {
        unsigned required=(1u<<R2_CI_PREPARED_SCHED_FEED)|(1u<<R2_CI_PREPARED_SCHED_RECURRENT)|
            (1u<<R2_CI_PREPARED_SCHED_INTENT);
        if((lanes&required)!=required || intents!=126u || !progress) return 2;
    } else if(inputs!=1 || accepted!=(unsigned)!strcmp(mode,"reasoning")) return 2;
    /* The visit cap may land immediately after an authoritative write.
     * Drain only published projection groups before the independent
     * Python cut oracle; no additional scheduling or model opportunity. */
    memcpy(before,s,sizeof(*s));
    for(unsigned i=0;;i++) {
        R2CIPreparedRecurrentReport projection={0};
        R2CIPreparedTickStatus q=r2_ci_prepared_recurrent_projection(&p,NULL,NULL,&projection);
        if(q==R2_CI_PREPARED_TICK_IDLE) break;
        if(q!=R2_CI_PREPARED_TICK_PROGRESS || i>=64 || memcmp(before,s,sizeof(*s))) return 2;
    }
    printf("%u:%u:%u:%u:%u:%u:%u:%u:%u:%d:%d\n",used,lanes,recurrent,intents,progress,blocked,yields,inputs,accepted,f.reads,f.bounds);
    free(before);free(s);
    if(f.invalid || !r2_ci_prepared_aux_connections(&p) || sqlite3_next_stmt(native,NULL) ||
        sqlite3_close(native)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
