#include <stdlib.h>
#include "r2_ci_prepared_source.h"
typedef struct {const char *mode;const R2CIPreparedManifest *m;} Fixture;
static int reject_commit(void *context) {(void)context;return 1;}
static int execute(sqlite3 *db,const char *sql)
{return sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK?0:-1;}
static int mutate(R2CIPreparedSourceWriter *w,void *context)
{
    Fixture *f=context;sqlite3 *db=w->db;const char *mode=f->mode;
    if(!strcmp(mode,"identity")) {
        R2CIPreparedCursor c={0};return r2_ci_prepared_role_identity_tx(db,f->m,R2_CI_PREPARED_EPISODIC,&c);
    }
    if(!strcmp(mode,"noop")) return execute(db,"UPDATE ci_ref SET native_id=4 WHERE id=99;");
    if(!strcmp(mode,"delete")) return execute(db,"DELETE FROM ci_ref WHERE id=1;");
    if(!strcmp(mode,"uncaptured")) return execute(db,"UPDATE ci_ref SET native_id=12 WHERE id=1;");
    if(!strcmp(mode,"replace")) {
        R2CIPreparedRow key={.entity=0},row={0};key.cell[0].type=SQLITE_INTEGER;key.cell[0].number=1;
        if(r2_ci_prepared_read_row(db,&key,&row)!=1) return -1;
        row.cell[3].number=9;return r2_ci_prepared_source_replace_tx(w,&row);
    }
    if(execute(db,"UPDATE ci_owner_probe SET observation=observation+1 WHERE owner=2;")) return -1;
    if(!strcmp(mode,"stale")) return 1;
    if(!strcmp(mode,"deny-event")) { (void)execute(db,"INSERT INTO r2_ci_projection_event_v1(entity,operation,before_row,after_row) VALUES('ci_ref','insert',NULL,'[]');");return 0; }
    if(!strcmp(mode,"deny-span")) { (void)execute(db,"INSERT INTO r2_ci_projection_ref_replace_v1 VALUES(1,1);");return 0; }
    if(!strcmp(mode,"deny-commit")) { (void)execute(db,"COMMIT;");return 0; }
    if(!strcmp(mode,"deny-pragma")) { (void)execute(db,"PRAGMA foreign_keys=OFF;");return 0; }
    if(!strcmp(mode,"deny-role")) { (void)execute(db,"UPDATE r2_ci_split_role_v1 SET role='knowledge';");return 0; }
    if(execute(db,"UPDATE ci_source_revision SET observation=observation+1,revision=revision+1 WHERE native_id=3;")) return -1;
    return execute(db,"INSERT INTO ci_ref(id,generation,owner,native_id) SELECT 2,generation,owner,8 FROM ci_ref WHERE id=1;");
}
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
    if(execute(a,settings) || execute(b,settings)) return 2;
    const char *mode=argv[4];R2CIPreparedGroup g={0};int status=0;Fixture context={mode,&m};
    if(!strcmp(mode,"commit-deny")) sqlite3_commit_hook(a,reject_commit,NULL);
    if(!strcmp(mode,"project")) status=r2_ci_prepared_project_next(a,b,&m,&g);
    else if(!strcmp(mode,"ack")) status=r2_ci_prepared_ack_next(a,b,&m,&g);
    else status=r2_ci_prepared_write_source(a,b,&m,mutate,&context,&g);
    if(!sqlite3_get_autocommit(a) || !sqlite3_get_autocommit(b) || sqlite3_next_stmt(a,NULL) || sqlite3_next_stmt(b,NULL) ||
        execute(b,"UPDATE ci_ref SET native_id=native_id WHERE id=1;")==0 ||
        sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK) return 2;
    if(status<=0 && (g.first || g.last || r2_ci_prepared_nonzero(g.digest,32))) return 2;
    printf("%d:%" PRId64 ":%" PRId64 "\n",status,g.first,g.last);return 0;
}
