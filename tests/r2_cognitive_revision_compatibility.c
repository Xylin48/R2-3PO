#define _POSIX_C_SOURCE 200809L
/* Use the same private two-file fixture with either revision's original
 * headers. Order: baseline init, candidate correct, baseline restore,
 * candidate read. Restore is a new native observation, not a DB restore.
 * The caller owns stopped disposable files; never use an R2 installation. */
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_registry.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *q)
{assert(sqlite3_exec(db,q,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static void journal(sqlite3 *db,const char *mode,int initialize)
{
    if(initialize) sql(db,!strcmp(mode,"WAL")?"PRAGMA journal_mode=WAL;":"PRAGMA journal_mode=DELETE;");
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(db,"PRAGMA journal_mode;",-1,&st,NULL)==SQLITE_OK);
    assert(sqlite3_step(st)==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_TEXT);
    const unsigned char *actual=sqlite3_column_text(st,0);
    assert(actual && !strcmp((const char *)actual,!strcmp(mode,"WAL")?"wal":"delete"));
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
}
static void hex(const unsigned char *data,size_t n)
{for(size_t i=0;i<n;i++) printf("%02x",(unsigned)data[i]);}

int main(int argc,char **argv)
{
    assert(argc==5 && argv[1][0]=='/' && argv[2][0]=='/' && strcmp(argv[1],argv[2]));
    assert(!strcmp(argv[3],"DELETE") || !strcmp(argv[3],"WAL"));
    assert(strlen(argv[4])==1 && argv[4][0]>='0' && argv[4][0]<='3');
    int step=argv[4][0]-'0',fresh=step==0;
    sqlite3 *source=NULL,*index=NULL;
    if(fresh) assert(access(argv[1],F_OK)!=0 && access(argv[2],F_OK)!=0);
    const int existing=SQLITE_OPEN_READWRITE|SQLITE_OPEN_NOFOLLOW;
    if(step<3) {
        assert(sqlite3_open_v2(argv[1],&source,existing|(fresh?SQLITE_OPEN_CREATE:0),NULL)==SQLITE_OK);
        journal(source,argv[3],fresh);
        if(fresh) {
            sql(source,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);"
                "INSERT INTO memories VALUES(1,'original','category','a','b');");
            R2EvidenceGeneration enrolled={0};
            assert(r2_evidence_generation_ensure(source,&enrolled)==0);
        } else {
            sql(source,step==1?"UPDATE memories SET memory='corrected'||char(0)||'tail' WHERE id=1;":
                "UPDATE memories SET memory='original' WHERE id=1;");
            assert(sqlite3_changes(source)==1);
        }
        assert(sqlite3_close(source)==SQLITE_OK);source=NULL;
    }
    assert(sqlite3_open_v2(argv[1],&source,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW,NULL)==SQLITE_OK);
    journal(source,argv[3],0);
    R2EvidenceGeneration gen={0};assert(r2_evidence_generation_read(source,&gen)==1);
    R2EvidenceKey key={gen,R2_EVIDENCE_MEMORY,1};
    assert(sqlite3_open_v2(argv[2],&index,existing|(fresh?SQLITE_OPEN_CREATE:0),NULL)==SQLITE_OK);
    journal(index,argv[3],fresh);
    assert(r2_ci_init(index)==0 && r2_ci_revision_init(index)==0 && r2_ci_registry_init(index)==0);
    R2CIRevision before={0},now={0};R2CIRegistryOwner owner={0};
    int64_t expected=step<3?step:3;
    assert(r2_ci_revision_read(index,&key,&before)==(fresh?0:1));
    assert(r2_ci_registry_read(index,R2_EVIDENCE_MEMORY,&owner)==(fresh?0:1));
    if(!fresh) {
        assert(before.observation==expected && before.revision==expected && before.status==R2_CI_RESOLVED);
        assert(owner.observation==expected && owner.status==R2_CI_RESOLVED && !memcmp(owner.last_generation.bytes,gen.bytes,16));
    }
    R2EvidenceScopedPage page={0};R2CIResolution status=R2_CI_NOT_REQUESTED;
    int source_changes=sqlite3_total_changes(source),index_changes=sqlite3_total_changes(index);
    if(step<3) {
        assert(r2_ci_revision_refresh(index,&key,reader,source,&now,&page)==0);
        assert(now.observation==step+1 && now.revision==step+1 && now.status==R2_CI_RESOLVED);
        assert(r2_ci_registry_probe(index,R2_EVIDENCE_MEMORY,reader,source,&owner)==0 && owner.observation==step+1);
        if(!fresh) assert(r2_ci_registry_dependencies(index,&before,1,&status)==0 && status==R2_CI_INVALID);
    } else {
        now=before;
        assert(r2_ci_resolve_key(reader,source,&key,&page)==R2_CI_RESOLVED);
    }
    assert(page.page.count==1 && page.page.records);
    const R2EvidenceField *field=&page.page.records[0].fields[0];
    const char corrected[]="corrected\0tail";
    const char original[]="original";
    const char *payload=step==1?corrected:original;
    size_t length=step==1?sizeof(corrected)-1:sizeof(original)-1;
    assert(field->type==R2_EVIDENCE_TEXT && field->length==length && !memcmp(field->bytes,payload,length));
    unsigned char digest[R2_CI_DIGEST_BYTES];
    assert(r2_ci_digest_record(&key,page.page.records,digest)==0 && !memcmp(digest,now.digest,sizeof(digest)));
    r2_evidence_scoped_release(&page);
    assert(r2_ci_registry_dependencies(index,&now,1,&status)==0 && status==R2_CI_RESOLVED);
    assert(sqlite3_total_changes(source)==source_changes);
    if(step==3) assert(sqlite3_total_changes(index)==index_changes);
    assert(sqlite3_get_autocommit(source) && sqlite3_get_autocommit(index));
    printf("generation=");hex(gen.bytes,sizeof(gen.bytes));printf(" digest=");hex(now.digest,sizeof(now.digest));
    printf(" revision=%lld observation=%lld owner=%lld\n",(long long)now.revision,(long long)now.observation,(long long)owner.observation);
    assert(sqlite3_close(source)==SQLITE_OK && sqlite3_close(index)==SQLITE_OK);
    return 0;
}
