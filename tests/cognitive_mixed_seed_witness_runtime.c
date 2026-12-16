#define _POSIX_C_SOURCE 200809L
#include "r2_ci_scheduler_runtime.h"
#include <stdio.h>

/* Private installed semantic fixture only. The original seeder created
 * the three bound role stores; use the original witness publisher rather
 * than manufacture an enrollment marker from test constants. No worker,
 * source refresh, scheduler step, or SQLite write is run here. */
int main(int argc,char **argv)
{
    if(argc!=2 || argv[1][0]!='/') return 2;
    const char *names[]={"R2","cognitive-workspace.db","cognitive-queue.db","cognitive-index.db"};
    char paths[4][4096];
    for(size_t i=0;i<4;i++) {
        int n=snprintf(paths[i],sizeof(paths[i]),"%s/%s",argv[1],names[i]);
        if(n<0 || (size_t)n>=sizeof(paths[i])) return 2;
    }
    const char *roles[]={paths[1],paths[2],paths[3]};
    int dir=open(paths[0],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0) return 2;
    int result=2;
    R2NativeProvision p={0};
    R2CIStorePath checked[3],actual[3];
    R2CIStoreLocks locks={0};
    sqlite3 *db[3]={0};
    R2CICoordinator owner={0},saved={0};
    if(flock(dir,LOCK_EX|LOCK_NB) || r2_native_provision_read(dir,&p) ||
       !p.established || p.fresh || p.legacy || p.reserved ||
       r2_ci_native_set_read(dir,&saved)!=0) goto done;
    for(size_t i=0;i<R2_NATIVE_STORE_COUNT;i++) {
        struct stat st;
        if(r2_native_provision_role(dir,i,&st)!=1 || st.st_size<=0) goto done;
    }
    if(r2_ci_store_paths_check(roles,checked) || r2_ci_native_paths_exclude(dir,checked,3)) goto done;
    for(size_t i=0;i<3;i++) if(!checked[i].present[0]) goto done;
    if(r2_ci_store_locks_acquire(roles,checked,dir,&locks) ||
       r2_ci_store_paths_check(roles,actual)) goto done;
    for(size_t i=0;i<3;i++) {
        if(!r2_ci_store_paths_same_main(&checked[i],&actual[i],0) ||
           sqlite3_open_v2(roles[i],&db[i],SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW,NULL)!=SQLITE_OK ||
           sqlite3_exec(db[i],"PRAGMA foreign_keys=ON; PRAGMA recursive_triggers=ON; PRAGMA query_only=ON;",NULL,NULL,NULL)!=SQLITE_OK)
            goto done;
    }
    if(r2_ci_runtime_set_check(db[0],db[1],db[2])!=1 ||
       r2_ci_coordinator_binding(db[0],db[1],db[2],&owner) ||
       r2_ci_native_set_publish(dir,&owner) ||
       r2_ci_native_set_read(dir,&saved)!=1 || !r2_ci_coordinator_same(&owner,&saved)) goto done;
    result=0;
done:
    for(size_t i=0;i<3;i++) if(db[i] && sqlite3_close(db[i])!=SQLITE_OK) result=2;
    r2_ci_store_locks_release(&locks);
    if(close(dir)) result=2;
    if(!result) puts("Published original private installed-seed witness.");
    return result;
}
