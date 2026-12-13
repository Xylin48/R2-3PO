#ifndef R2_CI_RUNTIME_H
#define R2_CI_RUNTIME_H
#include "r2_ci_turn_feed.h"
#include "r2_ci_reasoning_receipt.h"
#include "r2_ci_formation_result.h"
#include "r2_ci_history_scan.h"
#include "r2_ci_history_reduce.h"
#include "r2_ci_audit_epoch.h"

/* Explicit preparation of the minimum derived stores required by recurrent
 * coordination. This is not startup enrollment, path discovery, a scheduler,
 * or a new owner. Caller supplies distinct, writable, serialized connections
 * and chooses quotas; no source owner connection is accepted. */
typedef enum {
    R2_CI_PREPARE_OK=0,
    R2_CI_PREPARE_ARGUMENT,
    R2_CI_PREPARE_PREFLIGHT,
    R2_CI_PREPARE_INDEX,
    R2_CI_PREPARE_QUEUE,
    R2_CI_PREPARE_WORKSPACE,
    R2_CI_PREPARE_BINDING
} R2CIPrepare;

static inline int r2_ci_runtime_classify_store(sqlite3 *db,int64_t expected,int64_t version,int *existing)
{
    int64_t id=0,v=0,n=0;
    *existing=0;
    if(!db || !sqlite3_get_autocommit(db) || sqlite3_db_readonly(db,"main")<0 ||
        r2_ci_scalar(db,"PRAGMA main.application_id;",&id) ||
        r2_ci_scalar(db,"PRAGMA main.user_version;",&v)) return -1;
    if(id==expected && v==version) {*existing=1;return 0;}
    if(id || v || r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE name NOT GLOB 'sqlite_*';",&n) || n) return -1;
    return 0;
}

static inline int r2_ci_runtime_store_kind(sqlite3 *db,int64_t expected,int64_t version,int *existing)
{
    return !db || sqlite3_db_readonly(db,"main")!=0?-1:
        r2_ci_runtime_classify_store(db,expected,version,existing);
}

/* If a prior workspace already has a delivery cursor or durable threads,
 * they cannot be attached to a different index by a fresh initialization.
 * This preflight is for explicit preparation, not a foreground tick. */
static inline int r2_ci_runtime_workspace_target(sqlite3 *work,sqlite3 *index,int index_exists,size_t active_count)
{
    int64_t has_delivery=0,has_threads=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_delivery' COLLATE NOCASE;",&has_delivery) ||
        r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_thread' COLLATE NOCASE;",&has_threads)) return -1;
    /* An activation-only workspace predates an explicit index binding.
     * Preserve it for reconciliation instead of guessing its index. */
    if(!has_delivery && active_count) return -1;
    if(!has_delivery && !has_threads) return 0;
    if(has_delivery) {
        R2CIDelivery d={0};R2EvidenceGeneration target={0},journal={0};
        if(!index_exists || r2_ci_delivery_cursor_tx(work,&d) ||
            r2_ci_consolidation_token(index,&target) || r2_ci_delivery_token(index,&journal) ||
            memcmp(d.target.bytes,target.bytes,16) || memcmp(d.journal.bytes,journal.bytes,16)) return -1;
    }
    if(!has_threads) return 0;
    int64_t n=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.ci_thread;",&n)) return -1;
    if(!n) return 0;
    R2EvidenceGeneration target={0};
    if(!index_exists || r2_ci_consolidation_token(index,&target)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT 1 FROM main.ci_thread WHERE target IS NOT ?1 LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* A surviving queue-bound scan or formation result proves that a
 * blank queue would replace an established identity. An index left
 * partially initialized before any queue-backed work can still finish
 * first-time preparation. Older schemas may lack these tables. */
static inline int r2_ci_runtime_queue_history(sqlite3 *index)
{
    static const struct {
        const char *schema;
        const char *history;
    } stores[]={
        {"SELECT EXISTS(SELECT 1 FROM main.sqlite_schema WHERE name='ci_turn_scan_queue' COLLATE NOCASE);",
         "SELECT EXISTS(SELECT 1 FROM main.ci_turn_scan_queue);"},
        {"SELECT EXISTS(SELECT 1 FROM main.sqlite_schema WHERE name='ci_formation_result' COLLATE NOCASE);",
         "SELECT EXISTS(SELECT 1 FROM main.ci_formation_result);"}
    };
    for(size_t i=0;i<sizeof(stores)/sizeof(stores[0]);i++) {
        int64_t exists=0,history=0;
        if(r2_ci_scalar(index,stores[i].schema,&exists) ||
            (exists && r2_ci_scalar(index,stores[i].history,&history))) return -1;
        if(history) return 1;
    }
    return 0;
}

/* Read-only-compatible preflight. Connection-local foreign key settings
 * are necessary for the existing readers, not a source/schema mutation.
 * Absent files can be represented by disposable empty in-memory handles. */
static inline R2CIPrepare r2_ci_runtime_preflight(sqlite3 *work,sqlite3 *queue,
    sqlite3 *index,const size_t quota[R2_CI_WORKSPACE_CLASSES])
{
    R2CIWorkspace policy={0};
    if(!work || !queue || !index || work==queue || work==index || queue==index ||
        r2_ci_workspace_setup(&policy,quota)) return R2_CI_PREPARE_ARGUMENT;
    int we=0,qe=0,ie=0;
    if(r2_ci_runtime_classify_store(work,R2_CI_WORKSPACE_APPLICATION_ID,1,&we) ||
        r2_ci_runtime_classify_store(queue,R2_CI_QUEUE_APP_ID,1,&qe) ||
        r2_ci_runtime_classify_store(index,R2_CI_APPLICATION_ID,R2_CI_SCHEMA_VERSION,&ie)) return R2_CI_PREPARE_PREFLIGHT;
    /* SQLite foreign-key enforcement is per connection. A reopened index
     * must restore it before its existing token/schema readers can work. */
    if(sqlite3_exec(index,"PRAGMA foreign_keys=ON;",NULL,NULL,NULL)!=SQLITE_OK ||
        (ie && !r2_ci_schema_ready(index))) return R2_CI_PREPARE_PREFLIGHT;
    if(sqlite3_exec(work,"PRAGMA foreign_keys=ON;",NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_exec(queue,"PRAGMA foreign_keys=ON;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARE_PREFLIGHT;
    if(we) {
        R2CIWorkspace old={0};
        if(r2_ci_workspace_load(work,&old) || memcmp(old.quota,policy.quota,sizeof(old.quota)) ||
            r2_ci_runtime_workspace_target(work,index,ie,old.count)) return R2_CI_PREPARE_PREFLIGHT;
    }
    if(ie && !qe && r2_ci_runtime_queue_history(index)!=0) return R2_CI_PREPARE_PREFLIGHT;
    if(qe) {
        R2EvidenceGeneration q={0},target={0},actual={0};
        if(!ie || r2_ci_queue_token(queue,&q,&target) ||
            r2_ci_consolidation_token(index,&actual) || memcmp(target.bytes,actual.bytes,16))
            return R2_CI_PREPARE_PREFLIGHT;
    }
    return R2_CI_PREPARE_OK;
}

/* Repeat preflight on the final writable handles. Initializer transactions
 * remain independent; a rejected preflight never creates schema. */
static inline R2CIPrepare r2_ci_runtime_prepare(R2CIRecurrent *out,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    const size_t quota[R2_CI_WORKSPACE_CLASSES])
{
    if(!out) return R2_CI_PREPARE_ARGUMENT;
    *out=(R2CIRecurrent){0};
    R2CIPrepare check=r2_ci_runtime_preflight(work,queue,index,quota);
    if(check!=R2_CI_PREPARE_OK) return check;
    if(sqlite3_db_readonly(work,"main")!=0 || sqlite3_db_readonly(queue,"main")!=0 ||
        sqlite3_db_readonly(index,"main")!=0) return R2_CI_PREPARE_PREFLIGHT;
    if(r2_ci_init(index) || r2_ci_revision_init(index) || r2_ci_registry_init(index) ||
        r2_ci_consolidation_init(index) || r2_ci_delivery_init(index) ||
        r2_ci_turn_scan_init(index) || r2_ci_turn_feed_init(index) ||
        r2_ci_relation_init(index) || r2_ci_assoc_init(index) || r2_ci_candidate_init(index) || r2_ci_formation_index_init(index) ||
        r2_ci_history_reduce_init(index) || r2_ci_inventory_init(index) || r2_ci_inventory_native_init(index) || r2_ci_audit_index_init(index) || r2_ci_basis_init(index) || r2_ci_knowledge_result_init(index) ||
        r2_ci_extended_stage_init(index) || r2_ci_extended_result_init(index) || r2_ci_extended_observation_init(index)) return R2_CI_PREPARE_INDEX;
    if(r2_ci_queue_init(queue,index) || r2_ci_formation_queue_init(queue)) return R2_CI_PREPARE_QUEUE;
    if(r2_ci_workspace_db_init(work,quota) || r2_ci_thread_init(work) ||
        r2_ci_thread_reconcile_init(work) || r2_ci_delivery_workspace_init(work,index) ||
        r2_ci_trigger_init(work) || r2_ci_trigger_scan_init(work) ||
        r2_ci_concept_thread_init(work) || r2_ci_reasoning_init(work) || r2_ci_audit_workspace_init(work) ||
        r2_ci_extended_stage_init(work) || r2_ci_extended_decision_init(work) || r2_ci_history_scan_init(work)) return R2_CI_PREPARE_WORKSPACE;
    if(r2_ci_recurrent_init(out,work,queue,index)) return R2_CI_PREPARE_BINDING;
    return R2_CI_PREPARE_OK;
}
#endif
