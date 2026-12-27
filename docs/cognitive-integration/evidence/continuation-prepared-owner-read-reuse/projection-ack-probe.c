#include <stdlib.h>
#include "r2_ci_prepared_evidence.h"
#include "r2_ci_prepared_read.h"
static int reject_commit(void *context) {(void)context;return 1;}
static int knowledge(sqlite3 *db,void *context)
{(void)context;return sqlite3_exec(db,"INSERT INTO ci_test_knowledge(ref) VALUES(1);",NULL,NULL,NULL)==SQLITE_OK?0:-1;}
typedef struct {int prefix,fk,overlap,checked_width,catalog;} Trace;
static int trace_prefix(unsigned mask,void *context,void *statement,void *unused)
{
    (void)unused;
    const char *sql=mask==SQLITE_TRACE_STMT?sqlite3_sql(statement):NULL;
    Trace *trace=context;
    if(sql && strstr(sql,"SELECT type,name,tbl_name,sql FROM main.sqlite_schema")) trace->catalog++;
    if(sql && !strcmp(sql,"SELECT first,last,prior,digest FROM main.r2_ci_projection_group_receipt_v1 ORDER BY first;"))
        trace->prefix++;
    if(sql && !strcmp(sql,"PRAGMA main.foreign_key_check;")) trace->fk++;
    if(sql && strstr(sql,"r2_ci_projection_ref_replace_v1")) {
        if(strstr(sql,"last>=?2 AND first<=?1")) trace->overlap++;
        if(strstr(sql,"first BETWEEN ?3 AND ?1 AND last>=?2")) trace->checked_width++;
    }
    return 0;
}
static int reject_if_called(sqlite3 *db,void *context)
{(void)db;(*(int *)context)++;return -1;}
static int blocked_reservation(sqlite3 *source,sqlite3 *target,const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof)
{
    sqlite3 *other=NULL;
    int called=0,ok=sqlite3_open_v2(sqlite3_db_filename(source,"main"),&other,SQLITE_OPEN_READWRITE,NULL)==SQLITE_OK &&
        sqlite3_exec(other,"BEGIN IMMEDIATE;",NULL,NULL,NULL)==SQLITE_OK &&
        r2_ci_prepared_open_state_proof_checked(source,target,m,0,proof)==R2_CI_PREPARED_OPEN_INVALID && proof->valid &&
        r2_ci_prepared_read_current_proof(source,target,m,proof,reject_if_called,&called)==-1 && proof->valid &&
        r2_ci_prepared_write_current_proof(source,target,m,proof,reject_if_called,&called)==R2_CI_PREPARED_WRITE_FAILED &&
        proof->valid && !called;
    if(other && r2_ci_prepared_rollback_owned(other)) ok=0;
    if(other && sqlite3_close(other)!=SQLITE_OK) ok=0;
    return ok;
}
static int reject_source_if_called(R2CIPreparedSourceWriter *w,void *context)
{(void)w;(*(int *)context)++;return -1;}
static int blocked_target_reservation(sqlite3 *source,sqlite3 *target,const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof)
{
    sqlite3 *other=NULL;R2CIPreparedGroup out={0};
    R2CIPreparedCutProof prior=*proof;
    int called=0;
    int ok=sqlite3_open_v2(sqlite3_db_filename(target,"main"),&other,SQLITE_OPEN_READWRITE,NULL)==SQLITE_OK &&
        sqlite3_exec(other,"BEGIN IMMEDIATE;",NULL,NULL,NULL)==SQLITE_OK &&
        sqlite3_busy_timeout(target,0)==SQLITE_OK &&
        r2_ci_prepared_write_current_proof(source,target,m,proof,reject_if_called,&called)==R2_CI_PREPARED_WRITE_FAILED &&
        r2_ci_prepared_write_source_proof(source,target,m,proof,reject_source_if_called,&called,&out)==R2_CI_PREPARED_SOURCE_FAILED &&
        !out.first && !out.last &&
        r2_ci_prepared_project_next_proof(source,target,m,proof,&out)==R2_CI_PREPARED_DELIVERY_FAILED &&
        !out.first && !out.last && !called && proof->valid &&
        proof->phase==prior.phase && proof->fk_checked==prior.fk_checked &&
        r2_ci_prepared_cut_version_equal(&proof->version[0],&prior.version[0]) &&
        r2_ci_prepared_cut_version_equal(&proof->version[1],&prior.version[1]) &&
        r2_ci_prepared_delivery_connections(source,target);
    if(other && r2_ci_prepared_rollback_owned(other)) ok=0;
    if(other && sqlite3_close(other)!=SQLITE_OK) ok=0;
    return ok;
}
static int owned_backlog(sqlite3 *source,sqlite3 *target,const R2CIPreparedManifest *m,int replay,const char *target_path,R2CIPreparedGroup *out)
{
    R2CIPreparedCutProof proof={0};Trace scans={0};int rc=-99,fk_status=0;
#ifdef SQLITE_DBSTATUS_DEFERRED_FKS
    int pending=0,high=0;
    fk_status=sqlite3_db_status(target,SQLITE_DBSTATUS_DEFERRED_FKS,&pending,&high,0)==SQLITE_OK && !pending;
#endif
    if(sqlite3_trace_v2(target,SQLITE_TRACE_STMT,trace_prefix,&scans)!=SQLITE_OK) return rc;
    R2CIPreparedOpenState initial=replay?R2_CI_PREPARED_OPEN_REPLAY:R2_CI_PREPARED_OPEN_PENDING;
    if(r2_ci_prepared_open_state_proof_checked(source,target,m,1,&proof)!=initial || scans.prefix!=1 || !scans.fk) goto done;
    if(replay) {
        /* An independent commit must invalidate the sampled clean prefix. */
        sqlite3 *other=NULL;
        int inserted=sqlite3_open_v2(target_path,&other,SQLITE_OPEN_READWRITE,NULL)==SQLITE_OK &&
            sqlite3_exec(other,"PRAGMA foreign_keys=OFF;INSERT INTO ci_test_fk VALUES(999);",NULL,NULL,NULL)==SQLITE_OK;
        int refused=inserted && r2_ci_prepared_recover_one_proof(source,target,m,&proof,out)==R2_CI_PREPARED_DELIVERY_FAILED &&
            !proof.valid && !out->first && !out->last;
        int restored=inserted && sqlite3_exec(other,"DELETE FROM ci_test_fk WHERE ref=999;",NULL,NULL,NULL)==SQLITE_OK;
        if(sqlite3_close(other)!=SQLITE_OK || !refused || !restored) goto done;
    } else {
        sqlite3_commit_hook(target,reject_commit,NULL);
        int refused=r2_ci_prepared_recover_one_proof(source,target,m,&proof,out)==R2_CI_PREPARED_DELIVERY_FAILED &&
            !proof.valid && !out->first && !out->last;
        sqlite3_commit_hook(target,NULL,NULL);
        if(!refused) goto done;
    }
    scans=(Trace){0};
    if(r2_ci_prepared_open_state_proof_checked(source,target,m,1,&proof)!=initial || scans.prefix!=1 || !scans.fk) goto done;
    int reusable=proof.valid;
    if(reusable && (proof.phase!=(replay?2:1) || proof.pending.last>=proof.head || !proof.checked_span_width || proof.direct_preview || proof.canonical_preview)) goto done;
    if(reusable && (!blocked_reservation(source,target,m,&proof) ||
        !blocked_target_reservation(source,target,m,&proof))) goto done;
    if(sqlite3_trace_v2(source,SQLITE_TRACE_STMT,trace_prefix,&scans)!=SQLITE_OK) goto done;
    scans=(Trace){0};
    for(int i=replay;i<4;i++) {
        R2CIPreparedDeliveryResult expected=i%2?R2_CI_PREPARED_DELIVERY_ACKED:R2_CI_PREPARED_DELIVERY_APPLIED;
        int checked_before=scans.checked_width,catalog_before=scans.catalog;
        if(r2_ci_prepared_recover_one_proof(source,target,m,&proof,out)!=expected ||
            (reusable && (!proof.valid || proof.phase!=(i==3?0:i%2?1:2) || !proof.checked_span_width ||
                scans.prefix || scans.overlap || (fk_status && scans.fk) ||
                (i%2==0 && scans.checked_width<=checked_before)))) goto done;
        if(i%2==1 && getenv("R2_ACK_CATALOG_COUNTS")) {
            FILE *trace=fopen(getenv("R2_ACK_CATALOG_COUNTS"),"a");
            if(!trace) goto done;
            int written=fprintf(trace,"%d %d %d\n",replay,i,scans.catalog-catalog_before);
            if(fclose(trace) || written<0) goto done;
        }
    }
    R2CIPreparedGroup idle={0};
    if(r2_ci_prepared_recover_one_proof(source,target,m,&proof,&idle)!=R2_CI_PREPARED_DELIVERY_IDLE ||
        (reusable && (scans.prefix || (fk_status && scans.fk)))) goto done;
    rc=R2_CI_PREPARED_DELIVERY_ACKED;
done:
    if(sqlite3_trace_v2(source,0,NULL,NULL)!=SQLITE_OK) rc=-99;
    if(sqlite3_trace_v2(target,0,NULL,NULL)!=SQLITE_OK) rc=-99;
    return rc;
}
/* A trigger can leave deferred FK debt even though all typed images
 * matched. The cold-prefix optimization must not publish that group. */
static int owned_reject_fk(sqlite3 *source,sqlite3 *target,const R2CIPreparedManifest *m,R2CIPreparedGroup *out)
{
    R2CIPreparedCutProof proof={0};Trace scans={0};
    if(r2_ci_prepared_open_state_proof_checked(source,target,m,1,&proof)!=R2_CI_PREPARED_OPEN_PENDING) return -99;
    if(sqlite3_trace_v2(target,SQLITE_TRACE_STMT,trace_prefix,&scans)!=SQLITE_OK) return -99;
    int status=r2_ci_prepared_recover_one_proof(source,target,m,&proof,out);
    if(sqlite3_trace_v2(target,0,NULL,NULL)!=SQLITE_OK || status!=R2_CI_PREPARED_DELIVERY_FAILED ||
        proof.valid || !scans.fk || out->first || out->last) return -99;
    return status;
}
int main(int argc,char **argv)
{
    if(argc!=5) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    sqlite3 *a=NULL,*b=NULL;
    if(sqlite3_open_v2(argv[2],&a,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[3],&b,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK) return 2;
    const char *settings="PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;";
    if(sqlite3_exec(a,settings,NULL,NULL,NULL)!=SQLITE_OK || sqlite3_exec(b,settings,NULL,NULL,NULL)!=SQLITE_OK) return 2;
    const char *mode=argv[4];R2CIPreparedGroup g={0};int status=0;
    if(!strcmp(mode,"project-deny")) sqlite3_commit_hook(b,reject_commit,NULL);
    if(!strcmp(mode,"ack-deny")) sqlite3_commit_hook(a,reject_commit,NULL);
    if(!strncmp(mode,"project",7)) status=r2_ci_prepared_project_next(a,b,&m,&g);
    else if(!strncmp(mode,"ack",3)) status=r2_ci_prepared_ack_next(a,b,&m,&g);
    else if(!strcmp(mode,"knowledge")) status=r2_ci_prepared_write_current(a,b,&m,knowledge,NULL);
    else if(!strcmp(mode,"owned-reject-fk")) {
        status=owned_reject_fk(a,b,&m,&g);
        if(status!=-1) return 2;
    }
    else if(!strcmp(mode,"owned-backlog") || !strcmp(mode,"owned-replay-backlog"))
        status=owned_backlog(a,b,&m,!strcmp(mode,"owned-replay-backlog"),argv[3],&g);
    else return 2;
    if(!sqlite3_get_autocommit(a) || !sqlite3_get_autocommit(b) || sqlite3_next_stmt(a,NULL) || sqlite3_next_stmt(b,NULL) ||
        sqlite3_exec(b,"UPDATE ci_ref SET native_id=native_id WHERE id=1;",NULL,NULL,NULL)==SQLITE_OK ||
        sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK) return 2;
    if(status<=0 && (g.first || g.last || r2_ci_prepared_nonzero(g.digest,32))) return 2;
    printf("%d:%" PRId64 ":%" PRId64 "\n",status,g.first,g.last);return 0;
}
