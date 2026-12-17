/* V40 test-build-only SQLite contention observations.
 * Preserve SQLite's actual busy handler, timeout and VFS file methods.
 * A forwarding VFS observes actual xSleep time during selected outer API
 * calls; this is retry sleep, not all kernel/mutex/lock acquisition time.
 * Linker wrapping observes real returned codes without replacing them.
 * No SQL text, path, database content or production binary change. */
#define _POSIX_C_SOURCE 200809L
#include <sqlite3.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char *const names[]={
    "r2_memory.db","r2_reality.db","r2_fridge.db","r2_rewards.db","r2_addictions.db",
    "cognitive-workspace.db","cognitive-queue.db","cognitive-index.db",
    "roles.db","episodic.db","knowledge.db","gameboy.db","console_state.db",NULL
};
static const char *const labels[]={
    "native-memory","native-reality","native-fridge","native-rewards","native-addictions",
    "derived-workspace","derived-queue","derived-index","derived-single",
    "derived-episodic","derived-knowledge","device-gameboy","device-gameboy-state","other"
};
enum { ROLES=sizeof(labels)/sizeof(labels[0]) };
typedef struct {
    _Atomic uint64_t calls,busy,locked,sleeps,sleep_us,sleep_ns,invalid;
} Counters;
static Counters totals[ROLES];
static sqlite3_vfs *original;
static sqlite3_vfs observer;
static pthread_once_t once=PTHREAD_ONCE_INIT;
static int requested,available;
static _Atomic uint64_t explicit_vfs;
static _Thread_local unsigned depth,role;
static _Thread_local uint64_t sleeps,sleep_us,sleep_ns,invalid;

static unsigned role_for(sqlite3 *db)
{
    const char *path=db?sqlite3_db_filename(db,"main"):NULL;
    if(path) {
        const char *base=strrchr(path,'/');
        base=base?base+1:path;
        for(unsigned i=0;names[i];i++) if(!strcmp(base,names[i])) return i;
    }
    return ROLES-1;
}
static int clock_ns(uint64_t *out)
{
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t) || t.tv_sec<0 || t.tv_nsec<0 ||
       t.tv_nsec>=1000000000L || (uint64_t)t.tv_sec>(UINT64_MAX-(uint64_t)t.tv_nsec)/1000000000ULL)
        return -1;
    *out=(uint64_t)t.tv_sec*1000000000ULL+(uint64_t)t.tv_nsec;
    return 0;
}
static void add(uint64_t *to,uint64_t n)
{
    if(UINT64_MAX-*to<n) invalid++;
    else *to+=n;
}
static int sleep_observed(sqlite3_vfs *v,int us)
{
    (void)v;
    uint64_t start=0,end=0;
    int timed=depth && !clock_ns(&start);
    int rc=original->xSleep(original,us);
    if(depth) {
        sleeps++;
        if(us<0) invalid++; else add(&sleep_us,(uint64_t)us);
        if(!timed || clock_ns(&end) || end<start) invalid++;
        else add(&sleep_ns,end-start);
    }
    return rc;
}

/* Forward the original pointer, including for VFS-specific pAppData.
 * xOpen gives SQLite the original file methods directly. */
static int open_forward(sqlite3_vfs *v,const char *z,sqlite3_file *f,int flags,int *out)
{ (void)v;return original->xOpen(original,z,f,flags,out); }
static int delete_forward(sqlite3_vfs *v,const char *z,int sync)
{ (void)v;return original->xDelete(original,z,sync); }
static int access_forward(sqlite3_vfs *v,const char *z,int flags,int *out)
{ (void)v;return original->xAccess(original,z,flags,out); }
static int fullpath_forward(sqlite3_vfs *v,const char *z,int n,char *out)
{ (void)v;return original->xFullPathname(original,z,n,out); }
static void *dlopen_forward(sqlite3_vfs *v,const char *z)
{ (void)v;return original->xDlOpen(original,z); }
static void dlerror_forward(sqlite3_vfs *v,int n,char *z)
{ (void)v;original->xDlError(original,n,z); }
static void (*dlsym_forward(sqlite3_vfs *v,void *h,const char *z))(void)
{ (void)v;return original->xDlSym(original,h,z); }
static void dlclose_forward(sqlite3_vfs *v,void *h)
{ (void)v;original->xDlClose(original,h); }
static int random_forward(sqlite3_vfs *v,int n,char *z)
{ (void)v;return original->xRandomness(original,n,z); }
static int time_forward(sqlite3_vfs *v,double *out)
{ (void)v;return original->xCurrentTime(original,out); }
static int error_forward(sqlite3_vfs *v,int n,char *z)
{ (void)v;return original->xGetLastError(original,n,z); }
static int time64_forward(sqlite3_vfs *v,sqlite3_int64 *out)
{ (void)v;return original->xCurrentTimeInt64(original,out); }
static int setsys_forward(sqlite3_vfs *v,const char *z,sqlite3_syscall_ptr fn)
{ (void)v;return original->xSetSystemCall(original,z,fn); }
static sqlite3_syscall_ptr getsys_forward(sqlite3_vfs *v,const char *z)
{ (void)v;return original->xGetSystemCall(original,z); }
static const char *nextsys_forward(sqlite3_vfs *v,const char *z)
{ (void)v;return original->xNextSystemCall(original,z); }

static void report(void)
{
    fprintf(stderr,"[R2 SQLite Contention] available=%d explicit_vfs=%" PRIu64 "\n",
            available,atomic_load(&explicit_vfs));
    for(unsigned i=0;i<ROLES;i++) {
        Counters *c=&totals[i];
        uint64_t calls=atomic_load(&c->calls);
        if(calls) fprintf(stderr,"[R2 SQLite Contention Role] role=%s calls=%" PRIu64
            " busy=%" PRIu64 " locked=%" PRIu64 " sleeps=%" PRIu64 " sleep_us=%" PRIu64
            " sleep_ns=%" PRIu64 " invalid=%" PRIu64 "\n",labels[i],calls,
            atomic_load(&c->busy),atomic_load(&c->locked),atomic_load(&c->sleeps),
            atomic_load(&c->sleep_us),atomic_load(&c->sleep_ns),atomic_load(&c->invalid));
    }
}
static void initialize(void)
{
    const char *value=getenv("R2_SQLITE_PROFILE");
    requested=value && !strcmp(value,"1");
    if(!requested) return;
    if(atexit(report)) return;
    original=sqlite3_vfs_find(NULL);
    if(!original || original->iVersion<1 || original->iVersion>3 || !original->xSleep ||
       sqlite3_vfs_find("r2-fixture-observed")) return;
    observer=*original;
    observer.pNext=NULL;
    observer.zName="r2-fixture-observed";
#define FORWARD(field,fn) observer.field=original->field?fn:NULL
    FORWARD(xOpen,open_forward);FORWARD(xDelete,delete_forward);FORWARD(xAccess,access_forward);
    FORWARD(xFullPathname,fullpath_forward);FORWARD(xDlOpen,dlopen_forward);FORWARD(xDlError,dlerror_forward);
    FORWARD(xDlSym,dlsym_forward);FORWARD(xDlClose,dlclose_forward);FORWARD(xRandomness,random_forward);
    observer.xSleep=sleep_observed;
    FORWARD(xCurrentTime,time_forward);FORWARD(xGetLastError,error_forward);
    if(original->iVersion>=2) {FORWARD(xCurrentTimeInt64,time64_forward);}
    if(original->iVersion>=3) {
        FORWARD(xSetSystemCall,setsys_forward);FORWARD(xGetSystemCall,getsys_forward);
        FORWARD(xNextSystemCall,nextsys_forward);
    }
#undef FORWARD
    available=sqlite3_vfs_register(&observer,1)==SQLITE_OK;
}
static void begin(sqlite3 *db)
{
    pthread_once(&once,initialize);
    if(!requested) return;
    if(!depth++) {
        role=role_for(db);
        sleeps=sleep_us=sleep_ns=invalid=0;
    }
}
static int finish(int rc)
{
    if(!requested || --depth) return rc;
    Counters *c=&totals[role];
    atomic_fetch_add(&c->calls,1);
    if((rc&255)==SQLITE_BUSY) atomic_fetch_add(&c->busy,1);
    if((rc&255)==SQLITE_LOCKED) atomic_fetch_add(&c->locked,1);
    atomic_fetch_add(&c->sleeps,sleeps);atomic_fetch_add(&c->sleep_us,sleep_us);
    atomic_fetch_add(&c->sleep_ns,sleep_ns);atomic_fetch_add(&c->invalid,invalid);
    return rc;
}

int __real_sqlite3_open(const char *,sqlite3 **);
int __real_sqlite3_open_v2(const char *,sqlite3 **,int,const char *);
int __real_sqlite3_step(sqlite3_stmt *);
int __real_sqlite3_exec(sqlite3 *,const char *,int (*)(void *,int,char **,char **),void *,char **);
int __real_sqlite3_prepare_v2(sqlite3 *,const char *,int,sqlite3_stmt **,const char **);
int __real_sqlite3_prepare_v3(sqlite3 *,const char *,int,unsigned,sqlite3_stmt **,const char **);
int __real_sqlite3_wal_checkpoint_v2(sqlite3 *,const char *,int,int *,int *);

int __wrap_sqlite3_open(const char *z,sqlite3 **db)
{
    pthread_once(&once,initialize);
    if(requested && z && strstr(z,"vfs=")) atomic_fetch_add(&explicit_vfs,1);
    return __real_sqlite3_open(z,db);
}
int __wrap_sqlite3_open_v2(const char *z,sqlite3 **db,int flags,const char *vfs)
{
    pthread_once(&once,initialize);
    if(requested && (vfs || (z && strstr(z,"vfs=")))) atomic_fetch_add(&explicit_vfs,1);
    return __real_sqlite3_open_v2(z,db,flags,vfs);
}
int __wrap_sqlite3_step(sqlite3_stmt *st)
{ begin(sqlite3_db_handle(st));return finish(__real_sqlite3_step(st)); }
int __wrap_sqlite3_exec(sqlite3 *db,const char *z,int (*cb)(void *,int,char **,char **),void *ctx,char **err)
{ begin(db);return finish(__real_sqlite3_exec(db,z,cb,ctx,err)); }
int __wrap_sqlite3_prepare_v2(sqlite3 *db,const char *z,int n,sqlite3_stmt **st,const char **tail)
{ begin(db);return finish(__real_sqlite3_prepare_v2(db,z,n,st,tail)); }
int __wrap_sqlite3_prepare_v3(sqlite3 *db,const char *z,int n,unsigned flags,sqlite3_stmt **st,const char **tail)
{ begin(db);return finish(__real_sqlite3_prepare_v3(db,z,n,flags,st,tail)); }
int __wrap_sqlite3_wal_checkpoint_v2(sqlite3 *db,const char *z,int mode,int *a,int *b)
{ begin(db);return finish(__real_sqlite3_wal_checkpoint_v2(db,z,mode,a,b)); }
