#ifndef R2_CI_HISTORY_SCAN_H
#define R2_CI_HISTORY_SCAN_H
#include "r2_ci_candidate_history.h"
#include "r2_ci_coordinator.h"

/* Durable native-observation coverage in the existing cognitive cache.
 * Counts are classification ROWS observed over a sequence of reads,
 * not independent roots or a simultaneous global evidence review.
 * Never use this receipt to authorize learned-knowledge adoption. */
typedef struct {
    int64_t candidate,pass,after,through,visited,current,changed,unavailable,negative;
    int64_t first_negative,completed_at;
    int complete;
} R2CIHistoryScan;

static inline int r2_ci_history_scan_init(sqlite3 *work)
{
    if(!r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,
        "CREATE TABLE IF NOT EXISTS main.ci_history_scan("
        "candidate INTEGER PRIMARY KEY CHECK(candidate>0),"
        "target BLOB NOT NULL CHECK(typeof(target)='blob' AND length(target)=16),"
        "journal BLOB NOT NULL CHECK(typeof(journal)='blob' AND length(journal)=16),"
        "pass INTEGER NOT NULL CHECK(pass>0),cursor INTEGER NOT NULL CHECK(cursor>=0),"
        "through INTEGER NOT NULL CHECK(through>0 AND cursor<=through),"
        "visited INTEGER NOT NULL CHECK(visited>=0),"
        "current INTEGER NOT NULL CHECK(current>=0 AND current<=visited),"
        "changed INTEGER NOT NULL CHECK(changed>=0 AND changed<=visited-current),"
        "unavailable INTEGER NOT NULL CHECK(unavailable=visited-current-changed),"
        "negative INTEGER NOT NULL CHECK(negative>=0 AND negative<=current),"
        "first_negative INTEGER NOT NULL CHECK(first_negative>=0 AND first_negative<=cursor),"
        "complete INTEGER NOT NULL CHECK(complete IN(0,1)),completed_at INTEGER NOT NULL CHECK(completed_at>=0 AND (complete=1 OR completed_at=0)),"
        "CHECK((negative=0)=(first_negative=0)),CHECK((complete=1)=(cursor=through)));"
        "CREATE TABLE IF NOT EXISTS main.ci_history_completed("
        "candidate INTEGER PRIMARY KEY REFERENCES ci_history_scan(candidate),"
        "target BLOB NOT NULL,journal BLOB NOT NULL,pass INTEGER NOT NULL,cursor INTEGER NOT NULL,"
        "through INTEGER NOT NULL,visited INTEGER NOT NULL,current INTEGER NOT NULL,changed INTEGER NOT NULL,"
        "unavailable INTEGER NOT NULL,negative INTEGER NOT NULL,first_negative INTEGER NOT NULL,"
        "complete INTEGER NOT NULL CHECK(complete=1),completed_at INTEGER NOT NULL);",
        NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if(ok) ok=sqlite3_prepare_v2(work,
        "SELECT candidate,target,journal,pass,cursor,through,visited,current,changed,unavailable,negative,first_negative,complete,completed_at FROM main.ci_history_scan LIMIT 0;",
        -1,&st,NULL)==SQLITE_OK;
    if(sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(work,ok);
}
static inline int r2_ci_history_scan_valid(const R2CIHistoryScan *s)
{
    return s && s->candidate>0 && s->pass>0 && s->after>=0 && s->through>0 &&
        s->after<=s->through && s->visited>=0 && s->visited<=s->after &&
        s->current>=0 && s->current<=s->visited &&
        s->changed>=0 && s->changed<=s->visited-s->current &&
        s->unavailable==s->visited-s->current-s->changed &&
        s->negative>=0 && s->negative<=s->current &&
        s->first_negative>=0 && s->first_negative<=s->after &&
        (!s->negative)==(!s->first_negative) &&
        s->completed_at>=0 && (s->complete || !s->completed_at) &&
        (s->complete==0 || s->complete==1) && s->complete==(s->after==s->through);
}
/* 1 found, 0 absent, -1 invalid or mismatched destination. */
static inline int r2_ci_history_scan_read_kind(sqlite3 *work,const R2CICoordinator *b,
    int64_t candidate,int completed,R2CIHistoryScan *out)
{
    if(!out) return -1;
    *out=(R2CIHistoryScan){0};
    if(!work || !b || candidate<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        completed?"SELECT target,journal,pass,cursor,through,visited,current,changed,unavailable,negative,first_negative,complete,completed_at FROM main.ci_history_completed WHERE candidate=?1;":
        "SELECT target,journal,pass,cursor,through,visited,current,changed,unavailable,negative,first_negative,complete,completed_at FROM main.ci_history_scan WHERE candidate=?1;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIHistoryScan s={.candidate=candidate};
    if(found) {
        const void *t=sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==16?sqlite3_column_blob(st,0):NULL;
        const void *j=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
        int ok=t && j && !memcmp(t,b->target.bytes,16) && !memcmp(j,b->journal.bytes,16);
        for(int i=2;i<13;i++) if(sqlite3_column_type(st,i)!=SQLITE_INTEGER) ok=0;
        s.pass=sqlite3_column_int64(st,2);s.after=sqlite3_column_int64(st,3);
        s.through=sqlite3_column_int64(st,4);s.visited=sqlite3_column_int64(st,5);
        s.current=sqlite3_column_int64(st,6);s.changed=sqlite3_column_int64(st,7);
        s.unavailable=sqlite3_column_int64(st,8);s.negative=sqlite3_column_int64(st,9);
        s.first_negative=sqlite3_column_int64(st,10);
        int64_t complete=sqlite3_column_int64(st,11);s.complete=complete==1;
        s.completed_at=sqlite3_column_int64(st,12);
        rc=ok && (complete==0 || complete==1) && (!completed || s.complete) && r2_ci_history_scan_valid(&s)?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=s;
    return found;
}
static inline int r2_ci_history_scan_read(sqlite3 *work,const R2CICoordinator *b,
    int64_t candidate,R2CIHistoryScan *out)
{return r2_ci_history_scan_read_kind(work,b,candidate,0,out);}
static inline int r2_ci_history_completed_read(sqlite3 *work,const R2CICoordinator *b,
    int64_t candidate,R2CIHistoryScan *out)
{return r2_ci_history_scan_read_kind(work,b,candidate,1,out);}
static inline int r2_ci_history_scan_same(const R2CIHistoryScan *a,const R2CIHistoryScan *b)
{
    return a->candidate==b->candidate && a->pass==b->pass && a->after==b->after &&
        a->through==b->through && a->visited==b->visited && a->current==b->current &&
        a->changed==b->changed && a->unavailable==b->unavailable &&
        a->negative==b->negative && a->first_negative==b->first_negative && a->complete==b->complete &&
        a->completed_at==b->completed_at;
}

/* Compare-and-set a durable progress receipt. A completed pass stays
 * readable until the owner explicitly starts another pass. No cache
 * transaction spans native owner reads or an index transaction. */
static inline int r2_ci_history_scan_write_tx(sqlite3 *work,const R2CICoordinator *b,
    const R2CIHistoryScan *expected,const R2CIHistoryScan *next)
{
    if(!work || !b || !r2_ci_history_scan_valid(next) ||
        sqlite3_get_autocommit(work) || sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE) return -1;
    R2CIHistoryScan old={0};
    int found=r2_ci_history_scan_read(work,b,next->candidate,&old);
    if(found<0) return -1;
    if(expected?(found!=1 || !r2_ci_history_scan_same(expected,&old)):found!=0) {
        return 1;
    }
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_history_scan(candidate,target,journal,pass,cursor,through,visited,current,changed,unavailable,negative,first_negative,complete,completed_at)"
        " VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14)"
        " ON CONFLICT(candidate) DO UPDATE SET pass=excluded.pass,cursor=excluded.cursor,through=excluded.through,"
        "visited=excluded.visited,current=excluded.current,changed=excluded.changed,unavailable=excluded.unavailable,"
        "negative=excluded.negative,first_negative=excluded.first_negative,complete=excluded.complete,completed_at=excluded.completed_at;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,next->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,b->target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,b->journal.bytes,16,SQLITE_TRANSIENT);
    const int64_t values[]={next->pass,next->after,next->through,next->visited,next->current,next->changed,
        next->unavailable,next->negative,next->first_negative,next->complete,next->completed_at};
    for(int i=0;rc==SQLITE_OK && i<11;i++) rc=sqlite3_bind_int64(st,4+i,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1;
    R2CIHistoryScan saved={0};
    if(ok) ok=r2_ci_history_scan_read(work,b,next->candidate,&saved)==1 && r2_ci_history_scan_same(&saved,next);
    if(ok && next->complete) {
        st=NULL;
        rc=sqlite3_prepare_v2(work,
            "INSERT INTO main.ci_history_completed SELECT * FROM main.ci_history_scan WHERE candidate=?1 "
            "ON CONFLICT(candidate) DO UPDATE SET pass=excluded.pass,cursor=excluded.cursor,through=excluded.through,"
            "visited=excluded.visited,current=excluded.current,changed=excluded.changed,unavailable=excluded.unavailable,"
            "negative=excluded.negative,first_negative=excluded.first_negative,complete=excluded.complete,completed_at=excluded.completed_at;",
            -1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,next->candidate);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1;
        if(ok) ok=r2_ci_history_completed_read(work,b,next->candidate,&saved)==1 && r2_ci_history_scan_same(&saved,next);
    }
    return ok?0:-1;
}

static inline int r2_ci_history_scan_write(sqlite3 *work,const R2CICoordinator *b,
    const R2CIHistoryScan *expected,const R2CIHistoryScan *next)
{
    if(!work || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int rc=r2_ci_history_scan_write_tx(work,b,expected,next);
    if(rc) {
        if(sqlite3_exec(work,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
        return rc;
    }
    return r2_ci_finish(work,1);
}

/* Get current ledger boundary without counting its whole history. */
static inline int r2_ci_history_scan_boundary(sqlite3 *index,int64_t candidate,int64_t *before,int64_t *through)
{
    if(!sqlite3_get_autocommit(index) || sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=!r2_ci_candidate_window_tx(index,candidate,before,through);
    return r2_ci_finish(index,ok);
}

/* 0 current, 1 changed/missing, 2 unavailable, 3 competing observation,
 * -1 error. Source receipt is the original classified revision. Probe
 * and refresh its actual owner through the existing registry. */
static inline int r2_ci_history_scan_source_using(sqlite3 *index,const R2CIRevision *expected,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *context)
{
    R2CIRegistryOwner owner={0};
    int rc=r2_ci_registry_probe_using(index,expected->key.owner,read,source,layout,context,NULL,NULL,&owner);
    if(rc) return rc<0?-1:3;
    if(owner.status!=R2_CI_RESOLVED) return 2;
    if(memcmp(owner.last_generation.bytes,expected->key.generation.bytes,16)) return 2;
    R2CIRevision now={0};R2EvidenceScopedPage p={0};
    rc=r2_ci_revision_refresh_using(index,&expected->key,read,source,layout,context,NULL,NULL,&now,&p);
    r2_evidence_scoped_release(&p);
    if(rc) return rc<0?-1:3;
    if(now.status==R2_CI_MISSING) return 1;
    if(now.status!=R2_CI_RESOLVED) return 2;
    return r2_ci_revision_matches(expected,&now)?0:1;
}

static inline int r2_ci_history_scan_source(sqlite3 *index,const R2CIRevision *expected,
    R2CISourceReader read,void *source)
{return r2_ci_history_scan_source_using(index,expected,read,source,NULL,NULL);}

typedef enum {
    R2_CI_HISTORY_ERROR=-1,R2_CI_HISTORY_IDLE=0,R2_CI_HISTORY_PROGRESS,
    R2_CI_HISTORY_COMPLETE,R2_CI_HISTORY_RETRY,R2_CI_HISTORY_YIELDED
} R2CIHistoryResult;

/* One classification per unit, at most two distinct source identities.
 * For a completed pass, restart only if the caller requests a repeat
 * or newer classifications exist. An append cannot move an unfinished
 * pass's upper boundary. An unavailable source is an explicit attempted
 * row, not a current observation; a later pass can reconsider it.
 * On cache commit failure the cursor stays put and replay is idempotent
 * with respect to coverage counters. Registry observations may advance. */
static inline R2CIHistoryResult r2_ci_history_scan_step(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t candidate,int64_t now,int repeat,
    R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,R2CIHistoryScan *out)
{
    if(!out) return R2_CI_HISTORY_ERROR;
    *out=(R2CIHistoryScan){0};
    if(!binding || !read || candidate<=0 || now<0 || (repeat!=0 && repeat!=1)) return R2_CI_HISTORY_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_HISTORY_YIELDED;
    R2CICoordinator actual={0};
    if(r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(binding,&actual))
        return R2_CI_HISTORY_ERROR;
    R2CIHistoryScan old={0};
    int found=r2_ci_history_scan_read(work,binding,candidate,&old);
    if(found<0) return R2_CI_HISTORY_ERROR;
    int64_t before=0,through=0;
    if(r2_ci_history_scan_boundary(index,candidate,&before,&through)) return R2_CI_HISTORY_ERROR;
    if(found && through<old.through) return R2_CI_HISTORY_ERROR;
    if(!found || old.complete) {
        if(!before || (found && through==old.through && !repeat)) {
            if(found) *out=old;
            return R2_CI_HISTORY_IDLE;
        }
        if(found && old.pass==INT64_MAX) return R2_CI_HISTORY_ERROR;
        R2CIHistoryScan next={.candidate=candidate,.pass=found?old.pass+1:1,.through=through};
        int rc=r2_ci_history_scan_write(work,binding,found?&old:NULL,&next);
        if(rc) return rc<0?R2_CI_HISTORY_ERROR:R2_CI_HISTORY_RETRY;
        *out=next;return R2_CI_HISTORY_PROGRESS;
    }
    R2CIHistoryPage p={0};
    if(r2_ci_candidate_history_page(index,candidate,old.after,old.through,1,&p)!=1 ||
        p.count!=1 || p.next_after<=old.after || p.next_after>old.through ||
        (!p.has_more && p.next_after!=old.through) || (p.has_more && p.next_after==old.through))
        return R2_CI_HISTORY_ERROR;
    const R2CIHistoryRow *row=&p.rows[0];
    int a=r2_ci_history_scan_source(index,&row->lineage.evidence,read,source);
    if(a<0) return R2_CI_HISTORY_ERROR;
    if(a==3) return R2_CI_HISTORY_RETRY;
    int b=a;
    if(!r2_evidence_key_equal(&row->lineage.evidence.key,&row->lineage.root.key)) {
        if(yield && yield(yield_ctx)) return R2_CI_HISTORY_YIELDED;
        b=r2_ci_history_scan_source(index,&row->lineage.root,read,source);
        if(b<0) return R2_CI_HISTORY_ERROR;
        if(b==3) return R2_CI_HISTORY_RETRY;
    }
    R2CIHistoryScan next=old;next.after=p.next_after;next.visited++;
    if(a==2 || b==2) next.unavailable++;
    else if(a==1 || b==1) next.changed++;
    else {
        next.current++;
        if(row->polarity<0) {
            next.negative++;
            if(!next.first_negative) next.first_negative=row->id;
        }
    }
    next.complete=next.after==next.through;
    if(next.complete) next.completed_at=now;
    int rc=r2_ci_history_scan_write(work,binding,&old,&next);
    if(rc) return rc<0?R2_CI_HISTORY_ERROR:R2_CI_HISTORY_RETRY;
    *out=next;return next.complete?R2_CI_HISTORY_COMPLETE:R2_CI_HISTORY_PROGRESS;
}
#endif
