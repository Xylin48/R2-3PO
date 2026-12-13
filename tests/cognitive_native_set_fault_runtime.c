#define _POSIX_C_SOURCE 200809L
#include "r2_ci_native_set.h"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>

/* Wrap filesystem calls only in this test executable. The fixture exercises
 * the actual marker protocol, not a simulated power-loss filesystem. */
static unsigned calls,fail_at;
static int injected,fail_dir_sync,watch_order,dir_synced,removed_early;
static int fault(void)
{
    if(++calls!=fail_at) return 0;
    injected=1;errno=ENOSPC;return 1;
}
int __real_openat(int,const char *,int,...);
ssize_t __real_read(int,void *,size_t);
ssize_t __real_write(int,const void *,size_t);
int __real_fsync(int);
int __real_linkat(int,const char *,int,const char *,int);
int __real_unlinkat(int,const char *,int);
int __wrap_openat(int dir,const char *name,int flags,...)
{
    mode_t mode=0;
    if(flags&O_CREAT) {
        va_list ap;va_start(ap,flags);mode=(mode_t)va_arg(ap,int);va_end(ap);
    }
    if(fault()) return -1;
    return flags&O_CREAT?__real_openat(dir,name,flags,mode):__real_openat(dir,name,flags);
}
ssize_t __wrap_read(int fd,void *buf,size_t n)
{return fault()?-1:__real_read(fd,buf,n);}
ssize_t __wrap_write(int fd,const void *buf,size_t n)
{return fault()?-1:__real_write(fd,buf,n);}
int __wrap_fsync(int fd)
{
    struct stat st;
    int is_dir=!fstat(fd,&st) && S_ISDIR(st.st_mode);
    if(is_dir && fail_dir_sync) {fail_dir_sync=0;errno=ENOSPC;return -1;}
    if(fault()) return -1;
    int rc=__real_fsync(fd);
    if(!rc && is_dir) dir_synced=1;
    return rc;
}
int __wrap_linkat(int a,const char *b,int c,const char *d,int flags)
{return fault()?-1:__real_linkat(a,b,c,d,flags);}
int __wrap_unlinkat(int dir,const char *name,int flags)
{
    if(watch_order && !strcmp(name,R2_CI_NATIVE_SET_PENDING) && !dir_synced) removed_early=1;
    return fault()?-1:__real_unlinkat(dir,name,flags);
}
static int directory(char *path)
{
    assert(mkdtemp(path));
    int dir=open(path,O_RDONLY|O_DIRECTORY);
    assert(dir>=0 && !flock(dir,LOCK_EX|LOCK_NB));
    return dir;
}
static R2CICoordinator owner(void)
{
    R2CICoordinator c={0};
    memset(c.workspace.bytes,1,16);memset(c.queue.bytes,2,16);
    memset(c.target.bytes,3,16);memset(c.journal.bytes,4,16);
    return c;
}
static void finish(int dir,const char *path,const R2CICoordinator *c)
{
    R2CICoordinator saved={0};
    assert(r2_ci_native_set_read(dir,&saved)==1 && r2_ci_coordinator_same(c,&saved));
    assert(!unlinkat(dir,R2_CI_NATIVE_SET_MARKER,0));
    assert(!close(dir) && !rmdir(path));
}
static void retry_link_order(void)
{
    char path[]="/tmp/r2-witness-order-XXXXXX";
    int dir=directory(path);
    R2CICoordinator c=owner(),saved={0};
    unsigned char bytes[R2_CI_NATIVE_SET_BYTES];
    assert(!r2_ci_native_set_encode(&c,bytes));
    int fd=openat(dir,R2_CI_NATIVE_SET_PENDING,O_WRONLY|O_CREAT|O_EXCL,0600);
    assert(fd>=0 && write(fd,bytes,sizeof(bytes))==(ssize_t)sizeof(bytes));
    assert(!fsync(fd) && !close(fd));
    assert(!linkat(dir,R2_CI_NATIVE_SET_PENDING,dir,R2_CI_NATIVE_SET_MARKER,0));
    /* Retry an interrupted publication whose directory sync was not durable. */
    watch_order=1;dir_synced=0;removed_early=0;fail_dir_sync=1;
    assert(r2_ci_native_set_publish(dir,&c)==-1);
    assert(!removed_early && r2_ci_native_set_read(dir,&saved)==3);
    assert(r2_ci_coordinator_same(&c,&saved));
    assert(!r2_ci_native_set_publish(dir,&c) && !removed_early);
    watch_order=0;
    finish(dir,path,&c);
}
static unsigned publication_faults(void)
{
    unsigned tested=0;
    for(unsigned boundary=1;boundary<128;boundary++) {
        char path[]="/tmp/r2-witness-fault-XXXXXX";
        int dir=directory(path);
        R2CICoordinator c=owner(),saved={0},other=c;
        other.journal.bytes[0]^=1;
        calls=0;injected=0;fail_at=boundary;
        int rc=r2_ci_native_set_publish(dir,&c);
        fail_at=0;
        if(!injected) {assert(!rc);finish(dir,path,&c);return tested;}
        assert(rc==-1);tested++;
        int state=r2_ci_native_set_read(dir,&saved);
        assert(state>=0);
        struct stat before,after;
        if(state) {
            assert(r2_ci_coordinator_same(&c,&saved));
            assert(!fstatat(dir,state==2?R2_CI_NATIVE_SET_PENDING:R2_CI_NATIVE_SET_MARKER,&before,0));
            assert(r2_ci_native_set_publish(dir,&other)==-1);
            assert(r2_ci_native_set_read(dir,&saved)==state && r2_ci_coordinator_same(&c,&saved));
        }
        assert(!r2_ci_native_set_publish(dir,&c));
        assert(!fstatat(dir,R2_CI_NATIVE_SET_MARKER,&after,0));
        if(state) assert(before.st_dev==after.st_dev && before.st_ino==after.st_ino);
        finish(dir,path,&c);
    }
    abort();
}
int main(void)
{
    retry_link_order();
    printf("Witness retry ordering and %u injected publication failures passed.\n",publication_faults());
    return 0;
}
