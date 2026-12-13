#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_thread_owner.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static R2CIRevision refresh(sqlite3 *idx,sqlite3 *src,R2EvidenceKey key)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};assert(r2_ci_revision_refresh(idx,&key,reader,src,&r,&p)==0);
    r2_evidence_scoped_release(&p);return r;
}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*db=NULL,*other=NULL;
    char path[]="/tmp/r2-ci-owner-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&src)==SQLITE_OK && sqlite3_open(":memory:",&idx)==SQLITE_OK && sqlite3_open(path,&db)==SQLITE_OK);
    sql(src,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);INSERT INTO memories VALUES(1,'one','a','a','a'),(2,'two','a','a','a');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    assert(!r2_ci_init(idx) && !r2_ci_revision_init(idx) && !r2_ci_registry_init(idx) && !r2_ci_consolidation_init(idx));
    size_t q[5]={1,1,1,1,1};assert(!r2_ci_workspace_db_init(db,q) && !r2_ci_thread_init(db) && !r2_ci_thread_owner_init(db));
    assert(r2_ci_thread_owner_init(src)==-1 && r2_ci_thread_owner_init(idx)==-1);
    R2CIThread p={0};assert(!r2_ci_thread_prepare(db,idx,&p));
    R2EvidenceKey key={g,R2_EVIDENCE_MEMORY,1},key2={g,R2_EVIDENCE_MEMORY,2};
    p.deps[0]=refresh(idx,src,key);p.deps[1]=refresh(idx,src,key2);p.count=2;p.stage=3;strcpy(p.note,"unfinished comparison");
    int writes=sqlite3_total_changes(src);
    R2EvidenceGeneration op={{1}},op2={{2}},op3={{3}},bad={{0}};R2CIOwnedThread a={0},b={0};
    assert(r2_ci_thread_admit(db,idx,&bad,&p,&a)==R2_CI_ADMIT_ERROR);
    sql(db,"CREATE TRIGGER block_origin BEFORE INSERT ON ci_thread_origin BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_thread_admit(db,idx,&op,&p,&a)==R2_CI_ADMIT_ERROR && !a.thread.id);
    assert(scalar(db,"SELECT count(*) FROM ci_thread;")==0 && scalar(db,"SELECT count(*) FROM ci_thread_dep;")==0);
    sql(db,"DROP TRIGGER block_origin; CREATE TRIGGER alter_origin AFTER INSERT ON ci_thread_origin BEGIN UPDATE ci_thread_origin SET origin_revision=origin_revision+1 WHERE operation=new.operation; END;");
    assert(r2_ci_thread_admit(db,idx,&op,&p,&a)==R2_CI_ADMIT_ERROR && scalar(db,"SELECT count(*) FROM ci_thread;")==0);
    sql(db,"DROP TRIGGER alter_origin;");
    assert(r2_ci_thread_admit(db,idx,&op,&p,&a)==R2_CI_ADMIT_CREATED && a.thread.version==1 && r2_evidence_key_equal(&a.origin,&key));
    int64_t id=a.thread.id;int changes=sqlite3_total_changes(db);
    assert(r2_ci_thread_admit(db,idx,&op,&p,&b)==R2_CI_ADMIT_REPLAY && b.thread.id==id && sqlite3_total_changes(db)==changes);
    p.deps[0]=refresh(idx,src,key);
    assert(r2_ci_thread_admit(db,idx,&op,&p,&b)==R2_CI_ADMIT_REPLAY && b.thread.id==id);
    R2CIThread changed=p;changed.stage++;
    assert(r2_ci_thread_admit(db,idx,&op,&changed,&b)==R2_CI_ADMIT_CONFLICT && !b.thread.id);
    changed=p;changed.deps[0]=p.deps[1];changed.deps[1]=p.deps[0];
    assert(r2_ci_thread_admit(db,idx,&op,&changed,&b)==R2_CI_ADMIT_CONFLICT);
    assert(r2_ci_thread_admit(db,idx,&op2,&p,&b)==R2_CI_ADMIT_CREATED && b.thread.id!=id);
    assert(sqlite3_open(path,&other)==SQLITE_OK && r2_ci_thread_admit(other,idx,&op,&p,&b)==R2_CI_ADMIT_REPLAY && b.thread.id==id);
    a.thread.stage=4;a.thread.state=R2_CI_THREAD_COMPLETED;a.thread.count=0;
    assert(!r2_ci_thread_save(db,idx,&a.thread,NULL,NULL));
    assert(r2_ci_thread_origin_read(other,&op,&b)==1 && b.thread.stage==4 && b.thread.state==R2_CI_THREAD_COMPLETED && b.thread.count==0 && r2_evidence_key_equal(&b.origin,&key));
    assert(sqlite3_total_changes(src)==writes);
    assert(refresh(idx,NULL,key).status==R2_CI_UNAVAILABLE);
    assert(r2_ci_thread_admit(db,idx,&op,&p,&b)==R2_CI_ADMIT_REPLAY && b.thread.state==R2_CI_THREAD_COMPLETED);
    assert(r2_ci_thread_admit(db,idx,&op3,&p,&b)==R2_CI_ADMIT_UNRESOLVED);
    assert(sqlite3_close(other)==SQLITE_OK && sqlite3_close(db)==SQLITE_OK && sqlite3_open(path,&db)==SQLITE_OK && !r2_ci_thread_owner_init(db));
    assert(r2_ci_thread_origin_read(db,&op,&b)==1 && b.thread.id==id && b.thread.stage==4);
    sqlite3 *wrong=NULL;assert(sqlite3_open(":memory:",&wrong)==SQLITE_OK && !r2_ci_workspace_db_init(wrong,q) && !r2_ci_thread_init(wrong) && !r2_ci_thread_owner_init(wrong));
    assert(r2_ci_thread_admit(wrong,idx,&op,&p,&b)==R2_CI_ADMIT_ERROR && !scalar(wrong,"SELECT count(*) FROM ci_thread;"));
    assert(sqlite3_close(wrong)==SQLITE_OK);
    sql(src,"UPDATE memories SET memory='corrected' WHERE id=1;");
    assert(refresh(idx,src,key).revision==2);
    assert(r2_ci_thread_admit(db,idx,&op3,&p,&b)==R2_CI_ADMIT_UNRESOLVED);
    p.deps[0]=refresh(idx,src,key);
    assert(r2_ci_thread_admit(db,idx,&op,&p,&b)==R2_CI_ADMIT_CONFLICT);
    assert(r2_ci_thread_admit(db,idx,&op3,&p,&b)==R2_CI_ADMIT_CREATED && b.origin_revision==2);
    assert(scalar(db,"SELECT count(*) FROM ci_thread;")==3 && scalar(db,"SELECT count(*) FROM ci_thread_origin;")==3);
    assert(sqlite3_close(db)==SQLITE_OK && sqlite3_close(idx)==SQLITE_OK && sqlite3_close(src)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive durable thread admission fixture passed.");return 0;
}
