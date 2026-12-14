#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_native_open.h"
int main(int argc,char **argv)
{
    if(argc!=8) return 2;
    int native=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(native<0 || flock(native,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    const char *mode=argv[7];size_t quota[]={2,2,2,2,2};int result=-1;
    if(!strcmp(mode,"quota")) quota[0]=1;
    if(!strcmp(mode,"read")) {
        R2CICoordinator owner={0};result=r2_ci_native_set_read(native,&owner);
    } else {
        R2CIPreparedConnections p={0};int rc=r2_ci_prepared_connections_open_native(&p,paths,native,argv[1],quota);
        if(!rc) {
            if(!p.opened || !p.work || !p.queue || !p.episodic || !p.knowledge ||
                r2_ci_prepared_connections_open_native(&p,paths,native,argv[1],quota)!=-1 || !p.opened) return 2;
            result=p.state;
        } else if(p.opened || p.work || p.queue || p.episodic || p.knowledge || p.locks.count) return 2;
        if(r2_ci_prepared_connections_close(&p)) return 2;
    }
    int probe=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(probe<0 || flock(probe,LOCK_EX|LOCK_NB)==0 || errno!=EWOULDBLOCK || close(probe) || close(native)) return 2;
    printf("%d\n",result);return 0;
}
