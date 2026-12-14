#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_turn_admission.h"
#include "r2_ci_test_rollback.h"
typedef struct {R2CIPreparedConnections *p;sqlite3 *native;int reads,invalid,commits,deny;} Fixture;
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) || sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int deny(void *context) {Fixture *f=context;return ++f->commits==f->deny;}
static int raw(R2CIPreparedSourceWriter *w,void *context)
{
    (void)context;
    return sqlite3_exec(w->db,"INSERT INTO ci_turn_scan(generation,through_id) VALUES(x'71717171717171717171717171717171',5);",NULL,NULL,NULL)==SQLITE_OK?0:-1;
}
int main(int argc,char **argv)
{
    if(argc==3 && !strcmp(argv[1],"seed-scan")) {
        sqlite3 *db=NULL;
        if(sqlite3_open(argv[2],&db)!=SQLITE_OK || r2_ci_init(db) || r2_ci_turn_scan_init(db) || sqlite3_close(db)!=SQLITE_OK) return 2;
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
    R2CIPreparedScanReport r={0};R2CIPreparedGroup group={0};int status=0;
    if(!strcmp(mode,"queue-deny")) {f.deny=1;sqlite3_commit_hook(p.queue,deny,&f);}
    if(!strcmp(mode,"begin-deny") || !strcmp(mode,"source-deny")) {f.deny=1;sqlite3_commit_hook(p.episodic,deny,&f);}
    if(!strcmp(mode,"checkpoint-deny")) {f.deny=3;sqlite3_commit_hook(p.episodic,deny,&f);}
    if(!strcmp(mode,"project-deny")) {f.deny=1;sqlite3_commit_hook(p.knowledge,deny,&f);}
    sqlite3 *fault_db=NULL;unsigned fault_at=1;R2CITestRollbackFault fault={0};
    if(!strcmp(mode,"admit-queue-release") || !strcmp(mode,"scan-queue-release")) fault_db=p.queue;
    else if(!strcmp(mode,"scan-open-release") || !strcmp(mode,"scan-read-release")) {
        fault_db=p.episodic;fault_at=!strcmp(mode,"scan-read-release")?2:1;
    }
    if(fault_db && r2_ci_test_rollback_install(fault_db,&fault,fault_at)) return 2;
    if(!strncmp(mode,"begin",5)) {
        R2EvidenceBounds bounds={0};if(r2_evidence_read_bounds_sqlite(db,R2_EVIDENCE_LIFE_LOG,&bounds)) return 2;
        status=r2_ci_prepared_turn_scan_begin(&p,&bounds,&scan);
    } else if(!strcmp(mode,"recover")) status=r2_ci_prepared_recover_one(p.episodic,p.knowledge,&p.manifest,&group);
    else if(!strcmp(mode,"raw")) status=r2_ci_prepared_write_source(p.episodic,p.knowledge,&p.manifest,raw,NULL,&group);
    else if(!strncmp(mode,"admit",5)) {
        R2EvidenceKey key={.owner=R2_EVIDENCE_LIFE_LOG,.id=id};memset(key.generation.bytes,0x71,16);
        status=r2_ci_prepared_turn_admit(&p,&key,reader,&f,&r.admission);
    } else status=r2_ci_prepared_turn_scan_step(&p,id,reader,NULL,&f,&r);
    if(fault_db && (r2_ci_test_rollback_release(fault_db,&fault) || f.reads || r.admission.job ||
        r.checkpoint_committed || r.observation.next || status!=(!strncmp(mode,"admit",5)?R2_CI_TURN_RETRY:2))) return 2;
    if(f.invalid || !r2_ci_prepared_aux_connections(&p) || !sqlite3_get_autocommit(db) || sqlite3_next_stmt(db,NULL)) return 2;
    printf("%d:%d:%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%d:%d:%" PRId64 "\n",status,f.reads,scan,r.admission.job,r.observation.next,r.observation.gap,r.observation.done,r.checkpoint_committed,r.admission.receipt.revision);
    if(sqlite3_close(db)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
