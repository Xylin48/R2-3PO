#ifndef R2_CI_EXTENDED_MANIFEST_H
#define R2_CI_EXTENDED_MANIFEST_H
#include "r2_ci_extended_audit_cursor.h"
#include "r2_ci_concept_sources.h"
#include "r2_ci_cumulative_review.h"

/* Transport of audited evidence before an adoption decision. Each frame
 * is one catalog dependency or one synthesis page. Interleaving a page
 * as soon as its roots are available lets an independent reader verify
 * both chains without an array of past assessments. */
typedef struct {
    R2EvidenceGeneration workspace;
    R2CIExtendedProgress assessment;
    int64_t sources,classified_through,cue_through,subject,object;
    int64_t synthesis_receipt,synthesis_version;
    unsigned char synthesis[32],audit[32],digest[32];
    char predicate[257],scope[513];
} R2CIExtendedManifest;

typedef enum {R2_CI_MANIFEST_SOURCE=1,R2_CI_MANIFEST_SYNTHESIS} R2CIExtendedFrameKind;
typedef struct {
    R2CIExtendedFrameKind kind;
    union {
        struct {
            R2CIInventoryItem item;
            R2CIRevision observed;
            R2CIExtendedAssessment assessment;
        } source;
        R2CIExtendedSynthesis synthesis;
    } data;
    unsigned char digest[32];
} R2CIExtendedFrame;

typedef struct {
    int64_t visited,ref,roots,support,later_support;
    int disputed,subject_seen,object_seen;
    R2CIExtendedAssessment assessment;
    R2CIExtendedSynthesis page;
    unsigned char digest[32];
} R2CIExtendedManifestCursor;

static inline int r2_ci_extended_manifest_header_hash(const R2CIExtendedManifest *m,unsigned char out[32])
{
    const R2CIExtendedProgress *p=&m->assessment;
    unsigned char seed[32];
    if(!r2_evidence_generation_valid(&m->workspace) || r2_ci_extended_session_hash(&p->session,seed) ||
        memcmp(seed,p->session.seed,32) || p->done!=p->session.total || p->gaps || p->deferred || p->after<=0 ||
        p->last_receipt<=0 || p->last_version<p->session.start || m->sources<p->done ||
        m->classified_through<0 || m->cue_through<0 || m->subject<=0 || m->object<=0 ||
        m->synthesis_receipt<=p->last_receipt || m->synthesis_version<=p->last_version ||
        !m->predicate[0] || !memchr(m->predicate,0,sizeof(m->predicate)) || !r2_input_is_utf8(m->predicate) ||
        !m->scope[0] || !memchr(m->scope,0,sizeof(m->scope)) || !r2_input_is_utf8(m->scope)) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    const char tag[]="R2-CI-extended-manifest-v1";unsigned int n=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_concept_hash_bytes(ctx,m->workspace.bytes,16) && r2_ci_concept_hash_bytes(ctx,seed,32) &&
        r2_ci_concept_hash_bytes(ctx,p->chain,32) && r2_ci_concept_hash_bytes(ctx,m->synthesis,32) &&
        r2_ci_concept_hash_bytes(ctx,m->audit,32) &&
        r2_ci_concept_hash_bytes(ctx,m->predicate,strlen(m->predicate)) &&
        r2_ci_concept_hash_bytes(ctx,m->scope,strlen(m->scope));
    const int64_t fields[]={p->after,p->last_receipt,p->last_version,m->sources,m->classified_through,
        m->cue_through,m->subject,m->object,m->synthesis_receipt,m->synthesis_version};
    for(size_t i=0;ok && i<sizeof(fields)/sizeof(fields[0]);i++) ok=r2_ci_digest_u64(ctx,(uint64_t)fields[i]);
    ok=ok && EVP_DigestFinal_ex(ctx,out,&n)==1 && n==32;
    EVP_MD_CTX_free(ctx);return ok?0:-1;
}

static inline int r2_ci_extended_manifest_cursor_init(const R2CIExtendedManifest *m,R2CIExtendedManifestCursor *out)
{
    *out=(R2CIExtendedManifestCursor){0};unsigned char digest[32];
    if(r2_ci_extended_manifest_header_hash(m,digest) || memcmp(m->digest,digest,32)) return -1;
    memcpy(out->digest,digest,32);
    memcpy(out->assessment.chain,m->assessment.session.seed,32);
    memcpy(out->page.chain,m->assessment.session.seed,32);
    memcpy(out->page.assessment_after,m->assessment.session.seed,32);
    return 0;
}

static inline int r2_ci_extended_manifest_page_due(const R2CIExtendedManifest *m,
    const R2CIExtendedManifestCursor *c)
{
    return c->roots>c->page.through &&
        (c->roots-c->page.through==R2_CI_EXTENDED_SYNTH_PAGE || c->roots==m->assessment.done);
}

static inline int r2_ci_extended_manifest_frame_hash(const R2CIExtendedFrame *frame,
    const unsigned char prior[32],unsigned char out[32])
{
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    const char tag[]="R2-CI-extended-manifest-frame-v1";unsigned int n=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) && r2_ci_concept_hash_bytes(ctx,prior,32) &&
        r2_ci_digest_u64(ctx,(uint64_t)frame->kind);
    if(ok && frame->kind==R2_CI_MANIFEST_SOURCE) {
        const R2CIInventoryItem *item=&frame->data.source.item;
        const R2CIRevision *observed=&frame->data.source.observed;
        ok=r2_ci_digest_u64(ctx,(uint64_t)item->ref) && r2_ci_digest_u64(ctx,item->roles) &&
            r2_ci_concept_hash_bytes(ctx,item->key.generation.bytes,16) &&
            r2_ci_digest_u64(ctx,item->key.owner) && r2_ci_digest_u64(ctx,(uint64_t)item->key.id) &&
            r2_ci_digest_u64(ctx,(uint64_t)observed->observation) && r2_ci_digest_u64(ctx,(uint64_t)observed->revision) &&
            r2_ci_concept_hash_bytes(ctx,observed->digest,32) &&
            (item->key.owner!=R2_EVIDENCE_LIFE_LOG ||
             r2_ci_concept_hash_bytes(ctx,frame->data.source.assessment.chain,32));
    } else if(ok && frame->kind==R2_CI_MANIFEST_SYNTHESIS)
        ok=r2_ci_concept_hash_bytes(ctx,frame->data.synthesis.chain,32);
    else ok=0;
    ok=ok && EVP_DigestFinal_ex(ctx,out,&n)==1 && n==32;
    EVP_MD_CTX_free(ctx);return ok?0:-1;
}

static inline int r2_ci_extended_manifest_accept_source(const R2CIExtendedManifest *m,
    const R2CIExtendedFrame *frame,R2CIExtendedManifestCursor *c)
{
    const R2CIInventoryItem *item=&frame->data.source.item;
    const R2CIRevision *observed=&frame->data.source.observed;
    if(r2_ci_extended_manifest_page_due(m,c) || c->visited>=m->sources || item->ref<=c->ref ||
        !item->roles || (item->roles&~31u) || !r2_evidence_key_valid(&item->key) ||
        (item->key.owner!=R2_EVIDENCE_LIFE_LOG && item->key.owner!=R2_EVIDENCE_SENSORY_INDEX) ||
        !r2_evidence_key_equal(&item->key,&observed->key) || observed->status!=R2_CI_RESOLVED ||
        observed->known!=R2_CI_REV_PRESENT || observed->revision<=0 || observed->observation<observed->revision ||
        !!(item->roles&R2_CI_CONCEPT_SUBJECT)!=(item->ref==m->subject) ||
        !!(item->roles&R2_CI_CONCEPT_OBJECT)!=(item->ref==m->object)) return -1;
    if(item->key.owner==R2_EVIDENCE_LIFE_LOG) {
        const R2CIExtendedAssessment *a=&frame->data.source.assessment;
        unsigned char digest[32];
        if(c->roots>=m->assessment.done || a->ordinal!=c->roots+1 || a->ref!=item->ref ||
            a->receipt<=c->assessment.receipt || a->version<=c->assessment.version ||
            !r2_ci_revision_matches(&a->source,observed) || a->source.observation>observed->observation ||
            memcmp(a->prior,c->assessment.chain,32) ||
            r2_ci_extended_assessment_hash(&m->assessment.session,a,digest) || memcmp(a->chain,digest,32)) return -1;
        if(a->kind==R2_CI_ASSESS_SUPPORT) {
            c->support++;
            if(!(item->roles&(R2_CI_CONCEPT_SUBJECT|R2_CI_CONCEPT_OBJECT))) c->later_support++;
        }
        if(a->kind==R2_CI_ASSESS_CONTRADICT || a->kind==R2_CI_ASSESS_UNCERTAIN) c->disputed=1;
        c->assessment=*a;c->roots++;
    } else if(c->visited-c->roots>=m->sources-m->assessment.done ||
        (item->roles&(R2_CI_CONCEPT_SUBJECT|R2_CI_CONCEPT_OBJECT))) return -1;
    if(item->ref==m->subject) c->subject_seen=1;
    if(item->ref==m->object) c->object_seen=1;
    c->ref=item->ref;c->visited++;
    return 0;
}
static inline int r2_ci_extended_manifest_accept(const R2CIExtendedManifest *m,
    const R2CIExtendedFrame *frame,R2CIExtendedManifestCursor *cursor)
{
    R2CIExtendedManifestCursor next=*cursor;
    unsigned char digest[32];
    if(r2_ci_extended_manifest_frame_hash(frame,cursor->digest,digest) || memcmp(frame->digest,digest,32))
        return -1;
    if(frame->kind==R2_CI_MANIFEST_SOURCE) {
        if(r2_ci_extended_manifest_accept_source(m,frame,&next)) return -1;
    } else {
        const R2CIExtendedSynthesis *p=&frame->data.synthesis;
        if(!r2_ci_extended_manifest_page_due(m,&next) || p->from!=next.page.through ||
            p->through!=next.roots || p->version<=next.page.version || p->prior_receipt!=next.page.receipt ||
            memcmp(p->prior,next.page.chain,32) ||
            memcmp(p->assessment_before,next.page.assessment_after,32) ||
            memcmp(p->assessment_after,next.assessment.chain,32) ||
            r2_ci_extended_synthesis_hash(&m->assessment,p,digest) || memcmp(p->chain,digest,32)) return -1;
        next.page=*p;
    }
    memcpy(next.digest,frame->digest,32);*cursor=next;
    return 0;
}

static inline int r2_ci_extended_manifest_complete(const R2CIExtendedManifest *m,
    const R2CIExtendedManifestCursor *c)
{
    return m->assessment.done==m->assessment.session.total && !m->assessment.gaps && !m->assessment.deferred &&
        c->subject_seen && c->object_seen && c->visited==m->sources && c->roots==m->assessment.done && c->page.through==c->roots &&
        c->assessment.ref==m->assessment.after && c->assessment.receipt==m->assessment.last_receipt &&
        c->assessment.version==m->assessment.last_version && !memcmp(c->assessment.chain,m->assessment.chain,32) &&
        c->page.receipt==m->synthesis_receipt && c->page.version==m->synthesis_version &&
        !memcmp(c->page.chain,m->synthesis,32);
}
/* Exact terminal transport receipt. Eligibility is separately checked
 * against the current canonical review and never implies a decision. */
static inline int r2_ci_extended_manifest_seal(const R2CIExtendedManifest *m,
    const R2CIExtendedManifestCursor *c,unsigned char out[32])
{
    if(!r2_ci_extended_manifest_complete(m,c)) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    const char tag[]="R2-CI-extended-manifest-seal-v1";unsigned int n=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_concept_hash_bytes(ctx,m->digest,32) &&
        r2_ci_concept_hash_bytes(ctx,c->digest,32) &&
        r2_ci_digest_u64(ctx,(uint64_t)c->support) &&
        r2_ci_digest_u64(ctx,(uint64_t)c->later_support) &&
        r2_ci_digest_u64(ctx,(uint64_t)c->disputed) &&
        EVP_DigestFinal_ex(ctx,out,&n)==1 && n==32;
    EVP_MD_CTX_free(ctx);return ok?0:-1;
}
static inline int r2_ci_extended_manifest_eligible(const R2CIExtendedManifest *m,
    const R2CIExtendedManifestCursor *c,const R2CIConceptReview *review)
{
    if(!review || !r2_ci_extended_manifest_complete(m,c) ||
        !r2_ci_extended_session_matches(&m->assessment.session,review) ||
        review->comparison_pending || c->disputed || c->support<2 || !c->later_support) return 0;
    const R2CIMetaReview *meta=&review->review;
    const R2CIHistoryReduction *history=&meta->whole_history;
    if(r2_ci_meta_basis_state(meta)!=R2_CI_ORIGIN_CURRENT ||
        meta->subject!=R2_CI_RESOLVED || meta->object!=R2_CI_RESOLVED ||
        meta->state==R2_CI_META_DISPUTED || meta->evidence.contradicting || meta->evidence.mixed ||
        meta->evidence.stale || meta->evidence.unavailable ||
        (history->complete && (history->contradicting || history->mixed || history->stale || history->unavailable)))
        return 0;
    /* The bounded policy treats a window overflow as incomplete. In the
     * extended path require the completed whole-history assessment of
     * that classification ledger before replacing its window test. */
    return meta->evidence.history_before?
        history->complete && history->through==m->classified_through &&
            history->supporting>=2 && history->later_supporting>0:
        r2_ci_meta_learning_eligibility(meta)==R2_CI_LEARN_ELIGIBLE;
}

typedef struct {
    R2CIExtendedManifest header;
    R2CIExtendedAudit scan;
    R2CIExtendedManifestCursor cursor;
} R2CIExtendedManifestExport;

static inline int r2_ci_extended_manifest_scope(sqlite3 *index,R2CIExtendedManifest *m)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,
        "SELECT subject,object,predicate,scope FROM main.ci_candidate WHERE id=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,m->assessment.session.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        m->subject=sqlite3_column_int64(st,0);m->object=sqlite3_column_int64(st,1);
        char *fields[]={m->predicate,m->scope};
        const size_t capacity[]={sizeof(m->predicate),sizeof(m->scope)};
        for(int i=0;i<2;i++) {
            const unsigned char *value=sqlite3_column_type(st,i+2)==SQLITE_TEXT?sqlite3_column_text(st,i+2):NULL;
            int length=sqlite3_column_bytes(st,i+2);
            if(!value || length<=0 || (size_t)length>=capacity[i] || memchr(value,0,(size_t)length)) {
                rc=SQLITE_ERROR;break;
            }
            memcpy(fields[i],value,(size_t)length);fields[i][length]=0;
        }
        if(rc==SQLITE_ROW) rc=sqlite3_step(st);
    } else rc=SQLITE_ERROR;
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* 1 current complete proof, 0 proof incomplete, -1 stale or corrupt.
 * Preparing the stream does not write a pending adoption. */
static inline int r2_ci_extended_manifest_export_begin(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t thread,int64_t version,R2CIExtendedManifestExport *out)
{
    if(!out) return -1;
    *out=(R2CIExtendedManifestExport){0};
    R2CIExtendedManifestExport e={0};
    R2CIExtendedAudit *audit=&e.scan;
    R2CIExtendedAuditResult result=r2_ci_extended_audit_begin(binding,work,queue,index,thread,version,audit);
    if(result!=R2_CI_EXT_AUDIT_PROGRESS) return result==R2_CI_EXT_AUDIT_INCOMPLETE?0:-1;
    R2CIExtendedAuditEpoch epoch={0};
    if(r2_ci_extended_audit_epochs(work,index,audit,&epoch) ||
        sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_extended_audit_resume_tx(work,audit,&epoch);
    R2CIExtendedManifest *m=&e.header;
    int ok=n>=0;
    if(n==1 && audit->result==R2_CI_EXT_AUDIT_COMPLETE)
        ok=!r2_ci_extended_audit_cursor_hash(audit,&epoch,m->audit);
    if(r2_ci_finish(work,ok)) return -1;
    if(audit->result!=R2_CI_EXT_AUDIT_COMPLETE) return 0;
    m->workspace=binding->workspace;m->assessment=audit->expected;
    m->sources=audit->catalog.sources;
    m->classified_through=audit->catalog.boundary.classification_through;
    m->cue_through=audit->catalog.boundary.cue_through;
    m->synthesis_receipt=audit->tail.receipt;m->synthesis_version=audit->tail.version;
    memcpy(m->synthesis,audit->tail.chain,32);
    if(r2_ci_extended_manifest_scope(index,m) || r2_ci_extended_manifest_header_hash(m,m->digest) ||
        r2_ci_extended_manifest_cursor_init(m,&e.cursor) ||
        r2_ci_extended_audit_current(work,index,audit)!=R2_CI_EXT_AUDIT_COMPLETE) return -1;
    audit->cursor=(R2CIInventoryCursor){0};audit->assessed=0;audit->mirrors=0;
    audit->assessment=e.cursor.assessment;audit->page=e.cursor.page;
    audit->result=R2_CI_EXT_AUDIT_PROGRESS;
    *out=e;return 1;
}

static inline int r2_ci_extended_manifest_export_next(sqlite3 *work,sqlite3 *index,
    R2CIExtendedManifestExport *e,R2CIExtendedFrame *out)
{
    if(!e || !out || r2_ci_extended_audit_current(work,index,&e->scan)!=R2_CI_EXT_AUDIT_PROGRESS)
        return -1;
    *out=(R2CIExtendedFrame){0};
    if(r2_ci_extended_manifest_complete(&e->header,&e->cursor)) return 0;
    R2CIExtendedAudit scan=e->scan;
    R2CIExtendedFrame frame={0};
    if(r2_ci_extended_manifest_page_due(&e->header,&e->cursor)) {
        R2CIExtendedAuditResult result=r2_ci_extended_audit_synthesis(work,&scan);
        if(result!=R2_CI_EXT_AUDIT_PROGRESS && result!=R2_CI_EXT_AUDIT_COMPLETE) return -1;
        frame.kind=R2_CI_MANIFEST_SYNTHESIS;
        frame.data.synthesis=scan.page;
    } else {
        if(scan.cursor.visited>=scan.catalog.sources ||
            r2_ci_extended_audit_dependency(work,index,&scan)!=R2_CI_EXT_AUDIT_PROGRESS) return -1;
        frame.kind=R2_CI_MANIFEST_SOURCE;
        frame.data.source.item=scan.item;
        frame.data.source.observed=scan.observed;
        if(scan.item.key.owner==R2_EVIDENCE_LIFE_LOG) frame.data.source.assessment=scan.assessment;
    }
    if(r2_ci_extended_audit_current(work,index,&scan)!=R2_CI_EXT_AUDIT_PROGRESS ||
        r2_ci_extended_manifest_frame_hash(&frame,e->cursor.digest,frame.digest) ||
        r2_ci_extended_manifest_accept(&e->header,&frame,&e->cursor)) return -1;
    e->scan=scan;*out=frame;return 1;
}

/* Reconstruct the stream from an independently completed shared audit.
 * The caller owns this snapshot; no native access or stage write here.
 * Never carry this disposable export across a transaction boundary. */
/* The caller supplies an audit just authenticated in this same owned
 * snapshot, never a cursor retained across a commit or native/model call. */
static inline int r2_ci_extended_manifest_export_completed_owned_tx(sqlite3 *work,sqlite3 *index,
    const R2CICoordinator *binding,R2CIIndexBinding layout,const void *expected,
    const R2CIExtendedAudit *completed,const R2CIExtendedAuditEpoch *epoch,R2CIExtendedManifestExport *out)
{
    if(!out) return -1;
    *out=(R2CIExtendedManifestExport){0};
    if(!completed || !epoch || !binding || !layout || !work || !index ||
        completed->result!=R2_CI_EXT_AUDIT_COMPLETE || !completed->shared_layout ||
        completed->work.db!=work || completed->index.db!=index ||
        sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index) ||
        sqlite3_total_changes64(work)!=completed->work.changes ||
        sqlite3_total_changes64(index)!=completed->index.changes ||
        !layout(index,expected)) return -1;
    R2CIExtendedManifestExport e={.scan=*completed};
    R2CIExtendedAudit *audit=&e.scan;
    R2CIExtendedManifest *m=&e.header;
    if(r2_ci_extended_audit_cursor_hash(audit,epoch,m->audit)) return -1;
    m->workspace=binding->workspace;m->assessment=audit->expected;
    m->sources=audit->catalog.sources;
    m->classified_through=audit->catalog.boundary.classification_through;
    m->cue_through=audit->catalog.boundary.cue_through;
    m->synthesis_receipt=audit->tail.receipt;m->synthesis_version=audit->tail.version;
    memcpy(m->synthesis,audit->tail.chain,32);
    if(r2_ci_extended_manifest_scope(index,m) || r2_ci_extended_manifest_header_hash(m,m->digest) ||
        r2_ci_extended_manifest_cursor_init(m,&e.cursor) || !layout(index,expected)) return -1;
    audit->cursor=(R2CIInventoryCursor){0};audit->assessed=0;audit->mirrors=0;
    audit->assessment=e.cursor.assessment;audit->page=e.cursor.page;
    audit->result=R2_CI_EXT_AUDIT_PROGRESS;
    *out=e;return 1;
}

static inline int r2_ci_extended_manifest_export_owned_tx(sqlite3 *work,sqlite3 *index,
    const R2CICoordinator *binding,int64_t thread,int64_t version,R2CIIndexBinding layout,const void *expected,
    const R2CIIndexTokens *projected,const unsigned char *placement,int mode,R2CIExtendedManifestExport *out)
{
    if(!out) return -1;
    *out=(R2CIExtendedManifestExport){0};
    R2CIExtendedManifestExport e={0};
    R2CIExtendedAudit *audit=&e.scan;
    R2CIExtendedAuditResult result=r2_ci_extended_audit_begin_owned_tx(work,index,binding,thread,version,
        layout,expected,projected,placement,mode,audit);
    if(result!=R2_CI_EXT_AUDIT_PROGRESS) return result==R2_CI_EXT_AUDIT_INCOMPLETE?0:-1;
    R2CIExtendedAuditEpoch epoch={0};
    if(r2_ci_extended_audit_epochs(work,index,audit,&epoch)) return -1;
    int n=r2_ci_extended_audit_resume_tx(work,audit,&epoch);
    if(n<0) return -1;
    if(n!=1 || audit->result!=R2_CI_EXT_AUDIT_COMPLETE) return 0;
    audit->work.changes=sqlite3_total_changes64(work);
    audit->index.changes=sqlite3_total_changes64(index);
    return r2_ci_extended_manifest_export_completed_owned_tx(work,index,binding,layout,expected,audit,&epoch,out);
}

static inline int r2_ci_extended_manifest_export_shared_tx(sqlite3 *db,
    const R2CICoordinator *binding,int64_t thread,int64_t version,
    R2CIIndexBinding layout,const void *expected,R2CIExtendedManifestExport *out)
{return r2_ci_extended_manifest_export_owned_tx(db,db,binding,thread,version,layout,expected,NULL,NULL,R2_CI_EXT_AUDIT_SHARED,out);}

/* Only the export's owning snapshot may request its next unit. The
 * stage owner reconstructs the header from the actual complete proof
 * before every durable frame append, never from the stage alone. */
static inline int r2_ci_extended_manifest_export_next_owned_tx(sqlite3 *work,sqlite3 *index,
    R2CIExtendedManifestExport *e,R2CIExtendedFrame *out)
{
    if(!out) return -1;
    *out=(R2CIExtendedFrame){0};
    if(!work || !index || !e || !e->scan.shared_layout || e->scan.work.db!=work || e->scan.index.db!=index ||
        sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index) || e->scan.result!=R2_CI_EXT_AUDIT_PROGRESS ||
        (e->scan.shared_layout==R2_CI_EXT_AUDIT_SHARED?work!=index:
         e->scan.shared_layout==R2_CI_EXT_AUDIT_PREPARED?work==index:1)) return -1;
    if(r2_ci_extended_manifest_complete(&e->header,&e->cursor)) return 0;
    R2CIExtendedAudit scan=e->scan;
    R2CIExtendedFrame frame={0};
    if(r2_ci_extended_manifest_page_due(&e->header,&e->cursor)) {
        R2CIExtendedAuditResult n=r2_ci_extended_audit_synthesis_mode(work,&scan,scan.shared_layout);
        if(n!=R2_CI_EXT_AUDIT_PROGRESS && n!=R2_CI_EXT_AUDIT_COMPLETE) return -1;
        frame.kind=R2_CI_MANIFEST_SYNTHESIS;frame.data.synthesis=scan.page;
    } else {
        if(scan.cursor.visited>=scan.catalog.sources ||
            r2_ci_extended_audit_dependency_mode(work,index,&scan,scan.shared_layout)!=R2_CI_EXT_AUDIT_PROGRESS) return -1;
        frame.kind=R2_CI_MANIFEST_SOURCE;
        frame.data.source.item=scan.item;frame.data.source.observed=scan.observed;
        if(scan.item.key.owner==R2_EVIDENCE_LIFE_LOG) frame.data.source.assessment=scan.assessment;
    }
    R2CIExtendedManifestCursor cursor=e->cursor;
    if(r2_ci_extended_manifest_frame_hash(&frame,cursor.digest,frame.digest) ||
        r2_ci_extended_manifest_accept(&e->header,&frame,&cursor)) return -1;
    e->cursor=cursor;e->scan=scan;*out=frame;return 1;
}
static inline int r2_ci_extended_manifest_export_next_shared_tx(sqlite3 *db,
    R2CIExtendedManifestExport *e,R2CIExtendedFrame *out)
{return r2_ci_extended_manifest_export_next_owned_tx(db,db,e,out);}
#endif
