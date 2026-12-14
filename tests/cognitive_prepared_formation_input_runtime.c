#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_formation_input.h"

typedef struct {
    sqlite3 *source,*knowledge,*native;
    const R2CIPreparedManifest *m;
    const char *mode;
    int reads,yields,invalid;
} Fixture;
static int exec(sqlite3 *db,const char *sql)
{return sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK?0:-1;}
static int reject_commit(void *context) {(void)context;return 1;}
static int change_prior(R2CIPreparedSourceWriter *writer,void *context)
{
    (void)context;
    return exec(writer->db,"UPDATE ci_source_revision SET observation=observation+1,revision=revision+1,digest=zeroblob(32) WHERE owner=2 AND native_id=3;");
}
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_delivery_connections(f->source,f->knowledge) || !sqlite3_get_autocommit(f->native)) {f->invalid=1;return -1;}
    if(f->reads==3 && !strcmp(f->mode,"competing")) {
        R2CIPreparedGroup a={0},b={0},c={0};
        if(r2_ci_prepared_write_source(f->source,f->knowledge,f->m,change_prior,NULL,&a)!=R2_CI_PREPARED_SOURCE_COMMITTED ||
            r2_ci_prepared_project_next(f->source,f->knowledge,f->m,&b)!=R2_CI_PREPARED_DELIVERY_APPLIED ||
            r2_ci_prepared_ack_next(f->source,f->knowledge,f->m,&c)!=R2_CI_PREPARED_DELIVERY_ACKED ||
            !r2_ci_prepared_group_equal(&a,&b) || !r2_ci_prepared_group_equal(&a,&c)) {f->invalid=1;return -1;}
    }
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int yield(void *context)
{
    Fixture *f=context;f->yields++;
    if(!r2_ci_prepared_delivery_connections(f->source,f->knowledge) || !sqlite3_get_autocommit(f->native)) f->invalid=1;
    return !strncmp(f->mode,"yield",5) && f->yields==atoi(f->mode+5);
}
static int check_read(sqlite3 *db,void *context)
{
    Fixture *f=context;f->reads++;
    if(sqlite3_txn_state(db,"main")!=SQLITE_TXN_READ || sqlite3_txn_state(f->source,"main")!=SQLITE_TXN_WRITE ||
        !r2_ci_prepared_knowledge_bound_tx(db,f->m)) {f->invalid=1;return -1;}
    if(!strcmp(f->mode,"read-deny")) (void)exec(db,"INSERT INTO ci_test_outcome VALUES(1);");
    if(!strcmp(f->mode,"read-commit")) (void)exec(db,"COMMIT;");
    if(!strcmp(f->mode,"read-pragma")) (void)exec(db,"PRAGMA recursive_triggers=OFF;");
    return !strcmp(f->mode,"read-retry")?1:0;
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
    sqlite3 *a=NULL,*b=NULL,*native=NULL;
    if(sqlite3_open_v2(argv[2],&a,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[3],&b,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[4],&native,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    const char *settings="PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;";
    if(exec(a,settings) || exec(b,settings)) return 2;
    Fixture ctx={.source=a,.knowledge=b,.native=native,.m=&m,.mode=argv[5]};
    R2CIFormationOffer offer={.id=1,.prior=3,.turn=9,.state=R2_CI_FORM_PENDING};
    memcpy(offer.queue.bytes,m.token[R2_CI_PREPARED_QUEUE_TOKEN],16);memcpy(offer.target.bytes,m.token[R2_CI_PREPARED_TARGET_TOKEN],16);memset(offer.generation.bytes,0x71,16);
    if(!strcmp(ctx.mode,"wrong-queue")) offer.queue.bytes[0]^=1;
    if(!strcmp(ctx.mode,"wrong-target")) offer.target.bytes[0]^=1;
    if(!strcmp(ctx.mode,"decided")) offer.state=R2_CI_FORM_DECIDED;
    if(!strcmp(ctx.mode,"bad-endpoints")) offer.prior=9;
    if(!strcmp(ctx.mode,"source-deny")) sqlite3_commit_hook(a,reject_commit,NULL);
    if(!strcmp(ctx.mode,"project-deny")) sqlite3_commit_hook(b,reject_commit,NULL);
    R2CIFormationInput in={0};R2CIPreparedGroup group={0};int status=0;
    if(!strcmp(ctx.mode,"recover")) status=r2_ci_prepared_recover_one(a,b,&m,&group);
    else if(!strncmp(ctx.mode,"read-",5)) status=r2_ci_prepared_read_current(a,b,&m,check_read,&ctx);
    else status=r2_ci_prepared_formation_prepare(a,b,&m,&offer,reader,&ctx,yield,&ctx,&in);
    if(ctx.invalid || !r2_ci_prepared_delivery_connections(a,b) || !sqlite3_get_autocommit(native) || sqlite3_next_stmt(native,NULL)) return 2;
    if(in.offer.id) {
        if(status || !r2_ci_formation_input_valid(&in) || !r2_ci_formation_offer_same(&offer,&in.offer)) return 2;
        R2CIFormationDecision d={0};if(!r2_ci_formation_decision_valid(&in,&d)) return 2;
        d.propose=1;strcpy(d.predicate,"relates");strcpy(d.scope,"fixture");d.length[0]=1;d.length[1]=1;
        if(!r2_ci_formation_decision_valid(&in,&d)) return 2;
        d.offset[1]=in.lengths[1];if(r2_ci_formation_decision_valid(&in,&d)) return 2;
    } else if(in.lengths[0] || in.lengths[1] || in.receipts[0].observation || in.receipts[1].observation || in.user[0][0] || in.user[1][0]) return 2;
    printf("%d:%d:%d:%zu:%zu:%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 "\n",
        status,ctx.reads,ctx.yields,in.lengths[0],in.lengths[1],in.receipts[0].observation,in.receipts[1].observation,
        in.receipts[0].revision,in.receipts[1].revision,group.first,group.last);
    if(sqlite3_close(native)!=SQLITE_OK || sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK) return 2;
    return 0;
}
