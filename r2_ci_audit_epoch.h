#ifndef R2_CI_AUDIT_EPOCH_H
#define R2_CI_AUDIT_EPOCH_H
#include "r2_ci_extended_stage_schema.h"

/* Each guard lives in the same transaction as the data it protects.
 * The durable scanner also pins the canonical catalog/revision epoch.
 * Reading the audit receipt or writing its cursor changes neither guard. */
#define R2_CI_AUDIT_BUMP(KEY) \
    "INSERT INTO ci_extended_audit_epoch(scope,serial) VALUES(" KEY ",1) " \
    "ON CONFLICT(scope) DO UPDATE SET serial=serial+1;"
#define R2_CI_AUDIT_RECORD(TABLE,KEY) \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_audit_i AFTER INSERT ON " TABLE \
    " BEGIN " R2_CI_AUDIT_BUMP("new." KEY) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_audit_u AFTER UPDATE ON " TABLE \
    " BEGIN " R2_CI_AUDIT_BUMP("old." KEY) R2_CI_AUDIT_BUMP("new." KEY) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_audit_d AFTER DELETE ON " TABLE \
    " BEGIN " R2_CI_AUDIT_BUMP("old." KEY) " END;"
#define R2_CI_AUDIT_RECEIPT(ROW) \
    "INSERT INTO ci_extended_audit_epoch(scope,serial) SELECT thread,1 FROM (" \
    "SELECT thread FROM ci_extended_assessment WHERE receipt=" ROW \
    " UNION SELECT thread FROM ci_extended_synthesis WHERE receipt=" ROW ") WHERE 1 " \
    "ON CONFLICT(scope) DO UPDATE SET serial=serial+1;"
#define R2_CI_AUDIT_RECEIPT_TABLE(TABLE) \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_audit_i AFTER INSERT ON " TABLE \
    " BEGIN " R2_CI_AUDIT_RECEIPT("new.receipt") " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_audit_u AFTER UPDATE ON " TABLE \
    " BEGIN " R2_CI_AUDIT_RECEIPT("old.receipt") R2_CI_AUDIT_RECEIPT("new.receipt") " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_audit_d AFTER DELETE ON " TABLE \
    " BEGIN " R2_CI_AUDIT_RECEIPT("old.receipt") " END;"
/* Install separately from the older receipt triggers so upgrades
 * acquire deferral tracking without recreating existing triggers. */
#define R2_CI_AUDIT_DEFERRED(ROW) \
    "INSERT INTO ci_extended_audit_epoch(scope,serial) SELECT thread,1 " \
    "FROM ci_extended_deferred_v1 WHERE receipt=" ROW " " \
    "ON CONFLICT(scope) DO UPDATE SET serial=serial+1;"
#define R2_CI_AUDIT_DEFERRED_INPUT(TABLE,KEY) \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_deferred_audit_i AFTER INSERT ON " TABLE \
    " BEGIN " R2_CI_AUDIT_DEFERRED("new." KEY) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_deferred_audit_u AFTER UPDATE ON " TABLE \
    " BEGIN " R2_CI_AUDIT_DEFERRED("old." KEY) R2_CI_AUDIT_DEFERRED("new." KEY) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_deferred_audit_d AFTER DELETE ON " TABLE \
    " BEGIN " R2_CI_AUDIT_DEFERRED("old." KEY) " END;"
/* Replacement may displace a receipt owned by another thread.
 * Check the occupied receipt before SQLite resolves unique conflicts. */
#define R2_CI_AUDIT_RECEIPT_REPLACE(TABLE) \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_audit_replace_i BEFORE INSERT ON " TABLE \
    " BEGIN " R2_CI_AUDIT_RECEIPT_OWNER(TABLE) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_audit_replace_u BEFORE UPDATE OF receipt ON " TABLE \
    " WHEN new.receipt<>old.receipt BEGIN " R2_CI_AUDIT_RECEIPT_OWNER(TABLE) " END;"
#define R2_CI_AUDIT_RECEIPT_OWNER(TABLE) \
    "INSERT INTO ci_extended_audit_epoch(scope,serial) SELECT thread,1 FROM " TABLE \
    " WHERE receipt=new.receipt AND thread<>new.thread ON CONFLICT(scope) DO UPDATE SET serial=serial+1;"
#define R2_CI_AUDIT_REASONING_VERSION \
    "INSERT INTO ci_extended_audit_epoch(scope,serial) SELECT new.thread,1 WHERE EXISTS(" \
    "SELECT 1 FROM ci_concept_reasoning r WHERE r.thread=new.thread AND r.version=new.version AND (" \
    "EXISTS(SELECT 1 FROM ci_extended_assessment a WHERE a.receipt=r.id) OR " \
    "EXISTS(SELECT 1 FROM ci_extended_synthesis s WHERE s.receipt=r.id) OR " \
    "EXISTS(SELECT 1 FROM ci_extended_deferred_v1 d WHERE d.receipt=r.id))) " \
    "ON CONFLICT(scope) DO UPDATE SET serial=serial+1;"
#define R2_CI_AUDIT_EPOCH_TABLE \
    "CREATE TABLE IF NOT EXISTS main.ci_extended_audit_epoch(" \
    "scope INTEGER PRIMARY KEY CHECK(scope>=0)," \
    "serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0));"

static inline int r2_ci_audit_index_init(sqlite3 *index)
{
    if(!index || !sqlite3_get_autocommit(index) ||
        sqlite3_exec(index,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(index,R2_CI_AUDIT_EPOCH_TABLE
        R2_CI_AUDIT_RECORD("ci_inventory_source","candidate")
        "CREATE TRIGGER IF NOT EXISTS main.ci_ref_audit_i AFTER INSERT ON ci_ref "
        "WHEN EXISTS(SELECT 1 FROM ci_inventory_source WHERE source=new.id) "
        "BEGIN " R2_CI_AUDIT_BUMP("0") " END;"
        /* REPLACE can remove a different ID via the native key without
           running its delete trigger when recursive triggers are off. */
        "CREATE TRIGGER IF NOT EXISTS main.ci_ref_audit_replace_i BEFORE INSERT ON ci_ref "
        "WHEN EXISTS(SELECT 1 FROM ci_ref r JOIN ci_inventory_source s ON s.source=r.id "
        "WHERE r.generation=new.generation AND r.owner=new.owner AND r.native_id=new.native_id) "
        "BEGIN " R2_CI_AUDIT_BUMP("0") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_ref_audit_u AFTER UPDATE OF id,generation,owner,native_id ON ci_ref "
        "BEGIN " R2_CI_AUDIT_BUMP("0") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_ref_audit_d AFTER DELETE ON ci_ref "
        "BEGIN " R2_CI_AUDIT_BUMP("0") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_source_revision_audit_observation AFTER UPDATE OF observation ON ci_source_revision "
        "WHEN new.observation<old.observation BEGIN " R2_CI_AUDIT_BUMP("0") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_owner_probe_audit_observation AFTER UPDATE OF observation ON ci_owner_probe "
        "WHEN new.observation<old.observation BEGIN " R2_CI_AUDIT_BUMP("0") " END;",NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(index,ok);
}

/* Canonical membership is independent of receipt and rationale checks.
 * Separate lane epochs avoid invalidating a checked assessment prefix
 * whenever a deferral or an ordinary reasoning receipt is appended. */
#define R2_CI_ROOT_EPOCH_BUMP(KEY,LANE) \
    "INSERT INTO ci_extended_root_epoch_v1(thread,lane,serial) VALUES(" KEY "," LANE ",1) " \
    "ON CONFLICT(thread,lane) DO UPDATE SET serial=serial+1;"
#define R2_CI_ROOT_EPOCH_REPLACE(TABLE,LANE) \
    "INSERT INTO ci_extended_root_epoch_v1(thread,lane,serial) SELECT thread," LANE ",1 FROM " TABLE \
    " WHERE receipt=new.receipt AND thread<>new.thread ON CONFLICT(thread,lane) DO UPDATE SET serial=serial+1;"
#define R2_CI_ROOT_EPOCH_RECORD(TABLE,LANE,PASS) \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_root_epoch_i AFTER INSERT ON " TABLE \
    " BEGIN " R2_CI_ROOT_EPOCH_BUMP("new.thread",LANE) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_root_epoch_u AFTER UPDATE OF thread,ordinal,ref,generation,native_id,receipt," PASS " ON " TABLE \
    " BEGIN " R2_CI_ROOT_EPOCH_BUMP("old.thread",LANE) R2_CI_ROOT_EPOCH_BUMP("new.thread",LANE) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_root_epoch_d AFTER DELETE ON " TABLE \
    " BEGIN " R2_CI_ROOT_EPOCH_BUMP("old.thread",LANE) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_root_epoch_replace_i BEFORE INSERT ON " TABLE \
    " BEGIN " R2_CI_ROOT_EPOCH_REPLACE(TABLE,LANE) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_root_epoch_replace_u BEFORE UPDATE OF receipt ON " TABLE \
    " WHEN new.receipt<>old.receipt BEGIN " R2_CI_ROOT_EPOCH_REPLACE(TABLE,LANE) " END;"

/* Gap membership/observations are independently mutable. A reasoning
 * append must not force a rescan of an unchanged gap prefix. */
#define R2_CI_GAP_EPOCH_BUMP(KEY) \
    "INSERT INTO ci_extended_gap_epoch_v1(thread,serial) VALUES(" KEY ",1) " \
    "ON CONFLICT(thread) DO UPDATE SET serial=serial+1;"

static inline int r2_ci_audit_workspace_init(sqlite3 *work)
{
    if(!work || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,R2_CI_AUDIT_EPOCH_TABLE
        /* Only existing checkpoint/receipt changes can replace verified
         * attribution. Ordinary subsequent checkpoints are append-only. */
        "CREATE TRIGGER IF NOT EXISTS main.ci_concept_checkpoint_audit_i AFTER INSERT ON ci_concept_checkpoint "
        "WHEN EXISTS(SELECT 1 FROM ci_extended_session WHERE thread=new.thread AND start_version=new.version) "
        "OR EXISTS(SELECT 1 FROM ci_concept_reasoning WHERE thread=new.thread AND version=new.version) "
        "BEGIN " R2_CI_AUDIT_BUMP("new.thread") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_concept_checkpoint_audit_u AFTER UPDATE ON ci_concept_checkpoint "
        "BEGIN " R2_CI_AUDIT_BUMP("old.thread") R2_CI_AUDIT_BUMP("new.thread") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_concept_checkpoint_audit_d AFTER DELETE ON ci_concept_checkpoint "
        "BEGIN " R2_CI_AUDIT_BUMP("old.thread") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_concept_reasoning_audit_i AFTER INSERT ON ci_concept_reasoning "
        "BEGIN " R2_CI_AUDIT_RECEIPT("new.id") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_concept_reasoning_audit_u AFTER UPDATE ON ci_concept_reasoning "
        "BEGIN " R2_CI_AUDIT_RECEIPT("old.id") R2_CI_AUDIT_RECEIPT("new.id") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_concept_reasoning_audit_d BEFORE DELETE ON ci_concept_reasoning "
        "BEGIN " R2_CI_AUDIT_RECEIPT("old.id") " END;"
        R2_CI_AUDIT_RECORD("ci_extended_session","thread")
        R2_CI_AUDIT_RECORD("ci_extended_assessment","thread")
        R2_CI_AUDIT_RECORD("ci_extended_synthesis","thread")
        R2_CI_AUDIT_RECORD("ci_extended_gap","thread")
        R2_CI_AUDIT_RECEIPT_TABLE("ci_concept_reasoning_source")
        R2_CI_AUDIT_RECEIPT_TABLE("ci_concept_knowledge_intent")
        R2_CI_AUDIT_RECEIPT_TABLE("ci_cumulative_assessment")
        R2_CI_AUDIT_RECEIPT_TABLE("ci_cumulative_synthesis")
        R2_CI_AUDIT_RECORD("ci_extended_deferred_v1","thread")
        R2_CI_AUDIT_DEFERRED_INPUT("ci_concept_reasoning","id")
        R2_CI_AUDIT_DEFERRED_INPUT("ci_concept_reasoning_source","receipt")
        R2_CI_AUDIT_DEFERRED_INPUT("ci_concept_knowledge_intent","receipt")
        R2_CI_AUDIT_DEFERRED_INPUT("ci_cumulative_assessment","receipt")
        R2_CI_AUDIT_DEFERRED_INPUT("ci_cumulative_synthesis","receipt")
        R2_CI_AUDIT_DEFERRED_INPUT("ci_extended_assessment","receipt")
        R2_CI_AUDIT_DEFERRED_INPUT("ci_extended_synthesis","receipt")
        R2_CI_AUDIT_DEFERRED_INPUT("ci_extended_deferral_seal_v1","receipt")
        R2_CI_AUDIT_RECEIPT_REPLACE("ci_extended_assessment")
        R2_CI_AUDIT_RECEIPT_REPLACE("ci_extended_synthesis")
        R2_CI_AUDIT_RECEIPT_REPLACE("ci_extended_deferred_v1")
        "CREATE TRIGGER IF NOT EXISTS main.ci_concept_reasoning_audit_replace_i "
        "BEFORE INSERT ON ci_concept_reasoning BEGIN " R2_CI_AUDIT_REASONING_VERSION " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_concept_reasoning_audit_replace_u "
        "BEFORE UPDATE OF thread,version ON ci_concept_reasoning "
        "WHEN new.thread<>old.thread OR new.version<>old.version "
        "BEGIN " R2_CI_AUDIT_REASONING_VERSION " END;"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_audit_cursor("
        "thread INTEGER PRIMARY KEY REFERENCES ci_thread(id),"
        "seed BLOB NOT NULL CHECK(length(seed)=32),"
        "synthesis BLOB NOT NULL CHECK(length(synthesis)=32),"
        "work_epoch INTEGER NOT NULL,index_epoch INTEGER NOT NULL,identity_epoch INTEGER NOT NULL,"
        "work_schema INTEGER NOT NULL,index_schema INTEGER NOT NULL,"
        "catalog_after INTEGER NOT NULL CHECK(catalog_after>0),"
        "visited INTEGER NOT NULL CHECK(visited>0),"
        "assessed INTEGER NOT NULL CHECK(assessed BETWEEN 0 AND visited),"
        "through_count INTEGER NOT NULL CHECK(through_count BETWEEN 0 AND assessed),"
        "progress BLOB NOT NULL CHECK(typeof(progress)='blob' AND length(progress)=32));"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_root_epoch_v1("
        "thread INTEGER NOT NULL,lane INTEGER NOT NULL CHECK(lane IN(1,2)),"
        "serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0),"
        "PRIMARY KEY(thread,lane)) WITHOUT ROWID;"
        R2_CI_ROOT_EPOCH_RECORD("ci_extended_deferred_v1","1","review,fence")
        R2_CI_ROOT_EPOCH_RECORD("ci_extended_assessment","2","start_version")
        "CREATE TABLE IF NOT EXISTS main.ci_extended_root_cursor_v1("
        "thread INTEGER NOT NULL REFERENCES ci_thread(id),lane INTEGER NOT NULL CHECK(lane IN(1,2)),"
        "scope BLOB NOT NULL CHECK(length(scope)=32),epoch INTEGER NOT NULL CHECK(epoch>=0),"
        "observed INTEGER NOT NULL CHECK(observed>0),checked INTEGER NOT NULL CHECK(checked BETWEEN 1 AND observed),"
        "proof BLOB NOT NULL CHECK(typeof(proof)='blob' AND length(proof)=32),PRIMARY KEY(thread,lane)) WITHOUT ROWID;"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_progress_cache_v1("
        "thread INTEGER PRIMARY KEY REFERENCES ci_thread(id),"
        "scope BLOB NOT NULL CHECK(typeof(scope)='blob' AND length(scope)=32),"
        "epoch INTEGER NOT NULL CHECK(epoch>=0),version INTEGER NOT NULL CHECK(version>0),"
        "gaps INTEGER NOT NULL CHECK(gaps>=0),gap_fence INTEGER NOT NULL CHECK(gap_fence>=0),"
        "deferred INTEGER NOT NULL CHECK(deferred>=0),deferred_after INTEGER NOT NULL CHECK(deferred_after>=0),"
        "deferred_fence INTEGER NOT NULL CHECK(deferred_fence>=0),traversed_after INTEGER NOT NULL CHECK(traversed_after>0),"
        "proof BLOB NOT NULL CHECK(typeof(proof)='blob' AND length(proof)=32));"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_progress_rebuild_v1("
        "thread INTEGER PRIMARY KEY REFERENCES ci_thread(id),"
        "scope BLOB NOT NULL CHECK(typeof(scope)='blob' AND length(scope)=32),"
        "epoch INTEGER NOT NULL CHECK(epoch>=0),version INTEGER NOT NULL CHECK(version>0),"
        "phase INTEGER NOT NULL CHECK(phase IN(1,2)),"
        "gaps INTEGER NOT NULL CHECK(gaps>=0),gap_fence INTEGER NOT NULL CHECK(gap_fence>=0),"
        "deferred INTEGER NOT NULL CHECK(deferred>=0),deferred_after INTEGER NOT NULL CHECK(deferred_after>=0),"
        "deferred_fence INTEGER NOT NULL CHECK(deferred_fence>=0),traversed_after INTEGER NOT NULL CHECK(traversed_after>0),"
        "proof BLOB NOT NULL CHECK(typeof(proof)='blob' AND length(proof)=32));"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_rank_cursor_v1("
        "thread INTEGER PRIMARY KEY REFERENCES ci_thread(id),"
        "scope BLOB NOT NULL CHECK(length(scope)=32),"
        "after_ref INTEGER NOT NULL CHECK(after_ref>0),"
        "roots INTEGER NOT NULL CHECK(roots>=0 AND roots<=after_ref),"
        "proof BLOB NOT NULL CHECK(typeof(proof)='blob' AND length(proof)=32));"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_gap_epoch_v1("
        "thread INTEGER PRIMARY KEY CHECK(thread>0),"
        "serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0));"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_gap_epoch_i AFTER INSERT ON ci_extended_gap "
        "BEGIN " R2_CI_GAP_EPOCH_BUMP("new.thread") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_gap_epoch_u AFTER UPDATE ON ci_extended_gap "
        "BEGIN " R2_CI_GAP_EPOCH_BUMP("old.thread") R2_CI_GAP_EPOCH_BUMP("new.thread") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_gap_epoch_d AFTER DELETE ON ci_extended_gap "
        "BEGIN " R2_CI_GAP_EPOCH_BUMP("old.thread") " END;"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_gap_cursor_v1("
        "thread INTEGER PRIMARY KEY REFERENCES ci_thread(id),"
        "scope BLOB NOT NULL CHECK(typeof(scope)='blob' AND length(scope)=32),"
        "epoch INTEGER NOT NULL CHECK(epoch>=0),"
        "observed INTEGER NOT NULL CHECK(observed>0),"
        "checked INTEGER NOT NULL CHECK(checked BETWEEN 1 AND observed),"
        "proof BLOB NOT NULL CHECK(typeof(proof)='blob' AND length(proof)=32));",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(work,ok);
}

static inline int r2_ci_audit_epoch_named(sqlite3 *db,R2CIStageNames names,int64_t scope,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    const char *sql=names==R2_CI_STAGE_NAMES_LEGACY?
        "SELECT serial FROM main.ci_extended_audit_epoch WHERE scope=?1;":
        names==R2_CI_STAGE_NAMES_WORKSPACE?
        "SELECT serial FROM main.r2w_ci_extended_audit_epoch WHERE scope=?1;":
        names==R2_CI_STAGE_NAMES_INDEX?
        "SELECT serial FROM main.r2i_ci_extended_audit_epoch WHERE scope=?1;":NULL;
    if(!db || !sql) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,scope);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {
        *out=sqlite3_column_int64(st,0);
        rc=sqlite3_step(st);
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && *out>=0?0:-1;
}
static inline int r2_ci_audit_epoch(sqlite3 *db,int64_t scope,int64_t *out)
{return r2_ci_audit_epoch_named(db,R2_CI_STAGE_NAMES_LEGACY,scope,out);}

#undef R2_CI_GAP_EPOCH_BUMP
#undef R2_CI_ROOT_EPOCH_RECORD
#undef R2_CI_ROOT_EPOCH_REPLACE
#undef R2_CI_ROOT_EPOCH_BUMP
#undef R2_CI_AUDIT_BUMP
#undef R2_CI_AUDIT_RECORD
#undef R2_CI_AUDIT_RECEIPT
#undef R2_CI_AUDIT_RECEIPT_TABLE
#undef R2_CI_AUDIT_EPOCH_TABLE
#undef R2_CI_AUDIT_DEFERRED
#undef R2_CI_AUDIT_DEFERRED_INPUT
#undef R2_CI_AUDIT_REASONING_VERSION
#undef R2_CI_AUDIT_RECEIPT_REPLACE
#undef R2_CI_AUDIT_RECEIPT_OWNER
#endif
