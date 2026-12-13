#ifndef R2_NATIVE_PROVISION_H
#define R2_NATIVE_PROVISION_H
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <sys/stat.h>
#include <unistd.h>

/* Provisioning is a native directory operation, shared by both core builds.
 * Caller exclusively owns the native directory flock. Before any owner opens
 * a database for writing, reserve every initially absent role and publish a
 * durable reservation witness. Thereafter a missing role is NOT a request
 * to create another file. No database payload is opened or modified here. */
#define R2_NATIVE_INITIALIZED ".r2-database-set-initialized"
#define R2_NATIVE_PROVISION_FRESH ".r2-database-set-provision-fresh-v1"
#define R2_NATIVE_PROVISION_LEGACY ".r2-database-set-provision-legacy-v1"
#define R2_NATIVE_PROVISION_RESERVED ".r2-database-set-provision-reserved-v1"
#define R2_NATIVE_COGNITIVE_MARKER ".r2-cognitive-set-v1"
#define R2_NATIVE_COGNITIVE_PENDING ".r2-cognitive-set-v1.pending"
enum { R2_NATIVE_STORE_COUNT=5 };
typedef enum {R2_NATIVE_FRESH=1,R2_NATIVE_LEGACY,R2_NATIVE_COMPLETE} R2NativeProvisionMode;
typedef struct {int established,fresh,legacy,reserved;} R2NativeProvision;
static const char *const r2_native_store_names[R2_NATIVE_STORE_COUNT]={
    "r2_memory.db","r2_reality.db","r2_fridge.db","r2_rewards.db","r2_addictions.db"
};

static inline int r2_native_marker_exists(int dir,const char *name,int empty)
{
    struct stat st;
    if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)) return errno==ENOENT?0:-1;
    return S_ISREG(st.st_mode) && st.st_nlink==1 && (!empty || !st.st_size)?1:-1;
}
static inline int r2_native_provision_read(int dir,R2NativeProvision *out)
{
    if(!out || dir<0) return -1;
    *out=(R2NativeProvision){0};struct stat st;
    if(fstat(dir,&st) || !S_ISDIR(st.st_mode)) return -1;
    R2NativeProvision p={
        .established=r2_native_marker_exists(dir,R2_NATIVE_INITIALIZED,0),
        .fresh=r2_native_marker_exists(dir,R2_NATIVE_PROVISION_FRESH,1),
        .legacy=r2_native_marker_exists(dir,R2_NATIVE_PROVISION_LEGACY,1),
        .reserved=r2_native_marker_exists(dir,R2_NATIVE_PROVISION_RESERVED,1)};
    if(p.established<0 || p.fresh<0 || p.legacy<0 || p.reserved<0 || (p.fresh && p.legacy)) return -1;
    *out=p;return 0;
}
static inline R2NativeProvisionMode r2_native_provision_mode(const R2NativeProvision *p)
{return p->fresh?R2_NATIVE_FRESH:p->legacy?R2_NATIVE_LEGACY:R2_NATIVE_COMPLETE;}

static inline int r2_native_publish_empty(int dir,const char *name)
{
    int fd=openat(dir,name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(fd<0) {
        /* Reopen a marker from an interrupted fsync, not a different file. */
        if(errno!=EEXIST || r2_native_marker_exists(dir,name,1)!=1) return -1;
        fd=openat(dir,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
        if(fd<0) return -1;
    }
    int synced=fsync(fd),closed=close(fd);
    return synced || closed || fsync(dir)?-1:0;
}

static inline int r2_native_provision_role(int dir,size_t role,struct stat *st)
{
    if(role>=R2_NATIVE_STORE_COUNT) return -1;
    if(fstatat(dir,r2_native_store_names[role],st,AT_SYMLINK_NOFOLLOW)) return errno==ENOENT?0:-1;
    return S_ISREG(st->st_mode) && st->st_nlink==1?1:-1;
}

/* The cognitive witness is published only after native initialization.
 * Its presence (even malformed) contradicts a fresh or memory-only
 * provisioning intent. Established native starts remain independent of
 * the optional extension. Do not follow or read the witness here. */
static inline int r2_native_provision_prior_cognitive(int dir)
{
    struct stat st;
    const char *names[]={R2_NATIVE_COGNITIVE_MARKER,R2_NATIVE_COGNITIVE_PENDING};
    for(size_t i=0;i<sizeof(names)/sizeof(names[0]);i++) {
        if(!fstatat(dir,names[i],&st,AT_SYMLINK_NOFOLLOW)) return 1;
        if(errno!=ENOENT) return -1;
    }
    return 0;
}

/* A reservation-only interruption may leave empty files. Before the
 * reservation witness exists, nonempty files other than the original
 * legacy memory store are ambiguous and cannot be silently adopted. */
static inline int r2_native_provision_reserve(int dir,R2NativeProvisionMode mode)
{
    R2NativeProvision p={0};
    if(r2_native_provision_read(dir,&p) || p.established ||
        mode<R2_NATIVE_FRESH || mode>R2_NATIVE_COMPLETE ||
        ((p.fresh || p.legacy || p.reserved) && r2_native_provision_mode(&p)!=mode)) return -1;
    if(mode!=R2_NATIVE_COMPLETE && r2_native_provision_prior_cognitive(dir)!=0) return -1;
    int prior=p.fresh || p.legacy;
    int present[R2_NATIVE_STORE_COUNT]={0};
    for(size_t i=0;i<R2_NATIVE_STORE_COUNT;i++) {
        struct stat st;
        present[i]=r2_native_provision_role(dir,i,&st);
        if(present[i]<0) return -1;
        int original=mode==R2_NATIVE_COMPLETE || (mode==R2_NATIVE_LEGACY && i==0);
        if(original) {
            if(!present[i] || st.st_size<=0) return -1;
        } else if(p.reserved) {
            if(!present[i]) return -1;
        } else if(present[i] && (!prior || st.st_size!=0)) return -1;
    }
    if(p.reserved) return r2_native_publish_empty(dir,R2_NATIVE_PROVISION_RESERVED);
    if(mode!=R2_NATIVE_COMPLETE &&
        r2_native_publish_empty(dir,mode==R2_NATIVE_FRESH?R2_NATIVE_PROVISION_FRESH:R2_NATIVE_PROVISION_LEGACY)) return -1;
    for(size_t i=0;i<R2_NATIVE_STORE_COUNT;i++) {
        if(present[i]) continue;
        int fd=openat(dir,r2_native_store_names[i],O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
        if(fd<0) return -1;
        int synced=fsync(fd),closed=close(fd);
        if(synced || closed) return -1;
    }
    /* Include previously created placeholders in the sync after restart. */
    for(size_t i=0;i<R2_NATIVE_STORE_COUNT;i++) {
        int original=mode==R2_NATIVE_COMPLETE || (mode==R2_NATIVE_LEGACY && i==0);
        if(original) continue;
        int fd=openat(dir,r2_native_store_names[i],O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
        if(fd<0) return -1;
        struct stat st;int ok=!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_nlink==1 && !st.st_size;
        int synced=ok?fsync(fd):-1,closed=close(fd);
        if(!ok || synced || closed) return -1;
    }
    if(fsync(dir)) return -1;
    return r2_native_publish_empty(dir,R2_NATIVE_PROVISION_RESERVED);
}

/* Only the core, after validating every owner's committed schema, may
 * finalize. The established marker is durable before removing intent.
 * A crash between these operations leaves an ordinary established set. */
static inline int r2_native_provision_finish(int dir)
{
    R2NativeProvision p={0};
    if(r2_native_provision_read(dir,&p) || (!p.established && !p.reserved)) return -1;
    for(size_t i=0;i<R2_NATIVE_STORE_COUNT;i++) {
        struct stat st;
        if(r2_native_provision_role(dir,i,&st)!=1 || st.st_size<=0) return -1;
    }
    if(!p.established && r2_native_publish_empty(dir,R2_NATIVE_INITIALIZED)) return -1;
    /* A prior publication may have failed before syncing the marker.
       Re-sync the existing inode before clearing any provisional state. */
    int fd=openat(dir,R2_NATIVE_INITIALIZED,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0) return -1;
    int synced=fsync(fd),closed=close(fd);
    if(synced || closed || fsync(dir)) return -1;
    if(p.fresh && unlinkat(dir,R2_NATIVE_PROVISION_FRESH,0)) return -1;
    if(p.legacy && unlinkat(dir,R2_NATIVE_PROVISION_LEGACY,0)) return -1;
    if(p.reserved && unlinkat(dir,R2_NATIVE_PROVISION_RESERVED,0)) return -1;
    return fsync(dir)?-1:0;
}
#endif
