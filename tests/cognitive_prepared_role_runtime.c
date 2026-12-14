#include <stdlib.h>
#include "r2_ci_prepared_role.h"
int main(int argc,char **argv)
{
    if(argc<4 || argc>5) return 2;
    FILE *f=fopen(argv[1],"rb");
    char buf[1024];
    if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);
    int read_ok=feof(f) && !ferror(f);
    if(fclose(f) || !read_ok) return 2;
    R2CIPreparedManifest m={0};
    if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 1;
    sqlite3 *db=NULL;
    if(sqlite3_open_v2(argv[2],&db,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) {
        sqlite3_close(db);return 2;
    }
    if(sqlite3_exec(db,"PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
    if(argc==5 && sqlite3_exec(db,argv[4],NULL,NULL,NULL)!=SQLITE_OK) return 2;
    int role=atoi(argv[3]);R2CIPreparedCursor out={0};
    if(r2_ci_prepared_role_identity_tx(db,&m,role,&out)!=-1 || !sqlite3_get_autocommit(db)) return 2;
    if(sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
    int rc=r2_ci_prepared_role_identity_tx(db,&m,role,&out);
    if(sqlite3_get_autocommit(db) || sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK || sqlite3_close(db)!=SQLITE_OK) return 2;
    if(rc) {
        if(out.after || r2_ci_prepared_nonzero(out.digest,32)) return 2;
        return 1;
    }
    printf("%lld\n",(long long)out.after);
    return 0;
}
