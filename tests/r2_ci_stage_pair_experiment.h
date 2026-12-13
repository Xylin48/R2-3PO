#ifndef R2_CI_STAGE_PAIR_EXPERIMENT_H
#define R2_CI_STAGE_PAIR_EXPERIMENT_H
#include "r2_ci_stage_sql.h"

/* CI-22 research only. This physical file contains two independent stage
 * schemas, not the complete cognitive workspace, queue or index. The
 * queue token is lineage, not a claim that its tables are implemented.
 * The distinct application ID deliberately prevents normal enrollment. */
#define R2_CI_STAGE_PAIR_APPLICATION_ID 1379029831
#define R2_CI_STAGE_PAIR_VERSION 1
typedef struct {
    R2EvidenceGeneration workspace,queue,target,journal;
} R2CIStagePairIdentity;

static inline int r2_ci_stage_pair_valid_identity(const R2CIStagePairIdentity *id)
{
    return id && r2_evidence_generation_valid(&id->workspace) &&
        r2_evidence_generation_valid(&id->queue) &&
        r2_evidence_generation_valid(&id->target) &&
        r2_evidence_generation_valid(&id->journal);
}

static inline int r2_ci_stage_pair_meta_matches(sqlite3 *db,const R2CIStagePairIdentity *id)
{
    int64_t app=0,version=0;
    if(!r2_ci_stage_pair_valid_identity(id) ||
        r2_ci_scalar(db,"PRAGMA main.application_id;",&app) ||
        r2_ci_scalar(db,"PRAGMA main.user_version;",&version) ||
        app!=R2_CI_STAGE_PAIR_APPLICATION_ID || version!=R2_CI_STAGE_PAIR_VERSION) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT id,work_version,index_version,workspace,queue,target,journal "
        "FROM main.r2_stage_pair_identity_v1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW;
    for(int i=0;ok && i<3;i++)
        ok=sqlite3_column_type(st,i)==SQLITE_INTEGER && sqlite3_column_int64(st,i)==1;
    const R2EvidenceGeneration *tokens[]={&id->workspace,&id->queue,&id->target,&id->journal};
    for(int i=0;ok && i<4;i++) {
        const void *p=sqlite3_column_blob(st,i+3);
        ok=sqlite3_column_type(st,i+3)==SQLITE_BLOB && sqlite3_column_bytes(st,i+3)==16 &&
            p && !memcmp(p,tokens[i]->bytes,16);
    }
    if(ok) ok=sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}

/* One transaction creates both namespaces and their immutable expected
 * lineage. Existing databases (including a previous experiment) are never
 * reused or repaired here. Validation is a separate read-only operation. */
static inline int r2_ci_stage_pair_create(sqlite3 *db,const R2CIStagePairIdentity *id)
{
    if(!db || !r2_ci_stage_pair_valid_identity(id) || !sqlite3_get_autocommit(db) ||
        sqlite3_db_readonly(db,"main")!=0 ||
        sqlite3_exec(db,"PRAGMA foreign_keys=ON; BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t app=0,version=0,n=0,fk=0;
    int ok=!r2_ci_scalar(db,"PRAGMA main.application_id;",&app) && !app &&
        !r2_ci_scalar(db,"PRAGMA main.user_version;",&version) && !version &&
        !r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema;",&n) && !n &&
        !r2_ci_scalar(db,"PRAGMA foreign_keys;",&fk) && fk==1;
    if(ok) ok=!r2_ci_extended_stage_schema_tx(db,R2_CI_STAGE_NAMES_WORKSPACE) &&
        !r2_ci_extended_stage_schema_tx(db,R2_CI_STAGE_NAMES_INDEX);
    if(ok) ok=sqlite3_exec(db,
        "CREATE TABLE main.r2_stage_pair_identity_v1("
        "id INTEGER PRIMARY KEY CHECK(id=1),"
        "work_version INTEGER NOT NULL CHECK(work_version=1),"
        "index_version INTEGER NOT NULL CHECK(index_version=1),"
        "workspace BLOB NOT NULL CHECK(typeof(workspace)='blob' AND length(workspace)=16 AND workspace<>zeroblob(16)),"
        "queue BLOB NOT NULL CHECK(typeof(queue)='blob' AND length(queue)=16 AND queue<>zeroblob(16)),"
        "target BLOB NOT NULL CHECK(typeof(target)='blob' AND length(target)=16 AND target<>zeroblob(16)),"
        "journal BLOB NOT NULL CHECK(typeof(journal)='blob' AND length(journal)=16 AND journal<>zeroblob(16)));"
        "PRAGMA main.application_id=1379029831; PRAGMA main.user_version=1;",
        NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,"INSERT INTO main.r2_stage_pair_identity_v1 VALUES(1,1,1,?1,?2,?3,?4);",
        -1,&st,NULL):SQLITE_ERROR;
    const R2EvidenceGeneration *tokens[]={&id->workspace,&id->queue,&id->target,&id->journal};
    for(int i=0;rc==SQLITE_OK && i<4;i++)
        rc=sqlite3_bind_blob(st,i+1,tokens[i]->bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE &&
        sqlite3_changes(db)==1 && !r2_ci_stage_pair_meta_matches(db,id);
    return r2_ci_finish(db,ok);
}

/* Exact non-internal catalog comparison against the same initializer.
 * This is offline experimental validation, not a runtime hot-path check.
 * SQL constraints, trigger owners and definitions must all agree. */
static inline int r2_ci_stage_pair_catalog_matches(sqlite3 *db,sqlite3 *expected)
{
    static const char sql[]="SELECT type,name,tbl_name,sql FROM main.sqlite_schema "
        "WHERE name NOT GLOB 'sqlite_*' ORDER BY type,name;";
    sqlite3_stmt *a=NULL,*b=NULL;
    int ok=sqlite3_prepare_v2(db,sql,-1,&a,NULL)==SQLITE_OK &&
        sqlite3_prepare_v2(expected,sql,-1,&b,NULL)==SQLITE_OK;
    while(ok) {
        int ra=sqlite3_step(a),rb=sqlite3_step(b);
        if(ra==SQLITE_DONE && rb==SQLITE_DONE) break;
        if(ra!=SQLITE_ROW || rb!=SQLITE_ROW) {ok=0;break;}
        for(int i=0;ok && i<4;i++) {
            const unsigned char *pa=sqlite3_column_text(a,i),*pb=sqlite3_column_text(b,i);
            int na=sqlite3_column_bytes(a,i),nb=sqlite3_column_bytes(b,i);
            ok=sqlite3_column_type(a,i)==SQLITE_TEXT && sqlite3_column_type(b,i)==SQLITE_TEXT &&
                pa && pb && na==nb && !memcmp(pa,pb,(size_t)na);
        }
    }
    int fa=sqlite3_finalize(a),fb=sqlite3_finalize(b);
    return ok && fa==SQLITE_OK && fb==SQLITE_OK?0:-1;
}

static inline int r2_ci_stage_pair_validate(sqlite3 *db,const R2CIStagePairIdentity *id)
{
    if(!db || !r2_ci_stage_pair_valid_identity(id) || !sqlite3_get_autocommit(db)) return -1;
    sqlite3 *expected=NULL;
    if(sqlite3_open(":memory:",&expected)!=SQLITE_OK ||
        r2_ci_stage_pair_create(expected,id)) {
        if(expected) sqlite3_close(expected);
        return -1;
    }
    int result=-1;
    if(sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK) {
        int ok=!r2_ci_stage_pair_meta_matches(db,id) && !r2_ci_stage_pair_catalog_matches(db,expected);
        sqlite3_stmt *st=NULL;
        int rc=ok?sqlite3_prepare_v2(db,"PRAGMA main.foreign_key_check;",-1,&st,NULL):SQLITE_ERROR;
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
        result=r2_ci_finish(db,ok);
    }
    if(sqlite3_close(expected)!=SQLITE_OK) return -1;
    return result;
}
#endif
