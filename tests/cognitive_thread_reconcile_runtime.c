#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_thread_reconcile.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static R2CIRevision refresh(sqlite3 *idx,sqlite3 *source,R2EvidenceKey key)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};assert(r2_ci_revision_refresh(idx,&key,reader,source,&r,&p)==0);
    r2_evidence_scoped_release(&p);return r;
}
static R2CIThread make(sqlite3 *db,sqlite3 *idx,sqlite3 *source,R2CIRevision a,R2CIRevision *b,R2CIThreadState state)
{
    R2CIThread t={0};assert(r2_ci_thread_prepare(db,idx,&t)==0);
    t.deps[0]=a;t.count=1;if(b)t.deps[t.count++]=*b;
    t.state=state;t.stage=7;strcpy(t.note,"unfinished comparison");
    assert(r2_ci_thread_save(db,idx,&t,reader,source)==0);return t;
}
int main(void)
{
    sqlite3 *source=NULL,*idx=NULL,*db=NULL,*other=NULL;
    char path[]="/tmp/r2-ci-reconcile-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK && sqlite3_open(":memory:",&idx)==SQLITE_OK);
    sql(source,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);INSERT INTO memories VALUES(1,'one','a','a','a'),(2,'two','a','a','a');");
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    assert(r2_ci_init(idx)==0 && r2_ci_revision_init(idx)==0 && r2_ci_registry_init(idx)==0 && r2_ci_consolidation_init(idx)==0);
    size_t q[5]={1,1,1,1,1};assert(sqlite3_open(path,&db)==SQLITE_OK && r2_ci_workspace_db_init(db,q)==0 && r2_ci_thread_init(db)==0 && r2_ci_thread_reconcile_init(db)==0);
    assert(r2_ci_thread_reconcile_init(source)==-1 && r2_ci_thread_reconcile_init(idx)==-1);
    R2EvidenceKey one={g,R2_EVIDENCE_MEMORY,1},two={g,R2_EVIDENCE_MEMORY,2};
    R2CIRevision a=refresh(idx,source,one),b=refresh(idx,source,two);
    R2CIThread first=make(db,idx,source,a,&b,R2_CI_THREAD_ACTIVE),second=make(db,idx,source,a,NULL,R2_CI_THREAD_SUSPENDED),third=make(db,idx,source,b,NULL,R2_CI_THREAD_ACTIVE),terminal=make(db,idx,source,a,NULL,R2_CI_THREAD_COMPLETED);
    R2CIThreadPage p={0};int writes=sqlite3_total_changes(db);
    assert(r2_ci_thread_dependents(db,R2_EVIDENCE_MEMORY,&one,0,INT64_MAX,1,&p)==0 && p.count==1 && p.has_more && p.items[0].id==first.id);
    assert(r2_ci_thread_dependents(db,R2_EVIDENCE_MEMORY,&one,p.next_after,INT64_MAX,1,&p)==0 && p.count==1 && !p.has_more && p.items[0].id==second.id);
    assert(r2_ci_thread_dependents(db,R2_EVIDENCE_MEMORY,NULL,0,terminal.id,8,&p)==0 && p.count==3 && p.items[2].id==third.id);
    assert(r2_ci_thread_dependents(db,R2_EVIDENCE_MEMORY,NULL,0,first.id,8,&p)==0 && p.count==1);
    assert(r2_ci_thread_dependents(db,R2_EVIDENCE_VISUAL,&one,0,INT64_MAX,1,&p)==-1 && !p.count);
    assert(sqlite3_total_changes(db)==writes);
    R2CIThread out={0};R2CIThreadReview review={0};
    assert(r2_ci_thread_reconcile(db,idx,&first,&out,&review)==R2_CI_RECONCILE_UNCHANGED && review.count==2 && !review.unresolved && out.version==first.version);
    sql(source,"UPDATE memories SET memory='corrected' WHERE id=1;");
    a=refresh(idx,source,one);assert(a.revision==2);
    assert(r2_ci_thread_review(idx,&first,&review)==0 && review.unresolved==1 && review.status[0]==R2_CI_INVALID && review.status[1]==R2_CI_RESOLVED);
    sql(db,"CREATE TRIGGER block_wait BEFORE UPDATE ON ci_thread BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_thread_reconcile(db,idx,&first,&out,&review)==R2_CI_RECONCILE_ERROR && !out.id);
    assert(r2_ci_thread_load(db,first.id,&out)==1 && r2_ci_thread_equal(&out,&first));
    sql(db,"DROP TRIGGER block_wait;");
    assert(r2_ci_thread_reconcile(db,idx,&first,&out,&review)==R2_CI_RECONCILE_WAITING && out.state==R2_CI_THREAD_WAITING && out.version==first.version+1 && out.stage==first.stage && !strcmp(out.note,first.note) && r2_ci_revision_matches(&out.deps[0],&first.deps[0]));
    R2CIThread waiting=out;
    assert(r2_ci_thread_reconcile(db,idx,&first,&out,&review)==R2_CI_RECONCILE_RETRY);
    assert(r2_ci_thread_reconcile(db,idx,&second,&out,&review)==R2_CI_RECONCILE_UNCHANGED && out.state==R2_CI_THREAD_SUSPENDED && review.unresolved==1);
    assert(r2_ci_thread_reconcile(db,idx,&terminal,&out,&review)==R2_CI_RECONCILE_UNCHANGED && out.state==R2_CI_THREAD_COMPLETED);
    assert(sqlite3_close(db)==SQLITE_OK && sqlite3_open(path,&db)==SQLITE_OK && r2_ci_thread_reconcile_init(db)==0);
    assert(r2_ci_thread_load(db,waiting.id,&out)==1 && r2_ci_thread_equal(&waiting,&out));
    assert(r2_ci_thread_reconcile(db,idx,&waiting,&out,&review)==R2_CI_RECONCILE_UNCHANGED && review.unresolved==1);
    R2CIRegistryOwner probe={0};assert(r2_ci_registry_probe(idx,R2_EVIDENCE_MEMORY,reader,NULL,&probe)==0 && probe.status==R2_CI_UNAVAILABLE);
    assert(r2_ci_thread_reconcile(db,idx,&third,&out,&review)==R2_CI_RECONCILE_WAITING && review.status[0]==R2_CI_UNAVAILABLE);
    third=out;
    assert(r2_ci_registry_probe(idx,R2_EVIDENCE_MEMORY,reader,source,&probe)==0);
    assert(r2_ci_thread_reconcile(db,idx,&third,&out,&review)==R2_CI_RECONCILE_UNCHANGED && !review.unresolved && out.state==R2_CI_THREAD_WAITING);
    /* Recovery does not automatically resume. A caller must reconsider and save. */
    waiting.deps[0]=a;waiting.state=R2_CI_THREAD_ACTIVE;assert(r2_ci_thread_save(db,idx,&waiting,reader,source)==0);
    assert(sqlite3_open(path,&other)==SQLITE_OK);R2CIThread stale=waiting;waiting.stage=8;
    assert(r2_ci_thread_save(other,idx,&waiting,reader,source)==0);
    assert(r2_ci_thread_reconcile(db,idx,&stale,&out,&review)==R2_CI_RECONCILE_RETRY);
    sql(source,"UPDATE r2_ci_store_identity SET generation=randomblob(16);");
    assert(r2_ci_registry_probe(idx,R2_EVIDENCE_MEMORY,reader,source,&probe)==0 && probe.status==R2_CI_RESOLVED);
    assert(r2_ci_thread_dependents(db,R2_EVIDENCE_MEMORY,NULL,0,INT64_MAX,8,&p)==0 && p.count==3);
    assert(r2_ci_thread_reconcile(db,idx,&waiting,&out,&review)==R2_CI_RECONCILE_WAITING && review.unresolved==2 && review.status[0]==R2_CI_GENERATION_CHANGED && review.status[1]==R2_CI_GENERATION_CHANGED);
    assert(out.stage==8 && !strcmp(out.note,waiting.note));
    assert(sqlite3_close(other)==SQLITE_OK && sqlite3_close(db)==SQLITE_OK && sqlite3_close(idx)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive reverse dependency and thread reconciliation fixture passed.");return 0;
}
