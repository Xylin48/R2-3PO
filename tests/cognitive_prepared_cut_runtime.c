#include <stdlib.h>
#include "r2_ci_prepared_cut.h"
int main(int argc,char **argv)
{
    if(argc!=5) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    sqlite3 *a=NULL,*b=NULL;
    if(sqlite3_open_v2(argv[2],&a,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[3],&b,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK) return 2;
    const char *settings="PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;";
    if(sqlite3_exec(a,settings,NULL,NULL,NULL)!=SQLITE_OK || sqlite3_exec(b,settings,NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_exec(a,strcmp(argv[4],"read")?"BEGIN IMMEDIATE;":"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_exec(b,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
    R2CIPreparedCursor c={0};int rc=-1;
    if(!strcmp(argv[4],"history")) {
        R2CIPreparedCursor identity={0};int64_t head=0;
        rc=r2_ci_prepared_role_identity_tx(a,&m,R2_CI_PREPARED_EPISODIC,&identity) ||
            r2_ci_prepared_group_head_tx(a,&head) || r2_ci_prepared_history_tx(a,&m,head)?-1:0;
        if(!rc) c.after=head;
    } else if(!strcmp(argv[4],"audit")) {
        R2CIPreparedCursor candidate={0};
        rc=r2_ci_prepared_current_tx(a,b,&m,&candidate) || r2_ci_prepared_history_tx(a,&m,candidate.after)?-1:0;
        if(!rc) c=candidate;
    } else if(!strcmp(argv[4],"write") || !strcmp(argv[4],"read")) rc=r2_ci_prepared_current_tx(a,b,&m,&c);
    if(sqlite3_get_autocommit(a) || sqlite3_get_autocommit(b) || sqlite3_exec(b,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_exec(a,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK || sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK) return 2;
    if(rc) return c.after || r2_ci_prepared_nonzero(c.digest,32)?2:1;
    printf("%" PRId64 "\n",c.after);return 0;
}
