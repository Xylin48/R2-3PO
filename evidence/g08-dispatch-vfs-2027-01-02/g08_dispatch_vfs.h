#ifndef G08_DISPATCH_VFS_H
#define G08_DISPATCH_VFS_H
/* Diagnostic only. Forward each operation unchanged to the original
 * default VFS/file, retaining SQLite's journal, sync, and lock policy.
 * Record only original scheduler-dispatch operations, without payload,
 * filename, per-operation disk output, or a new connection. The prior
 * source-commit VFS (0f1dfb51877494139aafb83d95026b1118e8b794)
 * used the same extended-file layout and default-VFS forwarding. */
#include "g08_owner_clock.h"
#include <inttypes.h>
#include <limits.h>
#include <stddef.h>
#include <string.h>

enum {G08_VFS_OTHER,G08_VFS_EPISODIC,G08_VFS_KNOWLEDGE,G08_VFS_QUEUE,G08_VFS_WORKSPACE,G08_VFS_NATIVE};
enum {G08_VFS_OPEN=1,G08_VFS_CLOSE,G08_VFS_READ,G08_VFS_WRITE,G08_VFS_SYNC,G08_VFS_DELETE,
      G08_VFS_TRUNCATE,G08_VFS_LOCK,G08_VFS_UNLOCK,G08_VFS_SHM_LOCK};
enum {G08_VFS_CAPACITY=524288};

typedef struct {
    uint64_t w0,w1,c0,c1;
    int role,flags,op,detail,rc;
} G08VFSEvent;
typedef struct {uint64_t w,c;int active;} G08VFSStamp;
typedef struct {
    const sqlite3_io_methods *underlying;
    sqlite3_io_methods methods;
    int role,flags;
} G08VFSFile;

static _Thread_local struct {
    G08VFSEvent *events;
    size_t count,overflow;
    int attempted;
} g08_vfs_trace;
static sqlite3_vfs g08_vfs;
static sqlite3_vfs *g08_vfs_base;
static size_t g08_vfs_offset;

static inline int g08_vfs_role(const char *path)
{
    if(!path) return G08_VFS_OTHER;
    if(strstr(path,"cognitive-prepared/episodic.db") || strstr(path,"episodic.db")) return G08_VFS_EPISODIC;
    if(strstr(path,"cognitive-prepared/knowledge.db") || strstr(path,"knowledge.db")) return G08_VFS_KNOWLEDGE;
    if(strstr(path,"cognitive-queue.db")) return G08_VFS_QUEUE;
    if(strstr(path,"cognitive-workspace.db")) return G08_VFS_WORKSPACE;
    if(strstr(path,"/R2/r2_") || strstr(path,"R2/r2_")) return G08_VFS_NATIVE;
    return G08_VFS_OTHER;
}
static inline void g08_vfs_prepare(void)
{
    if(g08_vfs_trace.attempted) return;
    g08_vfs_trace.attempted=1;
    g08_vfs_trace.events=calloc(G08_VFS_CAPACITY,sizeof(G08VFSEvent));
    if(!g08_vfs_trace.events) abort();
}
static inline G08VFSStamp g08_vfs_start(void)
{
    if(!g08_dispatch_active) return (G08VFSStamp){0};
    if(!g08_vfs_trace.events) abort();
    G08VFSStamp s={.active=1};
    s.w=g08_clock(CLOCK_MONOTONIC);s.c=g08_clock(CLOCK_THREAD_CPUTIME_ID);return s;
}
static inline void g08_vfs_stop(G08VFSStamp s,int role,int flags,int op,int detail,int rc)
{
    if(!s.active) return;
    uint64_t cpu=g08_clock(CLOCK_THREAD_CPUTIME_ID),wall=g08_clock(CLOCK_MONOTONIC);
    if(g08_vfs_trace.count==G08_VFS_CAPACITY) {g08_vfs_trace.overflow++;return;}
    g08_vfs_trace.events[g08_vfs_trace.count++]=(G08VFSEvent){
        s.w,wall,s.c,cpu,role,flags,op,detail,rc};
}
static inline G08VFSFile *g08_vfs_file(sqlite3_file *file)
{return (G08VFSFile *)((unsigned char *)file+g08_vfs_offset);}

static int g08_vfs_read(sqlite3_file *file,void *bytes,int size,sqlite3_int64 offset)
{
    G08VFSFile *f=g08_vfs_file(file);G08VFSStamp s=g08_vfs_start();
    int rc=f->underlying->xRead(file,bytes,size,offset);
    g08_vfs_stop(s,f->role,f->flags,G08_VFS_READ,size,rc);return rc;
}
static int g08_vfs_write(sqlite3_file *file,const void *bytes,int size,sqlite3_int64 offset)
{
    G08VFSFile *f=g08_vfs_file(file);G08VFSStamp s=g08_vfs_start();
    int rc=f->underlying->xWrite(file,bytes,size,offset);
    g08_vfs_stop(s,f->role,f->flags,G08_VFS_WRITE,size,rc);return rc;
}
static int g08_vfs_sync(sqlite3_file *file,int flags)
{
    G08VFSFile *f=g08_vfs_file(file);G08VFSStamp s=g08_vfs_start();
    int rc=f->underlying->xSync(file,flags);
    g08_vfs_stop(s,f->role,f->flags,G08_VFS_SYNC,flags,rc);return rc;
}
static int g08_vfs_delete(sqlite3_vfs *vfs,const char *path,int sync_dir)
{
    (void)vfs;G08VFSStamp s=g08_vfs_start();
    int rc=g08_vfs_base->xDelete(g08_vfs_base,path,sync_dir);
    g08_vfs_stop(s,g08_vfs_role(path),0,G08_VFS_DELETE,sync_dir,rc);return rc;
}
static int g08_vfs_truncate(sqlite3_file *file,sqlite3_int64 length)
{
    G08VFSFile *f=g08_vfs_file(file);G08VFSStamp s=g08_vfs_start();
    int rc=f->underlying->xTruncate(file,length);
    g08_vfs_stop(s,f->role,f->flags,G08_VFS_TRUNCATE,0,rc);return rc;
}
static int g08_vfs_lock(sqlite3_file *file,int lock)
{
    G08VFSFile *f=g08_vfs_file(file);G08VFSStamp s=g08_vfs_start();
    int rc=f->underlying->xLock(file,lock);
    g08_vfs_stop(s,f->role,f->flags,G08_VFS_LOCK,lock,rc);return rc;
}
static int g08_vfs_unlock(sqlite3_file *file,int lock)
{
    G08VFSFile *f=g08_vfs_file(file);G08VFSStamp s=g08_vfs_start();
    int rc=f->underlying->xUnlock(file,lock);
    g08_vfs_stop(s,f->role,f->flags,G08_VFS_UNLOCK,lock,rc);return rc;
}
static int g08_vfs_shm_lock(sqlite3_file *file,int offset,int count,int flags)
{
    G08VFSFile *f=g08_vfs_file(file);G08VFSStamp s=g08_vfs_start();
    int rc=f->underlying->xShmLock(file,offset,count,flags);
    g08_vfs_stop(s,f->role,f->flags,G08_VFS_SHM_LOCK,flags,rc);return rc;
}
static int g08_vfs_close(sqlite3_file *file)
{
    G08VFSFile *f=g08_vfs_file(file);int role=f->role,flags=f->flags;
    const sqlite3_io_methods *under=f->underlying;
    file->pMethods=under;G08VFSStamp s=g08_vfs_start();
    int rc=under->xClose(file);
    g08_vfs_stop(s,role,flags,G08_VFS_CLOSE,0,rc);return rc;
}
static int g08_vfs_open(sqlite3_vfs *vfs,const char *path,sqlite3_file *file,int flags,int *out)
{
    (void)vfs;int role=g08_vfs_role(path);
    G08VFSStamp s=g08_vfs_start();
    int rc=g08_vfs_base->xOpen(g08_vfs_base,path,file,flags,out);
    g08_vfs_stop(s,role,flags,G08_VFS_OPEN,0,rc);
    if(!file->pMethods) return rc;
    G08VFSFile *f=g08_vfs_file(file);
    f->role=role;f->flags=flags;
    f->underlying=file->pMethods;f->methods=*file->pMethods;
    f->methods.xClose=g08_vfs_close;
    f->methods.xRead=g08_vfs_read;
    f->methods.xWrite=g08_vfs_write;
    f->methods.xSync=g08_vfs_sync;
    f->methods.xTruncate=g08_vfs_truncate;
    f->methods.xLock=g08_vfs_lock;
    f->methods.xUnlock=g08_vfs_unlock;
    if(f->methods.iVersion>=2 && f->methods.xShmLock) f->methods.xShmLock=g08_vfs_shm_lock;
    file->pMethods=&f->methods;return rc;
}
static inline int g08_vfs_init(void)
{
    if(sqlite3_initialize()!=SQLITE_OK) return SQLITE_ERROR;
    g08_vfs_base=sqlite3_vfs_find(NULL);
    if(!g08_vfs_base || g08_vfs_base->szOsFile<=0) return SQLITE_ERROR;
    const size_t align=_Alignof(G08VFSFile);
    g08_vfs_offset=((size_t)g08_vfs_base->szOsFile+align-1)/align*align;
    if(g08_vfs_offset+sizeof(G08VFSFile)>INT_MAX) return SQLITE_TOOBIG;
    g08_vfs=*g08_vfs_base;
    g08_vfs.zName="r2-g08-dispatch-vfs";
    g08_vfs.pNext=NULL;
    g08_vfs.szOsFile=(int)(g08_vfs_offset+sizeof(G08VFSFile));
    g08_vfs.xOpen=g08_vfs_open;g08_vfs.xDelete=g08_vfs_delete;
    return sqlite3_vfs_register(&g08_vfs,1);
}
static inline void g08_vfs_dump(void)
{
    const char *path=getenv("R2_G08_VFS_PATH");
    if(!g08_vfs_trace.attempted) return;
    if(g08_dispatch_active || !path || !*path) abort();
    FILE *out=fopen(path,"wx");
    if(!out) abort();
    fprintf(out,"G08VFS1\t%zu\t%zu\n",g08_vfs_trace.count,g08_vfs_trace.overflow);
    for(size_t i=0;i<g08_vfs_trace.count;i++) {
        G08VFSEvent *e=&g08_vfs_trace.events[i];
        fprintf(out,"%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%d\t%d\t%d\t%d\t%d\n",
            e->w0,e->w1,e->c0,e->c1,e->role,e->flags,e->op,e->detail,e->rc);
    }
    if(ferror(out) || fclose(out)) abort();
    free(g08_vfs_trace.events);memset(&g08_vfs_trace,0,sizeof(g08_vfs_trace));
}
#endif
