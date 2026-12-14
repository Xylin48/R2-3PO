#ifndef R2_CI_ATTENTION_H
#define R2_CI_ATTENTION_H
#include "r2_ci_thread_reconcile.h"
#include "r2_ci_page_fault.h"

/* Read-only attention candidates from exact active checkpoint references.
 * Shared source identity is a relevance cue, not corroboration or proof
 * of a preference. No semantic inference, automatic resume or action. */
_Static_assert(R2_CI_WORKSPACE_MAX<=64,"attention cue mask capacity");
typedef struct {
    int64_t activation;
    R2CIFocusClass priority;
    R2CIResolution observed;
} R2CIAttentionCue;
typedef struct {
    int64_t thread,version;
    R2CIThreadState state;
    uint64_t matched,current,exact_revision;
    size_t counts[R2_CI_WORKSPACE_CLASSES],unresolved;
} R2CIAttentionCandidate;
typedef struct {
    R2EvidenceGeneration workspace,target;
    int64_t workspace_generation,next_after;
    size_t cue_count,count;
    int has_more;
    R2CIAttentionCue cues[R2_CI_WORKSPACE_MAX];
    R2CIAttentionCandidate items[R2_CI_THREAD_PAGE_MAX];
} R2CIAttentionPage;

/* Keep the smallest limit+1 distinct IDs across per-cue indexed queries.
 * A global ID cursor, not the presentation rank, defines pagination. */
static inline void r2_ci_attention_insert(int64_t *ids,size_t *n,size_t cap,int64_t id)
{
    size_t i=0;while(i<*n && ids[i]<id)i++;
    if(i==cap || (i<*n && ids[i]==id)) return;
    if(*n<cap) (*n)++;
    for(size_t j=*n-1;j>i;j--) ids[j]=ids[j-1];
    ids[i]=id;
}
static inline int r2_ci_attention_before(const R2CIAttentionCandidate *a,const R2CIAttentionCandidate *b)
{
    /* Priority class dominates lower-class match counts. A match to a
     * changed source still matters for reconsideration, not resumption. */
    for(size_t i=0;i<R2_CI_WORKSPACE_CLASSES;i++) if(a->counts[i]!=b->counts[i]) return a->counts[i]>b->counts[i];
    return a->thread<b->thread;
}
/* One workspace snapshot and one subsequent registry snapshot. Cursor
 * coverage is per page, not global ranking or a cross-store snapshot.
 * Only observed-current cues contribute to the ranking; stale cues remain
 * visible in masks/status for review. Caller must freshly resolve inputs
 * and check thread/workspace versions before any continuation decision.
 * Output is metadata only, not potentially obsolete continuation notes. */
static inline int r2_ci_attention_page_observed_using(sqlite3 *db,sqlite3 *index,int64_t after,int64_t through,
    size_t limit,R2CIAttentionPage *out,R2CIPageFault *fault,
    R2CIIndexBinding layout,const void *expected)
{
    if(fault) *fault=(R2CIPageFault){0};
    if(!out) return -1;
    *out=(R2CIAttentionPage){0};
    if(!db || !index || (layout?db!=index:db==index) || after<0 || through<after ||
        !limit || limit>R2_CI_THREAD_PAGE_MAX || !sqlite3_get_autocommit(db) ||
        !sqlite3_get_autocommit(index) || (!layout && (!r2_ci_workspace_db_ready(db) || !r2_ci_schema_ready(index))) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    if(layout && !layout(db,expected)) return r2_ci_finish(db,0);
    R2CIWorkspace w={0};R2CIAttentionPage p={.next_after=after};R2CIThread threads[R2_CI_THREAD_PAGE_MAX]={0};
    R2CIActivation cues[R2_CI_WORKSPACE_MAX]={0};int64_t ids[R2_CI_THREAD_PAGE_MAX+1]={0};size_t n=0;
    int ok=r2_ci_workspace_load_tx(db,&w)==0;
    if(ok) {p.workspace=w.store;p.workspace_generation=w.generation;}
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,"SELECT d.thread FROM main.ci_thread_dep d JOIN main.ci_thread t ON t.id=d.thread WHERE d.generation=?1 AND d.owner=?2 AND d.native_id=?3 AND d.thread>?4 AND d.thread<=?5 AND t.state IN(1,2,3) ORDER BY d.thread LIMIT ?6;",-1,&st,NULL):SQLITE_ERROR;
    for(size_t i=0;rc==SQLITE_OK && i<w.count;i++) {
        if(w.items[i].state!=R2_CI_ACTIVE) continue;
        R2CIActivation *a=&cues[p.cue_count];*a=w.items[i];
        p.cues[p.cue_count++]=(R2CIAttentionCue){.activation=a->id,.priority=a->priority};
        rc=r2_ci_bind_key(st,&a->receipt.key);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,after);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,through);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,(int64_t)limit+1);
        int64_t prev=after;
        if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
            int64_t id=sqlite3_column_int64(st,0);
            if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=prev || id>through) {rc=SQLITE_ERROR;break;}
            prev=id;r2_ci_attention_insert(ids,&n,limit+1,id);
        }
        if(rc==SQLITE_DONE) rc=sqlite3_reset(st);
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_OK;
    p.has_more=n>limit;p.count=p.has_more?limit:n;
    R2CIPageFault local={0};
    for(size_t i=0;ok && i<p.count;i++) {
        ok=r2_ci_thread_load_tx(db,ids[i],&threads[i])==1 && threads[i].state<R2_CI_THREAD_COMPLETED;
        if(ok) p.next_after=ids[i];
        else local=(R2CIPageFault){.id=ids[i],.before=i};
    }
    if(layout) {
        if(!ok) {
            r2_ci_finish(db,0);
            if(fault && sqlite3_get_autocommit(db)) *fault=local;
            return -1;
        }
    } else {
        if(r2_ci_finish(db,ok)) {
            if(fault && sqlite3_get_autocommit(db)) *fault=local;
            return -1;
        }
        if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    }
    ok=(layout?r2_ci_consolidation_token_row(index,&p.target):r2_ci_consolidation_token(index,&p.target))==0;
    for(size_t i=0;ok && i<p.cue_count;i++) p.cues[i].observed=r2_ci_registry_dependency_tx(index,&cues[i].receipt);
    for(size_t i=0;ok && i<p.count;i++) {
        const R2CIThread *t=&threads[i];R2CIAttentionCandidate *c=&p.items[i];
        ok=!memcmp(t->target.bytes,p.target.bytes,16) && !memcmp(t->store.bytes,p.workspace.bytes,16);
        if(!ok) {local=(R2CIPageFault){.id=ids[i],.before=i};break;}
        c->thread=t->id;c->version=t->version;c->state=t->state;
        for(size_t j=0;j<t->count;j++) {
            if(r2_ci_registry_dependency_tx(index,&t->deps[j])!=R2_CI_RESOLVED) c->unresolved++;
            for(size_t k=0;k<p.cue_count;k++) if(r2_evidence_key_equal(&t->deps[j].key,&cues[k].receipt.key)) {
                uint64_t bit=UINT64_C(1)<<k;c->matched|=bit;
                if(p.cues[k].observed==R2_CI_RESOLVED) {
                    c->current|=bit;c->counts[cues[k].priority-1]++;
                    if(r2_ci_revision_matches(&t->deps[j],&cues[k].receipt)) c->exact_revision|=bit;
                }
            }
        }
        if(!c->matched) {ok=0;local=(R2CIPageFault){.id=ids[i],.before=i};}
    }
    if(ok && layout) ok=layout(index,expected);
    if(r2_ci_finish(index,ok)) {
        if(fault && sqlite3_get_autocommit(index)) *fault=local;
        return -1;
    }
    for(size_t i=1;i<p.count;i++) {
        R2CIAttentionCandidate c=p.items[i];size_t j=i;
        while(j && r2_ci_attention_before(&c,&p.items[j-1])) {p.items[j]=p.items[j-1];j--;}
        p.items[j]=c;
    }
    *out=p;return 0;
}

/* Caller owns both read snapshots, including the bound canonical token(s).
 * No transaction lifecycle or native source access belongs to this page. */
static inline int r2_ci_attention_page_owned_tx(sqlite3 *db,sqlite3 *index,int64_t after,int64_t through,
    size_t limit,R2CIAttentionPage *out,R2CIPageFault *fault,
    R2CIIndexBinding layout,const void *expected,const R2EvidenceGeneration *target_token)
{
    if(fault) *fault=(R2CIPageFault){0};
    if(!out) return -1;
    *out=(R2CIAttentionPage){0};
    if(!db || !index || !layout || !target_token || !r2_evidence_generation_valid(target_token) ||
        sqlite3_get_autocommit(db) || sqlite3_get_autocommit(index) || !layout(index,expected) ||
        after<0 || through<after || !limit || limit>R2_CI_THREAD_PAGE_MAX) return -1;
    R2CIWorkspace w={0};R2CIAttentionPage p={.next_after=after};R2CIThread threads[R2_CI_THREAD_PAGE_MAX]={0};
    R2CIActivation cues[R2_CI_WORKSPACE_MAX]={0};int64_t ids[R2_CI_THREAD_PAGE_MAX+1]={0};size_t n=0;
    int ok=r2_ci_workspace_load_tx(db,&w)==0;
    if(ok) {p.workspace=w.store;p.workspace_generation=w.generation;}
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,"SELECT d.thread FROM main.ci_thread_dep d JOIN main.ci_thread t ON t.id=d.thread WHERE d.generation=?1 AND d.owner=?2 AND d.native_id=?3 AND d.thread>?4 AND d.thread<=?5 AND t.state IN(1,2,3) ORDER BY d.thread LIMIT ?6;",-1,&st,NULL):SQLITE_ERROR;
    for(size_t i=0;rc==SQLITE_OK && i<w.count;i++) {
        if(w.items[i].state!=R2_CI_ACTIVE) continue;
        R2CIActivation *a=&cues[p.cue_count];*a=w.items[i];
        p.cues[p.cue_count++]=(R2CIAttentionCue){.activation=a->id,.priority=a->priority};
        rc=r2_ci_bind_key(st,&a->receipt.key);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,after);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,through);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,(int64_t)limit+1);
        int64_t prev=after;
        if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
            int64_t id=sqlite3_column_int64(st,0);
            if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=prev || id>through) {rc=SQLITE_ERROR;break;}
            prev=id;r2_ci_attention_insert(ids,&n,limit+1,id);
        }
        if(rc==SQLITE_DONE) rc=sqlite3_reset(st);
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_OK;
    p.has_more=n>limit;p.count=p.has_more?limit:n;
    R2CIPageFault local={0};
    for(size_t i=0;ok && i<p.count;i++) {
        ok=r2_ci_thread_load_tx(db,ids[i],&threads[i])==1 && threads[i].state<R2_CI_THREAD_COMPLETED;
        if(ok) p.next_after=ids[i];
        else local=(R2CIPageFault){.id=ids[i],.before=i};
    }
    if(!ok) {if(fault) *fault=local;return -1;}
    p.target=*target_token;ok=1;
    for(size_t i=0;ok && i<p.cue_count;i++) p.cues[i].observed=r2_ci_registry_dependency_tx(index,&cues[i].receipt);
    for(size_t i=0;ok && i<p.count;i++) {
        const R2CIThread *t=&threads[i];R2CIAttentionCandidate *c=&p.items[i];
        ok=!memcmp(t->target.bytes,p.target.bytes,16) && !memcmp(t->store.bytes,p.workspace.bytes,16);
        if(!ok) {local=(R2CIPageFault){.id=ids[i],.before=i};break;}
        c->thread=t->id;c->version=t->version;c->state=t->state;
        for(size_t j=0;j<t->count;j++) {
            if(r2_ci_registry_dependency_tx(index,&t->deps[j])!=R2_CI_RESOLVED) c->unresolved++;
            for(size_t k=0;k<p.cue_count;k++) if(r2_evidence_key_equal(&t->deps[j].key,&cues[k].receipt.key)) {
                uint64_t bit=UINT64_C(1)<<k;c->matched|=bit;
                if(p.cues[k].observed==R2_CI_RESOLVED) {
                    c->current|=bit;c->counts[cues[k].priority-1]++;
                    if(r2_ci_revision_matches(&t->deps[j],&cues[k].receipt)) c->exact_revision|=bit;
                }
            }
        }
        if(!c->matched) {ok=0;local=(R2CIPageFault){.id=ids[i],.before=i};}
    }
    if(ok && layout) ok=layout(index,expected);
    if(!ok) {if(fault) *fault=local;return -1;}
    for(size_t i=1;i<p.count;i++) {
        R2CIAttentionCandidate c=p.items[i];size_t j=i;
        while(j && r2_ci_attention_before(&c,&p.items[j-1])) {p.items[j]=p.items[j-1];j--;}
        p.items[j]=c;
    }
    *out=p;return 0;
}

static inline int r2_ci_attention_page_observed(sqlite3 *db,sqlite3 *index,int64_t after,int64_t through,
    size_t limit,R2CIAttentionPage *out,R2CIPageFault *fault)
{
    return r2_ci_attention_page_observed_using(db,index,after,through,limit,out,fault,NULL,NULL);
}
static inline int r2_ci_attention_page(sqlite3 *db,sqlite3 *index,int64_t after,int64_t through,
    size_t limit,R2CIAttentionPage *out)
{
    return r2_ci_attention_page_observed(db,index,after,through,limit,out,NULL);
}
#endif
