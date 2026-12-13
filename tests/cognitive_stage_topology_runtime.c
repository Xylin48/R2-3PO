#define _POSIX_C_SOURCE 200809L
#include "r2_ci_stage_pair_experiment.h"
#include "r2_ci_extended_link_schema.h"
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

static void named_header(sqlite3 *db,R2CIStageNames role)
{
    sqlite3_stmt *st=NULL;
    assert(r2_ci_stage_sql_prepare(db,role,R2_CI_STAGE_SQL_BEGIN,&st)==SQLITE_OK);
    assert(sqlite3_bind_zeroblob(st,1,32)==SQLITE_OK);
    assert(sqlite3_bind_blob(st,2,"a",1,SQLITE_STATIC)==SQLITE_OK);
    assert(sqlite3_step(st)==SQLITE_DONE);
    assert(sqlite3_finalize(st)==SQLITE_OK);
}

static int named_frame(sqlite3 *db,R2CIStageNames role)
{
    sqlite3_stmt *st=NULL;
    assert(r2_ci_stage_sql_prepare(db,role,R2_CI_STAGE_SQL_INSERT_TX,&st)==SQLITE_OK);
    assert(sqlite3_bind_zeroblob(st,1,32)==SQLITE_OK);
    assert(sqlite3_bind_int(st,2,1)==SQLITE_OK);
    assert(sqlite3_bind_int(st,3,2)==SQLITE_OK);
    assert(sqlite3_bind_int(st,8,1)==SQLITE_OK);
    assert(sqlite3_bind_blob(st,9,"b",1,SQLITE_STATIC)==SQLITE_OK);
    int rc=sqlite3_step(st);
    assert(sqlite3_finalize(st)==rc || rc==SQLITE_DONE);
    return rc;
}

static int deny_pair_index(void *ctx,int action,const char *first,const char *second,
    const char *schema,const char *source)
{
    (void)second;(void)schema;(void)source;
    if(action==SQLITE_CREATE_TRIGGER && first &&
        !strcmp(first,"r2i_ci_extended_verify_header_d")) {
        ++*(int *)ctx;return SQLITE_DENY;
    }
    return SQLITE_OK;
}

static void named_pair(void)
{
    R2CIStagePairIdentity id={0};
    id.workspace.bytes[0]=1;id.queue.bytes[0]=2;
    id.target.bytes[0]=3;id.journal.bytes[0]=4;
    char path[]="/tmp/r2-ci-stage-pair-XXXXXX";
    int fd=mkstemp(path);
    assert(fd>=0 && close(fd)==0);
    sqlite3 *w=NULL,*i=NULL;
    assert(sqlite3_open(path,&w)==SQLITE_OK);
    int denied=0;
    assert(sqlite3_set_authorizer(w,deny_pair_index,&denied)==SQLITE_OK);
    assert(r2_ci_stage_pair_create(w,&id)==-1 && denied==1 && sqlite3_get_autocommit(w));
    assert(sqlite3_set_authorizer(w,NULL,NULL)==SQLITE_OK);
    assert(!scalar(w,"SELECT count(*) FROM main.sqlite_schema;"));
    assert(!scalar(w,"PRAGMA main.application_id;"));
    assert(!r2_ci_stage_pair_create(w,&id));
    assert(!r2_ci_stage_pair_validate(w,&id));
    assert(r2_ci_stage_pair_create(w,&id)==-1);
    assert(sqlite3_open(path,&i)==SQLITE_OK);
    sql(i,"PRAGMA foreign_keys=ON;");
    assert(!r2_ci_stage_pair_validate(i,&id));
    for(int n=0;n<R2_CI_STAGE_SQL_COUNT;n++) {
        sqlite3_stmt *st=NULL;
        assert(r2_ci_stage_sql_prepare(w,R2_CI_STAGE_NAMES_WORKSPACE,(R2CIStageQuery)n,&st)==SQLITE_OK);
        assert(sqlite3_finalize(st)==SQLITE_OK);
        assert(r2_ci_stage_sql_prepare(i,R2_CI_STAGE_NAMES_INDEX,(R2CIStageQuery)n,&st)==SQLITE_OK);
        assert(sqlite3_finalize(st)==SQLITE_OK);
    }
    sqlite3_stmt *invalid=NULL;
    assert(r2_ci_stage_sql_prepare(w,(R2CIStageNames)99,R2_CI_STAGE_SQL_LOAD,&invalid)==SQLITE_MISUSE && !invalid);
    assert(r2_ci_stage_sql_prepare(w,R2_CI_STAGE_NAMES_LEGACY,R2_CI_STAGE_SQL_LOAD,&invalid)!=SQLITE_OK && !invalid);
    named_header(w,R2_CI_STAGE_NAMES_WORKSPACE);
    assert(named_frame(w,R2_CI_STAGE_NAMES_WORKSPACE)==SQLITE_DONE);
    assert(named_frame(i,R2_CI_STAGE_NAMES_INDEX)==SQLITE_CONSTRAINT);
    assert(!scalar(i,"SELECT count(*) FROM r2i_ci_extended_manifest_v1;"));
    named_header(i,R2_CI_STAGE_NAMES_INDEX);
    assert(named_frame(i,R2_CI_STAGE_NAMES_INDEX)==SQLITE_DONE);
    sql(w,"INSERT INTO r2w_ci_extended_verify_v1 VALUES(zeroblob(32),1,X'01',zeroblob(32),1);"
          "INSERT INTO r2i_ci_extended_verify_v1 VALUES(zeroblob(32),1,X'01',zeroblob(32),1);");
    sql(w,"UPDATE r2w_ci_extended_frame_v1 SET payload=X'02' WHERE position=1;");
    assert(!scalar(w,"SELECT count(*) FROM r2w_ci_extended_verify_v1;"));
    assert(scalar(i,"SELECT count(*) FROM r2i_ci_extended_verify_v1;")==1);
    assert(scalar(w,"SELECT serial FROM r2w_ci_extended_stage_epoch_v1;")==4);
    assert(scalar(i,"SELECT serial FROM r2i_ci_extended_stage_epoch_v1;")==2);
    assert(scalar(i,"SELECT payload=X'62' FROM r2i_ci_extended_frame_v1;")==1);
    sql(w,"BEGIN IMMEDIATE;");
    assert(sqlite3_exec(i,"BEGIN IMMEDIATE;",NULL,NULL,NULL)==SQLITE_BUSY);
    sql(w,"ROLLBACK;");
    assert(sqlite3_close(w)==SQLITE_OK && sqlite3_close(i)==SQLITE_OK);
    assert(sqlite3_open_v2(path,&w,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);
    assert(!r2_ci_stage_pair_validate(w,&id));
    R2CIStagePairIdentity wrong=id;
    wrong.target.bytes[0]=9;
    assert(r2_ci_stage_pair_validate(w,&wrong)==-1);
    assert(scalar(w,"SELECT serial FROM r2w_ci_extended_stage_epoch_v1;")==4);
    assert(scalar(w,"SELECT serial FROM r2i_ci_extended_stage_epoch_v1;")==2);
    assert(sqlite3_close(w)==SQLITE_OK);
    assert(sqlite3_open(path,&w)==SQLITE_OK);
    sql(w,"DROP TRIGGER r2i_ci_extended_verify_header_d;");
    assert(r2_ci_stage_pair_validate(w,&id)==-1);
    assert(r2_ci_stage_pair_create(w,&id)==-1);
    assert(!scalar(w,"SELECT count(*) FROM sqlite_schema WHERE name='r2i_ci_extended_verify_header_d';"));
    assert(sqlite3_close(w)==SQLITE_OK && unlink(path)==0);
}

/* Minimal parent tables isolate actual link DDL from the full scheduler.
 * This does not enroll the stage-pair file in the production runtime. */
static void link_role_boundaries(void)
{
    sqlite3 *db=NULL;
    assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    sql(db,"PRAGMA foreign_keys=ON; BEGIN IMMEDIATE;");
    assert(!r2_ci_extended_stage_schema_tx(db,R2_CI_STAGE_NAMES_WORKSPACE));
    assert(!r2_ci_extended_stage_schema_tx(db,R2_CI_STAGE_NAMES_INDEX));
    sql(db,"CREATE TABLE ci_candidate(id INTEGER PRIMARY KEY);"
           "CREATE TABLE ci_concept_reasoning(id INTEGER PRIMARY KEY);"
           "INSERT INTO ci_candidate VALUES(1); INSERT INTO ci_concept_reasoning VALUES(1);");
    assert(r2_ci_extended_decision_schema(db,R2_CI_STAGE_NAMES_INDEX)==-1);
    assert(r2_ci_extended_result_schema(db,R2_CI_STAGE_NAMES_WORKSPACE)==-1);
    assert(r2_ci_extended_observation_schema(db,R2_CI_STAGE_NAMES_WORKSPACE)==-1);
    assert(!r2_ci_extended_decision_schema(db,R2_CI_STAGE_NAMES_WORKSPACE));
    assert(!r2_ci_extended_result_schema(db,R2_CI_STAGE_NAMES_INDEX));
    assert(!r2_ci_extended_observation_schema(db,R2_CI_STAGE_NAMES_INDEX));
    sql(db,"COMMIT;");
    named_header(db,R2_CI_STAGE_NAMES_WORKSPACE);
    sql(db,"INSERT INTO r2w_ci_extended_frame_v1(manifest,position,kind,source_ref,generation,owner,native_id,payload)"
           "VALUES(zeroblob(32),1,1,1,zeroblob(16),1,1,X'01');");
    sql(db,"INSERT INTO ci_extended_decision_v1(workspace,receipt,manifest,seal,note,operation)"
           "VALUES(zeroblob(16),1,zeroblob(32),zeroblob(32),'decision',zeroblob(32));");
    const char *result="INSERT INTO ci_extended_result_v1(candidate,workspace,receipt,thread,version,manifest,seal,operation,note,slots)"
        "VALUES(1,zeroblob(16),1,1,1,zeroblob(32),zeroblob(32),zeroblob(32),'result',X'01');";
    const char *observation="INSERT INTO ci_extended_delivery_source_v1 VALUES(zeroblob(32),1,1,1,zeroblob(32));";
    assert(sqlite3_exec(db,result,NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    assert(sqlite3_exec(db,observation,NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    named_header(db,R2_CI_STAGE_NAMES_INDEX);
    assert(named_frame(db,R2_CI_STAGE_NAMES_INDEX)==SQLITE_DONE);
    /* The workspace source frame cannot satisfy an index synthesis frame. */
    assert(sqlite3_exec(db,observation,NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    assert(!scalar(db,"SELECT count(*) FROM ci_extended_delivery_epoch_v1;"));
    sql(db,"DELETE FROM r2i_ci_extended_frame_v1;"
           "INSERT INTO r2i_ci_extended_frame_v1(manifest,position,kind,source_ref,generation,owner,native_id,payload)"
           "VALUES(zeroblob(32),1,1,1,zeroblob(16),1,1,X'02');");
    sql(db,observation);
    assert(scalar(db,"SELECT serial FROM ci_extended_delivery_epoch_v1;")==1);
    sql(db,result);
    sql(db,"INSERT INTO ci_extended_delivery_proof_v1 VALUES(zeroblob(32),1,1,zeroblob(32),zeroblob(32));");
    assert(sqlite3_exec(db,"UPDATE ci_extended_delivery_source_v1 SET observation=2;",NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    assert(sqlite3_exec(db,"DELETE FROM ci_extended_delivery_source_v1;",NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    assert(sqlite3_exec(db,"INSERT OR REPLACE INTO ci_extended_delivery_source_v1 VALUES(zeroblob(32),1,2,1,zeroblob(32));",
        NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    assert(scalar(db,"SELECT observation FROM ci_extended_delivery_source_v1;")==1);
    assert(scalar(db,"SELECT serial FROM ci_extended_delivery_epoch_v1;")==1);
    assert(sqlite3_exec(db,"DELETE FROM ci_extended_delivery_proof_v1;",NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    sql(db,"INSERT INTO ci_concept_reasoning VALUES(2);"
           "INSERT INTO r2i_ci_extended_manifest_v1(id,header) VALUES(X'0100000000000000000000000000000000000000000000000000000000000000',X'01');");
    assert(sqlite3_exec(db,"INSERT INTO ci_extended_decision_v1(workspace,receipt,manifest,seal,note,operation)"
           "VALUES(zeroblob(16),2,X'0100000000000000000000000000000000000000000000000000000000000000',zeroblob(32),'wrong role',zeroblob(32));",
           NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    assert(!scalar(db,"SELECT count(*) FROM pragma_foreign_key_check;"));
    assert(!scalar(db,"SELECT count(*) FROM sqlite_schema WHERE name='ci_extended_manifest_v1';"));
    assert(sqlite3_close(db)==SQLITE_OK);
}

int main(void)
{
    link_role_boundaries();
    named_pair();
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
