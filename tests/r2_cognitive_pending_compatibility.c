#define _POSIX_C_SOURCE 200809L
/* Compile this same driver against each immutable revision's native
 * headers. The source owner is a persistent synthetic fixture, not R2's
 * live database. No test-created decision or result is inserted here. */
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int64_t scalar(sqlite3 *db,const char *q)
{
    int64_t n=-1;
    assert(!r2_ci_scalar(db,q,&n));
    return n;
}
static void sql(sqlite3 *db,const char *q)
{
    assert(sqlite3_exec(db,q,NULL,NULL,NULL)==SQLITE_OK);
}
typedef struct {
    sqlite3 *native;
    int forbid,calls;
} Reader;
static int read_native(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    Reader *r=context;
    r->calls++;
    if(r->forbid) return -1;
    return r2_evidence_read_scoped_sqlite(r->native,owner,after,through,limit,out);
}
static void check_result(R2CISchedulerRuntime *s)
{
    int64_t receipt=scalar(s->work,"SELECT receipt FROM ci_extended_decision_v1;");
    int64_t candidate=scalar(s->index,"SELECT candidate FROM ci_extended_result_v1;");
    R2CIExtendedResultReceipt r={0};
    R2CIExtendedStage stage={0};
    R2CIExtendedManifestCursor cursor={0};
    int64_t id=0;
    sql(s->index,"BEGIN;");
    assert(r2_ci_extended_result_read_tx(s->index,&s->recurrent.maintenance.workspace,
        receipt,candidate,&r,&stage,&cursor,&id)==1 && id>0 && r.receipt==receipt);
    sql(s->index,"COMMIT;");
}
int main(int argc,char **argv)
{
    int installed=argc==9 && !strcmp(argv[2],"measure-installed");
    if((argc!=3 && !installed) || argv[1][0]!='/') return 2;
    int measure=installed || !strcmp(argv[2],"measure");
    const char *mode=measure?"finish":argv[2];
    if(strcmp(mode,"step") && strcmp(mode,"finish") && strcmp(mode,"ack") && strcmp(mode,"read") && strcmp(mode,"open")) return 2;
    char work[4096],queue[4096],index[4096],native[4096];
    const char *names[]={"work","queue","index","native.db"};
    char *paths[]={work,queue,index,native};
    for(size_t i=0;i<sizeof(names)/sizeof(names[0]);i++) {
        int n=snprintf(paths[i],sizeof(work),"%s/%s",argv[1],names[i]);
        assert(n>0 && (size_t)n<sizeof(work));
    }
    Reader reader={.forbid=!strcmp(mode,"ack") || !strcmp(mode,"read") || !strcmp(mode,"open")};
    /* Both revisions use the same read-only evidence contract. No native
     * source modification is part of copying, verifying or acknowledging. */
    const char *native_path=installed?argv[3]:native;
    assert(native_path[0]=='/' && sqlite3_open_v2(native_path,&reader.native,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW,NULL)==SQLITE_OK);
    size_t quotas[5]={2,2,2,2,2};
    if(installed) for(size_t i=0;i<5;i++) {
        char *end=NULL;unsigned long n=strtoul(argv[4+i],&end,10);
        assert(end && *argv[4+i] && !*end && n && n<=SIZE_MAX);
        quotas[i]=(size_t)n;
    }
    R2CISchedulerRuntime s={0};
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK &&
        !r2_ci_scheduler_enable_reasoning(&s));
    if(measure) {
        sqlite3 *roles[]={s.work,s.queue,s.index};
        for(size_t i=0;i<sizeof(roles)/sizeof(roles[0]);i++) {
            sql(roles[i],"PRAGMA synchronous=FULL;");
            assert(scalar(roles[i],"PRAGMA synchronous;")==2);
        }
    }
    assert(scalar(s.work,"SELECT count(*) FROM ci_extended_decision_v1;")==1);
    if(!strcmp(mode,"open")) {
        /* Initialization is a separate upgrade boundary. Do not advance
         * the accepted operation or consult the native source here. */
        assert(scalar(s.work,"SELECT state FROM ci_extended_decision_v1;")==1);
    } else if(!strcmp(mode,"read")) {
        check_result(&s);
    } else {
        R2CIExtendedPending pending={0};
        R2CIExtendedStage staged={0};
        const R2CICoordinator *binding=&s.recurrent.maintenance;
        sql(s.work,"BEGIN;");
        assert(r2_ci_extended_pending_read_tx(s.work,binding,0,&pending,&staged)==1);
        sql(s.work,"COMMIT;");
        R2CIExtendedFreshness fresh={0};
        R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
        int64_t units=!strcmp(mode,"finish")?staged.position*4+16:1;
        for(int64_t unit=0;unit<units && state==R2_CI_KINTENT_PENDING;unit++) {
            int64_t after=0,receipt=0;
            int n=r2_ci_extended_transfer_step(binding,s.work,s.queue,s.index,&after,&receipt,
                &fresh,read_native,&reader,&state);
            assert(n>=0 && (n!=1 || receipt==pending.receipt) && state!=R2_CI_KINTENT_OBSOLETE);
        }
        if(strcmp(mode,"step")) {
            assert(state==R2_CI_KINTENT_APPLIED &&
                scalar(s.work,"SELECT state FROM ci_extended_decision_v1;")==2 &&
                scalar(s.index,"SELECT count(*) FROM ci_extended_result_v1;")==1);
            check_result(&s);
        }
    }
    if(reader.forbid) assert(!reader.calls);
    printf("PASS native component %s: state=%lld reader_calls=%d\n",mode,
        (long long)scalar(s.work,"SELECT state FROM ci_extended_decision_v1;"),reader.calls);
    r2_ci_scheduler_close(&s);
    assert(sqlite3_close(reader.native)==SQLITE_OK);
    return 0;
}
