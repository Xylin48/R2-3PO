#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <inttypes.h>
#include <time.h>
#include "r2_ci_single_file_manifest_experiment.h"

/* Detached timing only. The callers below are the original predecision
 * owners. Each visit performs the original one durable unit, including
 * all readbacks. Never run against a live or production workspace. */
typedef struct {
    char *sql;
    unsigned group;
    uint64_t calls,vm,ns;
} Sample;
static Sample samples[8192];
static size_t used;
static unsigned group;
static int trace_failed;
static uint64_t ticks(void)
{
    struct timespec ts;
    if(clock_gettime(CLOCK_MONOTONIC,&ts)) exit(2);
    return (uint64_t)ts.tv_sec*UINT64_C(1000000000)+(uint64_t)ts.tv_nsec;
}
static int profile(unsigned kind,void *ctx,void *stmt,void *detail)
{
    (void)ctx;
    if(kind!=SQLITE_TRACE_PROFILE || !group) return 0;
    sqlite3_stmt *st=stmt;
    const char *sql=sqlite3_sql(st);
    if(!sql || !detail) {trace_failed=1;return 0;}
    size_t i=0;
    while(i<used && (samples[i].group!=group || strcmp(samples[i].sql,sql))) i++;
    if(i==used) {
        if(used==sizeof(samples)/sizeof(samples[0])) {trace_failed=1;return 0;}
        samples[i].sql=strdup(sql);
        if(!samples[i].sql) {trace_failed=1;return 0;}
        samples[i].group=group;used++;
    }
    samples[i].calls++;
    samples[i].vm+=(uint64_t)sqlite3_stmt_status(st,SQLITE_STMTSTATUS_VM_STEP,1);
    samples[i].ns+=(uint64_t)*(sqlite3_int64 *)detail;
    return 0;
}
static sqlite3 *open_copy(const char *path,int traced)
{
    sqlite3 *db=NULL;
    if(sqlite3_open_v2(path,&db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_FULLMUTEX|SQLITE_OPEN_NOFOLLOW,NULL)!=SQLITE_OK ||
       sqlite3_busy_timeout(db,2000)!=SQLITE_OK ||
       sqlite3_exec(db,"PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;PRAGMA synchronous=FULL;",NULL,NULL,NULL)!=SQLITE_OK ||
       (traced && sqlite3_trace_v2(db,SQLITE_TRACE_PROFILE,profile,NULL)!=SQLITE_OK)) {
        if(db) fprintf(stderr,"%s\n",sqlite3_errmsg(db));
        exit(2);
    }
    return db;
}
static int expectation(const char *path,R2CISingleFileExpected *e)
{
    unsigned char b[232];
    FILE *f=fopen(path,"rb");
    if(!f) return -1;
    int ok=fread(b,1,sizeof(b),f)==sizeof(b) && fgetc(f)==EOF && !ferror(f) && !memcmp(b,"R2SINGL1",8);
    if(fclose(f) || !ok) return -1;
    *e=(R2CISingleFileExpected){0};
    memcpy(e->source_manifest,b+8,32);memcpy(e->catalog,b+40,32);memcpy(e->source_schema,b+72,96);
    memcpy(e->lineage.workspace.bytes,b+168,16);memcpy(e->lineage.queue.bytes,b+184,16);
    memcpy(e->lineage.target.bytes,b+200,16);memcpy(e->lineage.journal.bytes,b+216,16);
    return 0;
}
static int state(sqlite3 *db,int single,int64_t *pos,int64_t *sealed,int64_t *verified)
{
    const char *p=single?"SELECT coalesce(max(position),0) FROM r2w_ci_extended_manifest_v1;":"SELECT coalesce(max(position),0) FROM ci_extended_manifest_v1;";
    const char *s=single?"SELECT coalesce(max(seal IS NOT NULL),0) FROM r2w_ci_extended_manifest_v1;":"SELECT coalesce(max(seal IS NOT NULL),0) FROM ci_extended_manifest_v1;";
    const char *v=single?"SELECT coalesce(max(position),0) FROM r2w_ci_extended_verify_v1;":"SELECT coalesce(max(position),0) FROM ci_extended_verify_v1;";
    return r2_ci_scalar(db,p,pos) || r2_ci_scalar(db,s,sealed) || r2_ci_scalar(db,v,verified);
}
int main(int argc,char **argv)
{
    if(argc!=8 || (strcmp(argv[1],"one") && strcmp(argv[1],"three")) ||
        (strcmp(argv[2],"profile") && strcmp(argv[2],"elapsed"))) return 2;
    int single=!strcmp(argv[1],"one"),traced=!strcmp(argv[2],"profile");
    int64_t thread=strtoll(argv[6],NULL,10),version=strtoll(argv[7],NULL,10);
    if(thread<=0 || version<=0) return 2;
    sqlite3 *work=open_copy(argv[3],traced),*queue=NULL,*index=work;
    R2CISingleFileExpected e={0};
    R2CICoordinator binding={0};
    if(single) {
        if(expectation(argv[4],&e) || r2_ci_single_file_binding_snapshot(work,&e,&binding,NULL)) return 2;
    } else {
        queue=open_copy(argv[4],traced);index=open_copy(argv[5],traced);
        if(r2_ci_coordinator_binding(work,queue,index,&binding)) return 2;
    }
    int ended=0;
    for(int visit=0;visit<300;visit++) {
        int advanced=0;
        group=1;
        uint64_t start=ticks();
        R2CIExtendedAuditResult audit=single?r2_ci_single_file_audit_step(work,&e,thread,version,&advanced):
            r2_ci_extended_audit_durable_step(&binding,work,queue,index,thread,version,&advanced);
        uint64_t elapsed=ticks()-start;group=0;
        printf("step\t%d\taudit\t%d\t%d\t%" PRIu64 "\n",visit,audit,advanced,elapsed);
        if(audit!=R2_CI_EXT_AUDIT_PROGRESS && audit!=R2_CI_EXT_AUDIT_COMPLETE) return 3;
        if(!advanced) {
            if(audit!=R2_CI_EXT_AUDIT_COMPLETE) return 3;
            int64_t pos=0,sealed=0,verified=0;
            if(state(work,single,&pos,&sealed,&verified)) return 3;
            unsigned char manifest[32]={0};
            group=sealed?3:2;
            start=ticks();
            int rc=single?r2_ci_single_file_stage_build(work,&e,thread,version,manifest):
                r2_ci_extended_stage_step(&binding,work,queue,index,thread,version);
            elapsed=ticks()-start;group=0;
            printf("step\t%d\t%s\t%d\t%d\t%" PRIu64 "\n",visit,sealed?"verify":"build",rc,rc==1,elapsed);
            if(rc<0 || state(work,single,&pos,&sealed,&verified)) return 3;
            printf("state\t%d\t%" PRId64 "\t%" PRId64 "\t%" PRId64 "\n",visit,pos,sealed,verified);
            if(!rc) {
                if(!sealed || pos!=80 || verified!=pos) return 3;
                ended=1;break;
            }
        }
    }
    if(!ended || trace_failed || !sqlite3_get_autocommit(work) || sqlite3_next_stmt(work,NULL)) return 4;
    for(size_t i=0;i<used;i++) {
        Sample *s=&samples[i];
        printf("sql\t%u\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t",s->group,s->calls,s->vm,s->ns);
        for(const unsigned char *p=(const unsigned char *)s->sql;*p;p++) printf("%02x",*p);
        puts("");free(s->sql);
    }
    if(!single && (sqlite3_next_stmt(queue,NULL) || sqlite3_next_stmt(index,NULL) ||
       !sqlite3_get_autocommit(queue) || !sqlite3_get_autocommit(index) ||
       sqlite3_close(queue)!=SQLITE_OK || sqlite3_close(index)!=SQLITE_OK)) return 4;
    return sqlite3_close(work)==SQLITE_OK?0:4;
}
