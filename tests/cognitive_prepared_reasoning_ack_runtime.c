#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_reasoning_ack.h"

typedef struct {R2CIPreparedConnections *p;const char *mode;int kind,called;} Fixture;
static int exec(sqlite3 *db,const char *sql)
{return sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK?0:-1;}
static int deny(void *context) {(void)context;return 1;}
/* Fixture semantic callback, not the original reasoning receipt parser.
 * Exercise both exact identity predicates and transaction permissions. */
static int ack(sqlite3 *work,sqlite3 *knowledge,void *context)
{
    Fixture *f=context;f->called++;
    if(sqlite3_txn_state(f->p->episodic,"main")!=SQLITE_TXN_WRITE || sqlite3_txn_state(knowledge,"main")!=SQLITE_TXN_READ ||
        sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE || !sqlite3_get_autocommit(f->p->queue)) return -1;
    if(!strcmp(f->mode,"deny-knowledge")) (void)exec(knowledge,"DELETE FROM ci_test_reason_result;");
    if(!strcmp(f->mode,"deny-meta")) (void)exec(work,"UPDATE ci_workspace_meta SET next_id=9;");
    if(!strcmp(f->mode,"deny-delivery")) (void)exec(work,"UPDATE ci_delivery SET done=4;");
    if(!strcmp(f->mode,"deny-commit")) (void)exec(work,"COMMIT;");
    if(!strcmp(f->mode,"deny-pragma")) (void)exec(knowledge,"PRAGMA recursive_triggers=OFF;");
    if(!strcmp(f->mode,"deny-cross")) (void)exec(work,f->kind==1?"UPDATE ci_concept_knowledge_intent SET state=2;":"UPDATE ci_concept_reasoning SET status=2;");
    if(!strcmp(f->mode,"accept-pending")) return 1;
    if(!strcmp(f->mode,"no-result-applied")) return 0;
    if(!strcmp(f->mode,"wrong-row")) return exec(work,f->kind==1?
        "UPDATE ci_concept_reasoning SET status=2 WHERE id=2;":
        "UPDATE ci_concept_knowledge_intent SET state=2 WHERE receipt=2;")?-1:1;
    const char *update=f->kind==1?"UPDATE ci_concept_reasoning SET status=2 WHERE id=1 AND status=1;":"UPDATE ci_concept_knowledge_intent SET state=2 WHERE receipt=1 AND state=1;";
    if(!strcmp(f->mode,"write-no-result")) { (void)exec(work,update);return 0; }
    if(!strcmp(f->mode,"multi")) return exec(work,f->kind==1?"UPDATE ci_concept_reasoning SET status=2;":"UPDATE ci_concept_knowledge_intent SET state=2;")?-1:1;
    sqlite3_stmt *st=NULL;const R2CIPreparedManifest *m=&f->p->manifest;
    int rc=sqlite3_prepare_v2(knowledge,"SELECT 1 FROM ci_test_reason_result WHERE kind=?1 AND receipt=1 AND workspace=?2 AND target=?3 AND journal=?4 AND observation=3;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,f->kind);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,m->token[R2_CI_PREPARED_WORK_TOKEN],16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,m->token[R2_CI_PREPARED_TARGET_TOKEN],16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,m->token[R2_CI_PREPARED_JOURNAL_TOKEN],16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;if(found) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    const char *query=f->kind==1?"SELECT count(*) FROM ci_concept_reasoning WHERE id=1 AND observation=3 AND status=2;":"SELECT count(*) FROM ci_concept_knowledge_intent WHERE receipt=1 AND observation=3 AND state=2;";
    if(r2_ci_prepared_scalar(work,query,1)) return 1;
    const char *pending=f->kind==1?"SELECT count(*) FROM ci_concept_reasoning WHERE id=1 AND observation=3 AND status=1;":"SELECT count(*) FROM ci_concept_knowledge_intent WHERE receipt=1 AND observation=3 AND state=1;";
    if(!r2_ci_prepared_scalar(work,pending,1) || exec(work,update) || sqlite3_changes(work)!=1 || !r2_ci_prepared_scalar(work,query,1)) return -1;
    return 1;
}
int main(int argc,char **argv)
{
    if(argc!=9) return 2;
    int native=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(native<0 || flock(native,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={2,2,2,2,2};
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,native,argv[1],quota,&binding)) return 2;
    Fixture f={.p=&p,.mode=argv[7],.kind=atoi(argv[8])};
    if(!strcmp(f.mode,"deny")) sqlite3_commit_hook(p.work,deny,NULL);
    sqlite3 *busy=NULL;
    if(!strcmp(f.mode,"busy-source") || !strcmp(f.mode,"busy-work")) {
        int source=!strcmp(f.mode,"busy-source");
        if(sqlite3_open_v2(paths[source?2:0],&busy,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK || exec(busy,"BEGIN IMMEDIATE;")) return 2;
        sqlite3_busy_timeout(source?p.episodic:p.work,0);
    }
    int64_t receipt=!strcmp(f.mode,"missing-receipt")?999:1;
    int rc=r2_ci_prepared_reasoning_ack_current(&p,quota,(R2CIPreparedReasonAckKind)f.kind,receipt,ack,&f);
    if(busy && (exec(busy,"ROLLBACK;") || sqlite3_close(busy)!=SQLITE_OK)) return 2;
    if(!r2_ci_prepared_aux_connections(&p)) return 2;
    printf("%d:%d\n",rc,f.called);
    if(r2_ci_prepared_connections_close(&p) || close(native)) return 2;
    return 0;
}
