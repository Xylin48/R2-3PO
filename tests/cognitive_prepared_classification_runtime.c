#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_classification.h"
#include "r2_ci_test_rollback.h"

/* Full prepared clone fixture: no substitute reasoning implementations.
 * The Python driver supplies only stopped, disposable copies. */
typedef struct {R2CIPreparedConnections *p;sqlite3 *native;int reads,invalid,commits,deny_at;} Fixture;
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) || sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int deny(void *context) {(void)context;return 1;}
static int deny_publication(void *context) {Fixture *f=context;return ++f->commits==f->deny_at;}
typedef struct {const R2CIPreparedManifest *m;int64_t candidate;R2CIConceptReview review;} Review;
static int review_tx(sqlite3 *knowledge,void *context)
{
    Review *r=context;R2CIIndexTokens tokens=r2_ci_prepared_reason_tokens(r->m);
    return r2_ci_concept_review_owned_tx(knowledge,r->candidate,&r->review,r2_ci_prepared_knowledge_bound_tx,r->m,&tokens)==1?0:-1;
}
int main(int argc,char **argv)
{
    if(argc!=15) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[5]={0};
    for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[10+i],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding)) return 2;
    sqlite3 *native=NULL;
    if(sqlite3_open_v2(argv[7],&native,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    Fixture f={.p=&p,.native=native};int64_t id=strtoll(argv[9],NULL,10);const char *mode=argv[8];
    if(!strcmp(mode,"review")) {
        Review r={.m=&p.manifest,.candidate=id};
        if(r2_ci_prepared_read_current(p.episodic,p.knowledge,&p.manifest,review_tx,&r)) return 2;
        for(size_t i=0;i<sizeof(r.review.digest);i++) printf("%02x",r.review.digest[i]);
        puts("");
    } else {
        if(!strcmp(mode,"ack-deny")) sqlite3_commit_hook(p.work,deny,NULL);
        if(!strcmp(mode,"publish-deny")) {
            R2CIReasoningReceipt r={0};
            if(r2_ci_prepared_classification_read(&p,quota,id,&r)!=1 || r.state!=R2_CI_REASON_PENDING) return 2;
            f.deny_at=(int)r.decision.considered_count+1;
            sqlite3_commit_hook(p.knowledge,deny_publication,&f);
        }
        R2CIPreparedClassificationReport report={0};
        R2CIPreparedClassificationStatus status;
        if(!strcmp(mode,"recover-next")) {
            if(id<=0) return 2;
            R2CIPreparedReasonVisitCursor cursor={id-1,id},saved=cursor;
            R2CITestRollbackFault fault={0};
            if(r2_ci_test_rollback_install(p.work,&fault,2)) return 2;
            status=r2_ci_prepared_classification_next(&p,quota,&cursor,reader,&f,NULL,NULL,&report);
            if(r2_ci_test_rollback_release(p.work,&fault) || status!=R2_CI_PREPARED_CLASS_RECOVERY_REQUIRED ||
                cursor.after!=saved.after || cursor.through!=saved.through || report.receipt!=id || f.reads) return 2;
            int64_t selected=0;
            if(r2_ci_prepared_reason_visit(&p,quota,R2_CI_REASON_VISIT_CLASSIFICATION,&cursor,NULL,NULL,&selected)!=
                R2_CI_PREPARED_REASON_VISIT_SELECTED || selected!=id) return 2;
        } else status=r2_ci_prepared_classification_process(&p,quota,id,reader,&f,NULL,NULL,&report);
        printf("%d:%" PRId64 ":%d:%d\n",status,report.receipt,report.state,f.reads);
    }
    if(f.invalid || !r2_ci_prepared_aux_connections(&p) || !sqlite3_get_autocommit(native) || sqlite3_next_stmt(native,NULL)) return 2;
    if(sqlite3_close(native)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
