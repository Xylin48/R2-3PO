#include <stdlib.h>
#include "r2_ci_prepared_open.h"
typedef struct {const char *mode;const R2CIPreparedManifest *m;sqlite3 *target;} Fixture;
typedef struct {unsigned rows,prefix,fk,tail,overlap,checked_width;} ProofTrace;
static int trace_reads(unsigned mask,void *context,void *stmt,void *detail)
{
    (void)detail;ProofTrace *t=context;
    if(mask!=SQLITE_TRACE_STMT) return 0;
    const char *sql=sqlite3_sql(stmt);if(!sql) return 0;
    for(size_t i=0;i<3;i++) if(!strcmp(sql,r2_ci_prepared_rows[i])) t->rows++;
    if(!strcmp(sql,"SELECT first,last,prior,digest FROM main.r2_ci_projection_group_receipt_v1 ORDER BY first;")) t->prefix++;
    if(!strcmp(sql,"PRAGMA main.foreign_key_check;")) t->fk++;
    if(!strcmp(sql,"SELECT first FROM main.r2_ci_projection_group_v1 WHERE last=?;")) t->tail++;
    if(strstr(sql,"r2_ci_projection_ref_replace_v1")) {
        if(strstr(sql,"last>=?2 AND first<=?1")) t->overlap++;
        if(strstr(sql,"first BETWEEN ?3 AND ?1 AND last>=?2")) t->checked_width++;
    }
    return 0;
}
static int reject_commit(void *context) {(void)context;return 1;}
static int execute(sqlite3 *db,const char *sql)
{return sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK?0:-1;}
static int mutate(R2CIPreparedSourceWriter *w,void *context)
{
    Fixture *f=context;sqlite3 *db=w->db;const char *mode=f->mode;
    if(!strcmp(mode,"identity")) {
        R2CIPreparedCursor c={0};
        R2CIPreparedManifest wrong=*f->m;wrong.catalog[0][0]^=1;
        R2CIPreparedSourceWriter inactive=*w;inactive.role_guard_active=0;
        R2CIPreparedSourceWriter uncertain=*w;uncertain.role_authenticated=0;
        if(!r2_ci_prepared_source_writer_matches(w,f->m) ||
            r2_ci_prepared_source_writer_matches(w,&wrong) ||
            r2_ci_prepared_source_writer_bound_tx(f->target,w) ||
            r2_ci_prepared_source_writer_bound_tx(db,&inactive) ||
            !r2_ci_prepared_source_writer_bound_tx(db,w) ||
            !r2_ci_prepared_source_writer_bound_tx(db,&uncertain)) return -1;
        return r2_ci_prepared_role_identity_tx(db,f->m,R2_CI_PREPARED_EPISODIC,&c);
    }
    if(!strcmp(mode,"local-scan")) {
        w->scan_write=3;
        int rc=execute(db,"INSERT INTO ci_turn_gap_progress(scan_id,native_id,through_scan,through_native) VALUES(1,2,3,4);");
        w->scan_write=0;return rc;
    }
    if(!strcmp(mode,"deny-target")) {
        (void)execute(f->target,"UPDATE ci_test_fk SET ref=ref;");return 0;
    }
    if(!strcmp(mode,"noop")) return execute(db,"UPDATE ci_ref SET native_id=4 WHERE id=99;");
    if(!strcmp(mode,"delete")) return execute(db,"DELETE FROM ci_ref WHERE id=1;");
    if(!strcmp(mode,"uncaptured")) return execute(db,"UPDATE ci_ref SET native_id=12 WHERE id=1;");
    if(!strcmp(mode,"replace") || !strcmp(mode,"replace-again")) {
        R2CIPreparedRow key={.entity=0},row={0};key.cell[0].type=SQLITE_INTEGER;key.cell[0].number=1;
        if(r2_ci_prepared_read_row(db,&key,&row)!=1) return -1;
        row.cell[3].number=!strcmp(mode,"replace")?9:10;return r2_ci_prepared_source_replace_tx(w,&row);
    }
    if(execute(db,"UPDATE ci_owner_probe SET observation=observation+1 WHERE owner=2;")) return -1;
    if(!strcmp(mode,"stale")) return 1;
    if(!strcmp(mode,"known-retry")) return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;
    if(!strcmp(mode,"known-retry-denied")) {
        (void)execute(db,"UPDATE r2_ci_split_role_v1 SET role='knowledge';");
        return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;
    }
    if(!strcmp(mode,"deny-event")) { (void)execute(db,"INSERT INTO r2_ci_projection_event_v1(entity,operation,before_row,after_row) VALUES('ci_ref','insert',NULL,'[]');");return 0; }
    if(!strcmp(mode,"deny-span")) { (void)execute(db,"INSERT INTO r2_ci_projection_ref_replace_v1 VALUES(1,1);");return 0; }
    if(!strcmp(mode,"deny-commit")) { (void)execute(db,"COMMIT;");return 0; }
    if(!strcmp(mode,"deny-pragma")) { (void)execute(db,"PRAGMA foreign_keys=OFF;");return 0; }
    if(!strcmp(mode,"deny-role")) { (void)execute(db,"UPDATE r2_ci_split_role_v1 SET role='knowledge';");return 0; }
    if(execute(db,"UPDATE ci_source_revision SET observation=observation+1,revision=revision+1 WHERE native_id=3;")) return -1;
    if(!strcmp(mode,"direct-batch")) return 0;
    return execute(db,"INSERT INTO ci_ref(id,generation,owner,native_id) SELECT 2,generation,owner,8 FROM ci_ref WHERE id=1;");
}
static int trace_zero(const ProofTrace *a,const ProofTrace *b)
{return !a->rows && !a->prefix && !a->fk && !b->rows && !b->prefix && !b->fk;}
/* Same handles across the actual source commit, rollback-only preview,
 * independent target commit and source ACK. Trace counts distinguish
 * proof reuse from returning a superficially correct final status. */
static int owned_cycle(sqlite3 *a,sqlite3 *b,const R2CIPreparedManifest *m,
    const char *mode,R2CIPreparedGroup *out)
{
    R2CIPreparedCutProof proof={0};R2CIPreparedGroup group={0};
    if(r2_ci_prepared_open_state_proof_checked(a,b,m,1,&proof)!=R2_CI_PREPARED_OPEN_CURRENT) return -99;
    int owned=proof.valid && proof.fk_checked;
    int fk_status=0;
#ifdef SQLITE_DBSTATUS_DEFERRED_FKS
    int pending=0,high=0;
    fk_status=sqlite3_db_status(b,SQLITE_DBSTATUS_DEFERRED_FKS,&pending,&high,0)==SQLITE_OK && !pending;
#endif
    ProofTrace x={0},y={0};Fixture f={.m=m,.target=b};
    if(sqlite3_trace_v2(a,SQLITE_TRACE_STMT,trace_reads,&x)!=SQLITE_OK ||
        sqlite3_trace_v2(b,SQLITE_TRACE_STMT,trace_reads,&y)!=SQLITE_OK) return -99;
    int status=-99;
    if(!strcmp(mode,"proof-retry")) {
        /* A cold canonical-only proof must be upgraded by independently
           checking both FK sets, without walking the authenticated
           canonical rows/receipt prefix again. Initial full open above
           still proves complete history. */
        r2_ci_prepared_cut_proof_clear(&proof);
        R2CIPreparedCursor cold={0};
        if(execute(a,"BEGIN IMMEDIATE;") || execute(b,"BEGIN;") ||
            r2_ci_prepared_current_proof_tx(a,b,m,&proof,&cold) ||
            r2_ci_prepared_rollback_owned(b) || r2_ci_prepared_rollback_owned(a) ||
            proof.fk_checked) goto done;
        int cold_owned=proof.valid;
        x=(ProofTrace){0};y=(ProofTrace){0};
        if(r2_ci_prepared_open_state_proof_checked(a,b,m,0,&proof)!=R2_CI_PREPARED_OPEN_CURRENT ||
            !x.fk || !y.fk ||
            (cold_owned && (!proof.valid || !proof.fk_checked || x.rows || y.rows || y.prefix))) goto done;
        x=(ProofTrace){0};y=(ProofTrace){0};
        f.mode="known-retry";
        if(r2_ci_prepared_write_source_proof(a,b,m,&proof,mutate,&f,out)!=R2_CI_PREPARED_SOURCE_FAILED ||
            (owned && (!proof.valid || !trace_zero(&x,&y)))) goto done;
        x=(ProofTrace){0};y=(ProofTrace){0};
        if(r2_ci_prepared_open_state_proof_checked(a,b,m,0,&proof)!=R2_CI_PREPARED_OPEN_CURRENT ||
            (owned && !trace_zero(&x,&y))) goto done;
        f.mode="known-retry-denied";
        if(r2_ci_prepared_write_source_proof(a,b,m,&proof,mutate,&f,out)!=R2_CI_PREPARED_SOURCE_FAILED ||
            proof.valid) goto done;
        status=R2_CI_PREPARED_SOURCE_FAILED;
        goto done;
    }
    if(!strcmp(mode,"proof-uncaptured") || !strcmp(mode,"proof-meta-fallback")) {
        f.mode=!strcmp(mode,"proof-uncaptured")?"uncaptured":"identity";
        status=r2_ci_prepared_write_source_proof(a,b,m,&proof,mutate,&f,out);
        if(!strcmp(mode,"proof-uncaptured")) {
            if(status!=R2_CI_PREPARED_SOURCE_FAILED || proof.valid || !x.rows || !y.rows) status=-99;
        } else if(status!=R2_CI_PREPARED_SOURCE_NO_GROUP || !x.rows || !y.rows ||
            !x.fk || !y.fk || (owned && !y.prefix)) status=-99;
        goto done;
    }
    if(!strcmp(mode,"proof-cycle")) {
        f.mode="local-scan";
        if(r2_ci_prepared_write_source_proof(a,b,m,&proof,mutate,&f,&group)!=R2_CI_PREPARED_SOURCE_NO_GROUP ||
            group.first || group.last || (owned && (!proof.valid || proof.phase || !trace_zero(&x,&y)))) goto done;
        x=(ProofTrace){0};y=(ProofTrace){0};
        f.mode="noop";
        if(r2_ci_prepared_write_source_proof(a,b,m,&proof,mutate,&f,&group)!=R2_CI_PREPARED_SOURCE_NO_GROUP ||
            group.first || group.last || !x.rows || !y.rows || !x.fk || !y.fk ||
            (owned && (!proof.valid || y.prefix))) goto done;
    }
    x=(ProofTrace){0};y=(ProofTrace){0};
    int side_effect=!strcmp(mode,"proof-cycle-side-effect");
    f.mode=side_effect?"replace-again":"direct-batch";
    if(r2_ci_prepared_write_source_proof(a,b,m,&proof,mutate,&f,&group)!=R2_CI_PREPARED_SOURCE_COMMITTED ||
        !group.first || !group.last || !x.rows || !y.rows || !x.fk || !y.fk ||
        (owned && (!proof.valid || proof.phase!=1 || proof.direct_preview==side_effect ||
            proof.checked_span_width==side_effect || y.prefix ||
            (side_effect?!x.overlap:(x.overlap || !x.checked_width))))) goto done;
    x=(ProofTrace){0};y=(ProofTrace){0};
    if(r2_ci_prepared_project_next_proof(a,b,m,&proof,out)!=R2_CI_PREPARED_DELIVERY_APPLIED ||
        group.first!=out->first || group.last!=out->last || memcmp(group.digest,out->digest,32)) goto done;
    /* A local trigger still requires complete canonical comparison.
       With an authenticated clean prefix and SQLite's FK status witness,
       applying that trigger does not require a second full FK scan. */
    if(owned && (!proof.valid || proof.phase!=2 || proof.checked_span_width==side_effect || y.prefix ||
        (!side_effect && (x.overlap || !x.checked_width)) ||
        (side_effect?(!x.rows || !y.rows || (!!y.fk)==fk_status):!trace_zero(&x,&y)))) goto done;
    x=(ProofTrace){0};y=(ProofTrace){0};
    if(r2_ci_prepared_ack_next_proof(a,b,m,&proof,out)!=R2_CI_PREPARED_DELIVERY_ACKED ||
        group.first!=out->first || group.last!=out->last || memcmp(group.digest,out->digest,32) ||
        (owned && (!proof.valid || proof.phase || proof.checked_span_width==side_effect ||
            x.tail || !trace_zero(&x,&y)))) goto done;
    /* The exact ACK has already verified this group's final images.
       Repeated local-only writes at the same cut need no tail walk. */
    f.mode="identity";
    for(int i=0;owned && i<2;i++) {
        x=(ProofTrace){0};y=(ProofTrace){0};
        R2CIPreparedGroup local={0};
        if(!proof.tail_images_checked ||
            r2_ci_prepared_write_source_proof(a,b,m,&proof,mutate,&f,&local)!=R2_CI_PREPARED_SOURCE_NO_GROUP ||
            local.first || local.last || !proof.valid || proof.phase || x.tail || y.tail || !trace_zero(&x,&y)) goto done;
    }
    status=R2_CI_PREPARED_DELIVERY_ACKED;
done:
    if(sqlite3_trace_v2(a,0,NULL,NULL)!=SQLITE_OK || sqlite3_trace_v2(b,0,NULL,NULL)!=SQLITE_OK) return -99;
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
    if(execute(a,settings) || execute(b,settings)) return 2;
    const char *mode=argv[4];R2CIPreparedGroup g={0};int status=0;Fixture context={mode,&m,b};
    if(!strcmp(mode,"commit-deny")) sqlite3_commit_hook(a,reject_commit,NULL);
    if(!strcmp(mode,"project")) status=r2_ci_prepared_project_next(a,b,&m,&g);
    else if(!strcmp(mode,"ack")) status=r2_ci_prepared_ack_next(a,b,&m,&g);
    else if(!strncmp(mode,"proof-",6)) status=owned_cycle(a,b,&m,mode,&g);
    else status=r2_ci_prepared_write_source(a,b,&m,mutate,&context,&g);
    if(status==-99) return 2;
    if(!sqlite3_get_autocommit(a) || !sqlite3_get_autocommit(b) || sqlite3_next_stmt(a,NULL) || sqlite3_next_stmt(b,NULL) ||
        execute(b,"UPDATE ci_ref SET native_id=native_id WHERE id=1;")==0 ||
        sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK) return 2;
    if(status<=0 && (g.first || g.last || r2_ci_prepared_nonzero(g.digest,32))) return 2;
    printf("%d:%" PRId64 ":%" PRId64 "\n",status,g.first,g.last);return 0;
}
