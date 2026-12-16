#ifndef R2_CI_CONCEPT_THREAD_H
#define R2_CI_CONCEPT_THREAD_H
#include "r2_ci_concept_review.h"
#include "r2_ci_coordinator.h"
#include "r2_ci_page_fault.h"

/* Persist the precise review associated with an existing durable thread
 * checkpoint. The candidate and its classifications remain in the
 * associative index. The thread remains the only continuation owner.
 * A link is an immutable review receipt, never a duplicate belief. */
typedef struct {
    int64_t thread,version,candidate;
    R2EvidenceGeneration target,journal;
    unsigned char digest[R2_CI_DIGEST_BYTES];
} R2CIConceptCheckpoint;
typedef enum {
    R2_CI_CONCEPT_ERROR=-1,R2_CI_CONCEPT_OK=0,R2_CI_CONCEPT_RETRY,
    R2_CI_CONCEPT_ABSENT,R2_CI_CONCEPT_CONFLICT
} R2CIConceptResult;
typedef struct {
    R2CIThread thread;
    R2CIConceptCheckpoint saved;
    R2CIConceptReview current;
    int checkpoint_changed,review_changed,candidate_missing;
} R2CIConceptContinuation;

/* A continuation selection owns the exact persisted thread and review
 * receipt observed at its start, not just their progress counters. */
typedef struct {
    unsigned char thread_digest[R2_CI_DIGEST_BYTES];
    R2CIConceptCheckpoint checkpoint;
} R2CIConceptSelectionBase;

static inline int r2_ci_concept_checkpoint_same(const R2CIConceptCheckpoint *a,
    const R2CIConceptCheckpoint *b)
{
    return a && b && a->thread==b->thread && a->version==b->version && a->candidate==b->candidate &&
        !memcmp(a->target.bytes,b->target.bytes,16) && !memcmp(a->journal.bytes,b->journal.bytes,16) &&
        !memcmp(a->digest,b->digest,R2_CI_DIGEST_BYTES);
}

static inline R2CIConceptSelectionBase r2_ci_concept_selection_base(const R2CIThread *thread,
    const R2CIConceptCheckpoint *checkpoint)
{
    R2CIConceptSelectionBase base={.checkpoint=*checkpoint};
    memcpy(base.thread_digest,thread->checkpoint_digest,sizeof(base.thread_digest));
    return base;
}

static inline int r2_ci_concept_selection_thread_same(const R2CIConceptSelectionBase *base,
    const R2CIThread *thread)
{
    return base && thread && base->checkpoint.thread>0 && thread->id==base->checkpoint.thread &&
        !memcmp(base->thread_digest,thread->checkpoint_digest,sizeof(base->thread_digest));
}

static inline int r2_ci_concept_selection_base_same(const R2CIConceptSelectionBase *base,
    const R2CIThread *thread,const R2CIConceptCheckpoint *checkpoint)
{
    return r2_ci_concept_selection_thread_same(base,thread) &&
        r2_ci_concept_checkpoint_same(&base->checkpoint,checkpoint);
}

static inline int r2_ci_concept_selection_bases_same(const R2CIConceptSelectionBase *a,
    const R2CIConceptSelectionBase *b)
{
    return a && b && a->checkpoint.thread>0 &&
        !memcmp(a->thread_digest,b->thread_digest,sizeof(a->thread_digest)) &&
        r2_ci_concept_checkpoint_same(&a->checkpoint,&b->checkpoint);
}

static inline int r2_ci_concept_thread_init(sqlite3 *work)
{
    if(!r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,"CREATE TABLE IF NOT EXISTS main.ci_concept_checkpoint("
        "thread INTEGER NOT NULL REFERENCES ci_thread(id),version INTEGER NOT NULL CHECK(version>0),"
        "candidate INTEGER NOT NULL CHECK(candidate>0),"
        "target BLOB NOT NULL CHECK(typeof(target)='blob' AND length(target)=16 AND target<>zeroblob(16)),"
        "journal BLOB NOT NULL CHECK(typeof(journal)='blob' AND length(journal)=16 AND journal<>zeroblob(16)),"
        "format INTEGER NOT NULL CHECK(format=1),"
        "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),"
        "PRIMARY KEY(thread,version));"
        "CREATE INDEX IF NOT EXISTS main.ci_concept_checkpoint_candidate ON ci_concept_checkpoint(candidate,target,journal,thread);",NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if(ok) ok=sqlite3_prepare_v2(work,"SELECT thread,version,candidate,target,journal,format,digest FROM main.ci_concept_checkpoint LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if(sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(work,ok);
}
static inline int r2_ci_concept_checkpoint_latest_tx(sqlite3 *work,int64_t thread,R2CIConceptCheckpoint *out)
{
    *out=(R2CIConceptCheckpoint){0};sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT version,candidate,target,journal,format,digest FROM main.ci_concept_checkpoint WHERE thread=?1 ORDER BY version DESC LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIConceptCheckpoint v={.thread=thread};
    if(found) {
        v.version=sqlite3_column_int64(st,0);v.candidate=sqlite3_column_int64(st,1);
        const void *t=sqlite3_column_type(st,2)==SQLITE_BLOB && sqlite3_column_bytes(st,2)==16?sqlite3_column_blob(st,2):NULL;
        const void *j=sqlite3_column_type(st,3)==SQLITE_BLOB && sqlite3_column_bytes(st,3)==16?sqlite3_column_blob(st,3):NULL;
        const void *d=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==32?sqlite3_column_blob(st,5):NULL;
        if(t && j && d && sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER &&
            sqlite3_column_type(st,4)==SQLITE_INTEGER && sqlite3_column_int64(st,4)==1 && v.version>0 && v.candidate>0) {
            memcpy(v.target.bytes,t,16);memcpy(v.journal.bytes,j,16);memcpy(v.digest,d,32);
            rc=r2_evidence_generation_valid(&v.target) && r2_evidence_generation_valid(&v.journal)?sqlite3_step(st):SQLITE_ERROR;
        } else rc=SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=v;
    return found;
}
static inline int r2_ci_concept_checkpoint_matches(const R2CIConceptCheckpoint *a,const R2CIConceptReview *b)
{
    return a->candidate==b->candidate && !memcmp(a->target.bytes,b->target.bytes,16) &&
        !memcmp(a->journal.bytes,b->journal.bytes,16) && !memcmp(a->digest,b->digest,32);
}

/* A review receipt and its thread are one checkpoint publication.
 * Verify both after every insertion and after optional metadata append. */
static inline int r2_ci_concept_checkpoint_saved_tx(sqlite3 *work,const R2CIThread *next,
    const R2CIConceptReview *current)
{
    if(!work || sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE ||
        !r2_ci_thread_valid(next) || next->id<=0 || !current || current->candidate<=0) return -1;
    R2CIThread saved={0};R2CIConceptCheckpoint receipt={0};
    return r2_ci_thread_load_tx(work,next->id,&saved)==1 && r2_ci_thread_equal(&saved,next) &&
        r2_ci_concept_checkpoint_latest_tx(work,next->id,&receipt)==1 &&
        receipt.version==next->version && r2_ci_concept_checkpoint_matches(&receipt,current)?0:-1;
}

/* Insert one review receipt in the caller-owned workspace transaction. */
static inline int r2_ci_concept_checkpoint_insert_tx(sqlite3 *work,const R2CIThread *next,
    const R2CIConceptReview *current)
{
    if(!work || sqlite3_get_autocommit(work) || !r2_ci_thread_valid(next) ||
        next->id<=0 || !current || current->candidate<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"INSERT INTO main.ci_concept_checkpoint(thread,version,candidate,target,journal,format,digest) VALUES(?1,?2,?3,?4,?5,1,?6);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,next->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,next->version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,current->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,current->target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,current->journal.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,current->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1;
    return ok?r2_ci_concept_checkpoint_saved_tx(work,next,current):-1;
}

/* Optional additional continuation metadata shares the checkpoint
 * transaction. Callback receives only the committed-version candidate,
 * and must not commit, roll back, invoke inference or touch other stores. */
typedef int (*R2CIConceptAppend)(sqlite3 *work,const R2CIThread *thread,
    const R2CIConceptReview *review,void *context);

/* Explicit continuation checkpoint for an already durable thread.
 * The caller supplies the expected checkpoint and updated note/stage/
 * dependencies, and the review it actually considered. Existing thread
 * CAS and dependency contracts remain authoritative. Only suspended or
 * waiting work may be saved by this interface; activation still uses the
 * native fresh-dependency path. No index transaction spans a workspace
 * write. Caller serializes the derived stores, so the saved review is
 * the observed snapshot, not a cross-database atomic source assertion.
 * New thread creation stays with r2_ci_thread_save; this API cannot
 * duplicate a thread after an interrupted response. */
static inline R2CIConceptResult r2_ci_concept_checkpoint_save_using(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,const R2CIConceptReview *expected,
    const R2CIConceptSelectionBase *base,R2CIThread *thread,R2CIConceptAppend append,void *append_context)
{
    R2CICoordinator actual={0};
    if(!binding || !expected || !r2_ci_thread_valid(thread) || thread->id<=0 ||
        (thread->state!=R2_CI_THREAD_SUSPENDED && thread->state!=R2_CI_THREAD_WAITING) ||
        thread->version==INT64_MAX || r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(binding,&actual) ||
        memcmp(thread->store.bytes,binding->workspace.bytes,16) ||
        memcmp(thread->target.bytes,binding->target.bytes,16) ||
        memcmp(expected->target.bytes,binding->target.bytes,16) ||
        memcmp(expected->journal.bytes,binding->journal.bytes,16)) return R2_CI_CONCEPT_ERROR;
    R2CIConceptReview current={0};int found=r2_ci_concept_review(index,expected->candidate,&current);
    if(found<0) return R2_CI_CONCEPT_ERROR;
    if(!found || !r2_ci_concept_same(expected,&current)) return R2_CI_CONCEPT_RETRY;
    if(sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_CONCEPT_ERROR;
    R2CIConceptCheckpoint old={0};found=r2_ci_concept_checkpoint_latest_tx(work,thread->id,&old);
    R2CIThread next=*thread,stored={0};
    int rc=found<0?-1:r2_ci_thread_load_tx(work,thread->id,&stored);
    R2CIConceptResult result=R2_CI_CONCEPT_ERROR;
    if(rc<0) goto finish;
    if(rc!=1 || stored.version!=thread->version ||
        (base && (!found || !r2_ci_concept_selection_base_same(base,&stored,&old) ||
                  !r2_ci_concept_selection_thread_same(base,thread)))) {result=R2_CI_CONCEPT_RETRY;goto finish;}
    if(found && (old.candidate!=expected->candidate || old.version>stored.version ||
        memcmp(old.target.bytes,binding->target.bytes,16) || memcmp(old.journal.bytes,binding->journal.bytes,16))) {
        result=R2_CI_CONCEPT_CONFLICT;goto finish;
    }
    rc=r2_ci_thread_save_tx(work,&next);
    if(rc) {result=rc==1?R2_CI_CONCEPT_RETRY:R2_CI_CONCEPT_ERROR;goto finish;}
    int ok=!r2_ci_concept_checkpoint_insert_tx(work,&next,&current);
    if(ok && append) ok=append(work,&next,&current,append_context)==0 &&
        !r2_ci_concept_checkpoint_saved_tx(work,&next,&current);
    if(ok) result=R2_CI_CONCEPT_OK;
finish:
    if(result!=R2_CI_CONCEPT_OK) {
        (void)r2_ci_finish(work,0);return result;
    }
    if(r2_ci_finish(work,1)) return R2_CI_CONCEPT_ERROR;
    *thread=next;return R2_CI_CONCEPT_OK;
}

/* The existing explicit checkpoint API does not require prior selection. */
static inline R2CIConceptResult r2_ci_concept_checkpoint_save_with(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,const R2CIConceptReview *expected,
    R2CIThread *thread,R2CIConceptAppend append,void *append_context)
{
    return r2_ci_concept_checkpoint_save_using(binding,work,queue,index,expected,NULL,thread,append,append_context);
}

/* Shared layout: the exact selected review, thread CAS, immutable
 * checkpoint and receipt append belong to the same write transaction.
 * The layout callback checks the physical/logical binding, not a
 * pre-update selection version which will intentionally change here.
 * The caller must roll back every non-OK result and publish the output
 * only after commit. No native reader is invoked in this transaction. */
static inline R2CIConceptResult r2_ci_concept_checkpoint_save_owned_tx(
    const R2CICoordinator *binding,sqlite3 *work,sqlite3 *index,const R2CIConceptReview *expected,
    const R2CIConceptCheckpoint *checkpoint,const R2CIThread *thread,
    R2CIIndexBinding layout,const void *layout_expected,const R2CIIndexTokens *projected,
    R2CIConceptAppend append,void *append_context,R2CIThread *out)
{
    if(!out || out==thread) return R2_CI_CONCEPT_ERROR;
    *out=(R2CIThread){0};
    if(!binding || !work || !index || !expected || !checkpoint || !layout ||
        sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index) ||
        (work==index?projected!=NULL:projected==NULL) || sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE ||
        !layout(index,layout_expected) || !r2_ci_thread_valid(thread) ||
        thread->id<=0 || thread->version==INT64_MAX ||
        (thread->state!=R2_CI_THREAD_SUSPENDED && thread->state!=R2_CI_THREAD_WAITING) ||
        checkpoint->thread!=thread->id || checkpoint->candidate!=expected->candidate ||
        memcmp(thread->store.bytes,binding->workspace.bytes,16) ||
        memcmp(thread->target.bytes,binding->target.bytes,16) ||
        memcmp(expected->target.bytes,binding->target.bytes,16) ||
        memcmp(expected->journal.bytes,binding->journal.bytes,16)) return R2_CI_CONCEPT_ERROR;
    R2CIConceptContinuation prior={0};
    /* Inline the persisted-half checks because this helper precedes
       the public continuation reader in the dependency order. */
    int n=r2_ci_concept_checkpoint_latest_tx(work,thread->id,&prior.saved);
    if(n<0) return R2_CI_CONCEPT_ERROR;
    if(!n) return R2_CI_CONCEPT_RETRY;
    n=r2_ci_thread_load_tx(work,thread->id,&prior.thread);
    if(n<0) return R2_CI_CONCEPT_ERROR;
    if(!n || prior.thread.version!=thread->version ||
        prior.thread.state>=R2_CI_THREAD_COMPLETED ||
        prior.saved.version>prior.thread.version ||
        prior.saved.version!=checkpoint->version ||
        prior.saved.candidate!=checkpoint->candidate ||
        memcmp(prior.saved.digest,checkpoint->digest,32)) return R2_CI_CONCEPT_RETRY;
    if(memcmp(prior.thread.store.bytes,binding->workspace.bytes,16) ||
        memcmp(prior.thread.target.bytes,binding->target.bytes,16) ||
        memcmp(prior.saved.target.bytes,binding->target.bytes,16) ||
        memcmp(prior.saved.journal.bytes,binding->journal.bytes,16) ||
        memcmp(checkpoint->target.bytes,binding->target.bytes,16) ||
        memcmp(checkpoint->journal.bytes,binding->journal.bytes,16))
        return R2_CI_CONCEPT_CONFLICT;
    R2CIConceptReview current={0};
    n=r2_ci_concept_review_owned_tx(index,expected->candidate,&current,layout,layout_expected,projected);
    if(n<0) return R2_CI_CONCEPT_ERROR;
    if(!n || !r2_ci_concept_same(expected,&current)) return R2_CI_CONCEPT_RETRY;
    R2CIThread next=*thread;
    n=r2_ci_thread_save_tx(work,&next);
    if(n) return n==1?R2_CI_CONCEPT_RETRY:R2_CI_CONCEPT_ERROR;
    if(r2_ci_concept_checkpoint_insert_tx(work,&next,&current) ||
        (append && append(work,&next,&current,append_context))) return R2_CI_CONCEPT_ERROR;
    R2CIConceptReview verified={0};
    if(r2_ci_concept_checkpoint_saved_tx(work,&next,&current) ||
        r2_ci_concept_review_owned_tx(index,current.candidate,&verified,layout,layout_expected,projected)!=1 ||
        !r2_ci_concept_same(&current,&verified) || !layout(index,layout_expected)) return R2_CI_CONCEPT_ERROR;
    *out=next;return R2_CI_CONCEPT_OK;
}

static inline R2CIConceptResult r2_ci_concept_checkpoint_save_shared_tx(
    const R2CICoordinator *binding,sqlite3 *db,const R2CIConceptReview *expected,
    const R2CIConceptCheckpoint *checkpoint,const R2CIThread *thread,
    R2CIIndexBinding layout,const void *layout_expected,
    R2CIConceptAppend append,void *append_context,R2CIThread *out)
{return r2_ci_concept_checkpoint_save_owned_tx(binding,db,db,expected,checkpoint,thread,layout,layout_expected,NULL,append,append_context,out);}

static inline R2CIConceptResult r2_ci_concept_checkpoint_save(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,const R2CIConceptReview *expected,R2CIThread *thread)
{
    return r2_ci_concept_checkpoint_save_with(binding,work,queue,index,expected,thread,NULL,NULL);
}

/* Initial selected concept continuation. Create the thread and its first
 * review together. Repeated selection finds the existing thread, including
 * a terminal one; it does not resurrect completed work or create a second
 * automatic thread. Existing explicitly created threads are not altered.
 * Caller chooses a real candidate, not a generated ID. */
/* Existing thread lookup and initial checkpoint creation share the
 * caller's validated workspace transaction. Existing terminal threads
 * remain terminal. No review is substituted or generated here. */
static inline R2CIConceptResult r2_ci_concept_thread_begin_tx(const R2CICoordinator *binding,
    sqlite3 *work,const R2CIConceptReview *current,R2CIThread *out)
{
    if(!out) return R2_CI_CONCEPT_ERROR;
    *out=(R2CIThread){0};
    if(!binding || !work || !current || current->candidate<=0 ||
        sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE ||
        memcmp(current->target.bytes,binding->target.bytes,16) ||
        memcmp(current->journal.bytes,binding->journal.bytes,16)) return R2_CI_CONCEPT_ERROR;
    R2CIThread t={.store=binding->workspace,.target=binding->target,.state=R2_CI_THREAD_SUSPENDED};
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT thread FROM main.ci_concept_checkpoint WHERE candidate=?1 AND target=?2 AND journal=?3 ORDER BY thread LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,current->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,current->target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,current->journal.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t existing=0;
    if(rc==SQLITE_ROW) {
        existing=sqlite3_column_int64(st,0);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && existing>0?sqlite3_step(st):SQLITE_ERROR;
    }
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(ok && existing) {
        R2CIConceptCheckpoint old={0};
        ok=r2_ci_thread_load_tx(work,existing,&t)==1 &&
            r2_ci_concept_checkpoint_latest_tx(work,existing,&old)==1 &&
            old.candidate==current->candidate && old.version<=t.version &&
            !memcmp(t.target.bytes,current->target.bytes,16) &&
            !memcmp(old.target.bytes,current->target.bytes,16) &&
            !memcmp(old.journal.bytes,current->journal.bytes,16);
    } else if(ok) ok=r2_ci_thread_save_tx(work,&t)==0 &&
        r2_ci_concept_checkpoint_insert_tx(work,&t,current)==0;
    if(!ok) return R2_CI_CONCEPT_ERROR;
    *out=t;return R2_CI_CONCEPT_OK;
}

static inline R2CIConceptResult r2_ci_concept_thread_begin(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,const R2CIConceptReview *expected,
    R2CIThread *out)
{
    if(!out) return R2_CI_CONCEPT_ERROR;
    *out=(R2CIThread){0};R2CICoordinator actual={0};
    if(!binding || !expected || expected->candidate<=0 ||
        r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(binding,&actual) ||
        memcmp(expected->target.bytes,binding->target.bytes,16) ||
        memcmp(expected->journal.bytes,binding->journal.bytes,16)) return R2_CI_CONCEPT_ERROR;
    R2CIConceptReview current={0};int n=r2_ci_concept_review(index,expected->candidate,&current);
    if(n<0) return R2_CI_CONCEPT_ERROR;
    if(!n || !r2_ci_concept_same(expected,&current)) return R2_CI_CONCEPT_RETRY;
    if(sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_CONCEPT_ERROR;
    R2CIThread t={0};
    R2CIConceptResult result=r2_ci_concept_thread_begin_tx(binding,work,&current,&t);
    if(r2_ci_finish(work,result==R2_CI_CONCEPT_OK)) return R2_CI_CONCEPT_ERROR;
    if(result==R2_CI_CONCEPT_OK) *out=t;
    return result;
}

/* Read the persisted half in the caller's snapshot. A changed thread
 * version is distinct from a changed candidate review. */
static inline int r2_ci_concept_continuation_work_tx(const R2CICoordinator *binding,
    sqlite3 *work,int64_t thread,R2CIConceptContinuation *v)
{
    int found=r2_ci_concept_checkpoint_latest_tx(work,thread,&v->saved);
    if(found!=1) return found;
    return r2_ci_thread_load_tx(work,thread,&v->thread)==1 && v->saved.version<=v->thread.version &&
        !memcmp(v->thread.store.bytes,binding->workspace.bytes,16) &&
        !memcmp(v->thread.target.bytes,binding->target.bytes,16) &&
        !memcmp(v->saved.target.bytes,binding->target.bytes,16) &&
        !memcmp(v->saved.journal.bytes,binding->journal.bytes,16)?1:-1;
}

static inline void r2_ci_concept_continuation_observed(R2CIConceptContinuation *v,int found)
{
    v->checkpoint_changed=v->saved.version!=v->thread.version;
    v->candidate_missing=!found;
    v->review_changed=!found || !r2_ci_concept_checkpoint_matches(&v->saved,&v->current);
}

/* Legacy workspace and index observations retain separate snapshots.
 * A terminal thread remains historical, never automatically resumed. */
static inline R2CIConceptResult r2_ci_concept_continuation(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t thread,R2CIConceptContinuation *out)
{
    if(!out) return R2_CI_CONCEPT_ERROR;
    *out=(R2CIConceptContinuation){0};R2CICoordinator actual={0};
    if(!binding || thread<=0 || r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(binding,&actual) ||
        sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_CONCEPT_ERROR;
    R2CIConceptContinuation v={0};
    int found=r2_ci_concept_continuation_work_tx(binding,work,thread,&v);
    if(r2_ci_finish(work,found>=0)) return R2_CI_CONCEPT_ERROR;
    if(!found) return R2_CI_CONCEPT_ABSENT;
    found=r2_ci_concept_review(index,v.saved.candidate,&v.current);
    if(found<0) return R2_CI_CONCEPT_ERROR;
    r2_ci_concept_continuation_observed(&v,found);
    *out=v;return R2_CI_CONCEPT_OK;
}

/* Bounded discovery of saved concept work. Include only nonterminal
 * threads; do not mistake a changed review for authorization to resume.
 * The page returns no old note or dependency payload. Each item is a
 * sequential observed review on legacy stores. A shared layout supplies
 * an explicit binding predicate and uses one read transaction. */
typedef struct {
    int64_t thread,version,candidate,reviewed_version,stage;
    R2CIThreadState state;
    int checkpoint_changed,review_changed,candidate_missing;
    R2CIMetaReview review;
} R2CIConceptCue;
typedef struct {
    R2EvidenceGeneration workspace,target;
    int64_t next_after;
    size_t count;
    int has_more;
    R2CIConceptCue items[R2_CI_THREAD_PAGE_MAX];
} R2CIConceptPage;
/* Original bounded ID discovery, usable in either owned or legacy snapshots. */
static inline int r2_ci_concept_page_ids(sqlite3 *work,int64_t after,int64_t through,size_t limit,
    int64_t ids[R2_CI_THREAD_PAGE_MAX+1],size_t *count)
{
    if(!work || !ids || !count || after<0 || through<after || !limit || limit>R2_CI_THREAD_PAGE_MAX) return -1;
    *count=0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT t.id FROM main.ci_thread t "
        "WHERE t.id>?1 AND t.id<=?2 AND t.state IN(1,2,3) "
        "AND EXISTS(SELECT 1 FROM main.ci_concept_checkpoint c WHERE c.thread=t.id) "
        "ORDER BY t.id LIMIT ?3;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,(int64_t)limit+1);
    size_t n=0;int64_t prev=after;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t id=sqlite3_column_int64(st,0);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=prev || id>through || n>=limit+1) {rc=SQLITE_ERROR;break;}
        ids[n++]=id;prev=id;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE)
        return -1;
    *count=n;return 0;
}

static inline int r2_ci_concept_page_observed_using(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t after,int64_t through,size_t limit,
    R2CIConceptPage *out,R2CIPageFault *fault,R2CIIndexBinding layout,const void *expected)
{
    if(fault) *fault=(R2CIPageFault){0};
    if(!out) return -1;
    *out=(R2CIConceptPage){0};
    R2CICoordinator actual={0};
    if(!binding || after<0 || through<after || !limit || limit>R2_CI_THREAD_PAGE_MAX) return -1;
    if(layout) {
        if(!work || work!=index || work!=queue || !sqlite3_get_autocommit(work) ||
            sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
        R2CIWorkspace snapshot={0};R2EvidenceGeneration qtarget={0};
        if(!layout(work,expected) || r2_ci_workspace_load_tx(work,&snapshot) ||
            r2_ci_queue_token_row(queue,&actual.queue,&qtarget) ||
            r2_ci_consolidation_token_row(index,&actual.target) ||
            r2_ci_delivery_token(index,&actual.journal)) return r2_ci_finish(work,0);
        actual.workspace=snapshot.store;
        if(!r2_ci_coordinator_same(binding,&actual) || memcmp(qtarget.bytes,actual.target.bytes,16))
            return r2_ci_finish(work,0);
    } else if(r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(binding,&actual)) return -1;
    int64_t ids[R2_CI_THREAD_PAGE_MAX+1]={0};size_t n=0;
    if(r2_ci_concept_page_ids(work,after,through,limit,ids,&n)) return layout?r2_ci_finish(work,0):-1;
    R2CIConceptPage p={.workspace=binding->workspace,.target=binding->target,.next_after=after};
    p.has_more=n>limit;p.count=p.has_more?limit:n;
    for(size_t i=0;i<p.count;i++) {
        R2CIConceptContinuation v={0};
        int found=0;
        if(layout) {
            if(r2_ci_concept_continuation_work_tx(binding,work,ids[i],&v)==1) {
                int n=r2_ci_concept_review_using_tx(index,v.saved.candidate,&v.current,layout,expected);
                found=n>=0;
                if(found) r2_ci_concept_continuation_observed(&v,n);
            }
        } else found=r2_ci_concept_continuation(binding,work,queue,index,ids[i],&v)==R2_CI_CONCEPT_OK;
        if(!found || v.thread.state>=R2_CI_THREAD_COMPLETED) {
            if(layout) (void)r2_ci_finish(work,0);
            if(fault && sqlite3_get_autocommit(work) && sqlite3_get_autocommit(queue) && sqlite3_get_autocommit(index))
                *fault=(R2CIPageFault){.id=ids[i],.before=i};
            return -1;
        }
        p.items[i]=(R2CIConceptCue){.thread=v.thread.id,.version=v.thread.version,
            .candidate=v.saved.candidate,.reviewed_version=v.saved.version,.stage=v.thread.stage,.state=v.thread.state,
            .checkpoint_changed=v.checkpoint_changed,.review_changed=v.review_changed,
            .candidate_missing=v.candidate_missing,.review=v.current.review};
        p.next_after=ids[i];
    }
    if(layout && r2_ci_finish(work,layout(work,expected))) return -1;
    *out=p;return 0;
}

static inline int r2_ci_concept_page_observed(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t after,int64_t through,size_t limit,
    R2CIConceptPage *out,R2CIPageFault *fault)
{return r2_ci_concept_page_observed_using(binding,work,queue,index,after,through,limit,out,fault,NULL,NULL);}

static inline int r2_ci_concept_page(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t after,int64_t through,size_t limit,
    R2CIConceptPage *out)
{
    return r2_ci_concept_page_observed(binding,work,queue,index,after,through,limit,out,NULL);
}
#endif
