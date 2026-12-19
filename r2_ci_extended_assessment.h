#ifndef R2_CI_EXTENDED_ASSESSMENT_H
#define R2_CI_EXTENDED_ASSESSMENT_H
#include "r2_ci_extended_rebuild.h"
#include "r2_input.h"

#define R2_CI_EXTENDED_NOTE 192
typedef struct {
    int64_t ordinal,ref,receipt,version;
    size_t slot;
    R2CIRevision source;
    int kind;
    char note[R2_CI_EXTENDED_NOTE+1];
    unsigned char prior[32],chain[32];
} R2CIExtendedAssessment;
typedef struct {
    R2CIExtendedProgress progress;
    R2CIInventoryItem next;
} R2CIExtendedAttention;

static inline int r2_ci_extended_assessment_hash(const R2CIExtendedSession *s,
    const R2CIExtendedAssessment *a,unsigned char out[32])
{
    const R2CIRevision *r=a?&a->source:NULL;
    if(!s || !a || !out || a->ordinal<=0 || a->ordinal>s->total || a->ref<=0 ||
        a->receipt<=0 || a->version<s->start || a->slot<1 || a->slot>3 ||
        !r2_evidence_key_valid(&r->key) || r->key.owner!=R2_EVIDENCE_LIFE_LOG ||
        r->status!=R2_CI_RESOLVED || r->known!=R2_CI_REV_PRESENT ||
        r->revision<=0 || r->observation<r->revision || a->kind<1 || a->kind>4 ||
        !a->note[0] || !memchr(a->note,0,sizeof(a->note)) || !r2_input_is_utf8(a->note)) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();if(!ctx) return -1;
    const char tag[]="R2-CI-extended-assessment-v1";unsigned int n=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_concept_hash_bytes(ctx,s->seed,32) && r2_ci_concept_hash_bytes(ctx,a->prior,32) &&
        r2_ci_digest_u64(ctx,(uint64_t)a->ordinal) && r2_ci_digest_u64(ctx,(uint64_t)a->ref) &&
        r2_ci_digest_u64(ctx,(uint64_t)a->receipt) && r2_ci_digest_u64(ctx,(uint64_t)a->version) &&
        r2_ci_digest_u64(ctx,a->slot) && r2_ci_concept_hash_bytes(ctx,r->key.generation.bytes,16) &&
        r2_ci_digest_u64(ctx,(uint64_t)r->key.id) && r2_ci_digest_u64(ctx,(uint64_t)r->observation) &&
        r2_ci_digest_u64(ctx,(uint64_t)r->revision) && r2_ci_concept_hash_bytes(ctx,r->digest,32) &&
        r2_ci_digest_u64(ctx,(uint64_t)a->kind) && r2_ci_concept_hash_bytes(ctx,a->note,strlen(a->note)) &&
        EVP_DigestFinal_ex(ctx,out,&n)==1 && n==32;
    EVP_MD_CTX_free(ctx);return ok?0:-1;
}
/* Read by exact ordinal, or ordinal=0 for the tail. Verify source and
 * checkpoint attribution using the original reasoning receipt, not the
 * assessment's duplicate fields alone. */
static inline int r2_ci_extended_assessment_read_tx(sqlite3 *work,const R2CIExtendedSession *s,
    int64_t ordinal,R2CIExtendedAssessment *out)
{
    *out=(R2CIExtendedAssessment){0};
    if(!work || sqlite3_get_autocommit(work) || !s || ordinal<0 || ordinal>s->total) return -1;
    sqlite3_stmt *st=NULL;
    const char sql[]=
        "SELECT a.ordinal,a.ref,a.receipt,a.slot,a.version,a.generation,a.native_id,a.observation,a.revision,"
        "a.digest,a.kind,a.note,a.prior,a.chain,"
        "r.thread=a.thread AND r.version=a.version AND r.polarity=0 AND r.status=0 "
        "AND x.generation=a.generation AND x.native_id=a.native_id AND x.observation=a.observation "
        "AND x.revision=a.revision AND x.digest=a.digest AND c.candidate=?4 AND c.target=?5 AND c.journal=?6 AND c.digest=?7 "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_concept_knowledge_intent k WHERE k.receipt=a.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_cumulative_assessment b WHERE b.receipt=a.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_cumulative_synthesis b WHERE b.receipt=a.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_synthesis b WHERE b.receipt=a.receipt) "
        "FROM main.ci_extended_assessment a "
        "LEFT JOIN main.ci_concept_reasoning r ON r.id=a.receipt "
        "LEFT JOIN main.ci_concept_reasoning_source x ON x.receipt=a.receipt AND x.slot=a.slot "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=a.thread AND c.version=a.version "
        "WHERE a.thread=?1 AND a.start_version=?2 AND a.ordinal<=?3 ORDER BY a.ordinal DESC LIMIT 1;";
    int rc=sqlite3_prepare_v2(work,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,s->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,s->start);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,ordinal?ordinal:INT64_MAX);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,s->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,s->target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,s->journal.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,s->review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIExtendedAssessment a={0};
    if(found) {
        a.ordinal=sqlite3_column_int64(st,0);a.ref=sqlite3_column_int64(st,1);a.receipt=sqlite3_column_int64(st,2);
        int64_t slot=sqlite3_column_int64(st,3),kind=sqlite3_column_int64(st,10);
        a.version=sqlite3_column_int64(st,4);a.source.key.owner=R2_EVIDENCE_LIFE_LOG;
        a.source.key.id=sqlite3_column_int64(st,6);a.source.observation=sqlite3_column_int64(st,7);
        a.source.revision=sqlite3_column_int64(st,8);a.source.status=R2_CI_RESOLVED;a.source.known=R2_CI_REV_PRESENT;
        unsigned char actual[32];
        const char *note=sqlite3_column_type(st,11)==SQLITE_TEXT?(const char *)sqlite3_column_text(st,11):NULL;
        int length=sqlite3_column_bytes(st,11);
        int ok=(!ordinal || a.ordinal==ordinal) && slot>=1 && slot<=3 && kind>=1 && kind<=4 &&
            note && length>0 && length<=R2_CI_EXTENDED_NOTE && !memchr(note,0,(size_t)length) &&
            !r2_ci_extended_blob(st,5,a.source.key.generation.bytes,16) && !r2_ci_extended_blob(st,9,a.source.digest,32) &&
            !r2_ci_extended_blob(st,12,a.prior,32) && !r2_ci_extended_blob(st,13,a.chain,32) &&
            sqlite3_column_type(st,14)==SQLITE_INTEGER && sqlite3_column_int(st,14)==1;
        const int ints[]={0,1,2,3,4,6,7,8,10};
        for(size_t i=0;ok && i<sizeof(ints)/sizeof(ints[0]);i++)
            ok=sqlite3_column_type(st,ints[i])==SQLITE_INTEGER;
        if(ok) {
            a.slot=(size_t)slot;a.kind=(int)kind;memcpy(a.note,note,(size_t)length);
            ok=!r2_ci_extended_assessment_hash(s,&a,actual) && !memcmp(actual,a.chain,32);
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=a;
    return found;
}
static inline int r2_ci_extended_progress_base_tx(sqlite3 *work,int64_t thread,int64_t version,
    const R2CIConceptReview *review,R2CIExtendedProgress *out)
{
    *out=(R2CIExtendedProgress){0};
    R2CIExtendedProgress p={0};
    int n=r2_ci_extended_session_plan_with_retry_tx(work,thread,version,review,&p.session,&p.retry);
    if(n!=1) return n;
    memcpy(p.chain,p.session.seed,32);
    if(p.session.start<=version) {
        R2CIExtendedAssessment a={0},prior={0};
        if(r2_ci_extended_assessment_read_tx(work,&p.session,0,&a)!=1 || a.version>version) return -1;
        if(a.ordinal==1) {
            if(a.version!=p.session.start || memcmp(a.prior,p.session.seed,32)) return -1;
        } else if(r2_ci_extended_assessment_read_tx(work,&p.session,a.ordinal-1,&prior)!=1 ||
            prior.ref>=a.ref || prior.version>=a.version || prior.receipt>=a.receipt || memcmp(prior.chain,a.prior,32)) return -1;
        p.done=a.ordinal;p.after=a.ref;p.last_receipt=a.receipt;p.last_version=a.version;memcpy(p.chain,a.chain,32);
    }
    *out=p;return 1;
}

static inline int r2_ci_extended_progress_named_tx(sqlite3 *work,R2CIStageNames names,int64_t thread,int64_t version,
    const R2CIConceptReview *review,R2CIExtendedProgress *out)
{
    *out=(R2CIExtendedProgress){0};
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    R2CIExtendedProgress p={0};
    int n=r2_ci_extended_progress_base_tx(work,thread,version,review,&p);
    if(n!=1) return n;
    int cached=r2_ci_extended_progress_cache_read_named_tx(work,names,version,&p);
    if(cached<0 || (!cached && (r2_ci_extended_gap_progress_tx(work,version,&p) ||
        r2_ci_extended_deferred_progress_tx(work,version,&p)))) return -1;
    *out=p;return 1;
}

static inline int r2_ci_extended_progress_tx(sqlite3 *work,int64_t thread,int64_t version,
    const R2CIConceptReview *review,R2CIExtendedProgress *out)
{return r2_ci_extended_progress_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,thread,version,review,out);}
/* Selection-time cold validation is a durable, bounded operation.
 * Do not expose a partially rebuilt aggregate to any caller. */
static inline int r2_ci_extended_progress_prepare_named_tx(sqlite3 *work,R2CIStageNames names,int64_t thread,int64_t version,
    const R2CIConceptReview *review,R2CIExtendedProgress *out)
{
    *out=(R2CIExtendedProgress){0};
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    R2CIExtendedProgress p={0};
    int n=r2_ci_extended_progress_base_tx(work,thread,version,review,&p);
    if(n!=1) return n;
    int cached=r2_ci_extended_progress_cache_read_named_tx(work,names,version,&p);
    if(cached<0) return -1;
    if(!cached) {
        n=r2_ci_extended_rebuild_step_named_tx(work,names,version,&p);
        if(n!=1) return n;
    }
    *out=p;return 1;
}

static inline int r2_ci_extended_progress_prepare_tx(sqlite3 *work,int64_t thread,int64_t version,
    const R2CIConceptReview *review,R2CIExtendedProgress *out)
{return r2_ci_extended_progress_prepare_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,thread,version,review,out);}
static inline int r2_ci_extended_progress_same(const R2CIExtendedProgress *a,const R2CIExtendedProgress *b)
{
    return a && b && a->session.thread==b->session.thread && a->session.start==b->session.start &&
        !memcmp(a->session.seed,b->session.seed,32) && r2_ci_extended_retry_same(&a->retry,&b->retry) && a->done==b->done && a->after==b->after &&
        a->gaps==b->gaps && a->gap_fence==b->gap_fence && a->traversed_after==b->traversed_after &&
        a->deferred==b->deferred && a->deferred_after==b->deferred_after && a->deferred_fence==b->deferred_fence &&
        a->last_receipt==b->last_receipt && a->last_version==b->last_version && !memcmp(a->chain,b->chain,32);
}
/* Legacy or invalidated proof is rebuilt only on a selection visit.
 * Warm reads keep their original read-only transaction contract. */
static inline int r2_ci_extended_progress_cache_refresh(sqlite3 *work,int64_t version,
    const R2CIConceptReview *review,const R2CIExtendedProgress *expected)
{
    if(!expected->gaps && !expected->deferred) return 1;
    R2CIExtendedProgress cached=*expected;
    if(sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_extended_progress_cache_read_tx(work,version,&cached);
    if(r2_ci_finish(work,n>=0)) return -1;
    if(n) return r2_ci_extended_progress_same(expected,&cached)?1:0;
    if(sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIExtendedProgress current={0};
    n=r2_ci_extended_progress_tx(work,expected->session.thread,version,review,&current);
    int same=n==1 && r2_ci_extended_progress_same(expected,&current);
    int failed=n<0 || (same && r2_ci_extended_progress_cache_publish_tx(work,version,&current));
    if(failed || !same) {
        (void)r2_ci_finish(work,0);return failed?-1:0;
    }
    return r2_ci_finish(work,1)?-1:1;
}
/* Gap insertion leaves the checkpoint and assessment chain unchanged.
 * The old full aggregate was validated in this same write transaction.
 * Exactly one audit increment, unchanged base/fence, a valid suffix
 * and the reverse deferral collision probe establish the new aggregate. */
static inline int r2_ci_extended_gap_advance_named_tx(sqlite3 *work,R2CIStageNames names,int64_t version,
    const R2CIConceptReview *review,const R2CIExtendedProgress *prior,
    const R2CIInventoryItem *item,int64_t fence,int64_t epoch)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    if(!work || sqlite3_get_autocommit(work) || !prior || !item ||
        epoch<0 || item->ref<=prior->traversed_after ||
        prior->done<0 || prior->done>prior->session.total ||
        prior->gaps<0 || prior->gaps>prior->session.total-prior->done ||
        prior->deferred<0 || prior->deferred>=prior->session.total-prior->done-prior->gaps) return -1;
    int64_t after=0,actual_fence=0;
    R2CIExtendedProgress p={0};
    if(r2_ci_audit_epoch_named(work,names,prior->session.thread,&after) || after<=epoch || after-epoch!=1 ||
        r2_ci_extended_progress_base_tx(work,prior->session.thread,version,review,&p)!=1 ||
        r2_ci_extended_pass_fence_tx(work,&p,version,&actual_fence) || actual_fence!=fence ||
        (prior->gaps && prior->gap_fence!=fence) ||
        (prior->deferred && prior->deferred_fence!=fence)) return -1;
    p.gaps=prior->gaps;p.gap_fence=prior->gap_fence;
    p.deferred=prior->deferred;p.deferred_after=prior->deferred_after;
    p.deferred_fence=prior->deferred_fence;p.traversed_after=prior->traversed_after;
    if(!r2_ci_extended_progress_same(&p,prior)) return -1;
    p.gap_fence=fence;
    if(r2_ci_extended_gap_scan_tx(work,version,&p,1) ||
        p.gaps!=prior->gaps+1 || p.traversed_after!=item->ref ||
        r2_ci_extended_disposition_conflict_tx(work,&p,fence,item,1,0)!=0) return -1;
    return r2_ci_extended_progress_cache_publish_named_tx(work,names,version,&p);
}

static inline int r2_ci_extended_gap_advance_tx(sqlite3 *work,int64_t version,
    const R2CIConceptReview *review,const R2CIExtendedProgress *prior,
    const R2CIInventoryItem *item,int64_t fence,int64_t epoch)
{return r2_ci_extended_gap_advance_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,version,review,prior,item,fence,epoch);}
/* Optimization is available only in an upgraded audited workspace
 * and only after the original reader has established a nonempty gap
 * or deferral history. Legacy initialization retains the cold path. */
typedef struct {
    int enabled;
    int64_t epoch,fence,schema;
} R2CIExtendedAppendGuard;

static inline int r2_ci_extended_append_guard_named_tx(sqlite3 *work,R2CIStageNames names,int64_t version,
    const R2CIExtendedProgress *p,R2CIExtendedAppendGuard *guard)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    *guard=(R2CIExtendedAppendGuard){0};
    if(!p->gaps && !p->deferred) return 0;
    int64_t installed=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' "
        "AND name='ci_extended_progress_cache_v1';",&installed)) return -1;
    if(!installed) return 0;
    if(r2_ci_audit_epoch_named(work,names,p->session.thread,&guard->epoch) ||
        r2_ci_extended_pass_fence_tx(work,p,version,&guard->fence) ||
        r2_ci_scalar(work,"PRAGMA main.schema_version;",&guard->schema) ||
        (p->gaps && p->gap_fence!=guard->fence) ||
        (p->deferred && p->deferred_fence!=guard->fence)) return -1;
    guard->enabled=1;return 0;
}

static inline int r2_ci_extended_append_guard_tx(sqlite3 *work,int64_t version,
    const R2CIExtendedProgress *p,R2CIExtendedAppendGuard *guard)
{return r2_ci_extended_append_guard_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,version,p,guard);}

static inline int r2_ci_extended_append_guard_current_named_tx(sqlite3 *work,R2CIStageNames names,int64_t version,
    const R2CIExtendedProgress *p,const R2CIExtendedAppendGuard *guard,int delta)
{
    if((names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) ||
        !work || !p || !guard || sqlite3_get_autocommit(work)) return 0;
    int64_t epoch=0,fence=0,schema=0;
    return guard->enabled && delta>=0 &&
        !r2_ci_audit_epoch_named(work,names,p->session.thread,&epoch) &&
        epoch>=guard->epoch && epoch-guard->epoch==delta &&
        !r2_ci_extended_pass_fence_tx(work,p,version,&fence) && fence==guard->fence &&
        !r2_ci_scalar(work,"PRAGMA main.schema_version;",&schema) && schema==guard->schema;
}

static inline int r2_ci_extended_append_guard_current_tx(sqlite3 *work,int64_t version,
    const R2CIExtendedProgress *p,const R2CIExtendedAppendGuard *guard,int delta)
{return r2_ci_extended_append_guard_current_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,version,p,guard,delta);}

/* Recheck the independently planned session and assessment tail at the
 * new checkpoint. Copy only the already validated disposition fields.
 * The guard and new-row checks below justify retaining these fields. */
static inline int r2_ci_extended_append_base_named_tx(sqlite3 *work,R2CIStageNames names,int64_t version,
    const R2CIConceptReview *review,const R2CIExtendedProgress *want,
    const R2CIExtendedAppendGuard *guard,int delta,R2CIExtendedProgress *out)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    R2CIExtendedProgress p={0};
    if(r2_ci_extended_progress_base_tx(work,want->session.thread,version,review,&p)!=1 ||
        !r2_ci_extended_append_guard_current_named_tx(work,names,version,&p,guard,delta)) return -1;
    p.gaps=want->gaps;p.gap_fence=want->gap_fence;
    p.deferred=want->deferred;p.deferred_after=want->deferred_after;
    p.deferred_fence=want->deferred_fence;p.traversed_after=want->traversed_after;
    if(!r2_ci_extended_progress_same(&p,want)) return -1;
    *out=p;return 0;
}

static inline int r2_ci_extended_append_base_tx(sqlite3 *work,int64_t version,
    const R2CIConceptReview *review,const R2CIExtendedProgress *want,
    const R2CIExtendedAppendGuard *guard,int delta,R2CIExtendedProgress *out)
{return r2_ci_extended_append_base_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,version,review,want,guard,delta,out);}

/* A new assessment is already hash/receipt verified, but may conflict
 * with older gaps or deferrals. Their original aggregate exclusion
 * is symmetric once the new root has been independently checked. */
static inline int r2_ci_extended_assessment_advance_named_tx(sqlite3 *work,R2CIStageNames names,int64_t version,
    const R2CIConceptReview *review,const R2CIExtendedProgress *prior,
    const R2CIInventoryItem *item,const R2CIExtendedAssessment *a,
    const R2CIExtendedAppendGuard *guard)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    R2CIExtendedProgress want=*prior,p={0};
    if(a->ordinal!=prior->done+1 || a->ref!=item->ref || a->ref<=prior->traversed_after ||
        a->version!=version || !r2_evidence_key_equal(&a->source.key,&item->key)) return -1;
    want.done=a->ordinal;want.after=a->ref;want.last_receipt=a->receipt;
    want.last_version=a->version;want.traversed_after=a->ref;memcpy(want.chain,a->chain,32);
    if(r2_ci_extended_append_base_named_tx(work,names,version,review,&want,guard,1+(prior->session.start==version),&p) ||
        r2_ci_extended_disposition_conflict_tx(work,&p,guard->fence,item,0,0)!=0 ||
        r2_ci_extended_disposition_conflict_tx(work,&p,guard->fence,item,1,a->receipt)!=0) return -1;
    return r2_ci_extended_progress_cache_publish_named_tx(work,names,version,&p);
}

static inline int r2_ci_extended_assessment_advance_tx(sqlite3 *work,int64_t version,
    const R2CIConceptReview *review,const R2CIExtendedProgress *prior,
    const R2CIInventoryItem *item,const R2CIExtendedAssessment *a,
    const R2CIExtendedAppendGuard *guard)
{return r2_ci_extended_assessment_advance_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,version,review,prior,item,a,guard);}

/* Before the first assessment there is only a proposed session, so a
 * deferral advances its prospective start without creating a session
 * row. Confirm the new prospective scope has no assessment rows.
 * This retains the old aggregate's exclusion even for damaged stores
 * with foreign-key enforcement temporarily disabled. */
static inline int r2_ci_extended_prospective_empty_tx(sqlite3 *work,const R2CIExtendedSession *s)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT 1 FROM main.ci_extended_assessment "
        "WHERE thread=?1 AND start_version=?2 LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,s->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,s->start);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* No assessment session exists until the first actual assessment.
 * A genuine checkpoint may move the proposed start, never the old
 * historical receipts or the canonical review. */
static inline int r2_ci_extended_advance_prospective_tx(sqlite3 *work,int64_t version,
    R2CIExtendedProgress *want)
{
    if(want->done) return 0;
    if(version==INT64_MAX || want->session.start!=version) return -1;
    want->session.start=version+1;
    if(r2_ci_extended_session_hash(&want->session,want->session.seed) ||
        r2_ci_extended_prospective_empty_tx(work,&want->session)) return -1;
    memcpy(want->chain,want->session.seed,32);
    return 0;
}

/* A reasoning receipt that makes no extended disposition can move the
 * thread checkpoint, but must never consume a root or a retry budget.
 * Retain the aggregate only under a zero historical mutation delta. */
static inline int r2_ci_extended_idle_advance_named_tx(sqlite3 *work,R2CIStageNames names,int64_t version,
    const R2CIConceptReview *review,const R2CIExtendedProgress *prior,
    const R2CIExtendedAppendGuard *guard)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    R2CIExtendedProgress want=*prior,p={0};
    if(r2_ci_extended_advance_prospective_tx(work,version,&want) ||
        r2_ci_extended_append_base_named_tx(work,names,version,review,&want,guard,0,&p)) return -1;
    return r2_ci_extended_progress_cache_publish_named_tx(work,names,version,&p);
}

static inline int r2_ci_extended_idle_advance_tx(sqlite3 *work,int64_t version,
    const R2CIConceptReview *review,const R2CIExtendedProgress *prior,
    const R2CIExtendedAppendGuard *guard)
{return r2_ci_extended_idle_advance_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,version,review,prior,guard);}

static inline int r2_ci_extended_deferral_advance_named_tx(sqlite3 *work,R2CIStageNames names,int64_t version,
    const R2CIConceptReview *review,const R2CIExtendedProgress *prior,
    const R2CIInventoryItem *item,int64_t fence,const R2CIExtendedAppendGuard *guard)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    if(version==INT64_MAX || fence!=guard->fence || item->ref<=prior->traversed_after) return -1;
    R2CIExtendedProgress want=*prior,p={0};
    if(r2_ci_extended_advance_prospective_tx(work,version,&want) ||
        r2_ci_extended_append_base_named_tx(work,names,version,review,&want,guard,2,&p)) return -1;
    p.deferred_fence=fence;
    if(r2_ci_extended_deferred_scan_tx(work,version,&p,1) ||
        p.deferred!=prior->deferred+1 || p.deferred_after!=item->ref ||
        p.traversed_after!=item->ref) return -1;
    return r2_ci_extended_progress_cache_publish_named_tx(work,names,version,&p);
}

static inline int r2_ci_extended_deferral_advance_tx(sqlite3 *work,int64_t version,
    const R2CIConceptReview *review,const R2CIExtendedProgress *prior,
    const R2CIInventoryItem *item,int64_t fence,const R2CIExtendedAppendGuard *guard)
{return r2_ci_extended_deferral_advance_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,version,review,prior,item,fence,guard);}

static inline int r2_ci_extended_attention_same(const R2CIExtendedAttention *a,const R2CIExtendedAttention *b)
{
    return r2_ci_extended_progress_same(&a->progress,&b->progress) && a->next.ref==b->next.ref &&
        a->next.roles==b->next.roles && (!a->next.ref || r2_evidence_key_equal(&a->next.key,&b->next.key));
}
/* Selection may publish the aggregate in the exact workspace
 * snapshot that established it. A cache hit stays read-only. On a
 * cold miss, the deferred transaction upgrades only for the derived
 * cache write; failure to upgrade cannot publish a stale proof. */
static inline int r2_ci_extended_attention_mode(sqlite3 *work,sqlite3 *index,int64_t thread,int64_t version,
    const R2CIConceptReview *review,int publish_cache,R2CIExtendedAttention *out)
{
    *out=(R2CIExtendedAttention){0};
    if(!work || !index || !review || !sqlite3_get_autocommit(work) || !sqlite3_get_autocommit(index)) return -1;
    if(!review->inventory.complete) return 0;
    if(sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIExtendedAttention a={0};
    int n=publish_cache?r2_ci_extended_progress_prepare_tx(work,thread,version,review,&a.progress):
        r2_ci_extended_progress_tx(work,thread,version,review,&a.progress);
    if(r2_ci_finish(work,n>=0)) return -1;
    if(n!=1) return n;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIInventoryState current={0};
    n=r2_ci_inventory_observed_tx(index,review->candidate,&current);
    if(n==0 || (n==1 && !r2_ci_inventory_state_same(&current,&review->inventory)))
        n=R2_CI_EXT_PROGRESS_PENDING;
    if(n==1) {
        int found=r2_ci_extended_root_next_tx(index,&current,a.progress.traversed_after,&a.next);
        if(found<0 || (found==1)!=(a.progress.done+a.progress.gaps+a.progress.deferred<a.progress.session.total)) n=-1;
    }
    if(r2_ci_finish(index,n>=0)) return -1;
    if(n==1) *out=a;
    return n;
}
/* The shared-file selection owner supplies an already validated
 * transaction. Read the ledger and canonical catalog in one snapshot;
 * a cold aggregate rebuild may write only within that owned unit. */
static inline int r2_ci_extended_attention_owned_tx(sqlite3 *work,sqlite3 *index,int64_t thread,int64_t version,
    const R2CIConceptReview *review,int publish_cache,R2CIIndexBinding layout,const void *expected,
    R2CIExtendedAttention *out)
{
    if(!out) return -1;
    *out=(R2CIExtendedAttention){0};
    if(!work || !index || !review || !layout || sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index) || !layout(index,expected)) return -1;
    if(!review->inventory.complete) return 0;
    R2CIExtendedAttention a={0};
    int n=publish_cache?r2_ci_extended_progress_prepare_named_tx(work,work==index?R2_CI_STAGE_NAMES_WORKSPACE:R2_CI_STAGE_NAMES_LEGACY,
        thread,version,review,&a.progress):r2_ci_extended_progress_named_tx(work,work==index?R2_CI_STAGE_NAMES_WORKSPACE:R2_CI_STAGE_NAMES_LEGACY,
        thread,version,review,&a.progress);
    if(n!=1) return n;
    R2CIInventoryState current={0};
    n=r2_ci_inventory_observed_tx(index,review->candidate,&current);
    /* The extended plan already exists. An invalidated catalog is a
       retry, not permission to silently fall back to a nonextended plan. */
    if(n==0 || (n==1 && !r2_ci_inventory_state_same(&current,&review->inventory)))
        n=R2_CI_EXT_PROGRESS_PENDING;
    if(n==1) {
        int found=r2_ci_extended_root_next_tx(index,&current,a.progress.traversed_after,&a.next);
        if(found<0 || (found==1)!=(a.progress.done+a.progress.gaps+a.progress.deferred<a.progress.session.total)) n=-1;
    }
    if(n>=0 && !layout(index,expected)) n=-1;
    if(n==1) *out=a;
    return n;
}

static inline int r2_ci_extended_attention_shared_tx(sqlite3 *db,int64_t thread,int64_t version,
    const R2CIConceptReview *review,int publish_cache,R2CIIndexBinding layout,const void *expected,
    R2CIExtendedAttention *out)
{return r2_ci_extended_attention_owned_tx(db,db,thread,version,review,publish_cache,layout,expected,out);}

static inline int r2_ci_extended_attention(sqlite3 *work,sqlite3 *index,int64_t thread,int64_t version,
    const R2CIConceptReview *review,R2CIExtendedAttention *out)
{
    return r2_ci_extended_attention_mode(work,index,thread,version,review,0,out);
}
/* Append the exact next root on the checkpoint that actually supplied
 * its utterance. The caller checks catalog membership before entering
 * the workspace transaction. No index/native access in this callback. */
static inline int r2_ci_extended_assessment_append_named_tx(sqlite3 *work,R2CIStageNames names,const R2CIThread *t,
    const R2CIConceptReview *review,const R2CIExtendedAttention *expected,const R2CIRevision *source,
    size_t slot,int kind,const char *note)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    if(!kind) return note && !note[0]?0:-1;
    if(!work || sqlite3_get_autocommit(work) || !t || !review || !expected || !source || !note ||
        !expected->next.ref || !r2_evidence_key_equal(&source->key,&expected->next.key) ||
        t->version<=1 || t->id!=expected->progress.session.thread ||
        !r2_ci_extended_session_matches(&expected->progress.session,review)) return -1;
    R2CIExtendedProgress p={0};
    if(r2_ci_extended_progress_named_tx(work,names,t->id,t->version-1,review,&p)!=1 ||
        !r2_ci_extended_progress_same(&p,&expected->progress) || p.done+p.gaps+p.deferred>=p.session.total ||
        expected->next.ref<=p.traversed_after) return -1;
    R2CIExtendedAppendGuard guard={0};
    if(r2_ci_extended_append_guard_named_tx(work,names,t->version-1,&p,&guard)) return -1;
    if(p.session.start==t->version && r2_ci_extended_session_write_tx(work,&p.session)) return -1;
    if(strlen(note)>R2_CI_EXTENDED_NOTE) return -1;
    R2CIExtendedAssessment a={.ordinal=p.done+1,.ref=expected->next.ref,.version=t->version,
        .slot=slot,.source=*source,.kind=kind};
    memcpy(a.note,note,strlen(note)+1);memcpy(a.prior,p.chain,32);
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT id FROM main.ci_concept_reasoning WHERE thread=?1 AND version=?2 AND polarity=0 AND status=0;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t->version);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER &&
        (a.receipt=sqlite3_column_int64(st,0))>p.last_receipt) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || r2_ci_extended_assessment_hash(&p.session,&a,a.chain)) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_extended_assessment(thread,start_version,ordinal,ref,receipt,slot,version,generation,native_id,"
        "observation,revision,digest,kind,note,prior,chain) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16);",-1,&st,NULL);
    const int64_t ints[]={t->id,p.session.start,a.ordinal,a.ref,a.receipt,(int64_t)a.slot,a.version};
    for(int i=0;rc==SQLITE_OK && i<7;i++) rc=sqlite3_bind_int64(st,i+1,ints[i]);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,8,source->key.generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,9,source->key.id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,10,source->observation);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,11,source->revision);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,12,source->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,13,kind);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,14,a.note,-1,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,15,a.prior,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,16,a.chain,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(work)!=1) return -1;
    R2CIExtendedAssessment saved={0};
    if(r2_ci_extended_assessment_read_tx(work,&p.session,a.ordinal,&saved)!=1 ||
        memcmp(a.chain,saved.chain,32)) return -1;
    if(guard.enabled) return r2_ci_extended_assessment_advance_named_tx(work,names,t->version,review,&p,
        &expected->next,&saved,&guard);
    if(p.gaps || p.deferred) {
        R2CIExtendedProgress current={0};
        if(r2_ci_extended_progress_named_tx(work,names,t->id,t->version,review,&current)!=1 ||
            current.done!=p.done+1 || current.gaps!=p.gaps || current.deferred!=p.deferred ||
            current.traversed_after!=a.ref ||
            r2_ci_extended_progress_cache_publish_named_tx(work,names,t->version,&current)) return -1;
    }
    return 0;
}

static inline int r2_ci_extended_assessment_append_tx(sqlite3 *work,const R2CIThread *t,
    const R2CIConceptReview *review,const R2CIExtendedAttention *expected,const R2CIRevision *source,
    size_t slot,int kind,const char *note)
{return r2_ci_extended_assessment_append_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,t,review,expected,source,slot,kind,note);}
typedef struct {
    int64_t fence,ref,ordinal,version,receipt,slot;
} R2CIExtendedDeferral;

static inline int r2_ci_extended_deferral_hash(const R2CIExtendedSession *session,
    const R2CIExtendedDeferral *row,const R2CIRevision *source,const char *note,unsigned char seal[32])
{
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    const char domain[]="R2-CI-extended-deferral-v1";
    const int64_t numbers[]={session->thread,row->fence,row->ref,row->ordinal,row->version,
        row->receipt,row->slot,source->key.id,source->observation,source->revision};
    unsigned int bytes=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,domain,sizeof(domain)-1) &&
        r2_ci_concept_hash_bytes(ctx,session->target.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,session->journal.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,session->review,32) &&
        r2_ci_concept_hash_bytes(ctx,source->key.generation.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,source->digest,32);
    for(size_t i=0;ok && i<sizeof(numbers)/sizeof(numbers[0]);i++)
        ok=r2_ci_digest_u64(ctx,(uint64_t)numbers[i]);
    ok=ok && r2_ci_concept_hash_bytes(ctx,note,strlen(note)) &&
        EVP_DigestFinal_ex(ctx,seal,&bytes)==1 && bytes==32;
    EVP_MD_CTX_free(ctx);
    return ok?0:-1;
}

/* Older workspaces may have no seal table. Prepare one lookup for
 * a traversal, and keep the legacy result distinct from a match. */
static inline int r2_ci_extended_deferral_seal_prepare(sqlite3 *work,sqlite3_stmt **st)
{
    *st=NULL;
    int64_t present=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' "
        "AND name='ci_extended_deferral_seal_v1';",&present)) return -1;
    int flag=r2_ci_extended_deferral_seal_flag(work);
    if(flag<0) return -1;
    char *sql=sqlite3_mprintf("SELECT %s,%s FROM main.ci_extended_deferred_v1 d WHERE d.receipt=?1;",
        flag?"d.seal_required":"0",present?
        "(SELECT s.seal FROM main.ci_extended_deferral_seal_v1 s WHERE s.receipt=d.receipt)":"NULL");
    if(!sql) return -1;
    int rc=sqlite3_prepare_v2(work,sql,-1,st,NULL);
    sqlite3_free(sql);
    return rc==SQLITE_OK?0:-1;
}

static inline int r2_ci_extended_deferral_seal_check(sqlite3_stmt *st,int64_t receipt,
    const unsigned char expected[32])
{
    if(!st) return -1;
    int rc=sqlite3_bind_int64(st,1,receipt);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=-1;
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {
        int required=sqlite3_column_int(st,0);
        if(required==0 && sqlite3_column_type(st,1)==SQLITE_NULL) found=0;
        else if(required==0 || required==1) {
            unsigned char seal[32];
            if(!r2_ci_extended_blob(st,1,seal,32) && !memcmp(seal,expected,32)) found=1;
        }
        rc=sqlite3_step(st);
    }
    return sqlite3_reset(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}

static inline int r2_ci_extended_deferral_seal_tx(sqlite3 *work,int64_t receipt,
    const unsigned char expected[32])
{
    sqlite3_stmt *st=NULL;
    int result=r2_ci_extended_deferral_seal_prepare(work,&st)?-1:
        r2_ci_extended_deferral_seal_check(st,receipt,expected);
    return sqlite3_finalize(st)==SQLITE_OK?result:-1;
}

static inline int r2_ci_extended_deferral_seal_insert_tx(sqlite3 *work,const R2CIExtendedSession *session,
    const R2CIExtendedDeferral *row,const R2CIRevision *source,const char *note)
{
    unsigned char seal[32];
    if(r2_ci_extended_deferral_hash(session,row,source,note,seal)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_extended_deferral_seal_v1(receipt,seal) VALUES(?1,?2);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,row->receipt);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,seal,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1 &&
        r2_ci_extended_deferral_seal_tx(work,row->receipt,seal)==1?0:-1;
}

/* Append a distinct, explicit deferral with the same atomic reasoning
 * receipt and checkpoint as an assessment. The old semantic chain remains
 * untouched. A later review basis starts a new traversal; no automatic
 * interpretation is fabricated to make this session complete. */
static inline int r2_ci_extended_deferred_append_named_tx(sqlite3 *work,R2CIStageNames names,const R2CIThread *t,
    const R2CIConceptReview *review,const R2CIExtendedAttention *expected,const R2CIRevision *source,
    size_t slot,const char *note)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    if(!work || sqlite3_get_autocommit(work) || !t || !review || !expected || !source || !note ||
        !*note || strlen(note)>R2_CI_EXTENDED_NOTE || !r2_input_is_utf8(note) ||
        slot<1 || slot>3 || !expected->next.ref || t->version<=1 ||
        t->id!=expected->progress.session.thread || !r2_evidence_key_equal(&source->key,&expected->next.key) ||
        source->key.owner!=R2_EVIDENCE_LIFE_LOG || source->status!=R2_CI_RESOLVED ||
        source->known!=R2_CI_REV_PRESENT || source->revision<=0 || source->observation<source->revision ||
        !r2_ci_extended_session_matches(&expected->progress.session,review)) return -1;
    R2CIExtendedProgress p={0};
    if(r2_ci_extended_progress_named_tx(work,names,t->id,t->version-1,review,&p)!=1 ||
        !r2_ci_extended_progress_same(&p,&expected->progress) ||
        p.done+p.gaps+p.deferred>=p.session.total || expected->next.ref<=p.traversed_after) return -1;
    R2CIExtendedAppendGuard guard={0};
    if(r2_ci_extended_append_guard_named_tx(work,names,t->version-1,&p,&guard)) return -1;
    int64_t fence=p.deferred_fence;
    if(!p.deferred && r2_ci_extended_pass_fence_tx(work,&p,t->version-1,&fence)) return -1;
    R2CIExtendedDeferral row={.fence=fence,.ref=expected->next.ref,.ordinal=p.deferred+1,
        .version=t->version,.slot=(int64_t)slot};
    const char *insert=
        "INSERT INTO main.ci_extended_deferred_v1(thread,fence,review,ref,ordinal,version,receipt,slot,"
        "generation,native_id,observation,revision,digest,note,seal_required) "
        "SELECT ?1,?2,?3,?4,?5,?6,r.id,?7,?8,?9,?10,?11,?12,?13,1 "
        "FROM main.ci_concept_reasoning r JOIN main.ci_concept_reasoning_source x ON x.receipt=r.id AND x.slot=?7 "
        "WHERE r.thread=?1 AND r.version=?6 AND r.polarity=0 AND r.status=0 "
        "AND x.generation=?8 AND x.native_id=?9 AND x.observation=?10 AND x.revision=?11 AND x.digest=?12;";
    const char *readback=
        "SELECT receipt FROM main.ci_extended_deferred_v1 WHERE thread=?1 AND fence=?2 AND review=?3 AND ref=?4 "
        "AND ordinal=?5 AND version=?6 AND slot=?7 AND generation=?8 AND native_id=?9 "
        "AND observation=?10 AND revision=?11 AND digest=?12 AND note=?13 AND seal_required=1;";
    /* Read back on either side of seal insertion. A trigger on either
       table must not change the original deferral being sealed. */
    for(int step=0;step<3;step++) {
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(work,step?readback:insert,-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,row.fence);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,p.session.review,32,SQLITE_TRANSIENT);
        const int64_t position[]={row.ref,row.ordinal,row.version,row.slot};
        for(int i=0;rc==SQLITE_OK && i<4;i++) rc=sqlite3_bind_int64(st,i+4,position[i]);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,8,source->key.generation.bytes,16,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,9,source->key.id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,10,source->observation);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,11,source->revision);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,12,source->digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,13,note,-1,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        int ok=0;
        if(!step) ok=rc==SQLITE_DONE && sqlite3_changes(work)==1;
        else if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {
            int64_t receipt=sqlite3_column_int64(st,0);
            if(step==1) row.receipt=receipt;
            ok=receipt>0 && receipt==row.receipt && sqlite3_step(st)==SQLITE_DONE;
        }
        if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
        if(step==1 && r2_ci_extended_deferral_seal_insert_tx(work,&p.session,&row,source,note)) return -1;
    }
    if(guard.enabled) return r2_ci_extended_deferral_advance_named_tx(work,names,t->version,review,&p,
        &expected->next,fence,&guard);
    R2CIExtendedProgress saved={0};
    return r2_ci_extended_progress_named_tx(work,names,t->id,t->version,review,&saved)==1 &&
        saved.done==p.done && saved.gaps==p.gaps && saved.deferred==p.deferred+1 &&
        saved.traversed_after==expected->next.ref &&
        !r2_ci_extended_progress_cache_publish_named_tx(work,names,t->version,&saved)?0:-1;
}

static inline int r2_ci_extended_deferred_append_tx(sqlite3 *work,const R2CIThread *t,
    const R2CIConceptReview *review,const R2CIExtendedAttention *expected,const R2CIRevision *source,
    size_t slot,const char *note)
{return r2_ci_extended_deferred_append_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,t,review,expected,source,slot,note);}
/* A second pass is a bounded, explicit choice. Observation gaps still
 * require changed evidence; a retry does not make them disappear. */
static inline int r2_ci_extended_retry_allowed(const R2CIExtendedAttention *a)
{
    if(!a) return 0;
    const R2CIExtendedProgress *p=&a->progress;
    return p->retry.supported && !p->retry.version && !a->next.ref &&
        p->session.start>0 && p->session.total>0 && !p->gaps && p->deferred>0 &&
        p->done>=0 && p->done<p->session.total && p->deferred==p->session.total-p->done;
}

/* Check the exact rationale of each deferral before authorizing reuse
 * of the pass. Aggregated progress verifies receipt attribution and
 * ordering, but cannot establish the content of an earlier rationale.
 * Stream the rows in ordinal order without materializing the ledger. */
static inline int r2_ci_extended_retry_deferrals_tx(sqlite3 *work,const R2CIExtendedProgress *p)
{
    if(!work || sqlite3_get_autocommit(work) || !p || p->deferred<=0) return -1;
    sqlite3_stmt *st=NULL,*seals=NULL;
    if(r2_ci_extended_deferral_seal_prepare(work,&seals)) {
        sqlite3_finalize(seals);return -1;
    }
    int rc=sqlite3_prepare_v2(work,
        "SELECT ref,ordinal,version,receipt,slot,generation,native_id,observation,revision,digest,note "
        "FROM main.ci_extended_deferred_v1 WHERE thread=?1 AND review=?2 AND fence=?3 ORDER BY ordinal;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,p->deferred_fence);
    int64_t seen=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        R2CIExtendedDeferral row={.fence=p->deferred_fence,.ref=sqlite3_column_int64(st,0),
            .ordinal=sqlite3_column_int64(st,1),.version=sqlite3_column_int64(st,2),
            .receipt=sqlite3_column_int64(st,3),.slot=sqlite3_column_int64(st,4)};
        R2CIRevision source={.key={.owner=R2_EVIDENCE_LIFE_LOG,.id=sqlite3_column_int64(st,6)},
            .observation=sqlite3_column_int64(st,7),.revision=sqlite3_column_int64(st,8)};
        const char *note=sqlite3_column_type(st,10)==SQLITE_TEXT?(const char *)sqlite3_column_text(st,10):NULL;
        int length=sqlite3_column_bytes(st,10);
        unsigned char seal[32];
        int valid=seen<p->deferred && row.ordinal==seen+1 && row.ref>0 &&
            row.version>row.fence && row.receipt>0 && row.slot>=1 && row.slot<=3 &&
            source.revision>0 && source.observation>=source.revision &&
            !r2_ci_extended_blob(st,5,source.key.generation.bytes,16) && r2_evidence_key_valid(&source.key) &&
            !r2_ci_extended_blob(st,9,source.digest,32) && note && length>0 &&
            length<=R2_CI_EXTENDED_NOTE && !memchr(note,0,(size_t)length) && r2_input_is_utf8(note);
        const int columns[]={0,1,2,3,4,6,7,8};
        for(size_t i=0;valid && i<sizeof(columns)/sizeof(columns[0]);i++)
            valid=sqlite3_column_type(st,columns[i])==SQLITE_INTEGER;
        if(!valid || r2_ci_extended_deferral_hash(&p->session,&row,&source,note,seal) ||
            r2_ci_extended_deferral_seal_check(seals,row.receipt,seal)<0) {rc=SQLITE_ERROR;break;}
        seen++;
    }
    int seals_done=sqlite3_finalize(seals);
    return sqlite3_finalize(st)==SQLITE_OK && seals_done==SQLITE_OK &&
        rc==SQLITE_DONE && seen==p->deferred?0:-1;
}

static inline int r2_ci_extended_retry_append_named_tx(sqlite3 *work,R2CIStageNames names,const R2CIThread *t,
    const R2CIConceptReview *review,const R2CIExtendedAttention *expected)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    if(!work || sqlite3_get_autocommit(work) || !t || !review ||
        !r2_ci_extended_retry_allowed(expected) || t->version<=1 || t->version==INT64_MAX ||
        t->id!=expected->progress.session.thread) return -1;
    R2CIExtendedProgress p={0};
    if(r2_ci_extended_progress_named_tx(work,names,t->id,t->version-1,review,&p)!=1 ||
        !r2_ci_extended_progress_same(&p,&expected->progress)) return -1;
    /* Revalidate the original deferral rationales in the transaction
       that publishes their retry. Caller preflight and epoch guards
       cannot replace the shared writer's own semantic check. */
    if(r2_ci_extended_retry_deferrals_tx(work,&p)) return -1;
    int64_t basis=0;
    if(r2_ci_extended_gap_fence_tx(work,&p.session,t->version-1,&basis)) return -1;
    sqlite3_int64 writes_before=sqlite3_total_changes64(work);
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_extended_retry_v1(thread,review,basis_fence,version,receipt,prior_start,prior_done,prior_deferred) "
        "SELECT ?1,?2,?3,?4,r.id,?5,?6,?7 FROM main.ci_concept_reasoning r "
        "WHERE r.thread=?1 AND r.version=?4 AND r.wait=0 AND r.polarity=0 AND r.status=0;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p.session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,basis);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,t->version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,p.done?p.session.start:0);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,p.done);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,7,p.deferred);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(work)!=1) return -1;
    /* The marker must not mutate the first pass. The preceding full
       proof is still exact in this transaction if only the marker was
       written. Extra changes include trigger/FK writes (a replacement
       still counts its insert); in that case check every rationale again. */
    int other_writes=sqlite3_total_changes64(work)-writes_before!=1;
    R2CIExtendedProgress before={0},saved={0};
    if(r2_ci_extended_progress_named_tx(work,names,t->id,t->version-1,review,&before)!=1 ||
        !r2_ci_extended_progress_same(&p,&before) ||
        (other_writes && r2_ci_extended_retry_deferrals_tx(work,&before))) return -1;
    return r2_ci_extended_progress_named_tx(work,names,t->id,t->version,review,&saved)==1 &&
        saved.retry.version==t->version && saved.retry.basis_fence==basis &&
        saved.retry.prior_start==(p.done?p.session.start:0) &&
        saved.retry.prior_done==p.done && saved.retry.prior_deferred==p.deferred &&
        saved.session.start==t->version+1 && !saved.done && !saved.gaps && !saved.deferred &&
        !saved.traversed_after?0:-1;
}

static inline int r2_ci_extended_retry_append_tx(sqlite3 *work,const R2CIThread *t,
    const R2CIConceptReview *review,const R2CIExtendedAttention *expected)
{return r2_ci_extended_retry_append_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,t,review,expected);}
/* A retry reconsiders the actual previous disposition, not a fresh
 * invented history. The immutable earlier receipt remains authoritative
 * about what the model chose, never about the truth of the source. */
#define R2_CI_EXTENDED_PRIOR_DEFER 5
typedef struct {
    int kind,sealed;
    int64_t receipt,version,observation,revision;
    char note[R2_CI_EXTENDED_NOTE+1];
} R2CIExtendedPrior;

static inline int r2_ci_extended_prior_same(const R2CIExtendedPrior *a,const R2CIExtendedPrior *b)
{
    return a->kind==b->kind && a->sealed==b->sealed && a->receipt==b->receipt && a->version==b->version &&
        a->observation==b->observation && a->revision==b->revision &&
        !memcmp(a->note,b->note,sizeof(a->note));
}

/* Exactly one previous disposition must correspond to this root and
 * its current source revision. No cross-store reads inside the workspace
 * transaction. A new native revision invalidates the retry basis. */
static inline int r2_ci_extended_prior_read_tx(sqlite3 *work,const R2CIExtendedProgress *p,
    const R2CIConceptReview *review,const R2CIInventoryItem *item,const R2CIRevision *source,
    R2CIExtendedPrior *out)
{
    *out=(R2CIExtendedPrior){0};
    if(!work || sqlite3_get_autocommit(work) || !p || !review || !item || !source ||
        !p->retry.version || item->ref<=0 || !r2_ci_extended_session_matches(&p->session,review) ||
        !r2_evidence_key_equal(&item->key,&source->key) || source->key.owner!=R2_EVIDENCE_LIFE_LOG ||
        source->status!=R2_CI_RESOLVED || source->known!=R2_CI_REV_PRESENT ||
        source->revision<=0 || source->observation<source->revision) return -1;
    const R2CIExtendedRetry *retry=&p->retry;
    R2CIExtendedPrior prior={0};
    sqlite3_stmt *st=NULL;
    int rc=SQLITE_OK;
    if(retry->prior_start) {
        R2CIExtendedSession old={0};
        if(r2_ci_extended_session_read_at_tx(work,p->session.thread,retry->prior_start,&old)!=1 ||
            !r2_ci_extended_session_matches(&old,review)) return -1;
        rc=sqlite3_prepare_v2(work,
            "SELECT ordinal FROM main.ci_extended_assessment WHERE thread=?1 AND start_version=?2 AND ref=?3;",
            -1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,old.thread);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,old.start);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,item->ref);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        int found=rc==SQLITE_ROW;
        int64_t ordinal=0;
        if(found) {
            ordinal=sqlite3_column_int64(st,0);
            rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && ordinal>0 && ordinal<=retry->prior_done?
                sqlite3_step(st):SQLITE_ERROR;
        }
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
        st=NULL;
        if(found) {
            R2CIExtendedAssessment a={0};
            if(r2_ci_extended_assessment_read_tx(work,&old,ordinal,&a)!=1 || a.ref!=item->ref ||
                a.version>=retry->version || a.receipt>=retry->receipt ||
                !r2_ci_revision_matches(&a.source,source) || a.source.observation>source->observation) return -1;
            /* A prior rationale is historical attribution. Verify its
               local chain links too, rather than accepting a rehashed
               isolated row from the abandoned incomplete pass. */
            R2CIExtendedAssessment adjacent={0};
            if(ordinal==1) {
                if(a.version!=old.start || memcmp(a.prior,old.seed,32)) return -1;
            } else if(r2_ci_extended_assessment_read_tx(work,&old,ordinal-1,&adjacent)!=1 ||
                adjacent.ref>=a.ref || adjacent.version>=a.version || adjacent.receipt>=a.receipt ||
                memcmp(adjacent.chain,a.prior,32)) return -1;
            if(ordinal<retry->prior_done &&
                (r2_ci_extended_assessment_read_tx(work,&old,ordinal+1,&adjacent)!=1 ||
                 adjacent.ref<=a.ref || adjacent.version<=a.version || adjacent.receipt<=a.receipt ||
                 adjacent.version>=retry->version || adjacent.receipt>=retry->receipt ||
                 memcmp(a.chain,adjacent.prior,32))) return -1;
            prior.kind=a.kind;prior.sealed=1;prior.receipt=a.receipt;prior.version=a.version;
            prior.observation=a.source.observation;prior.revision=a.source.revision;
            memcpy(prior.note,a.note,strlen(a.note)+1);
        }
    }
    rc=sqlite3_prepare_v2(work,
        "SELECT d.ordinal,d.receipt,d.version,d.observation,d.revision,d.slot,d.note,"
        "r.thread=d.thread AND r.version=d.version AND r.polarity=0 AND r.status=0 "
        "AND x.generation=d.generation AND x.native_id=d.native_id AND x.observation=d.observation "
        "AND x.revision=d.revision AND x.digest=d.digest "
        "AND c.candidate=?5 AND c.target=?6 AND c.journal=?7 AND c.digest=d.review "
        "AND d.generation=?8 AND d.native_id=?9 AND d.revision=?10 AND d.digest=?11 "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_assessment a WHERE a.receipt=d.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_concept_knowledge_intent a WHERE a.receipt=d.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_cumulative_assessment a WHERE a.receipt=d.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_cumulative_synthesis a WHERE a.receipt=d.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_synthesis a WHERE a.receipt=d.receipt) "
        "FROM main.ci_extended_deferred_v1 d LEFT JOIN main.ci_concept_reasoning r ON r.id=d.receipt "
        "LEFT JOIN main.ci_concept_reasoning_source x ON x.receipt=d.receipt AND x.slot=d.slot "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=d.thread AND c.version=d.version "
        "WHERE d.thread=?1 AND d.review=?2 AND d.fence=?3 AND d.ref=?4;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,retry->basis_fence);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,item->ref);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,p->session.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,p->session.target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,p->session.journal.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,8,source->key.generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,9,source->key.id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,10,source->revision);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,11,source->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        int64_t ordinal=sqlite3_column_int64(st,0),receipt=sqlite3_column_int64(st,1),
            version=sqlite3_column_int64(st,2),observation=sqlite3_column_int64(st,3),
            revision=sqlite3_column_int64(st,4);
        int64_t slot=sqlite3_column_int64(st,5);
        const char *note=sqlite3_column_type(st,6)==SQLITE_TEXT?(const char *)sqlite3_column_text(st,6):NULL;
        int bytes=sqlite3_column_bytes(st,6);
        int ok=!prior.kind && ordinal>0 && ordinal<=retry->prior_deferred &&
            receipt>0 && receipt<retry->receipt && version>retry->basis_fence && version<retry->version &&
            revision==source->revision && observation>=revision && observation<=source->observation &&
            slot>=1 && slot<=3 && sqlite3_column_type(st,7)==SQLITE_INTEGER && sqlite3_column_int(st,7)==1 &&
            note && bytes>0 && bytes<=R2_CI_EXTENDED_NOTE && !memchr(note,0,(size_t)bytes) && r2_input_is_utf8(note);
        for(int i=0;ok && i<6;i++) ok=sqlite3_column_type(st,i)==SQLITE_INTEGER;
        if(ok) {
            prior.kind=R2_CI_EXTENDED_PRIOR_DEFER;prior.receipt=receipt;prior.version=version;
            prior.observation=observation;prior.revision=revision;
            memcpy(prior.note,note,(size_t)bytes);
            const R2CIExtendedDeferral row={.fence=retry->basis_fence,.ref=item->ref,.ordinal=ordinal,
                .version=version,.receipt=receipt,.slot=slot};
            R2CIRevision original=*source;original.observation=observation;
            unsigned char seal[32];
            ok=!r2_ci_extended_deferral_hash(&p->session,&row,&original,prior.note,seal);
            if(ok) {
                prior.sealed=r2_ci_extended_deferral_seal_tx(work,receipt,seal);
                ok=prior.sealed>=0;
            }
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || !prior.kind) return -1;
    *out=prior;return 1;
}

static inline int r2_ci_extended_prior_read(sqlite3 *work,const R2CIExtendedProgress *p,
    const R2CIConceptReview *review,const R2CIInventoryItem *item,const R2CIRevision *source,
    R2CIExtendedPrior *out)
{
    *out=(R2CIExtendedPrior){0};
    if(!work || !sqlite3_get_autocommit(work) || sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_extended_prior_read_tx(work,p,review,item,source,out);
    if(r2_ci_finish(work,n==1)) {*out=(R2CIExtendedPrior){0};return -1;}
    return n;
}
#endif
