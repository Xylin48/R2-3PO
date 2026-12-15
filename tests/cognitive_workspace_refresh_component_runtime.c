#define _POSIX_C_SOURCE 200809L
/* Native workspace-refresh component fixture; not full recurrent runtime. */
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_turn_bridge.h"
#include "r2_ci_workspace_refresh.h"
#include <assert.h>
#include <stdio.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
typedef struct {sqlite3 *source,*changed;const char *statement;int calls,on_call;} Fault;
static int fault_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fault *f=ctx;int rc=reader(f->source,owner,after,through,limit,out);
    if(++f->calls==f->on_call) {assert(!rc && sqlite3_get_autocommit(f->changed));sql(f->changed,f->statement);}
    return rc;
}
static sqlite3 *clone(sqlite3 *source)
{
    sqlite3 *copy=NULL;
    assert(sqlite3_open(":memory:",&copy)==SQLITE_OK);
    sqlite3_backup *backup=sqlite3_backup_init(copy,"main",source,"main");
    assert(backup && sqlite3_backup_step(backup,-1)==SQLITE_DONE && sqlite3_backup_finish(backup)==SQLITE_OK);
    return copy;
}
typedef struct {sqlite3 *source,*work;int64_t activation;int calls;} Suspend;
static int suspend_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Suspend *f=ctx;
    int rc=reader(f->source,owner,after,through,limit,out);
    if(++f->calls==2) {
        R2CIWorkspace w={0};
        assert(!rc && !r2_ci_workspace_load(f->work,&w));
        assert(!r2_ci_workspace_deactivate(&w,f->activation,0) && !r2_ci_workspace_checkpoint(f->work,&w));
    }
    return rc;
}
static void drain(R2CICoordinator *c,sqlite3 *work,sqlite3 *queue,sqlite3 *index,sqlite3 *source)
{
    for(int i=0;i<100;i++) {
        R2CITick t={0};assert(!r2_ci_coordinator_tick(c,work,queue,index,reader,source,8,NULL,NULL,&t) && !t.blocked);
        if(t.idle==3) return;
    }
    assert(!"component coordinator did not drain");
}
static void assert_workspace(sqlite3 *work,const R2CIWorkspace *expected)
{
    R2CIWorkspace actual={0};assert(!r2_ci_workspace_load(work,&actual) && r2_ci_workspace_equal(expected,&actual));
}
int main(void)
{
    sqlite3 *src=NULL,*index=NULL,*queue=NULL,*work=NULL;
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(":memory:",&index) && !sqlite3_open(":memory:",&queue) && !sqlite3_open(":memory:",&work));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'same question','same reply'),(2,'same question','same reply');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    assert(!r2_ci_init(index) && !r2_ci_revision_init(index) && !r2_ci_registry_init(index) &&
        !r2_ci_consolidation_init(index) && !r2_ci_delivery_init(index) && !r2_ci_queue_init(queue,index));
    size_t q[5]={1,1,1,1,1};assert(!r2_ci_workspace_db_init(work,q) && !r2_ci_thread_init(work) &&
        !r2_ci_thread_reconcile_init(work) && !r2_ci_delivery_workspace_init(work,index));
    R2CICoordinator c={0};assert(!r2_ci_coordinator_init(&c,work,queue,index));
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1};
    R2CITurnBridge first={0},active={0};
    assert(r2_ci_turn_publish(queue,index,&a,reader,src,&first)==R2_CI_TURN_OK);
    drain(&c,work,queue,index,src);
    assert(r2_ci_turn_reactivate(&c,work,queue,index,first.job,R2_CI_FOCUS_DIALOGUE,reader,src,&active)==R2_CI_TURN_OK);
    R2CIWorkspace before={0};assert(!r2_ci_workspace_load(work,&before) && before.count==1);
    R2CICueRefresh v={0};R2CIPageFault fault={0};
    assert(r2_ci_workspace_refresh_next_observed(&c,work,queue,index,0,INT64_MAX,reader,src,&v,&fault)==1 &&
        v.activation==active.activation && !v.job && !fault.id && v.observed==R2_CI_RESOLVED);
    assert_workspace(work,&before);
    sql(index,"CREATE TEMP TABLE saved_target AS SELECT token FROM ci_consolidation_meta;"
        "CREATE TEMP TABLE saved_journal AS SELECT token FROM ci_change_meta;");
    const char *mutations[]={"UPDATE ci_consolidation_meta SET token=randomblob(16);",
        "UPDATE ci_change_meta SET token=randomblob(16);"};
    const char *restorations[]={"UPDATE ci_consolidation_meta SET token=(SELECT token FROM temp.saved_target);",
        "UPDATE ci_change_meta SET token=(SELECT token FROM temp.saved_journal);"};
    for(size_t i=0;i<2;i++) for(int call=1;call<=2;call++) {
        R2CIRegistryOwner owner_before={0},owner_after={0};R2CIRevision rev_before={0},rev_after={0};
        assert(r2_ci_registry_read(index,R2_EVIDENCE_LIFE_LOG,&owner_before)==1 && r2_ci_revision_read(index,&a,&rev_before)==1);
        int64_t events=scalar(index,"SELECT count(*) FROM ci_change;");
        Fault f={src,index,mutations[i],0,call};
        assert(r2_ci_workspace_refresh_next_observed(&c,work,queue,index,0,INT64_MAX,fault_reader,&f,&v,&fault)==-1 &&
            f.calls==call && !fault.id && !v.activation);
        assert(r2_ci_registry_read(index,R2_EVIDENCE_LIFE_LOG,&owner_after)==1 &&
            owner_after.observation==owner_before.observation+(call==2));
        assert(r2_ci_revision_read(index,&a,&rev_after)==1 && rev_after.observation==rev_before.observation &&
            r2_ci_revision_matches(&rev_before,&rev_after) && scalar(index,"SELECT count(*) FROM ci_change;")==events &&
            scalar(queue,"SELECT count(*) FROM ci_job;")==1);
        assert_workspace(work,&before);sql(index,restorations[i]);
    }
    /* No changed native record is needed to report an outage. */
    assert(r2_ci_workspace_refresh_next_observed(&c,work,queue,index,0,INT64_MAX,reader,NULL,&v,&fault)==1 &&
        v.observed==R2_CI_UNAVAILABLE && !v.job && !fault.id);
    assert_workspace(work,&before);
    sqlite3 *old_source=clone(src),*old_index=clone(index);
    assert(!r2_ci_init(old_index) && !r2_ci_revision_init(old_index));
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='new observation' WHERE event_id=1;");
    int64_t writes=sqlite3_total_changes64(src);
    assert(r2_ci_workspace_refresh_next_observed(&c,work,queue,index,0,INT64_MAX,reader,src,&v,&fault)==1 &&
        v.observed==R2_CI_INVALID && v.job>first.job && v.latest.revision==active.receipt.revision+1 && !fault.id);
    int64_t new_job=v.job;
    assert(r2_ci_workspace_refresh_next_observed(&c,work,queue,index,0,INT64_MAX,reader,src,&v,&fault)==1 &&
        v.job==new_job && scalar(queue,"SELECT count(*) FROM ci_job;")==2);
    assert_workspace(work,&before);drain(&c,work,queue,index,src);
    assert(scalar(index,"SELECT count(*) FROM ci_episode;")==1 && scalar(index,"SELECT count(*) FROM ci_turn_receipt;")==2 &&
        sqlite3_total_changes64(src)==writes);
    assert(r2_ci_workspace_refresh_next_observed(&c,work,queue,index,active.activation,INT64_MAX,reader,src,&v,&fault)==0 && !v.activation);
    assert_workspace(work,&before);

    /* Reactivate the actual acknowledged correction, then observe an
       independent older native/index copy with its original identities.
       Catch its observation count up without changing its old content. */
    R2CITurnBridge corrected={0};
    assert(r2_ci_turn_reactivate(&c,work,queue,index,new_job,R2_CI_FOCUS_DIALOGUE,reader,src,&corrected)==R2_CI_TURN_OK &&
        corrected.activation==active.activation);
    R2CIWorkspace saved={0};
    assert(!r2_ci_workspace_load(work,&saved) && saved.items[0].receipt.revision==corrected.receipt.revision);
    R2CIRevision old={0};R2EvidenceScopedPage payload={0};
    do {
        assert(!r2_ci_revision_refresh(old_index,&a,reader,old_source,&old,&payload) && old.status==R2_CI_RESOLVED);
        r2_evidence_scoped_release(&payload);
    } while(old.observation<=saved.items[0].receipt.observation);
    assert(old.revision<saved.items[0].receipt.revision);
    assert(r2_ci_workspace_refresh_next_observed(&c,work,queue,old_index,0,INT64_MAX,reader,old_source,&v,&fault)==1 &&
        v.observed==R2_CI_INVALID && !v.job && !fault.id &&
        v.latest.revision<saved.items[0].receipt.revision);
    assert_workspace(work,&saved);
    sql(old_source,"UPDATE r2_log_pending_conversations SET assistant_text='different branch' WHERE event_id=1;");
    assert(r2_ci_workspace_refresh_next_observed(&c,work,queue,old_index,0,INT64_MAX,reader,old_source,&v,&fault)==1 &&
        v.observed==R2_CI_INVALID && !v.job && !fault.id &&
        v.latest.revision==saved.items[0].receipt.revision &&
        !r2_ci_revision_matches(&v.latest,&saved.items[0].receipt));
    assert(scalar(queue,"SELECT count(*) FROM ci_job;")==2);
    assert_workspace(work,&saved);
    assert(!sqlite3_close(old_index) && !sqlite3_close(old_source));

    /* Actual suspension during the native read changes the selected
       workspace snapshot without replacing any database identity.
       The observation can persist; admission/visit may not. */
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='third observation' WHERE event_id=1;");
    Suspend suspended={src,work,corrected.activation,0};
    assert(r2_ci_workspace_refresh_next_observed(&c,work,queue,index,0,INT64_MAX,suspend_reader,&suspended,&v,&fault)==-1 &&
        suspended.calls==2 && !v.activation && !fault.id &&
        scalar(queue,"SELECT count(*) FROM ci_job;")==2);
    assert(!r2_ci_workspace_deactivate(&saved,corrected.activation,0));
    assert_workspace(work,&saved);
    assert(r2_ci_revision_read(index,&a,&old)==1 && old.revision==corrected.receipt.revision+1);
    assert(!sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(index) && !sqlite3_close(src));
    puts("Native workspace refresh component fixture passed.");return 0;
}
