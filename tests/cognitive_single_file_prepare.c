#define _POSIX_C_SOURCE 200809L
#include "r2_ci_scheduler_runtime.h"
#include <stdio.h>

/* Prepare the real disposable role set without starting the R2 process. */
int main(int argc,char **argv)
{
    if(argc!=5) {
        fprintf(stderr,"usage: %s NATIVE_DIR WORKSPACE QUEUE INDEX\n",argv[0]);
        return 2;
    }
    int fd=open(argv[1],O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
    if(fd<0) return 2;
    if(flock(fd,LOCK_EX|LOCK_NB)) {
        close(fd);
        return 2;
    }
    const size_t quota[R2_CI_WORKSPACE_CLASSES]={8,8,8,8,8};
    R2CISchedulerRuntime run={0};
    R2CIPrepare result=r2_ci_scheduler_open_native(&run,argv[2],argv[3],argv[4],quota,fd);
    r2_ci_scheduler_close(&run);
    if(close(fd)) return 2;
    if(result!=R2_CI_PREPARE_OK) fprintf(stderr,"role preparation failed: %d\n",result);
    return result;
}
