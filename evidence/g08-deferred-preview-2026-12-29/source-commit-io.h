#ifndef R2_G08_SOURCE_COMMIT_IO_H
#define R2_G08_SOURCE_COMMIT_IO_H
#include <limits.h>
#include <sqlite3.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

typedef struct {
    uint64_t ns[4];
    unsigned calls[4];
    unsigned errors;
} R2G08CommitIO;

typedef struct {
    const sqlite3_io_methods *underlying;
    sqlite3_io_methods methods;
} R2G08CommitIOFile;

enum {R2_G08_SYNC, R2_G08_WRITE, R2_G08_DELETE, R2_G08_TRUNCATE};
static _Thread_local R2G08CommitIO *r2_g08_commit_scope;
static sqlite3_vfs r2_g08_commit_vfs;
static sqlite3_vfs *r2_g08_commit_base;
static size_t r2_g08_commit_file_offset;

static inline uint64_t r2_g08_io_clock(clockid_t clock)
{
    struct timespec stamp;
    return clock_gettime(clock,&stamp)==0
        ? (uint64_t)stamp.tv_sec*UINT64_C(1000000000)+(uint64_t)stamp.tv_nsec : 0;
}

static inline R2G08CommitIOFile *r2_g08_commit_io_file(sqlite3_file *file)
{
    return (R2G08CommitIOFile *)((unsigned char *)file+r2_g08_commit_file_offset);
}

static inline void r2_g08_io_record(R2G08CommitIO *scope, unsigned op, uint64_t started, int rc)
{
    if(!scope) return;
    const uint64_t ended=r2_g08_io_clock(CLOCK_MONOTONIC);
    scope->calls[op]++;
    if(started && ended>=started) scope->ns[op]+=ended-started;
    scope->errors+=rc!=SQLITE_OK;
}

static int r2_g08_io_sync(sqlite3_file *file,int flags)
{
    const sqlite3_io_methods *under=r2_g08_commit_io_file(file)->underlying;
    R2G08CommitIO *scope=r2_g08_commit_scope;
    const uint64_t started=scope?r2_g08_io_clock(CLOCK_MONOTONIC):0;
    int rc=under->xSync(file,flags);
    r2_g08_io_record(scope,R2_G08_SYNC,started,rc);
    return rc;
}

static int r2_g08_io_write(sqlite3_file *file,const void *bytes,int size,sqlite3_int64 offset)
{
    const sqlite3_io_methods *under=r2_g08_commit_io_file(file)->underlying;
    R2G08CommitIO *scope=r2_g08_commit_scope;
    const uint64_t started=scope?r2_g08_io_clock(CLOCK_MONOTONIC):0;
    int rc=under->xWrite(file,bytes,size,offset);
    r2_g08_io_record(scope,R2_G08_WRITE,started,rc);
    return rc;
}

static int r2_g08_io_truncate(sqlite3_file *file,sqlite3_int64 length)
{
    const sqlite3_io_methods *under=r2_g08_commit_io_file(file)->underlying;
    R2G08CommitIO *scope=r2_g08_commit_scope;
    const uint64_t started=scope?r2_g08_io_clock(CLOCK_MONOTONIC):0;
    int rc=under->xTruncate(file,length);
    r2_g08_io_record(scope,R2_G08_TRUNCATE,started,rc);
    return rc;
}

static int r2_g08_io_delete(sqlite3_vfs *vfs,const char *path,int sync_dir)
{
    (void)vfs;
    R2G08CommitIO *scope=r2_g08_commit_scope;
    const uint64_t started=scope?r2_g08_io_clock(CLOCK_MONOTONIC):0;
    int rc=r2_g08_commit_base->xDelete(r2_g08_commit_base,path,sync_dir);
    r2_g08_io_record(scope,R2_G08_DELETE,started,rc);
    return rc;
}

static int r2_g08_io_close(sqlite3_file *file)
{
    const sqlite3_io_methods *under=r2_g08_commit_io_file(file)->underlying;
    file->pMethods=under;
    return under->xClose(file);
}

static int r2_g08_io_open(sqlite3_vfs *vfs,const char *path,sqlite3_file *file,int flags,int *out)
{
    (void)vfs;
    const int rc=r2_g08_commit_base->xOpen(r2_g08_commit_base,path,file,flags,out);
    if(!file->pMethods) return rc;
    R2G08CommitIOFile *wrapped=r2_g08_commit_io_file(file);
    wrapped->underlying=file->pMethods;
    wrapped->methods=*file->pMethods;
    wrapped->methods.xClose=r2_g08_io_close;
    wrapped->methods.xSync=r2_g08_io_sync;
    wrapped->methods.xWrite=r2_g08_io_write;
    wrapped->methods.xTruncate=r2_g08_io_truncate;
    file->pMethods=&wrapped->methods;
    return rc;
}

/* Install once, before any other threads or connections are opened. */
static inline int r2_g08_commit_io_init(void)
{
    if(sqlite3_initialize()!=SQLITE_OK) return SQLITE_ERROR;
    r2_g08_commit_base=sqlite3_vfs_find(NULL);
    if(!r2_g08_commit_base || r2_g08_commit_base->szOsFile<=0) return SQLITE_ERROR;
    const size_t align=_Alignof(R2G08CommitIOFile);
    r2_g08_commit_file_offset=((size_t)r2_g08_commit_base->szOsFile+align-1)/align*align;
    if(r2_g08_commit_file_offset+sizeof(R2G08CommitIOFile)>INT_MAX) return SQLITE_TOOBIG;
    r2_g08_commit_vfs=*r2_g08_commit_base;
    r2_g08_commit_vfs.zName="r2-g08-commit-io";
    r2_g08_commit_vfs.pNext=NULL;
    r2_g08_commit_vfs.szOsFile=(int)(r2_g08_commit_file_offset+sizeof(R2G08CommitIOFile));
    r2_g08_commit_vfs.xOpen=r2_g08_io_open;
    r2_g08_commit_vfs.xDelete=r2_g08_io_delete;
    return sqlite3_vfs_register(&r2_g08_commit_vfs,1);
}

static inline int r2_g08_source_commit_observed(sqlite3 *source,int64_t first,int64_t last)
{
    R2G08CommitIO timing={0};
    R2G08CommitIO *prior=r2_g08_commit_scope;
    const uint64_t cpu=r2_g08_io_clock(CLOCK_THREAD_CPUTIME_ID);
    const uint64_t begin=r2_g08_io_clock(CLOCK_MONOTONIC);
    r2_g08_commit_scope=&timing;
    int rc=sqlite3_exec(source,"COMMIT;",NULL,NULL,NULL);
    r2_g08_commit_scope=prior;
    const uint64_t end=r2_g08_io_clock(CLOCK_MONOTONIC);
    const uint64_t cpu_end=r2_g08_io_clock(CLOCK_THREAD_CPUTIME_ID);
    fprintf(stderr,"[G08 Commit IO] begin=%llu end=%llu cpu=%llu first=%lld last=%lld "
            "sync=%llu write=%llu delete=%llu truncate=%llu sync_calls=%u write_calls=%u delete_calls=%u truncate_calls=%u errors=%u rc=%d\n",
            (unsigned long long)begin,(unsigned long long)end,
            (unsigned long long)(cpu && cpu_end>=cpu?cpu_end-cpu:0),(long long)first,(long long)last,
            (unsigned long long)timing.ns[R2_G08_SYNC],(unsigned long long)timing.ns[R2_G08_WRITE],
            (unsigned long long)timing.ns[R2_G08_DELETE],(unsigned long long)timing.ns[R2_G08_TRUNCATE],
            timing.calls[R2_G08_SYNC],timing.calls[R2_G08_WRITE],timing.calls[R2_G08_DELETE],
            timing.calls[R2_G08_TRUNCATE],timing.errors,rc);
    return rc;
}
#endif
