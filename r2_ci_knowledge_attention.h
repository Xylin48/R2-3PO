#ifndef R2_CI_KNOWLEDGE_ATTENTION_H
#define R2_CI_KNOWLEDGE_ATTENTION_H
#include "r2_ci_attention.h"
#include "r2_ci_knowledge_result.h"
#include "r2_ci_association.h"
#include "r2_ci_delivery.h"

/* Existing workspace cues can bring an unresolved hypothesis or native
 * association into consideration. Only exact source identity matches;
 * repeated classification and mirrored evidence do not increase rank.
 * Adopted candidate revisions retain their direction and observed status.
 * Discovery does not itself adopt a relation or resolve native payload. */
typedef enum {R2_CI_KNOWLEDGE_HYPOTHESIS=1,R2_CI_KNOWLEDGE_ASSOCIATION} R2CIKnowledgeKind;
typedef struct {
    R2CIAssociation receipt;
    int materialized;
    R2CIResolution edge,from,to;
} R2CIKnowledgeAssociation;
typedef struct {
    int64_t id;
    uint64_t matched,current;
    R2CIAdoption adoption; /* for a candidate, not a native association */
    int comparison_pending,comparison_older;
    union {R2CIMetaReview hypothesis;R2CIKnowledgeAssociation association;} review;
} R2CIKnowledgeItem;
typedef struct {
    R2EvidenceGeneration workspace,target;
    int64_t workspace_generation,next_after;
    R2CIKnowledgeKind kind;
    size_t cue_count,count;
    int has_more;
    R2CIAttentionCue cues[R2_CI_WORKSPACE_MAX];
    R2CIKnowledgeItem items[R2_CI_THREAD_PAGE_MAX];
} R2CIKnowledgePage;

/* Maintain the smallest cap distinct IDs and all matching cue bits.
 * Each query uses an existing source-ref index and bounded lookahead.
 * IDs define pagination, not confidence or strength of association. */
static inline void r2_ci_knowledge_insert(R2CIKnowledgeItem *items,size_t *n,
    size_t cap,int64_t id,uint64_t bit)
{
    size_t i=0;while(i<*n && items[i].id<id)i++;
    if(i<*n && items[i].id==id) {items[i].matched|=bit;return;}
    if(i==cap) return;
    if(*n<cap) (*n)++;
    for(size_t j=*n-1;j>i;j--) items[j]=items[j-1];
    items[i]=(R2CIKnowledgeItem){.id=id,.matched=bit};
}
static inline int r2_ci_knowledge_collect_statement(sqlite3_stmt *st,
    const R2EvidenceKey *key,int64_t after,int64_t through,size_t cap,uint64_t bit,
    R2CIKnowledgeItem *items,size_t *n)
{
    int rc=r2_ci_bind_key(st,key);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,(int64_t)cap);
    int64_t prev=after;size_t rows=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t id=sqlite3_column_int64(st,0);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=prev || id>through || ++rows>cap) {rc=SQLITE_ERROR;break;}
        prev=id;r2_ci_knowledge_insert(items,n,cap,id,bit);
    }
    int reset=sqlite3_reset(st),clear=sqlite3_clear_bindings(st);
    return reset==SQLITE_OK && clear==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}
static inline int r2_ci_knowledge_collect(sqlite3 *index,const char *sql,
    const R2EvidenceKey *key,int64_t after,int64_t through,size_t cap,uint64_t bit,
    R2CIKnowledgeItem *items,size_t *n)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(index,sql,-1,&st,NULL);
    int ok=rc==SQLITE_OK && !r2_ci_knowledge_collect_statement(st,key,after,through,cap,bit,items,n);
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}
#define R2_CI_KNOWLEDGE_REF "(SELECT id FROM main.ci_ref WHERE generation=?1 AND owner=?2 AND native_id=?3)"
#define R2_CI_KNOWLEDGE_QUERY(table,ref,id) "SELECT DISTINCT " id " FROM main." table " WHERE " ref "=" R2_CI_KNOWLEDGE_REF " AND " id ">?4 AND " id "<=?5 ORDER BY " id " LIMIT ?6;"

/* Reuse the existing bounded index probes within one caller-owned snapshot.
 * Prepare each branch once rather than once per cue. No statements, result
 * rows, or native receipts survive the transaction. Query-major traversal
 * preserves the same smallest cap IDs and all matching bits: an evicted ID
 * already has cap smaller distinct IDs and can never reenter that prefix. */
static inline int r2_ci_knowledge_collect_many(sqlite3 *index,R2CIKnowledgeKind kind,
    const R2EvidenceKey *keys,const uint64_t *bits,size_t count,int64_t after,int64_t through,
    size_t cap,R2CIKnowledgeItem *items,size_t *n)
{
    if(!index || kind<1 || kind>2 || count>64 || (count && (!keys || !bits)) ||
        after<0 || through<after || !cap || cap>R2_CI_THREAD_PAGE_MAX+1 ||
        !items || !n || *n>cap) return -1;
    if(!count) return 0;
    for(size_t i=0;i<count;i++) if(!r2_evidence_key_valid(&keys[i]) || !bits[i]) return -1;
    static const char *const hypotheses[]={
        R2_CI_KNOWLEDGE_QUERY("ci_candidate","subject","id"),
        R2_CI_KNOWLEDGE_QUERY("ci_candidate","object","id"),
        R2_CI_KNOWLEDGE_QUERY("ci_candidate_evidence","evidence","candidate"),
        R2_CI_KNOWLEDGE_QUERY("ci_candidate_evidence","root","candidate"),
        R2_CI_KNOWLEDGE_QUERY("ci_candidate_cue","source","candidate")};
    static const char *const associations[]={
        "SELECT edge_ref FROM main.ci_relation WHERE edge_ref=" R2_CI_KNOWLEDGE_REF " AND edge_ref>?4 AND edge_ref<=?5 LIMIT ?6;",
        R2_CI_KNOWLEDGE_QUERY("ci_relation","from_ref","edge_ref"),
        R2_CI_KNOWLEDGE_QUERY("ci_relation","to_ref","edge_ref")};
    const char *const *queries=kind==R2_CI_KNOWLEDGE_HYPOTHESIS?hypotheses:associations;
    size_t queries_n=3;
    if(kind==R2_CI_KNOWLEDGE_HYPOTHESIS) {
        int present=r2_ci_candidate_cues_present(index);
        if(present<0) return -1;
        queries_n=present?5:4;
    }
    for(size_t j=0;j<queries_n;j++) {
        sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(index,queries[j],-1,&st,NULL);
        int ok=rc==SQLITE_OK;
        for(size_t i=0;ok && i<count;i++)
            ok=!r2_ci_knowledge_collect_statement(st,&keys[i],after,through,cap,bits[i],items,n);
        if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    }
    return 0;
}
/* Retain the single-key interface for existing callers. */
static inline int r2_ci_knowledge_collect_key(sqlite3 *index,R2CIKnowledgeKind kind,
    const R2EvidenceKey *key,int64_t after,int64_t through,size_t cap,uint64_t bit,
    R2CIKnowledgeItem *items,size_t *n)
{
    return r2_ci_knowledge_collect_many(index,kind,key,&bit,1,after,through,cap,items,n);
}

/* Two sequential snapshots, no cross-store locks. An observed-current
 * cue is relevance only; review metadata does not establish truth.
 * Association discovery includes unmateralized native relation mappings
 * so the owner may choose to resolve/refresh them later. Never expose
 * source payload from this page. Resolve fresh native evidence for use.
 * A selected hypothesis can be pinned with r2_ci_concept_review before
 * committing its continuation; discovery is not a review receipt. */
static inline int r2_ci_knowledge_page_observed_using(sqlite3 *work,sqlite3 *index,
    R2CIKnowledgeKind kind,int64_t after,int64_t through,size_t limit,R2CIKnowledgePage *out,R2CIPageFault *fault,
    R2CIIndexBinding layout,const void *expected)
{
    if(fault) *fault=(R2CIPageFault){0};
    if(!out) return -1;
    *out=(R2CIKnowledgePage){0};
    if(!work || !index || (layout?work!=index:work==index) || kind<1 || kind>2 ||
        after<0 || through<after || !limit || limit>R2_CI_THREAD_PAGE_MAX ||
        !sqlite3_get_autocommit(work) || !sqlite3_get_autocommit(index) || (!layout && !r2_ci_schema_ready(index))) return -1;
    R2CIWorkspace w={0};R2CIDelivery delivery={0};
    if((!layout && !r2_ci_workspace_db_ready(work)) || sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    if(layout && !layout(work,expected)) return r2_ci_finish(work,0);
    int work_ok=!r2_ci_workspace_load_tx(work,&w) && !r2_ci_delivery_cursor_tx(work,&delivery);
    if(layout) {if(!work_ok) return r2_ci_finish(work,0);}
    else if(r2_ci_finish(work,work_ok)) return -1;
    R2CIKnowledgePage p={.workspace=w.store,.workspace_generation=w.generation,.kind=kind,.next_after=after};
    R2CIKnowledgeItem candidates[R2_CI_THREAD_PAGE_MAX+1]={0};
    size_t n=0;
    if(!layout && sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2EvidenceGeneration journal={0};
    int ok=(layout?r2_ci_consolidation_token_row(index,&p.target):r2_ci_consolidation_token(index,&p.target))==0 && !r2_ci_delivery_token(index,&journal) &&
        !memcmp(delivery.target.bytes,p.target.bytes,16) && !memcmp(delivery.journal.bytes,journal.bytes,16);
    uint64_t current=0;
    R2EvidenceKey keys[R2_CI_WORKSPACE_MAX]={0};
    uint64_t bits[R2_CI_WORKSPACE_MAX]={0};
    for(size_t i=0;ok && i<w.count;i++) {
        const R2CIActivation *a=&w.items[i];
        if(a->state!=R2_CI_ACTIVE) continue;
        uint64_t bit=UINT64_C(1)<<p.cue_count;
        R2CIResolution observed=r2_ci_registry_dependency_tx(index,&a->receipt);
        p.cues[p.cue_count++]=(R2CIAttentionCue){.activation=a->id,.priority=a->priority,.observed=observed};
        if(observed==R2_CI_RESOLVED) current|=bit;
        keys[p.cue_count-1]=a->receipt.key;
        bits[p.cue_count-1]=bit;
    }
    if(ok) ok=!r2_ci_knowledge_collect_many(index,kind,keys,bits,p.cue_count,
        after,through,limit+1,candidates,&n);
    p.has_more=n>limit;p.count=p.has_more?limit:n;
    R2CIPageFault local={0};
    for(size_t i=0;ok && i<p.count;i++) {
        R2CIKnowledgeItem *item=&p.items[i];*item=candidates[i];item->current=item->matched&current;
        p.next_after=item->id;
        if(kind==R2_CI_KNOWLEDGE_HYPOTHESIS) {
            R2CIConceptReview review={0};
            ok=r2_ci_concept_review_using_tx(index,item->id,&review,layout,expected)==1 &&
                r2_ci_adoption_using_tx(index,&review,&item->adoption,layout,expected)>=0;
            if(ok) {
                item->review.hypothesis=review.review;
                item->comparison_pending=review.comparison_pending;item->comparison_older=review.comparison_older;
            }
        } else {
            R2CIRelation r={0};R2CIKnowledgeAssociation *a=&item->review.association;
            ok=r2_ci_relation_read_tx(index,item->id,&r)==1;
            if(ok) {
                int found=r2_ci_assoc_read_tx(index,item->id,&a->receipt);
                ok=found>=0;a->materialized=found==1;
                a->edge=r2_ci_meta_endpoint_tx(index,&r.edge);
                a->from=r2_ci_meta_endpoint_tx(index,&r.from);
                a->to=r2_ci_meta_endpoint_tx(index,&r.to);
            }
        }
        if(!ok) local=(R2CIPageFault){.id=item->id,.before=i};
    }
    if(ok && layout) ok=layout(index,expected);
    if(r2_ci_finish(index,ok)) {
        if(fault && sqlite3_get_autocommit(index)) *fault=local;
        return -1;
    }
    *out=p;return 0;
}

/* Caller owns both read snapshots, including the bound canonical token(s).
 * No transaction lifecycle or native source access belongs to this page. */
static inline int r2_ci_knowledge_page_owned_tx(sqlite3 *work,sqlite3 *index,
    R2CIKnowledgeKind kind,int64_t after,int64_t through,size_t limit,R2CIKnowledgePage *out,R2CIPageFault *fault,
    R2CIIndexBinding layout,const void *expected,const R2EvidenceGeneration *target_token,const R2EvidenceGeneration *journal_token)
{
    if(fault) *fault=(R2CIPageFault){0};
    if(!out) return -1;
    *out=(R2CIKnowledgePage){0};
    if(!work || !index || !layout || !target_token || !journal_token ||
        !r2_evidence_generation_valid(target_token) || !r2_evidence_generation_valid(journal_token) ||
        sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index) || !layout(index,expected) ||
        kind<1 || kind>2 || after<0 || through<after || !limit || limit>R2_CI_THREAD_PAGE_MAX) return -1;
    R2CIWorkspace w={0};R2CIDelivery delivery={0};
    if(r2_ci_workspace_load_tx(work,&w) || r2_ci_delivery_cursor_tx(work,&delivery)) return -1;
    R2CIKnowledgePage p={.workspace=w.store,.workspace_generation=w.generation,.kind=kind,.next_after=after};
    R2CIKnowledgeItem candidates[R2_CI_THREAD_PAGE_MAX+1]={0};
    size_t n=0;
    p.target=*target_token;
    R2CIIndexTokens tokens={.target=*target_token,.journal=*journal_token};
    int ok=!memcmp(delivery.target.bytes,p.target.bytes,16) && !memcmp(delivery.journal.bytes,journal_token->bytes,16);
    uint64_t current=0;
    R2EvidenceKey keys[R2_CI_WORKSPACE_MAX]={0};
    uint64_t bits[R2_CI_WORKSPACE_MAX]={0};
    for(size_t i=0;ok && i<w.count;i++) {
        const R2CIActivation *a=&w.items[i];
        if(a->state!=R2_CI_ACTIVE) continue;
        uint64_t bit=UINT64_C(1)<<p.cue_count;
        R2CIResolution observed=r2_ci_registry_dependency_tx(index,&a->receipt);
        p.cues[p.cue_count++]=(R2CIAttentionCue){.activation=a->id,.priority=a->priority,.observed=observed};
        if(observed==R2_CI_RESOLVED) current|=bit;
        keys[p.cue_count-1]=a->receipt.key;
        bits[p.cue_count-1]=bit;
    }
    if(ok) ok=!r2_ci_knowledge_collect_many(index,kind,keys,bits,p.cue_count,
        after,through,limit+1,candidates,&n);
    p.has_more=n>limit;p.count=p.has_more?limit:n;
    R2CIPageFault local={0};
    for(size_t i=0;ok && i<p.count;i++) {
        R2CIKnowledgeItem *item=&p.items[i];*item=candidates[i];item->current=item->matched&current;
        p.next_after=item->id;
        if(kind==R2_CI_KNOWLEDGE_HYPOTHESIS) {
            R2CIConceptReview review={0};
            ok=r2_ci_concept_review_owned_tx(index,item->id,&review,layout,expected,&tokens)==1 &&
                r2_ci_adoption_named_using_tx(index,&review,&item->adoption,R2_CI_MANIFEST_NAMES_LEGACY,layout,expected,&tokens)>=0;
            if(ok) {
                item->review.hypothesis=review.review;
                item->comparison_pending=review.comparison_pending;item->comparison_older=review.comparison_older;
            }
        } else {
            R2CIRelation r={0};R2CIKnowledgeAssociation *a=&item->review.association;
            ok=r2_ci_relation_read_tx(index,item->id,&r)==1;
            if(ok) {
                int found=r2_ci_assoc_read_tx(index,item->id,&a->receipt);
                ok=found>=0;a->materialized=found==1;
                a->edge=r2_ci_meta_endpoint_tx(index,&r.edge);
                a->from=r2_ci_meta_endpoint_tx(index,&r.from);
                a->to=r2_ci_meta_endpoint_tx(index,&r.to);
            }
        }
        if(!ok) local=(R2CIPageFault){.id=item->id,.before=i};
    }
    if(ok && layout) ok=layout(index,expected);
    if(!ok) {if(fault) *fault=local;return -1;}
    *out=p;return 0;
}

static inline int r2_ci_knowledge_page_observed(sqlite3 *work,sqlite3 *index,
    R2CIKnowledgeKind kind,int64_t after,int64_t through,size_t limit,R2CIKnowledgePage *out,R2CIPageFault *fault)
{
    return r2_ci_knowledge_page_observed_using(work,index,kind,after,through,limit,out,fault,NULL,NULL);
}
static inline int r2_ci_knowledge_page(sqlite3 *work,sqlite3 *index,
    R2CIKnowledgeKind kind,int64_t after,int64_t through,size_t limit,R2CIKnowledgePage *out)
{
    return r2_ci_knowledge_page_observed(work,index,kind,after,through,limit,out,NULL);
}
#undef R2_CI_KNOWLEDGE_QUERY
#undef R2_CI_KNOWLEDGE_REF
#endif
