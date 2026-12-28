#define _GNU_SOURCE
#include "r2_ci_prepared_reasoning_input.h"

static int count_reservation(unsigned event,void *arg,void *statement,void *detail)
{
    (void)event;(void)detail;
    const char *sql=sqlite3_sql(statement);
    if(sql && !strncmp(sql,"BEGIN IMMEDIATE",15)) (*(unsigned*)arg)++;
    return 0;
}

int main(int argc,char **argv)
{
    if(argc!=14) return 2;
    int native=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(native<0 || flock(native,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    const int64_t thread=strtoll(argv[7],NULL,10),version=strtoll(argv[8],NULL,10);
    size_t quota[5];
    for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[i+9],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding identity={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,native,argv[1],quota,&identity)) return 2;
    unsigned reservations=0,ready=0,retry=0;
    if(sqlite3_trace_v2(p.episodic,SQLITE_TRACE_STMT,count_reservation,&reservations)!=SQLITE_OK) return 2;
    for(unsigned i=0;i<128;i++) {
        R2CIConceptContinuation current={0};
        const int wrong=(i%8==7);
        R2CIPreparedReasonInputStatus status=r2_ci_prepared_reasoning_preflight(&p,quota,thread,version+wrong,&current);
        if(wrong && status==R2_CI_PREPARED_REASON_INPUT_RETRY && !current.thread.id) retry++;
        else if(!wrong && status==R2_CI_PREPARED_REASON_INPUT_READY &&
            current.thread.id==thread && current.thread.version==version) ready++;
        else return 2;
        if(!r2_ci_prepared_aux_connections(&p)) return 2;
    }
    if(sqlite3_trace_v2(p.episodic,0,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_connections_close(&p) || close(native)) return 2;
    printf("%u %u %u\n",ready,retry,reservations);
    return 0;
}
