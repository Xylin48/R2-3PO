#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_evidence.h"

typedef struct {sqlite3 *source,*target,*native;int reads,invalid,commits;} NativeFixture;
static int native_reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    NativeFixture *f=context;f->reads++;
    if(!sqlite3_get_autocommit(f->source) || !sqlite3_get_autocommit(f->target) || !sqlite3_get_autocommit(f->native) ||
        sqlite3_next_stmt(f->source,NULL) || sqlite3_next_stmt(f->target,NULL)) {f->invalid=1;return -1;}
    int rc=r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,owner==R2_EVIDENCE_LIFE_LOG,out);
    if(!sqlite3_get_autocommit(f->native) || sqlite3_next_stmt(f->native,NULL)) f->invalid=1;
    return rc;
}
static int reject_commit(void *context) {(void)context;return 1;}
static int reject_second_commit(void *context) {NativeFixture *f=context;return ++f->commits==2;}
static int execute(sqlite3 *db,const char *sql)
{return sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK?0:-1;}
int main(int argc,char **argv)
{
    if(argc==3 && !strcmp(argv[1],"seed")) {
        sqlite3 *db=NULL;
        if(sqlite3_open(argv[2],&db)!=SQLITE_OK || r2_ci_init(db) || r2_ci_registry_init(db) || r2_ci_revision_init(db) || sqlite3_close(db)!=SQLITE_OK) return 2;
        return 0;
    }
    if(argc!=8) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    sqlite3 *a=NULL,*b=NULL,*native=NULL;
    if(sqlite3_open_v2(argv[2],&a,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[3],&b,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[4],&native,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK || sqlite3_db_readonly(native,"main")!=1) return 2;
    const char *settings="PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;";
    if(execute(a,settings) || execute(b,settings)) return 2;
    const char *mode=argv[5];NativeFixture ctx={.source=a,.target=b,.native=native};
    R2EvidenceKey key={.owner=(R2EvidenceOwner)atoi(argv[6]),.id=9};memset(key.generation.bytes,0x71,16);
    R2CIPreparedEvidence v={0};R2EvidenceScopedPage payload={0};R2CIPreparedGroup group={0};int status=0;
    if(!strcmp(mode,"source-deny")) sqlite3_commit_hook(a,reject_commit,NULL);
    if(!strcmp(mode,"project-deny")) sqlite3_commit_hook(b,reject_commit,NULL);
    if(!strcmp(mode,"ack-deny")) sqlite3_commit_hook(a,reject_second_commit,&ctx);
    if(!strcmp(mode,"recover")) status=r2_ci_prepared_recover_one(a,b,&m,&group);
    else status=r2_ci_prepared_evidence_observe(a,b,&m,&key,native_reader,&ctx,atoi(argv[7]),&v,&payload);
    if(ctx.invalid || !sqlite3_get_autocommit(a) || !sqlite3_get_autocommit(b) || !sqlite3_get_autocommit(native) ||
        sqlite3_next_stmt(a,NULL) || sqlite3_next_stmt(b,NULL) || sqlite3_next_stmt(native,NULL)) return 2;
    if(status && (v.owner.observation || v.has_revision || v.ref || payload.page.count || payload.page.records)) return 2;
    if(!status && ((v.resolution==R2_CI_RESOLVED)!=(payload.page.count==1))) return 2;
    if(payload.page.count) {
        unsigned char seal[32];
        if(!r2_evidence_key_equal(&v.revision.key,&key) || r2_ci_digest_record(&key,payload.page.records,seal) || memcmp(seal,v.revision.digest,32)) return 2;
    }
    printf("%d:%d:%d:%d:%" PRId64 ":%" PRId64 ":%" PRId64 ":%" PRId64 ":%zu:%d:%" PRId64 ":%" PRId64 ":",
        status,ctx.reads,v.resolution,v.has_revision,v.owner.observation,v.revision.observation,v.revision.revision,v.ref,payload.page.count,
        payload.page.count?r2_ci_turn_valid(payload.page.records):0,group.first,group.last);
    for(size_t i=0;i<sizeof(v.revision.digest);i++) printf("%02x",v.revision.digest[i]);
    puts("");r2_evidence_scoped_release(&payload);
    if(sqlite3_close(native)!=SQLITE_OK || sqlite3_close(a)!=SQLITE_OK || sqlite3_close(b)!=SQLITE_OK) return 2;
    return 0;
}
