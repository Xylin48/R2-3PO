#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_thread.h"
#include "r2_ci_test_rollback.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
typedef struct {sqlite3 *source,*index;int on_call,calls;} BindingFault;
static int replace_target_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    BindingFault *f=ctx;int rc=reader(f->source,owner,after,through,limit,out);
    if(++f->calls==f->on_call) {
        assert(!rc && sqlite3_get_autocommit(f->index));
        sql(f->index,"UPDATE ci_consolidation_meta SET token=randomblob(16);");
    }
    return rc;
}
static R2CIRevision refresh(sqlite3 *idx,sqlite3 *source,R2EvidenceKey key)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};assert(r2_ci_revision_refresh(idx,&key,reader,source,&r,&p)==0 && r.status==R2_CI_RESOLVED);
    r2_evidence_scoped_release(&p);return r;
}
static sqlite3 *checkpoint_copy(sqlite3 *db)
{
    sqlite3 *copy=NULL;
    assert(sqlite3_open(":memory:",&copy)==SQLITE_OK);
    sqlite3_backup *backup=sqlite3_backup_init(copy,"main",db,"main");
    assert(backup && sqlite3_backup_step(backup,-1)==SQLITE_DONE && sqlite3_backup_finish(backup)==SQLITE_OK);
    return copy;
}
static int deny_checkpoint_commit(void *context){(void)context;return 1;}
/* Independent stopped copies can commit different contents at the same
 * thread version. The saved base must include the exact prior contents. */
static void checkpoint_fork(sqlite3 *db,sqlite3 *idx,int64_t id)
{
    sqlite3 *left=checkpoint_copy(db),*right=checkpoint_copy(db);
    R2CIThread a={0},b={0},actual={0};
    assert(r2_ci_thread_load(left,id,&a)==1 && r2_ci_thread_load(right,id,&b)==1 &&
        r2_ci_thread_equal(&a,&b));
    strcpy(a.note,"left checkpoint");strcpy(b.note,"right checkpoint");
    assert(!r2_ci_thread_save(left,idx,&a,NULL,NULL) && !r2_ci_thread_save(right,idx,&b,NULL,NULL) &&
        a.version==b.version && !r2_ci_thread_equal(&a,&b));
    a.stage++;
    int64_t version=a.version;
    assert(r2_ci_thread_save(right,idx,&a,NULL,NULL)==1 && a.version==version &&
        sqlite3_get_autocommit(right) && r2_ci_thread_load(right,id,&actual)==1 &&
        r2_ci_thread_equal(&actual,&b));
    R2CITestRollbackFault failed_release={0};
    assert(!r2_ci_test_rollback_install(right,&failed_release,1));
    assert(r2_ci_thread_save(right,idx,&a,NULL,NULL)==-1 && a.version==version &&
        !sqlite3_get_autocommit(right));
    assert(!r2_ci_test_rollback_release(right,&failed_release));
    assert(r2_ci_thread_load(right,id,&actual)==1 && r2_ci_thread_equal(&actual,&b));
    assert(!r2_ci_thread_save(left,idx,&a,NULL,NULL));
    sqlite3 *same=checkpoint_copy(left);a.stage++;
    unsigned char base[R2_CI_DIGEST_BYTES];
    memcpy(base,a.checkpoint_digest,sizeof(base));version=a.version;
    sqlite3_commit_hook(same,deny_checkpoint_commit,NULL);
    assert(r2_ci_thread_save(same,idx,&a,NULL,NULL)==-1 && a.version==version &&
        !memcmp(base,a.checkpoint_digest,sizeof(base)) && sqlite3_get_autocommit(same));
    sqlite3_commit_hook(same,NULL,NULL);
    assert(!r2_ci_thread_save(same,idx,&a,NULL,NULL) && r2_ci_thread_load(same,id,&actual)==1 &&
        r2_ci_thread_equal(&actual,&a) && !memcmp(actual.checkpoint_digest,a.checkpoint_digest,sizeof(base)));
    /* Diverge only a dependency receipt, retaining the same counter. */
    sql(same,"UPDATE ci_thread_dep SET observation=observation+1 WHERE ordinal=1;");
    R2CIThread altered={0};
    assert(r2_ci_thread_load(same,id,&altered)==1 && altered.version==a.version &&
        !r2_ci_thread_equal(&altered,&a));
    a.stage++;version=a.version;
    assert(r2_ci_thread_save(same,idx,&a,NULL,NULL)==1 && a.version==version &&
        r2_ci_thread_load(same,id,&actual)==1 && r2_ci_thread_equal(&actual,&altered));
    assert(sqlite3_close(same)==SQLITE_OK && sqlite3_close(right)==SQLITE_OK && sqlite3_close(left)==SQLITE_OK);
}
int main(void)
{
    sqlite3 *source=NULL,*idx=NULL,*db=NULL,*other=NULL;
    char path[]="/tmp/r2-ci-thread-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK && sqlite3_open(":memory:",&idx)==SQLITE_OK);
    sql(source,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);INSERT INTO memories VALUES(1,'one','a','a','a'),(2,'two','a','a','a');");
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    assert(r2_ci_init(idx)==0 && r2_ci_revision_init(idx)==0 && r2_ci_registry_init(idx)==0 && r2_ci_consolidation_init(idx)==0);
    size_t quota[5]={1,1,1,1,1};assert(sqlite3_open(path,&db)==SQLITE_OK && r2_ci_workspace_db_init(db,quota)==0 && r2_ci_thread_init(db)==0);
    assert(r2_ci_thread_init(source)==-1 && r2_ci_thread_init(idx)==-1);
    R2CIThread t={0},saved={0};assert(r2_ci_thread_prepare(db,idx,&t)==0);
    R2EvidenceKey k={g,R2_EVIDENCE_MEMORY,1},k2={g,R2_EVIDENCE_MEMORY,2};
    t.deps[0]=refresh(idx,source,k);t.deps[1]=refresh(idx,source,k2);t.count=2;t.stage=3;strcpy(t.note,"unfinished comparison");
    for(int i=0;i<4;i++) t.deps[0]=refresh(idx,source,k);
    int writes=sqlite3_total_changes(source);
    assert(r2_ci_thread_save(db,idx,&t,NULL,NULL)==0 && t.id>0 && t.version==1);
    assert(r2_ci_thread_load(db,t.id,&saved)==1 && r2_ci_thread_equal(&saved,&t));
    checkpoint_fork(db,idx,t.id);
    R2CIWorkspace w={0};assert(r2_ci_workspace_load(db,&w)==0 && w.count==0);
    int64_t activation=0;assert(r2_ci_workspace_activate(&w,idx,&t.deps[0],R2_CI_FOCUS_TASK,&activation)==0);
    assert(r2_ci_workspace_checkpoint(db,&w)==0);
    /* A12–A14: use a separate connection for the stale worker, retire
       the task activation, replace it with foreground evidence, then
       reopen the store. The durable thread owns its own dependencies. */
    sqlite3 *worker=NULL;
    R2CIWorkspace worker_view={0},foreground_view={0};
    assert(sqlite3_open(path,&worker)==SQLITE_OK && r2_ci_workspace_load(worker,&worker_view)==0);
    assert(worker_view.count==1 && worker_view.items[0].id==activation);
    int64_t foreground_activation=0;
    assert(r2_ci_workspace_deactivate(&w,activation,1)==0 &&
        r2_ci_workspace_activate(&w,idx,&t.deps[1],R2_CI_FOCUS_REQUEST,&foreground_activation)==0 &&
        foreground_activation>activation && r2_ci_workspace_checkpoint(db,&w)==0);
    /* The obsolete worker has a valid local mutation but cannot publish
       it over the newer durable foreground generation. */
    assert(r2_ci_workspace_deactivate(&worker_view,activation,0)==0);
    assert(r2_ci_workspace_checkpoint(worker,&worker_view)==-1);
    assert(r2_ci_workspace_load(worker,&foreground_view)==0 &&
        foreground_view.generation==w.generation && foreground_view.count==1 &&
        foreground_view.items[0].id==foreground_activation &&
        foreground_view.items[0].priority==R2_CI_FOCUS_REQUEST &&
        foreground_view.items[0].state==R2_CI_ACTIVE);
    assert(sqlite3_close(worker)==SQLITE_OK);
    assert(r2_ci_thread_load(db,t.id,&saved)==1 && r2_ci_thread_equal(&saved,&t));
    assert(sqlite3_close(db)==SQLITE_OK && sqlite3_open(path,&db)==SQLITE_OK && r2_ci_workspace_db_init(db,quota)==0 && r2_ci_thread_init(db)==0);
    assert(r2_ci_workspace_load(db,&foreground_view)==0 &&
        foreground_view.generation==w.generation && foreground_view.count==1 &&
        foreground_view.items[0].id==foreground_activation);
    R2EvidenceScopedPage original={0};
    assert(r2_ci_workspace_resolve(&foreground_view,idx,activation,reader,source,&original)==R2_CI_WORKSPACE_INACTIVE &&
        !original.page.records);
    assert(reader(source,R2_EVIDENCE_MEMORY,0,1,1,&original)==0 && original.page.count==1);
    const R2EvidenceRecord *native=&original.page.records[0];
    const R2EvidenceField *payload=&native->fields[R2_EVIDENCE_MEMORY_TEXT];
    assert(native->id==1 && payload->type==R2_EVIDENCE_TEXT &&
        payload->length==3 && !memcmp(payload->bytes,"one",3));
    r2_evidence_scoped_release(&original);
    assert(sqlite3_total_changes(source)==writes);
    assert(r2_ci_thread_load(db,t.id,&t)==1 && t.stage==3 && !strcmp(t.note,"unfinished comparison"));
    R2CIThread stale=t;t.state=R2_CI_THREAD_ACTIVE;
    assert(r2_ci_thread_save(db,idx,&t,reader,NULL)==1 && t.version==1);
    assert(r2_ci_thread_load(db,t.id,&saved)==1 && saved.state==R2_CI_THREAD_SUSPENDED);
    R2CIThread original_thread=saved;
    sql(idx,"UPDATE ci_source_revision SET observation=revision WHERE owner=1 AND native_id=1;");
    assert(r2_ci_thread_save(db,idx,&t,reader,source)==1 && t.version==1 &&
        r2_ci_thread_load(db,t.id,&saved)==1 && r2_ci_thread_equal(&saved,&original_thread));
    R2CIRevision latest={0};
    do {latest=refresh(idx,source,k);} while(latest.observation<t.deps[0].observation);
    sql(idx,"CREATE TEMP TABLE saved_target AS SELECT token FROM ci_consolidation_meta;");
    /* Replace the target first during the owner probe, then during the
       exact dependency refresh. Neither may activate the thread. */
    for(int call=1;call<=2;call++) {
        R2CIRegistryOwner before={0},after={0};
        int have=r2_ci_registry_read(idx,R2_EVIDENCE_MEMORY,&before);assert(have>=0);
        assert(r2_ci_revision_read(idx,&k,&latest)==1);
        BindingFault fault={source,idx,call,0};
        assert(r2_ci_thread_save(db,idx,&t,replace_target_reader,&fault)==-1 && fault.calls==call && t.version==1 &&
            r2_ci_thread_load(db,t.id,&saved)==1 && r2_ci_thread_equal(&saved,&original_thread));
        R2CIRevision observed={0};
        assert(r2_ci_revision_read(idx,&k,&observed)==1 && observed.observation==latest.observation);
        if(call==1) assert(r2_ci_registry_read(idx,R2_EVIDENCE_MEMORY,&after)==have && after.observation==before.observation);
        sql(idx,"UPDATE ci_consolidation_meta SET token=(SELECT token FROM temp.saved_target);");
    }
    assert(r2_ci_thread_save(db,idx,&t,reader,source)==0 && t.version==2 && t.state==R2_CI_THREAD_ACTIVE);
    assert(sqlite3_open(path,&other)==SQLITE_OK);stale.stage=99;
    assert(r2_ci_thread_save(other,idx,&stale,NULL,NULL)==1);
    t.state=R2_CI_THREAD_WAITING;t.stage=4;
    /* Simulate damaged restored rows that bypass SQLite CHECK clauses. */
    sql(db,"PRAGMA ignore_check_constraints=ON;");
    sql(db,"CREATE TEMP TRIGGER wide_state AFTER UPDATE ON main.ci_thread "
        "BEGIN UPDATE ci_thread SET state=state+4294967296 WHERE id=new.id; END;");
    assert(r2_ci_thread_save(db,idx,&t,NULL,NULL)==-1 && t.version==2 &&
        r2_ci_thread_load(db,t.id,&saved)==1 && saved.state==R2_CI_THREAD_ACTIVE);
    sql(db,"DROP TRIGGER temp.wide_state;");
    sql(db,"CREATE TEMP TRIGGER wide_owner AFTER INSERT ON main.ci_thread_dep "
        "BEGIN UPDATE ci_thread_dep SET owner=owner+4294967296 WHERE thread=new.thread AND ordinal=new.ordinal; END;");
    assert(r2_ci_thread_save(db,idx,&t,NULL,NULL)==-1 && t.version==2 &&
        r2_ci_thread_load(db,t.id,&saved)==1 && saved.state==R2_CI_THREAD_ACTIVE && saved.count==2);
    sql(db,"DROP TRIGGER temp.wide_owner; PRAGMA ignore_check_constraints=OFF;");
    sql(db,"CREATE TRIGGER alter_thread AFTER UPDATE ON ci_thread BEGIN UPDATE ci_thread SET stage=new.stage+1 WHERE id=new.id; END;");
    assert(r2_ci_thread_save(db,idx,&t,NULL,NULL)==-1 && t.version==2);
    assert(r2_ci_thread_load(db,t.id,&saved)==1 && saved.stage==3 && saved.version==2);
    sql(db,"DROP TRIGGER alter_thread; CREATE TRIGGER block_dependency BEFORE INSERT ON ci_thread_dep BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_thread_save(db,idx,&t,NULL,NULL)==-1 && r2_ci_thread_load(db,t.id,&saved)==1 && saved.version==2 && saved.count==2);
    sql(db,"DROP TRIGGER block_dependency;");assert(r2_ci_thread_save(db,idx,&t,NULL,NULL)==0 && t.version==3);
    assert(sqlite3_total_changes(source)==writes);
    sql(source,"UPDATE memories SET memory='corrected' WHERE id=1;");t.state=R2_CI_THREAD_ACTIVE;
    assert(r2_ci_thread_save(db,idx,&t,reader,source)==1 && t.version==3);
    assert(r2_ci_thread_load(db,t.id,&saved)==1 && saved.state==R2_CI_THREAD_WAITING && saved.deps[0].revision==1);
    t.deps[0]=refresh(idx,source,k);assert(t.deps[0].revision==2 && r2_ci_thread_save(db,idx,&t,reader,source)==0 && t.version==4);
    sqlite3 *wrong=NULL;assert(sqlite3_open(":memory:",&wrong)==SQLITE_OK && r2_ci_init(wrong)==0 && r2_ci_consolidation_init(wrong)==0);
    assert(r2_ci_thread_save(db,wrong,&t,reader,source)==-1 && sqlite3_close(wrong)==SQLITE_OK);
    assert(sqlite3_open(":memory:",&wrong)==SQLITE_OK && r2_ci_workspace_db_init(wrong,quota)==0 && r2_ci_thread_init(wrong)==0);
    assert(r2_ci_thread_save(wrong,idx,&t,reader,source)==-1 && sqlite3_close(wrong)==SQLITE_OK);
    t.state=R2_CI_THREAD_COMPLETED;assert(r2_ci_thread_save(db,idx,&t,NULL,NULL)==0 && t.version==5);
    t.state=R2_CI_THREAD_ACTIVE;assert(r2_ci_thread_save(db,idx,&t,reader,source)==1);
    assert(r2_ci_thread_load(db,t.id,&saved)==1 && saved.state==R2_CI_THREAD_COMPLETED && saved.stage==4);
    R2CIThread first={0},second={0};R2CIThreadPage page={0};
    assert(r2_ci_thread_prepare(db,idx,&first)==0 && r2_ci_thread_prepare(db,idx,&second)==0);
    strcpy(first.note,"first unresolved");strcpy(second.note,"second unresolved");
    assert(r2_ci_thread_save(db,idx,&first,NULL,NULL)==0 && r2_ci_thread_save(db,idx,&second,NULL,NULL)==0);
    int changes=sqlite3_total_changes(db);
    assert(r2_ci_thread_page(db,R2_CI_THREAD_SUSPENDED,0,second.id,1,&page)==0 && page.count==1 && page.has_more && page.items[0].id==first.id);
    assert(r2_ci_thread_page(db,R2_CI_THREAD_SUSPENDED,page.next_after,second.id,1,&page)==0 && page.count==1 && !page.has_more && page.items[0].id==second.id);
    assert(r2_ci_thread_page(db,R2_CI_THREAD_ACTIVE,0,INT64_MAX,1,&page)==0 && !page.count && !page.has_more);
    assert(sqlite3_total_changes(db)==changes);
    assert(sqlite3_close(other)==SQLITE_OK && sqlite3_close(db)==SQLITE_OK && sqlite3_close(idx)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive durable thread continuation fixture passed.");return 0;
}
