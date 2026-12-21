#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_turn_admission.h"
typedef struct {R2CIPreparedConnections *p;sqlite3 *native;int reads,invalid,commits;} Fixture;
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) || sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int deny(void *context) {(void)context;return 1;}
static int deny_third(void *context) {Fixture *f=context;return ++f->commits==3;}
static int raw_write(R2CIPreparedSourceWriter *w,void *context)
{
    (void)context;
    return sqlite3_exec(w->db,"INSERT INTO ci_episode(anchor_ref,kind) VALUES(1,'conversation_turn');",NULL,NULL,NULL)==SQLITE_OK?0:-1;
}
/* A second writer reservation may fail without entering the queue.
 * Exercise every affected owner with the exact source and job already
 * present. The previous queue sample must not be refreshed or discarded. */
static int same_aux_proof(const R2CIPreparedAuxIntegrityProof *a,const R2CIPreparedAuxIntegrityProof *b)
{
    return a->valid==b->valid && (!a->valid ||
        (a->db==b->db && a->queue==b->queue && !memcmp(&a->manifest,&b->manifest,sizeof(a->manifest)) &&
         r2_ci_prepared_cut_version_equal(&a->version,&b->version)));
}
static int count_reservation(unsigned mask,void *context,void *statement,void *unused)
{
    (void)unused;
    if(mask==SQLITE_TRACE_STMT) {
        const char *sql=sqlite3_sql((sqlite3_stmt*)statement);
        if(sql && !strcmp(sql,"BEGIN IMMEDIATE;")) (*(int*)context)++;
    }
    return 0;
}
static int blocked_queue_cycle(R2CIPreparedConnections *p,const R2CIJob *job,const char *path)
{
    int64_t episode=0,admitted=0;
    if(r2_ci_prepared_consolidation_ack(p,job,&episode)!=R2_CI_PREPARED_ACK_NO_RECEIPT || episode) return -1;
    R2CIPreparedEvidence observed={.has_revision=1,.resolution=R2_CI_RESOLVED,.revision=job->input};
    if(r2_ci_registry_read_tx(p->episodic,job->input.key.owner,&observed.owner)!=1) return -1;
    R2CICoordinator c={0};R2EvidenceGeneration *tokens[]={&c.workspace,&c.queue,&c.target,&c.journal};
    for(size_t i=0;i<4;i++) memcpy(tokens[i]->bytes,p->manifest.token[i],16);
    memset(c.claim_owner.bytes,'k',16);
    sqlite3 *other=NULL;int ok=sqlite3_open_v2(path,&other,SQLITE_OPEN_READWRITE,NULL)==SQLITE_OK &&
        sqlite3_exec(other,"BEGIN IMMEDIATE;",NULL,NULL,NULL)==SQLITE_OK &&
        sqlite3_busy_timeout(p->queue,0)==SQLITE_OK;
    int reservations=0;
    if(ok) ok=sqlite3_trace_v2(p->queue,SQLITE_TRACE_STMT,count_reservation,&reservations)==SQLITE_OK;
    R2CIPreparedAuxIntegrityProof queue=p->queue_integrity,source=p->source_integrity;
    R2CIPreparedCutProof cut=p->cut_proof;
    sqlite3_int64 changes=sqlite3_total_changes64(p->queue);
    if(ok) ok=r2_ci_prepared_turn_enqueue(p,&job->input,&admitted)==R2_CI_PREPARED_ACK_FAILED &&
        !admitted && same_aux_proof(&queue,&p->queue_integrity) &&
        p->cut_proof.valid==cut.valid && (!cut.valid ||
        (p->cut_proof.head==cut.head && r2_ci_prepared_cut_same_cursor(&p->cut_proof.cursor,&cut.cursor) &&
         r2_ci_prepared_cut_same_cursor(&p->cut_proof.target_cursor,&cut.target_cursor) &&
         p->cut_proof.fk_checked==cut.fk_checked)) &&
        r2_ci_prepared_aux_connections(p);
    if(ok) ok=r2_ci_prepared_job_release(p,&c,job)==R2_CI_PREPARED_ACK_FAILED &&
        same_aux_proof(&queue,&p->queue_integrity) && same_aux_proof(&source,&p->source_integrity) &&
        r2_ci_prepared_aux_connections(p);
    if(ok) ok=r2_ci_prepared_job_dispose(p,job,&observed,R2_CI_JOB_DEFERRED,NULL)==R2_CI_PREPARED_ACK_FAILED &&
        same_aux_proof(&queue,&p->queue_integrity) && r2_ci_prepared_aux_connections(p);
    if(ok) ok=r2_ci_prepared_consolidation_ack(p,job,&episode)==R2_CI_PREPARED_ACK_FAILED &&
        !episode && same_aux_proof(&queue,&p->queue_integrity) && same_aux_proof(&source,&p->source_integrity) &&
        r2_ci_prepared_aux_connections(p) && sqlite3_total_changes64(p->queue)==changes && reservations==4;
    if(sqlite3_trace_v2(p->queue,0,NULL,NULL)!=SQLITE_OK) ok=0;
    if(other) {
        if(!sqlite3_get_autocommit(other) && sqlite3_exec(other,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) ok=0;
        if(sqlite3_close(other)!=SQLITE_OK) ok=0;
    }
    if(ok) ok=r2_ci_prepared_consolidation_ack(p,job,&episode)==R2_CI_PREPARED_ACK_NO_RECEIPT &&
        !episode && r2_ci_prepared_aux_connections(p) && sqlite3_total_changes64(p->queue)==changes;
    return ok?0:-1;
}
int main(int argc,char **argv)
{
    if(argc!=11) return 2;
    int native=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(native<0 || flock(native,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={2,2,2,2,2};
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,native,argv[1],quota,&binding)) return 2;
    sqlite3 *db=NULL;
    if(sqlite3_open_v2(argv[7],&db,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    Fixture f={.p=&p,.native=db};const char *mode=argv[8];int64_t id=strtoll(argv[9],NULL,10),episode=0,receipt=0;
    R2CIJob job={0};R2CIPreparedGroup group={0};int status=0;
    if(!strcmp(mode,"recover")) status=r2_ci_prepared_recover_one(p.episodic,p.knowledge,&p.manifest,&group);
    else if(!strcmp(mode,"raw-write")) status=r2_ci_prepared_write_source(p.episodic,p.knowledge,&p.manifest,raw_write,NULL,&group);
    else {
        if(r2_ci_prepared_job_snapshot(&p,id,&job,&receipt)!=1) return 2;
        if(job.state==R2_CI_JOB_ACKED) {job.state=R2_CI_JOB_CLAIMED;job.episode=0;}
        if(!strcmp(mode,"queue-deny")) sqlite3_commit_hook(p.queue,deny,NULL);
        if(!strcmp(mode,"project-deny")) sqlite3_commit_hook(p.knowledge,deny,NULL);
        if(!strcmp(mode,"publish-deny")) sqlite3_commit_hook(p.episodic,deny_third,&f);
        if(!strcmp(mode,"wrong-attempt")) job.attempt++;
        if(!strcmp(mode,"blocked-queue")) {
            if(blocked_queue_cycle(&p,&job,paths[1])) return 2;
            status=R2_CI_PREPARED_ACK_FAILED;
        } else if(!strcmp(mode,"source-only-refusal")) {
            R2CIPreparedEvidence observed={.has_revision=1,.resolution=R2_CI_RESOLVED,.revision=job.input};
            if(r2_ci_registry_read_tx(p.episodic,job.input.key.owner,&observed.owner)!=1 ||
                observed.owner.observation==INT64_MAX) return 2;
            /* Valid-shaped but mismatched observation, rejected before
               the queue transaction. Do not manufacture source evidence. */
            observed.owner.observation++;
            R2CIPreparedAuxIntegrityProof prior=p.queue_integrity;
            sqlite3_int64 changes=sqlite3_total_changes64(p.queue);
            status=r2_ci_prepared_job_dispose(&p,&job,&observed,R2_CI_JOB_DEFERRED,NULL);
            if(status!=R2_CI_PREPARED_ACK_FAILED || sqlite3_total_changes64(p.queue)!=changes ||
                prior.valid!=p.queue_integrity.valid ||
                (prior.valid && (!r2_ci_prepared_cut_version_equal(&prior.version,&p.queue_integrity.version) ||
                    prior.db!=p.queue_integrity.db))) return 2;
        } else if(!strcmp(mode,"stale-admission")) {
            int had_cut=p.cut_proof.valid,had_queue=p.queue_integrity.valid;
            int64_t admitted=0;sqlite3_int64 changes=sqlite3_total_changes64(p.queue);
            status=r2_ci_prepared_turn_enqueue(&p,&job.input,&admitted);
            if(status!=R2_CI_PREPARED_ACK_FAILED || admitted || sqlite3_total_changes64(p.queue)!=changes ||
                p.cut_proof.valid!=had_cut || p.queue_integrity.valid!=had_queue) return 2;
            R2CIRevision fork={0};
            if(r2_ci_revision_read_tx(p.episodic,&job.input.key,&fork)!=1 ||
                fork.revision<=job.input.revision) return 2;
            fork.digest[0]^=1;
            if(r2_ci_prepared_turn_enqueue(&p,&fork,&admitted)!=R2_CI_PREPARED_ACK_FAILED ||
                admitted || sqlite3_total_changes64(p.queue)!=changes ||
                p.cut_proof.valid || p.queue_integrity.valid!=had_queue) return 2;
        } else status=r2_ci_prepared_consolidation_process(&p,&job,reader,&f,atoi(argv[10]),&episode);
    }
    if(f.invalid || !r2_ci_prepared_aux_connections(&p) || !sqlite3_get_autocommit(db) || sqlite3_next_stmt(db,NULL) || (status!=0 && episode)) return 2;
    printf("%d:%d:%" PRId64 ":%" PRId64 ":%" PRId64 "\n",status,f.reads,episode,group.first,group.last);
    if(sqlite3_close(db)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(native)) return 2;
    return 0;
}
