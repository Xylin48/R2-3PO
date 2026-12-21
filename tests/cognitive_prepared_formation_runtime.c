#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_formation.h"

typedef struct {R2CIPreparedConnections *p;sqlite3 *native;int reads,invalid,commits,yields;const char *mode;} Fixture;
static int exec(sqlite3 *db,const char *sql)
{return sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK?0:-1;}
static int reject_commit(void *context) {(void)context;return 1;}
static int reject_third_commit(void *context) {Fixture *f=context;return ++f->commits==3;}
static int trace_fk(unsigned kind,void *context,void *statement,void *detail)
{
    (void)detail;
    if(kind==SQLITE_TRACE_STMT) {
        const char *sql=sqlite3_sql(statement);
        if(sql && !strcmp(sql,"PRAGMA main.foreign_key_check;")) (*(int *)context)++;
    }
    return 0;
}
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_formation_connections(f->p) || !sqlite3_get_autocommit(f->p->work) ||
        !sqlite3_get_autocommit(f->native) || sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int yield(void *context)
{
    Fixture *f=context;f->yields++;
    if(!r2_ci_prepared_formation_connections(f->p)) f->invalid=1;
    return !strcmp(f->mode,"yield") && f->yields==3;
}
static int seed(const char *path)
{
    sqlite3 *db=NULL;
    if(sqlite3_open(path,&db)!=SQLITE_OK || r2_ci_init(db) || r2_ci_registry_init(db) || r2_ci_revision_init(db) ||
        r2_ci_candidate_init(db) || r2_ci_formation_index_init(db) ||
        exec(db,"CREATE TABLE ci_consolidation_meta(id INTEGER PRIMARY KEY,token BLOB);INSERT INTO ci_consolidation_meta VALUES(1,x'03030303030303030303030303030303');") ||
        sqlite3_close(db)!=SQLITE_OK) return 2;
    return 0;
}
static int seed_queue(const char *index,const char *queue)
{
    sqlite3 *i=NULL,*q=NULL;
    if(sqlite3_open_v2(index,&i,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK || exec(i,"PRAGMA foreign_keys=ON;") ||
        sqlite3_open(queue,&q)!=SQLITE_OK || r2_ci_queue_init(q,i) || r2_ci_formation_queue_init(q) ||
        exec(q,"UPDATE ci_queue_meta SET token=x'02020202020202020202020202020202';") || sqlite3_close(q)!=SQLITE_OK || sqlite3_close(i)!=SQLITE_OK) return 2;
    return 0;
}
int main(int argc,char **argv)
{
    if(argc==3 && !strcmp(argv[1],"seed")) return seed(argv[2]);
    if(argc==4 && !strcmp(argv[1],"seed-queue")) return seed_queue(argv[2],argv[3]);
    if(argc!=10) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    int native_dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(native_dir<0 || flock(native_dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={2,2,2,2,2};unsigned char witness[4][16];memcpy(witness,m.token,sizeof(witness));
    R2CIPreparedConnections p={0};
    if(r2_ci_prepared_connections_open(&p,paths,native_dir,&m,witness,quota)) {puts("-2:0:0:0:0:0:0:0:0");if(r2_ci_prepared_connections_close(&p) || close(native_dir)) return 2;return 0;}
    sqlite3 *native=NULL;
    if(sqlite3_open_v2(argv[7],&native,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    Fixture ctx={.p=&p,.native=native,.mode=argv[8]};int64_t id=strtoll(argv[9],NULL,10),admitted=0;
    R2CIFormationInput in={0};R2CIFormationResult result={0};R2CIPreparedGroup group={0};int status=0,model=0;
    if(!strcmp(ctx.mode,"admit")) {
        R2EvidenceGeneration q={0},t={0},g={0};memset(g.bytes,0x71,16);memcpy(q.bytes,m.token[R2_CI_PREPARED_QUEUE_TOKEN],16);memcpy(t.bytes,m.token[R2_CI_PREPARED_TARGET_TOKEN],16);
        status=r2_ci_prepared_formation_offer_add(&p,&q,&t,&g,3,id,&admitted);
        if(!status && p.queue_integrity.valid) {
            int scans=0;int64_t replay=0;
            if(sqlite3_trace_v2(p.queue,SQLITE_TRACE_STMT,trace_fk,&scans)!=SQLITE_OK ||
                r2_ci_prepared_formation_offer_add(&p,&q,&t,&g,3,id,&replay) ||
                sqlite3_trace_v2(p.queue,0,NULL,NULL)!=SQLITE_OK ||
                replay!=admitted || scans || !p.queue_integrity.valid) return 2;
        }
    } else if(!strcmp(ctx.mode,"recover")) status=r2_ci_prepared_recover_one(p.episodic,p.knowledge,&m,&group);
    else {
        if(!strcmp(ctx.mode,"project-deny")) sqlite3_commit_hook(p.knowledge,reject_commit,NULL);
        status=r2_ci_prepared_formation_visit(&p,id,reader,&ctx,yield,&ctx,&in,&result);
        if(status==R2_CI_PREPARED_FORM_INPUT && strcmp(ctx.mode,"visit") && strcmp(ctx.mode,"yield")) {
            if(!r2_ci_prepared_formation_connections(&p) || !r2_ci_formation_input_valid(&in)) return 2;
            R2CIFormationDecision d={0};model++;
            if(strcmp(ctx.mode,"null")) {d.propose=1;strcpy(d.predicate,"related fixture");strcpy(d.scope,"fixture scope");d.offset[0]=1;d.offset[1]=2;d.length[0]=3;d.length[1]=4;}
            if(!strcmp(ctx.mode,"invalid-decision")) d.offset[0]=in.lengths[0];
            if(!strcmp(ctx.mode,"ack-deny")) sqlite3_commit_hook(p.queue,reject_commit,NULL);
            if(!strcmp(ctx.mode,"pub-deny")) sqlite3_commit_hook(p.knowledge,reject_third_commit,&ctx);
            if(!strcmp(ctx.mode,"digest-fork")) in.receipts[1].digest[0]^=1;
            if(!strcmp(ctx.mode,"changed")) {
                sqlite3 *writer=NULL;sqlite3_stmt *st=NULL;
                if(sqlite3_open_v2(argv[7],&writer,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK) return 2;
                int rc=sqlite3_prepare_v2(writer,"UPDATE r2_log_pending_conversations SET user_text='changed fixture' WHERE event_id=?;",-1,&st,NULL);
                if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,in.offer.turn);
                if(rc==SQLITE_OK) rc=sqlite3_step(st);
                if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(writer)!=1 || sqlite3_close(writer)!=SQLITE_OK) return 2;
            }
            int owned=p.cut_proof.valid && p.cut_proof.fk_checked;
            status=r2_ci_prepared_formation_accept(&p,&in,&d,reader,&ctx,&result);
            if(!strcmp(ctx.mode,"changed") && owned &&
                (status!=R2_CI_PREPARED_FORM_RECONSIDER || !p.cut_proof.valid || !p.cut_proof.fk_checked)) return 2;
            if(!strcmp(ctx.mode,"digest-fork") &&
                (status!=R2_CI_PREPARED_FORM_RECONSIDER || p.cut_proof.valid)) return 2;
            if(status==R2_CI_PREPARED_FORM_ACKED && (result.receipts[0].observation!=in.receipts[0].observation ||
                result.receipts[1].observation!=in.receipts[1].observation || !r2_ci_revision_matches(&result.receipts[0],&in.receipts[0]) ||
                !r2_ci_revision_matches(&result.receipts[1],&in.receipts[1]))) return 2;
        }
        if(status!=R2_CI_PREPARED_FORM_ACKED && (result.candidate || result.receipts[0].observation || result.receipts[1].observation)) return 2;
    }
    if(ctx.invalid || !r2_ci_prepared_formation_connections(&p) || !sqlite3_get_autocommit(native) || sqlite3_next_stmt(native,NULL)) return 2;
    printf("%d:%d:%d:%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 "\n",
        status,ctx.reads,model,in.receipts[0].observation,in.receipts[1].observation,result.candidate,result.receipts[0].observation,result.receipts[1].observation,admitted);
    if(sqlite3_close(native)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(native_dir)) return 2;
    return 0;
}
