#ifndef R2_CI_HISTORY_EPOCH_H
#define R2_CI_HISTORY_EPOCH_H
#include "r2_ci_candidate.h"

/* A whole-history observed review spans bounded index transactions.
 * Fence it with a durable semantic-change serial, not the observation
 * counter: identical rereads must not invalidate a long reduction.
 * This is deliberately conservative across candidates. It tracks
 * committed index changes, not unobserved native edits. Old writers
 * still execute the additive SQLite triggers. */
static inline int r2_ci_history_epoch_read_tx(sqlite3 *db,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!db || sqlite3_get_autocommit(db) ||
        r2_ci_scalar(db,"SELECT serial FROM main.ci_history_epoch WHERE id=1;",out) || *out<=0) return -1;
    return 0;
}
static inline int r2_ci_history_epoch_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_history_epoch("
        "id INTEGER PRIMARY KEY CHECK(id=1),"
        "serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0));"
        "INSERT INTO main.ci_history_epoch(id,serial) VALUES(1,1) ON CONFLICT(id) DO NOTHING;"
        /* Index-only metadata. No native source tables touched. */
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_revision_insert AFTER INSERT ON ci_source_revision "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_revision_delete AFTER DELETE ON ci_source_revision "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_revision_update AFTER UPDATE ON ci_source_revision "
        "WHEN new.generation IS NOT old.generation OR new.owner IS NOT old.owner OR new.native_id IS NOT old.native_id "
        "OR new.revision IS NOT old.revision OR new.status IS NOT old.status OR new.known IS NOT old.known "
        "OR new.format IS NOT old.format OR new.digest IS NOT old.digest "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_owner_insert AFTER INSERT ON ci_owner_probe "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_owner_delete AFTER DELETE ON ci_owner_probe "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_owner_update AFTER UPDATE ON ci_owner_probe "
        "WHEN new.owner IS NOT old.owner OR new.status IS NOT old.status OR new.generation IS NOT old.generation "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_evidence_insert AFTER INSERT ON ci_candidate_evidence "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_evidence_delete AFTER DELETE ON ci_candidate_evidence "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_evidence_update AFTER UPDATE ON ci_candidate_evidence "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_candidate_update AFTER UPDATE ON ci_candidate "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_candidate_delete AFTER DELETE ON ci_candidate "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_ref_update AFTER UPDATE ON ci_ref "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_ref_delete AFTER DELETE ON ci_ref "
        "BEGIN UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1; END;",
        NULL,NULL,NULL)==SQLITE_OK;
    int64_t serial=0;
    if(ok) ok=!r2_ci_history_epoch_read_tx(db,&serial);
    return r2_ci_finish(db,ok);
}
#endif
