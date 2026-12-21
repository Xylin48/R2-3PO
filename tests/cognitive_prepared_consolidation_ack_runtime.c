#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_consolidation_ack.h"
static int deny(void *context) {(void)context;return 1;}
static int fk_trace(unsigned mask,void *context,void *statement,void *unused)
{
    (void)unused;
    if(mask==SQLITE_TRACE_STMT) {
        const char *sql=sqlite3_sql((sqlite3_stmt*)statement);
        if(sql && !strcmp(sql,"PRAGMA main.foreign_key_check;")) (*(int*)context)++;
    }
    return 0;
}
/* Exercise the real historical ACK owner on the same handles, including
 * no-receipt and pending-projection replay. A foreign key violation in
 * an unrelated retained row must invalidate the role-local witness. */
static int proof_cycle(R2CIPreparedConnections *p,const R2CIJob *job,const char *const paths[4],
    int no_receipt,int64_t *episode)
{
    int source_fk=0,queue_fk=0,rc=-99;
    sqlite3 *other=NULL;
    if(sqlite3_trace_v2(p->episodic,SQLITE_TRACE_STMT,fk_trace,&source_fk)!=SQLITE_OK ||
        sqlite3_trace_v2(p->queue,SQLITE_TRACE_STMT,fk_trace,&queue_fk)!=SQLITE_OK) return -99;
    int expected=no_receipt?R2_CI_PREPARED_ACK_NO_RECEIPT:R2_CI_PREPARED_ACK_COMMITTED;
    int64_t first=0,again=0;
    if(r2_ci_prepared_consolidation_ack(p,job,&first)!=expected ||
        (no_receipt?first!=0:first<=0)) goto done;
    int source_owned=p->source_integrity.valid,queue_owned=p->queue_integrity.valid;
    source_fk=queue_fk=0;
    sqlite3_int64 changes=sqlite3_total_changes64(p->queue);
    if(r2_ci_prepared_consolidation_ack(p,job,&again)!=expected || again!=first ||
        sqlite3_total_changes64(p->queue)!=changes || (source_owned && source_fk)) goto done;
#ifdef SQLITE_DBSTATUS_DEFERRED_FKS
    if(queue_owned && queue_fk) goto done;
#else
    (void)queue_owned;
#endif
    /* The external connection deliberately bypasses FK enforcement in
       this disposable fixture. Restore its exact added orphan afterwards. */
    if(sqlite3_open_v2(paths[1],&other,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_exec(other,"PRAGMA foreign_keys=OFF;INSERT INTO ci_job_claim_owner VALUES(999999,1,randomblob(16));",NULL,NULL,NULL)!=SQLITE_OK) goto done;
    source_fk=queue_fk=0;again=0;
    if(r2_ci_prepared_consolidation_ack(p,job,&again)!=R2_CI_PREPARED_ACK_FAILED ||
        again || !queue_fk || p->queue_integrity.valid ||
        sqlite3_exec(other,"DELETE FROM ci_job_claim_owner WHERE job=999999;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
    if(sqlite3_close(other)!=SQLITE_OK) goto done;
    other=NULL;
    if(r2_ci_prepared_consolidation_ack(p,job,&again)!=expected || again!=first) goto done;
    if(sqlite3_open_v2(paths[2],&other,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_exec(other,"PRAGMA foreign_keys=OFF;INSERT INTO ci_turn_receipt SELECT generation,owner,999999,revision,digest,method,999999 FROM ci_turn_receipt LIMIT 1;",NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_changes(other)!=1) goto done;
    source_fk=queue_fk=0;again=0;
    R2CIPreparedAuxIntegrityProof prior_queue=p->queue_integrity;
    if(r2_ci_prepared_consolidation_ack(p,job,&again)!=R2_CI_PREPARED_ACK_FAILED ||
        again || !source_fk || queue_fk || p->source_integrity.valid ||
        prior_queue.valid!=p->queue_integrity.valid ||
        (prior_queue.valid && !r2_ci_prepared_cut_version_equal(&prior_queue.version,&p->queue_integrity.version)) ||
        sqlite3_exec(other,"DELETE FROM ci_turn_receipt WHERE native_id=999999;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
    if(r2_ci_prepared_consolidation_ack(p,job,&again)!=expected || again!=first) goto done;
    *episode=first;rc=expected;
done:
    if(other && sqlite3_close(other)!=SQLITE_OK) rc=-99;
    if(sqlite3_trace_v2(p->episodic,0,NULL,NULL)!=SQLITE_OK ||
        sqlite3_trace_v2(p->queue,0,NULL,NULL)!=SQLITE_OK) rc=-99;
    return rc;
}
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
    int proof=!strcmp(mode,"proof") || !strcmp(mode,"proof-no-receipt");
    int rc=proof?proof_cycle(&p,&expected,paths,!strcmp(mode,"proof-no-receipt"),&episode):
        r2_ci_prepared_consolidation_ack(&p,&expected,&episode);
    if(rc==-99) return 2;
    if(busy && (sqlite3_exec(busy,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK || sqlite3_close(busy)!=SQLITE_OK)) return 2;
    if((rc!=R2_CI_PREPARED_ACK_COMMITTED && episode) || !r2_ci_prepared_aux_connections(&p)) return 2;
    printf("%d:%" PRId64 "\n",rc,episode);
    if(r2_ci_prepared_connections_close(&p) || close(native)) return 2;
    return 0;
}
