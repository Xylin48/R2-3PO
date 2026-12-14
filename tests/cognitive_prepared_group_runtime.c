#include <stdlib.h>
#include "r2_ci_prepared_group.h"
int main(int argc,char **argv)
{
    if(argc!=4) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    sqlite3 *db=NULL;if(sqlite3_open_v2(argv[2],&db,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    if(sqlite3_exec(db,"PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
    R2CIPreparedGroup group={0};int rc=r2_ci_prepared_group_next_tx(db,&m,strtoll(argv[3],NULL,10),&group);
    if(sqlite3_get_autocommit(db) || sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK || sqlite3_close(db)!=SQLITE_OK) return 2;
    if(rc<0) return group.first || group.last || r2_ci_prepared_nonzero(group.digest,32)?2:1;
    if(!rc) {puts("idle");return 0;}
    printf("%" PRId64 ":%" PRId64 ":",group.first,group.last);
    for(size_t i=0;i<32;i++) printf("%02x",group.digest[i]);
    puts("");return 0;
}
