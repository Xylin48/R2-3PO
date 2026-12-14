#include <stdlib.h>
#include "r2_ci_prepared_apply.h"
int main(int argc,char **argv)
{
    if(argc!=6) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    sqlite3 *a=NULL,*b=NULL;
    if(sqlite3_open_v2(argv[2],&a,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[3],&b,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK) return 2;
    const char *settings="PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;";
    int apply=!strcmp(argv[5],"apply");
    if(sqlite3_exec(a,settings,NULL,NULL,NULL)!=SQLITE_OK || sqlite3_exec(b,settings,NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_exec(a,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_exec(b,apply?"BEGIN IMMEDIATE;":"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
    R2CIPreparedGroup group={0};
    int rc=r2_ci_prepared_group_next_tx(a,&m,strtoll(argv[4],NULL,10),&group);
    int success=rc==1 && !r2_ci_prepared_group_images_tx(a,b,&m,&group,apply) && r2_ci_prepared_fk_clean(b);
    if(sqlite3_get_autocommit(a) || sqlite3_get_autocommit(b) ||
        sqlite3_exec(b,success && apply?"COMMIT;":"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_exec(a,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
    /* The mirror gate must not survive even a failed application. */
    if(sqlite3_exec(b,"UPDATE ci_ref SET native_id=native_id WHERE id=1;",NULL,NULL,NULL)==SQLITE_OK ||
        sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK) return 2;
    return success?0:1;
}
