#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_attention.h"
#include <assert.h>
#include <stdio.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static R2CIRevision refresh(sqlite3 *idx,sqlite3 *src,R2EvidenceKey key)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};assert(!r2_ci_revision_refresh(idx,&key,reader,src,&r,&p));r2_evidence_scoped_release(&p);return r;
}
static R2CIThread make(sqlite3 *db,sqlite3 *idx,const R2CIRevision *a,const R2CIRevision *b,R2CIThreadState state)
{
    R2CIThread t={0};assert(!r2_ci_thread_prepare(db,idx,&t));t.deps[0]=*a;t.count=1;if(b)t.deps[t.count++]=*b;t.state=state;strcpy(t.note,"unfinished comparison");assert(!r2_ci_thread_save(db,idx,&t,NULL,NULL));return t;
}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*db=NULL,*wrong=NULL;
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(":memory:",&idx) && !sqlite3_open(":memory:",&db));
    sql(src,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);INSERT INTO memories VALUES(1,'one','a','a','a'),(2,'two','a','a','a'),(3,'three','a','a','a');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    assert(!r2_ci_init(idx) && !r2_ci_revision_init(idx) && !r2_ci_registry_init(idx) && !r2_ci_consolidation_init(idx));
    size_t q[5]={1,1,1,1,1};assert(!r2_ci_workspace_db_init(db,q) && !r2_ci_thread_init(db) && !r2_ci_thread_reconcile_init(db));
    R2EvidenceKey k1={g,R2_EVIDENCE_MEMORY,1},k2={g,R2_EVIDENCE_MEMORY,2},k3={g,R2_EVIDENCE_MEMORY,3};
    R2CIRevision a=refresh(idx,src,k1),b=refresh(idx,src,k2),c=refresh(idx,src,k3);
    R2CIRegistryOwner probe={0};assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_MEMORY,reader,src,&probe));
    R2CIWorkspace w={0};assert(!r2_ci_workspace_load(db,&w));
    int64_t bg=0,request=0,unrelated=0;
    assert(!r2_ci_workspace_activate(&w,idx,&a,R2_CI_FOCUS_BACKGROUND,&bg));
    assert(!r2_ci_workspace_activate(&w,idx,&b,R2_CI_FOCUS_REQUEST,&request));
    assert(!r2_ci_workspace_activate(&w,idx,&c,R2_CI_FOCUS_TASK,&unrelated));
    assert(!r2_ci_workspace_deactivate(&w,unrelated,0) && !r2_ci_workspace_checkpoint(db,&w));
    R2CIThread first=make(db,idx,&a,NULL,R2_CI_THREAD_SUSPENDED),second=make(db,idx,&b,NULL,R2_CI_THREAD_WAITING),both=make(db,idx,&a,&b,R2_CI_THREAD_SUSPENDED),terminal=make(db,idx,&b,NULL,R2_CI_THREAD_COMPLETED),other=make(db,idx,&c,NULL,R2_CI_THREAD_SUSPENDED);
    (void)terminal;(void)other;
    R2CIAttentionPage p={0};int iw=sqlite3_total_changes(idx),ww=sqlite3_total_changes(db),sw=sqlite3_total_changes(src);
    assert(!r2_ci_attention_page(db,idx,0,INT64_MAX,2,&p) && p.count==2 && p.has_more && p.next_after==second.id);
    assert(p.cue_count==2 && p.cues[0].activation==bg && p.cues[1].activation==request && p.workspace_generation==w.generation);
    assert(p.items[0].thread==second.id && p.items[1].thread==first.id && p.items[0].counts[0]==1 && p.items[1].counts[4]==1);
    assert(!r2_ci_attention_page(db,idx,p.next_after,INT64_MAX,2,&p) && p.count==1 && !p.has_more && p.items[0].thread==both.id && p.items[0].matched==3 && p.items[0].exact_revision==3);
    assert(!r2_ci_attention_page(db,idx,0,INT64_MAX,8,&p) && p.count==3 && p.items[0].thread==both.id && p.items[1].thread==second.id && p.items[2].thread==first.id);
    assert(sqlite3_total_changes(idx)==iw && sqlite3_total_changes(db)==ww && sqlite3_total_changes(src)==sw);
    sql(src,"UPDATE memories SET memory='corrected' WHERE id=2;");b=refresh(idx,src,k2);
    assert(!r2_ci_attention_page(db,idx,0,INT64_MAX,8,&p) && p.count==3 && p.cues[1].observed==R2_CI_INVALID);
    assert(p.items[0].thread==first.id && p.items[1].thread==both.id && p.items[1].current==1 && p.items[2].thread==second.id && !p.items[2].current && p.items[2].unresolved==1);
    assert(!r2_ci_workspace_activate(&w,idx,&b,R2_CI_FOCUS_REQUEST,&request) && !r2_ci_workspace_checkpoint(db,&w));
    assert(!r2_ci_attention_page(db,idx,0,INT64_MAX,8,&p) && p.items[0].thread==both.id && p.items[0].current==3 && p.items[0].exact_revision==1 && p.items[0].unresolved==1);
    assert(p.items[1].thread==second.id && p.items[1].current==2 && !p.items[1].exact_revision && p.items[1].unresolved==1);
    assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_MEMORY,reader,NULL,&probe));
    assert(!r2_ci_attention_page(db,idx,0,INT64_MAX,8,&p) && p.cues[0].observed==R2_CI_UNAVAILABLE && p.items[0].thread==first.id && !p.items[0].current && p.items[0].unresolved==1);
    R2CIThread check={0};assert(r2_ci_thread_load(db,second.id,&check)==1 && r2_ci_thread_equal(&check,&second));
    assert(!sqlite3_open(":memory:",&wrong) && !r2_ci_init(wrong) && !r2_ci_revision_init(wrong) && !r2_ci_registry_init(wrong) && !r2_ci_consolidation_init(wrong));
    assert(r2_ci_attention_page(db,wrong,0,INT64_MAX,8,&p)==-1 && !p.count);
    assert(!r2_ci_workspace_deactivate(&w,bg,0) && !r2_ci_workspace_deactivate(&w,request,0) && !r2_ci_workspace_checkpoint(db,&w));
    assert(!r2_ci_attention_page(db,idx,0,INT64_MAX,8,&p) && !p.count && !p.cue_count && !p.has_more);
    assert(r2_ci_attention_page(db,idx,0,INT64_MAX,9,&p)==-1 && !p.count);
    assert(!sqlite3_close(wrong) && !sqlite3_close(db) && !sqlite3_close(idx) && !sqlite3_close(src));
    puts("Cognitive evidence-directed attention fixture passed.");return 0;
}
