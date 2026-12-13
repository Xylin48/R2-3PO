#ifndef R2_CI_NATIVE_SET_H
#define R2_CI_NATIVE_SET_H
#include "r2_ci_coordinator.h"
#include "r2_native_provision.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

/* Native directory witness: no source payload, path or new database.
 * Version 1: eight ASCII bytes R2CISET1 followed by the four original
 * 16-byte identities, workspace, queue, target, journal. The caller
 * exclusively holds the native directory flock across all operations.
 * No valid established witness is overwritten. */
#define R2_CI_NATIVE_SET_MARKER R2_NATIVE_COGNITIVE_MARKER
#define R2_CI_NATIVE_SET_PENDING R2_NATIVE_COGNITIVE_PENDING
enum { R2_CI_NATIVE_SET_BYTES=72 };

static inline int r2_ci_native_set_encode(const R2CICoordinator *owner,
    unsigned char bytes[R2_CI_NATIVE_SET_BYTES])
{
    if(!owner || !bytes) return -1;
    const R2EvidenceGeneration *tokens[]={&owner->workspace,&owner->queue,&owner->target,&owner->journal};
    memcpy(bytes,"R2CISET1",8);
    for(size_t i=0;i<4;i++) {
        if(!r2_evidence_generation_valid(tokens[i])) return -1;
        memcpy(bytes+8+i*16,tokens[i]->bytes,16);
    }
    return 0;
}
static inline int r2_ci_native_set_decode(const unsigned char bytes[R2_CI_NATIVE_SET_BYTES],
    R2CICoordinator *out)
{
    if(!out || !bytes) return -1;
    *out=(R2CICoordinator){0};
    if(memcmp(bytes,"R2CISET1",8)) return -1;
    R2CICoordinator owner={0};
    R2EvidenceGeneration *tokens[]={&owner.workspace,&owner.queue,&owner.target,&owner.journal};
    for(size_t i=0;i<4;i++) {
        memcpy(tokens[i]->bytes,bytes+8+i*16,16);
        if(!r2_evidence_generation_valid(tokens[i])) return -1;
    }
    *out=owner;return 0;
}
static inline int r2_ci_native_set_stat(int dir,const char *name,struct stat *st)
{
    if(!fstatat(dir,name,st,AT_SYMLINK_NOFOLLOW)) return S_ISREG(st->st_mode)?1:-1;
    return errno==ENOENT?0:-1;
}
/* Return 0 absent, 1 published, 2 complete pending-only, 3 both names
 * of one interrupted publication, -1 malformed/ambiguous. No writes. */
static inline int r2_ci_native_set_read(int dir,R2CICoordinator *out)
{
    if(dir<0 || !out) return -1;
    *out=(R2CICoordinator){0};
    struct stat final,pending,actual,root;
    if(fstat(dir,&root) || !S_ISDIR(root.st_mode)) return -1;
    int a=r2_ci_native_set_stat(dir,R2_CI_NATIVE_SET_MARKER,&final);
    int b=r2_ci_native_set_stat(dir,R2_CI_NATIVE_SET_PENDING,&pending);
    if(a<0 || b<0) return -1;
    if(!a && !b) return 0;
    int state=a?(b?3:1):2;
    const struct stat *expected=a?&final:&pending;
    if((a && b && (final.st_dev!=pending.st_dev || final.st_ino!=pending.st_ino ||
                   final.st_nlink!=2 || pending.st_nlink!=2)) ||
       (state!=3 && expected->st_nlink!=1) ||
       expected->st_size!=R2_CI_NATIVE_SET_BYTES) return -1;
    int fd=openat(dir,a?R2_CI_NATIVE_SET_MARKER:R2_CI_NATIVE_SET_PENDING,
                  O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0) return -1;
    unsigned char bytes[R2_CI_NATIVE_SET_BYTES],extra;
    size_t used=0;int ok=!fstat(fd,&actual) && S_ISREG(actual.st_mode) &&
        actual.st_dev==expected->st_dev && actual.st_ino==expected->st_ino;
    while(ok && used<sizeof(bytes)) {
        ssize_t n=read(fd,bytes+used,sizeof(bytes)-used);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) {ok=0;break;}
        used+=(size_t)n;
    }
    ssize_t tail=-1;
    if(ok) do {tail=read(fd,&extra,1);} while(tail<0 && errno==EINTR);
    if(close(fd)) ok=0;
    return ok && tail==0 && !r2_ci_native_set_decode(bytes,out)?state:-1;
}

/* Publish or finish the SAME pending identity. A partial/mismatched
 * witness remains for operator review instead of authorizing replacement.
 * No scheduler work may become visible before this succeeds. */
static inline int r2_ci_native_set_publish(int dir,const R2CICoordinator *owner)
{
    unsigned char bytes[R2_CI_NATIVE_SET_BYTES];
    R2CICoordinator saved={0};
    if(r2_ci_native_set_encode(owner,bytes)) return -1;
    int state=r2_ci_native_set_read(dir,&saved);
    if(state<0 || (state && !r2_ci_coordinator_same(owner,&saved))) return -1;
    if(!state) {
        int fd=openat(dir,R2_CI_NATIVE_SET_PENDING,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(fd<0) return -1;
        size_t used=0;int ok=1;
        while(used<sizeof(bytes)) {
            ssize_t n=write(fd,bytes+used,sizeof(bytes)-used);
            if(n<0 && errno==EINTR) continue;
            if(n<=0) {ok=0;break;}
            used+=(size_t)n;
        }
        if(ok && fsync(fd)) ok=0;
        if(close(fd)) ok=0;
        if(!ok) {
            (void)unlinkat(dir,R2_CI_NATIVE_SET_PENDING,0);
            (void)fsync(dir);return -1;
        }
        state=r2_ci_native_set_read(dir,&saved);
        if(state!=2 || !r2_ci_coordinator_same(owner,&saved)) return -1;
    }
    if(state==2) {
        int fd=openat(dir,R2_CI_NATIVE_SET_PENDING,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
        if(fd<0) return -1;
        int synced=fsync(fd),closed=close(fd);
        if(synced || closed || linkat(dir,R2_CI_NATIVE_SET_PENDING,dir,R2_CI_NATIVE_SET_MARKER,0)) return -1;
        state=3;
    }
    /* Both names may survive a failed directory sync. Establish the
     * final link durably before retiring pending, including on retry. */
    if(state==3) {
        if(fsync(dir) || unlinkat(dir,R2_CI_NATIVE_SET_PENDING,0)) return -1;
    }
    if(fsync(dir)) return -1;
    return r2_ci_native_set_read(dir,&saved)==1 && r2_ci_coordinator_same(owner,&saved)?0:-1;
}
#endif
