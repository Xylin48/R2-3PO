#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_read.h"
#include "r2_ci_test_rollback.h"

typedef struct {
    int calls,reservations,retry,deny;
} ScopedProbe;

static int count_reservation(unsigned type,void *context,void *stmt,void *unused)
{
    (void)unused;
    ScopedProbe *probe=context;
    if(type==SQLITE_TRACE_STMT && !strcmp(sqlite3_sql(stmt),"BEGIN IMMEDIATE;")) probe->reservations++;
    return 0;
}

static int probe_read(sqlite3 *db,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    ScopedProbe *probe=context;
    probe->calls++;
    if(!r2_ci_prepared_knowledge_read_bound(db,cut)) return -1;
    if(probe->deny && sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_AUTH) return -1;
    return probe->retry;
}

static int check_scoped(R2CIPreparedConnections *p)
{
    sqlite3 *source=p->episodic,*target=p->knowledge;
    ScopedProbe probe={0};
    if(sqlite3_trace_v2(source,SQLITE_TRACE_STMT,count_reservation,&probe)!=SQLITE_OK) return -1;
    int current=p->state==R2_CI_PREPARED_OPEN_CURRENT;
    int expected=current?0:R2_CI_PREPARED_READ_PENDING;
    for(int warm=0;warm<=1;warm++) {
        if(!warm) r2_ci_prepared_cut_proof_clear(&p->cut_proof);
        probe=(ScopedProbe){0};
        if(r2_ci_prepared_connections_state(p)!=p->state) return -1;
        if(current && r2_ci_prepared_read_current_scoped(source,target,&p->manifest,&p->cut_proof,probe_read,&probe)) return -1;
        if(probe.reservations!=(current?2:1) || probe.calls!=current) return -1;
        if(!warm) r2_ci_prepared_cut_proof_clear(&p->cut_proof);
        probe=(ScopedProbe){0};
        if(r2_ci_prepared_read_open_scoped(source,target,&p->manifest,&p->cut_proof,probe_read,&probe)!=expected ||
            probe.reservations!=1 || probe.calls!=current ||
            !sqlite3_get_autocommit(source) || !sqlite3_get_autocommit(target)) return -1;
    }
    if(current) {
        probe=(ScopedProbe){.retry=1};
        if(r2_ci_prepared_read_open_scoped(source,target,&p->manifest,&p->cut_proof,probe_read,&probe)!=1 ||
            probe.calls!=1) return -1;
        probe=(ScopedProbe){.deny=1};
        if(r2_ci_prepared_read_open_scoped(source,target,&p->manifest,&p->cut_proof,probe_read,&probe)!=-1 ||
            probe.calls!=1 || p->cut_proof.valid || !sqlite3_get_autocommit(target)) return -1;
    } else {
        R2CITestRollbackFault fault={0};
        probe=(ScopedProbe){0};
        if(r2_ci_test_rollback_install(target,&fault,1)) return -1;
        int rc=r2_ci_prepared_read_open_scoped(source,target,&p->manifest,&p->cut_proof,probe_read,&probe);
        if(r2_ci_test_rollback_release(target,&fault) || rc!=-2 || probe.calls ||
            p->cut_proof.valid || !sqlite3_get_autocommit(source)) return -1;
    }
    R2CIPreparedManifest wrong=p->manifest;
    wrong.token[R2_CI_PREPARED_JOURNAL_TOKEN][0]^=1;
    probe=(ScopedProbe){0};
    if(r2_ci_prepared_read_open_scoped(source,target,&wrong,&p->cut_proof,probe_read,&probe)!=-1 ||
        probe.calls || p->cut_proof.valid) return -1;
    if(r2_ci_prepared_connections_state(p)!=p->state) return -1;
    int cached=p->cut_proof.valid;
    sqlite3 *other=NULL;
    if(sqlite3_open(sqlite3_db_filename(source,"main"),&other)!=SQLITE_OK ||
        sqlite3_exec(other,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_busy_timeout(source,0)!=SQLITE_OK) return -1;
    probe=(ScopedProbe){0};
    int busy=r2_ci_prepared_read_open_scoped(source,target,&p->manifest,&p->cut_proof,probe_read,&probe);
    if(sqlite3_close(other)!=SQLITE_OK || sqlite3_busy_timeout(source,2000)!=SQLITE_OK ||
        busy!=-1 || probe.calls || p->cut_proof.valid!=cached ||
        !sqlite3_get_autocommit(source) || !sqlite3_get_autocommit(target)) return -1;
    return sqlite3_trace_v2(source,0,NULL,NULL)==SQLITE_OK?0:-1;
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
        if(check_scoped(&p)) return 2;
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
