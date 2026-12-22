#ifndef R2_CI_SINGLE_FILE_REASONING_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_REASONING_EXPERIMENT_H
#include "r2_ci_single_file_manifest_experiment.h"
#include "r2_ci_reasoning_pending.h"
#include "r2_ci_reasoning_model.h"

/* A pending classification is bound to the original exact workspace
 * receipt, not merely the currently selected candidate. Registry writes
 * during native observation must still own that receipt. */
typedef struct {
    const R2CISingleFileExpected *expected;
    const R2CIReasoningReceipt *receipt;
} R2CISingleReasoningBinding;

static inline int r2_ci_single_file_reasoning_pending_tx(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIReasoningReceipt *receipt)
{
    if(!receipt || receipt->id<=0 || receipt->state!=R2_CI_REASON_PENDING ||
        !r2_ci_single_file_current_tx(db,expected) ||
        memcmp(receipt->review.target.bytes,expected->lineage.target.bytes,16) ||
        memcmp(receipt->review.journal.bytes,expected->lineage.journal.bytes,16)) return -1;
    R2CIReasoningReceipt current={0};
    int n=r2_ci_reasoning_receipt_read_tx(db,receipt->id-1,receipt->id,R2_CI_REASON_PENDING,&current);
    return n==1 && !r2_ci_reasoning_receipt_same(receipt,&current)?-1:n;
}

static inline int r2_ci_single_file_reasoning_binding(sqlite3 *db,const void *context)
{
    const R2CISingleReasoningBinding *b=context;
    return b && r2_ci_single_file_reasoning_pending_tx(db,b->expected,b->receipt)==1;
}

static inline int r2_ci_single_file_reasoning_pending_read(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t after,int64_t through,R2CIReasoningReceipt *out)
{
    if(!out) return -1;
    *out=(R2CIReasoningReceipt){0};
    if(!db || after<0 || through<after || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIReasoningReceipt r={0};
    int n=r2_ci_single_file_current_tx(db,expected)?
        r2_ci_reasoning_receipt_read_tx(db,after,through,R2_CI_REASON_PENDING,&r):-1;
    if(n==1 && (memcmp(r.review.target.bytes,expected->lineage.target.bytes,16) ||
        memcmp(r.review.journal.bytes,expected->lineage.journal.bytes,16))) n=-1;
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n==1) *out=r;
    return n;
}

/* The destination append has a separate durable boundary even though
 * both roles now live in one file. Replays acknowledge the original
 * exact classification without repeating native owner reads. */
static inline int r2_ci_single_file_reasoning_ack(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIReasoningReceipt *r,R2CIReasoningState state)
{
    if(!r || r2_ci_single_file_begin_write(db,expected)) return -1;
    int exists=r2_ci_single_file_reasoning_pending_tx(db,expected,r)==1?
        r2_ci_reasoning_classified_tx(db,r):-1;
    int ok=exists>=0 && (state==R2_CI_REASON_APPLIED?exists==1:exists==0) &&
        !r2_ci_reasoning_ack_tx(db,r,state);
    if(ok) ok=r2_ci_reasoning_classified_tx(db,r)==exists;
    return r2_ci_single_file_finish_write(db,expected,ok);
}

static inline int r2_ci_single_file_reasoning_step(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t after,int64_t through,R2CISourceReader read,void *source,R2CIReasoningReceipt *out)
{
    if(!out) return -1;
    *out=(R2CIReasoningReceipt){0};
    if(!read) return -1;
    R2CIReasoningReceipt r={0};
    int found=r2_ci_single_file_reasoning_pending_read(db,expected,after,through,&r);
    if(found!=1) return found;
    if(sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int exists=r2_ci_single_file_reasoning_pending_tx(db,expected,&r)==1?
        r2_ci_reasoning_classified_tx(db,&r):-1;
    if(r2_ci_finish(db,exists>=0)) return -1;
    R2CIReasoningState result=exists?R2_CI_REASON_APPLIED:R2_CI_REASON_PENDING;
    if(!exists) {
        R2CISingleReasoningBinding binding={expected,&r};
        R2CIRevision observed[R2_CI_REASON_INPUT_MAX]={0},now={0};
        int ready=1;
        for(size_t i=0;i<r.decision.considered_count;i++) {
            const R2CIRevision *prior=&r.decision.considered[i];
            R2CIRevision current={0};
            R2CITurnResult fresh=r2_ci_turn_refresh_using_mode(db,NULL,&prior->key,read,source,
                r2_ci_single_file_reasoning_binding,&binding,1,&current);
            if(fresh==R2_CI_TURN_ERROR) return -1;
            if(fresh==R2_CI_TURN_STALE || fresh==R2_CI_TURN_INCOMPLETE ||
                (fresh==R2_CI_TURN_OK && !r2_ci_revision_matches(prior,&current))) {
                result=R2_CI_REASON_OBSOLETE;ready=0;break;
            }
            if(fresh!=R2_CI_TURN_OK) ready=0;
            else {
                observed[i]=current;
                if(r2_evidence_key_equal(&prior->key,&r.decision.source.key)) now=current;
            }
        }
        if(ready && r2_ci_revision_matches(&r.decision.source,&now)) {
            if(r2_ci_single_file_begin_write(db,expected)) return -1;
            int applied=r2_ci_single_file_reasoning_pending_tx(db,expected,&r)==1?
                r2_ci_reasoning_apply_observed_tx(db,&r,observed,r2_ci_single_file_index_layout,expected,NULL):-1;
            int ok=applied>=0 && r2_ci_single_file_reasoning_pending_tx(db,expected,&r)==1;
            if(ok) result=(R2CIReasoningState)applied;
            if(ok && result==R2_CI_REASON_CAPACITY) {
                if(sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
            } else if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;
        }
    }
    if(result!=R2_CI_REASON_PENDING && r2_ci_single_file_reasoning_ack(db,expected,&r,result)) return -1;
    r.state=result;*out=r;return 1;
}
static inline R2CIConceptResult r2_ci_single_file_reasoning_gap_current(const R2CISingleSelection *v,
    const R2CIReasoningDecision *d,const R2EvidenceKey *key,R2CIAttentionGap gap,
    R2CISourceReader read,void *source)
{
    const R2CIConceptSelection *selection=&v->selection;
    const R2CIConceptSources *s=&selection->refresh.sources;
    for(size_t j=0;j<d->considered_count;j++)
        if(r2_evidence_key_equal(key,&d->considered[j].key)) return R2_CI_CONCEPT_ERROR;
    size_t pos=0;
    for(;pos<s->count;pos++) if(r2_evidence_key_equal(key,&s->sources[pos].key)) break;
    if(pos==s->count) return R2_CI_CONCEPT_ERROR;
    const R2CIConceptObservation *o=&selection->refresh.observations[pos];
    int resolved=o->exact_observation && o->status==R2_CI_RESOLVED;
    if(gap==R2_CI_ATTENTION_UNAVAILABLE) {
        if(resolved) return R2_CI_CONCEPT_RETRY;
    } else if(gap==R2_CI_ATTENTION_NO_TEXT) {
        if(!resolved) return R2_CI_CONCEPT_RETRY;
        R2EvidenceScopedPage p={0};
        R2CIConceptRefreshResult rc=r2_ci_single_file_selection_payload(v,pos,read,source,&p);
        int admitted=rc==R2_CI_CONCEPT_REFRESH_COMPLETE &&
            r2_ci_reasoning_admissible_user(r2_ci_reasoning_user(p.page.records));
        r2_evidence_scoped_release(&p);
        if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE || admitted)
            return rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
    } else return R2_CI_CONCEPT_ERROR;
    return R2_CI_CONCEPT_OK;
}
static inline R2CIConceptResult r2_ci_single_file_reasoning_gaps_current_mode(const R2CISingleSelection *v,
    const R2CIReasoningDecision *d,R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx)
{
    const R2CIConceptSelection *selection=&v->selection;
    const R2CIConceptSources *s=&selection->refresh.sources;
    for(size_t i=0;i<R2_CI_HISTORY_FOCUS_MAX;i++) {
        R2CIAttentionGap gap=d->gaps[i];
        if(!gap) continue;
        if(yield && yield(yield_ctx)) return R2_CI_CONCEPT_RETRY;
        if(!s->rotation_epoch || !s->rotation_roots[i] || !s->focus_rows[i].id) return R2_CI_CONCEPT_ERROR;
        R2CIConceptResult rc=r2_ci_single_file_reasoning_gap_current(v,d,
            &s->focus_rows[i].lineage.root.key,gap,read,source);
        if(rc!=R2_CI_CONCEPT_OK) return rc;
    }
    if(d->comparison_gap) {
        if(yield && yield(yield_ctx)) return R2_CI_CONCEPT_RETRY;
        if(!s->comparison_requested || !s->comparison_selected.id) return R2_CI_CONCEPT_ERROR;
        return r2_ci_single_file_reasoning_gap_current(v,d,
            &s->comparison_selected.key,d->comparison_gap,read,source);
    }
    return R2_CI_CONCEPT_OK;
}



static inline R2CIConceptResult r2_ci_single_file_reasoning_gaps_current(const R2CISingleSelection *v,
    const R2CIReasoningDecision *d,R2CISourceReader read,void *source)
{return r2_ci_single_file_reasoning_gaps_current_mode(v,d,read,source,NULL,NULL);}

/* Read all plan families in the same validated physical snapshot.
 * The two logical roles are still addressed independently. */
/* Host cadence reads continuation metadata before collecting input.
 * A stale or pending thread is idle, not an attempted reasoning unit.
 * Full selection/receipt validation remains in reasoning_plan_tx. */
/* Private, stack-scoped proof for the read-only reasoning calls below.
 * The owner establishes full logical identity (and, for a plan, exact
 * selection) in its pinned main read transaction before constructing
 * this value. Nested readers do not own transactions, publish caches,
 * or call a native reader. They can reuse that same observed cut;
 * all individual token, evidence, review and plan checks remain.
 * Never carry this value across a commit, native callback or write.
 * Existing write callers keep the original full binding predicates. */
typedef struct {
    sqlite3 *db;
    sqlite3_int64 changes;
} R2CISingleReasoningRead;

static inline int r2_ci_single_file_reasoning_read_bound(sqlite3 *db,const void *context)
{
    const R2CISingleReasoningRead *cut=context;
    return cut && db && db==cut->db && !sqlite3_get_autocommit(db) &&
        sqlite3_txn_state(db,"main")==SQLITE_TXN_READ &&
        sqlite3_total_changes64(db)==cut->changes;
}

static inline int r2_ci_single_file_reasoning_preflight(sqlite3 *db,
    const R2CISingleFileExpected *expected,int64_t thread,int64_t version,R2CIConceptContinuation *out)
{
    if(!out) return -1;
    *out=(R2CIConceptContinuation){0};
    if(!db || !expected || thread<=0 || version<=0 || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIConceptContinuation v={0};
    int n=r2_ci_single_file_current_tx(db,expected)?
        r2_ci_concept_continuation_work_tx(&expected->lineage,db,thread,&v):-1;
    if(n==1 && (v.thread.version!=version || v.thread.state>=R2_CI_THREAD_COMPLETED)) n=0;
    if(n==1) {
        int pending=r2_ci_decision_thread_pending_query(db,thread);
        if(pending) n=pending<0?-1:0;
    }
    if(n==1) {
        R2CISingleReasoningRead cut={db,sqlite3_total_changes64(db)};
        if(!r2_ci_single_file_reasoning_read_bound(db,&cut)) n=-1;
        else {
            n=r2_ci_concept_review_using_tx(db,v.saved.candidate,&v.current,
                r2_ci_single_file_reasoning_read_bound,&cut);
            if(!r2_ci_single_file_reasoning_read_bound(db,&cut)) n=-1;
        }
        if(n==1) r2_ci_concept_continuation_observed(&v,n);
    }
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n==1) *out=v;
    return n;
}

static inline int r2_ci_single_file_reasoning_plan_tx(const R2CISingleSelection *v,
    R2CIThread *t,R2CIReasoningInput *out)
{
    *out=(R2CIReasoningInput){0};*t=(R2CIThread){0};
    if(!v || !v->db || v->selection.result!=R2_CI_CONCEPT_REFRESH_COMPLETE) return -1;
    sqlite3 *db=v->db;const R2CIConceptSelection *s=&v->selection;
    R2CIConceptReview current={0};
    if(r2_ci_single_file_selection_current_tx(db,v)!=R2_CI_CONCEPT_REFRESH_PROGRESS) return -1;
    R2CISingleReasoningRead cut={db,sqlite3_total_changes64(db)};
    int read_only=r2_ci_single_file_reasoning_read_bound(db,&cut);
    R2CIIndexBinding layout=read_only?r2_ci_single_file_reasoning_read_bound:r2_ci_single_file_selection_layout;
    const void *binding=read_only?(const void *)&cut:(const void *)v;
    if(r2_ci_decision_thread_pending_query(db,s->thread)!=0 ||
        r2_ci_concept_refresh_finish_using_tx(db,&s->refresh,layout,binding,&current)!=
            R2_CI_CONCEPT_REFRESH_COMPLETE ||
        !r2_ci_concept_same(&current,&s->review) ||
        r2_ci_thread_load_tx(db,s->thread,t)!=1 || t->version!=s->version ||
        t->state>=R2_CI_THREAD_COMPLETED) return -1;
    R2CIReasoningInput p={.thread=s->thread,.version=s->version,.base=s->base,.review=current,
        .scope=r2_ci_reasoning_scope(&s->refresh.sources),.total=s->refresh.sources.count};
    if(p.total>R2_CI_CONCEPT_SOURCE_MAX || r2_ci_cumulative_plan_tx(db,s,&p.cumulative)<0) return -1;
    if(p.cumulative.start && p.cumulative.done==p.cumulative.total &&
        r2_ci_synthesis_plan_tx(db,s,&p.cumulative,&p.synthesis)<0) return -1;
    int n=r2_ci_extended_attention_shared_tx(db,s->thread,s->version,&current,0,
        layout,binding,&p.extended);
    if((n!=0 && n!=1) || !r2_ci_extended_attention_same(&p.extended,&s->extended)) return -1;
    if(n==1 && !p.extended.next.ref && !p.extended.progress.gaps && !p.extended.progress.deferred &&
        r2_ci_extended_synthesis_plan_tx(db,&p.extended.progress,s->version,&p.extended_synthesis)!=1)
        return -1;
    if(read_only && !r2_ci_single_file_reasoning_read_bound(db,&cut)) return -1;
    *out=p;return 0;
}

static inline R2CIConceptRefreshResult r2_ci_single_file_reasoning_payload(const void *context,size_t position,
    R2CISourceReader read,void *source,R2EvidenceScopedPage *out)
{return r2_ci_single_file_selection_payload(context,position,read,source,out);}

static inline int r2_ci_single_file_reasoning_gap(const void *context,size_t position,R2CIExtendedGapReason reason)
{return r2_ci_single_file_selection_record_gap(context,position,reason);}

static inline int r2_ci_single_file_reasoning_plans_same(const R2CIReasoningInput *a,const R2CIReasoningInput *b)
{
    return a->thread==b->thread && a->version==b->version && a->total==b->total &&
        r2_ci_concept_selection_bases_same(&a->base,&b->base) &&
        r2_ci_concept_same(&a->review,&b->review) && r2_ci_reasoning_scope_same(&a->scope,&b->scope) &&
        r2_ci_cumulative_same(&a->cumulative,&b->cumulative) &&
        a->synthesis.start==b->synthesis.start &&
        (!a->synthesis.start || r2_ci_synthesis_same(&a->synthesis,&b->synthesis)) &&
        r2_ci_extended_attention_same(&a->extended,&b->extended) &&
        (!a->extended.progress.session.start || a->extended.next.ref ||
         a->extended.progress.gaps || a->extended.progress.deferred ||
         r2_ci_extended_synthesis_same(&a->extended_synthesis,&b->extended_synthesis));
}

/* Reuse the original bounded slot collector and JSON encoder. No native
 * callback occurs within either derived read snapshot. The second
 * snapshot revalidates the plans and supplies only current offers. */
static inline int r2_ci_single_file_reasoning_input(const R2CISingleSelection *v,
    R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,R2CIReasoningInput *out)
{
    if(!out) return -1;
    *out=(R2CIReasoningInput){0};
    if(!v || !v->db || !read) return -1;
    if(yield && yield(yield_ctx)) return R2_CI_REASON_YIELDED;
    sqlite3 *db=v->db;const R2CIConceptSelection *s=&v->selection;
    if(!sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIThread t={0};R2CIReasoningInput in={0};
    int ok=!r2_ci_single_file_reasoning_plan_tx(v,&t,&in);
    if(r2_ci_finish(db,ok)) return -1;
    int n=r2_ci_reasoning_collect(s,r2_ci_single_file_reasoning_payload,r2_ci_single_file_reasoning_gap,
        v,read,source,yield,yield_ctx,&in);
    if(n!=1) return n;
    if(yield && yield(yield_ctx)) {r2_ci_reasoning_input_release(&in);return R2_CI_REASON_YIELDED;}
    if(sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) goto fail;
    R2CIReasoningInput fresh={0};
    ok=!r2_ci_single_file_reasoning_plan_tx(v,&t,&fresh) &&
        r2_ci_single_file_reasoning_plans_same(&in,&fresh) &&
        r2_ci_adoption_using_tx(db,&in.review,&in.adoption,r2_ci_single_file_index_layout,&v->expected)>=0;
    R2CIRevision considered[R2_CI_REASON_INPUT_MAX]={0};
    for(size_t i=0;i<in.count;i++) considered[i]=in.items[i].receipt;
    if(ok && in.extended.progress.retry.version && in.extended_slot)
        ok=r2_ci_extended_prior_read_tx(db,&in.extended.progress,&in.review,&in.extended.next,
            &considered[in.extended_slot-1],&in.extended_prior)==1;
    if(ok) {
        in.reaffirm_allowed=!s->refresh.sources.history_before && !s->refresh.sources.comparison_pending &&
            !s->refresh.sources.comparison_older && in.endpoint_slots[0] && in.endpoint_slots[1] &&
            in.endpoint_slots[0]!=in.endpoint_slots[1] && r2_ci_meta_basis_state(&in.review.review)!=R2_CI_ORIGIN_CURRENT;
        in.adopt_allowed=in.adoption.state!=R2_CI_ADOPTION_CURRENT &&
            r2_ci_meta_learning_eligibility(&in.review.review)==R2_CI_LEARN_ELIGIBLE &&
            r2_ci_knowledge_complete_input(&s->refresh.sources,considered,in.count);
    }
    if(ok && in.adoption.state!=R2_CI_ADOPTION_CURRENT && in.synthesis.start && !in.synthesis.count &&
        in.synthesis.after==in.synthesis.total) {
        R2CICumulativeManifest manifest={0};
        n=r2_ci_manifest_export_tx(db,s,&manifest);
        ok=n>=0;
        if(n==1 && r2_ci_manifest_eligible(&manifest,&in.review)) {
            in.cumulative_adopt_allowed=1;memcpy(in.manifest_digest,manifest.digest,32);
        }
    }
    if(ok && in.adoption.state!=R2_CI_ADOPTION_CURRENT && in.extended.progress.session.start &&
        in.extended_synthesis.last.through==in.extended.progress.session.total) {
        n=r2_ci_extended_offer_shared_tx(db,&v->expected.lineage,s->thread,s->version,&in.review,
            r2_ci_single_file_selection_layout,v,&in.extended_offer);
        ok=n>=0;if(ok) in.extended_adopt_allowed=n;
    }
    if(r2_ci_finish(db,ok)) goto fail;
    if(r2_ci_reasoning_input_json(&in,s,&t)) goto fail;
    *out=in;return 1;
fail:
    r2_ci_reasoning_input_release(&in);return -1;
}

/* The caller supplies a decision parsed from its actual bounded input.
 * Re-read the exact native evidence before taking the write snapshot.
 * Checkpoint, receipt, assessment and intent writes then commit together.
 * No automatic inference or learned-result publication is performed. */
/* A cooperative interruption before the atomic write is a retry, not
 * a committed checkpoint. The detached wrapper retains its original API. */
static inline R2CIConceptResult r2_ci_single_file_reasoning_save_mode(const R2CISingleSelection *v,
    const R2CIReasoningDecision *d,R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,R2CIThread *out)
{
    if(!out) return R2_CI_CONCEPT_ERROR;
    *out=(R2CIThread){0};
    if(!v || !v->db || v->selection.result!=R2_CI_CONCEPT_REFRESH_COMPLETE ||
        !r2_ci_reasoning_decision_valid(d) || !read) return R2_CI_CONCEPT_ERROR;
    sqlite3 *db=v->db;
    const R2CIConceptSelection *selection=&v->selection;
    if(!r2_ci_concept_selection_bases_same(&selection->base,&d->base)) return R2_CI_CONCEPT_RETRY;
    if(yield && yield(yield_ctx)) return R2_CI_CONCEPT_RETRY;
    if(!sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK)
        return R2_CI_CONCEPT_ERROR;
    R2CIConceptRefreshResult initial=r2_ci_single_file_selection_current_tx(db,v);
    int pending=initial==R2_CI_CONCEPT_REFRESH_PROGRESS?
        r2_ci_decision_thread_pending_query(db,selection->thread):0;
    if(r2_ci_finish(db,initial!=R2_CI_CONCEPT_REFRESH_ERROR && pending>=0)) return R2_CI_CONCEPT_ERROR;
    if(initial!=R2_CI_CONCEPT_REFRESH_PROGRESS || pending) return R2_CI_CONCEPT_RETRY;
    const R2CIConceptSources *sources=&selection->refresh.sources;
    R2CIReasoningScope scope=r2_ci_reasoning_scope(sources);
    if(!r2_ci_reasoning_scope_same(&scope,&d->scope)) return R2_CI_CONCEPT_RETRY;
    if(d->knowledge.kind==R2_CI_KNOWLEDGE_ADOPT &&
        (r2_ci_meta_learning_eligibility(&selection->review.review)!=R2_CI_LEARN_ELIGIBLE ||
         (!d->cumulative_adopt && !r2_ci_knowledge_complete_input(sources,d->considered,d->considered_count))))
        return R2_CI_CONCEPT_RETRY;
    if(d->knowledge.kind==R2_CI_KNOWLEDGE_REAFFIRM &&
        (r2_ci_meta_basis_state(&selection->review.review)==R2_CI_ORIGIN_CURRENT || sources->history_before ||
         sources->comparison_pending || sources->comparison_older))
        return R2_CI_CONCEPT_RETRY;
    R2CIConceptRefreshResult rc=r2_ci_single_file_selection_current(v);
    if(rc!=R2_CI_CONCEPT_REFRESH_PROGRESS) return rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
    for(size_t i=0;i<d->considered_count;i++) {
        if(yield && yield(yield_ctx)) return R2_CI_CONCEPT_RETRY;
        const R2CIRevision *receipt=&d->considered[i];
        size_t pos=0;
        for(;pos<selection->refresh.sources.count;pos++)
            if(r2_evidence_key_equal(&selection->refresh.sources.sources[pos].key,&receipt->key)) break;
        if(pos==selection->refresh.sources.count ||
            !selection->refresh.observations[pos].exact_observation ||
            !r2_ci_revision_matches(receipt,&selection->refresh.observations[pos].receipt) ||
            receipt->observation!=selection->refresh.observations[pos].receipt.observation) return R2_CI_CONCEPT_ERROR;
        R2EvidenceScopedPage p={0};
        rc=r2_ci_single_file_selection_payload(v,pos,read,source,&p);
        if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE) return rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
        const R2EvidenceField *f=r2_ci_reasoning_user(p.page.records);
        int classified=d->polarity && r2_evidence_key_equal(&receipt->key,&d->source.key);
        int valid=r2_ci_reasoning_admissible_user(f) &&
            (!classified || (d->offset<=f->length && d->length<=f->length-d->offset));
        if(valid && d->knowledge.kind==R2_CI_KNOWLEDGE_REAFFIRM)
            for(size_t j=0;j<2;j++) if(d->knowledge.slot[j]==i+1) {
                unsigned role=j?R2_CI_CONCEPT_OBJECT:R2_CI_CONCEPT_SUBJECT;
                valid=(sources->sources[pos].roles&role) &&
                    d->knowledge.offset[j]<=f->length &&
                    d->knowledge.length[j]<=f->length-d->knowledge.offset[j];
            }
        r2_evidence_scoped_release(&p);
        if(!valid) return R2_CI_CONCEPT_ERROR;
    }
    R2CIConceptResult gaps=r2_ci_single_file_reasoning_gaps_current_mode(v,d,read,source,yield,yield_ctx);
    if(gaps!=R2_CI_CONCEPT_OK) return gaps;
    if(yield && yield(yield_ctx)) return R2_CI_CONCEPT_RETRY;
    R2CISingleOwnedPrefix prefix={0};
    if(r2_ci_single_file_begin_prefix(db,&v->expected,&prefix)) return R2_CI_CONCEPT_ERROR;
    R2CISingleSelectionPrefix selected={v,&prefix};
    R2CIConceptResult result=R2_CI_CONCEPT_ERROR;
    R2CIThread saved={0},t={0};
    R2CIConceptReview current={0};
    rc=r2_ci_single_file_selection_current_using_tx(db,v,r2_ci_single_file_owned_prefix_layout,&prefix);
    if(rc!=R2_CI_CONCEPT_REFRESH_PROGRESS) {
        result=rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;goto finish;
    }
    pending=r2_ci_decision_thread_pending_query(db,selection->thread);
    if(pending<0) goto finish;
    if(pending) {result=R2_CI_CONCEPT_RETRY;goto finish;}
    rc=r2_ci_concept_refresh_finish_using_tx(db,&selection->refresh,r2_ci_single_file_selection_prefix_layout,&selected,&current);
    if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE || !r2_ci_concept_same(&current,&selection->review)) {
        result=rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;goto finish;
    }
    R2CICumulativePlan cumulative={0};
    if(r2_ci_cumulative_plan_tx(db,selection,&cumulative)<0) goto finish;
    if((d->cumulative.start && !r2_ci_cumulative_same(&d->cumulative,&cumulative)) ||
        !r2_ci_cumulative_assessments_valid(selection,&cumulative,d->considered,d->considered_count,d->assessments)) {
        result=R2_CI_CONCEPT_RETRY;goto finish;
    }
    if(d->synthesis_note[0] || d->cumulative_adopt) {
        R2CISynthesisPlan synthesis={0};
        int n=r2_ci_synthesis_plan_tx(db,selection,&cumulative,&synthesis);
        if(n<0) goto finish;
        if(n!=1 || !r2_ci_synthesis_same(&d->synthesis,&synthesis)) {
            result=R2_CI_CONCEPT_RETRY;goto finish;
        }
    }
    if(d->cumulative_adopt) {
        R2CICumulativeManifest manifest={0};
        int n=r2_ci_manifest_export_tx(db,selection,&manifest);
        if(n<0) goto finish;
        if(n!=1 || memcmp(manifest.digest,d->manifest_digest,32) || !r2_ci_manifest_eligible(&manifest,&current)) {
            result=R2_CI_CONCEPT_RETRY;goto finish;
        }
    }
    if(d->extended_adopt) {
        R2CIExtendedOffer fresh={0};
        int n=r2_ci_extended_offer_shared_tx(db,&v->expected.lineage,selection->thread,selection->version,
            &current,r2_ci_single_file_selection_prefix_layout,&selected,&fresh);
        if(n<0) goto finish;
        if(n!=1 || memcmp(fresh.seal,d->extended_offer.seal,32) ||
            memcmp(fresh.manifest,d->extended_offer.manifest,32)) {
            result=R2_CI_CONCEPT_RETRY;goto finish;
        }
    }
    if(selection->extended.progress.session.start || d->extended_slot || d->extended_deferred_slot ||
        d->extended_synthesis_note[0] || d->extended_retry || d->extended_adopt) {
        R2CIExtendedAttention extended={0};
        int n=r2_ci_extended_attention_shared_tx(db,selection->thread,selection->version,&current,0,
            r2_ci_single_file_selection_prefix_layout,&selected,&extended);
        if(n<0) goto finish;
        if(n!=1 || !r2_ci_extended_attention_same(&extended,&selection->extended) ||
            ((d->extended.progress.session.start || d->extended_slot || d->extended_deferred_slot ||
              d->extended_synthesis_note[0] || d->extended_retry || d->extended_adopt) &&
             !r2_ci_extended_attention_same(&extended,&d->extended))) {
            result=R2_CI_CONCEPT_RETRY;goto finish;
        }
        if(d->extended_retry) {
            if(!r2_ci_extended_retry_allowed(&extended)) {result=R2_CI_CONCEPT_RETRY;goto finish;}
        }
        if(extended.progress.retry.version && (d->extended_slot || d->extended_deferred_slot)) {
            size_t slot=d->extended_slot?d->extended_slot:d->extended_deferred_slot;
            R2CIExtendedPrior prior={0};
            if(r2_ci_extended_prior_read_tx(db,&extended.progress,&current,&extended.next,
                &d->considered[slot-1],&prior)!=1) goto finish;
            if(!r2_ci_extended_prior_same(&prior,&d->extended_prior)) {result=R2_CI_CONCEPT_RETRY;goto finish;}
        }
        if(d->extended_synthesis_note[0] || d->extended_adopt) {
            R2CIExtendedSynthesisPlan plan={0};
            n=r2_ci_extended_synthesis_plan_tx(db,&extended.progress,selection->version,&plan);
            if(n<0) goto finish;
            if(n!=1 || !r2_ci_extended_synthesis_same(&plan,&d->extended_synthesis)) {
                result=R2_CI_CONCEPT_RETRY;goto finish;
            }
        }
    }
    if(r2_ci_thread_load_tx(db,selection->thread,&t)!=1) goto finish;
    if(t.version!=selection->version || t.state>=R2_CI_THREAD_COMPLETED || t.stage==INT64_MAX) {
        result=R2_CI_CONCEPT_RETRY;goto finish;
    }
    t.stage++;t.state=d->wait?R2_CI_THREAD_WAITING:R2_CI_THREAD_SUSPENDED;
    memcpy(t.note,d->note,strlen(d->note)+1);
    for(size_t j=0;j<d->considered_count;j++) {
        const R2CIRevision *receipt=&d->considered[j];
        size_t i=0;for(;i<t.count;i++) if(r2_evidence_key_equal(&t.deps[i].key,&receipt->key)) break;
        if(i<t.count) t.deps[i]=*receipt;
        else if(t.count<R2_CI_THREAD_DEPS) t.deps[t.count++]=*receipt;
    }
    R2CIReasoningAppendContext append={.decision=d,.sources=sources,.selection=selection,
        .cumulative=&cumulative,.extended_epoch=v->workspace_epoch,.names=R2_CI_STAGE_NAMES_WORKSPACE};
    result=r2_ci_concept_checkpoint_save_shared_tx(&v->expected.lineage,db,&current,&v->checkpoint,
        &t,r2_ci_single_file_owned_prefix_layout,&prefix,r2_ci_reasoning_append_scoped,&append,&saved);
finish:
    if(result!=R2_CI_CONCEPT_OK) {
        (void)r2_ci_single_file_finish_write(db,&v->expected,0);
        return sqlite3_get_autocommit(db)?result:R2_CI_CONCEPT_ERROR;
    }
    if(r2_ci_single_file_finish_write(db,&v->expected,1)) return R2_CI_CONCEPT_ERROR;
    *out=saved;return R2_CI_CONCEPT_OK;
}


static inline R2CIConceptResult r2_ci_single_file_reasoning_save(const R2CISingleSelection *v,
    const R2CIReasoningDecision *d,R2CISourceReader read,void *source,R2CIThread *out)
{return r2_ci_single_file_reasoning_save_mode(v,d,read,source,NULL,NULL,out);}

/* The caller retains the input emitted for this exact inference. An
 * omitted operation cannot be authorized by the parser. Revalidate
 * the supplied native bytes before forwarding the parsed decision to
 * the atomic checkpoint/receipt save. No inference is performed here. */
static inline R2CIConceptResult r2_ci_single_file_reasoning_parse_save_mode(const R2CISingleSelection *v,
    const R2CIReasoningInput *in,struct json_object *response,
    R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,R2CIThread *out)
{
    if(!out) return R2_CI_CONCEPT_ERROR;
    *out=(R2CIThread){0};
    if(!v || !v->db || !in || !in->json || !read || !in->count ||
        in->count>R2_CI_REASON_INPUT_MAX || in->extended_slot>in->count ||
        in->endpoint_slots[0]>in->count || in->endpoint_slots[1]>in->count)
        return R2_CI_CONCEPT_ERROR;
    const R2CIConceptSelection *s=&v->selection;
    R2CIReasoningScope scope=r2_ci_reasoning_scope(&s->refresh.sources);
    if(in->thread!=s->thread || in->version!=s->version ||
        !r2_ci_concept_selection_bases_same(&s->base,&in->base) ||
        !r2_ci_concept_same(&in->review,&s->review) || !r2_ci_reasoning_scope_same(&in->scope,&scope))
        return R2_CI_CONCEPT_RETRY;
    for(size_t i=0;i<in->count;i++) {
        const R2CIReasoningSource *a=&in->items[i];
        if(!a->text || !a->length || a->length>R2_CI_REASON_SOURCE_BYTES ||
            a->position>=s->refresh.sources.count ||
            !s->refresh.observations[a->position].exact_observation ||
            !r2_ci_revision_matches(&a->receipt,&s->refresh.observations[a->position].receipt) ||
            a->receipt.observation!=s->refresh.observations[a->position].receipt.observation)
            return R2_CI_CONCEPT_ERROR;
    }
    R2CIReasoningDecision decision={0};
    if(r2_ci_reasoning_parse(in,response,&decision)) return R2_CI_CONCEPT_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_CONCEPT_RETRY;
    R2CIConceptRefreshResult status=r2_ci_single_file_selection_current(v);
    if(status!=R2_CI_CONCEPT_REFRESH_PROGRESS)
        return status==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
    for(size_t i=0;i<in->count;i++) {
        if(yield && yield(yield_ctx)) return R2_CI_CONCEPT_RETRY;
        const R2CIReasoningSource *a=&in->items[i];
        R2EvidenceScopedPage page={0};
        status=r2_ci_single_file_selection_payload(v,a->position,read,source,&page);
        const R2EvidenceField *field=status==R2_CI_CONCEPT_REFRESH_COMPLETE?
            r2_ci_reasoning_user(page.page.records):NULL;
        int same=field && field->length==a->length && !memcmp(field->bytes,a->text,a->length);
        r2_evidence_scoped_release(&page);
        if(!same) return status==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
    }
    sqlite3 *db=v->db;
    if(!sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK)
        return R2_CI_CONCEPT_ERROR;
    R2CIThread t={0};R2CIReasoningInput fresh={0};
    int ok=!r2_ci_single_file_reasoning_plan_tx(v,&t,&fresh);
    int same=ok && r2_ci_single_file_reasoning_plans_same(in,&fresh);
    if(same && in->extended_slot && in->extended.progress.retry.version) {
        R2CIExtendedPrior prior={0};
        ok=r2_ci_extended_prior_read_tx(db,&fresh.extended.progress,&fresh.review,&fresh.extended.next,
            &in->items[in->extended_slot-1].receipt,&prior)==1;
        same=ok && r2_ci_extended_prior_same(&prior,&in->extended_prior);
    }
    if(same && in->cumulative_adopt_allowed) {
        R2CICumulativeManifest manifest={0};
        int n=r2_ci_manifest_export_tx(db,s,&manifest);
        ok=n>=0;same=n==1 && !memcmp(manifest.digest,in->manifest_digest,32) &&
            r2_ci_manifest_eligible(&manifest,&fresh.review);
    }
    if(same && in->extended_adopt_allowed) {
        R2CIExtendedOffer offer={0};
        int n=r2_ci_extended_offer_shared_tx(db,&v->expected.lineage,s->thread,s->version,&fresh.review,
            r2_ci_single_file_selection_layout,v,&offer);
        ok=n>=0;same=n==1 && !memcmp(offer.manifest,in->extended_offer.manifest,32) &&
            !memcmp(offer.seal,in->extended_offer.seal,32);
    }
    if(r2_ci_finish(db,ok)) return R2_CI_CONCEPT_ERROR;
    if(!same) return R2_CI_CONCEPT_RETRY;
    if(yield && yield(yield_ctx)) return R2_CI_CONCEPT_RETRY;
    return r2_ci_single_file_reasoning_save_mode(v,&decision,read,source,yield,yield_ctx,out);
}
static inline R2CIConceptResult r2_ci_single_file_reasoning_parse_save(const R2CISingleSelection *v,
    const R2CIReasoningInput *in,struct json_object *response,
    R2CISourceReader read,void *source,R2CIThread *out)
{return r2_ci_single_file_reasoning_parse_save_mode(v,in,response,read,source,NULL,NULL,out);}

/* The immutable knowledge operation, including a cumulative manifest,
 * is the binding during native observation. The physical role alone
 * cannot authorize a source refresh on behalf of a replaced receipt. */
typedef struct {
    const R2CISingleFileExpected *expected;
    const R2CIKnowledgeOperation *operation;
} R2CISingleKnowledgeBinding;

static inline int r2_ci_single_file_knowledge_pending_tx(sqlite3 *db,
    const R2CISingleFileExpected *expected,const R2CIKnowledgeOperation *o)
{
    if(!o || !r2_ci_knowledge_operation_valid(o) || !r2_ci_single_file_current_tx(db,expected) ||
        memcmp(o->workspace.bytes,expected->lineage.workspace.bytes,16) ||
        memcmp(o->review.target.bytes,expected->lineage.target.bytes,16) ||
        memcmp(o->review.journal.bytes,expected->lineage.journal.bytes,16)) return -1;
    R2CIKnowledgeOperation current={0};
    int n=r2_ci_knowledge_read_named_tx(db,R2_CI_MANIFEST_NAMES_WORKSPACE,
        &expected->lineage.workspace,o->receipt-1,o->receipt,R2_CI_KINTENT_PENDING,&current);
    return n==1 && !r2_ci_knowledge_operation_same(o,&current)?-1:n;
}

static inline int r2_ci_single_file_knowledge_binding(sqlite3 *db,const void *context)
{
    const R2CISingleKnowledgeBinding *b=context;
    return b && r2_ci_single_file_knowledge_pending_tx(db,b->expected,b->operation)==1;
}

static inline int r2_ci_single_file_knowledge_read(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t after,int64_t through,R2CIKnowledgeOperation *out)
{
    if(!out) return -1;
    *out=(R2CIKnowledgeOperation){0};
    if(!db || !expected || after<0 || through<after || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIKnowledgeOperation o={0};
    int n=r2_ci_single_file_current_tx(db,expected)?r2_ci_knowledge_read_named_tx(db,
        R2_CI_MANIFEST_NAMES_WORKSPACE,&expected->lineage.workspace,after,through,R2_CI_KINTENT_PENDING,&o):-1;
    if(n==1 && (memcmp(o.review.target.bytes,expected->lineage.target.bytes,16) ||
        memcmp(o.review.journal.bytes,expected->lineage.journal.bytes,16))) n=-1;
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n==1) *out=o;
    return n;
}

static inline int r2_ci_single_file_knowledge_ack(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIKnowledgeOperation *o,R2CIKnowledgeIntentState state)
{
    if(!o || r2_ci_single_file_begin_write(db,expected)) return -1;
    R2CIKnowledgeResult result={0};
    int n=r2_ci_single_file_knowledge_pending_tx(db,expected,o)==1?
        r2_ci_knowledge_result_read_using_tx(db,o,r2_ci_single_file_index_layout,expected,&result):-1;
    int ok=n>=0 && (state==R2_CI_KINTENT_APPLIED?n==1:n==0) &&
        !r2_ci_knowledge_ack_named_tx(db,R2_CI_MANIFEST_NAMES_WORKSPACE,o,state);
    R2CIKnowledgeResult confirmed={0};
    if(ok) ok=r2_ci_knowledge_result_read_using_tx(db,o,r2_ci_single_file_index_layout,expected,&confirmed)==n &&
        (!n || (confirmed.id==result.id && confirmed.basis==result.basis));
    return r2_ci_single_file_finish_write(db,expected,ok);
}

/* One cumulative dependency per cooperative call. Retain the cursor
 * only for the exact immutable operation. A committed destination is
 * replayable without native I/O; it is never a fresh adoption decision. */
static inline int r2_ci_single_file_knowledge_step(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t after,int64_t through,R2CISourceReader read,void *source,
    R2CIKnowledgeSweep *sweep,int64_t *receipt,R2CIKnowledgeIntentState *state)
{
    if(!receipt || !state) return -1;
    *receipt=0;*state=R2_CI_KINTENT_PENDING;
    if(!read || !sweep) return -1;
    R2CIKnowledgeSweep cursor=*sweep;
    *sweep=(R2CIKnowledgeSweep){0};
    R2CIKnowledgeOperation o={0};
    int n=r2_ci_single_file_knowledge_read(db,expected,after,through,&o);
    if(n!=1) return n;
    if(sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIKnowledgeResult result={0};
    n=r2_ci_single_file_knowledge_pending_tx(db,expected,&o)==1?
        r2_ci_knowledge_result_read_using_tx(db,&o,r2_ci_single_file_index_layout,expected,&result):-1;
    if(r2_ci_finish(db,n>=0)) return -1;
    R2CIKnowledgeIntentState next=n?R2_CI_KINTENT_APPLIED:R2_CI_KINTENT_PENDING;
    if(!n) {
        R2CISingleKnowledgeBinding binding={expected,&o};
        int ready=1;
        if(o.expanded.receipt) {
            const R2CICumulativeManifest *m=&o.expanded.manifest;
            if(cursor.receipt!=o.receipt || memcmp(cursor.digest,o.expanded.digest,32) || cursor.next>=m->count) {
                cursor=(R2CIKnowledgeSweep){.receipt=o.receipt};
                memcpy(cursor.digest,o.expanded.digest,32);
            }
            n=r2_ci_knowledge_manifest_source_observe_using(db,&m->sources[cursor.next].source,
                read,source,r2_ci_single_file_knowledge_binding,&binding,NULL);
            if(n<0) return -1;
            if(n!=1) {
                if(!n) next=R2_CI_KINTENT_OBSOLETE;
                ready=0;
            } else if(++cursor.next<m->count) {
                *sweep=cursor;*receipt=o.receipt;return 1;
            }
        } else {
            for(size_t i=0;i<o.count;i++) {
                n=r2_ci_knowledge_source_current_using(db,&o,i,read,source,
                    r2_ci_single_file_knowledge_binding,&binding);
                if(n<0) return -1;
                if(!n) {next=R2_CI_KINTENT_OBSOLETE;ready=0;break;}
                if(n!=1) ready=0;
            }
        }
        if(ready) {
            if(r2_ci_single_file_begin_write(db,expected)) return -1;
            n=r2_ci_single_file_knowledge_pending_tx(db,expected,&o)==1?
                r2_ci_knowledge_result_commit_using_tx(db,&o,r2_ci_single_file_index_layout,expected,&result):-1;
            if(n==0 && r2_ci_single_file_knowledge_pending_tx(db,expected,&o)!=1) n=-1;
            if(n==0) {
                if(r2_ci_single_file_finish_write(db,expected,1)) return -1;
                next=R2_CI_KINTENT_APPLIED;
            } else {
                if(sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK || n<0) return -1;
                next=R2_CI_KINTENT_OBSOLETE;
            }
        }
    }
    if(next!=R2_CI_KINTENT_PENDING && r2_ci_single_file_knowledge_ack(db,expected,&o,next)) return -1;
    *receipt=o.receipt;*state=next;return 1;
}
#endif
