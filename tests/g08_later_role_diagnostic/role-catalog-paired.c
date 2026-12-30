#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include "r2_ci_prepared_role.h"
static R2CIPreparedManifest load(const char *path) {
    char p[4096],b[1024];assert(snprintf(p,sizeof(p),"%s/split-projection.json",path)>0);
    FILE *f=fopen(p,"rb");assert(f);size_t n=fread(b,1,sizeof(b),f);assert(feof(f)&&!ferror(f));assert(!fclose(f));
    R2CIPreparedManifest m;assert(!r2_ci_prepared_manifest_decode(b,n,&m));return m;
}
static void exec(sqlite3 *db,const char *sql) { assert(sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK); }
static void sample(const char *path,const char *phase,int role,int fresh) {
    char p[4096];assert(snprintf(p,sizeof(p),"%s/%s.db",path,role?"knowledge":"episodic")>0);
    R2CIPreparedManifest m=load(path);sqlite3 *db=NULL;assert(sqlite3_open_v2(p,&db,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);
    exec(db,"PRAGMA foreign_keys=ON; PRAGMA recursive_triggers=ON; PRAGMA query_only=ON;");
    g08_ctx.phase=phase;g08_ctx.obs_phase=fresh?"new-reservation":"pinned-reservation";
    R2CIPreparedCursor expected;exec(db,"BEGIN;");assert(!r2_ci_prepared_role_identity_tx(db,&m,role,&expected));exec(db,"ROLLBACK;");
    g08_ctx.obs=g08_id();
    if(!fresh)exec(db,"BEGIN;");
    for(int i=0;i<256;i++) {
        if(fresh)exec(db,"BEGIN;");
        R2CIPreparedCursor actual;assert(!r2_ci_prepared_role_identity_tx(db,&m,role,&actual));
        assert(actual.after==expected.after&&!memcmp(actual.digest,expected.digest,32));
        if(fresh)exec(db,"ROLLBACK;");
    }
    if(!fresh)exec(db,"ROLLBACK;");
    assert(sqlite3_total_changes64(db)==0);assert(sqlite3_close(db)==SQLITE_OK);g08_ctx.obs=0;
    printf("%s role=%d fresh=%d cursor=%" PRId64 "\n",phase,role,fresh,expected.after);
}
int main(int argc,char **argv) {
    assert(argc==3);assert(!g08_init());
    for(int r=0;r<2;r++)for(int f=0;f<2;f++) {
        sample(argv[1],"early-1",r,f);sample(argv[2],"late-1",r,f);sample(argv[2],"late-2",r,f);sample(argv[1],"early-2",r,f);
    }
    return 0;
}
