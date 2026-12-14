#define _GNU_SOURCE
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_scheduler.h"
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
    R2CIPreparedSchedulerReport report={0};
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
