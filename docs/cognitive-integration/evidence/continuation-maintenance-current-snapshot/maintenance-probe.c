#define _GNU_SOURCE
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_maintenance_visit.h"
#include <inttypes.h>
#include <stdlib.h>

/* Reopen the four roles for each finite maintenance visit. Native
 * reads must occur outside every derived transaction. A fixture
 * failure is not converted to a completed cursor or semantic result. */
typedef struct {R2CIPreparedConnections *p;sqlite3 *native;int reads,invalid;} Fixture;
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) ||
        sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
typedef struct {unsigned reserves,reader_begins;} OwnerReads;

static int count_source(unsigned type,void *context,void *stmt,void *unused)
{
    (void)unused;
    if(type!=SQLITE_TRACE_STMT) return 0;
    OwnerReads *counts=context;
    const char *sql=sqlite3_sql(stmt);
    if(!strcmp(sql,"BEGIN IMMEDIATE;")) counts->reserves++;
    if(!strcmp(sql,"BEGIN;")) counts->reader_begins++;
    return 0;
}
static int deny(void *context) {(void)context;return 1;}
int main(int argc,char **argv)
{
    if(argc!=17) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    const char *mode=argv[8],*lane=argv[9];
    int64_t now=strtoll(argv[10],NULL,10),candidate=strtoll(argv[11],NULL,10);
    size_t quota[5]={0};
    for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[12+i],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding)) return 2;
    sqlite3 *native=NULL;
    if(sqlite3_open_v2(argv[7],&native,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    Fixture f={.p=&p,.native=native};
    R2CIPreparedMaintenanceVisits visits={0};
    R2CIPreparedMaintenanceReport report={0};
    R2CIPreparedMaintenanceLane which=!strcmp(lane,"candidate")?R2_CI_PREPARED_MAINT_CANDIDATE:
        !strcmp(lane,"history")?R2_CI_PREPARED_MAINT_HISTORY:
        !strcmp(lane,"inventory")?R2_CI_PREPARED_MAINT_INVENTORY:0;
    if(!which || (strcmp(mode,"normal") && strcmp(mode,"yield") && strcmp(mode,"deny"))) return 2;
    if(!strcmp(mode,"deny")) {
        /* Candidate and history use workspace commits. Catalog/native
           prepare and validation use the separate knowledge writer. */
        sqlite3_commit_hook(which==R2_CI_PREPARED_MAINT_INVENTORY?p.knowledge:p.work,deny,NULL);
    }
    OwnerReads counts={0};
    if(sqlite3_trace_v2(p.episodic,SQLITE_TRACE_STMT,count_source,&counts)!=SQLITE_OK) return 2;
    R2CIPreparedMaintenanceStatus status=r2_ci_prepared_maintenance_next(&p,quota,&visits,which,now,
        reader,&f,!strcmp(mode,"yield")?deny:NULL,NULL,&report);
    if(sqlite3_trace_v2(p.episodic,0,NULL,NULL)!=SQLITE_OK) return 2;
    const char *trace=getenv("R2_MAINTENANCE_RESERVATION_COUNTS");
    FILE *record=trace?fopen(trace,"a"):NULL;
    if(!record) return 2;
    if(fprintf(record,"%s %s %d %d %u %u\n",lane,mode,status,f.reads,counts.reserves,counts.reader_begins)<0 ||
        fclose(record)) return 2;
    sqlite3_commit_hook(p.work,NULL,NULL);sqlite3_commit_hook(p.knowledge,NULL,NULL);
    if(f.invalid || !r2_ci_prepared_aux_connections(&p) ||
        !sqlite3_get_autocommit(native) || sqlite3_next_stmt(native,NULL) ||
        (report.candidate && report.candidate!=candidate)) return 2;
    if(!strcmp(mode,"yield") && (status!=R2_CI_PREPARED_MAINT_YIELDED || f.reads ||
        visits.candidates.after || visits.history.after || visits.inventory.after)) return 2;
    if(which==R2_CI_PREPARED_MAINT_CANDIDATE && f.reads) return 2;
    if(which==R2_CI_PREPARED_MAINT_HISTORY && f.reads>4) return 2;
    if(which==R2_CI_PREPARED_MAINT_INVENTORY && f.reads>2) return 2;
    printf("%d:%" PRId64 ":%d:%d:%d:%d:%" PRId64 ":%" PRId64 ":%" PRId64 ":%d:%d\n",
        status,report.candidate,report.created,report.existing,report.reduced,report.catalogued,
        report.thread.id,report.history.visited,report.inventory.visited,report.inventory.phase,f.reads);
    if(sqlite3_close(native)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
