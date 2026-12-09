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
    assert(r2_ci_workspace_activate(&w,idx,&a,R2_CI_FOCUS_BACKGROUND,&one)==0 && one==1);
    assert(r2_ci_workspace_activate(&w,idx,&b,R2_CI_FOCUS_BACKGROUND,&again)==1 && !again && w.count==1);
    assert(r2_ci_workspace_activate(&w,idx,&b,R2_CI_FOCUS_REQUEST,&two)==0 && two==2);
    int64_t gen=w.generation;
    assert(r2_ci_workspace_activate(&w,idx,&a,R2_CI_FOCUS_BACKGROUND,&again)==0 && again==one && w.generation==gen);
    assert(r2_ci_workspace_checkpoint(db,&w)==0 && w.checkpoint==gen);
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
    sql(source,"UPDATE memories SET memory='corrected' WHERE id=1;");
    assert(r2_ci_workspace_resolve(&w,idx,one,reader,source,&p)==R2_CI_WORKSPACE_STALE && !p.page.records);
    assert(r2_ci_workspace_activate(&w,idx,&a,R2_CI_FOCUS_BACKGROUND,&again)==-1);
    a=refresh(idx,&k,source);assert(r2_ci_workspace_activate(&w,idx,&a,R2_CI_FOCUS_BACKGROUND,&again)==0 && again==one);
    assert(r2_ci_workspace_resolve(&w,idx,one,reader,NULL,&p)==R2_CI_WORKSPACE_UNAVAILABLE && !p.page.records);
    assert(r2_ci_workspace_resolve(&w,idx,one,reader,source,&p)==R2_CI_WORKSPACE_READY);
    r2_evidence_scoped_release(&p);
    assert(r2_ci_workspace_deactivate(&w,one,1)==0 && w.count==1);
    assert(r2_ci_workspace_activate(&w,idx,&c,R2_CI_FOCUS_BACKGROUND,&again)==0 && again>two);
    assert(r2_ci_workspace_checkpoint(db,&w)==0 && r2_ci_workspace_load(db,&stale)==0 && stale.count==2 && stale.next_id==w.next_id);
    int64_t n=0;assert(r2_ci_scalar(source,"SELECT count(*) FROM memories;",&n)==0 && n==3);
    assert(sqlite3_close(db)==SQLITE_OK && sqlite3_close(idx)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive revision-aware workspace fixture passed.");return 0;
}
