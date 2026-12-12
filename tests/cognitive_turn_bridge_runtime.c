#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_runtime.h"
#include "r2_ci_turn_bridge.h"
#include <assert.h>
#include <stdio.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *p)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,p);}
typedef struct {sqlite3 *source,*changed;const char *sql;int fired;} BindingRace;
static int binding_race(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *p)
{
    BindingRace *r=ctx;int rc=reader(r->source,owner,after,through,limit,p);
    if(!rc && after!=through && !r->fired) {sql(r->changed,r->sql);r->fired=1;}
    return rc;
}
static void restore_token(sqlite3 *db,const char *query,const R2EvidenceGeneration *token)
{
    sqlite3_stmt *st=NULL;assert(sqlite3_prepare_v2(db,query,-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_blob(st,1,token->bytes,16,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(db)==1 && sqlite3_finalize(st)==SQLITE_OK);
}
static void drain(R2CIRecurrent *r,sqlite3 *work,sqlite3 *queue,sqlite3 *idx,sqlite3 *source)
{
    for(int i=0;i<100;i++) {
        R2CITick tick={0};
        assert(!r2_ci_coordinator_tick(&r->maintenance,work,queue,idx,reader,source,8,NULL,NULL,&tick) && !tick.blocked);
        if(tick.idle==(R2_CI_LANE_DELIVERY|R2_CI_LANE_CONSOLIDATION)) return;
    }
    assert(0 && "maintenance did not drain");
}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*queue=NULL,*work=NULL;
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(":memory:",&idx) && !sqlite3_open(":memory:",&queue) && !sqlite3_open(":memory:",&work));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(3,'a','a',3,1,'conversation','conversation_turn','incomplete',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'same question','same reply'),(2,'same question','same reply');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t quota[5]={1,1,1,1,1};
    R2CIRecurrent r={0};assert(r2_ci_runtime_prepare(&r,work,queue,idx,quota)==R2_CI_PREPARE_OK);
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1},b={g,R2_EVIDENCE_LIFE_LOG,2},incomplete={g,R2_EVIDENCE_LIFE_LOG,3},missing={g,R2_EVIDENCE_LIFE_LOG,4};
    R2CITurnBridge first={0},second={0},again={0},recall={0};
    int sw=sqlite3_total_changes(src);
    assert(r2_ci_turn_publish(queue,idx,&incomplete,reader,src,&again)==R2_CI_TURN_INCOMPLETE && !again.job);
    assert(r2_ci_turn_publish(queue,idx,&missing,reader,src,&again)==R2_CI_TURN_STALE && !again.job);
    R2EvidenceGeneration qt=r.maintenance.queue,it=r.maintenance.target;
    BindingRace race={src,queue,"UPDATE ci_queue_meta SET token=randomblob(16) WHERE id=1;",0};
    assert(r2_ci_turn_publish(queue,idx,&a,binding_race,&race,&again)==R2_CI_TURN_ERROR &&
        race.fired && !again.job && !scalar(queue,"SELECT count(*) FROM ci_job;"));
    restore_token(queue,"UPDATE ci_queue_meta SET token=?1 WHERE id=1;",&qt);
    race=(BindingRace){src,queue,"UPDATE ci_queue_meta SET target=randomblob(16) WHERE id=1;",0};
    assert(r2_ci_turn_publish(queue,idx,&a,binding_race,&race,&again)==R2_CI_TURN_ERROR &&
        race.fired && !again.job && !scalar(queue,"SELECT count(*) FROM ci_job;"));
    restore_token(queue,"UPDATE ci_queue_meta SET target=?1 WHERE id=1;",&it);
    R2CIRevision before_target_change={0},after_target_change={0};
    assert(r2_ci_revision_read(idx,&a,&before_target_change)==1);
    race=(BindingRace){src,idx,"UPDATE ci_consolidation_meta SET token=randomblob(16) WHERE id=1;",0};
    assert(r2_ci_turn_publish(queue,idx,&a,binding_race,&race,&again)==R2_CI_TURN_ERROR &&
        race.fired && !again.job && !scalar(queue,"SELECT count(*) FROM ci_job;") &&
        r2_ci_revision_read(idx,&a,&after_target_change)==1 &&
        after_target_change.observation==before_target_change.observation);
    restore_token(idx,"UPDATE ci_consolidation_meta SET token=?1 WHERE id=1;",&it);
    assert(sqlite3_get_autocommit(queue) && sqlite3_get_autocommit(idx));
    assert(r2_ci_turn_publish(queue,idx,&a,reader,src,&first)==R2_CI_TURN_OK);
    assert(r2_ci_turn_publish(queue,idx,&a,reader,src,&again)==R2_CI_TURN_OK && first.job==again.job);
    assert(r2_ci_turn_publish(queue,idx,&b,reader,src,&second)==R2_CI_TURN_OK && second.job!=first.job);
    assert(scalar(queue,"SELECT count(*) FROM ci_job;")==2 && !scalar(idx,"SELECT count(*) FROM ci_episode;"));
    assert(r2_ci_turn_reactivate(&r.maintenance,work,queue,idx,first.job,R2_CI_FOCUS_DIALOGUE,reader,src,&recall)==R2_CI_TURN_INCOMPLETE && !recall.activation);
    drain(&r,work,queue,idx,src);
    assert(scalar(idx,"SELECT count(*) FROM ci_episode;")==2);
    assert(r2_ci_turn_reactivate(&r.maintenance,work,queue,idx,first.job,R2_CI_FOCUS_DIALOGUE,reader,src,&recall)==R2_CI_TURN_OK && recall.activation>0 && recall.episode>0);
    R2CIWorkspace w={0};R2EvidenceScopedPage p={0};
    assert(!r2_ci_workspace_load(work,&w) && w.count==1);
    assert(r2_ci_workspace_resolve(&w,idx,recall.activation,reader,src,&p)==R2_CI_WORKSPACE_READY && p.page.count==1 && p.page.records[0].id==a.id);
    r2_evidence_scoped_release(&p);
    assert(r2_ci_turn_reactivate(&r.maintenance,work,queue,idx,first.job,R2_CI_FOCUS_DIALOGUE,reader,src,&again)==R2_CI_TURN_OK && again.activation==recall.activation);
    assert(r2_ci_turn_reactivate(&r.maintenance,work,queue,idx,second.job,R2_CI_FOCUS_DIALOGUE,reader,src,&again)==R2_CI_TURN_CAPACITY && !again.activation);
    assert(r2_ci_turn_reactivate(&r.maintenance,work,queue,idx,second.job,R2_CI_FOCUS_TASK,reader,NULL,&again)==R2_CI_TURN_UNAVAILABLE && !again.activation);
    /* Rediscovery must restore observed owner availability. */
    assert(r2_ci_turn_publish(queue,idx,&a,reader,src,&again)==R2_CI_TURN_OK && again.job==first.job);
    R2CIThread t={0};assert(!r2_ci_thread_prepare(work,idx,&t));
    t.deps[0]=again.receipt;t.count=1;t.state=R2_CI_THREAD_ACTIVE;strcpy(t.note,"unfinished comparison");
    assert(!r2_ci_thread_save(work,idx,&t,reader,src));
    drain(&r,work,queue,idx,src);
    R2CIAttentionPage page={0};assert(!r2_ci_attention_page(work,idx,0,INT64_MAX,8,&page) && page.count==1 && page.items[0].thread==t.id && page.items[0].exact_revision);
    assert(sqlite3_total_changes(src)==sw);
    /* A real source correction returns through the same registry and
       durable delivery lane. It never creates a second historical turn. */
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='corrected reply' WHERE event_id=1;");
    sw=sqlite3_total_changes(src);
    assert(r2_ci_turn_reactivate(&r.maintenance,work,queue,idx,first.job,R2_CI_FOCUS_DIALOGUE,reader,src,&again)==R2_CI_TURN_STALE && !again.activation);
    assert(r2_ci_workspace_resolve(&w,idx,recall.activation,reader,src,&p)==R2_CI_WORKSPACE_STALE && !p.page.count);
    drain(&r,work,queue,idx,src);
    assert(r2_ci_thread_load(work,t.id,&t)==1 && t.state==R2_CI_THREAD_WAITING && !strcmp(t.note,"unfinished comparison"));
    R2CITrigger trigger={.thread=t.id,.checkpoint=t.version,.store=t.store,.kind=R2_CI_TRIGGER_REVISION,.state=R2_CI_TRIGGER_ARMED,.key=a,.baseline=t.deps[0].revision},observed={0};
    assert(!r2_ci_trigger_arm(work,&t,&trigger));
    assert(r2_ci_trigger_evaluate(work,idx,trigger.id,0,&observed)==R2_CI_PROSPECT_RECONSIDER);
    R2CITurnBridge corrected={0};assert(r2_ci_turn_publish(queue,idx,&a,reader,src,&corrected)==R2_CI_TURN_OK && corrected.job!=first.job);
    drain(&r,work,queue,idx,src);
    sql(work,"CREATE TRIGGER block_activation BEFORE UPDATE ON ci_workspace_meta BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_turn_reactivate(&r.maintenance,work,queue,idx,corrected.job,R2_CI_FOCUS_DIALOGUE,reader,src,&again)==R2_CI_TURN_RETRY && !again.activation);
    R2CIWorkspace unchanged={0};assert(!r2_ci_workspace_load(work,&unchanged) && r2_ci_workspace_equal(&w,&unchanged));
    sql(work,"DROP TRIGGER block_activation;");
    assert(r2_ci_turn_reactivate(&r.maintenance,work,queue,idx,corrected.job,R2_CI_FOCUS_DIALOGUE,reader,src,&again)==R2_CI_TURN_OK && again.activation==recall.activation && again.episode==recall.episode);
    assert(scalar(idx,"SELECT count(*) FROM ci_episode;")==2 && scalar(idx,"SELECT count(*) FROM ci_turn_receipt;")==3);
    assert(!r2_ci_attention_page(work,idx,0,INT64_MAX,8,&page) && page.count==1 && page.items[0].current && !page.items[0].exact_revision && page.items[0].unresolved==1);
    t.deps[0]=again.receipt;t.state=R2_CI_THREAD_ACTIVE;
    assert(!r2_ci_thread_save(work,idx,&t,reader,src));
    assert(r2_ci_trigger_evaluate(work,idx,trigger.id,0,&observed)==R2_CI_PROSPECT_OBSOLETE);
    assert(!r2_ci_attention_page(work,idx,0,INT64_MAX,8,&page) && page.count==1 && page.items[0].exact_revision && !page.items[0].unresolved);
    assert(sqlite3_total_changes(src)==sw);
    assert(!sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !sqlite3_close(src));
    puts("Cognitive native-turn recurrent circuit fixture passed.");return 0;
}
