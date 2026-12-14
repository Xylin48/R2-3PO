#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_knowledge_delivery.h"

/* Use a stopped disposable prepared clone containing an actual original
 * knowledge intent. No fake result parser, manifest or ACK callback.
 * Fixture only: a separate driver must stage original operations and
 * compare durable rows before and after each invocation. */
static int deny_commit(void *context) {(void)context;return 1;}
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
    int64_t id=strtoll(argv[8],NULL,10);
    R2CIKnowledgeOperation operation={0};R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    int n=r2_ci_prepared_knowledge_operation_read(&p,quota,id,&operation,&state);
    if(n!=1) printf("read:%d\n",n);
    else {
        const char *mode=argv[7];
        int changed=!strcmp(mode,"wrong-operation");
        if(changed) operation.review.digest[0]^=1;
        else if(!strcmp(mode,"ack-deny")) sqlite3_commit_hook(p.work,deny_commit,NULL);
        else if(strcmp(mode,"normal")) return 2;
        R2CIKnowledgeResult result={0};
        R2CIPreparedAckResult rc=r2_ci_prepared_knowledge_replay(&p,quota,&operation,&result);
        sqlite3_commit_hook(p.work,NULL,NULL);
        if(rc!=R2_CI_PREPARED_ACK_COMMITTED && (result.id || result.basis)) return 2;
        if(rc==R2_CI_PREPARED_ACK_COMMITTED && result.id<=0) return 2;
        printf("replay:%d:%d:%" PRId64 ":%" PRId64 "\n",rc,state,result.id,result.basis);
    }
    if(!r2_ci_prepared_aux_connections(&p) || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
