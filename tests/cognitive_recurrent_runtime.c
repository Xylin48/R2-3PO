#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_recurrent.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static int stop(void *ctx){int *n=ctx;return --*n<=0;}
static R2CIThread thread(sqlite3 *work,sqlite3 *idx,R2CIRevision r)
{
    R2CIThread t={0};
    assert(!r2_ci_thread_prepare(work,idx,&t));
    t.deps[0]=r;t.count=1;strcpy(t.note,"unfinished comparison");
    assert(!r2_ci_thread_save(work,idx,&t,NULL,NULL));
    return t;
}
static R2CITrigger arm(sqlite3 *work,R2CIThread t,int64_t due)
{
    R2CITrigger v={.thread=t.id,.checkpoint=t.version,.store=t.store,.kind=R2_CI_TRIGGER_TIME,.state=R2_CI_TRIGGER_ARMED,.due=due};
    assert(!r2_ci_trigger_arm(work,&t,&v));return v;
}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*queue=NULL,*work=NULL,*wrong=NULL;
    char path[]="/tmp/r2-ci-recurrent-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && !close(fd));
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(":memory:",&idx) && !sqlite3_open(":memory:",&queue) && !sqlite3_open(path,&work));
    sql(src,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);INSERT INTO memories VALUES(1,'one','a','a','a');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    assert(!r2_ci_init(idx) && !r2_ci_revision_init(idx) && !r2_ci_registry_init(idx) && !r2_ci_consolidation_init(idx) && !r2_ci_delivery_init(idx) && !r2_ci_queue_init(queue,idx));
    size_t q[5]={1,1,1,1,1};
    assert(!r2_ci_workspace_db_init(work,q) && !r2_ci_thread_init(work) && !r2_ci_thread_reconcile_init(work) && !r2_ci_delivery_workspace_init(work,idx));
    R2EvidenceKey key={g,R2_EVIDENCE_MEMORY,1};R2CIRevision rev={0};R2EvidenceScopedPage p={0};R2CIRegistryOwner probe={0};
    assert(!r2_ci_revision_refresh(idx,&key,reader,src,&rev,&p));r2_evidence_scoped_release(&p);
    assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_MEMORY,reader,src,&probe));
    R2CIWorkspace w={0};int64_t activation=0;
    assert(!r2_ci_workspace_load(work,&w) && !r2_ci_workspace_activate(&w,idx,&rev,R2_CI_FOCUS_TASK,&activation) && !r2_ci_workspace_checkpoint(work,&w));
    R2CIThread a=thread(work,idx,rev),b=thread(work,idx,rev),saved={0};
    R2CIRecurrent r={0};R2CIRecurrentStep s={0};assert(!r2_ci_recurrent_init(&r,work,queue,idx));
#define STEP(now,limit) assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,now,limit,NULL,NULL,&s))
    int ww=sqlite3_total_changes(work),iw=sqlite3_total_changes(idx),sw=sqlite3_total_changes(src),stop_now=1;
    assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,1,stop,&stop_now,&s) && s.status==R2_CI_RECURRENT_YIELDED && !s.lane && r.next==R2_CI_RECURRENT_MAINTENANCE);
    assert(sqlite3_total_changes(work)==ww && sqlite3_total_changes(idx)==iw);
    int stop_later=2;
    assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,1,stop,&stop_later,&s) && s.status==R2_CI_RECURRENT_YIELDED && r.next==R2_CI_RECURRENT_MAINTENANCE);
    assert(r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,0,NULL,NULL,&s)==-1);
    assert(!sqlite3_open(":memory:",&wrong) && !r2_ci_queue_init(wrong,idx));
    assert(r2_ci_recurrent_step(&r,work,wrong,idx,reader,src,100,1,NULL,NULL,&s)==-1 && !s.lane && r.next==R2_CI_RECURRENT_MAINTENANCE);
    STEP(99,1);assert(s.lane==R2_CI_RECURRENT_MAINTENANCE && s.page.maintenance.attempted==1 && s.page.maintenance.delivery_steps==1);
    STEP(99,1);assert(s.lane==R2_CI_RECURRENT_ATTENTION && s.status==R2_CI_RECURRENT_PROGRESS && s.page.attention.items[0].thread==a.id && !s.sweep_complete);
    assert(r.attention.after==a.id && r.attention.through==b.id);
    /* An old workspace without prospective schema does not break other lanes. */
    STEP(99,1);assert(s.lane==R2_CI_RECURRENT_PROSPECTIVE && s.status==R2_CI_RECURRENT_BLOCKED && !r.prospective.after);
    assert(!r2_ci_trigger_init(work) && !r2_ci_trigger_scan_init(work));
    R2CITrigger ta=arm(work,a,100),tb=arm(work,b,200);
    R2CIThread c=thread(work,idx,rev);
    STEP(99,1);assert(s.lane==R2_CI_RECURRENT_MAINTENANCE && s.page.maintenance.attempted==1);
    STEP(99,1);assert(s.lane==R2_CI_RECURRENT_ATTENTION && s.page.attention.items[0].thread==b.id && s.sweep_complete && !r.attention.through);
    STEP(100,1);assert(s.lane==R2_CI_RECURRENT_PROSPECTIVE && s.page.prospective.items[0].trigger.id==ta.id && s.page.prospective.items[0].result==R2_CI_PROSPECT_RECONSIDER && !s.sweep_complete);
    R2CITrigger tc=arm(work,c,100);assert(r.prospective.through==tb.id);
    STEP(100,1);assert(s.lane==R2_CI_RECURRENT_MAINTENANCE);
    ww=sqlite3_total_changes(work);iw=sqlite3_total_changes(idx);
    STEP(100,1);assert(s.lane==R2_CI_RECURRENT_ATTENTION && s.page.attention.items[0].thread==a.id && r.attention.through==c.id);
    STEP(100,1);assert(s.lane==R2_CI_RECURRENT_PROSPECTIVE && s.page.prospective.items[0].trigger.id==tb.id && s.page.prospective.items[0].result==R2_CI_PROSPECT_WAIT && s.sweep_complete);
    assert(sqlite3_total_changes(work)==ww && sqlite3_total_changes(idx)==iw && sqlite3_total_changes(src)==sw);
    assert(r2_ci_thread_load(work,a.id,&saved)==1 && r2_ci_thread_equal(&saved,&a));
    assert(!r2_ci_trigger_close(work,&ta,R2_CI_TRIGGER_CANCELLED));
    /* Reopen the durable workspace; scan cursors are intentionally disposable. */
    assert(!sqlite3_close(work) && !sqlite3_open(path,&work) && !r2_ci_recurrent_init(&r,work,queue,idx));
    STEP(100,8);assert(s.lane==R2_CI_RECURRENT_MAINTENANCE);
    STEP(100,8);assert(s.lane==R2_CI_RECURRENT_ATTENTION && s.page.attention.count==3 && s.sweep_complete);
    STEP(100,8);assert(s.lane==R2_CI_RECURRENT_PROSPECTIVE && s.page.prospective.count==2 && s.page.prospective.items[0].trigger.id==tb.id && s.page.prospective.items[1].trigger.id==tc.id && s.page.prospective.items[1].result==R2_CI_PROSPECT_RECONSIDER);
    /* A bad middle thread withholds the page, not its healthy prefix
       forever. First narrow, then isolate the exact failed visit. */
    sql(work,"UPDATE ci_thread SET note=zeroblob(1) WHERE id=(SELECT min(id) FROM ci_thread "
        "WHERE id>(SELECT min(id) FROM ci_thread));");
    R2CIAttentionPage page={0};R2CIPageFault fault={0};
    assert(r2_ci_attention_page_observed(work,idx,0,c.id,8,&page,&fault)==-1 &&
        !page.count && fault.id==b.id && fault.before==1);
    assert(r2_ci_attention_page(work,idx,0,c.id,8,&page)==-1 && !page.count);
    ww=sqlite3_total_changes(work);iw=sqlite3_total_changes(idx);
    r.next=R2_CI_RECURRENT_ATTENTION;STEP(100,8);
    assert(s.status==R2_CI_RECURRENT_BLOCKED && s.fault.id==b.id && s.fault.before==1 &&
        !r.attention.after && r.attention.through==c.id &&
        (r.narrow_discovery&R2_CI_DISCOVERY_ATTENTION));
    r.next=R2_CI_RECURRENT_ATTENTION;STEP(100,8);
    assert(s.status==R2_CI_RECURRENT_PROGRESS && s.page.attention.count==1 &&
        s.page.attention.items[0].thread==a.id && r.attention.after==a.id);
    r.next=R2_CI_RECURRENT_ATTENTION;STEP(100,8);
    assert(s.status==R2_CI_RECURRENT_BLOCKED && s.fault.id==b.id && !s.fault.before &&
        r.attention.after==b.id && !s.sweep_complete);
    r.next=R2_CI_RECURRENT_ATTENTION;STEP(100,8);
    assert(s.status==R2_CI_RECURRENT_PROGRESS && s.page.attention.count==1 &&
        s.page.attention.items[0].thread==c.id && !s.sweep_complete && !r.attention.through);
    /* The same malformed thread is the first remaining armed trigger's
       dependency. Its failure cannot suppress the later armed reminder. */
    r.next=R2_CI_RECURRENT_PROSPECTIVE;STEP(100,8);
    assert(s.status==R2_CI_RECURRENT_BLOCKED && s.fault.id==tb.id && !s.fault.before &&
        r.prospective.after==tb.id);
    r.next=R2_CI_RECURRENT_PROSPECTIVE;STEP(100,8);
    assert(s.status==R2_CI_RECURRENT_PROGRESS && s.page.prospective.count==1 &&
        s.page.prospective.items[0].trigger.id==tc.id && !s.sweep_complete);
    assert(sqlite3_total_changes(work)==ww && sqlite3_total_changes(idx)==iw &&
        sqlite3_get_autocommit(work) && sqlite3_get_autocommit(idx));
    sql(work,"UPDATE ci_thread SET note='unfinished comparison' WHERE typeof(note)='blob';");
    assert(r2_ci_thread_load(work,b.id,&saved)==1 && r2_ci_thread_equal(&saved,&b));
    r.next=R2_CI_RECURRENT_ATTENTION;STEP(100,8);
    assert(s.status==R2_CI_RECURRENT_PROGRESS && s.page.attention.count==3 && s.sweep_complete);
    r.next=R2_CI_RECURRENT_PROSPECTIVE;STEP(100,8);
    assert(s.status==R2_CI_RECURRENT_PROGRESS && s.page.prospective.count==2 && s.sweep_complete);
    assert(!sqlite3_close(wrong) && !sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !sqlite3_close(src) && !unlink(path));
    puts("Cognitive recurrent coordinator fixture passed.");return 0;
}
