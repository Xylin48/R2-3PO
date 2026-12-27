#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_extended_transfer.h"

/* One process invocation per transfer boundary; exercise real original
 * sealed decisions, never simulated stage or verification callbacks. */
static int deny(void *context) {(void)context;return 1;}
/* Exact sealed workspace verification must reject raw INTEGER aliases.
 * The malformed value exists only inside a rolled-back fixture write;
 * CHECK clauses are deliberately ignored only on this disposable clone. */
static int verify_values(R2CIPreparedConnections *p,const size_t quota[5],int64_t id)
{
    R2CIExtendedPending pending={0};R2CIExtendedStage stage={0};R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    if(r2_ci_prepared_extended_read(p,quota,id,&pending,&stage,&state)!=1 || state!=R2_CI_KINTENT_PENDING) return -1;
    sqlite3 *work=p->work;
    if(sqlite3_exec(work,"PRAGMA ignore_check_constraints=ON;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    const sqlite3_int64 bad[]={INT64_C(4294967297),-INT64_C(4294967295)};
    int ok=1;
    for(size_t i=0;ok && i<sizeof(bad)/sizeof(*bad);i++) {
        if(sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) {ok=0;break;}
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(work,"UPDATE main.ci_extended_verify_v1 SET verified=?1 WHERE manifest=?2;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,bad[i]);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,pending.offer.manifest,32,SQLITE_STATIC);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1;
        R2CIExtendedManifestCursor cursor={0};int64_t pos=0;int verified=0;
        if(ok) ok=r2_ci_stage_verified_cursor_named(work,R2_CI_STAGE_NAMES_LEGACY,&stage,&pos,&cursor,&verified)==-1 && !verified;
        if(r2_ci_prepared_rollback_owned(work)) ok=0;
    }
    if(sqlite3_exec(work,"PRAGMA ignore_check_constraints=OFF;",NULL,NULL,NULL)!=SQLITE_OK) ok=0;
    R2CIExtendedPending again={0};R2CIExtendedStage saved={0};
    if(ok) ok=r2_ci_prepared_extended_read(p,quota,id,&again,&saved,&state)==1 &&
        r2_ci_prepared_extended_same(&pending,&again) && saved.position==stage.position &&
        !memcmp(saved.seal,stage.seal,32) && r2_ci_prepared_aux_connections(p);
    return ok?0:-1;
}
static int count_writer(unsigned type,void *arg,void *stmt,void *text)
{
    (void)type;(void)text;
    const char *sql=sqlite3_sql(stmt);
    if(sql && !strncmp(sql,"BEGIN IMMEDIATE",15)) (*(unsigned*)arg)++;
    return 0;
}
int main(int argc,char **argv)
{
    if(argc!=14) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    size_t quota[5]={0};
    for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[9+i],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding)) return 2;
    const char *mode=argv[7];int64_t id=strtoll(argv[8],NULL,10);
    R2CIPreparedExtendedStageStatus status;
    if(!strcmp(mode,"verify-values")) {
        if(verify_values(&p,quota,id)) return 2;
        puts("0");
        if(!r2_ci_prepared_aux_connections(&p) || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
        return 0;
    }
    if(!strcmp(mode,"deny")) sqlite3_commit_hook(p.knowledge,deny,NULL);
    else if(!strcmp(mode,"ack-deny")) sqlite3_commit_hook(p.work,deny,NULL);
    else if(strcmp(mode,"normal") && strcmp(mode,"yield")) return 2;
    unsigned writes[3]={0};
    if(sqlite3_trace_v2(p.episodic,SQLITE_TRACE_STMT,count_writer,&writes[0]) ||
        sqlite3_trace_v2(p.knowledge,SQLITE_TRACE_STMT,count_writer,&writes[1]) ||
        sqlite3_trace_v2(p.work,SQLITE_TRACE_STMT,count_writer,&writes[2])) return 2;
    status=r2_ci_prepared_extended_stage_step(&p,quota,id,!strcmp(mode,"yield")?deny:NULL,NULL);
    FILE *metrics=fopen(getenv("R2_STAGE_TX_COUNTS"),"a");
    if(!metrics) return 2;
    fprintf(metrics,"%d %u %u %u\n",(int)status,writes[0],writes[1],writes[2]);
    if(fclose(metrics)) return 2;

    sqlite3_commit_hook(p.knowledge,NULL,NULL);
    sqlite3_commit_hook(p.work,NULL,NULL);
    printf("%d\n",status);
    if(!r2_ci_prepared_aux_connections(&p) || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
