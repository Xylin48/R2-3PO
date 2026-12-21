#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_queue_ack.h"

typedef struct {const R2CIPreparedManifest *m;sqlite3 *source;const char *mode;int called,walks,fks;} Fixture;
static int trace_receipts(unsigned mask,void *context,void *stmt,void *detail)
{
    (void)detail;Fixture *f=context;
    if(mask==SQLITE_TRACE_STMT) {
        const char *sql=sqlite3_sql(stmt);
        if(sql && !strcmp(sql,"SELECT first,last,prior,digest FROM main.r2_ci_projection_group_receipt_v1 ORDER BY first;")) f->walks++;
        if(sql && strstr(sql,"foreign_key_check")) f->fks++;
    }
    return 0;
}
static int exec(sqlite3 *db,const char *sql)
{return sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK?0:-1;}
static int reject_commit(void *context) {(void)context;return 1;}
static int source_stage(R2CIPreparedSourceWriter *w,void *context)
{
    (void)context;
    return exec(w->db,"INSERT INTO ci_owner_probe(owner,observation,status,generation) VALUES(2,1,1,x'71717171717171717171717171717171') ON CONFLICT(owner) DO UPDATE SET observation=observation+1;");
}
static int publish(sqlite3 *db,void *context)
{
    Fixture *f=context;
    if(!r2_ci_prepared_knowledge_bound_tx(db,f->m)) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"INSERT INTO ci_test_formation_receipt(queue,target,generation,offer,prior,turn,candidate) VALUES(?,?,x'71717171717171717171717171717171',1,3,9,7);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,f->m->token[R2_CI_PREPARED_QUEUE_TOKEN],16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,f->m->token[R2_CI_PREPARED_TARGET_TOKEN],16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}
/* A fixture receipt, not the production formation result implementation.
 * Exercise its exact cross-store identity and the actual SQL ownership
 * restrictions independently of the large scheduler include graph. */
static int ack(sqlite3 *queue,sqlite3 *knowledge,void *context)
{
    Fixture *f=context;f->called++;
    if(!r2_ci_prepared_knowledge_bound_tx(knowledge,f->m) || !r2_ci_prepared_queue_bound_tx(queue,f->m)) return -1;
    if(!strcmp(f->mode,"accept-pending")) return 1;
    if(!strcmp(f->mode,"no-receipt-terminal")) return 0;
    if(!strcmp(f->mode,"wrong-row")) return exec(queue,"UPDATE ci_formation_offer SET state=2,candidate=7 WHERE id=2;")?-1:1;
    if(!strcmp(f->mode,"multi-row")) return exec(queue,"UPDATE ci_formation_offer SET state=2,candidate=7;")?-1:1;
    if(!strcmp(f->mode,"replace-terminal")) return exec(queue,"UPDATE ci_formation_offer SET candidate=8 WHERE id=1;")?-1:1;
    if(!strcmp(f->mode,"write-no-receipt")) {
        (void)exec(queue,"UPDATE ci_formation_offer SET state=2,candidate=7 WHERE id=1;");return 0;
    }
    if(!strcmp(f->mode,"proof-deny-source")) (void)exec(f->source,"UPDATE ci_owner_probe SET observation=observation+1;");
    if(!strcmp(f->mode,"deny-knowledge")) (void)exec(knowledge,"DELETE FROM ci_test_formation_receipt;");
    if(!strcmp(f->mode,"deny-meta")) (void)exec(queue,"UPDATE ci_queue_meta SET target=token;");
    if(!strcmp(f->mode,"deny-generation")) (void)exec(queue,"UPDATE ci_formation_offer SET generation=zeroblob(16);");
    if(!strcmp(f->mode,"deny-commit")) (void)exec(queue,"COMMIT;");
    if(!strcmp(f->mode,"deny-pragma")) (void)exec(knowledge,"PRAGMA recursive_triggers=OFF;");
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(knowledge,"SELECT candidate FROM ci_test_formation_receipt WHERE queue=? AND target=? AND generation=x'71717171717171717171717171717171' AND offer=1 AND prior=3 AND turn=9;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,f->m->token[R2_CI_PREPARED_QUEUE_TOKEN],16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,f->m->token[R2_CI_PREPARED_TARGET_TOKEN],16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found && r2_ci_prepared_int(st,0,7)) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    if(r2_ci_prepared_scalar(queue,"SELECT count(*) FROM ci_formation_offer WHERE id=1 AND generation=x'71717171717171717171717171717171' AND prior_id=3 AND turn_id=9 AND state=2 AND candidate=7;",1)) return 1;
    if(exec(queue,"UPDATE ci_formation_offer SET state=2,candidate=7 WHERE id=1 AND generation=x'71717171717171717171717171717171' AND prior_id=3 AND turn_id=9 AND state=1 AND candidate IS NULL;") || sqlite3_changes(queue)!=1) return -1;
    return 1;
}
int main(int argc,char **argv)
{
    if(argc==3 && !strcmp(argv[1],"seed")) {
        sqlite3 *db=NULL;
        if(sqlite3_open(argv[2],&db)!=SQLITE_OK || r2_ci_init(db) || r2_ci_registry_init(db) || r2_ci_revision_init(db) || sqlite3_close(db)!=SQLITE_OK) return 2;
        return 0;
    }
    if(argc!=6) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    sqlite3 *a=NULL,*b=NULL,*q=NULL;
    if(sqlite3_open_v2(argv[2],&a,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[3],&b,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[4],&q,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK) return 2;
    const char *settings="PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;";
    if(exec(a,settings) || exec(b,settings) || exec(q,settings)) return 2;
    const char *mode=argv[5];Fixture ctx={.m=&m,.source=a,.mode=mode};int status=0;
    int64_t selected=!strcmp(mode,"missing-offer")?999:1;
    R2CIPreparedGroup group={0};
    if(!strcmp(mode,"commit-deny")) sqlite3_commit_hook(q,reject_commit,NULL);
    if(!strcmp(mode,"publish")) status=r2_ci_prepared_write_current(a,b,&m,publish,&ctx);
    else if(!strcmp(mode,"stage")) status=r2_ci_prepared_write_source(a,b,&m,source_stage,NULL,&group);
    else if(!strcmp(mode,"recover")) status=r2_ci_prepared_recover_one(a,b,&m,&group);
    else if(!strcmp(mode,"owned")) {
        if(exec(q,"BEGIN IMMEDIATE;")) return 2;
        status=r2_ci_prepared_formation_ack_current(a,b,q,&m,selected,ack,&ctx);
        if(sqlite3_get_autocommit(q) || exec(q,"ROLLBACK;")) return 2;
    } else if(!strcmp(mode,"owned-ack")) {
        R2CIPreparedConnections p={.episodic=a,.knowledge=b,.queue=q,.manifest=m,.opened=1};
        if(sqlite3_trace_v2(q,SQLITE_TRACE_STMT,trace_receipts,&ctx)!=SQLITE_OK) return 2;
        status=r2_ci_prepared_formation_disposition_owned(&p,selected,ack,&ctx);
        if(status<0 || ctx.fks<1) return 2;
        int prior=ctx.fks,reusable=p.queue_integrity.valid;
        R2CIPreparedAuxIntegrityProof prior_queue=p.queue_integrity;
        int prior_cut=p.cut_proof.valid,called=ctx.called;
        sqlite3_int64 prior_changes=sqlite3_total_changes64(q);
        sqlite3 *busy=NULL;
        if(sqlite3_open_v2(argv[4],&busy,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
            exec(busy,"BEGIN IMMEDIATE;") || sqlite3_busy_timeout(q,0)!=SQLITE_OK) return 2;
        if(r2_ci_prepared_formation_disposition_owned(&p,selected,ack,&ctx)!=R2_CI_PREPARED_ACK_FAILED ||
            ctx.called!=called || p.queue_integrity.valid!=reusable ||
            (reusable && !r2_ci_prepared_cut_version_equal(&p.queue_integrity.version,&prior_queue.version)) ||
            (prior_cut && !p.cut_proof.valid) || sqlite3_total_changes64(q)!=prior_changes ||
            exec(busy,"ROLLBACK;") || sqlite3_close(busy)!=SQLITE_OK) return 2;
        if(exec(q,"BEGIN IMMEDIATE;")) return 2;
        int resolved=r2_ci_prepared_fk_resolved_tx(q);
        if(exec(q,"ROLLBACK;")) return 2;
        int replay=r2_ci_prepared_formation_disposition_owned(&p,selected,ack,&ctx);
        if(replay!=status || (reusable && resolved && p.queue_integrity.valid && ctx.fks!=prior)) return 2;
        if(sqlite3_trace_v2(q,0,NULL,NULL)!=SQLITE_OK) return 2;
    } else if(!strcmp(mode,"owned-orphan") || !strcmp(mode,"owned-commit-deny")) {
        R2CIPreparedConnections p={.episodic=a,.knowledge=b,.queue=q,.manifest=m,.opened=1};
        if(!strcmp(mode,"owned-commit-deny")) {
            sqlite3_commit_hook(q,reject_commit,NULL);
            status=r2_ci_prepared_formation_disposition_owned(&p,selected,ack,&ctx);
            if(status!=R2_CI_PREPARED_ACK_FAILED || p.queue_integrity.valid) return 2;
        } else {
            status=r2_ci_prepared_formation_disposition_owned(&p,selected,ack,&ctx);
            if(status!=R2_CI_PREPARED_ACK_NO_RECEIPT) return 2;
            sqlite3 *other=NULL;
            if(sqlite3_open_v2(argv[4],&other,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
                exec(other,"PRAGMA foreign_keys=OFF;INSERT INTO ci_job_claim_owner(job,attempt,owner) VALUES(999,1,x'01');")) return 2;
            if(r2_ci_prepared_formation_disposition_owned(&p,selected,ack,&ctx)!=R2_CI_PREPARED_ACK_FAILED ||
                p.queue_integrity.valid || ctx.called!=1) return 2;
            if(exec(other,"DELETE FROM ci_job_claim_owner WHERE job=999;") || sqlite3_close(other)!=SQLITE_OK) return 2;
            status=r2_ci_prepared_formation_disposition_owned(&p,selected,ack,&ctx);
            if(status!=R2_CI_PREPARED_ACK_NO_RECEIPT) return 2;
        }
    } else if(!strcmp(mode,"proof-ack") || !strcmp(mode,"proof-deny-source")) {
        R2CIPreparedCutProof proof={0};
        if(sqlite3_trace_v2(b,SQLITE_TRACE_STMT,trace_receipts,&ctx)!=SQLITE_OK) return 2;
        status=r2_ci_prepared_formation_disposition_current_proof(a,b,q,&m,&proof,selected,ack,&ctx);
        if(!strcmp(mode,"proof-ack")) {
            /* A valid reusable proof must avoid the second receipt-prefix
             * walk in the same pinned snapshots. An unsupported pager
             * version may still use the original complete fallback. */
            if(status<0 || (proof.valid && ctx.walks!=1)) return 2;
            int prior=ctx.walks;
            int replay=r2_ci_prepared_formation_disposition_current_proof(a,b,q,&m,&proof,selected,ack,&ctx);
            if(replay!=status || (proof.valid && ctx.walks-prior>1)) return 2;
        } else if(status!=R2_CI_PREPARED_ACK_FAILED || proof.valid) return 2;
        if(sqlite3_trace_v2(b,0,NULL,NULL)!=SQLITE_OK) return 2;
    } else status=r2_ci_prepared_formation_ack_current(a,b,q,&m,selected,ack,&ctx);
    if(!sqlite3_get_autocommit(a) || !sqlite3_get_autocommit(b) || !sqlite3_get_autocommit(q) ||
        sqlite3_next_stmt(a,NULL) || sqlite3_next_stmt(b,NULL) || sqlite3_next_stmt(q,NULL)) return 2;
    printf("%d:%d\n",status,ctx.called);
    if(sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK || sqlite3_close(q)!=SQLITE_OK) return 2;
    return 0;
}
