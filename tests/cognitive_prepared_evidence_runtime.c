#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_evidence.h"

typedef struct {
    sqlite3 *source,*target;
    const R2CIPreparedManifest *manifest;
    R2EvidenceGeneration generation;
    const char *mode;
    int reads,lock_error,commits;
} Fixture;
typedef struct {int rows,prefix,fk;} ProofTrace;
static int proof_trace(unsigned mask,void *context,void *statement,void *unused)
{
    (void)unused;
    if(mask!=SQLITE_TRACE_STMT) return 0;
    const char *sql=sqlite3_sql((sqlite3_stmt*)statement);
    if(!sql) return 0;
    ProofTrace *t=context;
    for(size_t i=0;i<3;i++) if(!strcmp(sql,r2_ci_prepared_rows[i])) t->rows++;
    if(!strcmp(sql,"SELECT first,last,prior,digest FROM main.r2_ci_projection_group_receipt_v1 ORDER BY first;")) t->prefix++;
    if(!strcmp(sql,"PRAGMA main.foreign_key_check;")) t->fk++;
    return 0;
}
static int reject_commit(void *context) {(void)context;return 1;}
static int reject_second_commit(void *context) {Fixture *f=context;return ++f->commits==2;}
static int execute(sqlite3 *db,const char *sql)
{return sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK?0:-1;}
static int competing_probe(R2CIPreparedSourceWriter *w,void *context)
{
    (void)context;
    return execute(w->db,"UPDATE ci_owner_probe SET observation=observation+1 WHERE owner=2;");
}
static int fixture_reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;*out=(R2EvidenceScopedPage){0};
    if(!sqlite3_get_autocommit(f->source) || !sqlite3_get_autocommit(f->target) ||
        sqlite3_next_stmt(f->source,NULL) || sqlite3_next_stmt(f->target,NULL) || limit!=1) {f->lock_error=1;return -1;}
    if(!strcmp(f->mode,"unavailable")) return -1;
    if(!strcmp(f->mode,"unenrolled")) return 1;
    out->generation=f->generation;
    if(!strcmp(f->mode,"generation") || (!strcmp(f->mode,"exact-generation") && through)) out->generation.bytes[0]^=0x80;
    if(!strcmp(f->mode,"invalid-probe") && !through) {out->page.next_after_id=1;return 0;}
    if(!through) {
        if(!strcmp(f->mode,"competing")) {
            R2CIPreparedGroup a={0},b={0},c={0};
            if(r2_ci_prepared_write_source(f->source,f->target,f->manifest,competing_probe,NULL,&a)!=R2_CI_PREPARED_SOURCE_COMMITTED ||
                r2_ci_prepared_project_next(f->source,f->target,f->manifest,&b)!=R2_CI_PREPARED_DELIVERY_APPLIED ||
                r2_ci_prepared_ack_next(f->source,f->target,f->manifest,&c)!=R2_CI_PREPARED_DELIVERY_ACKED ||
                !r2_ci_prepared_group_equal(&a,&b) || !r2_ci_prepared_group_equal(&a,&c)) {f->lock_error=1;return -1;}
        }
        return 0;
    }
    if(!strcmp(f->mode,"exact-unavailable")) return -1;
    if(!strcmp(f->mode,"exact-unenrolled")) return 1;
    if(after+1!=through) {f->lock_error=1;return -1;}
    out->page.next_after_id=after;
    if(!strcmp(f->mode,"missing")) return 0;
    R2EvidenceRecord *r=calloc(1,sizeof(*r));if(!r) return -1;
    out->page.records=r;out->page.count=1;out->page.next_after_id=through;
    r->owner=owner;r->id=through;r->field_count=r2_evidence_field_count(owner);
    r->fields[0].type=R2_EVIDENCE_TEXT;
    const char *text=!strcmp(f->mode,"changed")?"changed evidence":"original evidence";
    r->fields[0].bytes=(unsigned char *)strdup(text);r->fields[0].length=strlen(text);
    if(!r->fields[0].bytes) {r2_evidence_scoped_release(out);return -1;}
    if(!strcmp(f->mode,"invalid-exact")) r->id++;
    return 0;
}
static int knowledge_bound(sqlite3 *db,void *context)
{
    Fixture *f=context;
    if(!r2_ci_prepared_knowledge_bound_tx(db,f->manifest)) return -1;
    if(execute(db,"INSERT INTO ci_test_outcome VALUES(1);")) return -1;
    if(!strcmp(f->mode,"knowledge-deny")) (void)execute(db,"PRAGMA recursive_triggers=OFF;");
    if(!strcmp(f->mode,"knowledge-deny-mirror")) (void)execute(db,"UPDATE ci_ref SET native_id=native_id;");
    return 0;
}
int main(int argc,char **argv)
{
    if(argc==3 && !strcmp(argv[1],"seed")) {
        sqlite3 *db=NULL;
        if(sqlite3_open(argv[2],&db)!=SQLITE_OK || r2_ci_init(db) || r2_ci_registry_init(db) || r2_ci_revision_init(db) || sqlite3_close(db)!=SQLITE_OK) return 2;
        return 0;
    }
    if(argc!=7) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    sqlite3 *a=NULL,*b=NULL;
    if(sqlite3_open_v2(argv[2],&a,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[3],&b,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK) return 2;
    const char *settings="PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;";
    if(execute(a,settings) || execute(b,settings)) return 2;
    const char *mode=argv[4];Fixture ctx={.source=a,.target=b,.manifest=&m,.mode=mode};
    memset(ctx.generation.bytes,0x71,16);
    R2EvidenceKey key={ctx.generation,(R2EvidenceOwner)atoi(argv[5]),9};
    R2CIPreparedEvidence v={0};R2EvidenceScopedPage payload={0};R2CIPreparedGroup group={0};int status=0;
    if(!strcmp(mode,"source-deny")) sqlite3_commit_hook(a,reject_commit,NULL);
    if(!strcmp(mode,"project-deny")) sqlite3_commit_hook(b,reject_commit,NULL);
    if(!strcmp(mode,"ack-deny")) sqlite3_commit_hook(a,reject_second_commit,&ctx);
    if(!strcmp(mode,"recover")) status=r2_ci_prepared_recover_one(a,b,&m,&group);
    else if(!strncmp(mode,"knowledge",9)) status=r2_ci_prepared_write_current(a,b,&m,knowledge_bound,&ctx);
    else if(!strcmp(mode,"proof") || !strcmp(mode,"proof-fallback")) {
        R2CIPreparedCutProof proof={0};ProofTrace source={0},target={0};
        if(r2_ci_prepared_open_state_proof_checked(a,b,&m,1,&proof)!=R2_CI_PREPARED_OPEN_CURRENT ||
            !r2_ci_prepared_canonical_schema_exact_tx(a) || !r2_ci_prepared_canonical_schema_exact_tx(b)) return 2;
        int owned=proof.valid && proof.fk_checked;
        if(sqlite3_trace_v2(a,SQLITE_TRACE_STMT,proof_trace,&source)!=SQLITE_OK ||
            sqlite3_trace_v2(b,SQLITE_TRACE_STMT,proof_trace,&target)!=SQLITE_OK) return 2;
        status=r2_ci_prepared_evidence_observe_proof(a,b,&m,&proof,&key,fixture_reader,&ctx,atoi(argv[6]),&v,&payload);
        if(sqlite3_trace_v2(a,0,NULL,NULL)!=SQLITE_OK || sqlite3_trace_v2(b,0,NULL,NULL)!=SQLITE_OK) return 2;
        if(!strcmp(mode,"proof-fallback")) {
            if(status!=R2_CI_PREPARED_EVIDENCE_ERROR || !source.rows || !target.rows) return 2;
        } else {
            if(status!=R2_CI_PREPARED_EVIDENCE_RECORDED ||
                (owned && (!proof.valid || proof.phase || source.rows || target.rows || source.prefix || target.prefix))) return 2;
#ifdef SQLITE_DBSTATUS_DEFERRED_FKS
            if(owned && (source.fk || target.fk)) return 2;
#endif
        }
    } else status=r2_ci_prepared_evidence_observe(a,b,&m,&key,fixture_reader,&ctx,atoi(argv[6]),&v,&payload);
    if(ctx.lock_error || !sqlite3_get_autocommit(a) || !sqlite3_get_autocommit(b) || sqlite3_next_stmt(a,NULL) || sqlite3_next_stmt(b,NULL)) return 2;
    if(status && (v.owner.observation || v.has_revision || v.ref || payload.page.count || payload.page.records)) return 2;
    if(!status && v.owner.observation && ((v.resolution==R2_CI_RESOLVED)!=(payload.page.count==1))) return 2;
    printf("%d:%d:%d:%d:%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%zu:%" PRId64 ":%" PRId64 "\n",
        status,ctx.reads,v.resolution,v.has_revision,v.owner.observation,v.revision.observation,v.revision.revision,v.ref,payload.page.count,group.first,group.last);
    r2_evidence_scoped_release(&payload);
    if(sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK) return 2;
    return 0;
}
