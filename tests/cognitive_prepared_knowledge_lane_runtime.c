#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_knowledge_lane.h"
#include "r2_ci_test_rollback.h"

/* Full-clone fixture entry point, using original semantic functions.
 * The seed must contain an original persisted bounded or cumulative
 * knowledge intent. Never use this executable on a live R2 store. */
typedef struct {
    R2CIPreparedConnections *p;
    sqlite3 *native;
    int reads,invalid,commits,deny_at;
} Fixture;
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) ||
        sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int deny(void *context) {(void)context;return 1;}
static int deny_publication(void *context)
{Fixture *f=context;return ++f->commits==f->deny_at;}
int main(int argc,char **argv)
{
    if(argc!=15) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    size_t quota[5]={0};
    for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[10+i],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding)) return 2;
    sqlite3 *native=NULL;
    if(sqlite3_open_v2(argv[7],&native,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    Fixture f={.p=&p,.native=native};const char *mode=argv[8];
    int64_t id=strtoll(argv[9],NULL,10);
    if(!strcmp(mode,"ack-deny")) sqlite3_commit_hook(p.work,deny,NULL);
    else if(strcmp(mode,"normal") && strcmp(mode,"yield") && strcmp(mode,"publish-deny") &&
        strcmp(mode,"recover-next") && strcmp(mode,"recover-active")) return 2;
    R2CIPreparedKnowledgeSweep *sweep=calloc(1,sizeof(*sweep));
    if(!sweep) return 2;
    R2CIKnowledgeOperation o={0};R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    int found=r2_ci_prepared_knowledge_operation_read(&p,quota,id,&o,&state);
    if(found!=1) return 2;
    size_t total=r2_ci_prepared_knowledge_sweep_count(&o),visits=0;
    if(!total || total>R2_CI_CONCEPT_SOURCE_MAX) return 2;
    R2CIPreparedKnowledgeLaneStatus status;
    R2CIPreparedKnowledgeLaneReport report={0};
    if(!strcmp(mode,"recover-next") || !strcmp(mode,"recover-active")) {
        int active=!strcmp(mode,"recover-active");
        if(state!=R2_CI_KINTENT_PENDING) return 2;
        R2CIPreparedReasonVisitCursor cursor={active?id:id-1,id},saved=cursor;
        if(active) r2_ci_prepared_knowledge_sweep_start(sweep,&o);
        R2CITestRollbackFault fault={0};
        if(r2_ci_test_rollback_install(p.work,&fault,active?1:2)) return 2;
        status=r2_ci_prepared_knowledge_lane_next(&p,quota,&cursor,sweep,reader,&f,NULL,NULL,&report);
        if(r2_ci_test_rollback_release(p.work,&fault) || status!=R2_CI_PREPARED_KLANE_RECOVERY_REQUIRED ||
            cursor.after!=saved.after || cursor.through!=saved.through || report.receipt!=id || f.reads ||
            sweep->receipt!=(active?id:0) || sweep->next) return 2;
        if(active && !r2_ci_prepared_knowledge_sweep_same(sweep,&o)) return 2;
        if(!active) {
            int64_t selected=0;
            if(r2_ci_prepared_reason_visit(&p,quota,R2_CI_REASON_VISIT_KNOWLEDGE,&cursor,NULL,NULL,&selected)!=
                R2_CI_PREPARED_REASON_VISIT_SELECTED || selected!=id) return 2;
        }
        visits=1;
    } else do {
        int before=f.reads;
        if(!strcmp(mode,"publish-deny") && visits+1==total) {
            /* The last native observation projects first, then the
             * distinct knowledge publication is the second commit. */
            f.commits=0;f.deny_at=2;
            sqlite3_commit_hook(p.knowledge,deny_publication,&f);
        }
        status=r2_ci_prepared_knowledge_lane_process(&p,quota,id,sweep,reader,&f,
            !strcmp(mode,"yield")?deny:NULL,NULL,&report);
        sqlite3_commit_hook(p.knowledge,NULL,NULL);
        visits++;
        if(f.reads-before>2 || (status==R2_CI_PREPARED_KLANE_SWEEP_ADVANCED &&
            (sweep->receipt!=id || sweep->next!=visits)) || visits>total) return 2;
    } while(status==R2_CI_PREPARED_KLANE_SWEEP_ADVANCED);
    sqlite3_commit_hook(p.work,NULL,NULL);
    if(status!=R2_CI_PREPARED_KLANE_PROGRESS && (report.result.id || report.result.basis)) return 2;
    if(status==R2_CI_PREPARED_KLANE_PROGRESS &&
        ((report.state==R2_CI_KINTENT_APPLIED && report.result.id<=0) ||
         (report.state==R2_CI_KINTENT_OBSOLETE && (report.result.id || report.result.basis)))) return 2;
    printf("%d:%" PRId64 ":%d:%" PRId64 ":%" PRId64 ":%zu:%d:%d\n",
        status,report.receipt,report.state,report.result.id,report.result.basis,visits,f.reads,f.commits);
    free(sweep);
    if(f.invalid || !r2_ci_prepared_aux_connections(&p) || !sqlite3_get_autocommit(native) ||
        sqlite3_next_stmt(native,NULL)) return 2;
    if(sqlite3_close(native)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
