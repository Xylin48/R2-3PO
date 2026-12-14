#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_extended_lane.h"

/* Actual stopped 53-root original decision, prepared independent roles.
 * No simulation of reasoning, stage validation, evidence or result APIs. */
typedef struct {
    R2CIPreparedConnections *p;
    sqlite3 *native;
    int reads,invalid,unavailable;
} Fixture;
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) ||
        sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    if(f->unavailable) return -1;
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int deny(void *context) {(void)context;return 1;}
/* Recompute the original delivery chain from every actual persisted
 * source frame and canonical observation before reporting applied. */
static int verify_delivery(sqlite3 *index,const R2CIExtendedPending *pending,const R2CIExtendedStage *stage)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,"SELECT position,observation,revision,digest FROM ci_extended_delivery_source_v1 "
        "WHERE manifest=?1 ORDER BY position;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,pending->offer.manifest,32,SQLITE_STATIC);
    unsigned char chain[32];memcpy(chain,pending->operation,32);
    int64_t count=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t pos=sqlite3_column_int64(st,0),observed=sqlite3_column_int64(st,1);
        R2CIExtendedFrame frame={0};unsigned char digest[32],next[32];
        if(r2_ci_stage_read(index,pending->offer.manifest,pos,&frame)!=1 ||
            frame.kind!=R2_CI_MANIFEST_SOURCE || observed<=frame.data.source.observed.observation ||
            sqlite3_column_int64(st,2)!=frame.data.source.observed.revision ||
            r2_ci_extended_blob(st,3,digest,32) || memcmp(digest,frame.data.source.observed.digest,32) ||
            r2_ci_extended_delivery_hash("R2-CI-delivery-source-v1",chain,frame.digest,pos,observed,digest,next)) {
            rc=SQLITE_ERROR;break;
        }
        memcpy(chain,next,32);count++;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || count!=stage->header.sources) return -1;
    st=NULL;rc=sqlite3_prepare_v2(index,"SELECT chain FROM ci_extended_delivery_proof_v1 WHERE manifest=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,pending->offer.manifest,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    unsigned char saved[32];
    int ok=rc==SQLITE_ROW && !r2_ci_extended_blob(st,0,saved,32) && !memcmp(saved,chain,32) &&
        sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}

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
    const char *mode=argv[8];int64_t id=strtoll(argv[9],NULL,10);
    Fixture f={.p=&p,.native=native,.unavailable=!strcmp(mode,"unavailable")};
    if(strcmp(mode,"normal") && strcmp(mode,"yield") && strcmp(mode,"prefix") && strcmp(mode,"ack-deny") &&
        strcmp(mode,"publish-deny") && strcmp(mode,"unavailable") && strcmp(mode,"visit")) return 2;
    R2CIExtendedPending pending={0};R2CIExtendedStage stage={0};R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    if(r2_ci_prepared_extended_read(&p,quota,id,&pending,&stage,&state)!=1) return 2;
    R2CIExtendedFreshness fresh={0};
    R2CIPreparedExtendedFreshStatus status=R2_CI_PREPARED_EXT_FRESH_ERROR;
    int64_t visits=0,position=0;
    if(!strcmp(mode,"visit")) {
        R2CIPreparedExtendedFlight flight={0};
        int64_t selected=0;
        R2CIPreparedExtendedLaneStatus lane=r2_ci_prepared_extended_lane_next(&p,quota,&flight,reader,&f,NULL,NULL,&selected);
        if(lane!=R2_CI_PREPARED_EXT_LANE_STAGE || selected!=id || flight.active!=id || f.reads) return 2;
        f.unavailable=1;
        lane=r2_ci_prepared_extended_lane_next(&p,quota,&flight,reader,&f,NULL,NULL,&selected);
        if(lane!=R2_CI_PREPARED_EXT_LANE_WAIT || selected!=id || flight.active || flight.fresh.receipt ||
            f.reads!=1 || flight.visit.after!=id) return 2;
        status=R2_CI_PREPARED_EXT_FRESH_WAIT;visits=2;
    } else {
        if(!strcmp(mode,"ack-deny")) sqlite3_commit_hook(p.work,deny,NULL);
        do {
            int before=f.reads;int64_t prior=fresh.position;
            if(!strcmp(mode,"publish-deny") && prior==stage.position)
                sqlite3_commit_hook(p.knowledge,deny,NULL);
            status=r2_ci_prepared_extended_fresh_step(&p,quota,&pending,&fresh,reader,&f,
                !strcmp(mode,"yield")?deny:NULL,NULL);
            sqlite3_commit_hook(p.knowledge,NULL,NULL);
            visits++;
            if(f.reads-before>2 || visits>stage.position+1) return 2;
            if(status==R2_CI_PREPARED_EXT_FRESH_ADVANCED || status==R2_CI_PREPARED_EXT_FRESH_READY) {
                if(fresh.receipt!=id || fresh.position!=prior+1 || fresh.position>stage.position) return 2;
                position=fresh.position;
            }
            if(!strcmp(mode,"prefix")) break;
        } while(status==R2_CI_PREPARED_EXT_FRESH_ADVANCED || status==R2_CI_PREPARED_EXT_FRESH_READY);
        sqlite3_commit_hook(p.work,NULL,NULL);
    }
    if(status==R2_CI_PREPARED_EXT_FRESH_APPLIED && verify_delivery(p.knowledge,&pending,&stage)) return 2;
    printf("%d:%" PRId64 ":%" PRId64 ":%d\n",status,visits,position,f.reads);
    if(f.invalid || !r2_ci_prepared_aux_connections(&p) || !sqlite3_get_autocommit(native) ||
        sqlite3_next_stmt(native,NULL)) return 2;
    if(sqlite3_close(native)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
