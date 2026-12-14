#ifndef R2_CI_PREPARED_NATIVE_OPEN_H
#define R2_CI_PREPARED_NATIVE_OPEN_H
#include "r2_ci_prepared_open.h"
#include "r2_ci_native_set.h"

/* The external format-3 manifest is a bounded regular file, never a
 * SQLite database or a witness inferred from the role files. No writes,
 * no symlink or hard-link substitution, and no unbounded stream read. */
static inline int r2_ci_prepared_manifest_stat_same(const struct stat *a,const struct stat *b)
{
    return S_ISREG(a->st_mode) && S_ISREG(b->st_mode) && a->st_nlink==1 && b->st_nlink==1 &&
        a->st_dev==b->st_dev && a->st_ino==b->st_ino && a->st_size==b->st_size &&
        a->st_mtim.tv_sec==b->st_mtim.tv_sec && a->st_mtim.tv_nsec==b->st_mtim.tv_nsec &&
        a->st_ctim.tv_sec==b->st_ctim.tv_sec && a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
}
static inline int r2_ci_prepared_manifest_read_file(const char *path,R2CIPreparedManifest *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedManifest){0};
    struct stat named,before,after;char bytes[1024],extra;
    if(!path || !*path || lstat(path,&named) || !S_ISREG(named.st_mode) || named.st_nlink!=1 ||
        named.st_size<=0 || named.st_size>(off_t)sizeof(bytes)) return -1;
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0) return -1;
    int ok=!fstat(fd,&before) && r2_ci_prepared_manifest_stat_same(&named,&before);
    size_t used=0;
    while(ok && used<(size_t)named.st_size) {
        ssize_t n=read(fd,bytes+used,(size_t)named.st_size-used);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) {ok=0;break;}
        used+=(size_t)n;
    }
    ssize_t tail=-1;
    if(ok) do {tail=read(fd,&extra,1);} while(tail<0 && errno==EINTR);
    if(ok) ok=tail==0 && !fstat(fd,&after) && r2_ci_prepared_manifest_stat_same(&before,&after) &&
        !lstat(path,&named) && r2_ci_prepared_manifest_stat_same(&after,&named);
    if(close(fd)) ok=0;
    return ok?r2_ci_prepared_manifest_decode(bytes,used,out):-1;
}
/* Reuse the original R2CISET1 reader. The prepared layout is opt-in and
 * existing-only: only a fully published native witness is accepted.
 * Absent, interrupted or ambiguous publication is not permission to
 * provision or complete a migration. The caller holds the original
 * native directory lock for the entire connection lifetime. */
static inline int r2_ci_prepared_connections_open_native(R2CIPreparedConnections *p,
    const char *const paths[4],int native,const char *manifest_path,const size_t quota[5])
{
    if(!p || p->opened || p->work || p->queue || p->episodic || p->knowledge || p->locks.count) return -1;
    R2CICoordinator original={0},again={0};R2CIPreparedManifest m={0},checked={0};
    if(r2_ci_native_set_read(native,&original)!=1 || r2_ci_prepared_manifest_read_file(manifest_path,&m)) return -1;
    unsigned char witness[4][16];
    const R2EvidenceGeneration *tokens[]={&original.workspace,&original.queue,&original.target,&original.journal};
    for(size_t i=0;i<4;i++) memcpy(witness[i],tokens[i]->bytes,16);
    if(r2_ci_prepared_connections_open(p,paths,native,&m,witness,quota)) return -1;
    /* Confirm the two independent configuration inputs after acquiring
       all derived-directory locks and verifying the actual role files. */
    if(r2_ci_native_set_read(native,&again)==1 && r2_ci_coordinator_same(&original,&again) &&
        !r2_ci_prepared_manifest_read_file(manifest_path,&checked) && !memcmp(&m,&checked,sizeof(m))) return 0;
    (void)r2_ci_prepared_connections_close(p);return -1;
}
#endif
