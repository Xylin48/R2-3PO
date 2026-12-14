#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_consolidation_ack.h"
static int deny(void *context) {(void)context;return 1;}
int main(int argc,char **argv)
{
    if(argc!=9) return 2;
    int native=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(native<0 || flock(native,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={2,2,2,2,2};
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,native,argv[1],quota,&binding)) {
        if(r2_ci_prepared_connections_close(&p) || close(native)) return 2;
        puts("-3:0");return 0;
    }
    const char *mode=argv[7];int64_t id=strtoll(argv[8],NULL,10),episode=0;
    R2CIJob expected={.id=id,.attempt=1,.state=R2_CI_JOB_CLAIMED};
    memcpy(expected.queue.bytes,p.manifest.token[R2_CI_PREPARED_QUEUE_TOKEN],16);
    memcpy(expected.target.bytes,p.manifest.token[R2_CI_PREPARED_TARGET_TOKEN],16);
    memcpy(expected.input.key.generation.bytes,p.manifest.token[R2_CI_PREPARED_WORK_TOKEN],16);
    expected.input.key.owner=R2_EVIDENCE_LIFE_LOG;expected.input.key.id=id==2?9:3;
    expected.input.observation=expected.input.revision=1;expected.input.status=R2_CI_RESOLVED;expected.input.known=R2_CI_REV_PRESENT;
    memset(expected.input.digest,id==2?'e':'d',32);
    if(!strcmp(mode,"wrong-attempt")) expected.attempt++;
    if(!strcmp(mode,"wrong-observation")) expected.input.observation++;
    if(!strcmp(mode,"wrong-digest")) expected.input.digest[0]^=1;
    if(!strcmp(mode,"wrong-queue")) expected.queue.bytes[0]^=1;
    if(!strcmp(mode,"wrong-target")) expected.target.bytes[0]^=1;
    if(!strcmp(mode,"deny")) sqlite3_commit_hook(p.queue,deny,NULL);
    sqlite3 *busy=NULL;
    if(!strcmp(mode,"busy-source") || !strcmp(mode,"busy-queue")) {
        int source=!strcmp(mode,"busy-source");
        if(sqlite3_open_v2(paths[source?2:1],&busy,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
            sqlite3_exec(busy,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
        sqlite3_busy_timeout(source?p.episodic:p.queue,0);
    }
    int rc=r2_ci_prepared_consolidation_ack(&p,&expected,&episode);
    if(busy && (sqlite3_exec(busy,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK || sqlite3_close(busy)!=SQLITE_OK)) return 2;
    if((rc!=R2_CI_PREPARED_ACK_COMMITTED && episode) || !r2_ci_prepared_aux_connections(&p)) return 2;
    printf("%d:%" PRId64 "\n",rc,episode);
    if(r2_ci_prepared_connections_close(&p) || close(native)) return 2;
    return 0;
}
