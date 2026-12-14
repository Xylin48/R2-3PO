#ifndef R2_CI_REASONING_PENDING_H
#define R2_CI_REASONING_PENDING_H
#include "r2_ci_reasoning_receipt.h"

/* Recover the exact selected comparison receipt for delayed delivery,
 * including an older cue not present in the canonical recent window.
 * Legacy checkpoints have no such scoped receipt. */
static inline int r2_ci_reasoning_pending_comparison(sqlite3 *work,R2CIReasoningReceipt *r)
{
    int64_t exists=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_concept_comparison_receipt';",&exists)) return -1;
    if(!exists) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT a.cue,a.generation,a.native_id,a.candidate,a.receipt,a.slot,a.reason "
        "FROM main.ci_concept_comparison_receipt a WHERE a.thread=?1 AND a.version=?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,r->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,r->version);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        R2CIComparisonCue v={.id=sqlite3_column_int64(st,0)};
        const void *g=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
        v.key.owner=R2_EVIDENCE_LIFE_LOG;v.key.id=sqlite3_column_int64(st,2);
        int64_t reason=sqlite3_column_int64(st,6),slot=sqlite3_column_int64(st,5);
        int ok=g && sqlite3_column_type(st,0)==SQLITE_INTEGER && v.id>0 &&
            sqlite3_column_type(st,2)==SQLITE_INTEGER && sqlite3_column_type(st,3)==SQLITE_INTEGER &&
            sqlite3_column_int64(st,3)==r->review.candidate && sqlite3_column_type(st,4)==SQLITE_INTEGER &&
            sqlite3_column_int64(st,4)==r->id && sqlite3_column_type(st,6)==SQLITE_INTEGER &&
            reason>=0 && reason<=2;
        if(ok) {
            memcpy(v.key.generation.bytes,g,16);ok=r2_evidence_key_valid(&v.key);
        }
        size_t matched=0;
        for(size_t i=0;ok && i<r->decision.considered_count;i++)
            if(r2_evidence_key_equal(&v.key,&r->decision.considered[i].key)) matched=i+1;
        if(ok) ok=reason==0?(sqlite3_column_type(st,5)==SQLITE_INTEGER && slot>0 && (uint64_t)slot==matched):
            (sqlite3_column_type(st,5)==SQLITE_NULL && !matched);
        if(ok) {
            r->comparison=v;
            r->decision.scope.comparison_cue=v.id;
            r->decision.comparison_gap=(R2CIAttentionGap)reason;
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* Pending receipts are immutable except for their acknowledgment status.
 * This is a cache-to-index delivery boundary, not a second learning
 * process. Every replay uses the originally selected evidence revision. */
static inline int r2_ci_reasoning_receipt_read_tx(sqlite3 *work,int64_t after,int64_t through,
    R2CIReasoningState state,R2CIReasoningReceipt *out)
{
    if(!out) return -1;
    *out=(R2CIReasoningReceipt){0};
    if(!work || after<0 || through<after || sqlite3_get_autocommit(work) ||
        state<R2_CI_REASON_PENDING || state>R2_CI_REASON_CAPACITY) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT r.id,r.thread,r.version,r.wait,r.note,r.polarity,r.generation,r.native_id,r.observation,r.revision,r.digest,r.quote_offset,r.quote_length,c.candidate,c.target,c.journal,c.digest,EXISTS(SELECT 1 FROM main.ci_concept_reasoning_source s WHERE s.receipt=r.id AND s.generation=r.generation AND s.native_id=r.native_id AND s.observation=r.observation AND s.revision=r.revision AND s.digest=r.digest),r.status "
        "FROM main.ci_concept_reasoning r LEFT JOIN main.ci_concept_checkpoint c USING(thread,version) "
        "WHERE r.status=?3 AND r.id>?1 AND r.id<=?2 ORDER BY r.id LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,state);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIReasoningReceipt v={.state=state};
    if(found) {
        int ok=1;const int ints[]={0,1,2,3,5,7,8,9,11,12,13};
        for(size_t i=0;i<sizeof(ints)/sizeof(ints[0]);i++)
            if(sqlite3_column_type(st,ints[i])!=SQLITE_INTEGER) ok=0;
        v.id=sqlite3_column_int64(st,0);v.thread=sqlite3_column_int64(st,1);v.version=sqlite3_column_int64(st,2);
        R2CIReasoningDecision *d=&v.decision;
        int64_t wait=sqlite3_column_int64(st,3),polarity=sqlite3_column_int64(st,5);
        if((wait!=0 && wait!=1) || (polarity!=-1 && polarity!=1)) ok=0;
        d->wait=(int)wait;d->polarity=(int)polarity;
        const void *note=sqlite3_column_type(st,4)==SQLITE_TEXT?sqlite3_column_text(st,4):NULL;
        int bytes=sqlite3_column_bytes(st,4);
        const int cols[]={6,10,14,15,16};
        const int lens[]={16,32,16,16,32};
        void *dest[]={d->source.key.generation.bytes,d->source.digest,v.review.target.bytes,v.review.journal.bytes,v.review.digest};
        for(size_t i=0;i<5;i++) {
            const void *p=sqlite3_column_type(st,cols[i])==SQLITE_BLOB && sqlite3_column_bytes(st,cols[i])==lens[i]?sqlite3_column_blob(st,cols[i]):NULL;
            if(!p) ok=0;else memcpy(dest[i],p,(size_t)lens[i]);
        }
        if(!note || bytes<=0 || bytes>R2_CI_THREAD_NOTE || memchr(note,0,(size_t)bytes)) ok=0;
        else memcpy(d->note,note,(size_t)bytes);
        d->source.key.owner=R2_EVIDENCE_LIFE_LOG;d->source.key.id=sqlite3_column_int64(st,7);
        d->source.observation=sqlite3_column_int64(st,8);d->source.revision=sqlite3_column_int64(st,9);
        d->source.status=R2_CI_RESOLVED;d->source.known=R2_CI_REV_PRESENT;
        int64_t offset=sqlite3_column_int64(st,11),length=sqlite3_column_int64(st,12);
        if(offset<0 || length<=0 || (uint64_t)offset>SIZE_MAX || (uint64_t)length>SIZE_MAX) ok=0;
        else {d->offset=(size_t)offset;d->length=(size_t)length;}
        v.review.candidate=sqlite3_column_int64(st,13);
        if(v.id<=after || v.id>through || v.thread<=0 || v.version<=0 || v.review.candidate<=0 || !d->polarity ||
            !r2_evidence_generation_valid(&v.review.target) || !r2_evidence_generation_valid(&v.review.journal) ||
            !r2_ci_reasoning_intent_valid(d) || sqlite3_column_type(st,17)!=SQLITE_INTEGER || sqlite3_column_int(st,17)!=1 ||
            sqlite3_column_type(st,18)!=SQLITE_INTEGER || sqlite3_column_int64(st,18)!=state) ok=0;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    st=NULL;
    rc=sqlite3_prepare_v2(work,"SELECT slot,generation,native_id,observation,revision,digest FROM main.ci_concept_reasoning_source WHERE receipt=?1 ORDER BY slot LIMIT 4;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v.id);
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        R2CIReasoningDecision *d=&v.decision;
        const void *g=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
        const void *digest=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==32?sqlite3_column_blob(st,5):NULL;
        if(d->considered_count>=R2_CI_REASON_INPUT_MAX || !g || !digest ||
            sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_int64(st,0)!=(int64_t)d->considered_count+1 ||
            sqlite3_column_type(st,2)!=SQLITE_INTEGER || sqlite3_column_type(st,3)!=SQLITE_INTEGER ||
            sqlite3_column_type(st,4)!=SQLITE_INTEGER) {rc=SQLITE_ERROR;break;}
        R2CIRevision *p=&d->considered[d->considered_count++];
        p->key.owner=R2_EVIDENCE_LIFE_LOG;p->key.id=sqlite3_column_int64(st,2);
        p->observation=sqlite3_column_int64(st,3);p->revision=sqlite3_column_int64(st,4);
        p->status=R2_CI_RESOLVED;p->known=R2_CI_REV_PRESENT;
        memcpy(p->key.generation.bytes,g,16);memcpy(p->digest,digest,32);
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || !r2_ci_reasoning_decision_valid(&v.decision) ||
        r2_ci_reasoning_pending_comparison(work,&v) || !r2_ci_reasoning_decision_valid(&v.decision)) return -1;
    *out=v;return 1;
}

/* All parts of one receipt must come from one workspace snapshot. */
static inline int r2_ci_reasoning_pending_read_range(sqlite3 *work,int64_t after,int64_t through,R2CIReasoningReceipt *out)
{
    if(!out) return -1;
    *out=(R2CIReasoningReceipt){0};
    if(after<0 || through<after || !r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIReasoningReceipt v={0};
    int rc=r2_ci_reasoning_receipt_read_tx(work,after,through,R2_CI_REASON_PENDING,&v);
    if(r2_ci_finish(work,rc>=0)) return -1;
    if(rc==1) *out=v;
    return rc;
}

static inline int r2_ci_reasoning_pending_read(sqlite3 *work,int64_t after,R2CIReasoningReceipt *out)
{
    return r2_ci_reasoning_pending_read_range(work,after,INT64_MAX,out);
}

/* Find the exact append operation even after its source or other
 * classifications have changed. This recognizes a prior committed
 * delivery after interruption; it does not treat old evidence as current. */
static inline int r2_ci_reasoning_classified_tx(sqlite3 *index,const R2CIReasoningReceipt *r)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,"SELECT 1 FROM main.ci_candidate_evidence e JOIN main.ci_ref a ON a.id=e.evidence "
        "WHERE e.candidate=?1 AND a.generation=?2 AND a.owner=2 AND a.native_id=?3 AND e.root=e.evidence "
        "AND e.ev_rev=?4 AND e.root_rev=?4 AND e.ev_digest=?5 AND e.root_digest=?5 AND e.polarity=?6 AND e.basis=1;",-1,&st,NULL);
    const R2CIRevision *v=&r->decision.source;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,r->review.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,v->key.generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,v->key.id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,v->revision);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,v->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,6,r->decision.polarity);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}
/* Compare only the fields that the durable classification receipt owns.
 * A new observation of identical bytes is not the original receipt. */
static inline int r2_ci_reasoning_receipt_same(const R2CIReasoningReceipt *a,const R2CIReasoningReceipt *b)
{
    if(!a || !b || a->id!=b->id || a->thread!=b->thread || a->version!=b->version ||
        a->review.candidate!=b->review.candidate ||
        memcmp(a->review.target.bytes,b->review.target.bytes,16) ||
        memcmp(a->review.journal.bytes,b->review.journal.bytes,16) ||
        memcmp(a->review.digest,b->review.digest,32) ||
        a->comparison.id!=b->comparison.id ||
        (a->comparison.id && !r2_evidence_key_equal(&a->comparison.key,&b->comparison.key))) return 0;
    const R2CIReasoningDecision *x=&a->decision,*y=&b->decision;
    if(x->wait!=y->wait || strcmp(x->note,y->note) || x->polarity!=y->polarity ||
        x->offset!=y->offset || x->length!=y->length ||
        x->comparison_gap!=y->comparison_gap ||
        !r2_ci_revision_matches(&x->source,&y->source) || x->source.observation!=y->source.observation ||
        x->considered_count!=y->considered_count || x->considered_count>R2_CI_REASON_INPUT_MAX) return 0;
    for(size_t i=0;i<x->considered_count;i++)
        if(!r2_ci_revision_matches(&x->considered[i],&y->considered[i]) ||
            x->considered[i].observation!=y->considered[i].observation) return 0;
    return 1;
}
static inline int r2_ci_reasoning_ack_tx(sqlite3 *work,const R2CIReasoningReceipt *r,R2CIReasoningState state)
{
    if(!r || r->id<=0 || r->state!=R2_CI_REASON_PENDING || state<R2_CI_REASON_APPLIED || state>R2_CI_REASON_CAPACITY ||
        !work || sqlite3_get_autocommit(work) || sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE ||
        !r2_ci_reasoning_decision_valid(&r->decision)) return -1;
    R2CIReasoningReceipt exact={0};
    if(r2_ci_reasoning_receipt_read_tx(work,r->id-1,r->id,R2_CI_REASON_PENDING,&exact)!=1 ||
        !r2_ci_reasoning_receipt_same(r,&exact)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"UPDATE main.ci_concept_reasoning SET status=?1 WHERE id=?2 AND thread=?3 AND version=?4 AND status=1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,state);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,r->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,r->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,r->version);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1;
    if(ok) ok=r2_ci_reasoning_receipt_read_tx(work,r->id-1,r->id,state,&exact)==1 &&
        r2_ci_reasoning_receipt_same(r,&exact);
    return ok?0:-1;
}

static inline int r2_ci_reasoning_ack(sqlite3 *work,const R2CIReasoningReceipt *r,R2CIReasoningState state)
{
    if(!r || r->id<=0 || r->state!=R2_CI_REASON_PENDING || state<R2_CI_REASON_APPLIED ||
        state>R2_CI_REASON_CAPACITY || !r2_ci_workspace_db_ready(work) ||
        !sqlite3_get_autocommit(work) || !r2_ci_reasoning_decision_valid(&r->decision) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    return r2_ci_finish(work,!r2_ci_reasoning_ack_tx(work,r,state));
}

/* Both tokens belong to the destination snapshot that receives the
 * classification, not just the coordinator's earlier discovery. */
static inline int r2_ci_reasoning_index_bound_tx(sqlite3 *index,const R2CICoordinator *binding)
{
    R2EvidenceGeneration target={0},journal={0};
    return index && binding && !sqlite3_get_autocommit(index) &&
        !r2_ci_consolidation_token(index,&target) && !r2_ci_delivery_token(index,&journal) &&
        !memcmp(target.bytes,binding->target.bytes,16) && !memcmp(journal.bytes,binding->journal.bytes,16);
}

/* 1 current observed basis, 0 known changed, 2 currently unavailable,
 * -1 invalid snapshot. A later refresh of identical bytes is fine, but
 * an older observation cannot stand in for the actual fresh receipt.
 * No owner callback runs inside this transaction. */
static inline int r2_ci_reasoning_basis_current_tx(sqlite3 *index,const R2CIRevision *fresh,size_t count)
{
    if(!index || sqlite3_get_autocommit(index) || !fresh || !count || count>R2_CI_REASON_INPUT_MAX) return -1;
    for(size_t i=0;i<count;i++)
        if(!r2_evidence_key_valid(&fresh[i].key) || fresh[i].key.owner!=R2_EVIDENCE_LIFE_LOG ||
            fresh[i].status!=R2_CI_RESOLVED || fresh[i].known!=R2_CI_REV_PRESENT ||
            fresh[i].revision<=0 || fresh[i].observation<fresh[i].revision) return -1;
    R2CIRegistryOwner owner={0};
    int n=r2_ci_registry_read_tx(index,R2_EVIDENCE_LIFE_LOG,&owner);
    if(n<0) return -1;
    if(!n || owner.status!=R2_CI_RESOLVED) return 2;
    int unavailable=0;
    for(size_t i=0;i<count;i++) {
        if(memcmp(owner.last_generation.bytes,fresh[i].key.generation.bytes,16)) return 0;
        R2CIRevision current={0};
        n=r2_ci_revision_read_tx(index,&fresh[i].key,&current);
        if(n!=1 || current.observation<fresh[i].observation) return -1;
        if(current.status==R2_CI_MISSING || current.status==R2_CI_GENERATION_CHANGED) return 0;
        if(current.status!=R2_CI_RESOLVED) {unavailable=1;continue;}
        if(!r2_ci_revision_matches(&fresh[i],&current)) return 0;
    }
    return unavailable?2:1;
}

/* Publish only the originally retained classification. The caller supplies
 * refreshed observations in receipt order before entering this transaction.
 * An exact prior append is replayable without reopening the native owners.
 * A projected missing reference stays pending so it can arrive later. */
static inline int r2_ci_reasoning_apply_observed_tx(sqlite3 *index,const R2CIReasoningReceipt *r,
    const R2CIRevision *observed,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{
    if(!index || sqlite3_txn_state(index,"main")!=SQLITE_TXN_WRITE || !r ||
       r->state!=R2_CI_REASON_PENDING || r->review.candidate<=0 || !r->decision.polarity ||
       !r2_ci_reasoning_decision_valid(&r->decision) || (layout && !layout(index,expected))) return -1;
    R2CIIndexTokens tokens={0};
    if(r2_ci_index_tokens_tx(index,layout,expected,projected,&tokens) ||
       memcmp(tokens.target.bytes,r->review.target.bytes,16) ||
       memcmp(tokens.journal.bytes,r->review.journal.bytes,16)) return -1;
    int exists=r2_ci_reasoning_classified_tx(index,r);
    if(exists) return exists<0?-1:R2_CI_REASON_APPLIED;
    if(!observed) return R2_CI_REASON_PENDING;
    const R2CIRevision *classification=NULL;
    for(size_t i=0;i<r->decision.considered_count;i++) {
        const R2CIRevision *prior=&r->decision.considered[i];
        if(!r2_ci_revision_matches(prior,&observed[i])) return R2_CI_REASON_OBSOLETE;
        if(observed[i].observation<prior->observation) return R2_CI_REASON_PENDING;
        if(r2_evidence_key_equal(&prior->key,&r->decision.source.key)) classification=&observed[i];
    }
    if(!classification) return -1;
    int basis=r2_ci_reasoning_basis_current_tx(index,observed,r->decision.considered_count);
    if(basis!=1) return basis<0?-1:basis==0?R2_CI_REASON_OBSOLETE:R2_CI_REASON_PENDING;
    R2CIConceptReview current={0};
    int found=r2_ci_concept_review_owned_tx(index,r->review.candidate,&current,layout,expected,projected);
    if(found<0) return -1;
    if(!found) return R2_CI_REASON_OBSOLETE;
    if(r->comparison.id) {
        R2CIComparisonCue cue={0};
        int rc=r2_ci_candidate_cue_next_tx(index,r->review.candidate,r->comparison.id-1,r->comparison.id,&cue);
        if(rc<0) return -1;
        if(rc!=1 || cue.id!=r->comparison.id ||
           !r2_evidence_key_equal(&cue.key,&r->comparison.key)) return R2_CI_REASON_OBSOLETE;
    }
    if(!r2_ci_concept_same(&r->review,&current)) return R2_CI_REASON_OBSOLETE;
    R2CILineage lineage={.evidence=*classification,.root=*classification,.basis=R2_CI_LINEAGE_DIRECT};
    int rc=r2_ci_candidate_add_lineage_using_tx(index,projected?layout:NULL,expected,
        r->review.candidate,&lineage,r->decision.polarity);
    if(rc<0) return -1;
    if(rc==1) return projected?R2_CI_REASON_PENDING:R2_CI_REASON_CAPACITY;
    return r2_ci_reasoning_classified_tx(index,r)==1 &&
        r2_ci_reasoning_basis_current_tx(index,observed,r->decision.considered_count)==1 &&
        (!layout || layout(index,expected))?R2_CI_REASON_APPLIED:-1;
}

/* Workspace acknowledgement follows an independently committed append.
 * The caller holds a fenced knowledge read through the workspace commit. */
static inline int r2_ci_reasoning_ack_projected_tx(sqlite3 *work,sqlite3 *knowledge,
    const R2CIReasoningReceipt *r,const R2EvidenceGeneration *workspace,
    R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{
    if(!work || !knowledge || work==knowledge || !projected || !r || r->id<=0 ||
       r->state!=R2_CI_REASON_PENDING || !r2_evidence_generation_valid(workspace) ||
       sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE || !r2_ci_workspace_db_ready(work)) return -1;
    R2CIWorkspace w={0};R2CIDelivery d={0};R2CIIndexTokens tokens={0};
    if(r2_ci_workspace_load_tx(work,&w) || r2_ci_delivery_cursor_tx(work,&d) ||
       r2_ci_index_tokens_tx(knowledge,layout,expected,projected,&tokens) ||
       memcmp(w.store.bytes,workspace->bytes,16) ||
       memcmp(d.target.bytes,tokens.target.bytes,16) || memcmp(d.journal.bytes,tokens.journal.bytes,16) ||
       memcmp(r->review.target.bytes,tokens.target.bytes,16) || memcmp(r->review.journal.bytes,tokens.journal.bytes,16)) return -1;
    int exists=r2_ci_reasoning_classified_tx(knowledge,r);
    if(exists!=1) return exists;
    R2CIReasoningReceipt applied={0};
    int saved=r2_ci_reasoning_receipt_read_tx(work,r->id-1,r->id,R2_CI_REASON_APPLIED,&applied);
    if(saved<0 || (saved && !r2_ci_reasoning_receipt_same(r,&applied))) return -1;
    if(!saved && r2_ci_reasoning_ack_tx(work,r,R2_CI_REASON_APPLIED)) return -1;
    return layout(knowledge,expected)?1:-1;
}

/* 1 examined one receipt (including an unavailable one), 0 no pending
 * ID above the cursor, -1 DB failure. Advance the caller's disposable
 * cursor after examination so one temporarily unavailable source does
 * not starve others. On restart, read from zero; durable state decides.
 * Only exact source/classification matches can be acknowledged. */
static inline int r2_ci_reasoning_pending_step_range(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t after,int64_t through,
    R2CISourceReader read,void *source,R2CIReasoningReceipt *out)
{
    if(!out) return -1;
    *out=(R2CIReasoningReceipt){0};
    R2CICoordinator actual={0};
    if(!binding || !read || r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(binding,&actual)) return -1;
    R2CIReasoningReceipt r={0};int found=r2_ci_reasoning_pending_read_range(work,after,through,&r);
    if(found!=1) return found;
    if(memcmp(r.review.target.bytes,binding->target.bytes,16) ||
        memcmp(r.review.journal.bytes,binding->journal.bytes,16)) return -1;
    R2CIReasoningState result=R2_CI_REASON_PENDING;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int exists=r2_ci_reasoning_index_bound_tx(index,binding)?r2_ci_reasoning_classified_tx(index,&r):-1;
    if(r2_ci_finish(index,exists>=0)) return -1;
    if(exists) result=R2_CI_REASON_APPLIED;
    else {
        R2CIRevision now={0},observed[R2_CI_REASON_INPUT_MAX]={0};int ready=1;
        /* The quoted record alone is not the reasoning basis. Recheck all
           supplied utterances (at most three), including unclassified ones. */
        for(size_t i=0;i<r.decision.considered_count;i++) {
            const R2CIRevision *expected=&r.decision.considered[i];
            R2CIRevision current={0};
            R2CITurnResult fresh=r2_ci_turn_refresh_bound(index,&binding->target,&expected->key,read,source,&current);
            if(fresh==R2_CI_TURN_ERROR) return -1;
            if(fresh==R2_CI_TURN_STALE || fresh==R2_CI_TURN_INCOMPLETE ||
                (fresh==R2_CI_TURN_OK && !r2_ci_revision_matches(expected,&current))) {
                result=R2_CI_REASON_OBSOLETE;ready=0;break;
            }
            if(fresh!=R2_CI_TURN_OK) ready=0;
            else {
                observed[i]=current;
                if(r2_evidence_key_equal(&expected->key,&r.decision.source.key)) now=current;
            }
        }
        if(ready && r2_ci_revision_matches(&r.decision.source,&now)) {
            /* Verify the reviewed basis and insert the pinned classification
               in one index transaction, with no native owner locks held. */
            if(sqlite3_exec(index,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
            int applied=r2_ci_reasoning_index_bound_tx(index,binding)?
                r2_ci_reasoning_apply_observed_tx(index,&r,observed,NULL,NULL,NULL):-1;
            int ok=applied>=0 && r2_ci_reasoning_index_bound_tx(index,binding);
            if(ok) result=(R2CIReasoningState)applied;
            /* A capacity refusal may have touched reference rows; roll back
               that attempt. The workspace receipt still records the outcome. */
            if(ok && result==R2_CI_REASON_CAPACITY) {
                if(sqlite3_exec(index,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
            } else if(r2_ci_finish(index,ok)) return -1;
        }
    }
    if(result!=R2_CI_REASON_PENDING &&
        (r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(binding,&actual) ||
         r2_ci_reasoning_ack(work,&r,result))) return -1;
    r.state=result;*out=r;return 1;
}

static inline int r2_ci_reasoning_pending_step(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t after,
    R2CISourceReader read,void *source,R2CIReasoningReceipt *out)
{
    return r2_ci_reasoning_pending_step_range(binding,work,queue,index,after,INT64_MAX,read,source,out);
}
#endif
