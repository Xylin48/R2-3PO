#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prospective_scan.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static R2CIRevision refresh(sqlite3 *idx,sqlite3 *src,R2EvidenceKey key)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};assert(!r2_ci_revision_refresh(idx,&key,reader,src,&r,&p));r2_evidence_scoped_release(&p);return r;
}
static R2CIThread make(sqlite3 *db,sqlite3 *idx,R2CIRevision r)
{
    R2CIThread t={0};assert(!r2_ci_thread_prepare(db,idx,&t));t.deps[0]=r;t.count=1;strcpy(t.note,"unfinished comparison");assert(!r2_ci_thread_save(db,idx,&t,NULL,NULL));return t;
}
static R2CITrigger proposal(R2CIThread t,R2CITriggerKind kind)
{return (R2CITrigger){.thread=t.id,.checkpoint=t.version,.store=t.store,.kind=kind,.state=R2_CI_TRIGGER_ARMED};}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*db=NULL;
    char path[]="/tmp/r2-ci-prospect-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && !close(fd));
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(":memory:",&idx) && !sqlite3_open(path,&db));
    sql(src,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);INSERT INTO memories VALUES(1,'one','a','a','a');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    assert(!r2_ci_init(idx) && !r2_ci_revision_init(idx) && !r2_ci_registry_init(idx) && !r2_ci_consolidation_init(idx));
    size_t q[5]={1,1,1,1,1};assert(!r2_ci_workspace_db_init(db,q) && !r2_ci_thread_init(db) && !r2_ci_trigger_init(db));
    assert(r2_ci_trigger_init(src)==-1 && r2_ci_trigger_init(idx)==-1);
    R2EvidenceKey k={g,R2_EVIDENCE_MEMORY,1};R2CIRevision r=refresh(idx,src,k);R2CIRegistryOwner probe={0};assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_MEMORY,reader,src,&probe));
    for(int i=0;i<4;i++) r=refresh(idx,src,k);
    R2CIThread a=make(db,idx,r),b=make(db,idx,r),c=make(db,idx,r),saved={0};
    R2CITrigger time=proposal(a,R2_CI_TRIGGER_TIME),context=proposal(b,R2_CI_TRIGGER_CONTEXT),revision=proposal(c,R2_CI_TRIGGER_REVISION),out={0};time.due=100;context.key=k;revision.key=k;revision.baseline=r.revision;
    sql(db,"CREATE TRIGGER alter_arm AFTER INSERT ON ci_trigger BEGIN UPDATE ci_trigger SET state=2 WHERE id=new.id; END;");
    assert(r2_ci_trigger_arm(db,&a,&time)==-1 && !time.id);sql(db,"DROP TRIGGER alter_arm;");
    assert(!r2_ci_trigger_arm(db,&a,&time) && !r2_ci_trigger_arm(db,&b,&context) && !r2_ci_trigger_arm(db,&c,&revision));
    assert(!r2_ci_trigger_scan_init(db));
    R2CITriggerPage page={0};
    assert(!r2_ci_trigger_page(db,idx,0,NULL,99,0,INT64_MAX,2,&page) && page.count==2 && page.has_more && page.items[0].trigger.id==time.id && page.items[0].result==R2_CI_PROSPECT_WAIT);
    assert(!r2_ci_trigger_page(db,idx,0,NULL,99,page.next_after,INT64_MAX,2,&page) && page.count==1 && !page.has_more && page.items[0].trigger.id==revision.id);
    assert(!r2_ci_trigger_page(db,idx,R2_CI_TRIGGER_TIME,NULL,99,0,INT64_MAX,8,&page) && !page.count);
    assert(!r2_ci_trigger_page(db,idx,R2_CI_TRIGGER_TIME,NULL,100,0,INT64_MAX,8,&page) && page.count==1 && page.items[0].result==R2_CI_PROSPECT_RECONSIDER);
    R2CITrigger repeat=proposal(a,R2_CI_TRIGGER_TIME);repeat.due=100;assert(!r2_ci_trigger_arm(db,&a,&repeat) && repeat.id==time.id);repeat.id=0;repeat.due=101;assert(r2_ci_trigger_arm(db,&a,&repeat)==-1);
    int ww=sqlite3_total_changes(db),iw=sqlite3_total_changes(idx),sw=sqlite3_total_changes(src);
    assert(r2_ci_trigger_evaluate(db,idx,time.id,99,&out)==R2_CI_PROSPECT_WAIT && r2_ci_trigger_evaluate(db,idx,time.id,100,&out)==R2_CI_PROSPECT_RECONSIDER);
    assert(r2_ci_trigger_evaluate(db,idx,context.id,100,&out)==R2_CI_PROSPECT_WAIT && r2_ci_trigger_evaluate(db,idx,revision.id,100,&out)==R2_CI_PROSPECT_WAIT);
    assert(sqlite3_total_changes(db)==ww && sqlite3_total_changes(idx)==iw && sqlite3_total_changes(src)==sw);
    /* A revision reminder belongs to the full original dependency, not
       just its revision number. A restored index may be older or divergent. */
    sql(idx,"CREATE TEMP TABLE saved_revision AS SELECT * FROM ci_source_revision;");
    sql(idx,"UPDATE ci_source_revision SET observation=revision;");
    assert(r2_ci_trigger_evaluate(db,idx,revision.id,100,&out)==R2_CI_PROSPECT_UNKNOWN);
    sql(idx,"UPDATE ci_source_revision SET observation=(SELECT observation FROM temp.saved_revision),digest=randomblob(32);");
    assert(r2_ci_trigger_evaluate(db,idx,revision.id,100,&out)==R2_CI_PROSPECT_UNKNOWN);
    sql(idx,"UPDATE ci_source_revision SET digest=(SELECT digest FROM temp.saved_revision);");
    sql(db,"UPDATE ci_trigger SET baseline=baseline+1 WHERE kind=3;");
    assert(r2_ci_trigger_evaluate(db,idx,revision.id,100,&out)==R2_CI_PROSPECT_ERROR && !out.id);
    R2CIPageFault fault={0};
    assert(r2_ci_trigger_page_observed(db,idx,0,NULL,100,0,INT64_MAX,8,&page,&fault)==-1 &&
        !page.count && fault.id==revision.id && fault.before==2);
    sql(db,"UPDATE ci_trigger SET baseline=baseline-1 WHERE kind=3;");
    r=refresh(idx,src,k);
    assert(r2_ci_trigger_evaluate(db,idx,revision.id,100,&out)==R2_CI_PROSPECT_WAIT);
    /* Check restored malformed integers before C enum narrowing. */
    sql(db,"PRAGMA ignore_check_constraints=ON;");
    const char *faults[]={
        "UPDATE ci_trigger SET kind=kind+4294967296 WHERE id=1;",
        "UPDATE ci_trigger SET state=state+4294967296 WHERE id=1;",
        "UPDATE ci_trigger SET owner=4294967296 WHERE id=1;",
        "UPDATE ci_trigger SET generation=zeroblob(16) WHERE id=1;"
    };
    for(size_t i=0;i<sizeof(faults)/sizeof(faults[0]);i++) {
        sql(db,"BEGIN IMMEDIATE;");sql(db,faults[i]);
        assert(r2_ci_trigger_read_tx(db,time.id,&out)==-1 && !out.id);
        sql(db,"ROLLBACK;");
    }
    sql(db,"PRAGMA ignore_check_constraints=OFF;");

    R2CIWorkspace w={0};int64_t activation=0;assert(!r2_ci_workspace_load(db,&w) && !r2_ci_workspace_activate(&w,idx,&r,R2_CI_FOCUS_TASK,&activation) && !r2_ci_workspace_checkpoint(db,&w));
    assert(r2_ci_trigger_evaluate(db,idx,context.id,100,&out)==R2_CI_PROSPECT_RECONSIDER);
    assert(!r2_ci_trigger_page(db,idx,R2_CI_TRIGGER_CONTEXT,&k,100,0,INT64_MAX,8,&page) && page.count==1 && page.items[0].result==R2_CI_PROSPECT_RECONSIDER);
    sql(src,"UPDATE memories SET memory='corrected' WHERE id=1;");r=refresh(idx,src,k);
    assert(r2_ci_trigger_evaluate(db,idx,context.id,100,&out)==R2_CI_PROSPECT_UNKNOWN && r2_ci_trigger_evaluate(db,idx,revision.id,100,&out)==R2_CI_PROSPECT_RECONSIDER);
    sql(idx,"UPDATE ci_source_revision SET observation=revision;");
    assert(r2_ci_trigger_evaluate(db,idx,revision.id,100,&out)==R2_CI_PROSPECT_UNKNOWN);
    do {r=refresh(idx,src,k);} while(r.observation<c.deps[0].observation+1);
    assert(r2_ci_trigger_evaluate(db,idx,revision.id,100,&out)==R2_CI_PROSPECT_RECONSIDER);

    assert(!r2_ci_trigger_page(db,idx,R2_CI_TRIGGER_REVISION,&k,100,0,INT64_MAX,8,&page) && page.count==1 && page.items[0].result==R2_CI_PROSPECT_RECONSIDER);
    assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_MEMORY,reader,NULL,&probe));assert(r2_ci_trigger_evaluate(db,idx,revision.id,100,&out)==R2_CI_PROSPECT_UNKNOWN);
    assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_MEMORY,reader,src,&probe));
    assert(r2_ci_thread_load(db,c.id,&saved)==1 && r2_ci_thread_equal(&c,&saved));
    assert(!r2_ci_trigger_close(db,&time,R2_CI_TRIGGER_CANCELLED));
    assert(sqlite3_close(db)==SQLITE_OK && sqlite3_open(path,&db)==SQLITE_OK && !r2_ci_trigger_init(db));
    assert(r2_ci_trigger_evaluate(db,idx,time.id,1000,&out)==R2_CI_PROSPECT_CLOSED && out.state==R2_CI_TRIGGER_CANCELLED);
    repeat=proposal(a,R2_CI_TRIGGER_TIME);repeat.due=100;assert(!r2_ci_trigger_arm(db,&a,&repeat) && repeat.state==R2_CI_TRIGGER_CANCELLED);
    assert(r2_ci_trigger_close(db,&time,R2_CI_TRIGGER_REVIEWED)==-1);
    assert(!r2_ci_trigger_page(db,idx,R2_CI_TRIGGER_TIME,NULL,1000,0,INT64_MAX,8,&page) && !page.count);
    b.stage++;assert(!r2_ci_thread_save(db,idx,&b,NULL,NULL));assert(r2_ci_trigger_evaluate(db,idx,context.id,100,&out)==R2_CI_PROSPECT_OBSOLETE);
    assert(!r2_ci_trigger_page(db,idx,R2_CI_TRIGGER_CONTEXT,&k,100,0,INT64_MAX,8,&page) && page.count==1 && page.items[0].result==R2_CI_PROSPECT_OBSOLETE);
    assert(!r2_ci_trigger_close(db,&revision,R2_CI_TRIGGER_REVIEWED));assert(r2_ci_trigger_evaluate(db,idx,revision.id,100,&out)==R2_CI_PROSPECT_CLOSED);
    assert(!sqlite3_close(db) && !sqlite3_close(idx) && !sqlite3_close(src) && !unlink(path));
    puts("Cognitive prospective memory trigger fixture passed.");return 0;
}
