#define _POSIX_C_SOURCE 200809L
#include "r2_native_provision.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>

static int new_directory(char *dir)
{
    assert(mkdtemp(dir));
    int fd=open(dir,O_RDONLY|O_DIRECTORY);
    assert(fd>=0 && !flock(fd,LOCK_EX|LOCK_NB));
    return fd;
}
static void touch_role(int dir,size_t role,const char *text)
{
    int fd=openat(dir,r2_native_store_names[role],O_WRONLY|O_CREAT|O_EXCL,0600);
    assert(fd>=0);
    if(text) assert(write(fd,text,strlen(text))==(ssize_t)strlen(text));
    assert(!close(fd));
}
static void initialize_role(int dir,size_t role)
{
    int fd=openat(dir,r2_native_store_names[role],O_WRONLY|O_APPEND);
    assert(fd>=0 && write(fd,"committed",9)==9 && !close(fd));
}
static void remove_roles(int dir)
{
    for(size_t i=0;i<R2_NATIVE_STORE_COUNT;i++) assert(!unlinkat(dir,r2_native_store_names[i],0));
}
int main(void)
{
    char fresh[]="/tmp/r2-native-fresh-XXXXXX";
    int dir=new_directory(fresh);
    R2NativeProvision state={0};
    assert(!r2_native_provision_read(dir,&state) && !state.established && !state.reserved);
    assert(!r2_native_publish_empty(dir,R2_NATIVE_PROVISION_FRESH));
    touch_role(dir,0,NULL);touch_role(dir,3,NULL);
    assert(!r2_native_provision_reserve(dir,R2_NATIVE_FRESH));
    assert(!r2_native_provision_read(dir,&state) && state.fresh && state.reserved);
    struct stat original,after;
    assert(r2_native_provision_role(dir,0,&original)==1 && !original.st_size);
    initialize_role(dir,0);initialize_role(dir,3);
    assert(!r2_native_provision_reserve(dir,R2_NATIVE_FRESH));
    assert(r2_native_provision_role(dir,0,&after)==1 && after.st_ino==original.st_ino && after.st_size==9);
    assert(r2_native_provision_finish(dir)==-1); /* remaining roles not initialized */
    assert(!renameat(dir,r2_native_store_names[3],dir,"saved"));
    assert(r2_native_provision_reserve(dir,R2_NATIVE_FRESH)==-1 &&
        faccessat(dir,r2_native_store_names[3],F_OK,0)!=0);
    assert(!renameat(dir,"saved",dir,r2_native_store_names[3]));
    for(size_t i=1;i<R2_NATIVE_STORE_COUNT;i++) if(i!=3) initialize_role(dir,i);
    assert(!r2_native_provision_finish(dir) && !r2_native_provision_read(dir,&state) &&
        state.established && !state.fresh && !state.legacy && !state.reserved);
    assert(r2_native_provision_reserve(dir,R2_NATIVE_FRESH)==-1);
    remove_roles(dir);assert(!unlinkat(dir,R2_NATIVE_INITIALIZED,0) && !close(dir) && !rmdir(fresh));

    char legacy[]="/tmp/r2-native-legacy-XXXXXX";
    dir=new_directory(legacy);
    touch_role(dir,0,"legacy bytes");
    assert(!r2_native_publish_empty(dir,R2_NATIVE_PROVISION_LEGACY));
    touch_role(dir,4,NULL);
    assert(!r2_native_provision_reserve(dir,R2_NATIVE_LEGACY));
    assert(r2_native_provision_role(dir,0,&original)==1 && original.st_size==12);
    for(size_t i=1;i<R2_NATIVE_STORE_COUNT;i++) initialize_role(dir,i);
    assert(!r2_native_provision_finish(dir));
    assert(r2_native_provision_role(dir,0,&after)==1 && after.st_ino==original.st_ino && after.st_size==12);
    remove_roles(dir);assert(!unlinkat(dir,R2_NATIVE_INITIALIZED,0) && !close(dir) && !rmdir(legacy));

    char ambiguous[]="/tmp/r2-native-ambiguous-XXXXXX";
    dir=new_directory(ambiguous);
    touch_role(dir,0,"original");touch_role(dir,1,"unmarked partial");
    assert(r2_native_provision_reserve(dir,R2_NATIVE_LEGACY)==-1);
    assert(r2_native_marker_exists(dir,R2_NATIVE_PROVISION_LEGACY,1)==0);
    assert(!unlinkat(dir,r2_native_store_names[0],0) && !unlinkat(dir,r2_native_store_names[1],0));
    assert(!r2_native_publish_empty(dir,R2_NATIVE_PROVISION_FRESH));
    touch_role(dir,1,"unexpected");
    assert(r2_native_provision_reserve(dir,R2_NATIVE_FRESH)==-1 &&
        faccessat(dir,r2_native_store_names[0],F_OK,0)!=0);
    assert(!unlinkat(dir,r2_native_store_names[1],0) &&
        !unlinkat(dir,R2_NATIVE_PROVISION_FRESH,0) && !close(dir) && !rmdir(ambiguous));
    puts("Native database reservation fixture passed.");
    return 0;
}
