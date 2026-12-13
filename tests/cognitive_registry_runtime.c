#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_registry.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static int bad_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{(void)ctx;(void)owner;(void)after;(void)through;(void)limit;*out=(R2EvidenceScopedPage){0};return 0;}
static R2CIRevision refresh(sqlite3 *db,sqlite3 *source,R2EvidenceKey key)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};assert(r2_ci_revision_refresh(db,&key,reader,source,&r,&p)==0);
    r2_evidence_scoped_release(&p);return r;
}
typedef struct {sqlite3 *source,*other;int fired;} Race;
static int race_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Race *r=ctx;int rc=reader(r->source,owner,after,through,limit,out);assert(!rc && !r->fired);r->fired=1;
    R2CIRegistryOwner newer={0};assert(r2_ci_registry_probe(r->other,owner,reader,NULL,&newer)==0 && newer.status==R2_CI_UNAVAILABLE);return rc;
}
int main(void)
{
    sqlite3 *source=NULL,*db=NULL,*other=NULL;
    char path[]="/tmp/r2-ci-registry-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK);
    sql(source,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);INSERT INTO memories VALUES(1,'one','a','a','a'),(2,'two','a','a','a');");
    assert(sqlite3_open(path,&db)==SQLITE_OK && r2_ci_init(db)==0 && r2_ci_revision_init(db)==0 && r2_ci_registry_init(db)==0);
    assert(r2_ci_registry_init(source)==-1);
    assert(r2_ci_registry_caps(R2_EVIDENCE_MEMORY)==15 && r2_ci_registry_caps(R2_EVIDENCE_ACTIVITY)==63 && !r2_ci_registry_caps(0));
    R2CIRegistryOwner v={0};assert(r2_ci_registry_read(db,R2_EVIDENCE_MEMORY,&v)==0);
    int writes=sqlite3_total_changes(source);
    assert(r2_ci_registry_probe(db,R2_EVIDENCE_MEMORY,reader,source,&v)==0 && v.status==R2_CI_UNENROLLED && !r2_evidence_generation_valid(&v.last_generation));
    assert(sqlite3_total_changes(source)==writes);
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    R2EvidenceKey k={g,R2_EVIDENCE_MEMORY,1},k2={g,R2_EVIDENCE_MEMORY,2};
    R2CIRevision refs[2]={refresh(db,source,k),refresh(db,source,k2)};R2CIResolution statuses[2]={0};
    assert(r2_ci_registry_dependencies(db,refs,2,statuses)==0 && statuses[0]==R2_CI_UNENROLLED);
    writes=sqlite3_total_changes(source);
    assert(r2_ci_registry_probe(db,R2_EVIDENCE_MEMORY,reader,source,&v)==0 && v.status==R2_CI_RESOLVED && v.observation==2);
    assert(!memcmp(v.last_generation.bytes,g.bytes,16) && sqlite3_total_changes(source)==writes);
    assert(r2_ci_registry_dependencies(db,refs,2,statuses)==0 && statuses[0]==R2_CI_RESOLVED && statuses[1]==R2_CI_RESOLVED);
    assert(r2_ci_registry_probe(db,R2_EVIDENCE_VISUAL,reader,source,&v)==0 && v.status==R2_CI_UNAVAILABLE);
    assert(r2_ci_registry_probe(db,R2_EVIDENCE_MEMORY,bad_reader,NULL,&v)==0 && v.status==R2_CI_INVALID && !memcmp(v.last_generation.bytes,g.bytes,16));
    assert(r2_ci_registry_probe(db,R2_EVIDENCE_MEMORY,reader,source,&v)==0 && v.status==R2_CI_RESOLVED);
    sql(source,"UPDATE memories SET memory='corrected' WHERE id=1; DELETE FROM memories WHERE id=2;");
    assert(refresh(db,source,k).revision==2 && refresh(db,source,k2).status==R2_CI_MISSING);
    assert(r2_ci_registry_dependencies(db,refs,2,statuses)==0 && statuses[0]==R2_CI_INVALID && statuses[1]==R2_CI_MISSING);
    assert(sqlite3_open(path,&other)==SQLITE_OK && r2_ci_init(other)==0);
    Race race={source,other,0};assert(r2_ci_registry_probe(db,R2_EVIDENCE_MEMORY,race_reader,&race,&v)==1 && race.fired && !v.observation);
    assert(r2_ci_registry_read(db,R2_EVIDENCE_MEMORY,&v)==1 && v.status==R2_CI_UNAVAILABLE && !memcmp(v.last_generation.bytes,g.bytes,16));
    assert(r2_ci_registry_dependencies(db,refs,2,statuses)==0 && statuses[0]==R2_CI_UNAVAILABLE && statuses[1]==R2_CI_UNAVAILABLE);
    int64_t seq=v.observation;
    sql(db,"CREATE TRIGGER alter_probe AFTER UPDATE ON ci_owner_probe BEGIN UPDATE ci_owner_probe SET observation=new.observation+1 WHERE owner=new.owner; END;");
    assert(r2_ci_registry_probe(db,R2_EVIDENCE_MEMORY,reader,source,&v)==-1 && !v.observation);
    assert(r2_ci_registry_read(db,R2_EVIDENCE_MEMORY,&v)==1 && v.observation==seq && v.status==R2_CI_UNAVAILABLE);
    sql(db,"DROP TRIGGER alter_probe;");
    sql(source,"UPDATE r2_ci_store_identity SET generation=randomblob(16);");
    assert(r2_ci_registry_probe(db,R2_EVIDENCE_MEMORY,reader,source,&v)==0 && v.status==R2_CI_RESOLVED && memcmp(v.last_generation.bytes,g.bytes,16));
    assert(r2_ci_registry_dependencies(db,refs,2,statuses)==0 && statuses[0]==R2_CI_GENERATION_CHANGED && statuses[1]==R2_CI_GENERATION_CHANGED);
    assert(sqlite3_close(other)==SQLITE_OK && sqlite3_close(db)==SQLITE_OK && sqlite3_open(path,&db)==SQLITE_OK && r2_ci_init(db)==0 && r2_ci_registry_init(db)==0);
    assert(r2_ci_registry_read(db,R2_EVIDENCE_MEMORY,&v)==1 && v.status==R2_CI_RESOLVED && v.observation==seq+1);
    assert(sqlite3_close(db)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive owner registry and observed dependencies fixture passed.");return 0;
}
