#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_workspace_delivery.h"
typedef struct {int commits,deny;} Fixture;
static int deny_commit(void *context)
{Fixture *f=context;return ++f->commits==f->deny;}
int main(int argc,char **argv)
{
    if(argc!=8) return 2;
    int native=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(native<0 || flock(native,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={2,2,2,2,2};
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,native,argv[1],quota,&binding)) {
        if(r2_ci_prepared_connections_close(&p) || close(native)) return 2;
        puts("-2:0:0:0:0:0:0");return 0;
    }
    Fixture f={.deny=atoi(argv[7])};
    if(f.deny) sqlite3_commit_hook(p.work,deny_commit,&f);
    R2CIPreparedWorkReport report={0};
    int rc=r2_ci_prepared_workspace_delivery_step(&p,quota,&report);
    if(!r2_ci_prepared_aux_connections(&p)) return 2;
    printf("%d:%" PRId64 ":%" PRId64 ":%d:%d:%d:%" PRId64 "\n",rc,report.event,report.thread,report.thread_committed,report.cursor_committed,report.fault.stage,report.fault.thread);
    if(r2_ci_prepared_connections_close(&p) || close(native)) return 2;
    return 0;
}
