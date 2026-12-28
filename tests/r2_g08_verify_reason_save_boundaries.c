#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_reasoning_input.h"
static int never_write(R2CIPreparedConnections *p,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    (void)p;(void)cut;
    *(int *)context=1;
    return -1;
}
static int guard_fixture(void)
{
    sqlite3 *db=NULL;
    if(sqlite3_open(":memory:",&db)!=SQLITE_OK) return 2;
    const char *sql[]={"CREATE TABLE ci_ref(id);","CREATE TABLE R2_CI_SPLIT_ROLE_V1(id);","DROP TABLE R2_CI_SPLIT_ROLE_V1;",
        "CREATE VIEW R2_CI_PROJECTION_test AS SELECT 1;","DROP VIEW R2_CI_PROJECTION_test;",
        "CREATE TABLE r2_ci_layout_source_v1(id);","DROP TABLE r2_ci_layout_source_v1;"};
    const int expected[]={1,0,1,0,1,0,1};
    for(size_t i=0;i<sizeof(expected)/sizeof(expected[0]);i++) {
        if(sqlite3_exec(db,sql[i],NULL,NULL,NULL)!=SQLITE_OK || r2_ci_legacy_layout_allowed(db)!=expected[i]) return 2;
    }
    if(sqlite3_close(db)!=SQLITE_OK || r2_ci_legacy_layout_allowed(NULL)) return 2;
    puts("legacy layout guard: PASS");return 0;
}
int main(int argc,char **argv)
{
    if(argc==2 && !strcmp(argv[1],"guard")) return guard_fixture();
    if(argc!=8) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    int native=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(native<0 || flock(native,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    const char *mode=argv[7];size_t quota[]={2,2,2,2,2};
    unsigned char witness[4][16];memcpy(witness,m.token,sizeof(witness));
    if(!strcmp(mode,"witness")) witness[0][0]^=1;
    if(!strcmp(mode,"quota")) quota[0]=1;
    if(!strcmp(mode,"zero")) memset(quota,0,sizeof(quota));
    R2CIPreparedConnections p={0};int rc=r2_ci_prepared_connections_open(&p,paths,native,&m,witness,quota);
    int result=-1;
    if(!rc) {
        if(!p.opened || !p.work || !p.queue || !p.episodic || !p.knowledge ||
            !sqlite3_get_autocommit(p.work) || !sqlite3_get_autocommit(p.queue) ||
            !sqlite3_get_autocommit(p.episodic) || !sqlite3_get_autocommit(p.knowledge) ||
            r2_ci_prepared_connections_open(&p,paths,native,&m,witness,quota)!=-1) return 2;
        result=p.state;
        if(!strcmp(mode,"save-blocked")) {
            sqlite3 *blocker=NULL;
            int invoked=0;
            if(result!=R2_CI_PREPARED_OPEN_CURRENT ||
                sqlite3_open_v2(paths[2],&blocker,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
                sqlite3_exec(blocker,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK ||
                sqlite3_busy_timeout(p.episodic,0)!=SQLITE_OK) return 2;
            if(r2_ci_prepared_reasoning_work_scoped(&p,quota,never_write,&invoked,
                r2_ci_prepared_reasoning_gap_authorize,NULL)!=R2_CI_PREPARED_REASON_WORK_FAILED ||
                invoked || !r2_ci_prepared_aux_connections(&p)) return 2;
            if(sqlite3_exec(blocker,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK ||
                sqlite3_close(blocker)!=SQLITE_OK ||
                r2_ci_prepared_connections_state(&p)!=R2_CI_PREPARED_OPEN_CURRENT) return 2;
        }
        if(!strcmp(mode,"build-wait")) {
            if(result!=R2_CI_PREPARED_OPEN_PENDING && result!=R2_CI_PREPARED_OPEN_REPLAY) return 2;
            int invoked=0;
            if(r2_ci_prepared_reasoning_work_scoped(&p,quota,never_write,&invoked,
                r2_ci_prepared_reasoning_gap_authorize,NULL)!=R2_CI_PREPARED_REASON_WORK_WAIT ||
                invoked || !r2_ci_prepared_aux_connections(&p)) return 2;
            R2CIConceptSelection selection={0};
            R2CIReasoningInput plan_input={0};
            R2CIPreparedReasoningPlan plan={.p=&p,.quota=quota,.s=&selection,.input=&plan_input};
            if(r2_ci_prepared_reasoning_plan(&plan)!=R2_CI_PREPARED_REASON_INPUT_PENDING ||
                plan_input.count || plan_input.json || !r2_ci_prepared_aux_connections(&p)) return 2;
            if(r2_ci_prepared_selection_begin(&p,quota,1,1,NULL,NULL,&selection)!=R2_CI_PREPARED_CONCEPT_PENDING ||
                selection.thread || !r2_ci_prepared_aux_connections(&p)) return 2;
            R2CIConceptContinuation continuation={0};
            if(r2_ci_prepared_reasoning_preflight(&p,quota,1,1,&continuation)!=R2_CI_PREPARED_REASON_INPUT_PENDING ||
                continuation.thread.id ||
                !r2_ci_prepared_aux_connections(&p) || (int)r2_ci_prepared_connections_state(&p)!=result) return 2;
        }
    } else if(p.opened || p.work || p.queue || p.episodic || p.knowledge || p.locks.count) return 2;
    if(!rc) {
        sqlite3_stmt *st=NULL;
        if(sqlite3_prepare_v2(p.knowledge,"SELECT 1;",-1,&st,NULL)!=SQLITE_OK ||
            r2_ci_prepared_connections_close(&p)!=-1 || !p.opened || !p.knowledge || sqlite3_finalize(st)!=SQLITE_OK) return 2;
        if(sqlite3_exec(p.episodic,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK ||
            r2_ci_prepared_connections_close(&p)!=-1 || !p.opened ||
            sqlite3_exec(p.episodic,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
    }
    if(r2_ci_prepared_connections_close(&p)) return 2;
    int probe=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(probe<0 || flock(probe,LOCK_EX|LOCK_NB)==0 || errno!=EWOULDBLOCK || close(probe) || close(native)) return 2;
    printf("%d\n",result);return 0;
}
