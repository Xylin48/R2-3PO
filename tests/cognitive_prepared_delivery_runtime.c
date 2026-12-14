#include <stdlib.h>
#include "r2_ci_prepared_delivery.h"
static int reject_commit(void *context) {(void)context;return 1;}
static int knowledge(sqlite3 *db,void *context)
{(void)context;return sqlite3_exec(db,"INSERT INTO ci_test_knowledge(ref) VALUES(1);",NULL,NULL,NULL)==SQLITE_OK?0:-1;}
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
    if(sqlite3_exec(a,settings,NULL,NULL,NULL)!=SQLITE_OK || sqlite3_exec(b,settings,NULL,NULL,NULL)!=SQLITE_OK) return 2;
    const char *mode=argv[4];R2CIPreparedGroup g={0};int status=0;
    if(!strcmp(mode,"project-deny")) sqlite3_commit_hook(b,reject_commit,NULL);
    if(!strcmp(mode,"ack-deny")) sqlite3_commit_hook(a,reject_commit,NULL);
    if(!strncmp(mode,"project",7)) status=r2_ci_prepared_project_next(a,b,&m,&g);
    else if(!strncmp(mode,"ack",3)) status=r2_ci_prepared_ack_next(a,b,&m,&g);
    else if(!strcmp(mode,"knowledge")) status=r2_ci_prepared_write_current(a,b,&m,knowledge,NULL);
    else return 2;
    if(!sqlite3_get_autocommit(a) || !sqlite3_get_autocommit(b) || sqlite3_next_stmt(a,NULL) || sqlite3_next_stmt(b,NULL) ||
        sqlite3_exec(b,"UPDATE ci_ref SET native_id=native_id WHERE id=1;",NULL,NULL,NULL)==SQLITE_OK ||
        sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK) return 2;
    if(status<=0 && (g.first || g.last || r2_ci_prepared_nonzero(g.digest,32))) return 2;
    printf("%d:%" PRId64 ":%" PRId64 "\n",status,g.first,g.last);return 0;
}
