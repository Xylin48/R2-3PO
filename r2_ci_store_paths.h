#ifndef R2_CI_STORE_PATHS_H
#define R2_CI_STORE_PATHS_H
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>

/* Linux deployment path preflight. Walk directories without following
 * symbolic links, compare parent identities and leaf names even for
 * absent files, and reject sidecars without their owning main file.
 * This is under the cooperating native core directory lock in production;
 * it is not protection against arbitrary simultaneous external renames. */
enum { R2_CI_PATH_NAME_MAX=255, R2_CI_SQLITE_PATHS=4, R2_CI_STORE_ROLES=3 };
typedef struct {
    struct stat parent,files[R2_CI_SQLITE_PATHS];
    int present[R2_CI_SQLITE_PATHS];
    char name[R2_CI_SQLITE_PATHS][R2_CI_PATH_NAME_MAX+1];
} R2CIStorePath;

static inline int r2_ci_store_same_file(const struct stat *a,const struct stat *b)
{return a->st_dev==b->st_dev && a->st_ino==b->st_ino;}

static inline int r2_ci_store_path_check(const char *path,R2CIStorePath *out)
{
    if(!out) return -1;
    *out=(R2CIStorePath){0};
    if(!path || path[0]!='/' || !path[1]) return -1;
    int dir=open("/",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0) return -1;
    const char *p=path+1;int result=-1;
    char leaf[R2_CI_PATH_NAME_MAX+1];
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
    if(!strcmp(leaf,".") || !strcmp(leaf,"..") ||
        fstat(dir,&out->parent) || !S_ISDIR(out->parent.st_mode) ||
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

static inline int r2_ci_store_paths_check(const char *const paths[R2_CI_STORE_ROLES],
    R2CIStorePath out[R2_CI_STORE_ROLES])
{
    for(size_t i=0;i<R2_CI_STORE_ROLES;i++) {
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

static inline int r2_ci_store_paths_same_main(const R2CIStorePath *old,
    const R2CIStorePath *current,int allow_created)
{
    return r2_ci_store_same_file(&old->parent,&current->parent) &&
        !strcmp(old->name[0],current->name[0]) &&
        (old->present[0]?(current->present[0] &&
            r2_ci_store_same_file(&old->files[0],&current->files[0])):
            (allow_created || !current->present[0]));
}
#endif
