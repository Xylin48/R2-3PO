/* Exercise the production C reference statements on the caller's actual
 * SQLite transaction. Load only into a disposable split fixture. */
#include <sqlite3ext.h>
SQLITE_EXTENSION_INIT1
#include "r2_ci_episode_sqlite.h"

static int ref_key(sqlite3_context *context,sqlite3_value **values,R2EvidenceKey *key)
{
    if (sqlite3_value_type(values[0]) != SQLITE_BLOB ||
            sqlite3_value_bytes(values[0]) != R2_EVIDENCE_GENERATION_BYTES ||
            sqlite3_value_type(values[1]) != SQLITE_INTEGER ||
            sqlite3_value_type(values[2]) != SQLITE_INTEGER) {
        sqlite3_result_error(context,"invalid reference arguments",-1);
        return 0;
    }
    memcpy(key->generation.bytes,sqlite3_value_blob(values[0]),R2_EVIDENCE_GENERATION_BYTES);
    int64_t owner = sqlite3_value_int64(values[1]);
    if (owner < R2_EVIDENCE_MEMORY || owner > R2_EVIDENCE_ACTIVITY) {
        sqlite3_result_error(context,"invalid reference owner",-1);
        return 0;
    }
    key->owner = (R2EvidenceOwner)owner;
    key->id = sqlite3_value_int64(values[2]);
    return 1;
}

static void reference_read(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    R2EvidenceKey key = {0};
    if (!ref_key(context,values,&key)) return;
    int64_t ref = 0;
    int result = r2_ci_ref_read_tx(sqlite3_context_db_handle(context),&key,&ref);
    if (result == 1) sqlite3_result_int64(context,ref);
    else if (result == 0) sqlite3_result_null(context);
    else sqlite3_result_error(context,"reference lookup failed",-1);
}

static void reference_allocate(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    R2EvidenceKey key = {0};
    if (!ref_key(context,values,&key)) return;
    int64_t ref = 0;
    if (r2_ci_ref(sqlite3_context_db_handle(context),&key,&ref) == 0)
        sqlite3_result_int64(context,ref);
    else sqlite3_result_error(context,"reference allocation failed",-1);
}

int sqlite3_extension_init(sqlite3 *db,char **error,const sqlite3_api_routines *api)
{
    (void)error;
    SQLITE_EXTENSION_INIT2(api);
    int rc = sqlite3_create_function(db,"r2_fixture_reference_read",3,SQLITE_UTF8|SQLITE_DIRECTONLY,
        NULL,reference_read,NULL,NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_create_function(db,"r2_fixture_reference_allocate",3,SQLITE_UTF8|SQLITE_DIRECTONLY,
            NULL,reference_allocate,NULL,NULL);
    return rc;
}
