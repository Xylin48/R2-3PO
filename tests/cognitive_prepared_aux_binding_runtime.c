#define _GNU_SOURCE
#include <stdlib.h>
#include <errno.h>
#include <stdint.h>
#include "r2_ci_prepared_aux_binding.h"
typedef struct {int fk,thread;} AuxTrace;
static int aux_trace(unsigned mask,void *ctx,void *statement,void *unused)
{
    (void)unused;
    if(mask!=SQLITE_TRACE_STMT) return 0;
    AuxTrace *trace=ctx;const char *sql=sqlite3_sql((sqlite3_stmt*)statement);
    if(!sql) return 0;
    if(!strcmp(sql,"PRAGMA main.foreign_key_check;")) trace->fk++;
    if(!strcmp(sql,"SELECT 1 FROM main.ci_thread WHERE target IS NOT ?1 LIMIT 1;")) trace->thread++;
    return 0;
}
static int deny_source_read(void *context,int action,const char *first,const char *second,const char *schema,const char *program)
{
    (void)context;(void)first;(void)second;(void)schema;(void)program;
    return action==SQLITE_READ?SQLITE_DENY:SQLITE_OK;
}
static int same_aux_proof(const R2CIPreparedAuxIntegrityProof *a,const R2CIPreparedAuxIntegrityProof *b)
{
    return a->valid==b->valid && (!a->valid ||
        (a->db==b->db && a->queue==b->queue &&
        !memcmp(&a->manifest,&b->manifest,sizeof(a->manifest)) &&
        r2_ci_prepared_cut_version_equal(&a->version,&b->version)));
}
static int aux_proof_fixture(R2CIPreparedConnections *p,const size_t quota[5],const char *work_path)
{
    AuxTrace w={0},q={0};R2CIPreparedAuxBinding bound={0};
    if(sqlite3_trace_v2(p->work,SQLITE_TRACE_STMT,aux_trace,&w)!=SQLITE_OK ||
        sqlite3_trace_v2(p->queue,SQLITE_TRACE_STMT,aux_trace,&q)!=SQLITE_OK) return -1;
    int rc=-1;sqlite3 *other=NULL;sqlite3_stmt *st=NULL;
    /* Force an independently complete witness, then revisit unchanged roles. */
    p->work_integrity=p->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};
    if(r2_ci_prepared_aux_binding(p,quota,&bound) || w.fk!=1 || w.thread!=1 || q.fk!=1) goto done;
    int reusable_work=p->work_integrity.valid,reusable_queue=p->queue_integrity.valid;
    w=q=(AuxTrace){0};
    if(r2_ci_prepared_aux_binding(p,quota,&bound) ||
        (reusable_work && (w.fk || w.thread)) ||
        (reusable_queue && q.fk)) goto done;
    /* A source-only refusal cannot invalidate untouched independent
       role snapshots; neither combined binding nor job read succeeded. */
    R2CIPreparedAuxIntegrityProof prior_work=p->work_integrity,prior_queue=p->queue_integrity;
    R2CIJob refused={0};int64_t receipt=0;
    if(sqlite3_set_authorizer(p->episodic,deny_source_read,NULL)!=SQLITE_OK) goto done;
    int bind_failed=r2_ci_prepared_aux_binding(p,quota,&bound);
    int read_failed=r2_ci_prepared_job_snapshot(p,1,&refused,&receipt);
    if(sqlite3_set_authorizer(p->episodic,NULL,NULL)!=SQLITE_OK ||
        bind_failed!=-1 || read_failed!=-1 || bound.workspace.next_id || refused.id || receipt ||
        !same_aux_proof(&prior_work,&p->work_integrity) || !same_aux_proof(&prior_queue,&p->queue_integrity) ||
        !r2_ci_prepared_aux_connections(p)) goto done;
    /* Even a no-op SQL update changes the owning handle's total changes.
       Neither a writer nor its later reader may reuse the old witness. */
    if(sqlite3_exec(p->work,"UPDATE main.ci_thread SET target=target WHERE id=1;",NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_exec(p->queue,"UPDATE main.ci_job SET observation=observation WHERE id=1;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
    w=q=(AuxTrace){0};
    if(r2_ci_prepared_aux_binding(p,quota,&bound) || w.fk!=1 || w.thread!=1 || q.fk!=1) goto done;
    /* A separate connection commits a mismatched thread target. Its
       old witness must not authorize the subsequent binding. */
    if(sqlite3_open_v2(work_path,&other,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_exec(other,"UPDATE main.ci_thread SET target=zeroblob(16) WHERE id=1;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
    w=q=(AuxTrace){0};
    prior_queue=p->queue_integrity;
    if(r2_ci_prepared_aux_binding(p,quota,&bound)!=-1 || w.thread!=1 || bound.workspace.next_id || p->work_integrity.valid ||
        !same_aux_proof(&prior_queue,&p->queue_integrity)) goto done;
    if(sqlite3_prepare_v2(other,"UPDATE main.ci_thread SET target=?1 WHERE id=1;",-1,&st,NULL)!=SQLITE_OK ||
        sqlite3_bind_blob(st,1,p->manifest.token[R2_CI_PREPARED_TARGET_TOKEN],16,SQLITE_STATIC)!=SQLITE_OK ||
        sqlite3_step(st)!=SQLITE_DONE) goto done;
    if(sqlite3_finalize(st)!=SQLITE_OK) {st=NULL;goto done;}st=NULL;
    w=q=(AuxTrace){0};
    if(r2_ci_prepared_aux_binding(p,quota,&bound) || w.fk!=1 || w.thread!=1 || q.fk!=!prior_queue.valid) goto done;
    /* Compatible but noncanonical table DDL. An unchanged guarded visit
       can reuse the exact proof, while a changed visit must scan again. */
    if(sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_exec(p->work,"BEGIN IMMEDIATE; ALTER TABLE main.ci_thread ADD COLUMN fixture_extra TEXT;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_workspace_target_schema_tx(p->work) ||
        r2_ci_prepared_workspace_write_begin_tx(p,quota,&bound)) goto done;
    R2CIPreparedAuxIntegrityProof next={0};
    reusable_work=p->work_integrity.valid;
    w=(AuxTrace){0};
    if(r2_ci_prepared_workspace_write_end_tx(p,quota,1,&bound,&next) ||
        w.thread!=!reusable_work ||
        sqlite3_exec(p->work,"UPDATE main.ci_thread SET note=note WHERE id=1;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
    w=(AuxTrace){0};
    if(r2_ci_prepared_workspace_write_end_tx(p,quota,1,&bound,&next) || w.thread!=1) goto done;
    rc=0;
done:
    if(r2_ci_prepared_rollback_owned(p->work)) rc=-1;
    if(r2_ci_prepared_rollback_owned(p->episodic)) rc=-1;
    sqlite3_finalize(st);
    if(other && sqlite3_close(other)!=SQLITE_OK) rc=-1;
    if(sqlite3_trace_v2(p->work,0,NULL,NULL)!=SQLITE_OK ||
        sqlite3_trace_v2(p->queue,0,NULL,NULL)!=SQLITE_OK) rc=-1;
    return rc;
}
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
        if(!strcmp(argv[7],"proof") && aux_proof_fixture(&p,quota,paths[0])) return 2;
        if(status<=0 && (job.id || receipt)) return 2;
        if(!r2_ci_prepared_aux_connections(&p)) return 2;
    }
    printf("%d:%d:%zu:%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%d:%" PRId64 ":%" PRId64 "\n",status,state,binding.workspace.count,binding.delivery.done,binding.delivery.active,binding.delivery.through,binding.delivery.after,job.id,job.state,job.episode,receipt);
    if(r2_ci_prepared_connections_close(&p) || close(native)) return 2;
    return 0;
}
