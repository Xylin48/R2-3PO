#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include "r2_ci_store_paths.h"

static void path_join(char *out,size_t cap,const char *dir,const char *leaf)
{
    int n=snprintf(out,cap,"%s/%s",dir,leaf);
    assert(n>0 && (size_t)n<cap);
}
static void create_file(const char *path)
{
    int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    assert(fd>=0 && close(fd)==0);
}
static int directory(const char *path)
{
    int fd=open(path,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(fd>=0);return fd;
}
static void expect_unlocked(const char *path)
{
    int fd=directory(path);
    assert(flock(fd,LOCK_EX|LOCK_NB)==0 && close(fd)==0);
}
int main(void)
{
    char root[]="/tmp/r2-ci-prepared-paths.XXXXXX";
    assert(mkdtemp(root));
    char dirs[5][512],main_path[4][512],alternate[512],backup[512];
    const char *paths[4];
    R2CIStorePath checked[R2_CI_PREPARED_STORE_ROLES];
    R2CIStorePath legacy[R2_CI_STORE_ROLES];
    R2CIStoreLocks locks={0};
    static const char *const names[]={"native","work","queue","episodic","knowledge"};
    for(size_t i=0;i<5;i++) {
        path_join(dirs[i],sizeof(dirs[i]),root,names[i]);
        assert(mkdir(dirs[i],0700)==0);
        if(i) {
            path_join(main_path[i-1],sizeof(main_path[i-1]),dirs[i],"main.db");
            paths[i-1]=main_path[i-1];
        }
    }
    int native=directory(dirs[0]);
    assert(flock(native,LOCK_EX|LOCK_NB)==0);
    assert(R2_CI_STORE_ROLES==3 && R2_CI_PREPARED_STORE_ROLES==4);
    /* Default startup may create missing stores; prepared startup may not. */
    assert(r2_ci_store_paths_check(paths,legacy)==0);
    assert(r2_ci_store_paths_check_prepared(paths,checked)==-1);
    assert(r2_ci_store_locks_acquire_prepared(paths,checked,native,&locks)==-1);
    assert(locks.count==0);
    for(size_t i=0;i<4;i++) create_file(paths[i]);
    assert(r2_ci_store_paths_check_prepared(paths,checked)==0);
    assert(r2_ci_store_locks_acquire_prepared(paths,checked,native,&locks)==0);
    assert(locks.count==4);
    for(size_t i=1;i<5;i++) {
        int fd=directory(dirs[i]);
        assert(flock(fd,LOCK_EX|LOCK_NB)==-1 && errno==EWOULDBLOCK);
        assert(close(fd)==0);
    }
    r2_ci_store_locks_release(&locks);
    for(size_t i=1;i<5;i++) expect_unlocked(dirs[i]);
    /* A busy fourth parent unwinds the acquired prefix. */
    int busy=directory(dirs[4]);
    assert(flock(busy,LOCK_EX|LOCK_NB)==0);
    assert(r2_ci_store_locks_acquire_prepared(paths,checked,native,&locks)==-1);
    assert(locks.count==0);
    for(size_t i=1;i<4;i++) expect_unlocked(dirs[i]);
    assert(close(busy)==0);
    /* Replacing the checked fourth file must not authorize it. */
    path_join(backup,sizeof(backup),dirs[4],"backup.db");
    assert(rename(paths[3],backup)==0);
    create_file(paths[3]);
    assert(r2_ci_store_locks_acquire_prepared(paths,checked,native,&locks)==-1);
    assert(locks.count==0);
    for(size_t i=1;i<5;i++) expect_unlocked(dirs[i]);
    assert(unlink(paths[3])==0 && rename(backup,paths[3])==0);
    /* Fourth role participates in same-parent/sidecar and inode checks. */
    const char *saved=paths[3];
    paths[3]=paths[2];
    assert(r2_ci_store_paths_check_prepared(paths,checked)==-1);
    path_join(alternate,sizeof(alternate),dirs[3],"main.db-wal");
    create_file(alternate);paths[3]=alternate;
    assert(r2_ci_store_paths_check_prepared(paths,checked)==-1);
    assert(unlink(alternate)==0);
    path_join(alternate,sizeof(alternate),dirs[4],"alias.db");
    assert(symlink(paths[2],alternate)==0);
    assert(r2_ci_store_paths_check_prepared(paths,checked)==-1);
    assert(unlink(alternate)==0 && link(paths[2],alternate)==0);
    assert(r2_ci_store_paths_check_prepared(paths,checked)==-1);
    assert(unlink(alternate)==0);
    paths[3]=saved;
    /* Reuse a native parent without taking or releasing its borrowed lock. */
    path_join(alternate,sizeof(alternate),dirs[0],"knowledge.db");
    create_file(alternate);paths[3]=alternate;
    assert(r2_ci_store_paths_check_prepared(paths,checked)==0);
    assert(r2_ci_store_locks_acquire_prepared(paths,checked,native,&locks)==0);
    assert(locks.count==3);
    r2_ci_store_locks_release(&locks);
    int probe=directory(dirs[0]);
    assert(flock(probe,LOCK_EX|LOCK_NB)==-1 && errno==EWOULDBLOCK);
    assert(close(probe)==0 && unlink(alternate)==0);
    /* Shared non-native parent is locked only once. */
    path_join(alternate,sizeof(alternate),dirs[3],"knowledge.db");
    create_file(alternate);paths[3]=alternate;
    assert(r2_ci_store_paths_check_prepared(paths,checked)==0);
    assert(r2_ci_store_locks_acquire_prepared(paths,checked,native,&locks)==0);
    assert(locks.count==3);
    r2_ci_store_locks_release(&locks);
    assert(unlink(alternate)==0);paths[3]=saved;
    assert(r2_ci_store_paths_check(paths,legacy)==0);
    assert(r2_ci_store_locks_acquire(paths,legacy,native,&locks)==0 && locks.count==3);
    r2_ci_store_locks_release(&locks);
    assert(r2_ci_store_paths_check_count(paths,checked,0)==-1);
    assert(r2_ci_store_paths_check_count(paths,checked,5)==-1);
    assert(r2_ci_store_locks_acquire_count(paths,checked,5,native,&locks)==-1);
    assert(close(native)==0);
    for(size_t i=0;i<4;i++) assert(unlink(paths[i])==0);
    for(size_t i=0;i<5;i++) assert(rmdir(dirs[i])==0);
    assert(rmdir(root)==0);
    puts("prepared store paths: PASS");
    return 0;
}
