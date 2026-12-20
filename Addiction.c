#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "Addiction.h"
#include "r2_diary.h"
#include "Log.h"

#include <pthread.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define ADDICTION_DB_PATH R2_HOME "/r2_addictions.db"
#define ADDICTION_TEXT_MAX 2048
#define ADDICTION_FOOD_TARGET_MAX 4096

static sqlite3 *addiction_db = NULL;
static pthread_mutex_t addiction_lock = PTHREAD_MUTEX_INITIALIZER;

static int valid_target(const char *s)
{
    return s && *s && strlen(s) <= 256;
}

static int addiction_column_exists(const char *table, const char *column)
{
    char sql[256];
    int n = snprintf(sql, sizeof(sql), "PRAGMA table_info(%s)", table);
    if (n < 0 || (size_t)n >= sizeof(sql)) return -1;
    sqlite3_stmt *st = NULL;
    int found = 0;
    int rc = sqlite3_prepare_v2(addiction_db, sql, -1, &st, NULL);
    if (rc == SQLITE_OK) {
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            const unsigned char *name = sqlite3_column_text(st, 1);
            if (!name) { rc = SQLITE_NOMEM; break; }
            if (!strcasecmp((const char *)name, column)) found = 1;
        }
    }
    if (st) sqlite3_finalize(st);
    return rc == SQLITE_DONE ? found : -1;
}
static int addiction_ensure_column(const char *table, const char *column,
                                   const char *definition)
{
    int exists = addiction_column_exists(table, column);
    if (exists < 0) return SQLITE_ERROR;
    if (exists) return SQLITE_OK;
    char sql[512];
    int n = snprintf(sql, sizeof(sql), "ALTER TABLE %s ADD COLUMN %s %s;",
                     table, column, definition);
    if (n < 0 || (size_t)n >= sizeof(sql)) return SQLITE_TOOBIG;
    return sqlite3_exec(addiction_db, sql, NULL, NULL, NULL);
}

static int migrate_addiction_schema(void)
{
    static const char *const columns[][3] = {
        {"addiction_targets","target_type","TEXT NOT NULL DEFAULT 'activity'"},
        {"addiction_targets","enjoyment","INTEGER NOT NULL DEFAULT 50"},
        {"addiction_targets","status","TEXT NOT NULL DEFAULT 'inactive'"},
        {"addiction_targets","first_seen","INTEGER NOT NULL DEFAULT 0"},
        {"addiction_targets","last_chosen","INTEGER"},
        {"addiction_targets","updated_at","INTEGER NOT NULL DEFAULT 0"},
        {"addiction_events","target","TEXT NOT NULL DEFAULT ''"},
        {"addiction_events","event_kind","TEXT NOT NULL DEFAULT 'choice'"},
        {"addiction_events","enjoyment","INTEGER NOT NULL DEFAULT 50"},
        {"addiction_events","source","TEXT NOT NULL DEFAULT 'unknown'"},
        {"addiction_events","details","TEXT NOT NULL DEFAULT ''"},
        {"addiction_events","occurred_at","INTEGER NOT NULL DEFAULT 0"},
        {"addiction_events","reality_food_key","TEXT"},
        {"addiction_events","reality_food_score","INTEGER"}
    };
    for (size_t i = 0; i < sizeof(columns) / sizeof(columns[0]); ++i) {
        if (addiction_ensure_column(columns[i][0], columns[i][1],
                                    columns[i][2]) != SQLITE_OK) {
            fprintf(stderr, "[R2 Addiction] Could not migrate %s.%s: %s\n",
                    columns[i][0], columns[i][1], sqlite3_errmsg(addiction_db));
            return -1;
        }
    }
    return sqlite3_exec(addiction_db,
        "CREATE INDEX IF NOT EXISTS addiction_events_target_time "
        "ON addiction_events(target,occurred_at);"
        "CREATE UNIQUE INDEX IF NOT EXISTS addiction_events_reality_food_key "
        "ON addiction_events(reality_food_key) WHERE reality_food_key IS NOT NULL;"
        "PRAGMA user_version=1;",
        NULL, NULL, NULL) == SQLITE_OK ? 0 : -1;
}

static int ensure_db_locked(void)
{
    if (addiction_db) return 0;
    if (sqlite3_open_v2(ADDICTION_DB_PATH, &addiction_db,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
            NULL) != SQLITE_OK) {
        fprintf(stderr, "[R2 Addiction] Cannot open %s: %s\n",
                ADDICTION_DB_PATH,
                addiction_db ? sqlite3_errmsg(addiction_db) : "unknown error");
        if (addiction_db) sqlite3_close(addiction_db);
        addiction_db = NULL;
        return -1;
    }
    if (sqlite3_busy_timeout(addiction_db, 5000) != SQLITE_OK ||
        sqlite3_exec(addiction_db,
            "PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; BEGIN IMMEDIATE;",
            NULL, NULL, NULL) != SQLITE_OK)
        goto schema_failed;
    if (sqlite3_exec(addiction_db,
        "CREATE TABLE IF NOT EXISTS addiction_targets ("
        " target TEXT PRIMARY KEY COLLATE NOCASE,"
        " target_type TEXT NOT NULL DEFAULT 'activity',"
        " enjoyment INTEGER NOT NULL DEFAULT 50 CHECK(enjoyment BETWEEN 0 AND 100),"
        " status TEXT NOT NULL DEFAULT 'inactive',"
        " first_seen INTEGER NOT NULL,"
        " last_chosen INTEGER,"
        " updated_at INTEGER NOT NULL);"
        "CREATE TABLE IF NOT EXISTS addiction_events ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " target TEXT NOT NULL COLLATE NOCASE,"
        " event_kind TEXT NOT NULL CHECK(event_kind IN ('choice','enjoyment')),"
        " enjoyment INTEGER NOT NULL CHECK(enjoyment BETWEEN 0 AND 100),"
        " source TEXT NOT NULL DEFAULT 'unknown',"
        " details TEXT NOT NULL DEFAULT '',"
        " occurred_at INTEGER NOT NULL);",
        NULL, NULL, NULL) != SQLITE_OK) {
        fprintf(stderr, "[R2 Addiction] Could not create schema: %s\n",
                sqlite3_errmsg(addiction_db));
        goto schema_failed;
    }
    if (migrate_addiction_schema() != 0 ||
        sqlite3_exec(addiction_db, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK)
        goto schema_failed;
    return 0;

schema_failed:
    if (!sqlite3_get_autocommit(addiction_db))
        (void)sqlite3_exec(addiction_db, "ROLLBACK;", NULL, NULL, NULL);
    sqlite3_close(addiction_db);
    addiction_db = NULL;
    return -1;
}

int r2_addiction_init(void)
{
    pthread_mutex_lock(&addiction_lock);
    int rc = ensure_db_locked();
    pthread_mutex_unlock(&addiction_lock);
    return rc;
}

void r2_addiction_shutdown(void)
{
    pthread_mutex_lock(&addiction_lock);
    if (addiction_db) {
        sqlite3_wal_checkpoint_v2(addiction_db, NULL, SQLITE_CHECKPOINT_PASSIVE, NULL, NULL);
        sqlite3_close(addiction_db);
        addiction_db = NULL;
    }
    pthread_mutex_unlock(&addiction_lock);
}

static int upsert_target_locked(const char *target, const char *target_type,
                                int enjoyment, sqlite3_int64 occurred_at,
                                sqlite3_int64 now)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(addiction_db,
        "INSERT INTO addiction_targets(target,target_type,enjoyment,status,first_seen,last_chosen,updated_at)"
        " VALUES(?,?,?,'inactive',?,NULL,?)"
        " ON CONFLICT(target) DO UPDATE SET target_type=excluded.target_type,"
        " enjoyment=excluded.enjoyment,updated_at=excluded.updated_at,"
        " first_seen=CASE WHEN excluded.first_seen>0 AND "
        " (addiction_targets.first_seen<=0 OR excluded.first_seen<addiction_targets.first_seen)"
        " THEN excluded.first_seen ELSE addiction_targets.first_seen END",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, target, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, target_type && *target_type ? target_type : "activity", -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 3, enjoyment);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 4, occurred_at);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 5, now);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (st) sqlite3_finalize(st);
    return rc == SQLITE_DONE && sqlite3_changes(addiction_db) == 1 ? 0 : -1;
}

/* Evaluate a current label from a single observation time. A dormant
 * label remains dormant until a new choice or qualifying frequency changes it.
 * A report must not persist or invent a historical status transition. */
static const char *addiction_status_at(const char *previous, int enjoyment,
                                       int count, int days, sqlite3_int64 last,
                                       sqlite3_int64 now)
{
    if (count >= 8 && days >= 3 && enjoyment >= 75)
        return "active";
    if (count >= 4 && days >= 2 && enjoyment >= 60)
        return "emerging";
    if (previous && (!strcasecmp(previous, "active") ||
                     !strcasecmp(previous, "dormant")) &&
        last > 0 && last < now - 7 * 86400)
        return "dormant";
    return "inactive";
}

static int update_status_locked(const char *target, const char *target_type,
                                sqlite3_int64 now, int *changed, char *old_status, size_t old_cap,
                                char *new_status, size_t new_cap,
                                int *choice_count_out, int *distinct_days_out,
                                int *enjoyment_out)
{
    sqlite3_stmt *st = NULL;
    sqlite3_int64 last = 0;
    char previous[32] = "inactive";
    int enjoyment = 50, count = 0, days = 0;
    int rc = sqlite3_prepare_v2(addiction_db,
        "SELECT status,enjoyment,COALESCE(last_chosen,0) FROM addiction_targets WHERE target=? COLLATE NOCASE",
        -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(st, 1, target, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) {
            int step_rc = sqlite3_step(st);
            if (step_rc == SQLITE_ROW) {
                const unsigned char *v = sqlite3_column_text(st, 0);
                if (v) snprintf(previous, sizeof(previous), "%s", (const char *)v);
                enjoyment = sqlite3_column_int(st, 1);
                last = sqlite3_column_int64(st, 2);
            } else rc = step_rc == SQLITE_DONE ? SQLITE_NOTFOUND : step_rc;
        }
    }
    if (st) sqlite3_finalize(st);
    if (rc != SQLITE_OK) return -1;

    st = NULL;
    rc = sqlite3_prepare_v2(addiction_db,
        "SELECT COUNT(*),COUNT(DISTINCT date(occurred_at,'unixepoch','localtime')) "
        "FROM addiction_events WHERE target=? COLLATE NOCASE AND event_kind='choice'"
        " AND occurred_at>0 AND occurred_at>=? AND occurred_at<=?",
        -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(st, 1, target, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, now - 14 * 86400);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 3, now);
        if (rc == SQLITE_OK) {
            int step_rc = sqlite3_step(st);
            if (step_rc == SQLITE_ROW) {
                count = sqlite3_column_int(st, 0);
                days = sqlite3_column_int(st, 1);
            } else rc = step_rc == SQLITE_DONE ? SQLITE_ERROR : step_rc;
        }
    }
    if (st) sqlite3_finalize(st);
    if (rc != SQLITE_OK) return -1;

    const char *next = addiction_status_at(previous, enjoyment, count, days, last, now);

    if (old_status && old_cap) snprintf(old_status, old_cap, "%s", previous);
    if (new_status && new_cap) snprintf(new_status, new_cap, "%s", next);
    if (changed) *changed = strcasecmp(previous, next) != 0;
    if (choice_count_out) *choice_count_out = count;
    if (distinct_days_out) *distinct_days_out = days;
    if (enjoyment_out) *enjoyment_out = enjoyment;

    st = NULL;
    rc = sqlite3_prepare_v2(addiction_db,
        "UPDATE addiction_targets SET status=?,target_type=?,updated_at=? WHERE target=? COLLATE NOCASE",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, next, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, target_type && *target_type ? target_type : "activity", -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 3, now);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 4, target, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(addiction_db) != 1)
        rc = SQLITE_NOTFOUND;
    if (st) sqlite3_finalize(st);
    return rc == SQLITE_DONE ? 0 : -1;
}

static void log_status_change(const char *target, const char *old_status,
                              const char *new_status, int count, int days,
                              int enjoyment, const char *source)
{
    if (!strcasecmp(old_status, new_status)) return;
    char summary[ADDICTION_FOOD_TARGET_MAX + 512], details[ADDICTION_FOOD_TARGET_MAX + 1400];
    snprintf(summary, sizeof(summary),
        "R2's modeled relationship with %s changed from %s to %s.",
        target, old_status, new_status);
    snprintf(details, sizeof(details),
        "target=%s; old_status=%s; new_status=%s; voluntary_choices_last_14_days=%d; distinct_choice_days=%d; current_enjoyment=%d/100; source=%s. This is a behavior-derived simulation label, not a clinical diagnosis.",
        target, old_status, new_status, count, days, enjoyment,
        source && *source ? source : "unknown");
    if (r2_log_is_initialized())
        (void)r2_log_event_with_memory(R2_LOG_WORLD, "addiction_status_changed",
            summary, details, "Addiction.c", 1);
}

/* Caller owns the native transaction. A retained key acknowledges exactly
 * one event; matching a target or time alone is not a receipt. */
static int food_receipt_locked(const char *key, const char *target,
                               const char *kind, int score, const char *source,
                               const char *details, sqlite3_int64 occurred_at,
                               int original_score)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(addiction_db,
        "SELECT target=?2 COLLATE BINARY AND event_kind=?3 AND enjoyment=?4 "
        "AND source=?5 COLLATE BINARY AND details=?6 COLLATE BINARY AND occurred_at=?7 AND reality_food_score=?8 "
        "FROM addiction_events WHERE reality_food_key=?1 COLLATE BINARY", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, target, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, kind, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 4, score);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 5, source, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 6, details ? details : "", -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 7, occurred_at);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 8, original_score);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int result = rc == SQLITE_DONE ? 0 : -1;
    if (rc == SQLITE_ROW && sqlite3_column_int(st, 0) == 1 && sqlite3_step(st) == SQLITE_DONE)
        result = 1;
    if (sqlite3_finalize(st) != SQLITE_OK) result = -1;
    return result;
}

/* A native choice or rating includes its target projection, not just its
 * event. Verify the score and status calculated by the owner before ACK. */
static int food_target_matches_locked(const char *target, int score, const char *status,
                                      sqlite3_int64 now, sqlite3_int64 occurred_at, int is_choice)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(addiction_db,
        "SELECT 1 FROM addiction_targets WHERE target=?1 COLLATE NOCASE "
        "AND target_type='food' COLLATE BINARY AND enjoyment=?2 AND status=?3 COLLATE BINARY "
        "AND updated_at=?4 AND first_seen>0 AND first_seen<=?5 "
        "AND (?6=0 OR last_chosen>=?5)", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, target, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 2, score);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, status, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 4, now);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 5, occurred_at);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 6, is_choice);
    int valid = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW && sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    return valid;
}

static int valid_food_delivery(const char *target, const char *key, sqlite3_int64 occurred_at)
{
    return target && *target && strlen(target) <= ADDICTION_FOOD_TARGET_MAX &&
        key && strlen(key) == 32 && strspn(key, "0123456789abcdef") == 32 && occurred_at > 0;
}

static int record_choice(const char *target, const char *target_type,
                         int enjoyment_0_100, const char *source,
                         const char *details, int use_supplied_enjoyment,
                         sqlite3_int64 occurred_at, sqlite3_int64 now,
                         const char *food_key)
{
    if (!(food_key ? valid_food_delivery(target, food_key, occurred_at) : valid_target(target)) ||
        enjoyment_0_100 < 0 || enjoyment_0_100 > 100 ||
        occurred_at < 0 || now <= 0)
        return -1;
    char old_status[32] = "inactive", new_status[32] = "inactive";
    int changed = 0, count = 0, days = 0, enjoyment = enjoyment_0_100;
    pthread_mutex_lock(&addiction_lock);
    if (ensure_db_locked() != 0) {
        pthread_mutex_unlock(&addiction_lock);
        return -1;
    }
    /* Reinforcement choices carry a stable reward_event_id in details. If
       a caller retries after the reward transaction committed but before this
       side effect completed, treat the already-recorded choice as success. */
    static const char reward_prefix[] = "reward_event_id=";
    size_t prefix_length = sizeof(reward_prefix) - 1;
    size_t digits = details && strncmp(details, reward_prefix, prefix_length) == 0
        ? strspn(details + prefix_length, "0123456789") : 0;
    if (source && strcmp(source, "reinforcement") == 0 && digits > 0 &&
        details[prefix_length + digits] == ';') {
        sqlite3_stmt *existing = NULL;
        int check_rc = sqlite3_prepare_v2(addiction_db,
            "SELECT 1 FROM addiction_events WHERE target=? COLLATE NOCASE "
            "AND event_kind='choice' AND source=? AND substr(details,1,length(?3))=?3 LIMIT 1",
            -1, &existing, NULL);
        if (check_rc == SQLITE_OK) {
            check_rc = sqlite3_bind_text(existing, 1, target, -1, SQLITE_TRANSIENT);
            if (check_rc == SQLITE_OK)
                check_rc = sqlite3_bind_text(existing, 2, source, -1, SQLITE_TRANSIENT);
            if (check_rc == SQLITE_OK)
                check_rc = sqlite3_bind_text64(existing, 3, details, prefix_length + digits + 1,
                                               SQLITE_TRANSIENT, SQLITE_UTF8);
            if (check_rc == SQLITE_OK) check_rc = sqlite3_step(existing);
            if (check_rc == SQLITE_ROW) {
                sqlite3_finalize(existing);
                pthread_mutex_unlock(&addiction_lock);
                return 0;
            }
            if (check_rc != SQLITE_DONE) {
                sqlite3_finalize(existing);
                pthread_mutex_unlock(&addiction_lock);
                return -1;
            }
        }
        if (existing) sqlite3_finalize(existing);
        if (check_rc != SQLITE_OK && check_rc != SQLITE_DONE) {
            pthread_mutex_unlock(&addiction_lock);
            return -1;
        }
    }

    sqlite3_stmt *st = NULL;
    /* Ordinary choices reuse the last score. Food can supply the current
       learned score from the authoritative ratings in Reality. */
    if (!use_supplied_enjoyment) {
        int lookup = sqlite3_prepare_v2(addiction_db,
            "SELECT enjoyment FROM addiction_targets WHERE target=? COLLATE NOCASE",
            -1, &st, NULL);
        if (lookup == SQLITE_OK) {
            lookup = sqlite3_bind_text(st, 1, target, -1, SQLITE_TRANSIENT);
            if (lookup == SQLITE_OK) {
                lookup = sqlite3_step(st);
                if (lookup == SQLITE_ROW) {
                    enjoyment = sqlite3_column_int(st, 0);
                    lookup = SQLITE_OK;
                } else if (lookup == SQLITE_DONE) {
                    lookup = SQLITE_OK;
                }
            }
        }
        if (st) sqlite3_finalize(st);
        if (lookup != SQLITE_OK) {
            pthread_mutex_unlock(&addiction_lock);
            return -1;
        }
        st = NULL;
    }
    if (sqlite3_exec(addiction_db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) != SQLITE_OK) {
        pthread_mutex_unlock(&addiction_lock);
        return -1;
    }
    if (food_key) {
        int receipt = food_receipt_locked(food_key, target, "choice", enjoyment_0_100,
                                          source, details, occurred_at,
                                          use_supplied_enjoyment ? enjoyment_0_100 : -1);
        if (receipt != 0) {
            (void)sqlite3_exec(addiction_db, "ROLLBACK;", NULL, NULL, NULL);
            pthread_mutex_unlock(&addiction_lock);
            return receipt == 1 ? 0 : -1;
        }
    }
    int expected_enjoyment = enjoyment;
    if (upsert_target_locked(target, target_type, enjoyment, occurred_at, now) != 0) {
        (void)sqlite3_exec(addiction_db, "ROLLBACK;", NULL, NULL, NULL);
        pthread_mutex_unlock(&addiction_lock);
        return -1;
    }
    int rc = sqlite3_prepare_v2(addiction_db,
        "INSERT INTO addiction_events(target,event_kind,enjoyment,source,details,occurred_at,reality_food_key,reality_food_score) VALUES(?,'choice',?,?,?,?,?,?)",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, target, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 2, enjoyment_0_100);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, source && *source ? source : "unknown", -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 4, details ? details : "", -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 5, occurred_at);
    if (rc == SQLITE_OK) rc = food_key ? sqlite3_bind_text(st, 6, food_key, -1, SQLITE_TRANSIENT)
                                       : sqlite3_bind_null(st, 6);
    if (rc == SQLITE_OK) rc = food_key ? sqlite3_bind_int(st, 7, use_supplied_enjoyment ? enjoyment_0_100 : -1)
                                       : sqlite3_bind_null(st, 7);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(addiction_db) != 1)
        rc = SQLITE_CONSTRAINT;
    if (st) sqlite3_finalize(st);
    if (rc == SQLITE_DONE) {
        st = NULL;
        rc = sqlite3_prepare_v2(addiction_db,
            "UPDATE addiction_targets SET last_chosen=CASE WHEN ?1>0 AND "
            "(last_chosen IS NULL OR last_chosen<?1) THEN ?1 ELSE last_chosen END,"
            "updated_at=?2 WHERE target=?3 COLLATE NOCASE",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, occurred_at);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, now);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, target, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (rc == SQLITE_DONE && sqlite3_changes(addiction_db) != 1)
            rc = SQLITE_NOTFOUND;
        if (st) sqlite3_finalize(st);
    }
    if (rc == SQLITE_DONE)
        rc = update_status_locked(target, target_type, now, &changed, old_status, sizeof(old_status),
                                  new_status, sizeof(new_status), &count, &days, &enjoyment);
    if (rc == 0 && food_key &&
        (enjoyment != expected_enjoyment ||
         !food_target_matches_locked(target, expected_enjoyment, new_status, now, occurred_at, 1) ||
         food_receipt_locked(food_key, target, "choice", enjoyment_0_100,
                             source, details, occurred_at,
                             use_supplied_enjoyment ? enjoyment_0_100 : -1) != 1))
        rc = SQLITE_CONSTRAINT;
    if (rc == 0) {
        rc = sqlite3_exec(addiction_db, "COMMIT;", NULL, NULL, NULL);
        if (rc != SQLITE_OK) (void)sqlite3_exec(addiction_db, "ROLLBACK;", NULL, NULL, NULL);
    } else {
        (void)sqlite3_exec(addiction_db, "ROLLBACK;", NULL, NULL, NULL);
    }
    pthread_mutex_unlock(&addiction_lock);
    if (rc != SQLITE_OK && rc != 0) return -1;
    log_status_change(target, old_status, new_status, count, days, enjoyment, source);
    return 0;
}

int r2_addiction_record_choice(const char *target, const char *target_type,
                               int enjoyment_0_100, const char *source,
                               const char *details)
{
    sqlite3_int64 now = (sqlite3_int64)time(NULL);
    return record_choice(target, target_type, enjoyment_0_100, source, details, 0, now, now, NULL);
}

int r2_addiction_record_choice_at(const char *target, const char *target_type,
                                  int enjoyment_0_100, const char *source,
                                  const char *details, int64_t occurred_at)
{
    return record_choice(target, target_type, enjoyment_0_100, source, details, 0,
                         occurred_at, (sqlite3_int64)time(NULL), NULL);
}

int r2_addiction_record_food_choice(const char *food, int learned_enjoyment,
                                    const char *details)
{
    if (learned_enjoyment == -1)
        return r2_addiction_record_choice(food, "food", 50, "eating", details);
    sqlite3_int64 now = (sqlite3_int64)time(NULL);
    return record_choice(food, "food", learned_enjoyment, "eating", details, 1, now, now, NULL);
}

static int rate_enjoyment(const char *target, const char *target_type,
                          int enjoyment_0_100, const char *source,
                          const char *details, const char *food_key,
                          sqlite3_int64 occurred_at, sqlite3_int64 now)
{
    if (!(food_key ? valid_food_delivery(target, food_key, occurred_at) : valid_target(target)) ||
        enjoyment_0_100 < 0 || enjoyment_0_100 > 100)
        return -1;
    if (now <= 0) return -1;
    int old_enjoyment = 50, changed = 0, count = 0, days = 0, current = enjoyment_0_100;
    char old_status[32] = "inactive", new_status[32] = "inactive";
    pthread_mutex_lock(&addiction_lock);
    if (ensure_db_locked() != 0) {
        pthread_mutex_unlock(&addiction_lock);
        return -1;
    }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(addiction_db,
        "SELECT enjoyment FROM addiction_targets WHERE target=? COLLATE NOCASE",
        -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(st, 1, target, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) {
            int step_rc = sqlite3_step(st);
            if (step_rc == SQLITE_ROW) {
                old_enjoyment = sqlite3_column_int(st, 0);
                rc = SQLITE_OK;
            } else if (step_rc == SQLITE_DONE) {
                rc = SQLITE_DONE;
            } else {
                rc = step_rc;
            }
        }
    }
    if (st) sqlite3_finalize(st);
    if (rc != SQLITE_OK && rc != SQLITE_DONE) {
        pthread_mutex_unlock(&addiction_lock);
        return -1;
    }
    if (sqlite3_exec(addiction_db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) != SQLITE_OK) {
        pthread_mutex_unlock(&addiction_lock);
        return -1;
    }
    if (food_key) {
        int receipt = food_receipt_locked(food_key, target, "enjoyment", enjoyment_0_100,
                                          source, details, occurred_at,
                                          enjoyment_0_100);
        if (receipt != 0) {
            (void)sqlite3_exec(addiction_db, "ROLLBACK;", NULL, NULL, NULL);
            pthread_mutex_unlock(&addiction_lock);
            return receipt == 1 ? 0 : -1;
        }
    }
    if (upsert_target_locked(target, target_type, enjoyment_0_100, occurred_at, now) != 0) {
        (void)sqlite3_exec(addiction_db, "ROLLBACK;", NULL, NULL, NULL);
        pthread_mutex_unlock(&addiction_lock);
        return -1;
    }
    st = NULL;
    rc = sqlite3_prepare_v2(addiction_db,
        "INSERT INTO addiction_events(target,event_kind,enjoyment,source,details,occurred_at,reality_food_key,reality_food_score) VALUES(?,'enjoyment',?,?,?,?,?,?)",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, target, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 2, enjoyment_0_100);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, source && *source ? source : "unknown", -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 4, details ? details : "", -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 5, occurred_at);
    if (rc == SQLITE_OK) rc = food_key ? sqlite3_bind_text(st, 6, food_key, -1, SQLITE_TRANSIENT)
                                       : sqlite3_bind_null(st, 6);
    if (rc == SQLITE_OK) rc = food_key ? sqlite3_bind_int(st, 7, enjoyment_0_100)
                                       : sqlite3_bind_null(st, 7);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(addiction_db) != 1)
        rc = SQLITE_CONSTRAINT;
    if (st) sqlite3_finalize(st);
    if (rc == SQLITE_DONE)
        rc = update_status_locked(target, target_type, now, &changed, old_status, sizeof(old_status),
                                  new_status, sizeof(new_status), &count, &days, &current);
    if (rc == 0 && food_key &&
        (current != enjoyment_0_100 ||
         !food_target_matches_locked(target, enjoyment_0_100, new_status, now, occurred_at, 0) ||
         food_receipt_locked(food_key, target, "enjoyment", enjoyment_0_100,
                             source, details, occurred_at, enjoyment_0_100) != 1))
        rc = SQLITE_CONSTRAINT;
    if (rc == 0) {
        rc = sqlite3_exec(addiction_db, "COMMIT;", NULL, NULL, NULL);
        if (rc != SQLITE_OK) (void)sqlite3_exec(addiction_db, "ROLLBACK;", NULL, NULL, NULL);
    } else {
        (void)sqlite3_exec(addiction_db, "ROLLBACK;", NULL, NULL, NULL);
    }
    pthread_mutex_unlock(&addiction_lock);
    if (rc != SQLITE_OK && rc != 0) return -1;

    if (abs(enjoyment_0_100 - old_enjoyment) >= 10 && r2_log_is_initialized()) {
        char summary[ADDICTION_FOOD_TARGET_MAX + 512], event_details[ADDICTION_FOOD_TARGET_MAX + 1400];
        snprintf(summary, sizeof(summary), "R2's modeled enjoyment of %s changed from %d/100 to %d/100.",
                 target, old_enjoyment, enjoyment_0_100);
        snprintf(event_details, sizeof(event_details),
                 "target=%s; target_type=%s; previous_enjoyment=%d; current_enjoyment=%d; source=%s; details=%s",
                 target, target_type && *target_type ? target_type : "activity",
                 old_enjoyment, enjoyment_0_100, source && *source ? source : "unknown",
                 details && *details ? details : "none supplied");
        (void)r2_log_event_with_memory(R2_LOG_WORLD, "enjoyment_changed",
            summary, event_details, "Addiction.c", 1);
    }
    log_status_change(target, old_status, new_status, count, days, current, source);
    return 0;
}

int r2_addiction_rate_enjoyment(const char *target, const char *target_type,
                                int enjoyment_0_100, const char *source,
                                const char *details)
{
    sqlite3_int64 now = (sqlite3_int64)time(NULL);
    return rate_enjoyment(target, target_type, enjoyment_0_100, source, details, NULL, now, now);
}

/* Reality delivers this target's meal/rating intents in source commit order.
   Preserve original timestamps; evaluate current status at now. An unrated
   meal records neutral evidence without erasing a known score. */
int r2_addiction_deliver_food_once(const char *food, const char *key,
                                   int learned_enjoyment, int is_rating,
                                   const char *details, int64_t occurred_at)
{
    if (!key || (is_rating != 0 && is_rating != 1)) return -1;
    sqlite3_int64 now = (sqlite3_int64)time(NULL);
    if (is_rating)
        return rate_enjoyment(food, "food", learned_enjoyment, "food_feedback", details, key, occurred_at, now);
    if (learned_enjoyment < -1) return -1;
    return record_choice(food, "food", learned_enjoyment == -1 ? 50 : learned_enjoyment,
                         "eating", details, learned_enjoyment != -1, occurred_at, now, key);
}

char *r2_addiction_report(void)
{
    pthread_mutex_lock(&addiction_lock);
    if (ensure_db_locked() != 0) {
        pthread_mutex_unlock(&addiction_lock);
        return strdup("Addiction context unavailable: the database could not be opened.\n");
    }

    const char *sql =
        "SELECT t.target,t.target_type,t.enjoyment,t.status,"
        "(SELECT COUNT(*) FROM addiction_events e WHERE e.target=t.target COLLATE NOCASE AND e.event_kind='choice' "
        "AND e.occurred_at>0 AND e.occurred_at>=?1 AND e.occurred_at<=?2),"
        "(SELECT COUNT(DISTINCT date(e.occurred_at,'unixepoch','localtime')) FROM addiction_events e "
        "WHERE e.target=t.target COLLATE NOCASE AND e.event_kind='choice' "
        "AND e.occurred_at>0 AND e.occurred_at>=?1 AND e.occurred_at<=?2),"
        "COALESCE(t.last_chosen,0) FROM addiction_targets t ORDER BY t.updated_at DESC LIMIT 17";
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(addiction_db, sql, -1, &st, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Addiction] Could not prepare learning context: %s\n",
                sqlite3_errmsg(addiction_db));
        if (st) sqlite3_finalize(st);
        pthread_mutex_unlock(&addiction_lock);
        return strdup("Addiction context unavailable: learning records could not be read.\n");
    }

    sqlite3_int64 now = (sqlite3_int64)time(NULL);
    rc = now > 0 ? sqlite3_bind_int64(st, 1, now - 14 * 86400) : SQLITE_ERROR;
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int64(st, 2, now);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Addiction] Could not bind learning-context window: %s\n",
                sqlite3_errmsg(addiction_db));
        sqlite3_finalize(st);
        pthread_mutex_unlock(&addiction_lock);
        return strdup("Addiction context unavailable: learning records could not be read.\n");
    }

    size_t cap = 2048, len = 0;
    char *out = malloc(cap);
    if (!out) {
        sqlite3_finalize(st);
        pthread_mutex_unlock(&addiction_lock);
        return NULL;
    }
    out[0] = '\0';
    int rows = 0;
    int omitted = 0;
    int failed = 0;

    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        if (rows >= 16) {
            omitted = 1;
            break;
        }
        const char *target = (const char *)sqlite3_column_text(st, 0);
        const char *type = (const char *)sqlite3_column_text(st, 1);
        const char *status = (const char *)sqlite3_column_text(st, 3);
        if ((target ? strlen(target) != (size_t)sqlite3_column_bytes(st, 0)
                    : sqlite3_column_type(st, 0) != SQLITE_NULL) ||
            (type ? strlen(type) != (size_t)sqlite3_column_bytes(st, 1)
                    : sqlite3_column_type(st, 1) != SQLITE_NULL) ||
            (status ? strlen(status) != (size_t)sqlite3_column_bytes(st, 3)
                    : sqlite3_column_type(st, 3) != SQLITE_NULL)) {
            failed = 1;
            break;
        }
        int enjoyment = sqlite3_column_int(st, 2);
        int count = sqlite3_column_int(st, 4), days = sqlite3_column_int(st, 5);
        const char *recorded = status ? status : "inactive";
        const char *current = addiction_status_at(recorded, enjoyment, count, days,
                                                    sqlite3_column_int64(st, 6), now);
        int differs = strcasecmp(recorded, current) != 0;
        char *line = NULL;
        int n = asprintf(&line,
            "%s [%s] enjoyment=%d/100; choices/14d=%d; choice_days=%d; status=%s%s%s\n",
            target ? target : "unknown", type ? type : "activity",
            enjoyment, count, days, current,
            differs ? "; last_recorded_status=" : "", differs ? recorded : "");
        if (n < 0) {
            failed = 1;
            break;
        }
        size_t add = (size_t)n;
        if (add > SIZE_MAX - len - 1) {
            free(line);
            failed = 1;
            break;
        }
        size_t needed = len + add + 1;
        if (needed > cap) {
            size_t next = cap;
            while (next < needed) {
                if (next > SIZE_MAX / 2) {
                    next = needed;
                    break;
                }
                next *= 2;
            }
            char *grown = realloc(out, next);
            if (!grown) {
                free(line);
                failed = 1;
                break;
            }
            out = grown;
            cap = next;
        }
        memcpy(out + len, line, add);
        free(line);
        len += add;
        out[len] = '\0';
        rows++;
    }

    if (!omitted && !failed && rc != SQLITE_DONE)
        failed = 1;
    if (failed)
        fprintf(stderr, "[R2 Addiction] Learning-context query/serialization failed: %s\n",
                sqlite3_errmsg(addiction_db));
    sqlite3_finalize(st);
    pthread_mutex_unlock(&addiction_lock);

    if (failed) {
        free(out);
        return strdup("Addiction context unavailable: learning records could not be read completely.\n");
    }
    if (!rows) {
        snprintf(out, cap,
            "No repeated-interest records yet. A single enjoyable experience does not establish an addiction.\n");
    } else if (omitted) {
        const char *note = "Additional repeated-interest records omitted from chat context; full history remains stored.\n";
        size_t note_len = strlen(note);
        if (note_len > SIZE_MAX - len - 1) {
            free(out);
            return NULL;
        }
        size_t needed = len + note_len + 1;
        if (needed > cap) {
            char *grown = realloc(out, needed);
            if (!grown) {
                free(out);
                return NULL;
            }
            out = grown;
            cap = needed;
        }
        memcpy(out + len, note, note_len);
        out[len + note_len] = '\0';
    }
    return out;
}
