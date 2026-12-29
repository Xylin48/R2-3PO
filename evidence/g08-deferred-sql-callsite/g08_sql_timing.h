#ifndef R2_G08_SQL_TIMING_H
#define R2_G08_SQL_TIMING_H

/* Diagnostic only. This translation unit uses it on the original serial
 * prepared host worker. Foreground and other threads leave scope unset. */
typedef struct {
    const char *file;
    uint64_t bucket, calls, ns;
    unsigned line, scope, op;
} G08SqlSite;

static G08SqlSite g08_sql_sites[65536];
static uint64_t g08_sql_dropped;
static _Thread_local unsigned g08_sql_scope, g08_sql_depth;
static _Thread_local uint64_t g08_sql_bucket;

static uint64_t g08_sql_clock(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
    return (uint64_t)t.tv_sec*UINT64_C(1000000000)+(uint64_t)t.tv_nsec;
}
static void g08_sql_enter(unsigned scope)
{
    g08_sql_scope=scope;
    g08_sql_bucket=g08_sql_clock()/UINT64_C(2000000000);
}
static void g08_sql_leave(void)
{
    g08_sql_scope=0;
}
static uint64_t g08_sql_begin(void)
{
    if (!g08_sql_scope) return 0;
    return ++g08_sql_depth==1?g08_sql_clock():0;
}
static void g08_sql_end(uint64_t begin,const char *file,unsigned line,unsigned op)
{
    if (!g08_sql_scope) return;
    --g08_sql_depth;
    if (!begin) return;
    uint64_t end=g08_sql_clock();
    if (end<begin) {++g08_sql_dropped;return;}
    size_t h=((uintptr_t)file>>3)^((uint64_t)line*UINT64_C(2654435761))^
        (g08_sql_bucket*UINT64_C(16777619))^(g08_sql_scope*67u+op*11u);
    for(size_t n=0;n<64;n++) {
        G08SqlSite *t=&g08_sql_sites[(h+n)&65535u];
        if (!t->file) *t=(G08SqlSite){.file=file,.bucket=g08_sql_bucket,
             .line=line,.scope=g08_sql_scope,.op=op};
        if (t->file==file && t->line==line && t->bucket==g08_sql_bucket &&
            t->scope==g08_sql_scope && t->op==op) {
            ++t->calls;t->ns+=end-begin;
            return;
        }
    }
    ++g08_sql_dropped;
}
static inline int g08_sql_prepare2(sqlite3 *db,const char *sql,int n,
    sqlite3_stmt **out,const char **tail,const char *file,unsigned line)
{
    uint64_t start=g08_sql_begin();
    int rc=sqlite3_prepare_v2(db,sql,n,out,tail);
    g08_sql_end(start,file,line,1);return rc;
}
static inline int g08_sql_prepare3(sqlite3 *db,const char *sql,int n,unsigned flags,
    sqlite3_stmt **out,const char **tail,const char *file,unsigned line)
{
    uint64_t start=g08_sql_begin();
    int rc=sqlite3_prepare_v3(db,sql,n,flags,out,tail);
    g08_sql_end(start,file,line,2);return rc;
}
static inline int g08_sql_step(sqlite3_stmt *st,const char *file,unsigned line)
{
    uint64_t start=g08_sql_begin();
    int rc=sqlite3_step(st);
    g08_sql_end(start,file,line,3);return rc;
}
static inline int g08_sql_exec(sqlite3 *db,const char *sql,
    int (*callback)(void *,int,char **,char **),void *ctx,char **error,const char *file,unsigned line)
{
    uint64_t start=g08_sql_begin();
    int rc=sqlite3_exec(db,sql,callback,ctx,error);
    g08_sql_end(start,file,line,4);return rc;
}
static void g08_sql_report(void)
{
    for(size_t i=0;i<65536;i++) {
        const G08SqlSite *t=&g08_sql_sites[i];
        if (t->file) fprintf(stderr,"[G08 SQL Timing] bucket=%" PRIu64 " scope=%u op=%u line=%u calls=%"
            PRIu64 " ns=%" PRIu64 " file=%s\n",t->bucket,t->scope,t->op,t->line,t->calls,t->ns,t->file);
    }
    fprintf(stderr,"[G08 SQL Timing Done] dropped=%" PRIu64 "\n",g08_sql_dropped);
}
#define sqlite3_prepare_v2(a,b,c,d,e) g08_sql_prepare2(a,b,c,d,e,__FILE__,__LINE__)
#define sqlite3_prepare_v3(a,b,c,d,e,f) g08_sql_prepare3(a,b,c,d,e,f,__FILE__,__LINE__)
#define sqlite3_step(a) g08_sql_step(a,__FILE__,__LINE__)
#define sqlite3_exec(a,b,c,d,e) g08_sql_exec(a,b,c,d,e,__FILE__,__LINE__)

#endif
