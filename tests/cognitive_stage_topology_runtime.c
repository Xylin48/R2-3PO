#define _POSIX_C_SOURCE 200809L
#include "r2_ci_extended_stage_schema.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* CI-22 schema-level boundary experiment, not a production layout adapter.
 * Both roles use the actual extended stage initializer. The synthetic BLOBs
 * exercise SQL identity and mutation fences, not the manifest wire codec. */
static void sql(sqlite3 *db,const char *statement)
{
    assert(sqlite3_exec(db,statement,NULL,NULL,NULL)==SQLITE_OK);
}

static int64_t scalar(sqlite3 *db,const char *statement)
{
    int64_t n=-1;
    assert(!r2_ci_scalar(db,statement,&n));
    return n;
}

static sqlite3 *open_stage(const char *path)
{
    sqlite3 *db=NULL;
    assert(sqlite3_open(path,&db)==SQLITE_OK);
    sql(db,"PRAGMA foreign_keys=ON;");
    assert(!r2_ci_extended_stage_init(db));
    return db;
}

static void insert_header(sqlite3 *db)
{
    sql(db,"INSERT INTO main.ci_extended_manifest_v1(id,header) VALUES(zeroblob(32),X'01');");
}

static int64_t manifest_count(sqlite3 *db)
{
    return scalar(db,"SELECT count(*) FROM main.ci_extended_manifest_v1;");
}

static int64_t epoch(sqlite3 *db)
{
    return scalar(db,"SELECT serial FROM main.ci_extended_stage_epoch_v1 WHERE manifest=zeroblob(32);");
}

/* Refuse the last group of schema statements. The first groups have
 * already run, but the entire initializer must roll back together. */
static int deny_final_trigger(void *ctx,int action,const char *first,const char *second,
    const char *schema,const char *source)
{
    (void)second;(void)schema;(void)source;
    if(action==SQLITE_CREATE_TRIGGER && first &&
        !strcmp(first,"ci_extended_verify_header_d")) {
        ++*(int *)ctx;
        return SQLITE_DENY;
    }
    return SQLITE_OK;
}

static void atomic_initialization(void)
{
    sqlite3 *db=NULL;
    int denied=0;
    assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    sql(db,"PRAGMA foreign_keys=ON;");
    assert(sqlite3_set_authorizer(db,deny_final_trigger,&denied)==SQLITE_OK);
    assert(r2_ci_extended_stage_init(db)==-1 && denied==1 && sqlite3_get_autocommit(db));
    assert(sqlite3_set_authorizer(db,NULL,NULL)==SQLITE_OK);
    assert(scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE name NOT GLOB 'sqlite_*';")==0);
    assert(!r2_ci_extended_stage_init(db));
    insert_header(db);
    assert(manifest_count(db)==1 && epoch(db)==1);
    /* Simulate an older established schema without the last additive
       trigger. IF NOT EXISTS skips an existing trigger without invoking
       SQLITE_CREATE_TRIGGER, so the missing trigger is the fault point. */
    sql(db,"DROP TRIGGER main.ci_extended_verify_header_d;");
    denied=0;
    assert(sqlite3_set_authorizer(db,deny_final_trigger,&denied)==SQLITE_OK);
    assert(r2_ci_extended_stage_init(db)==-1 && denied==1 && sqlite3_get_autocommit(db));
    assert(sqlite3_set_authorizer(db,NULL,NULL)==SQLITE_OK);
    assert(manifest_count(db)==1 && epoch(db)==1);
    assert(scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_extended_verify_header_d';")==0);
    assert(!r2_ci_extended_stage_init(db));
    assert(scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_extended_verify_header_d';")==1);
    assert(manifest_count(db)==1 && epoch(db)==1);
    assert(sqlite3_close(db)==SQLITE_OK);
}

int main(void)
{
    atomic_initialization();
    sqlite3 *work=open_stage(":memory:"),*index=open_stage(":memory:");
    insert_header(work);
    assert(manifest_count(work)==1 && manifest_count(index)==0);
    assert(epoch(work)==1);
    insert_header(index); /* independent destination publication */
    assert(epoch(index)==1);
    sql(work,"UPDATE main.ci_extended_manifest_v1 SET header=X'02' WHERE id=zeroblob(32);");
    assert(epoch(work)==3 && epoch(index)==1);
    assert(scalar(index,"SELECT header=X'01' FROM main.ci_extended_manifest_v1;")==1);
    assert(sqlite3_close(work)==SQLITE_OK && sqlite3_close(index)==SQLITE_OK);

    char path[]="/tmp/r2-ci-stage-topology-XXXXXX";
    int fd=mkstemp(path);
    assert(fd>=0 && close(fd)==0);
    work=open_stage(path);
    index=open_stage(path);
    assert(work!=index && manifest_count(work)==0 && manifest_count(index)==0);
    insert_header(work);
    /* Merely opening two handles on one file has collapsed the explicit
       destination handoff, despite both successful schema initializers. */
    assert(manifest_count(index)==1 && epoch(index)==1);
    sql(work,"UPDATE main.ci_extended_manifest_v1 SET header=X'02' WHERE id=zeroblob(32);");
    assert(epoch(index)==3);
    assert(scalar(index,"SELECT header=X'02' FROM main.ci_extended_manifest_v1;")==1);
    assert(sqlite3_close(work)==SQLITE_OK && sqlite3_close(index)==SQLITE_OK);
    index=open_stage(path);
    assert(manifest_count(index)==1 && epoch(index)==3);
    assert(sqlite3_close(index)==SQLITE_OK);
    assert(unlink(path)==0);
    return 0;
}
