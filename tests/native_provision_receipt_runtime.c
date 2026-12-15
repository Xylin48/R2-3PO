#define _POSIX_C_SOURCE 200809L
#include "r2_native_provision.h"
#include <stdio.h>
#include <string.h>
#include <sys/file.h>

/* Detached provisioning fixture; caller creates the disposable directory
 * and initializes its SQLite role schemas separately. No R2 core launch. */
int main(int argc,char **argv)
{
    if(argc!=3) return 2;
    int dir=open(argv[1],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0) return 2;
    if(flock(dir,LOCK_EX|LOCK_NB)) {close(dir);return 2;}
    int rc=-1;
    if(!strcmp(argv[2],"fresh")) rc=r2_native_provision_reserve(dir,R2_NATIVE_FRESH);
    else if(!strcmp(argv[2],"legacy")) rc=r2_native_provision_reserve(dir,R2_NATIVE_LEGACY);
    else if(!strcmp(argv[2],"complete")) rc=r2_native_provision_reserve(dir,R2_NATIVE_COMPLETE);
    else if(!strcmp(argv[2],"finish")) rc=r2_native_provision_finish(dir);
    if(close(dir)) return 2;
    printf("%d\n",rc);
    return rc?1:0;
}
