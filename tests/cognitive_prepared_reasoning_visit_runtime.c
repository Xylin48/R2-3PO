#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_reasoning_visit.h"
typedef struct {R2CIPreparedConnections *p;const char *mode;int calls,invalid;} Fixture;
static int yield(void *context)
{
    Fixture *f=context;f->calls++;
    if(!r2_ci_prepared_aux_connections(f->p)) f->invalid=1;
    return !strncmp(f->mode,"yield",5) && f->calls==atoi(f->mode+5);
}
int main(int argc,char **argv)
{
    if(argc!=11) return 2;
    int native=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(native<0 || flock(native,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={2,2,2,2,2};
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,native,argv[1],quota,&binding)) return 2;
    Fixture f={.p=&p,.mode=argv[7]};int kind=atoi(argv[8]);
    R2CIPreparedReasonVisitCursor cursor={strtoll(argv[9],NULL,10),strtoll(argv[10],NULL,10)};
    int64_t selected=0;int status=0;sqlite3 *busy=NULL;
    if(!strcmp(f.mode,"busy-source")) {
        if(sqlite3_open_v2(paths[2],&busy,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK || sqlite3_exec(busy,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
        sqlite3_busy_timeout(p.episodic,0);
    }
    if(!strcmp(f.mode,"legacy")) status=r2_ci_reasoning_visit_query(p.work,(R2CIReasoningVisitKind)kind,&cursor.after,&cursor.through,&selected);
    else status=r2_ci_prepared_reason_visit(&p,quota,(R2CIReasoningVisitKind)kind,&cursor,yield,&f,&selected);
    if(busy && (sqlite3_exec(busy,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK || sqlite3_close(busy)!=SQLITE_OK)) return 2;
    if(f.invalid || !r2_ci_prepared_aux_connections(&p)) return 2;
    printf("%d:%" PRId64 ":%" PRId64 ":%" PRId64 ":%d\n",status,cursor.after,cursor.through,selected,f.calls);
    if(r2_ci_prepared_connections_close(&p) || close(native)) return 2;
    return 0;
}
