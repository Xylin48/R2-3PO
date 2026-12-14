#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_source_lane.h"
#include "r2_ci_test_rollback.h"
typedef struct {R2CIPreparedConnections *p;sqlite3 *native;int reads,invalid,commits,deny;} Fixture;
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) || sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int read_bounds(void *context,R2EvidenceBounds *out)
{
    Fixture *f=context;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) ||
        sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_bounds_sqlite(f->native,R2_EVIDENCE_LIFE_LOG,out);
}
static int deny(void *context) {Fixture *f=context;return ++f->commits==f->deny;}
static int raw(R2CIPreparedSourceWriter *w,void *context)
{
    (void)context;
    return sqlite3_exec(w->db,"INSERT INTO ci_turn_scan(generation,through_id) VALUES(x'71717171717171717171717171717171',5);",NULL,NULL,NULL)==SQLITE_OK?0:-1;
}
int main(int argc,char **argv)
{
    if(argc==3 && !strcmp(argv[1],"seed-feed")) {
        sqlite3 *db=NULL;
        if(sqlite3_open(argv[2],&db)!=SQLITE_OK || r2_ci_init(db) || r2_ci_turn_scan_init(db) || r2_ci_turn_feed_init(db) || sqlite3_close(db)!=SQLITE_OK) return 2;
        return 0;
    }
    if(argc!=10) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={2,2,2,2,2};
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding)) return 2;
    sqlite3 *db=NULL;if(sqlite3_open_v2(argv[7],&db,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    Fixture f={.p=&p,.native=db};const char *mode=argv[8];int64_t id=strtoll(argv[9],NULL,10),scan=0;
    R2CICoordinator owner={0};R2EvidenceGeneration *tokens[]={&owner.workspace,&owner.queue,&owner.target,&owner.journal};
    for(size_t i=0;i<4;i++) memcpy(tokens[i]->bytes,p.manifest.token[i],16);
    memset(owner.claim_owner.bytes,'k',16);
    R2EvidenceBounds bounds={0};if(r2_evidence_read_bounds_sqlite(db,R2_EVIDENCE_LIFE_LOG,&bounds)) return 2;
    R2CIPreparedScanReport r={0};R2CITurnGapCursor cursor={.scan=1,.native=id};R2CIFeedResult feed=R2_CI_FEED_IDLE;
    R2CITurnBridge admitted={0};int status=0;
    if(!strcmp(mode,"feed-deny") || !strcmp(mode,"visit-deny")) {f.deny=1;sqlite3_commit_hook(p.episodic,deny,&f);}
    if(!strcmp(mode,"repair-deny")) {f.deny=3;sqlite3_commit_hook(p.episodic,deny,&f);}
    if(!strcmp(mode,"repair-queue-deny")) {f.deny=1;sqlite3_commit_hook(p.queue,deny,&f);}
    sqlite3 *fault_db=NULL;unsigned fault_at=1;R2CITestRollbackFault fault={0};int recovery=0;
    int lane_feed=!strcmp(mode,"lane-feed-release"),lane_gap=!strcmp(mode,"lane-gap-release");
    if(lane_feed || lane_gap || !strcmp(mode,"feed-release") || !strcmp(mode,"visit-release") ||
        !strcmp(mode,"repair-queue-release")) fault_db=p.queue;
    else if(!strcmp(mode,"repair-read-release")) {fault_db=p.episodic;fault_at=2;}
    if(fault_db && r2_ci_test_rollback_install(fault_db,&fault,fault_at)) return 2;
    if(lane_feed || lane_gap) {
        R2CIPreparedSourceState state={0};R2CIPreparedSourceReport report={0};
        status=lane_feed?r2_ci_prepared_source_feed(&p,&owner,&state,read_bounds,&f,NULL,NULL,&report):
            r2_ci_prepared_source_gap(&p,&owner,&state,read_bounds,reader,&f,NULL,NULL,&report);
        feed=report.feed;cursor=report.gap;
        if(status!=R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED || state.attached || state.recent.id ||
            state.recent_manual || report.scan.id || report.admission.job || report.gap_repaired ||
            cursor.scan || cursor.native) return 2;
    } else if(!strcmp(mode,"feed-release")) status=r2_ci_prepared_feed_select_checked(&p,&owner,&bounds,&scan,&recovery);
    else if(!strncmp(mode,"feed",4)) status=r2_ci_prepared_feed_select(&p,&owner,&bounds,&scan);
    else if(!strncmp(mode,"visit",5)) status=r2_ci_prepared_gap_visit(&p,&owner,&bounds,&feed,&cursor);
    else if(!strncmp(mode,"repair",6)) status=r2_ci_prepared_gap_repair(&p,&owner,&cursor,&bounds,reader,&f,&admitted);
    else if(!strcmp(mode,"explicit")) status=r2_ci_prepared_turn_scan_begin(&p,&bounds,&scan);
    else if(!strcmp(mode,"raw")) {R2CIPreparedGroup group={0};status=r2_ci_prepared_write_source(p.episodic,p.knowledge,&p.manifest,raw,NULL,&group);}
    else status=r2_ci_prepared_turn_scan_step(&p,id,reader,NULL,&f,&r);
    if(fault_db && (r2_ci_test_rollback_release(fault_db,&fault) || f.reads || scan || admitted.job ||
        (lane_feed || lane_gap?status!=R2_CI_PREPARED_SOURCE_LANE_RECOVERY_REQUIRED:
         !strcmp(mode,"feed-release")?(status!=R2_CI_FEED_ERROR || !recovery):
         !strcmp(mode,"visit-release")?(status!=-2 || cursor.scan || cursor.native):status!=2))) return 2;
    if(f.invalid || !r2_ci_prepared_aux_connections(&p) || !sqlite3_get_autocommit(db) || sqlite3_next_stmt(db,NULL)) return 2;
    printf("%d:%d:%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%d:%" PRId64 ":%" PRId64 ":%" PRId64 "\n",status,f.reads,scan,cursor.scan,cursor.native,cursor.through_scan,cursor.through_native,feed,admitted.job,r.admission.job,r.observation.next);
    if(sqlite3_close(db)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
