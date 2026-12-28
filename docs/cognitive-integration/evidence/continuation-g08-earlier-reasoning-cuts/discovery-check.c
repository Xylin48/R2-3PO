#define _GNU_SOURCE
#include <inttypes.h>
#include "r2_ci_prepared_concept_discovery.h"

static int trace(unsigned event,void *context,void *stmt,void *detail)
{
    (void)event;(void)detail;
    const char *sql=sqlite3_sql(stmt);
    if(sql && !strncmp(sql,"BEGIN IMMEDIATE",15)) (*(unsigned*)context)++;
    return 0;
}
static int deny(void *arg) {return ++(*(unsigned*)arg)>=2;}

int main(int argc,char **argv)
{
    if(argc!=13) return 2;
    int native=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(native<0 || flock(native,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    size_t quota[5];
    for(size_t j=0;j<5;j++) quota[j]=(size_t)strtoul(argv[8+j],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,native,argv[1],quota,&binding)) return 2;
    const char *mode=argv[7];
    R2CIRecurrentCursor scan={0};
    unsigned attempts=0,calls=0;
    if(!strcmp(mode,"idle")) scan=(R2CIRecurrentCursor){.after=1,.through=2};
    if(sqlite3_trace_v2(p.episodic,SQLITE_TRACE_STMT,trace,&attempts)!=SQLITE_OK) return 2;
    R2CIConceptPage page={0};R2CIPageFault fault={0};
    R2CIPreparedCandidateStatus result=r2_ci_prepared_concept_discovery(&p,quota,&scan,1,
        !strcmp(mode,"yield")?deny:NULL,&calls,&page,&fault);
    if(fault.id || !r2_ci_prepared_aux_connections(&p) ||
        sqlite3_trace_v2(p.episodic,0,NULL,NULL)!=SQLITE_OK) return 2;
    if(!strcmp(mode,"selected") && (result!=R2_CI_PREPARED_CANDIDATE_SELECTED ||
        page.count!=1 || page.items[0].thread!=1 || !page.items[0].version ||
        page.next_after!=1 || scan.through!=1)) return 2;
    if(!strcmp(mode,"idle") && (result!=R2_CI_PREPARED_CANDIDATE_IDLE || page.count || scan.after!=1 || scan.through!=2)) return 2;
    if(!strcmp(mode,"yield") && (result!=R2_CI_PREPARED_CANDIDATE_YIELDED ||
        calls!=2 || scan.through || scan.after || page.count)) return 2;
    printf("%d %zu %" PRId64 " %" PRId64 " %u\n",(int)result,page.count,scan.through,page.next_after,attempts);
    if(r2_ci_prepared_connections_close(&p) || close(native)) return 2;
    return 0;
}
