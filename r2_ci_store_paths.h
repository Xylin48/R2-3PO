#ifndef R2_CI_STORE_PATHS_H
#define R2_CI_STORE_PATHS_H
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <unistd.h>
#include <string.h>

/* Linux deployment path preflight. Walk directories without following
 * symbolic links, compare parent identities and leaf names even for
 * absent files, and reject sidecars without their owning main file.
 * This is under the cooperating native core directory lock in production;
 * it is not protection against arbitrary simultaneous external renames. */
/* The legacy work/queue/index path count is unchanged. Prepared split
 * callers explicitly supply work/queue/episodic/knowledge. */
enum { R2_CI_PATH_NAME_MAX=255, R2_CI_SQLITE_PATHS=4, R2_CI_STORE_ROLES=3,
       R2_CI_PREPARED_STORE_ROLES=4 };
typedef struct {
    struct stat parent,files[R2_CI_SQLITE_PATHS];
    int present[R2_CI_SQLITE_PATHS];
    char name[R2_CI_SQLITE_PATHS][R2_CI_PATH_NAME_MAX+1];
} R2CIStorePath;

static inline int r2_ci_store_same_file(const struct stat *a,const struct stat *b)
{return a->st_dev==b->st_dev && a->st_ino==b->st_ino;}

/* Open the exact parent without following symlinks. The caller owns
 * the returned directory descriptor, never a descriptor of a SQLite file. */
static inline int r2_ci_store_parent_open(const char *path,char leaf[R2_CI_PATH_NAME_MAX+1])
{
    if(!path || path[0]!='/' || !path[1] || !leaf) return -1;
    int dir=open("/",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0) return -1;
    const char *p=path+1;
    for(;;) {
        while(*p=='/') p++;
        const char *end=strchr(p,'/');
        size_t n=end?(size_t)(end-p):strlen(p);
        if(!n || n>R2_CI_PATH_NAME_MAX) goto done;
        memcpy(leaf,p,n);leaf[n]=0;
        if(!end) break;
        int next=openat(dir,leaf,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        if(next<0) goto done;
        close(dir);dir=next;p=end+1;
    }
    if(!strcmp(leaf,".") || !strcmp(leaf,"..")) goto done;
    return dir;
done:
    close(dir);return -1;
}

static inline int r2_ci_store_path_check(const char *path,R2CIStorePath *out)
{
    if(!out) return -1;
    *out=(R2CIStorePath){0};
    char leaf[R2_CI_PATH_NAME_MAX+1];
    int dir=r2_ci_store_parent_open(path,leaf),result=-1;
    if(dir<0) return -1;
    if(fstat(dir,&out->parent) || !S_ISDIR(out->parent.st_mode) ||
        faccessat(dir,".",W_OK|X_OK,AT_EACCESS)) goto done;
    static const char *const suffixes[R2_CI_SQLITE_PATHS]={"","-wal","-shm","-journal"};
    for(size_t i=0;i<R2_CI_SQLITE_PATHS;i++) {
        size_t a=strlen(leaf),b=strlen(suffixes[i]);
        if(a+b>R2_CI_PATH_NAME_MAX) goto done;
        memcpy(out->name[i],leaf,a);
        memcpy(out->name[i]+a,suffixes[i],b+1);
        struct stat *st=&out->files[i];
        if(fstatat(dir,out->name[i],st,AT_SYMLINK_NOFOLLOW)==0) {
            if(!S_ISREG(st->st_mode) || st->st_nlink!=1 ||
                faccessat(dir,out->name[i],R_OK|W_OK,AT_EACCESS) ||
                (i && !out->present[0])) goto done;
            out->present[i]=1;
        } else if(errno!=ENOENT) goto done;
    }
    result=0;
done:
    close(dir);return result;
}

static inline int r2_ci_store_role_count_valid(size_t count)
{
#ifdef R2_TEST_SINGLE_LAYOUT
    if(count==1) return 1;
#endif
    return count==R2_CI_STORE_ROLES || count==R2_CI_PREPARED_STORE_ROLES;
}

static inline int r2_ci_store_paths_check_count(const char *const *paths,
    R2CIStorePath *out,size_t count)
{
    if(!paths || !out || !r2_ci_store_role_count_valid(count)) return -1;
    for(size_t i=0;i<count;i++) {
        if(r2_ci_store_path_check(paths[i],&out[i])) return -1;
        for(size_t j=0;j<=i;j++) {
            int same_parent=r2_ci_store_same_file(&out[i].parent,&out[j].parent);
            for(size_t a=0;a<R2_CI_SQLITE_PATHS;a++)
                for(size_t b=0;b<R2_CI_SQLITE_PATHS;b++) {
                    if(i==j && a<=b) continue;
                    if((same_parent && !strcmp(out[i].name[a],out[j].name[b])) ||
                        (out[i].present[a] && out[j].present[b] &&
                         r2_ci_store_same_file(&out[i].files[a],&out[j].files[b]))) return -1;
                }
        }
    }
    return 0;
}

static inline int r2_ci_store_paths_check(const char *const paths[R2_CI_STORE_ROLES],
    R2CIStorePath out[R2_CI_STORE_ROLES])
{return r2_ci_store_paths_check_count(paths,out,R2_CI_STORE_ROLES);}

static inline int r2_ci_store_paths_check_prepared(const char *const paths[R2_CI_PREPARED_STORE_ROLES],
    R2CIStorePath out[R2_CI_PREPARED_STORE_ROLES])
{
    if(r2_ci_store_paths_check_count(paths,out,R2_CI_PREPARED_STORE_ROLES)) return -1;
    /* A prepared split is an existing placement, never a request to
       create a missing role or silently repair a partial installation. */
    for(size_t i=0;i<R2_CI_PREPARED_STORE_ROLES;i++)
        if(!out[i].present[0]) return -1;
    return 0;
}

static inline int r2_ci_store_paths_same_main(const R2CIStorePath *old,
    const R2CIStorePath *current,int allow_created)
{
    return r2_ci_store_same_file(&old->parent,&current->parent) &&
        !strcmp(old->name[0],current->name[0]) &&
        (old->present[0]?(current->present[0] &&
            r2_ci_store_same_file(&old->files[0],&current->files[0])):
            (allow_created || !current->present[0]));
}
/* Production cooperative ownership spans the native directory and all
 * configured derived parents. Borrow the native lock, never release it.
 * Independent installations sharing a derived parent are serialized.
 * Acquire without waiting so reversed directory orders cannot deadlock.
 * No separate replaceable lockfile or SQLite file descriptor is used. */
typedef struct {
    size_t count;
    int fd[R2_CI_PREPARED_STORE_ROLES];
    struct stat parent[R2_CI_PREPARED_STORE_ROLES];
} R2CIStoreLocks;

static inline void r2_ci_store_locks_release(R2CIStoreLocks *locks)
{
    if(!locks) return;
    while(locks->count) close(locks->fd[--locks->count]);
    *locks=(R2CIStoreLocks){0};
}

static inline int r2_ci_store_locks_acquire_count(const char *const *paths,
    const R2CIStorePath *checked,size_t count,int native,R2CIStoreLocks *out)
{
    if(!paths || !checked || !out || out->count || !r2_ci_store_role_count_valid(count)) return -1;
    struct stat root;
    if(fstat(native,&root) || !S_ISDIR(root.st_mode)) return -1;
    for(size_t i=0;i<count;i++) {
        char leaf[R2_CI_PATH_NAME_MAX+1];
        struct stat parent;
        int fd=r2_ci_store_parent_open(paths[i],leaf);
        if(fd<0) goto fail;
        if(fstat(fd,&parent) || !S_ISDIR(parent.st_mode) ||
            !r2_ci_store_same_file(&parent,&checked[i].parent) || strcmp(leaf,checked[i].name[0])) {
            close(fd);goto fail;
        }
        int held=r2_ci_store_same_file(&root,&parent);
        for(size_t j=0;!held && j<out->count;j++)
            held=r2_ci_store_same_file(&out->parent[j],&parent);
        if(held) {close(fd);continue;}
        int rc;
        do {rc=flock(fd,LOCK_EX|LOCK_NB);} while(rc<0 && errno==EINTR);
        if(rc<0) {close(fd);goto fail;}
        out->parent[out->count]=parent;
        out->fd[out->count++]=fd;
    }
    return 0;
fail:
    r2_ci_store_locks_release(out);return -1;
}

static inline int r2_ci_store_locks_acquire(const char *const paths[R2_CI_STORE_ROLES],
    const R2CIStorePath checked[R2_CI_STORE_ROLES],int native,R2CIStoreLocks *out)
{return r2_ci_store_locks_acquire_count(paths,checked,R2_CI_STORE_ROLES,native,out);}

static inline int r2_ci_store_locks_acquire_prepared(const char *const paths[R2_CI_PREPARED_STORE_ROLES],
    const R2CIStorePath checked[R2_CI_PREPARED_STORE_ROLES],int native,R2CIStoreLocks *out)
{
    if(!paths || !checked || !out || out->count) return -1;
    for(size_t i=0;i<R2_CI_PREPARED_STORE_ROLES;i++)
        if(!checked[i].present[0]) return -1;
    if(r2_ci_store_locks_acquire_count(paths,checked,R2_CI_PREPARED_STORE_ROLES,native,out)) return -1;
    R2CIStorePath current[R2_CI_PREPARED_STORE_ROLES];
    if(r2_ci_store_paths_check_prepared(paths,current)) goto fail;
    for(size_t i=0;i<R2_CI_PREPARED_STORE_ROLES;i++)
        if(!r2_ci_store_paths_same_main(&checked[i],&current[i],0)) goto fail;
    return 0;
fail:
    r2_ci_store_locks_release(out);return -1;
}
#endif
