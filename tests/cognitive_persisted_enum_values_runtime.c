#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sqlite3.h>
#include "r2_ci_registry.h"
#include "r2_ci_consolidation.h"

/* Real reader functions, intentionally unconstrained disposable tables.
 * Exercise typed row validation independently of production CHECK clauses
 * and the full store/layout initialization graph. */
static void sql(sqlite3 *db,const char *q)
{
    int rc=sqlite3_exec(db,q,NULL,NULL,NULL);
    if(rc!=SQLITE_OK) fprintf(stderr,"%s: %s\n",q,sqlite3_errmsg(db));
    assert(rc==SQLITE_OK);
}

static void journal_mode(sqlite3 *db,int wal)
{
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(db,"PRAGMA journal_mode;",-1,&st,NULL)==SQLITE_OK && sqlite3_step(st)==SQLITE_ROW);
    const unsigned char *mode=sqlite3_column_text(st,0);
    assert(mode && !sqlite3_stricmp((const char *)mode,wal?"wal":"delete"));
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
}
static int identity(sqlite3 *db,const void *ctx,R2EvidenceGeneration *q,R2EvidenceGeneration *t)
{
    (void)ctx;
    if(sqlite3_get_autocommit(db)) return -1;
    memset(q->bytes,0x51,16);memset(t->bytes,0x54,16);return 0;
}
static void finish(sqlite3 *db)
{
    assert(!sqlite3_get_autocommit(db) && !sqlite3_next_stmt(db,NULL));
    sql(db,"ROLLBACK;");
}
static void integer(sqlite3 *db,const char *table,const char *column,int64_t value)
{
    char q[256];
    assert(snprintf(q,sizeof(q),"UPDATE %s SET %s=%" PRId64 ";",table,column,value)>0);
    sql(db,q);
}
static void literal(sqlite3 *db,const char *table,const char *column,const char *value)
{
    char q[256];
    assert(snprintf(q,sizeof(q),"UPDATE %s SET %s=%s;",table,column,value)>0);
    sql(db,q);
}
static void registry(sqlite3 *db,int64_t expected)
{
    R2CIRegistryOwner out={0};
    int rc=r2_ci_registry_read_tx(db,R2_EVIDENCE_LIFE_LOG,&out);
    assert(rc==(expected?1:-1));
    if(expected) assert(out.status==expected && out.owner==R2_EVIDENCE_LIFE_LOG && out.observation==INT64_MAX);
    else assert(!out.observation && !out.status && !out.owner);
}
static void revision(sqlite3 *db,const R2EvidenceKey *key,int status,int known,int valid)
{
    R2CIRevision out={0};
    int rc=r2_ci_revision_read_tx(db,key,&out);
    assert(rc==(valid?1:-1));
    if(valid) assert((int)out.status==status && (int)out.known==known && out.observation==INT64_MAX &&
        out.revision==(known?INT64_MAX-1:0) && out.key.id==key->id);
    else assert(!out.key.id && !out.observation && !out.revision);
}
static void job(sqlite3 *db,int state)
{
    R2CIJob out={0};
    int rc=r2_ci_job_read_using_tx(db,1,identity,NULL,&out);
    assert(rc==(state?1:-1));
    if(state) assert(out.id==1 && (int)out.state==state && out.input.key.owner==R2_EVIDENCE_LIFE_LOG &&
        out.attempt==INT64_MAX && out.input.observation==INT64_MAX && out.episode==(state==5?7:0));
    else assert(!out.id && !out.state && !out.attempt);
}
int main(int argc,char **argv)
{
    assert(argc==3);
    const int64_t wrap=INT64_C(4294967296);
    const char *types[]={"NULL","1.0","'1'","x'01'"};
    const char *probe="ci_owner_probe",*rev="ci_source_revision",*queue="ci_job";
    unsigned probes=0,revisions=0,jobs=0;
    R2EvidenceKey key={.owner=R2_EVIDENCE_LIFE_LOG,.id=9};memset(key.generation.bytes,0x71,16);
    for(int journal=0;journal<2;journal++) {
        sqlite3 *db=NULL;assert(sqlite3_open(argv[journal+1],&db)==SQLITE_OK);
        sql(db,journal?"PRAGMA journal_mode=WAL;":"PRAGMA journal_mode=DELETE;");journal_mode(db,journal);
        sql(db,"CREATE TABLE ci_owner_probe(owner INTEGER PRIMARY KEY,observation,status,generation);"
            "INSERT INTO ci_owner_probe VALUES(2,9223372036854775807,1,x'71717171717171717171717171717171');"
            "CREATE TABLE ci_source_revision(generation,owner,native_id,observation,revision,status,known,format,digest);"
            "INSERT INTO ci_source_revision VALUES(x'71717171717171717171717171717171',2,9,9223372036854775807,9223372036854775806,1,1,1,zeroblob(32));"
            "CREATE TABLE ci_job(id INTEGER PRIMARY KEY,generation,owner,native_id,revision,digest,observation,method,state,attempt,episode);"
            "INSERT INTO ci_job VALUES(1,x'71717171717171717171717171717171',2,9,9223372036854775806,zeroblob(32),9223372036854775807,1,1,9223372036854775807,NULL);");
        for(int state=0;state<=7;state++) {
            int valid=state==1 || state==3 || state==5 || state==6;
            for(int alias=-1;alias<=1;alias++) {
                sql(db,"BEGIN IMMEDIATE;");integer(db,probe,"status",state+alias*wrap);
                registry(db,valid && !alias?state:0);finish(db);probes++;
            }
        }
        for(size_t i=0;i<sizeof(types)/sizeof(*types);i++) {
            sql(db,"BEGIN IMMEDIATE;");literal(db,probe,"status",types[i]);registry(db,0);finish(db);probes++;
        }
        for(int state=1;state<=6;state++) for(int known=0;known<=2;known++) {
            int valid=(state!=1 || known==1) && (state!=2 || known==2);
            sql(db,"BEGIN IMMEDIATE;");integer(db,rev,"status",state);integer(db,rev,"known",known);
            integer(db,rev,"revision",known?INT64_MAX-1:0);literal(db,rev,"digest",known==1?"zeroblob(32)":"NULL");
            revision(db,&key,state,known,valid);revisions++;
            for(int alias=-1;alias<=1;alias+=2) {
                integer(db,rev,"status",state+alias*wrap);revision(db,&key,state,known,0);revisions++;
                integer(db,rev,"status",state);integer(db,rev,"known",known+alias*wrap);
                revision(db,&key,state,known,0);revisions++;integer(db,rev,"known",known);
            }
            finish(db);
        }
        for(size_t i=0;i<sizeof(types)/sizeof(*types);i++) for(int col=0;col<2;col++) {
            sql(db,"BEGIN IMMEDIATE;");literal(db,rev,col?"known":"status",types[i]);
            revision(db,&key,1,1,0);finish(db);revisions++;
        }
        for(int state=0;state<=6;state++) for(int alias=-1;alias<=1;alias++) {
            sql(db,"BEGIN IMMEDIATE;");integer(db,queue,"state",state+alias*wrap);
            literal(db,queue,"episode",state==5?"7":"NULL");
            job(db,!alias && state>=1 && state<=5?state:0);finish(db);jobs++;
        }
        for(int owner=0;owner<=8;owner++) for(int alias=-1;alias<=1;alias++) {
            sql(db,"BEGIN IMMEDIATE;");integer(db,queue,"owner",owner+alias*wrap);
            job(db,!alias && owner==2?1:0);finish(db);jobs++;
        }
        for(size_t i=0;i<sizeof(types)/sizeof(*types);i++) for(int col=0;col<2;col++) {
            sql(db,"BEGIN IMMEDIATE;");literal(db,queue,col?"owner":"state",types[i]);
            job(db,0);finish(db);jobs++;
        }
        assert(sqlite3_close(db)==SQLITE_OK);
    }
    printf("Persisted enums: %u registry, %u revision, %u job checks; %u/%u passed\n",
        probes,revisions,jobs,probes+revisions+jobs,probes+revisions+jobs);
    return 0;
}
