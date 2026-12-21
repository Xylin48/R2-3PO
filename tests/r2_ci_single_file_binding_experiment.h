#ifndef R2_CI_SINGLE_FILE_BINDING_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_BINDING_EXPERIMENT_H
#include "r2_ci_runtime.h"
#include <openssl/evp.h>

/* CI-22 detached format only. Never use this as a replacement for the
 * production scheduler's physical readiness, source ownership or leases.
 * Expected hashes come from the sealed-source assembly report, not from
 * the candidate database being inspected. */
#define R2_CI_SINGLE_FILE_APP_ID 1379025735
#define R2_CI_SINGLE_FILE_VERSION 1
typedef struct {
    R2CICoordinator lineage;
    unsigned char source_manifest[32],catalog[32];
    unsigned char source_schema[3][32]; /* workspace, queue, index */
} R2CISingleFileExpected;

static inline int r2_ci_single_file_catalog_hash(sqlite3 *db,unsigned char out[32])
{
    static const char tag[]="R2-CI-layout-catalog-v1";
    static const char runtime_set[]="ci_runtime_set_v1";
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        EVP_DigestUpdate(ctx,tag,sizeof(tag)-1)==1;
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,
        "SELECT type,name,tbl_name,sql FROM main.sqlite_schema "
        "WHERE name NOT GLOB 'sqlite_*' ORDER BY type,name;",-1,&st,NULL):SQLITE_ERROR;
    size_t runtime_set_count=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        for(int i=0;ok && i<4;i++) {
            if(sqlite3_column_type(st,i)!=SQLITE_TEXT) {ok=0;break;}
            const unsigned char *p=sqlite3_column_text(st,i);
            int n=sqlite3_column_bytes(st,i);
            unsigned char length[8]={0};
            uint64_t value=(uint64_t)n;
            for(int j=7;j>=0;j--) {length[j]=(unsigned char)value;value>>=8;}
            ok=p && n>=0 && EVP_DigestUpdate(ctx,length,sizeof(length))==1 &&
                EVP_DigestUpdate(ctx,p,(size_t)n)==1;
            if(ok && i==1 && n==(int)sizeof(runtime_set)-1 &&
                !sqlite3_stricmp((const char *)p,runtime_set)) runtime_set_count++;
        }
        if(!ok) break;
    }
    unsigned int bytes=0;
    ok=sqlite3_finalize(st)==SQLITE_OK && ok && rc==SQLITE_DONE && runtime_set_count==1 &&
        EVP_DigestFinal_ex(ctx,out,&bytes)==1 && bytes==32;
    EVP_MD_CTX_free(ctx);
    return ok?0:-1;
}

static inline int r2_ci_single_file_blob_equal(sqlite3_stmt *st,int col,
    const unsigned char *expected,size_t length)
{
    if(sqlite3_column_type(st,col)!=SQLITE_BLOB ||
        sqlite3_column_bytes(st,col)!=(int)length) return 0;
    const void *p=sqlite3_column_blob(st,col);
    return p && !memcmp(p,expected,length);
}

static inline int r2_ci_single_file_layout_meta_tx(sqlite3 *db,const R2CISingleFileExpected *expected)
{
    if(!db || !expected || sqlite3_get_autocommit(db)) return -1;
    int64_t app=0,version=0,fk=0,other=0;
    if(r2_ci_scalar(db,"PRAGMA main.application_id;",&app) ||
        r2_ci_scalar(db,"PRAGMA main.user_version;",&version) ||
        r2_ci_scalar(db,"PRAGMA foreign_keys;",&fk) ||
        app!=R2_CI_SINGLE_FILE_APP_ID || version!=R2_CI_SINGLE_FILE_VERSION || fk!=1 ||
        r2_ci_scalar(db,"SELECT count(*) FROM pragma_database_list WHERE name NOT IN('main','temp');",&other) || other ||
        r2_ci_scalar(db,"SELECT count(*) FROM temp.sqlite_schema;",&other) || other) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT id,manifest,catalog FROM main.r2_ci_layout_source_v1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER &&
        sqlite3_column_int64(st,0)==1 &&
        r2_ci_single_file_blob_equal(st,1,expected->source_manifest,32) &&
        r2_ci_single_file_blob_equal(st,2,expected->catalog,32);
    if(ok) ok=sqlite3_step(st)==SQLITE_DONE;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    static const char *const roles[]={"workspace","queue","index"};
    static const int apps[]={R2_CI_WORKSPACE_APPLICATION_ID,R2_CI_QUEUE_APP_ID,R2_CI_APPLICATION_ID};
    unsigned found=0;
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        "SELECT role,application_id,user_version,source_schema FROM main.r2_ci_layout_roles_v1;",-1,&st,NULL);
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        const unsigned char *name=sqlite3_column_text(st,0);
        int n=sqlite3_column_bytes(st,0),role=-1;
        if(sqlite3_column_type(st,0)==SQLITE_TEXT && name)
            for(int i=0;i<3;i++)
                if(n==(int)strlen(roles[i]) && !memcmp(name,roles[i],(size_t)n)) role=i;
        if(role<0 || (found&(1u<<role)) ||
            sqlite3_column_type(st,1)!=SQLITE_INTEGER || sqlite3_column_int64(st,1)!=apps[role] ||
            sqlite3_column_type(st,2)!=SQLITE_INTEGER || sqlite3_column_int64(st,2)!=1 ||
            !r2_ci_single_file_blob_equal(st,3,expected->source_schema[role],32)) {
            rc=SQLITE_ERROR;break;
        }
        found|=1u<<role;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || found!=7) return -1;
    unsigned char actual[32];
    return !r2_ci_single_file_catalog_hash(db,actual) && !memcmp(actual,expected->catalog,32)?0:-1;
}

/* Validate all logical roles in a caller-owned snapshot. This is not a
 * physical enrollment operation. No transaction is opened or committed
 * here; the caller must retain the same snapshot until the action ends. */
static inline int r2_ci_single_file_binding_tx(sqlite3 *db,const R2CISingleFileExpected *expected,
    R2CICoordinator *out,R2CIWorkspace *snapshot)
{
    if(snapshot) *snapshot=(R2CIWorkspace){0};
    if(!out) return -1;
    *out=(R2CICoordinator){0};
    if(!db || !expected || sqlite3_get_autocommit(db)) return -1;
    R2CIWorkspace w={0};R2CIDelivery delivery={0};
    R2CICoordinator binding={.next_lane=R2_CI_LANE_DELIVERY},witness={0};
    R2EvidenceGeneration qtarget={0};
    int ok=!r2_ci_single_file_layout_meta_tx(db,expected) &&
        !r2_ci_workspace_load_tx(db,&w) && !r2_ci_delivery_cursor_tx(db,&delivery) &&
        !r2_ci_queue_token_row(db,&binding.queue,&qtarget) &&
        !r2_ci_consolidation_token_row(db,&binding.target) &&
        !r2_ci_delivery_token(db,&binding.journal) &&
        r2_ci_runtime_set_read_required(db,&witness)==1;
    if(ok) {
        binding.workspace=w.store;
        ok=r2_ci_coordinator_same(&binding,&witness) &&
            r2_ci_coordinator_same(&binding,&expected->lineage) &&
            !memcmp(qtarget.bytes,binding.target.bytes,16) &&
            !memcmp(delivery.target.bytes,binding.target.bytes,16) &&
            !memcmp(delivery.journal.bytes,binding.journal.bytes,16);
    }
    if(!ok) return -1;
    *out=binding;
    if(snapshot) *snapshot=w;
    return 0;
}


/* Return only after the read transaction commits. A failed binding never
 * publishes partial role identity or leaves an owned transaction open. */
static inline int r2_ci_single_file_binding_snapshot(sqlite3 *db,const R2CISingleFileExpected *expected,
    R2CICoordinator *out,R2CIWorkspace *snapshot)
{
    if(snapshot) *snapshot=(R2CIWorkspace){0};
    if(!out) return -1;
    *out=(R2CICoordinator){0};
    if(!db || !expected || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CICoordinator binding={0};R2CIWorkspace workspace={0};
    int ok=!r2_ci_single_file_binding_tx(db,expected,&binding,snapshot?&workspace:NULL);
    if(r2_ci_finish(db,ok)) return -1;
    *out=binding;
    if(snapshot) *snapshot=workspace;
    return 0;
}

/* Full logical identity is checked inside the caller's transaction.
 * An experimental queue operation cannot substitute a legacy readiness
 * check, use identity rows in isolation, or silently switch layout. */
static inline int r2_ci_single_file_queue_identity(sqlite3 *db,const void *context,
    R2EvidenceGeneration *queue,R2EvidenceGeneration *target)
{
    if(!queue || !target) return -1;
    *queue=(R2EvidenceGeneration){0};*target=(R2EvidenceGeneration){0};
    R2CICoordinator actual={0};
    if(r2_ci_single_file_binding_tx(db,context,&actual,NULL)) return -1;
    *queue=actual.queue;*target=actual.target;
    return 0;
}
#endif
