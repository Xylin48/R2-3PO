#ifndef R2_CI_METACOGNITION_H
#define R2_CI_METACOGNITION_H
#include "r2_ci_basis_state.h"
#include "r2_ci_history_reduce.h"

/* No promotion, truth score, inferred certainty or duplicate belief ledger.
 * Summarize the current status of caller-classified evidence and endpoints
 * in a single registry snapshot. Endpoint availability and recorded
 * formation provenance are separate from semantic support. */
typedef enum {R2_CI_META_UNRESOLVED=0,R2_CI_META_SUPPORT_ONLY,R2_CI_META_CONTRADICTION_ONLY,R2_CI_META_DISPUTED} R2CIMetaState;
typedef struct {
    R2CICandidateReview evidence;
    R2CIResolution subject,object;
    R2CIMetaState state;
    int incomplete;
    R2CIOriginReview origin; /* immutable original formation */
    R2CIBasisReview basis; /* latest explicit reaffirmation, if any */
    R2CIHistoryReduction whole_history; /* optional epoch-current observed counts */
} R2CIMetaReview;
/* Provisional evidence policy v1 (eligibility, not adoption).
 * Require a recorded current formation basis, a complete observed
 * review, at least two distinct supporting canonical turns and at
 * least one supporting turn outside the original endpoints. Known
 * contradiction/mixed evidence requires reconsideration, not voting.
 * Distinct recorded utterances do NOT establish source independence
 * or truth; a later explicit reasoning decision must assess scope,
 * relevance and possible dependence before recording working knowledge.
 * Legacy candidates remain usable as proposals without invented origin. */
typedef enum {
    R2_CI_LEARN_UNRESOLVED=0,R2_CI_LEARN_DISPUTED,
    R2_CI_LEARN_INSUFFICIENT,R2_CI_LEARN_ELIGIBLE
} R2CILearnEligibility;
static inline R2CIOriginState r2_ci_meta_basis_state(const R2CIMetaReview *m)
{
    return !m?R2_CI_ORIGIN_NONE:m->basis.id?m->basis.state:m->origin.state;
}
static inline R2CILearnEligibility r2_ci_meta_learning_eligibility(const R2CIMetaReview *m)
{
    if(!m) return R2_CI_LEARN_UNRESOLVED;
    if(m->state==R2_CI_META_DISPUTED || m->evidence.mixed || m->evidence.contradicting ||
        (m->whole_history.complete && (m->whole_history.mixed || m->whole_history.contradicting)))
        return R2_CI_LEARN_DISPUTED;
    if(m->incomplete || r2_ci_meta_basis_state(m)!=R2_CI_ORIGIN_CURRENT ||
        m->subject!=R2_CI_RESOLVED || m->object!=R2_CI_RESOLVED ||
        m->evidence.stale || m->evidence.unavailable || m->evidence.history_before)
        return R2_CI_LEARN_UNRESOLVED;
    if(m->state!=R2_CI_META_SUPPORT_ONLY || m->evidence.supporting<2 ||
        !m->evidence.later_supporting)
        return R2_CI_LEARN_INSUFFICIENT;
    return R2_CI_LEARN_ELIGIBLE;
}
static inline const char *r2_ci_meta_learning_label(R2CILearnEligibility status)
{
    switch(status) {
    case R2_CI_LEARN_DISPUTED:return "disputed";
    case R2_CI_LEARN_INSUFFICIENT:return "insufficient";
    case R2_CI_LEARN_ELIGIBLE:return "eligible for explicit review, not adopted";
    default:return "unresolved";
    }
}

static inline R2CIResolution r2_ci_meta_endpoint_tx(sqlite3 *db,const R2EvidenceKey *k)
{
    R2CIRevision r={0};int rc=r2_ci_revision_read_tx(db,k,&r);
    if(rc<0) return R2_CI_INVALID;
    if(!rc) return R2_CI_NOT_REQUESTED;
    if(r.status!=R2_CI_RESOLVED) return r.status;
    return r2_ci_registry_dependency_tx(db,&r);
}
/* Shared transaction-owned review for one coherent registry snapshot. */
static inline int r2_ci_meta_review_observed_tx(sqlite3 *db,int64_t candidate,R2CIMetaReview *out,
    R2CIIndexBinding layout,const void *expected,R2CICandidateRevisionRead *observed)
{
    if(!out) return -1;
    *out=(R2CIMetaReview){0};
    if(!db || candidate<=0 || sqlite3_get_autocommit(db) ||
        (layout?!layout(db,expected):!r2_ci_schema_ready(db))) return -1;
    R2CIMetaReview v={0};int found=r2_ci_candidate_review_observed_tx(db,candidate,1,&v.evidence,observed);
    if(found<=0) return found;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"SELECT a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id FROM main.ci_candidate c LEFT JOIN main.ci_ref a ON a.id=c.subject LEFT JOIN main.ci_ref b ON b.id=c.object WHERE c.id=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    R2EvidenceKey a={0},b={0};
    if(rc==SQLITE_ROW && !r2_ci_relation_key(st,0,&a) && !r2_ci_relation_key(st,3,&b) && a.owner==R2_EVIDENCE_LIFE_LOG && b.owner==R2_EVIDENCE_LIFE_LOG) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(ok) {v.subject=r2_ci_meta_endpoint_tx(db,&a);v.object=r2_ci_meta_endpoint_tx(db,&b);}
    if(!ok || r2_ci_candidate_origin_tx(db,candidate,&a,&b,&v.origin) ||
        r2_ci_basis_read_tx(db,candidate,&a,&b,&v.basis)<0) return -1;
    R2CIOriginState effective=r2_ci_meta_basis_state(&v);
    v.incomplete=v.subject!=R2_CI_RESOLVED || v.object!=R2_CI_RESOLVED || v.evidence.stale || v.evidence.unavailable || v.evidence.history_before ||
        effective==R2_CI_ORIGIN_CHANGED || effective==R2_CI_ORIGIN_UNAVAILABLE;
    /* Never replace the active window's coverage with an observed
       reduction or treat the latter as freshly resolved source text.
       A whole-history observed dispute may nevertheless be visible
       even when its contradicting root is outside the active window. */
    if(v.evidence.history_before) {
        int n=r2_ci_history_reduce_observed_tx(db,candidate,&v.whole_history);
        if(n<0 || (n==1 && v.whole_history.through!=v.evidence.history_through)) return -1;
    }
    if(v.evidence.mixed || (v.evidence.supporting && v.evidence.contradicting) ||
        (v.whole_history.complete && (v.whole_history.mixed ||
         (v.whole_history.supporting && v.whole_history.contradicting)))) v.state=R2_CI_META_DISPUTED;
    else if(!v.incomplete && v.evidence.supporting) v.state=R2_CI_META_SUPPORT_ONLY;
    else if(!v.incomplete && v.evidence.contradicting) v.state=R2_CI_META_CONTRADICTION_ONLY;
    *out=v;return 1;
}
static inline int r2_ci_meta_review_using_tx(sqlite3 *db,int64_t candidate,R2CIMetaReview *out,
    R2CIIndexBinding layout,const void *expected)
{return r2_ci_meta_review_observed_tx(db,candidate,out,layout,expected,NULL);}

static inline int r2_ci_meta_review_tx(sqlite3 *db,int64_t candidate,R2CIMetaReview *out)
{return r2_ci_meta_review_using_tx(db,candidate,out,NULL,NULL);}

/* Preserve the original public standalone review contract. */
static inline int r2_ci_meta_review(sqlite3 *db,int64_t candidate,R2CIMetaReview *out)
{
    if(!out) return -1;
    *out=(R2CIMetaReview){0};
    if(!db || candidate<=0 || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIMetaReview v={0};int rc=r2_ci_meta_review_tx(db,candidate,&v);
    if(r2_ci_finish(db,rc>=0)) return -1;
    if(rc==1) *out=v;
    return rc;
}
#endif
