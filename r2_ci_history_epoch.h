#ifndef R2_CI_HISTORY_EPOCH_H
#define R2_CI_HISTORY_EPOCH_H
#include "r2_ci_candidate.h"

/* A global serial allocator plus candidate-local last-change stamps.
 * Unrelated source changes do not restart an existing concept's long
 * reduction. An owner availability/generation change affecting the
 * supported lineage owners, or a reference identity rewrite, advances
 * a shared boundary. Identical rereads leave all relevant stamps alone.
 * Triggers execute for older writers as well. This is an observed index
 * boundary, not detection of unobserved native edits. */
#define R2_CI_EPOCH_BUMP "UPDATE ci_history_epoch SET serial=serial+1 WHERE id=1;"
#define R2_CI_EPOCH_SERIAL "(SELECT serial FROM ci_history_epoch WHERE id=1)"
#define R2_CI_EPOCH_BARRIER "UPDATE ci_history_epoch_barrier SET serial=" R2_CI_EPOCH_SERIAL " WHERE id=1;"
#define R2_CI_EPOCH_STAMP(ID) "INSERT INTO ci_history_candidate_epoch(candidate,serial) VALUES(" ID "," R2_CI_EPOCH_SERIAL ") " \
    "ON CONFLICT(candidate) DO UPDATE SET serial=excluded.serial;"
#define R2_CI_EPOCH_REF_KEY(ROW) "(generation=" ROW ".generation AND owner=" ROW ".owner AND native_id=" ROW ".native_id)"
#define R2_CI_EPOCH_REF(ROW) "(SELECT id FROM ci_ref WHERE " R2_CI_EPOCH_REF_KEY(ROW) ")"
#define R2_CI_EPOCH_REFS "(SELECT id FROM ci_ref WHERE " R2_CI_EPOCH_REF_KEY("old") " OR " R2_CI_EPOCH_REF_KEY("new") ")"
#define R2_CI_EPOCH_DEPENDENTS(REFS) \
    "INSERT INTO ci_history_candidate_epoch(candidate,serial) SELECT candidate," R2_CI_EPOCH_SERIAL " FROM (" \
    "SELECT candidate FROM ci_candidate_evidence WHERE evidence IN " REFS \
    " UNION SELECT candidate FROM ci_candidate_evidence WHERE root IN " REFS \
    ") WHERE 1 ON CONFLICT(candidate) DO UPDATE SET serial=excluded.serial;"

static inline int r2_ci_history_epoch_read_tx(sqlite3 *db,int64_t candidate,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!db || sqlite3_get_autocommit(db) || candidate<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT max(b.serial,coalesce(c.serial,0)) FROM main.ci_history_epoch_barrier b "
        "LEFT JOIN main.ci_history_candidate_epoch c ON c.candidate=?1 WHERE b.id=1;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t v=0;
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {
        v=sqlite3_column_int64(st,0);rc=sqlite3_step(st);
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || v<=0) return -1;
    *out=v;return 0;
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
        "CREATE TABLE IF NOT EXISTS main.ci_history_epoch_barrier("
        "id INTEGER PRIMARY KEY CHECK(id=1),serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0));"
        "INSERT INTO main.ci_history_epoch_barrier SELECT id,serial FROM main.ci_history_epoch WHERE id=1 ON CONFLICT(id) DO NOTHING;"
        "CREATE TABLE IF NOT EXISTS main.ci_history_candidate_epoch("
        "candidate INTEGER PRIMARY KEY CHECK(candidate>0),serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0));"
        /* Replace only the experimental global-only epoch triggers.
           Existing source and classification tables remain untouched. */
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_revision_insert;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_revision_delete;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_revision_update;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_owner_insert;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_owner_delete;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_owner_update;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_evidence_insert;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_evidence_delete;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_evidence_update;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_candidate_update;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_candidate_delete;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_ref_update;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_ref_delete;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_revision_insert AFTER INSERT ON ci_source_revision "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_DEPENDENTS(R2_CI_EPOCH_REF("new")) " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_revision_delete AFTER DELETE ON ci_source_revision "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_DEPENDENTS(R2_CI_EPOCH_REF("old")) " END;"
        "DROP TRIGGER IF EXISTS main.ci_hist_epoch_v2_revision_update;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v3_revision_update AFTER UPDATE ON ci_source_revision "
        "WHEN new.generation IS NOT old.generation OR new.owner IS NOT old.owner OR new.native_id IS NOT old.native_id "
        "OR new.revision IS NOT old.revision OR new.status IS NOT old.status OR new.known IS NOT old.known "
        "OR new.format IS NOT old.format OR new.digest IS NOT old.digest "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_DEPENDENTS(R2_CI_EPOCH_REFS) " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_owner_insert AFTER INSERT ON ci_owner_probe WHEN new.owner IN(2,5) "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_BARRIER " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_owner_delete AFTER DELETE ON ci_owner_probe WHEN old.owner IN(2,5) "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_BARRIER " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_owner_update AFTER UPDATE ON ci_owner_probe "
        "WHEN (new.owner IN(2,5) OR old.owner IN(2,5)) AND "
        "(new.owner IS NOT old.owner OR new.status IS NOT old.status OR new.generation IS NOT old.generation) "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_BARRIER " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_evidence_insert AFTER INSERT ON ci_candidate_evidence "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_STAMP("new.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_evidence_delete AFTER DELETE ON ci_candidate_evidence "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_STAMP("old.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_evidence_update AFTER UPDATE ON ci_candidate_evidence "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_STAMP("old.candidate") R2_CI_EPOCH_STAMP("new.candidate") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_candidate_update AFTER UPDATE ON ci_candidate "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_STAMP("old.id") R2_CI_EPOCH_STAMP("new.id") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_candidate_delete AFTER DELETE ON ci_candidate "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_STAMP("old.id") " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_ref_update AFTER UPDATE ON ci_ref "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_BARRIER " END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_hist_epoch_v2_ref_delete AFTER DELETE ON ci_ref "
        "BEGIN " R2_CI_EPOCH_BUMP R2_CI_EPOCH_BARRIER " END;",
        NULL,NULL,NULL)==SQLITE_OK;
    int64_t epoch=0;
    if(ok) ok=!r2_ci_history_epoch_read_tx(db,1,&epoch);
    return r2_ci_finish(db,ok);
}
#undef R2_CI_EPOCH_DEPENDENTS
#undef R2_CI_EPOCH_REF_KEY
#undef R2_CI_EPOCH_REFS
#undef R2_CI_EPOCH_REF
#undef R2_CI_EPOCH_STAMP
#undef R2_CI_EPOCH_BARRIER
#undef R2_CI_EPOCH_SERIAL
#undef R2_CI_EPOCH_BUMP
#endif
