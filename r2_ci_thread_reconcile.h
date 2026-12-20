#ifndef R2_CI_THREAD_RECONCILE_H
#define R2_CI_THREAD_RECONCILE_H

#include "r2_ci_thread.h"
#include "r2_ci_page_fault.h"

/* Optional owner-wide lookup index. Exact lookup uses the existing source
 * index. This is derived metadata in the workspace, not a second registry. */
static inline int r2_ci_thread_reconcile_init(sqlite3 *db)
{
    if (!r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,"CREATE INDEX IF NOT EXISTS main.ci_thread_dep_owner ON ci_thread_dep(owner,thread,generation,native_id);",NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}

/* Discover unfinished dependents of an exact native key, or all keys for
 * an owner when key is NULL (e.g. a changed database generation). A thread
 * appears once even when it depends on several keys from that owner.
 * Each page is a separate snapshot; no completeness claim across changes. */
static inline int r2_ci_thread_dependents_tx(sqlite3 *db,R2EvidenceOwner owner,const R2EvidenceKey *key,
    int64_t after,int64_t through,size_t limit,R2CIThreadPage *out,R2CIPageFault *fault)
{
    if (fault) *fault=(R2CIPageFault){0};
    if (!out) return -1;
    *out=(R2CIThreadPage){0};
    if (!r2_ci_registry_caps(owner) || (key && (!r2_evidence_key_valid(key) || key->owner!=owner)) ||
        after<0 || through<after || !limit || limit>R2_CI_THREAD_PAGE_MAX ||
        !db || sqlite3_get_autocommit(db)) return -1;
    const char *sql=key?
        "SELECT d.thread FROM main.ci_thread_dep d JOIN main.ci_thread t ON t.id=d.thread WHERE d.owner=?1 AND d.thread>?2 AND d.thread<=?3 AND d.generation=?5 AND d.native_id=?6 AND t.state IN(1,2,3) ORDER BY d.thread LIMIT ?4;":
        "SELECT DISTINCT d.thread FROM main.ci_thread_dep d JOIN main.ci_thread t ON t.id=d.thread WHERE d.owner=?1 AND d.thread>?2 AND d.thread<=?3 AND t.state IN(1,2,3) ORDER BY d.thread LIMIT ?4;";
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,owner);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,after);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,through);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,(int64_t)limit+1);
    if (rc==SQLITE_OK && key) rc=sqlite3_bind_blob(st,5,key->generation.bytes,16,SQLITE_TRANSIENT);
    if (rc==SQLITE_OK && key) rc=sqlite3_bind_int64(st,6,key->id);
    R2CIThreadPage p={.next_after=after};R2CIPageFault local={0};
    if (rc==SQLITE_OK) while ((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t id=sqlite3_column_int64(st,0);
        if (sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=p.next_after || id>through) {rc=SQLITE_ERROR;break;}
        if (p.count==limit) {p.has_more=1;rc=SQLITE_DONE;break;}
        R2CIThread *t=&p.items[p.count];
        if (r2_ci_thread_load_tx(db,id,t)!=1 || t->state>=R2_CI_THREAD_COMPLETED) {local=(R2CIPageFault){.id=id,.before=p.count};rc=SQLITE_ERROR;break;}
        int match=0;
        for (size_t i=0;i<t->count;i++) if (t->deps[i].key.owner==owner && (!key || r2_evidence_key_equal(&t->deps[i].key,key))) match=1;
        if (!match) {local=(R2CIPageFault){.id=id,.before=p.count};rc=SQLITE_ERROR;break;}
        p.count++;p.next_after=id;
    }
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(!ok) {
        if(fault) *fault=local;
        return -1;
    }
    *out=p;return 0;
}

/* The change-journal cursor also advances across bounded, examined
 * terminal dependencies. Other dependency readers still page by
 * eligible results and keep their original interface. */
static inline int r2_ci_thread_delivery_page_tx(sqlite3 *db,R2EvidenceOwner owner,const R2EvidenceKey *key,
    int64_t after,int64_t through,R2CIThreadPage *page,R2CIPageFault *fault)
{
    if(fault) *fault=(R2CIPageFault){0};
    if(!page) return -1;
    *page=(R2CIThreadPage){0};
    if(!db || sqlite3_get_autocommit(db) || after<0 || through<after ||
        !r2_ci_registry_caps(owner) || (key && (!r2_evidence_key_valid(key) || key->owner!=owner))) return -1;
    /* Bound examined dependency identities before filtering terminal
     * threads. Joining the eligible states before LIMIT can instead
     * walk an arbitrarily long prefix of old dependencies. */
    const char *sql=key?
        "SELECT d.thread,EXISTS(SELECT 1 FROM main.ci_thread WHERE id=d.thread AND state IN(1,2,3)) "
        "FROM main.ci_thread_dep d INDEXED BY ci_thread_dep_source "
        "WHERE d.generation=?5 AND d.owner=?3 AND d.native_id=?6 AND d.thread>?1 AND d.thread<=?2 "
        "ORDER BY d.thread LIMIT ?4;":
        "SELECT page.thread,EXISTS(SELECT 1 FROM main.ci_thread WHERE id=page.thread AND state IN(1,2,3)) FROM ("
        "SELECT DISTINCT thread FROM main.ci_thread_dep INDEXED BY ci_thread_dep_owner "
        "WHERE owner=?3 AND thread>?1 AND thread<=?2 ORDER BY thread LIMIT ?4"
        ") page ORDER BY page.thread;";
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_ERROR) {
        /* Preserve the original reader for older workspace schemas
         * without the ordinary source or owner index. */
        if(sqlite3_finalize(st)!=SQLITE_OK) return -1;
        return r2_ci_thread_dependents_tx(db,owner,key,after,through,1,page,fault);
    }
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,owner);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,4,R2_CI_THREAD_PAGE_MAX+1);
    if(rc==SQLITE_OK && key) rc=sqlite3_bind_blob(st,5,key->generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK && key) rc=sqlite3_bind_int64(st,6,key->id);
    int64_t frontier=after,selected=0;
    size_t visited=0;int more=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t thread=sqlite3_column_int64(st,0);int eligible=sqlite3_column_int(st,1);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || thread<=frontier || thread>through) {
            if(fault) fault->id=thread;
            rc=SQLITE_ERROR;break;
        }
        if(visited==R2_CI_THREAD_PAGE_MAX || (selected && eligible)) {
            more=1;rc=SQLITE_DONE;break;
        }
        frontier=thread;visited++;
        if(eligible) selected=thread;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *page=(R2CIThreadPage){.next_after=frontier,.has_more=more};
    if(!selected) return 0;
    R2CIThread *thread=&page->items[0];
    if(r2_ci_thread_load_tx(db,selected,thread)!=1 || thread->state>=R2_CI_THREAD_COMPLETED) {
        if(fault) fault->id=selected;
        return -1;
    }
    for(size_t i=0;i<thread->count;i++) {
        const R2EvidenceKey *dependency=&thread->deps[i].key;
        if(dependency->owner==owner && (!key || r2_evidence_key_equal(dependency,key))) {
            page->count=1;return 0;
        }
    }
    if(fault) fault->id=selected;
    return -1;
}

static inline int r2_ci_thread_dependents_read(sqlite3 *db,R2EvidenceOwner owner,const R2EvidenceKey *key,
    int64_t after,int64_t through,size_t limit,int delivery,R2CIThreadPage *out,R2CIPageFault *fault)
{
    if(fault) *fault=(R2CIPageFault){0};
    if(!out) return -1;
    *out=(R2CIThreadPage){0};
    if(!r2_ci_registry_caps(owner) || (key && (!r2_evidence_key_valid(key) || key->owner!=owner)) ||
        after<0 || through<after || !limit || limit>R2_CI_THREAD_PAGE_MAX ||
        !r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIThreadPage page={0};R2CIPageFault local={0};
    int n=delivery?r2_ci_thread_delivery_page_tx(db,owner,key,after,through,&page,&local):
        r2_ci_thread_dependents_tx(db,owner,key,after,through,limit,&page,&local);
    if(r2_ci_finish(db,!n)) {
        if(fault && sqlite3_get_autocommit(db)) *fault=local;
        return -1;
    }
    *out=page;return 0;
}

static inline int r2_ci_thread_dependents_observed(sqlite3 *db,R2EvidenceOwner owner,const R2EvidenceKey *key,
    int64_t after,int64_t through,size_t limit,R2CIThreadPage *out,R2CIPageFault *fault)
{return r2_ci_thread_dependents_read(db,owner,key,after,through,limit,0,out,fault);}

static inline int r2_ci_thread_dependents(sqlite3 *db,R2EvidenceOwner owner,const R2EvidenceKey *key,
    int64_t after,int64_t through,size_t limit,R2CIThreadPage *out)
{
    return r2_ci_thread_dependents_observed(db,owner,key,after,through,limit,out,NULL);
}

typedef struct {
    size_t count,unresolved;
    R2CIResolution status[R2_CI_THREAD_DEPS];
} R2CIThreadReview;

/* Registry snapshot only, not a live read. Check destination identity in
 * that same snapshot. INVALID includes changed revision or invalid metadata. */
static inline int r2_ci_thread_review_using_tx(sqlite3 *index,const R2CIThread *t,R2CIIndexBinding layout,
    const void *expected,R2CIThreadReview *out)
{
    if (!out) return -1;
    *out=(R2CIThreadReview){0};
    if (!r2_ci_thread_valid(t) || t->id<=0 || !index || sqlite3_get_autocommit(index)) return -1;
    R2EvidenceGeneration target={0};
    int ok=(!layout || layout(index,expected)) &&
        (layout?r2_ci_consolidation_token_row(index,&target):r2_ci_consolidation_token(index,&target))==0 &&
        !memcmp(target.bytes,t->target.bytes,16);
    R2CIThreadReview v={.count=t->count};
    if (ok) for (size_t i=0;i<t->count;i++) {
        v.status[i]=r2_ci_registry_dependency_tx(index,&t->deps[i]);
        if (v.status[i]!=R2_CI_RESOLVED) v.unresolved++;
    }
    if(!ok) return -1;
    *out=v;return 0;
}

static inline int r2_ci_thread_review(sqlite3 *index,const R2CIThread *t,R2CIThreadReview *out)
{
    if(!out) return -1;
    *out=(R2CIThreadReview){0};
    if(!r2_ci_thread_valid(t) || t->id<=0 || !index || !sqlite3_get_autocommit(index) ||
        sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIThreadReview v={0};
    int ok=!r2_ci_thread_review_using_tx(index,t,NULL,NULL,&v);
    if(r2_ci_finish(index,ok)) return -1;
    *out=v;return 0;
}

typedef enum {R2_CI_RECONCILE_ERROR=-1,R2_CI_RECONCILE_UNCHANGED=0,
    R2_CI_RECONCILE_WAITING,R2_CI_RECONCILE_RETRY} R2CIThreadReconcile;

/* Explicitly reconcile one discovered checkpoint. Only a recorded ACTIVE
 * thread with unresolved dependencies transitions to WAITING. Suspended,
 * waiting and terminal threads are not automatically resumed or modified.
 * Preserve note, stage and dependency receipts. The existing checkpoint
 * version check prevents overwriting a competing edit. No locks span the
 * independent index/workspace snapshots. Caller serializes live workers;
 * this is not cancellation or authorization to execute an action. */
static inline R2CIThreadReconcile r2_ci_thread_reconcile(sqlite3 *db,sqlite3 *index,
    const R2CIThread *expected,R2CIThread *out,R2CIThreadReview *review)
{
    if (!out || !review || expected==out) return R2_CI_RECONCILE_ERROR;
    *out=(R2CIThread){0};*review=(R2CIThreadReview){0};
    if (!r2_ci_thread_valid(expected) || expected->id<=0) return R2_CI_RECONCILE_ERROR;
    R2CIThread current={0};int rc=r2_ci_thread_load(db,expected->id,&current);
    if (rc<0) return R2_CI_RECONCILE_ERROR;
    if (!rc || !r2_ci_thread_equal(expected,&current)) return R2_CI_RECONCILE_RETRY;
    R2CIThreadReview v={0};
    if (r2_ci_thread_review(index,&current,&v)) return R2_CI_RECONCILE_ERROR;
    if (current.state!=R2_CI_THREAD_ACTIVE || !v.unresolved) {
        *out=current;*review=v;return R2_CI_RECONCILE_UNCHANGED;
    }
    current.state=R2_CI_THREAD_WAITING;
    rc=r2_ci_thread_save(db,index,&current,NULL,NULL);
    if (rc) return rc==1?R2_CI_RECONCILE_RETRY:R2_CI_RECONCILE_ERROR;
    *out=current;*review=v;return R2_CI_RECONCILE_WAITING;
}


/* Shared-layout reconciliation operates on the exact thread and index
 * snapshot owned by the caller. The WAITING-only rule is unchanged.
 * It never promotes a thread or accesses native sources. */
static inline R2CIThreadReconcile r2_ci_thread_reconcile_using_tx(sqlite3 *db,R2CIIndexBinding layout,
    const void *binding,const R2CIThread *expected,R2CIThread *out,R2CIThreadReview *review)
{
    if(!out || !review || expected==out) return R2_CI_RECONCILE_ERROR;
    *out=(R2CIThread){0};*review=(R2CIThreadReview){0};
    if(!db || !layout || sqlite3_get_autocommit(db) ||
        sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE || !layout(db,binding) ||
        !r2_ci_thread_valid(expected) || expected->id<=0) return R2_CI_RECONCILE_ERROR;
    R2CIThread current={0};int rc=r2_ci_thread_load_tx(db,expected->id,&current);
    if(rc<0) return R2_CI_RECONCILE_ERROR;
    if(!rc || !r2_ci_thread_equal(expected,&current)) return R2_CI_RECONCILE_RETRY;
    R2CIThreadReview v={0};
    if(r2_ci_thread_review_using_tx(db,&current,layout,binding,&v)) return R2_CI_RECONCILE_ERROR;
    if(current.state!=R2_CI_THREAD_ACTIVE || !v.unresolved) {
        *out=current;*review=v;return R2_CI_RECONCILE_UNCHANGED;
    }
    current.state=R2_CI_THREAD_WAITING;
    rc=r2_ci_thread_save_tx(db,&current);
    if(rc) return rc==1?R2_CI_RECONCILE_RETRY:R2_CI_RECONCILE_ERROR;
    *out=current;*review=v;return R2_CI_RECONCILE_WAITING;
}

#endif
