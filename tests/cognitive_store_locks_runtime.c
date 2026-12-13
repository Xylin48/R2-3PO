#define _POSIX_C_SOURCE 200809L
#include "r2_ci_store_paths.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static int lock_dir(const char *path)
{
    int fd=open(path,O_RDONLY|O_DIRECTORY);
    assert(fd>=0 && !flock(fd,LOCK_EX|LOCK_NB));
    return fd;
}
static void path_join(char out[512],const char *parent,const char *name)
{
    int n=snprintf(out,512,"%s/%s",parent,name);
    assert(n>0 && n<512);
}
int main(void)
{
    char base[]="/tmp/r2-ci-parent-lease-XXXXXX";
    assert(mkdtemp(base));
    char native[512],first[512],last[512],moved[512],alias[512],work[512],queue[512],index[512];
    path_join(native,base,"native");path_join(first,base,"first");path_join(last,base,"last");
    path_join(moved,base,"moved");path_join(alias,base,"alias");
    assert(!mkdir(native,0700) && !mkdir(first,0700) && !mkdir(last,0700));
    int root=lock_dir(native);
    path_join(work,native,"work.db");path_join(queue,first,"queue.db");path_join(index,last,"index.db");
    const char *paths[]={work,queue,index};
    R2CIStorePath checked[3];R2CIStoreLocks locks={0};
    assert(!r2_ci_store_paths_check(paths,checked));
    int busy=lock_dir(last);
    assert(r2_ci_store_locks_acquire(paths,checked,root,&locks)==-1 && !locks.count);
    int recovered=lock_dir(first);
    assert(!close(recovered) && !close(busy));
    assert(!r2_ci_store_locks_acquire(paths,checked,root,&locks) && locks.count==2);
    int probe=open(first,O_RDONLY|O_DIRECTORY);
    assert(probe>=0 && flock(probe,LOCK_EX|LOCK_NB)==-1 && errno==EWOULDBLOCK);
    r2_ci_store_locks_release(&locks);
    assert(!locks.count && !flock(probe,LOCK_EX|LOCK_NB) && !close(probe));
    probe=open(native,O_RDONLY|O_DIRECTORY);
    assert(probe>=0 && flock(probe,LOCK_EX|LOCK_NB)==-1 && errno==EWOULDBLOCK && !close(probe));
    path_join(index,first,"index.db");
    assert(!r2_ci_store_paths_check(paths,checked));
    assert(!r2_ci_store_locks_acquire(paths,checked,root,&locks) && locks.count==1);
    r2_ci_store_locks_release(&locks);
    assert(!rename(first,moved) && !mkdir(first,0700));
    assert(r2_ci_store_locks_acquire(paths,checked,root,&locks)==-1 && !locks.count);
    assert(!rmdir(first) && !rename(moved,first));
    assert(!symlink(first,alias));
    path_join(index,alias,"index.db");
    assert(r2_ci_store_paths_check(paths,checked)==-1);
    assert(!unlink(alias));
    assert(!close(root) && !rmdir(native) && !rmdir(first) && !rmdir(last) && !rmdir(base));
    puts("Derived directory lease: contention, unwind, borrowed lock, deduplication, moved parent and symlink passed.");
    return 0;
}
