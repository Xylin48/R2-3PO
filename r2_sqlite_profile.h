#ifndef R2_SQLITE_PROFILE_H
#define R2_SQLITE_PROFILE_H
#include <sqlite3.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Opt-in connection-local metrics. Caller owns/serializes the connection
 * and leaves no live statements at finish. No payload or SQL is logged.
 * PROFILE durations are approximate elapsed statement time, not lock wait.
 * FULLSCAN_STEP is a SQLite scan counter, not a count of all source rows.
 * Readonly ROW events count actual emitted result rows, not physical rows visited.
 * Explicit transaction spans start at the PROFILE observation of the
 * autocommit-off transition and end at the observed autocommit-on
 * transition (commit or rollback). Exclude implicit transactions and
 * partial intervals; BEGIN statement duration is not internal lock wait.
 * We reset only statement diagnostic counters, not database state. */
typedef struct {
    uint64_t statements,readonly_statements,elapsed_ns,vm_steps,fullscan_steps,sorts,readonly_rows;
    int valid,cache_valid;
    int transaction_valid,transaction_open_start,transaction_open_end;
    uint64_t transaction_spans,transaction_partial_ends,transaction_total_ns,transaction_max_ns;
    uint64_t transaction_begin_statement_ns;
    int64_t cache[4],cache_bytes;
} R2SQLiteProfileReport;
typedef struct {
    sqlite3 *db;
    int requested,attached,cache_start[4];
    int transaction_open,transaction_started;
    uint64_t transaction_start_ns;
    R2SQLiteProfileReport report;
} R2SQLiteProfile;
static const int r2_sqlite_profile_cache_ops[]={SQLITE_DBSTATUS_CACHE_HIT,SQLITE_DBSTATUS_CACHE_MISS,
    SQLITE_DBSTATUS_CACHE_WRITE,SQLITE_DBSTATUS_CACHE_SPILL};

static inline int r2_sqlite_profile_requested(void)
{
    const char *value=getenv("R2_SQLITE_PROFILE");
    return value && !strcmp(value,"1");
}
static inline int r2_sqlite_profile_cache(sqlite3 *db,int values[4])
{
    int high=0;
    for(size_t i=0;i<4;i++)
        if(sqlite3_db_status(db,r2_sqlite_profile_cache_ops[i],&values[i],&high,0)!=SQLITE_OK ||
            values[i]<0) return -1;
    return 0;
}
static inline int r2_sqlite_profile_monotonic(uint64_t *ns)
{
    struct timespec now;
    if(clock_gettime(CLOCK_MONOTONIC,&now) || now.tv_sec<0 || now.tv_nsec<0 ||
        now.tv_nsec>=1000000000L || (uint64_t)now.tv_sec>(UINT64_MAX-(uint64_t)now.tv_nsec)/1000000000ULL)
        return -1;
    *ns=(uint64_t)now.tv_sec*1000000000ULL+(uint64_t)now.tv_nsec;
    return 0;
}

static inline void r2_sqlite_profile_transaction(R2SQLiteProfile *p,sqlite3_int64 statement_ns)
{
    R2SQLiteProfileReport *v=&p->report;
    int open=!sqlite3_get_autocommit(p->db);
    if(open==p->transaction_open) return;
    p->transaction_open=open;
    if(!v->transaction_valid) return;
    uint64_t now=0;
    if(r2_sqlite_profile_monotonic(&now)) {v->transaction_valid=0;return;}
    if(open) {
        if(statement_ns<0 || UINT64_MAX-v->transaction_begin_statement_ns<(uint64_t)statement_ns) {
            v->transaction_valid=0;return;
        }
        p->transaction_started=1;p->transaction_start_ns=now;
        v->transaction_begin_statement_ns+=(uint64_t)statement_ns;
    } else if(p->transaction_started) {
        if(now<p->transaction_start_ns || UINT64_MAX-v->transaction_total_ns<now-p->transaction_start_ns ||
            v->transaction_spans==UINT64_MAX) {v->transaction_valid=0;return;}
        uint64_t span=now-p->transaction_start_ns;
        v->transaction_spans++;v->transaction_total_ns+=span;
        if(span>v->transaction_max_ns) v->transaction_max_ns=span;
        p->transaction_started=0;
    } else {
        if(v->transaction_partial_ends==UINT64_MAX) {v->transaction_valid=0;return;}
        v->transaction_partial_ends++;
    }
}

static inline int r2_sqlite_profile_callback(unsigned event,void *context,void *statement,void *elapsed)
{
    R2SQLiteProfile *p=context;
    if(event==SQLITE_TRACE_ROW && statement) {
        if(sqlite3_stmt_readonly(statement)) p->report.readonly_rows++;
        return 0;
    }
    if(event!=SQLITE_TRACE_PROFILE || !statement || !elapsed) return 0;
    sqlite3_stmt *st=statement;
    R2SQLiteProfileReport *v=&p->report;
    sqlite3_int64 ns=*(sqlite3_int64 *)elapsed;
    r2_sqlite_profile_transaction(p,ns);
    int vm=sqlite3_stmt_status(st,SQLITE_STMTSTATUS_VM_STEP,1);
    int scan=sqlite3_stmt_status(st,SQLITE_STMTSTATUS_FULLSCAN_STEP,1);
    int sorts=sqlite3_stmt_status(st,SQLITE_STMTSTATUS_SORT,1);
    v->statements++;
    v->readonly_statements+=sqlite3_stmt_readonly(st)!=0;
    if(ns<0 || vm<0 || scan<0 || sorts<0) v->valid=0;
    else {
        v->elapsed_ns+=(uint64_t)ns;v->vm_steps+=(uint64_t)vm;
        v->fullscan_steps+=(uint64_t)scan;v->sorts+=(uint64_t)sorts;
    }
    return 0;
}
static inline void r2_sqlite_profile_begin(R2SQLiteProfile *p,sqlite3 *db,int enabled)
{
    *p=(R2SQLiteProfile){0};
    if(!enabled) return;
    p->requested=1;p->db=db;
    if(!db) return;
    p->report.cache_valid=!r2_sqlite_profile_cache(db,p->cache_start);
    p->transaction_open=p->report.transaction_open_start=!sqlite3_get_autocommit(db);
    p->attached=sqlite3_trace_v2(db,SQLITE_TRACE_PROFILE|SQLITE_TRACE_ROW,r2_sqlite_profile_callback,p)==SQLITE_OK;
    p->report.valid=p->report.transaction_valid=p->attached;
}
static inline int r2_sqlite_profile_finish(R2SQLiteProfile *p,R2SQLiteProfileReport *out)
{
    if(!p->requested) return 0;
    if(p->attached && sqlite3_trace_v2(p->db,0,NULL,NULL)!=SQLITE_OK) p->report.valid=0;
    int end[4]={0},bytes=0,high=0;
    R2SQLiteProfileReport v=p->report;
    if(p->db) {
        v.transaction_open_end=!sqlite3_get_autocommit(p->db);
        if(v.transaction_open_end!=p->transaction_open || !v.valid) v.transaction_valid=0;
    }
    v.cache_valid=p->db && v.cache_valid && !r2_sqlite_profile_cache(p->db,end) &&
        sqlite3_db_status(p->db,SQLITE_DBSTATUS_CACHE_USED,&bytes,&high,0)==SQLITE_OK && bytes>=0;
    for(size_t i=0;v.cache_valid && i<4;i++)
        if(end[i]<p->cache_start[i]) v.cache_valid=0;
    for(size_t i=0;i<4;i++) v.cache[i]=v.cache_valid?(int64_t)end[i]-p->cache_start[i]:-1;
    v.cache_bytes=v.cache_valid?bytes:-1;
    *out=v;*p=(R2SQLiteProfile){0};return 1;
}
static inline void r2_sqlite_profile_emit(R2SQLiteProfile *p,const char *role)
{
    R2SQLiteProfileReport v={0};
    if(!r2_sqlite_profile_finish(p,&v)) return;
    fprintf(stderr,"[R2 SQLite Profile] role=%s valid=%d cache_valid=%d statements=%" PRIu64
        " readonly=%" PRIu64 " elapsed_ns=%" PRIu64 " vm_steps=%" PRIu64
        " fullscan_steps=%" PRIu64 " sorts=%" PRIu64 " readonly_rows=%" PRIu64 " cache_hits=%" PRId64
        " cache_misses=%" PRId64 " cache_writes=%" PRId64 " cache_spills=%" PRId64
        " cache_bytes=%" PRId64 " transaction_valid=%d transaction_open_start=%d transaction_open_end=%d"
        " transaction_spans=%" PRIu64 " transaction_partial_ends=%" PRIu64
        " transaction_total_ns=%" PRIu64 " transaction_max_ns=%" PRIu64
        " transaction_begin_statement_ns=%" PRIu64 "\n",role,v.valid,v.cache_valid,v.statements,
        v.readonly_statements,v.elapsed_ns,v.vm_steps,v.fullscan_steps,v.sorts,v.readonly_rows,
        v.cache[0],v.cache[1],v.cache[2],v.cache[3],v.cache_bytes,
        v.transaction_valid,v.transaction_open_start,v.transaction_open_end,v.transaction_spans,
        v.transaction_partial_ends,v.transaction_total_ns,v.transaction_max_ns,v.transaction_begin_statement_ns);
}
#endif
