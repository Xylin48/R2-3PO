#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
#include <stdio.h>
#include <string.h>

/* Fixture only. Enroll a stopped, previously unenrolled native clone and
 * prepare empty original derived owners. Never clear an existing witness. */
static int bounds(void *context, R2EvidenceBounds *out)
{
    return r2_evidence_read_bounds_sqlite(context,R2_EVIDENCE_LIFE_LOG,out);
}

int main(int argc,char **argv)
{
    if(argc!=5) return 2;
    int fd=open(argv[1],O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
    if(fd<0) return 2;
    int status=2;
    sqlite3 *db=NULL;
    R2CISchedulerRuntime run={0};
    R2CICoordinator previous={0};
    R2EvidenceGeneration generation={0};
    const size_t quota[R2_CI_WORKSPACE_CLASSES]={16,16,8,8,8};
    if(flock(fd,LOCK_EX|LOCK_NB)) goto done;
    if(r2_ci_native_set_read(fd,&previous)!=0) goto done;
    for(int i=2;i<5;i++) {
        struct stat st;
        if(lstat(argv[i],&st)==0 || errno!=ENOENT) goto done;
    }
    char path[4096];
    int n=snprintf(path,sizeof(path),"%s/r2_memory.db",argv[1]);
    if(n<0 || (size_t)n>=sizeof(path)) goto done;
    if(sqlite3_open_v2(path,&db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_NOFOLLOW|SQLITE_OPEN_FULLMUTEX,NULL)!=SQLITE_OK)
        goto done;
    if(r2_evidence_generation_ensure(db,&generation)) goto done;
    R2CIPrepare result=r2_ci_scheduler_open_native_bound(&run,argv[2],argv[3],argv[4],quota,fd,bounds,db);
    if(result!=R2_CI_PREPARE_OK) {
        fprintf(stderr,"Empty rebuild owner initialization failed: %d\n",(int)result);
        goto done;
    }
    status=0;
done:
    r2_ci_scheduler_close(&run);
    if(db && sqlite3_close(db)!=SQLITE_OK) status=2;
    if(close(fd)) status=2;
    return status;
}
