#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_reasoning_basis.h"
typedef struct {sqlite3 *source,*knowledge,*native;const R2CIPreparedManifest *m;const char *mode;int reads,yields,invalid;} Fixture;
static int exec(sqlite3 *db,const char *sql)
{return sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK?0:-1;}
static int deny(void *context) {(void)context;return 1;}
static int change(R2CIPreparedSourceWriter *w,void *context)
{
    Fixture *f=context;
    return exec(w->db,!strcmp(f->mode,"negative-race")?"UPDATE ci_owner_probe SET observation=observation+1 WHERE owner=2;":
        "UPDATE ci_source_revision SET observation=observation+1,revision=revision+1,digest=zeroblob(32) WHERE owner=2 AND native_id=3;");
}
static int compete(Fixture *f)
{
    R2CIPreparedGroup a={0},b={0},c={0};
    return r2_ci_prepared_write_source(f->source,f->knowledge,f->m,change,f,&a)!=R2_CI_PREPARED_SOURCE_COMMITTED ||
        r2_ci_prepared_project_next(f->source,f->knowledge,f->m,&b)!=R2_CI_PREPARED_DELIVERY_APPLIED ||
        r2_ci_prepared_ack_next(f->source,f->knowledge,f->m,&c)!=R2_CI_PREPARED_DELIVERY_ACKED ||
        !r2_ci_prepared_group_equal(&a,&b) || !r2_ci_prepared_group_equal(&a,&c);
}
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_delivery_connections(f->source,f->knowledge) || !sqlite3_get_autocommit(f->native) || sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    if(f->reads==5 && !strcmp(f->mode,"positive-race") && compete(f)) {f->invalid=1;return -1;}
    if(f->reads==2 && !strcmp(f->mode,"unavailable-first")) {*out=(R2EvidenceScopedPage){0};return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int yield(void *context)
{
    Fixture *f=context;f->yields++;
    if(!r2_ci_prepared_delivery_connections(f->source,f->knowledge) || !sqlite3_get_autocommit(f->native)) f->invalid=1;
    if(f->yields==2 && !strcmp(f->mode,"negative-race") && compete(f)) f->invalid=1;
    return !strncmp(f->mode,"yield",5) && f->yields==atoi(f->mode+5);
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
    sqlite3 *a=NULL,*b=NULL,*native=NULL;
    if(sqlite3_open_v2(argv[2],&a,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK || sqlite3_open_v2(argv[3],&b,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[4],&native,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    const char *settings="PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;";
    if(exec(a,settings) || exec(b,settings)) return 2;
    Fixture ctx={.source=a,.knowledge=b,.native=native,.m=&m,.mode=argv[5]};
    R2CIRevision retained[3]={0};R2CIPreparedReasonBasis basis={0};R2CIPreparedGroup group={0};int status=0,recheck=0;
    if(!strcmp(ctx.mode,"baseline")) {
        for(size_t i=0;i<3;i++) {
            R2EvidenceKey key={.owner=R2_EVIDENCE_LIFE_LOG,.id=(int64_t)(3+i*3)};memset(key.generation.bytes,0x71,16);
            R2CIPreparedEvidence v={0};R2EvidenceScopedPage page={0};
            if(r2_ci_prepared_evidence_observe(a,b,&m,&key,reader,&ctx,0,&v,&page)!=R2_CI_PREPARED_EVIDENCE_RECORDED || v.resolution!=R2_CI_RESOLVED || !v.has_revision || page.page.count!=1 || !r2_ci_turn_valid(page.page.records)) return 2;
            retained[i]=v.revision;r2_evidence_scoped_release(&page);
        }
        f=fopen(argv[6],"wb");if(!f) return 2;
        if(fwrite(retained,sizeof(retained),1,f)!=1 || fclose(f)) return 2;
    } else if(!strcmp(ctx.mode,"recover")) status=r2_ci_prepared_recover_one(a,b,&m,&group);
    else {
        f=fopen(argv[6],"rb");if(!f) return 2;
        if(fread(retained,sizeof(retained),1,f)!=1 || fclose(f)) return 2;
        size_t count=3;
        if(!strcmp(ctx.mode,"duplicate")) retained[1]=retained[0];
        if(!strcmp(ctx.mode,"invalid-count")) count=4;
        if(!strcmp(ctx.mode,"future")) retained[0].observation+=1000;
        if(!strcmp(ctx.mode,"wrong-owner")) retained[0].key.owner=R2_EVIDENCE_MEMORY;
        if(!strcmp(ctx.mode,"source-deny")) sqlite3_commit_hook(a,deny,NULL);
        if(!strcmp(ctx.mode,"project-deny")) sqlite3_commit_hook(b,deny,NULL);
        status=r2_ci_prepared_reason_basis_refresh(a,b,&m,retained,count,reader,&ctx,yield,&ctx,&basis);
        if(status==R2_CI_PREPARED_BASIS_READY || status==R2_CI_PREPARED_BASIS_OBSOLETE) {
            R2CIPreparedBasisCheck check={&m,&basis,R2_CI_PREPARED_BASIS_ERROR};
            if(r2_ci_prepared_read_current(a,b,&m,r2_ci_prepared_reason_basis_check,&check) || check.status!=status) return 2;
            recheck=check.status;
            if(!strcmp(ctx.mode,"receipt-mismatch")) {
                basis.retained[0].observation++;
                if(sqlite3_exec(a,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK || sqlite3_exec(b,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
                recheck=r2_ci_prepared_reason_basis_tx(b,&m,retained,count,&basis);
                if(r2_ci_prepared_rollback_owned(b) || r2_ci_prepared_rollback_owned(a)) return 2;
            }
        } else if(basis.count || basis.obsolete_slot || basis.fresh[0].observation) return 2;
    }
    if(ctx.invalid || !r2_ci_prepared_delivery_connections(a,b) || !sqlite3_get_autocommit(native) || sqlite3_next_stmt(native,NULL)) return 2;
    printf("%d:%d:%d:%zu:%d:%d:%d\n",status,ctx.reads,ctx.yields,basis.obsolete_slot,basis.obsolete.resolution,basis.incomplete,recheck);
    if(sqlite3_close(native)!=SQLITE_OK || sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK) return 2;
    return 0;
}
