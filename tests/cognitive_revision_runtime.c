#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_revision.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static R2CIRevision refresh(sqlite3 *idx,const R2EvidenceKey *k,sqlite3 *source)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};
    assert(r2_ci_revision_refresh(idx,k,reader,source,&r,&p)==0);
    assert((r.status==R2_CI_RESOLVED)==(p.page.count==1));
    r2_evidence_scoped_release(&p);return r;
}
typedef struct {sqlite3 *source,*other;const R2EvidenceKey *key;int fired;} Race;
static int race_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Race *r=ctx;int rc=reader(r->source,owner,after,through,limit,out);
    assert(rc==0 && !r->fired);r->fired=1;
    sql(r->source,"UPDATE memories SET memory='newer' WHERE id=1;");
    R2CIRevision newer=refresh(r->other,r->key,r->source);assert(newer.status==R2_CI_RESOLVED);
    return rc;
}
int main(void)
{
    sqlite3 *source=NULL,*idx=NULL,*other=NULL;
    char path[]="/tmp/r2-ci-revision-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK);
    sql(source,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);"
        "INSERT INTO memories VALUES(1,'abc','category','a','b'),(2,'abc','category','a','b');");
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    assert(sqlite3_open(path,&idx)==SQLITE_OK && r2_ci_init(idx)==0 && r2_ci_revision_init(idx)==0);
    R2EvidenceKey k={g,R2_EVIDENCE_MEMORY,1},k2={g,R2_EVIDENCE_MEMORY,2};R2CIRevision r={0};
    assert(r2_ci_revision_read(idx,&k,&r)==0);
    int writes=sqlite3_total_changes(source);
    R2CIRevision first=refresh(idx,&k,source);assert(first.observation==1 && first.revision==1 && first.known==R2_CI_REV_PRESENT);
    r=refresh(idx,&k,source);assert(r.observation==2 && r2_ci_revision_matches(&first,&r));
    assert(r2_ci_revision_continues(&first,&r) && !r2_ci_revision_continues(&r,&first));
    R2CIRevision second=refresh(idx,&k2,source);assert(second.revision==1 && !r2_ci_revision_matches(&first,&second));
    assert(!r2_ci_revision_continues(&first,&second));
    assert(sqlite3_total_changes(source)==writes);
    sql(source,"UPDATE memories SET memory='abc'||char(0)||'tail' WHERE id=1;");
    r=refresh(idx,&k,source);assert(r.revision==2 && !r2_ci_revision_matches(&first,&r));
    R2CIRevision changed=r;
    assert(r2_ci_revision_continues(&first,&changed) && !r2_ci_revision_continues(&changed,&first));
    /* Counter catch-up cannot repair a lower content revision or
       a different digest at the same revision number. */
    R2CIRevision fork=first;fork.observation=changed.observation+1;
    assert(!r2_ci_revision_continues(&changed,&fork));
    fork.revision=changed.revision;
    assert(!r2_ci_revision_continues(&changed,&fork));
    /* A revision cannot advance without a corresponding observation. */
    fork=changed;fork.revision++;
    assert(!r2_ci_revision_continues(&changed,&fork));
    fork.revision++;fork.observation++;
    assert(!r2_ci_revision_continues(&changed,&fork));
    fork.observation++;
    assert(r2_ci_revision_continues(&changed,&fork));
    r=refresh(idx,&k,NULL);assert(r.status==R2_CI_UNAVAILABLE && r.revision==2 && r.known==R2_CI_REV_PRESENT && !r2_ci_revision_matches(&changed,&r));
    assert(!r2_ci_revision_continues(&changed,&r));
    r=refresh(idx,&k,source);assert(r2_ci_revision_matches(&changed,&r) && r2_ci_revision_continues(&changed,&r));
    sql(source,"UPDATE memories SET memory=CAST(memory AS BLOB) WHERE id=1;");
    r=refresh(idx,&k,source);assert(r.revision==3 && !r2_ci_revision_matches(&changed,&r));
    sql(source,"DELETE FROM memories WHERE id=1;");
    r=refresh(idx,&k,source);assert(r.status==R2_CI_MISSING && r.known==R2_CI_REV_MISSING && r.revision==4);
    r=refresh(idx,&k,source);assert(r.revision==4 && r.status==R2_CI_MISSING);
    sql(source,"INSERT INTO memories VALUES(1,'abc','category','a','b');");
    r=refresh(idx,&k,source);assert(r.revision==5 && !r2_ci_revision_matches(&first,&r));
    assert(!memcmp(first.digest,r.digest,sizeof(r.digest)));
    /* Genuine change, deletion and restoration may return to old bytes
       while still carrying a later revision. */
    assert(r2_ci_revision_continues(&first,&r) && r2_ci_revision_continues(&changed,&r));
    assert(sqlite3_close(idx)==SQLITE_OK && sqlite3_open(path,&idx)==SQLITE_OK && r2_ci_init(idx)==0 && r2_ci_revision_init(idx)==0);
    assert(r2_ci_revision_read(idx,&k,&r)==1 && r.revision==5);
    assert(sqlite3_open(path,&other)==SQLITE_OK && r2_ci_init(other)==0);
    Race race={source,other,&k,0};R2EvidenceScopedPage p={0};
    assert(r2_ci_revision_refresh(idx,&k,race_reader,&race,&r,&p)==1 && race.fired && !p.page.records && !r.revision);
    assert(r2_ci_revision_read(idx,&k,&r)==1 && r.revision==6);
    R2CIRevision newest=r;
    r=refresh(idx,&k,source);assert(r2_ci_revision_matches(&newest,&r));
    sql(idx,"CREATE TRIGGER block_revision BEFORE UPDATE ON ci_source_revision BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    sql(source,"UPDATE memories SET memory='again' WHERE id=1;");
    assert(r2_ci_revision_refresh(idx,&k,reader,source,&r,&p)==-1 && !p.page.records && !r.revision);
    assert(r2_ci_revision_read(idx,&k,&r)==1 && r2_ci_revision_matches(&newest,&r));
    sql(idx,"DROP TRIGGER block_revision;");
    r=refresh(idx,&k,source);assert(r.revision==7);
    sql(source,"UPDATE r2_ci_store_identity SET generation=randomblob(16);");
    r=refresh(idx,&k,source);assert(r.status==R2_CI_GENERATION_CHANGED && r.revision==7 && r.known==R2_CI_REV_PRESENT);
    R2EvidenceGeneration g2={0};assert(r2_evidence_generation_read(source,&g2)==1);R2EvidenceKey replacement={g2,R2_EVIDENCE_MEMORY,1};
    r=refresh(idx,&replacement,source);assert(r.revision==1 && r.status==R2_CI_RESOLVED);
    assert(sqlite3_close(other)==SQLITE_OK && sqlite3_close(idx)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive source revision fixture passed.");return 0;
}
