#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_extended_build.h"

/* Reopen the original completed 53-root synthesis BEFORE the audit.
 * The prepared owner must derive the entire audit and stage itself. */
static int deny(void *context) {(void)context;return 1;}
int main(int argc,char **argv)
{
    if(argc!=15) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    const char *mode=argv[7];
    int64_t thread=strtoll(argv[8],NULL,10),version=strtoll(argv[9],NULL,10);
    size_t quota[5]={0};
    for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[10+i],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding)) return 2;
    if(!strcmp(mode,"deny")) sqlite3_commit_hook(p.work,deny,NULL);
    else if(strcmp(mode,"normal") && strcmp(mode,"yield")) return 2;
    R2CIExtendedOffer offer={0};
    R2CIPreparedExtendedBuildStatus status=r2_ci_prepared_extended_build_step(&p,quota,thread,version,
        !strcmp(mode,"yield")?deny:NULL,NULL,&offer);
    sqlite3_commit_hook(p.work,NULL,NULL);
    if(!r2_ci_prepared_aux_connections(&p)) return 2;
    if(status==R2_CI_PREPARED_EXT_BUILD_OFFER) {
        R2CIExtendedStage stage={0};R2CIExtendedManifestCursor cursor={0};int64_t pos=0;int verified=0;
        if(sqlite3_exec(p.work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
        int ok=r2_ci_stage_load(p.work,offer.manifest,&stage)==1 && stage.sealed &&
            !memcmp(stage.seal,offer.seal,32) && !r2_ci_stage_extent(p.work,&stage) &&
            !r2_ci_stage_verified_cursor(p.work,&stage,&pos,&cursor,&verified) && verified &&
            pos==stage.position && cursor.roots==53 && cursor.visited==53 &&
            !cursor.disputed && cursor.support==53 && cursor.later_support>0 &&
            r2_ci_extended_manifest_complete(&stage.header,&cursor);
        if(r2_ci_prepared_rollback_owned(p.work) || !ok) return 2;
    } else {
        unsigned char zero[32]={0};
        if(memcmp(offer.manifest,zero,32) || memcmp(offer.seal,zero,32)) return 2;
    }
    char mid[65],seal[65];
    r2_ci_extended_seal_text(offer.manifest,mid);r2_ci_extended_seal_text(offer.seal,seal);
    printf("%d:%s:%s\n",status,mid,seal);
    if(r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
