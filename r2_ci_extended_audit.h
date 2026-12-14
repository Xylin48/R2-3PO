#ifndef R2_CI_EXTENDED_AUDIT_H
#define R2_CI_EXTENDED_AUDIT_H
#include "r2_ci_extended_synthesis.h"

typedef enum {
    R2_CI_EXT_AUDIT_ERROR=-1,R2_CI_EXT_AUDIT_INCOMPLETE=0,
    R2_CI_EXT_AUDIT_PROGRESS,R2_CI_EXT_AUDIT_COMPLETE,R2_CI_EXT_AUDIT_STALE
} R2CIExtendedAuditResult;

enum {R2_CI_EXT_AUDIT_SEQUENTIAL=0,R2_CI_EXT_AUDIT_SHARED=1,R2_CI_EXT_AUDIT_PREPARED=2};

typedef struct {
    sqlite3 *db;
    int64_t data_version,schema_version,changes;
} R2CIExtendedAuditStore;

/* The cursor is valid only for the original live connections and an
 * unchanged committed view. Close/reopen reconstructs it from the seed.
 * An audited boundary is observed-state evidence, never adoption authority. */
typedef struct {
    R2CIExtendedAuditStore work,index;
    int64_t version,assessed,mirrors;
    R2CIInventoryState catalog;
    R2CIInventoryCursor cursor;
    R2CIExtendedProgress expected;
    R2CIExtendedAssessment assessment;
    R2CIInventoryItem item;
    R2CIRevision observed;
    R2CIExtendedSynthesis tail,page;
    R2CIExtendedAuditResult result;
    int shared_layout; /* explicit transaction mode; 1 shared, 2 prepared pair */
    unsigned char placement[32]; /* prepared placement and knowledge identities */
} R2CIExtendedAudit;

static inline int r2_ci_extended_audit_store(sqlite3 *db,R2CIExtendedAuditStore *out)
{
    if(!db || !sqlite3_get_autocommit(db)) return -1;
    *out=(R2CIExtendedAuditStore){.db=db,.changes=sqlite3_total_changes64(db)};
    if(r2_ci_scalar(db,"PRAGMA main.data_version;",&out->data_version)) return -1;
    return r2_ci_scalar(db,"PRAGMA main.schema_version;",&out->schema_version);
}
static inline int r2_ci_extended_audit_store_current(sqlite3 *db,const R2CIExtendedAuditStore *expected)
{
    if(db!=expected->db) return 0;
    R2CIExtendedAuditStore actual={0};
    if(r2_ci_extended_audit_store(db,&actual)) return -1;
    return actual.changes==expected->changes && actual.data_version==expected->data_version &&
        actual.schema_version==expected->schema_version;
}
static inline R2CIExtendedAuditResult r2_ci_extended_audit_current(
    sqlite3 *work,sqlite3 *index,const R2CIExtendedAudit *audit)
{
    if(!audit || audit->shared_layout) return R2_CI_EXT_AUDIT_ERROR;
    int w=r2_ci_extended_audit_store_current(work,&audit->work);
    int i=r2_ci_extended_audit_store_current(index,&audit->index);
    if(w<0 || i<0) return R2_CI_EXT_AUDIT_ERROR;
    return w && i?audit->result:R2_CI_EXT_AUDIT_STALE;
}

/* Shared audit state never outlives its caller-owned snapshot except
 * through the durable cursor. Pin physical schema version and logical
 * roles here, not the autocommit store-change counters used by legacy
 * streaming. Both role pointers intentionally identify one connection. */
static inline R2CIExtendedAuditResult r2_ci_extended_audit_begin_owned_tx(
    sqlite3 *work,sqlite3 *index,const R2CICoordinator *binding,int64_t thread,int64_t version,
    R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected,const unsigned char *placement,int mode,R2CIExtendedAudit *out)
{
    if(!out) return R2_CI_EXT_AUDIT_ERROR;
    *out=(R2CIExtendedAudit){0};
    if(!work || !index || !binding || !layout || thread<=0 || version<=0 ||
        sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index) ||
        (mode==R2_CI_EXT_AUDIT_SHARED?(work!=index || projected!=NULL || placement!=NULL):
         mode==R2_CI_EXT_AUDIT_PREPARED?(work==index || !projected || !placement):1) ||
        !layout(index,expected)) return R2_CI_EXT_AUDIT_ERROR;
    R2CIExtendedAudit a={.version=version,.result=R2_CI_EXT_AUDIT_PROGRESS,.shared_layout=mode};
    a.work.db=work;a.index.db=index;
    if(mode==R2_CI_EXT_AUDIT_PREPARED) {
        R2EvidenceGeneration p={0},k={0};memcpy(p.bytes,placement,16);memcpy(k.bytes,placement+16,16);
        if(!r2_evidence_generation_valid(&p) || !r2_evidence_generation_valid(&k)) return R2_CI_EXT_AUDIT_ERROR;
        memcpy(a.placement,placement,32);
    }
    if(r2_ci_scalar(work,"PRAGMA main.schema_version;",&a.work.schema_version) ||
        r2_ci_scalar(index,"PRAGMA main.schema_version;",&a.index.schema_version))
        return R2_CI_EXT_AUDIT_ERROR;
    R2CIConceptContinuation v={0};
    int n=r2_ci_concept_continuation_work_tx(binding,work,thread,&v);
    if(n<0) return R2_CI_EXT_AUDIT_ERROR;
    if(!n) return R2_CI_EXT_AUDIT_INCOMPLETE;
    if(v.thread.version!=version) return R2_CI_EXT_AUDIT_STALE;
    n=r2_ci_concept_review_owned_tx(index,v.saved.candidate,&v.current,layout,expected,projected);
    if(n<0) return R2_CI_EXT_AUDIT_ERROR;
    if(!n || !v.current.inventory.complete) return R2_CI_EXT_AUDIT_INCOMPLETE;
    a.catalog=v.current.inventory;
    n=r2_ci_extended_progress_named_tx(work,mode==R2_CI_EXT_AUDIT_SHARED?R2_CI_STAGE_NAMES_WORKSPACE:R2_CI_STAGE_NAMES_LEGACY,thread,version,&v.current,&a.expected);
    if(n==1 && a.expected.done==a.expected.session.total && !a.expected.gaps && !a.expected.deferred) {
        n=r2_ci_extended_synthesis_read_tx(work,&a.expected,0,&a.tail);
        if(n==1 && (a.tail.through!=a.expected.done || a.tail.version>version)) n=0;
    } else if(n==1) n=0;
    if(n<0) return R2_CI_EXT_AUDIT_ERROR;
    if(!n) return R2_CI_EXT_AUDIT_INCOMPLETE;
    memcpy(a.assessment.chain,a.expected.session.seed,32);
    memcpy(a.page.chain,a.expected.session.seed,32);
    memcpy(a.page.assessment_after,a.expected.session.seed,32);
    if(!layout(index,expected)) return R2_CI_EXT_AUDIT_ERROR;
    *out=a;return R2_CI_EXT_AUDIT_PROGRESS;
}

static inline R2CIExtendedAuditResult r2_ci_extended_audit_begin_shared_tx(
    sqlite3 *db,const R2CICoordinator *binding,int64_t thread,int64_t version,
    R2CIIndexBinding layout,const void *expected,R2CIExtendedAudit *out)
{return r2_ci_extended_audit_begin_owned_tx(db,db,binding,thread,version,layout,expected,NULL,NULL,R2_CI_EXT_AUDIT_SHARED,out);}

static inline R2CIExtendedAuditResult r2_ci_extended_audit_begin(
    const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    int64_t thread,int64_t version,R2CIExtendedAudit *out)
{
    if(!out) return R2_CI_EXT_AUDIT_ERROR;
    *out=(R2CIExtendedAudit){0};
    R2CIExtendedAudit a={.version=version,.result=R2_CI_EXT_AUDIT_PROGRESS};
    R2CIConceptContinuation v={0};
    if(r2_ci_extended_audit_store(work,&a.work) || r2_ci_extended_audit_store(index,&a.index) ||
        r2_ci_concept_continuation(binding,work,queue,index,thread,&v)!=R2_CI_CONCEPT_OK)
        return R2_CI_EXT_AUDIT_ERROR;
    if(v.thread.version!=version) return R2_CI_EXT_AUDIT_STALE;
    if(v.candidate_missing || !v.current.inventory.complete) return R2_CI_EXT_AUDIT_INCOMPLETE;
    a.catalog=v.current.inventory;
    if(sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_EXT_AUDIT_ERROR;
    int n=r2_ci_extended_progress_tx(work,thread,version,&v.current,&a.expected);
    if(n==1 && a.expected.done==a.expected.session.total && !a.expected.gaps && !a.expected.deferred) {
        n=r2_ci_extended_synthesis_read_tx(work,&a.expected,0,&a.tail);
        if(n==1 && (a.tail.through!=a.expected.done || a.tail.version>version)) n=0;
    } else if(n==1) n=0;
    if(r2_ci_finish(work,n>=0)) return R2_CI_EXT_AUDIT_ERROR;
    if(n!=1) return R2_CI_EXT_AUDIT_INCOMPLETE;
    memcpy(a.assessment.chain,a.expected.session.seed,32);
    memcpy(a.page.chain,a.expected.session.seed,32);
    memcpy(a.page.assessment_after,a.expected.session.seed,32);
    R2CIExtendedAuditResult result=r2_ci_extended_audit_current(work,index,&a);
    if(result==R2_CI_EXT_AUDIT_PROGRESS) *out=a;
    return result;
}

/* Re-derive the mask from the directed endpoints and bounded ledgers,
 * rather than accepting a cached membership flag as evidence. Each
 * EXISTS seeks by source and candidate, with its pinned ID boundary. */
static inline int r2_ci_extended_audit_roles_tx(sqlite3 *index,
    const R2CIInventoryBoundary *boundary,const R2CIInventoryItem *item)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,
        "SELECT (subject=?2)+2*(object=?2)+4*EXISTS(SELECT 1 FROM main.ci_candidate_evidence "
        "WHERE evidence=?2 AND candidate=?1 AND id<=?3)+8*EXISTS(SELECT 1 FROM main.ci_candidate_evidence "
        "WHERE root=?2 AND candidate=?1 AND id<=?3)+16*EXISTS(SELECT 1 FROM main.ci_candidate_cue "
        "WHERE source=?2 AND candidate=?1 AND id<=?4) FROM main.ci_candidate WHERE id=?1;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,boundary->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,item->ref);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,boundary->classification_through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,boundary->cue_through);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER &&
        sqlite3_column_int64(st,0)==(int64_t)item->roles) rc=sqlite3_step(st);
    else rc=SQLITE_ERROR;
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* Verify one catalog dependency. For a root, resolve its exact original
 * assessment and receipt in workspace, then check observed index state
 * separately. No native I/O or simultaneous cross-store transaction. */
static inline R2CIExtendedAuditResult r2_ci_extended_audit_dependency_mode(
    sqlite3 *work,sqlite3 *index,R2CIExtendedAudit *audit,int shared)
{
    if(!audit || audit->shared_layout!=shared ||
        (shared && (!work || !index || (shared==R2_CI_EXT_AUDIT_SHARED?work!=index:
            shared==R2_CI_EXT_AUDIT_PREPARED?work==index:1) || audit->work.db!=work || audit->index.db!=index ||
            sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index)))) return R2_CI_EXT_AUDIT_ERROR;
    R2CIInventoryPage catalog={0};
    int n=shared?r2_ci_inventory_page_tx(index,&audit->catalog,audit->cursor,1,&catalog):
        r2_ci_inventory_page(index,&audit->catalog,audit->cursor,1,&catalog);
    if(n!=1 || catalog.count!=1) return n==0?R2_CI_EXT_AUDIT_STALE:R2_CI_EXT_AUDIT_ERROR;
    const R2CIInventoryItem *item=&catalog.items[0];
    int root=item->key.owner==R2_EVIDENCE_LIFE_LOG;
    R2CIExtendedAssessment a={0};
    if(root) {
        if(!shared && sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_EXT_AUDIT_ERROR;
        const R2CIExtendedAssessment *prior=&audit->assessment;
        int valid=r2_ci_extended_assessment_read_tx(work,&audit->expected.session,audit->assessed+1,&a)==1 &&
            a.ref==item->ref && r2_evidence_key_equal(&a.source.key,&item->key) &&
            a.version>prior->version && a.receipt>prior->receipt &&
            !memcmp(a.prior,prior->chain,32);
        if(shared?!valid:r2_ci_finish(work,valid)) return R2_CI_EXT_AUDIT_ERROR;
    }
    if(!shared && sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_EXT_AUDIT_ERROR;
    R2CIRevision observed={0};
    int present=r2_ci_revision_read_tx(index,&item->key,&observed);
    R2CIResolution status=R2_CI_NOT_REQUESTED;
    if(present==1) status=observed.status!=R2_CI_RESOLVED?observed.status:root?r2_ci_registry_dependency_tx(index,&a.source):
        r2_ci_registry_dependency_tx(index,&observed);
    int valid=present>=0 && status!=R2_CI_INVALID &&
        !r2_ci_extended_audit_roles_tx(index,&audit->catalog.boundary,item);
    if(shared?!valid:r2_ci_finish(index,valid)) return R2_CI_EXT_AUDIT_ERROR;
    if(status!=R2_CI_RESOLVED) return R2_CI_EXT_AUDIT_INCOMPLETE;
    audit->item=*item;
    audit->observed=observed;
    audit->cursor=catalog.next;
    if(root) {audit->assessment=a;audit->assessed++;}
    else audit->mirrors++;
    if(catalog.complete && (audit->assessed!=audit->expected.done ||
        audit->mirrors!=audit->catalog.sources-audit->catalog.roots ||
        audit->assessment.ref!=audit->expected.after ||
        audit->assessment.version!=audit->expected.last_version ||
        audit->assessment.receipt!=audit->expected.last_receipt ||
        memcmp(audit->assessment.chain,audit->expected.chain,32))) return R2_CI_EXT_AUDIT_ERROR;
    return R2_CI_EXT_AUDIT_PROGRESS;
}

static inline R2CIExtendedAuditResult r2_ci_extended_audit_dependency(
    sqlite3 *work,sqlite3 *index,R2CIExtendedAudit *audit)
{return r2_ci_extended_audit_dependency_mode(work,index,audit,0);}

static inline int r2_ci_extended_audit_next_page_tx(sqlite3 *work,
    const R2CIExtendedProgress *p,int64_t after,int64_t *through)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT through_count FROM main.ci_extended_synthesis WHERE thread=?1 AND start_version=?2 "
        "AND through_count>?3 ORDER BY through_count LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,p->session.start);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,after);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER;
    if(found) {*through=sqlite3_column_int64(st,0);rc=sqlite3_step(st);}
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && found?0:-1;
}
static inline R2CIExtendedAuditResult r2_ci_extended_audit_synthesis_mode(
    sqlite3 *work,R2CIExtendedAudit *audit,int shared)
{
    if(!audit || audit->shared_layout!=shared ||
        (shared && (!work || audit->work.db!=work || !audit->index.db ||
            (shared==R2_CI_EXT_AUDIT_SHARED?audit->index.db!=work:
             shared==R2_CI_EXT_AUDIT_PREPARED?audit->index.db==work:1) ||
            sqlite3_get_autocommit(work) || sqlite3_get_autocommit(audit->index.db)))) return R2_CI_EXT_AUDIT_ERROR;
    const R2CIExtendedProgress *p=&audit->expected;
    const R2CIExtendedSynthesis *prior=&audit->page;
    R2CIExtendedSynthesis page={0};
    R2CIExtendedAssessment rows[R2_CI_EXTENDED_SYNTH_PAGE]={0};
    size_t count=0;int64_t through=0;
    if(!shared && sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_EXT_AUDIT_ERROR;
    int ok=!r2_ci_extended_audit_next_page_tx(work,p,prior->through,&through) &&
        r2_ci_extended_synthesis_read_tx(work,p,through,&page)==1 &&
        page.from==prior->through && page.version>prior->version && page.version<=audit->version &&
        page.prior_receipt==prior->receipt && !memcmp(page.prior,prior->chain,32) &&
        !memcmp(page.assessment_before,prior->assessment_after,32) &&
        !r2_ci_extended_synthesis_page_tx(work,p,page.from,page.assessment_before,rows,&count) &&
        count>0 && count==(size_t)(page.through-page.from) &&
        !memcmp(page.assessment_after,rows[count-1].chain,32);
    if(shared?!ok:r2_ci_finish(work,ok)) return R2_CI_EXT_AUDIT_ERROR;
    audit->page=page;
    if(page.through!=p->done) return R2_CI_EXT_AUDIT_PROGRESS;
    return page.receipt==audit->tail.receipt && !memcmp(page.chain,audit->tail.chain,32)?
        R2_CI_EXT_AUDIT_COMPLETE:R2_CI_EXT_AUDIT_ERROR;
}

static inline R2CIExtendedAuditResult r2_ci_extended_audit_synthesis(
    sqlite3 *work,R2CIExtendedAudit *audit)
{return r2_ci_extended_audit_synthesis_mode(work,audit,0);}

static inline R2CIExtendedAuditResult r2_ci_extended_audit_step(
    sqlite3 *work,sqlite3 *index,R2CIExtendedAudit *audit)
{
    R2CIExtendedAuditResult result=r2_ci_extended_audit_current(work,index,audit);
    if(result!=R2_CI_EXT_AUDIT_PROGRESS) return result;
    R2CIExtendedAudit next=*audit;
    next.result=next.cursor.visited<next.catalog.sources?
        r2_ci_extended_audit_dependency(work,index,&next):r2_ci_extended_audit_synthesis(work,&next);
    result=r2_ci_extended_audit_current(work,index,&next);
    if(result==next.result) *audit=next;
    return result;
}
#endif
