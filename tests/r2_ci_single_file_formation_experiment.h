#ifndef R2_CI_SINGLE_FILE_FORMATION_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_FORMATION_EXPERIMENT_H
#include "r2_ci_single_file_reasoning_experiment.h"
#include "r2_ci_formation_result.h"
#include "r2_ci_turn_context.h"

/* Explicit proposal input, not an inference invocation. Queue and
 * destination identities remain distinct within the assembled file. */
typedef struct {
    const R2CISingleFileExpected *expected;
    const R2CIFormationOffer *offer;
} R2CISingleFormationBinding;

static inline int r2_ci_single_file_formation_bound(sqlite3 *db,const void *context)
{
    const R2CISingleFormationBinding *b=context;
    if(!b || !b->offer || b->offer->state!=R2_CI_FORM_PENDING ||
        !r2_ci_single_file_current_tx(db,b->expected)) return 0;
    R2CIFormationOffer now={0};
    return r2_ci_formation_offer_read_using_tx(db,b->offer->id,0,r2_ci_single_file_queue_identity,
        b->expected,&now)==1 && now.state==R2_CI_FORM_PENDING &&
        r2_ci_formation_offer_same(b->offer,&now);
}

static inline int r2_ci_single_file_formation_read(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t id,R2CIFormationOffer *out)
{
    if(!out) return -1;
    *out=(R2CIFormationOffer){0};
    if(!db || !expected || id<=0 || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIFormationOffer offer={0};
    int n=r2_ci_formation_offer_read_using_tx(db,id,0,r2_ci_single_file_queue_identity,expected,&offer);
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n==1) *out=offer;
    return n;
}

static inline int r2_ci_single_file_formation_add(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2EvidenceGeneration *generation,int64_t prior,int64_t turn,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(r2_ci_single_file_begin_write(db,expected)) return -1;
    int64_t id=0;
    int ok=!r2_ci_formation_offer_add_using_tx(db,r2_ci_single_file_queue_identity,expected,
        &expected->lineage.queue,&expected->lineage.target,generation,prior,turn,&id);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;
    *out=id;return 0;
}

/* Foreground admission follows the native turn commit. The bounds
 * callback must observe the native owner after the exact cue recheck.
 * No derived transaction may span either callback. Return 1 admitted,
 * 0 ineligible or unavailable native cue/turn, -1 binding/write error. */
static inline int r2_ci_single_file_formation_admit(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CITurnCueReceipt *cue,int64_t turn,R2CISourceReader read,
    int (*bounds_read)(void *,R2EvidenceBounds *),void *source,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!db || !expected || !read || !bounds_read || !sqlite3_get_autocommit(db)) return -1;
    if(!cue || !r2_evidence_key_valid(&cue->key) || cue->key.owner!=R2_EVIDENCE_LIFE_LOG ||
        turn<=cue->key.id) return 0;
    R2CICoordinator binding={0};
    if(r2_ci_single_file_binding_snapshot(db,expected,&binding,NULL)) return -1;
    if(!r2_ci_turn_formation_cue_current(cue,read,source)) return 0;
    R2EvidenceBounds bounds={0};
    if(bounds_read(source,&bounds) || !r2_ci_turn_formation_bounds_match(cue,turn,&bounds)) return 0;
    if(!sqlite3_get_autocommit(db)) return -1;
    return r2_ci_single_file_formation_add(db,expected,&bounds.generation,cue->key.id,turn,out)?-1:1;
}

/* Exact historical result must exist before a DECIDED acknowledgment.
 * STALE and DEFERRED never replace a committed proposal outcome. */
static inline int r2_ci_single_file_formation_finish(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIFormationOffer *offer,R2CIFormationState state,int64_t candidate)
{
    if(!r2_ci_formation_offer_valid(offer) || r2_ci_single_file_begin_write(db,expected)) return -1;
    R2CIFormationResult before={0},after={0};
    int n=r2_ci_formation_result_read_using_tx(db,offer,r2_ci_single_file_index_layout,expected,&before);
    int ok=n>=0 && (state==R2_CI_FORM_DECIDED?n==1 && before.candidate==candidate:n==0) &&
        !r2_ci_formation_offer_finish_using_tx(db,r2_ci_single_file_queue_identity,expected,
            offer,state,candidate);
    if(ok) ok=r2_ci_formation_result_read_using_tx(db,offer,r2_ci_single_file_index_layout,expected,&after)==n;
    if(ok && n) {
        ok=before.candidate==after.candidate;
        for(size_t i=0;ok && i<2;i++) ok=r2_ci_revision_matches(&before.receipts[i],&after.receipts[i]) &&
            before.receipts[i].observation==after.receipts[i].observation &&
            before.offset[i]==after.offset[i] && before.length[i]==after.length[i];
    }
    return r2_ci_single_file_finish_write(db,expected,ok);
}

static inline int r2_ci_single_file_formation_replay(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIFormationOffer *offer,R2CIFormationResult *out)
{
    if(!out) return -1;
    *out=(R2CIFormationResult){0};
    if(!db || !expected || !r2_ci_formation_offer_valid(offer) || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CISingleFormationBinding b={expected,offer};
    R2CIFormationResult result={0};
    int n=r2_ci_formation_result_read_using_tx(db,offer,r2_ci_single_file_formation_bound,&b,&result);
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n==1) {
        if(r2_ci_single_file_formation_finish(db,expected,offer,R2_CI_FORM_DECIDED,result.candidate)) return -1;
        *out=result;
    }
    return n;
}

static inline R2CIFormationPreparation r2_ci_single_file_formation_prepare(sqlite3 *db,
    const R2CISingleFileExpected *expected,const R2CIFormationOffer *offer,R2CISourceReader read,
    void *source,R2CIYield yield,void *yield_ctx,R2CIFormationInput *out)
{
    if(!out) return R2_CI_FORMATION_ERROR;
    *out=(R2CIFormationInput){0};
    if(!expected || !r2_ci_formation_offer_valid(offer)) return R2_CI_FORMATION_ERROR;
    R2CISingleFormationBinding binding={expected,offer};
    return r2_ci_formation_prepare_using(db,offer,NULL,r2_ci_single_file_formation_bound,&binding,
        read,source,yield,yield_ctx,out);
}

/* Re-read both actual inputs after an explicit decision. Publication
 * commits before queue acknowledgment, preserving restart semantics.
 * No inference runs in this helper or in a write transaction. */
static inline int r2_ci_single_file_formation_accept(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIFormationInput *input,const R2CIFormationDecision *decision,
    R2CISourceReader read,void *source,R2CIFormationResult *out)
{
    if(!out) return -1;
    *out=(R2CIFormationResult){0};
    if(!expected || !read || !r2_ci_formation_decision_valid(input,decision)) return -1;
    R2CIFormationResult result={0};
    int n=r2_ci_single_file_formation_replay(db,expected,&input->offer,&result);
    if(n<0) return -1;
    if(n==1) {*out=result;return 0;}
    R2CIFormationInput current={0};
    R2CIFormationPreparation prepared=r2_ci_single_file_formation_prepare(db,expected,&input->offer,
        read,source,NULL,NULL,&current);
    if(prepared!=R2_CI_FORMATION_READY) return prepared==R2_CI_FORMATION_ERROR?-1:1;
    if(r2_ci_single_file_begin_write(db,expected)) return -1;
    R2CISingleFormationBinding binding={expected,&input->offer};
    n=r2_ci_formation_publish_using_tx(db,input,decision,&current,r2_ci_single_file_formation_bound,
        &binding,&result);
    if(n) {
        if(sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
        return n;
    }
    if(r2_ci_single_file_finish_write(db,expected,1) ||
        r2_ci_single_file_formation_finish(db,expected,&input->offer,R2_CI_FORM_DECIDED,result.candidate))
        return -1;
    *out=result;return 0;
}
#endif
