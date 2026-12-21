#ifndef R2_CI_EXTENDED_DECISION_H
#define R2_CI_EXTENDED_DECISION_H
#include "r2_ci_extended_stage.h"
#include "r2_ci_knowledge_result.h"
#include "r2_ci_extended_link_schema.h"

typedef struct {
    unsigned char manifest[32],seal[32];
} R2CIExtendedOffer;

static inline void r2_ci_extended_seal_text(const unsigned char seal[32],char text[65])
{
    const char alphabet[]="0123456789abcdef";
    for(size_t i=0;i<32;i++) {
        text[2*i]=alphabet[seal[i]>>4];
        text[2*i+1]=alphabet[seal[i]&15];
    }
    text[64]=0;
}

/* Legacy knowledge readers cannot consume this pending operation as a
 * direct adoption with only the final bounded utterances. Publication
 * requires a delivery reader that understands the extended provenance. */
static inline int r2_ci_extended_decision_init(sqlite3 *work)
{
    return r2_ci_extended_decision_schema(work,R2_CI_STAGE_NAMES_LEGACY);
}
/* Read back the complete accepted decision identity and state. A
 * successful SQLite step alone does not prove a trigger preserved the
 * original decision. Callers own the surrounding write transaction. */
static inline int r2_ci_extended_decision_exact_tx(sqlite3 *work,int64_t receipt,
    const R2EvidenceGeneration *workspace,const R2CIExtendedOffer *offer,const char *note,
    const unsigned char operation[32],int state)
{
    if(!work || !workspace || !offer || !note || !operation || receipt<=0 || state<1 || state>3 ||
        sqlite3_get_autocommit(work)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT 1 FROM main.ci_extended_decision_v1 WHERE receipt=?1 "
        "AND manifest=?2 AND seal=?3 AND typeof(note)='text' AND note=?4 AND operation=?5 "
        "AND typeof(state)='integer' AND state=?6 AND workspace=?7;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,receipt);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,offer->manifest,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,offer->seal,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,4,note,-1,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,operation,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,6,state);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,workspace->bytes,16,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int exact=rc==SQLITE_ROW;
    if(exact) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && exact?0:-1;
}

/* A migrated audit may acquire a new transport digest without acquiring
 * a new semantic synthesis. Any already accepted extended decision
 * after this synthesis still owns that semantic pass. A new completed
 * synthesis can be reconsidered under the normal eligibility policy. */
static inline int r2_ci_extended_decision_after_synthesis_tx(sqlite3 *db,
    const R2CIExtendedManifest *m)
{
    if(!db || !m || sqlite3_get_autocommit(db) || m->assessment.session.thread<=0 ||
        m->synthesis_receipt<=0 || m->synthesis_version<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT 1 FROM main.ci_extended_decision_v1 WHERE manifest=?1 "
        "UNION ALL SELECT 1 FROM main.ci_concept_reasoning r JOIN main.ci_extended_decision_v1 d ON d.receipt=r.id "
        "WHERE r.thread=?2 AND r.version>?3 AND d.receipt>?4 LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,m->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,m->assessment.session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,m->synthesis_version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,m->synthesis_receipt);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}

/* Verify eligibility against a fresh current review, the exact durable
 * audit and the second independently replayed copy of the staged evidence. */
static inline int r2_ci_extended_offer(const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,
    sqlite3 *index,int64_t thread,int64_t version,const R2CIConceptReview *review,R2CIExtendedOffer *out)
{
    int64_t installed=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND "
        "name='ci_extended_decision_v1';",&installed)) return -1;
    if(!installed) return 0;
    R2CIExtendedManifestExport e={0};
    int n=r2_ci_extended_manifest_export_begin(binding,work,queue,index,thread,version,&e);
    if(n!=1) return n;
    R2CIExtendedStage s={0};
    n=r2_ci_stage_load(work,e.header.digest,&s);
    if(n!=1) return n;
    if(!s.sealed) return 0;
    R2CIExtendedManifestCursor cursor={0};int64_t pos=0;int verified=0;
    if(r2_ci_stage_verified_cursor(work,&s,&pos,&cursor,&verified)) return -1;
    if(!verified || !r2_ci_extended_manifest_eligible(&s.header,&cursor,review)) return 0;
    if(r2_ci_stage_extent(work,&s)) return -1;
    R2CIAdoption current={0};
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int adopted=r2_ci_adoption_tx(index,review,&current);
    if(r2_ci_finish(index,adopted>=0)) return -1;
    if(current.state==R2_CI_ADOPTION_CURRENT) return 0;
    if(sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int decided=r2_ci_extended_decision_after_synthesis_tx(work,&s.header);
    if(r2_ci_finish(work,decided>=0) ||
        r2_ci_extended_audit_current(work,index,&e.scan)!=R2_CI_EXT_AUDIT_PROGRESS) return -1;
    if(decided) return 0;
    memcpy(out->manifest,s.header.digest,32);memcpy(out->seal,s.seal,32);
    return 1;
}

/* Read-only pending ownership predicate, used both by the original
 * scheduler and a detached selection. A foreign pending owner still
 * blocks this thread rather than being silently ignored. */
static inline int r2_ci_decision_thread_pending_query(sqlite3 *work,int64_t thread)
{
    if(!work || thread<=0) return -1;
    /* Bound the pending index probes by the oldest and newest receipt
       belonging to this thread. Both bounds are index seeks. The join
       stays exact because other threads can have IDs inside the range.
       Existing-only owners can still open workspaces without the index. */
    int64_t indexed=0;
    if(!sqlite3_get_autocommit(work) &&
        r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='index' "
            "AND ((tbl_name='ci_concept_reasoning' AND name='ci_concept_reasoning_thread_receipt_v1') "
            "OR (tbl_name='ci_concept_knowledge_intent' AND name='ci_concept_knowledge_pending') "
            "OR (tbl_name='ci_extended_decision_v1' AND name='ci_extended_decision_pending_receipt_v1'));",
            &indexed)) return -1;
    sqlite3_stmt *st=NULL;
    const char *sql=indexed==3?
        "WITH bounds(low,high) AS (SELECT "
        "(SELECT id FROM main.ci_concept_reasoning INDEXED BY ci_concept_reasoning_thread_receipt_v1 "
        "WHERE thread=?1 ORDER BY id ASC LIMIT 1),"
        "(SELECT id FROM main.ci_concept_reasoning INDEXED BY ci_concept_reasoning_thread_receipt_v1 "
        "WHERE thread=?1 ORDER BY id DESC LIMIT 1)) "
        "SELECT 1 FROM main.ci_concept_reasoning WHERE thread=?1 AND status=1 "
        "UNION ALL SELECT 1 FROM bounds CROSS JOIN main.ci_concept_knowledge_intent k INDEXED BY ci_concept_knowledge_pending "
        "CROSS JOIN main.ci_concept_reasoning r ON r.id=k.receipt "
        "WHERE k.state=1 AND k.receipt BETWEEN bounds.low AND bounds.high AND r.thread=?1 "
        "UNION ALL SELECT 1 FROM bounds CROSS JOIN main.ci_extended_decision_v1 d INDEXED BY ci_extended_decision_pending_receipt_v1 "
        "CROSS JOIN main.ci_concept_reasoning r ON r.id=d.receipt "
        "WHERE d.state=1 AND d.receipt BETWEEN bounds.low AND bounds.high AND r.thread=?1 LIMIT 1;":
        "SELECT 1 FROM main.ci_concept_reasoning WHERE thread=?1 AND status=1 "
        "UNION ALL SELECT 1 FROM main.ci_concept_knowledge_intent k "
        "CROSS JOIN main.ci_concept_reasoning r ON r.id=k.receipt WHERE k.state=1 AND r.thread=?1 "
        "UNION ALL SELECT 1 FROM main.ci_extended_decision_v1 d "
        "CROSS JOIN main.ci_concept_reasoning r ON r.id=d.receipt WHERE d.state=1 AND r.thread=?1 LIMIT 1;";
    int rc=sqlite3_prepare_v2(work,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}

/* An offer is metadata only. Resolve the exact current checkpoint,
 * complete audit, independent workspace replay and index adoption
 * state inside one externally validated read snapshot. */
static inline int r2_ci_extended_offer_owned_tx(sqlite3 *work,sqlite3 *index,const R2CICoordinator *binding,
    int64_t thread,int64_t version,const R2CIConceptReview *review,R2CIIndexBinding layout,
    const void *expected,const R2CIIndexTokens *projected,const unsigned char *placement,int mode,R2CIExtendedOffer *out)
{
    if(!out) return -1;
    *out=(R2CIExtendedOffer){0};
    if(!work || !index || !binding || !review || !layout || thread<=0 || version<=0 ||
        sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index) || !layout(index,expected) ||
        (mode==R2_CI_EXT_AUDIT_SHARED?(work!=index || projected || placement):
         mode==R2_CI_EXT_AUDIT_PREPARED?(work==index || !projected || !placement):1)) return -1;
    R2CIStageNames work_names=mode==R2_CI_EXT_AUDIT_SHARED?R2_CI_STAGE_NAMES_WORKSPACE:R2_CI_STAGE_NAMES_LEGACY;
    R2CIManifestStoreNames index_names=mode==R2_CI_EXT_AUDIT_SHARED?R2_CI_MANIFEST_NAMES_INDEX:R2_CI_MANIFEST_NAMES_LEGACY;
    R2CIConceptContinuation continuation={0};
    int n=r2_ci_concept_continuation_work_tx(binding,work,thread,&continuation);
    if(n<0) return -1;
    if(!n || continuation.thread.version!=version ||
        continuation.thread.state>=R2_CI_THREAD_COMPLETED) return 0;
    n=r2_ci_concept_review_owned_tx(index,continuation.saved.candidate,&continuation.current,layout,expected,projected);
    if(n<0) return -1;
    if(!n || !r2_ci_concept_same(review,&continuation.current)) return 0;
    n=r2_ci_decision_thread_pending_query(work,thread);
    if(n) return n<0?-1:0;
    R2CIExtendedManifestExport e={0};
    n=r2_ci_extended_manifest_export_owned_tx(work,index,binding,thread,version,layout,expected,projected,placement,mode,&e);
    if(n!=1) return n;
    R2CIExtendedStage stage={0};
    n=r2_ci_stage_load_named(work,work_names,e.header.digest,&stage);
    if(n!=1) return n;
    if(!stage.sealed) return 0;
    R2CIExtendedManifestCursor cursor={0};int64_t pos=0;int verified=0;
    if(r2_ci_stage_extent_named(work,work_names,&stage) ||
        r2_ci_stage_verified_cursor_named(work,work_names,&stage,&pos,&cursor,&verified)) return -1;
    if(!verified || !r2_ci_extended_manifest_eligible(&stage.header,&cursor,&continuation.current)) return 0;
    R2CIAdoption adoption={0};
    if(r2_ci_adoption_named_using_tx(index,&continuation.current,&adoption,index_names,layout,expected,projected)<0) return -1;
    if(adoption.state==R2_CI_ADOPTION_CURRENT) return 0;
    n=r2_ci_extended_decision_after_synthesis_tx(work,&e.header);
    if(n) return n<0?-1:0;
    if(!layout(index,expected)) return -1;
    memcpy(out->manifest,stage.header.digest,32);memcpy(out->seal,stage.seal,32);
    return 1;
}

static inline int r2_ci_extended_offer_shared_tx(sqlite3 *db,const R2CICoordinator *binding,
    int64_t thread,int64_t version,const R2CIConceptReview *review,R2CIIndexBinding layout,
    const void *expected,R2CIExtendedOffer *out)
{return r2_ci_extended_offer_owned_tx(db,db,binding,thread,version,review,layout,expected,NULL,NULL,R2_CI_EXT_AUDIT_SHARED,out);}

static inline int r2_ci_extended_decision_append_named_tx(sqlite3 *work,R2CIStageNames names,
    const R2CIThread *thread,
    const R2CIConceptReview *review,const R2CIExtendedOffer *offer,const char *note,
    const R2CIRevision *sources,size_t count)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    R2CIExtendedStage s={0};R2CIExtendedManifestCursor c={0};int64_t pos=0;int verified=0;
    if(sqlite3_get_autocommit(work) || r2_ci_stage_load_named(work,names,offer->manifest,&s)!=1 || !s.sealed ||
        memcmp(s.seal,offer->seal,32) || r2_ci_stage_extent_named(work,names,&s) ||
        r2_ci_stage_verified_cursor_named(work,names,&s,&pos,&c,&verified) ||
        !verified || !r2_ci_extended_manifest_eligible(&s.header,&c,review) ||
        thread->id!=s.header.assessment.session.thread || thread->version<=s.header.synthesis_version ||
        r2_ci_extended_decision_after_synthesis_tx(work,&s.header)!=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT id FROM main.ci_concept_reasoning WHERE thread=?1 AND version=?2 "
        "AND note=?3 AND polarity=0 AND status=0;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,thread->version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,3,note,-1,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t receipt=0;
    if(rc==SQLITE_ROW) {receipt=sqlite3_column_int64(st,0);rc=sqlite3_step(st);}
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || receipt<=s.header.synthesis_receipt) return -1;
    unsigned char digest[32];
    if(r2_ci_extended_operation_hash(&s.header.workspace,receipt,thread->version,s.seal,note,sources,count,digest))
        return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(work,"INSERT INTO main.ci_extended_decision_v1(workspace,receipt,manifest,seal,note,operation) "
        "VALUES(?1,?2,?3,?4,?5,?6);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,s.header.workspace.bytes,16,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,receipt);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,offer->manifest,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,offer->seal,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,5,note,-1,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,digest,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1 &&
        !r2_ci_extended_decision_exact_tx(work,receipt,&s.header.workspace,offer,note,digest,1)?0:-1;
}
/* Production callers retain the original workspace namespace. */
static inline int r2_ci_extended_decision_append_tx(sqlite3 *work,const R2CIThread *thread,
    const R2CIConceptReview *review,const R2CIExtendedOffer *offer,const char *note,
    const R2CIRevision *sources,size_t count)
{
    return r2_ci_extended_decision_append_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,
        thread,review,offer,note,sources,count);
}
#endif
