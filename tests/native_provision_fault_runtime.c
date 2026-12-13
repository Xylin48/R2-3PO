#define _POSIX_C_SOURCE 200809L
#include "r2_native_provision.h"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>

/* Inject one actual syscall failure at each reachable boundary. The
 * production header is unmodified by test hooks; GNU ld wraps only
 * calls from this fixture. No live directory or disk filling is used. */
static unsigned calls,fail_at;
static int injected;
static int fault(void)
{
    if(++calls!=fail_at) return 0;
    injected=1;errno=ENOSPC;return 1;
}
int __real_openat(int,const char *,int,...);
int __real_fsync(int);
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
int __wrap_fsync(int fd)
{return fault()?-1:__real_fsync(fd);}
int __wrap_unlinkat(int dir,const char *name,int flags)
{return fault()?-1:__real_unlinkat(dir,name,flags);}

static int directory(char *path)
{
    assert(mkdtemp(path));
    int dir=open(path,O_RDONLY|O_DIRECTORY);
    assert(dir>=0 && !flock(dir,LOCK_EX|LOCK_NB));
    return dir;
}
static void put(int dir,const char *name,const char *data,int exclusive)
{
    int fd=openat(dir,name,O_WRONLY|(exclusive?(O_CREAT|O_EXCL):O_APPEND),0600);
    assert(fd>=0 && write(fd,data,strlen(data))==(ssize_t)strlen(data) && !close(fd));
}
static void remove_set(int dir,const char *path)
{
    for(size_t i=0;i<R2_NATIVE_STORE_COUNT;i++) assert(!unlinkat(dir,r2_native_store_names[i],0));
    assert(!unlinkat(dir,R2_NATIVE_INITIALIZED,0));
    assert(!close(dir) && !rmdir(path));
}
static void assert_final(int dir)
{
    R2NativeProvision p={0};
    assert(!r2_native_provision_read(dir,&p) && p.established && !p.fresh && !p.legacy && !p.reserved);
}
static unsigned exercise(R2NativeProvisionMode mode,int finish)
{
    unsigned tested=0;
    for(unsigned boundary=1;;boundary++) {
        char path[]="/tmp/r2-provision-fault-XXXXXX";
        int dir=directory(path);
        struct stat before[R2_NATIVE_STORE_COUNT],after;
        int existed[R2_NATIVE_STORE_COUNT]={0};
        int legacy=mode==R2_NATIVE_LEGACY;
        if(legacy) put(dir,r2_native_store_names[0],"legacy bytes",1);
        if(finish) {
            assert(!r2_native_provision_reserve(dir,mode));
            for(size_t i=legacy?1:0;i<R2_NATIVE_STORE_COUNT;i++) put(dir,r2_native_store_names[i],"committed",0);
        }
        for(size_t i=0;i<R2_NATIVE_STORE_COUNT;i++) existed[i]=r2_native_provision_role(dir,i,&before[i]);
        calls=0;injected=0;fail_at=boundary;
        int rc=finish?r2_native_provision_finish(dir):r2_native_provision_reserve(dir,mode);
        fail_at=0;
        if(injected) {assert(rc==-1);tested++;} else assert(rc==0);
        /* Retain every surviving inode and original native payload. */
        for(size_t i=0;i<R2_NATIVE_STORE_COUNT;i++) {
            int present=r2_native_provision_role(dir,i,&after);
            assert(present>=0);
            if(existed[i]) assert(present==1 && before[i].st_ino==after.st_ino && before[i].st_size==after.st_size);
            if(present) {before[i]=after;existed[i]=1;}
        }
        /* Retry the exact operation after the one failure. No unlink or
           truncation of an owner is allowed in either attempt. */
        if(!finish) {
            assert(!r2_native_provision_reserve(dir,mode));
            for(size_t i=0;i<R2_NATIVE_STORE_COUNT;i++) {
                assert(r2_native_provision_role(dir,i,&after)==1);
                if(existed[i]) assert(after.st_ino==before[i].st_ino && after.st_size==before[i].st_size);
                if(!legacy || i) put(dir,r2_native_store_names[i],"committed",0);
            }
        }
        assert(!r2_native_provision_finish(dir));
        assert_final(dir);
        if(legacy) {
            char bytes[13]={0};
            int fd=openat(dir,r2_native_store_names[0],O_RDONLY);
            assert(fd>=0 && read(fd,bytes,12)==12 && !strcmp(bytes,"legacy bytes") && !close(fd));
        }
        remove_set(dir,path);
        if(!injected) break;
    }
    return tested;
}
static void surviving_witness(void)
{
    char path[]="/tmp/r2-provision-witness-XXXXXX";
    int dir=directory(path);
    put(dir,R2_NATIVE_COGNITIVE_PENDING,"partial",1);
    assert(r2_native_provision_reserve(dir,R2_NATIVE_FRESH)==-1);
    assert(faccessat(dir,r2_native_store_names[0],F_OK,0)==-1);
    assert(faccessat(dir,R2_NATIVE_PROVISION_FRESH,F_OK,0)==-1);
    put(dir,r2_native_store_names[0],"legacy bytes",1);
    assert(r2_native_provision_reserve(dir,R2_NATIVE_LEGACY)==-1);
    assert(faccessat(dir,r2_native_store_names[1],F_OK,0)==-1);
    assert(!unlinkat(dir,R2_NATIVE_COGNITIVE_PENDING,0));
    assert(!r2_native_provision_reserve(dir,R2_NATIVE_LEGACY));
    /* A witness cannot legitimately appear before native completion. */
    put(dir,R2_NATIVE_COGNITIVE_MARKER,"retained",1);
    assert(r2_native_provision_reserve(dir,R2_NATIVE_LEGACY)==-1);
    assert(!unlinkat(dir,R2_NATIVE_COGNITIVE_MARKER,0));
    for(size_t i=1;i<R2_NATIVE_STORE_COUNT;i++) put(dir,r2_native_store_names[i],"committed",0);
    assert(!r2_native_provision_finish(dir));
    remove_set(dir,path);
}
int main(void)
{
    unsigned fresh=exercise(R2_NATIVE_FRESH,0),legacy=exercise(R2_NATIVE_LEGACY,0);
    unsigned finish_fresh=exercise(R2_NATIVE_FRESH,1),finish_legacy=exercise(R2_NATIVE_LEGACY,1);
    surviving_witness();
    printf("Injected syscall failures: fresh=%u legacy=%u finish-fresh=%u finish-legacy=%u total=%u; witness rejection passed.\n",
           fresh,legacy,finish_fresh,finish_legacy,fresh+legacy+finish_fresh+finish_legacy);
    return 0;
}
