#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {uint64_t begin,end;unsigned role,operation;int result;} Sample;
static Sample rows[65536];
static _Atomic unsigned total;
static pthread_once_t once=PTHREAD_ONCE_INIT;
static int (*sync_impl)(int),(*datasync_impl)(int);
static const char *const role_names[]={"episodic","knowledge","queue","workspace","native-memory","other"};

static void resolve(void)
{
    sync_impl=dlsym(RTLD_NEXT,"fsync");
    datasync_impl=dlsym(RTLD_NEXT,"fdatasync");
    if(!sync_impl || !datasync_impl) _exit(126);
}
static uint64_t time_ns(void)
{
    struct timespec time;
    if(clock_gettime(CLOCK_MONOTONIC,&time)) return 0;
    return (uint64_t)time.tv_sec*1000000000ULL+(uint64_t)time.tv_nsec;
}
static unsigned identify(int fd)
{
    static const char *const db[]={"episodic.db","knowledge.db","cognitive-queue.db","cognitive-workspace.db","r2_memory.db"};
    char path[32], target[1024];
    int n=snprintf(path,sizeof(path),"/proc/self/fd/%d",fd);
    if(n>0 && (size_t)n<sizeof(path)) {
        ssize_t len=readlink(path,target,sizeof(target)-1);
        if(len>0 && (size_t)len<sizeof(target)-1) {
            target[len]=0;
            const char *base=strrchr(target,'/');
            base=base?base+1:target;
            for(unsigned i=0;i<sizeof(db)/sizeof(db[0]);i++) {
                size_t n=strlen(db[i]);
                if(!strncmp(base,db[i],n) && (!base[n] || base[n]=='-')) return i;
            }
        }
    }
    return 5;
}
static int capture(int fd,unsigned op)
{
    int saved=errno;
    pthread_once(&once,resolve);
    uint64_t begin=time_ns();
    errno=saved;
    int rc=(op?datasync_impl:sync_impl)(fd);
    saved=errno;
    uint64_t end=time_ns();
    unsigned i=atomic_fetch_add(&total,1);
    if(i<sizeof(rows)/sizeof(rows[0]))
        rows[i]=(Sample){begin,end,identify(fd),op,rc};
    errno=saved;
    return rc;
}
int fsync(int fd) {return capture(fd,0);}
int fdatasync(int fd) {return capture(fd,1);}

__attribute__((destructor)) static void report(void)
{
    unsigned count=atomic_load(&total);
    unsigned kept=count<sizeof(rows)/sizeof(rows[0])?count:sizeof(rows)/sizeof(rows[0]);
    for(unsigned i=0;i<kept;i++) {
        const Sample *s=&rows[i];
        fprintf(stderr,"[G08 Fsync] begin=%" PRIu64 " end=%" PRIu64 " role=%s op=%s rc=%d\n",
            s->begin,s->end,role_names[s->role],s->operation?"fdatasync":"fsync",s->result);
    }
    fprintf(stderr,"[G08 Fsync Done] count=%u dropped=%u\n",kept,count-kept);
}
