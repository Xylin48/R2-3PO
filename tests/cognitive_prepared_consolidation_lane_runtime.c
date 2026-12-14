#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_consolidation_lane.h"
#include "r2_ci_test_rollback.h"
typedef struct {R2CIPreparedConnections *p;sqlite3 *native;int reads,invalid,commits,deny,yields,stop;} Fixture;
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native)) {f->invalid=1;return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int deny(void *context) {Fixture *f=context;return ++f->commits==f->deny;}
static int yield(void *context) {Fixture *f=context;if(!r2_ci_prepared_aux_connections(f->p)) f->invalid=1;return ++f->yields==f->stop;}
int main(int argc,char **argv)
{
    if(argc!=19) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={2,2,2,2,2};
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding)) return 2;
    sqlite3 *db=NULL;if(sqlite3_open_v2(argv[7],&db,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    R2CICoordinator c={0};R2EvidenceGeneration *tokens[]={&c.workspace,&c.queue,&c.target,&c.journal};
    for(size_t i=0;i<4;i++) memcpy(tokens[i]->bytes,p.manifest.token[i],16);
    memset(c.claim_owner.bytes,'k',16);c.retry_deferred=atoi(argv[8]);c.replay_first=atoi(argv[9]);
    c.pending_after=strtoll(argv[10],NULL,10);c.pending_through=strtoll(argv[11],NULL,10);
    c.claimed_after=strtoll(argv[12],NULL,10);c.claimed_through=strtoll(argv[13],NULL,10);
    c.deferred_after=strtoll(argv[14],NULL,10);c.deferred_through=strtoll(argv[15],NULL,10);
    c.deferred_wait=(unsigned)atoi(argv[16]);const char *mode=argv[17];int arg=atoi(argv[18]);
    Fixture f={.p=&p,.native=db};R2CIPreparedConsolidationReport r={0};int status;
    if(!strcmp(mode,"deny")) {f.deny=arg;sqlite3_commit_hook(p.queue,deny,&f);}
    if(!strcmp(mode,"yield")) f.stop=arg;
    if(!strcmp(mode,"wrong-owner")) memset(c.claim_owner.bytes,'x',16);
    if(!strcmp(mode,"wrong-target")) c.target.bytes[0]^=1;
    if(!strcmp(mode,"select-recover") || !strcmp(mode,"recover-select") || !strcmp(mode,"recover-claimed-read")) {
        R2CICoordinator saved=c;R2CITestRollbackFault fault={0};
        if(r2_ci_test_rollback_install(p.queue,&fault,(unsigned)arg)) return 2;
        if(!strcmp(mode,"select-recover")) status=r2_ci_prepared_job_select(&p,&c,&r.selected,&r.selected_state);
        else status=r2_ci_prepared_consolidation_step(&p,&c,quota,reader,&f,NULL,NULL,&r);
        if(r2_ci_test_rollback_release(p.queue,&fault) || memcmp(&saved,&c,sizeof(c)) || f.reads ||
            status!=(!strcmp(mode,"select-recover")?-2:R2_CI_PREPARED_JOB_RECOVERY_REQUIRED)) return 2;
    } else if(!strcmp(mode,"select")) status=r2_ci_prepared_job_select(&p,&c,&r.selected,&r.selected_state);
    else if(!strcmp(mode,"release")) {
        R2CIJob job={0};int64_t receipt=0;
        if(r2_ci_prepared_job_snapshot(&p,arg,&job,&receipt)!=1) return 2;
        status=r2_ci_prepared_job_release(&p,&c,&job);
    } else status=r2_ci_prepared_consolidation_step(&p,&c,quota,reader,&f,yield,&f,&r);
    if(f.invalid || !r2_ci_prepared_aux_connections(&p) || !sqlite3_get_autocommit(db) || sqlite3_next_stmt(db,NULL)) return 2;
    printf("%d:%" PRId64 ":%d:%d:%d:%d:%d:%" PRId64 ":%d:%d:%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%u\n",status,r.selected,r.selected_state,r.claimed,r.released,r.processed,r.delivery,r.episode,f.reads,c.replay_first,c.pending_after,c.pending_through,c.claimed_after,c.claimed_through,c.deferred_after,c.deferred_through,c.deferred_wait);
    if(sqlite3_close(db)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
