#define _GNU_SOURCE
#include <stdlib.h>
#include <errno.h>
#include <stdint.h>
#include "r2_ci_prepared_aux_binding.h"
int main(int argc,char **argv)
{
    size_t quota[]={2,2,2,2,2};
    if(argc==3 && !strcmp(argv[1],"seed-work")) {
        sqlite3 *db=NULL;
        if(sqlite3_open(argv[2],&db)!=SQLITE_OK || r2_ci_workspace_db_init(db,quota) || sqlite3_close(db)!=SQLITE_OK) return 2;
        return 0;
    }
    if(argc!=9 && argc!=14) return 2;
    if(argc==14) for(size_t i=0;i<5;i++) {
        char *end=NULL;
        const char *arg=argv[9+i];
        if(*arg<'0' || *arg>'9') return 2;
        errno=0;
        unsigned long long value=strtoull(arg,&end,10);
        if(errno || !end || *end || !value || value>SIZE_MAX) return 2;
        quota[i]=(size_t)value;
    }
    int native=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(native<0 || flock(native,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    R2CIJob job={0};int64_t receipt=0;int status=r2_ci_prepared_connections_open_semantic_native(&p,paths,native,argv[1],quota,&binding);
    int state=-1;
    if(status) {
        if(p.opened || p.work || p.queue || p.episodic || p.knowledge || p.locks.count || binding.workspace.next_id || binding.delivery.active) return 2;
    } else {
        state=p.state;
        if(!strcmp(argv[7],"job")) status=r2_ci_prepared_job_snapshot(&p,strtoll(argv[8],NULL,10),&job,&receipt);
        if(status<=0 && (job.id || receipt)) return 2;
        if(!r2_ci_prepared_aux_connections(&p)) return 2;
    }
    printf("%d:%d:%zu:%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%d:%" PRId64 ":%" PRId64 "\n",status,state,binding.workspace.count,binding.delivery.done,binding.delivery.active,binding.delivery.through,binding.delivery.after,job.id,job.state,job.episode,receipt);
    if(r2_ci_prepared_connections_close(&p) || close(native)) return 2;
    return 0;
}
