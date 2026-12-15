#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_workspace.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static R2CIRevision refresh(sqlite3 *idx,const R2EvidenceKey *k,sqlite3 *source)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};assert(r2_ci_revision_refresh(idx,k,reader,source,&r,&p)==0 && r.status==R2_CI_RESOLVED);
    r2_evidence_scoped_release(&p);return r;
}
/* A restored branch can accumulate observations without retaining the
   content revisions of the saved workspace. Use real SQLite snapshots
   and owner refreshes rather than fabricated revision receipts. */
static sqlite3 *clone(sqlite3 *source)
{
    sqlite3 *copy=NULL;
    assert(sqlite3_open(":memory:",&copy)==SQLITE_OK);
    sqlite3_backup *backup=sqlite3_backup_init(copy,"main",source,"main");
    assert(backup && sqlite3_backup_step(backup,-1)==SQLITE_DONE && sqlite3_backup_finish(backup)==SQLITE_OK);
    return copy;
}
/* Two legitimate branches can reach the same workspace generation
 * with different selections. A later checkpoint from either branch
 * must compare its exact loaded base, not just that generation. */
static int deny_commit(void *context) {(void)context;return 1;}
static void checkpoint_fork(sqlite3 *db,int64_t one,int64_t two)
{
    sqlite3 *left=clone(db),*right=clone(db);
    R2CIWorkspace a={0},b={0},before={0},actual={0};
    assert(!r2_ci_workspace_load(left,&a) && !r2_ci_workspace_load(right,&b));
    assert(r2_ci_workspace_equal(&a,&b));
    assert(!r2_ci_workspace_deactivate(&a,one,0) && !r2_ci_workspace_checkpoint(left,&a));
    assert(!r2_ci_workspace_deactivate(&b,two,0) && !r2_ci_workspace_checkpoint(right,&b));
    assert(a.generation==b.generation && !r2_ci_workspace_equal(&a,&b));
    before=b;
    assert(!r2_ci_workspace_deactivate(&a,one,1));
    /* The old writer accepted this and replaced the right branch,
       despite both branches having independently committed. */
    int64_t checkpoint=a.checkpoint;
    assert(r2_ci_workspace_checkpoint(right,&a)==-1 && a.checkpoint==checkpoint &&
        sqlite3_get_autocommit(right) && !r2_ci_workspace_load(right,&actual) &&
        r2_ci_workspace_equal(&actual,&before));
    /* The same local transition still commits against its real base. */
    assert(!r2_ci_workspace_checkpoint(left,&a) && !r2_ci_workspace_load(left,&actual) &&
        r2_ci_workspace_equal(&actual,&a));
    /* The fingerprint is RAM-only; an exact stopped clone remains
       interchangeable, with no schema or application ID change. */
    sqlite3 *identical=clone(left);
    assert(!r2_ci_workspace_checkpoint(identical,&a));
    assert(!r2_ci_workspace_deactivate(&a,two,1));
    unsigned char prior[R2_CI_DIGEST_BYTES];memcpy(prior,a.checkpoint_digest,sizeof(prior));
    checkpoint=a.checkpoint;
    sqlite3_commit_hook(identical,deny_commit,NULL);
    assert(r2_ci_workspace_checkpoint(identical,&a)==-1 && a.checkpoint==checkpoint &&
        !memcmp(prior,a.checkpoint_digest,sizeof(prior)) && sqlite3_get_autocommit(identical));
    sqlite3_commit_hook(identical,NULL,NULL);
    assert(!r2_ci_workspace_checkpoint(identical,&a) && !r2_ci_workspace_load(identical,&actual) &&
        r2_ci_workspace_equal(&actual,&a) && !memcmp(a.checkpoint_digest,actual.checkpoint_digest,sizeof(prior)));
    assert(sqlite3_close(identical)==SQLITE_OK && sqlite3_close(right)==SQLITE_OK && sqlite3_close(left)==SQLITE_OK);
}
int main(void)
{
    sqlite3 *source=NULL,*idx=NULL,*db=NULL;
    char path[]="/tmp/r2-ci-workspace-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK && sqlite3_open(":memory:",&idx)==SQLITE_OK);
    sql(source,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);"
        "INSERT INTO memories VALUES(1,'one','a','a','a'),(2,'two','a','a','a'),(3,'three','a','a','a');");
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    assert(r2_ci_init(idx)==0 && r2_ci_revision_init(idx)==0);
    size_t quota[5]={1,1,1,1,1};
    assert(r2_ci_workspace_db_init(source,quota)==-1 && r2_ci_workspace_db_init(idx,quota)==-1);
    assert(sqlite3_open(path,&db)==SQLITE_OK && r2_ci_workspace_db_init(db,quota)==0);
    R2CIWorkspace w={0},stale={0};assert(r2_ci_workspace_load(db,&w)==0 && w.count==0 && w.next_id==1);
    stale=w;
    sqlite3 *different=NULL;assert(sqlite3_open(":memory:",&different)==SQLITE_OK && r2_ci_workspace_db_init(different,quota)==0);
    assert(r2_ci_workspace_checkpoint(different,&w)==-1 && sqlite3_close(different)==SQLITE_OK);
    R2EvidenceKey k={g,R2_EVIDENCE_MEMORY,1},k2={g,R2_EVIDENCE_MEMORY,2},k3={g,R2_EVIDENCE_MEMORY,3};
    R2CIRevision a=refresh(idx,&k,source),b=refresh(idx,&k2,source),c=refresh(idx,&k3,source);
    int64_t one=0,two=0,again=0;int writes=sqlite3_total_changes(source);
    R2CIRevision invalid=a;invalid.observation=0;
    /* The first activation must validate the same receipt counters as
       a rebind; a matching digest alone is not a valid receipt. */
    assert(r2_ci_workspace_activate_observed(&w,&invalid,&invalid,R2_CI_FOCUS_BACKGROUND,&again)==-1 &&
        !again && !w.count && !w.generation);
    assert(r2_ci_workspace_activate_observed(&w,&invalid,&a,R2_CI_FOCUS_BACKGROUND,&again)==-1 &&
        !again && !w.count && !w.generation);
    assert(r2_ci_workspace_activate(&w,idx,&a,R2_CI_FOCUS_BACKGROUND,&one)==0 && one==1);
    assert(r2_ci_workspace_activate(&w,idx,&b,R2_CI_FOCUS_BACKGROUND,&again)==1 && !again && w.count==1);
    assert(r2_ci_workspace_activate(&w,idx,&b,R2_CI_FOCUS_REQUEST,&two)==0 && two==2);
    int64_t gen=w.generation;
    assert(r2_ci_workspace_activate(&w,idx,&a,R2_CI_FOCUS_BACKGROUND,&again)==0 && again==one && w.generation==gen);
    assert(r2_ci_workspace_checkpoint(db,&w)==0 && w.checkpoint==gen);
    checkpoint_fork(db,one,two);
    assert(r2_ci_workspace_activate(&stale,idx,&c,R2_CI_FOCUS_TASK,&again)==0);
    assert(r2_ci_workspace_checkpoint(db,&stale)==-1);
    assert(r2_ci_workspace_deactivate(&w,one,0)==0);
    sql(db,"CREATE TRIGGER reject_checkpoint BEFORE INSERT ON ci_workspace_item BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_workspace_checkpoint(db,&w)==-1 && w.checkpoint==gen);
    assert(r2_ci_workspace_load(db,&stale)==0 && stale.generation==gen && stale.items[0].state==R2_CI_ACTIVE);
    sql(db,"DROP TRIGGER reject_checkpoint; CREATE TRIGGER alter_checkpoint AFTER INSERT ON ci_workspace_item BEGIN UPDATE ci_workspace_item SET state=1 WHERE id=new.id; END;");
    assert(r2_ci_workspace_checkpoint(db,&w)==-1 && w.checkpoint==gen);
    sql(db,"DROP TRIGGER alter_checkpoint;");
    assert(r2_ci_workspace_checkpoint(db,&w)==0 && sqlite3_close(db)==SQLITE_OK);
    assert(sqlite3_open(path,&db)==SQLITE_OK && r2_ci_workspace_db_init(db,quota)==0 && r2_ci_workspace_load(db,&w)==0 && w.count==2);
    R2EvidenceScopedPage p={0};assert(r2_ci_workspace_resolve(&w,idx,one,reader,source,&p)==R2_CI_WORKSPACE_INACTIVE);
    assert(r2_ci_workspace_resolve(&w,idx,two,reader,source,&p)==R2_CI_WORKSPACE_READY && p.page.count==1);
    r2_evidence_scoped_release(&p);
    assert(r2_ci_workspace_activate(&w,idx,&a,R2_CI_FOCUS_BACKGROUND,&again)==0 && again==one);
    assert(sqlite3_total_changes(source)==writes);
    sqlite3 *old_source=clone(source),*old_index=clone(idx);
    assert(r2_ci_init(old_index)==0 && r2_ci_revision_init(old_index)==0);
    sql(source,"UPDATE memories SET memory='corrected' WHERE id=1;");
    assert(r2_ci_workspace_resolve(&w,idx,one,reader,source,&p)==R2_CI_WORKSPACE_STALE && !p.page.records);
    assert(r2_ci_workspace_activate(&w,idx,&a,R2_CI_FOCUS_BACKGROUND,&again)==-1);
    a=refresh(idx,&k,source);assert(r2_ci_workspace_activate(&w,idx,&a,R2_CI_FOCUS_BACKGROUND,&again)==0 && again==one);
    assert(r2_ci_workspace_resolve(&w,idx,one,reader,NULL,&p)==R2_CI_WORKSPACE_UNAVAILABLE && !p.page.records);
    assert(r2_ci_workspace_resolve(&w,idx,one,reader,source,&p)==R2_CI_WORKSPACE_READY);
    r2_evidence_scoped_release(&p);
    /* Both a lower revision and a divergent digest at the same revision
       must be refused even after the observation counter catches up. */
    R2CIWorkspace corrected=w;
    R2CIRevision old_a;
    do {old_a=refresh(old_index,&k,old_source);} while(old_a.observation<=a.observation);
    assert(old_a.revision<a.revision);
    assert(r2_ci_workspace_activate(&w,old_index,&old_a,R2_CI_FOCUS_BACKGROUND,&again)==-1 && !again &&
        r2_ci_workspace_equal(&w,&corrected));
    sql(old_source,"UPDATE memories SET memory='divergent' WHERE id=1;");
    old_a=refresh(old_index,&k,old_source);
    assert(old_a.revision==a.revision && old_a.observation>a.observation &&
        !r2_ci_revision_matches(&old_a,&a));
    assert(r2_ci_workspace_activate(&w,old_index,&old_a,R2_CI_FOCUS_BACKGROUND,&again)==-1 && !again &&
        r2_ci_workspace_equal(&w,&corrected));
    assert(sqlite3_close(old_index)==SQLITE_OK && sqlite3_close(old_source)==SQLITE_OK);
    /* A restored index can contain matching bytes but an older observed
       receipt. Neither resolve nor explicit rebinding may regress the
       durable workspace activation. */
    R2CIRevision old_b=b;
    sqlite3 *fork_source=clone(source),*fork_index=clone(idx);
    assert(!r2_ci_init(fork_index) && !r2_ci_revision_init(fork_index));
    for(int i=0;i<4;i++) b=refresh(idx,&k2,source);
    assert(b.observation>old_b.observation+1);
    assert(!r2_ci_workspace_deactivate(&w,two,0) &&
        !r2_ci_workspace_activate(&w,idx,&b,R2_CI_FOCUS_REQUEST,&again) && again==two &&
        !r2_ci_workspace_checkpoint(db,&w));
    R2CIWorkspace saved=w;
    /* A divergent restored branch can have a higher revision at the
       same observation. Both counters are valid locally, but that pair
       cannot be a continuation of the saved receipt. */
    sql(fork_source,"UPDATE memories SET memory='forked two' WHERE id=2;");
    R2CIRevision fork_b;
    do {fork_b=refresh(fork_index,&k2,fork_source);} while(fork_b.observation<b.observation);
    assert(fork_b.observation==b.observation && fork_b.revision>b.revision);
    assert(r2_ci_workspace_activate(&w,fork_index,&fork_b,R2_CI_FOCUS_REQUEST,&again)==-1 && !again &&
        r2_ci_workspace_equal(&w,&saved));
    assert(sqlite3_close(fork_index)==SQLITE_OK && sqlite3_close(fork_source)==SQLITE_OK);
    sql(idx,"UPDATE ci_source_revision SET observation=revision WHERE owner=1 AND native_id=2;");
    assert(r2_ci_workspace_activate(&w,idx,&old_b,R2_CI_FOCUS_REQUEST,&again)==-1 && !again &&
        r2_ci_workspace_equal(&w,&saved));
    assert(r2_ci_workspace_resolve(&w,idx,two,reader,source,&p)==R2_CI_WORKSPACE_STALE && !p.page.records);
    assert(!r2_ci_workspace_deactivate(&w,two,0));
    R2CIWorkspace suspended=w;
    assert(r2_ci_workspace_activate(&w,idx,&old_b,R2_CI_FOCUS_REQUEST,&again)==-1 && !again &&
        r2_ci_workspace_equal(&w,&suspended));
    do {b=refresh(idx,&k2,source);} while(b.observation<saved.items[1].receipt.observation);
    assert(!r2_ci_workspace_activate(&w,idx,&b,R2_CI_FOCUS_REQUEST,&again) && again==two);
    assert(r2_ci_workspace_resolve(&w,idx,two,reader,source,&p)==R2_CI_WORKSPACE_READY);
    r2_evidence_scoped_release(&p);
    assert(!r2_ci_workspace_checkpoint(db,&w));
    /* SQLite integers must be checked before narrowing to C enums. */
    const char *wide_faults[]={
        "UPDATE ci_workspace_item SET priority=priority+4294967296 WHERE id=new.id;",
        "UPDATE ci_workspace_item SET state=state+4294967296 WHERE id=new.id;"
    };
    assert(!r2_ci_workspace_deactivate(&w,two,0));
    for(size_t i=0;i<sizeof(wide_faults)/sizeof(wide_faults[0]);i++) {
        char *trigger=sqlite3_mprintf("CREATE TEMP TRIGGER distort_workspace AFTER INSERT ON main.ci_workspace_item BEGIN %s END;",wide_faults[i]);
        assert(trigger);sql(db,trigger);sqlite3_free(trigger);
        assert(r2_ci_workspace_checkpoint(db,&w)==-1 && sqlite3_get_autocommit(db) &&
            r2_ci_workspace_load(db,&stale)==0 && stale.generation==w.checkpoint &&
            stale.items[1].state==R2_CI_ACTIVE);
        sql(db,"DROP TRIGGER temp.distort_workspace;");
    }
    assert(!r2_ci_workspace_checkpoint(db,&w));
    assert(!r2_ci_workspace_activate(&w,idx,&b,R2_CI_FOCUS_REQUEST,&again) && again==two);
    assert(r2_ci_workspace_deactivate(&w,one,1)==0 && w.count==1);
    assert(r2_ci_workspace_activate(&w,idx,&c,R2_CI_FOCUS_BACKGROUND,&again)==0 && again>two);
    assert(r2_ci_workspace_checkpoint(db,&w)==0 && r2_ci_workspace_load(db,&stale)==0 && stale.count==2 && stale.next_id==w.next_id);
    int64_t n=0;assert(r2_ci_scalar(source,"SELECT count(*) FROM memories;",&n)==0 && n==3);
    assert(sqlite3_close(db)==SQLITE_OK && sqlite3_close(idx)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive revision-aware workspace fixture passed.");return 0;
}
