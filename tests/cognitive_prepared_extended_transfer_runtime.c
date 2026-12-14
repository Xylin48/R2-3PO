#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_extended_transfer.h"

/* One process invocation per transfer boundary; exercise real original
 * sealed decisions, never simulated stage or verification callbacks. */
static int deny(void *context) {(void)context;return 1;}
int main(int argc,char **argv)
{
    if(argc!=14) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    size_t quota[5]={0};
    for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[9+i],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding)) return 2;
    const char *mode=argv[7];int64_t id=strtoll(argv[8],NULL,10);
    R2CIPreparedExtendedStageStatus status;
    if(!strcmp(mode,"deny")) sqlite3_commit_hook(p.knowledge,deny,NULL);
    else if(!strcmp(mode,"ack-deny")) sqlite3_commit_hook(p.work,deny,NULL);
    else if(strcmp(mode,"normal") && strcmp(mode,"yield")) return 2;
    status=r2_ci_prepared_extended_stage_step(&p,quota,id,!strcmp(mode,"yield")?deny:NULL,NULL);
    sqlite3_commit_hook(p.knowledge,NULL,NULL);
    sqlite3_commit_hook(p.work,NULL,NULL);
    printf("%d\n",status);
    if(!r2_ci_prepared_aux_connections(&p) || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
