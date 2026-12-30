#ifndef R2_G08_LATER_ROLE_TRACE_H
#define R2_G08_LATER_ROLE_TRACE_H
/* Disposable diagnostics only. No SQL, allocation, or output in measured
 * owner reservations. A dropped row or incomplete close invalidates timing. */
#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sqlite3.h>
#define G08_MAX 65536u
#define G08_SITE __FILE__,__func__,__LINE__
typedef struct {
    uint64_t seq,scope,obs,tick,dispatch,wall0,wall1,cpu0,cpu1,cat_cpu,cat_wall;
    uintptr_t thread,db,other;
    const char *kind,*phase,*obs_phase,*file,*func;
    int line,operation,role,rc,txn0,txn1,other_txn,cat_calls;
    int64_t changes0,changes1,other_changes,cursor,first,last,key,extra1,extra2,extra3;
} G08Row;
typedef struct {
    uint64_t scope,obs,tick,dispatch;
    int operation;
    const char *phase,*obs_phase;
    int64_t first,last,key;
} G08Context;
static G08Row g08_rows[G08_MAX];
static _Atomic unsigned g08_count,g08_errors;
static FILE *g08_trace;
static _Thread_local G08Context g08_ctx;
static _Atomic uint64_t g08_serial;
static _Thread_local uint64_t g08_cat_cpu,g08_cat_wall;
static inline uint64_t g08_id(void) {return atomic_fetch_add_explicit(&g08_serial,1,memory_order_relaxed)+1;}
static _Thread_local int g08_cat_calls,g08_in_role;
static inline uint64_t g08_clock(clockid_t clock)
{
    int saved=errno;struct timespec t={0};
    int rc=clock_gettime(clock,&t);errno=saved;
    if(rc) {atomic_fetch_add_explicit(&g08_errors,1,memory_order_relaxed);return 0;}
    return (uint64_t)t.tv_sec*UINT64_C(1000000000)+(uint64_t)t.tv_nsec;
}
static inline void g08_emit(G08Row row)
{
    if(!g08_trace) return;
    unsigned i=atomic_fetch_add_explicit(&g08_count,1,memory_order_relaxed);
    if(i<G08_MAX) g08_rows[i]=row;
}
static inline G08Row g08_begin(const char *kind,const char *file,const char *func,int line,sqlite3 *db,int role)
{
    G08Row r={.seq=g08_id(),.scope=g08_ctx.scope,.obs=g08_ctx.obs,.tick=g08_ctx.tick,.dispatch=g08_ctx.dispatch,
        .thread=(uintptr_t)&g08_ctx,.db=(uintptr_t)db,.kind=kind,.phase=g08_ctx.phase,.obs_phase=g08_ctx.obs_phase,
        .file=file,.func=func,.line=line,.operation=g08_ctx.operation,.role=role,
        .first=g08_ctx.first,.last=g08_ctx.last,.key=g08_ctx.key,.cursor=-1,
        .txn0=db?sqlite3_txn_state(db,"main"):-1,.changes0=db?sqlite3_total_changes64(db):-1,
        .other_txn=-1,.other_changes=-1};
    r.wall0=g08_clock(CLOCK_MONOTONIC);r.cpu0=g08_clock(CLOCK_THREAD_CPUTIME_ID);return r;
}
static inline void g08_end(G08Row *r,int rc,sqlite3 *db)
{
    r->cpu1=g08_clock(CLOCK_THREAD_CPUTIME_ID);r->wall1=g08_clock(CLOCK_MONOTONIC);
    r->rc=rc;r->txn1=db?sqlite3_txn_state(db,"main"):-1;r->changes1=db?sqlite3_total_changes64(db):-1;
    g08_emit(*r);
}
static inline void g08_mark(const char *phase,sqlite3 *db,sqlite3 *other,int64_t first,int64_t last,const char *file,const char *func,int line)
{
    if(!g08_ctx.scope) return;
    g08_ctx.phase=phase;if(first>0) {g08_ctx.first=first;g08_ctx.last=last;}
    G08Row r=g08_begin("boundary",file,func,line,db,-1);
    r.other=(uintptr_t)other;r.other_txn=other?sqlite3_txn_state(other,"main"):-1;
    r.other_changes=other?sqlite3_total_changes64(other):-1;g08_end(&r,0,db);
}
static inline int g08_exec(sqlite3 *db,const char *sql,const char *label,const char *file,const char *func,int line)
{
    G08Row r=g08_begin(label,file,func,line,db,-1);
    int rc=sqlite3_exec(db,sql,NULL,NULL,NULL);g08_end(&r,rc,db);return rc;
}
static void g08_flush(void)
{
    if(!g08_trace) return;
    unsigned count=atomic_load_explicit(&g08_count,memory_order_relaxed),n=count<G08_MAX?count:G08_MAX;
    fprintf(g08_trace,"version\t1\nseq\tthread\tscope\tobs\ttick\tdispatch\tkind\toperation\tphase\tobs_phase\tfile\tfunc\tline\tdb\tother\trole\trc\twall0\twall1\tcpu0\tcpu1\tcat_cpu\tcat_wall\tcat_calls\ttxn0\ttxn1\tother_txn\tchanges0\tchanges1\tother_changes\tcursor\tfirst\tlast\tkey\textra1\textra2\textra3\n");
    for(unsigned i=0;i<n;i++) {
        const G08Row *r=&g08_rows[i];
        fprintf(g08_trace,"%" PRIu64 "\t%" PRIuPTR "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%s\t%d\t%s\t%s\t%s\t%s\t%d\t%" PRIuPTR "\t%" PRIuPTR "\t%d\t%d\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%d\t%d\t%d\t%d\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\n",
            r->seq,r->thread,r->scope,r->obs,r->tick,r->dispatch,r->kind?r->kind:"-",r->operation,
            r->phase?r->phase:"-",r->obs_phase?r->obs_phase:"-",r->file?r->file:"-",r->func?r->func:"-",r->line,r->db,r->other,r->role,r->rc,
            r->wall0,r->wall1,r->cpu0,r->cpu1,r->cat_cpu,r->cat_wall,r->cat_calls,r->txn0,r->txn1,r->other_txn,r->changes0,r->changes1,r->other_changes,
            r->cursor,r->first,r->last,r->key,r->extra1,r->extra2,r->extra3);
    }
    if(!ferror(g08_trace)) fprintf(g08_trace,"END\t%u\t%u\t%u\n",n,count-n,atomic_load_explicit(&g08_errors,memory_order_relaxed));
    fclose(g08_trace);g08_trace=NULL;
}
static inline int g08_init(void)
{
    const char *prefix=getenv("R2_G08_ROLE_TRACE");char path[4096];
    if(!prefix || *prefix!='/' || snprintf(path,sizeof(path),"%s.%ld.tsv",prefix,(long)getpid())<0 || strlen(prefix)>sizeof(path)-64) return -1;
    g08_trace=fopen(path,"wx");if(!g08_trace) return -1;
    if(atexit(g08_flush)) {fclose(g08_trace);g08_trace=NULL;return -1;}
    return 0;
}
#endif
