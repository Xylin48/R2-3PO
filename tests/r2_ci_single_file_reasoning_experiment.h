#ifndef R2_CI_SINGLE_FILE_REASONING_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_REASONING_EXPERIMENT_H
#include "r2_ci_single_file_manifest_experiment.h"
#include "r2_ci_reasoning_pending.h"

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
            R2CITurnResult fresh=r2_ci_turn_refresh_using(db,NULL,&prior->key,read,source,
                r2_ci_single_file_reasoning_binding,&binding,&current);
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
            exists=r2_ci_single_file_reasoning_pending_tx(db,expected,&r)==1?
                r2_ci_reasoning_classified_tx(db,&r):-1;
            int ok=exists>=0;
            if(ok && exists) result=R2_CI_REASON_APPLIED;
            else if(ok) {
                int basis=r2_ci_reasoning_basis_current_tx(db,observed,r.decision.considered_count);
                if(basis<0) ok=0;
                else if(basis==0) result=R2_CI_REASON_OBSOLETE;
                else if(basis==1) {
                    R2CIConceptReview current={0};
                    found=r2_ci_concept_review_using_tx(db,r.review.candidate,&current,
                        r2_ci_single_file_index_layout,expected);
                    ok=found>=0;
                    int comparison_current=1;
                    if(ok && found && r.comparison.id) {
                        R2CIComparisonCue cue={0};
                        int n=r2_ci_candidate_cue_next_tx(db,r.review.candidate,r.comparison.id-1,r.comparison.id,&cue);
                        ok=n>=0;
                        comparison_current=n==1 && cue.id==r.comparison.id &&
                            r2_evidence_key_equal(&cue.key,&r.comparison.key);
                    }
                    if(ok && (!found || !comparison_current || !r2_ci_concept_same(&r.review,&current)))
                        result=R2_CI_REASON_OBSOLETE;
                    else if(ok) {
                        R2CILineage v={.evidence=now,.root=now,.basis=R2_CI_LINEAGE_DIRECT};
                        int n=r2_ci_candidate_add_lineage_tx(db,r.review.candidate,&v,r.decision.polarity);
                        if(n<0) ok=0;
                        else if(n==1) result=R2_CI_REASON_CAPACITY;
                        else {
                            ok=r2_ci_reasoning_classified_tx(db,&r)==1 &&
                                r2_ci_reasoning_basis_current_tx(db,observed,r.decision.considered_count)==1;
                            if(ok) result=R2_CI_REASON_APPLIED;
                        }
                    }
                }
            }
            if(ok) ok=r2_ci_single_file_reasoning_pending_tx(db,expected,&r)==1;
            if(ok && result==R2_CI_REASON_CAPACITY) {
                if(sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
            } else if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;
        }
    }
    if(result!=R2_CI_REASON_PENDING && r2_ci_single_file_reasoning_ack(db,expected,&r,result)) return -1;
    r.state=result;*out=r;return 1;
}
#endif
