#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "Reward.h"
#include "r2_diary.h"
#include "Log.h"
#include "Addiction.h"
#include "r2.h"

#include <ctype.h>
#include <pthread.h>
#include <sqlite3.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define REWARD_DB_PATH R2_HOME "/r2_rewards.db"
#define REWARD_ORDINARY_TARGET_MAX 256
#define REWARD_TARGET_MAX 4096
#define REWARD_REASON_MAX 1024
#define REWARD_DETAILS_CAPACITY (REWARD_TARGET_MAX + 128 + REWARD_REASON_MAX + 384)
#define REWARD_DECAY_SECONDS (30 * 60)

static sqlite3 *reward_db = NULL;
static pthread_mutex_t reward_lock = PTHREAD_MUTEX_INITIALIZER;

static int valid_text(const char *s, size_t max)
{
    return s && *s && strlen(s) <= max;
}

static int reward_column_exists(const char *table, const char *column)
{
    char sql[256];
    int n = snprintf(sql, sizeof(sql), "PRAGMA table_info(%s)", table);
    if (n < 0 || (size_t)n >= sizeof(sql)) return -1;
    sqlite3_stmt *st = NULL;
    int found = 0;
    int rc = sqlite3_prepare_v2(reward_db, sql, -1, &st, NULL);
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
static int reward_ensure_column(const char *table, const char *column,
                                const char *alter)
{
    int exists = reward_column_exists(table, column);
    if (exists < 0) return SQLITE_ERROR;
    return exists ? SQLITE_OK : sqlite3_exec(reward_db, alter, NULL, NULL, NULL);
}

static int ensure_db_locked(void)
{
    if (reward_db) return 0;
    if (sqlite3_open_v2(REWARD_DB_PATH, &reward_db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        NULL) != SQLITE_OK) {
        fprintf(stderr, "[R2 Reward] Cannot open %s: %s\n", REWARD_DB_PATH,
                reward_db ? sqlite3_errmsg(reward_db) : "unknown error");
        if (reward_db) sqlite3_close(reward_db);
        reward_db = NULL;
        return -1;
    }
    if (sqlite3_busy_timeout(reward_db, 5000) != SQLITE_OK ||
        sqlite3_exec(reward_db,
            "PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; BEGIN IMMEDIATE;",
            NULL, NULL, NULL) != SQLITE_OK)
        goto schema_failed;
    if (sqlite3_exec(reward_db,
        "CREATE TABLE IF NOT EXISTS reward_totals ("
        " id INTEGER PRIMARY KEY CHECK(id=1), points INTEGER NOT NULL DEFAULT 0,"
        " updated_at INTEGER NOT NULL);"
        "CREATE TABLE IF NOT EXISTS reward_events ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, target TEXT NOT NULL,"
        " source TEXT NOT NULL, points INTEGER NOT NULL CHECK(points BETWEEN -7 AND 5 AND points<>0),"
        " reason TEXT NOT NULL, occurred_at INTEGER NOT NULL, modifier INTEGER NOT NULL,"
        " expires_at INTEGER NOT NULL, log_event_id INTEGER, memory_indexed INTEGER NOT NULL DEFAULT 0,"
        " voluntary_choice INTEGER NOT NULL DEFAULT 0,"
        " addiction_choice_indexed INTEGER NOT NULL DEFAULT 0);"
        "CREATE INDEX IF NOT EXISTS reward_events_target_time ON reward_events(target,occurred_at);",
        NULL, NULL, NULL) != SQLITE_OK) {
        fprintf(stderr, "[R2 Reward] Schema error: %s\n", sqlite3_errmsg(reward_db));
        goto schema_failed;
    }

    /* Upgrade the totals row before any statement assumes updated_at exists.
       CREATE TABLE IF NOT EXISTS does not add columns to an older ledger. */
    if (reward_ensure_column("reward_totals", "points",
            "ALTER TABLE reward_totals ADD COLUMN points INTEGER NOT NULL DEFAULT 0") != SQLITE_OK) {
        fprintf(stderr, "[R2 Reward] Could not migrate reward totals points: %s\n",
                sqlite3_errmsg(reward_db));
        goto schema_failed;
    }
    if (reward_ensure_column("reward_totals", "updated_at",
            "ALTER TABLE reward_totals ADD COLUMN updated_at INTEGER NOT NULL DEFAULT 0") != SQLITE_OK) {
        fprintf(stderr, "[R2 Reward] Could not migrate reward totals timestamp: %s\n",
                sqlite3_errmsg(reward_db));
        goto schema_failed;
    }
    if (sqlite3_exec(reward_db,
        "UPDATE reward_totals SET updated_at=CAST(strftime('%s','now') AS INTEGER) "
        "WHERE updated_at IS NULL OR updated_at=0;"
        "INSERT OR IGNORE INTO reward_totals(id,points,updated_at) "
        "VALUES(1,0,CAST(strftime('%s','now') AS INTEGER));",
        NULL, NULL, NULL) != SQLITE_OK) {
        fprintf(stderr, "[R2 Reward] Could not initialize reward totals: %s\n",
                sqlite3_errmsg(reward_db));
        goto schema_failed;
    }

    /* Additive, in-place migration: old reward rows are never replayed as
       voluntary choices without an actual historical indication. */
    const char *required_columns[] = {
        "log_event_id", "memory_indexed",
        "voluntary_choice", "addiction_choice_indexed", "reality_meal_key"
    };
    const char *alter_statements[] = {
        "ALTER TABLE reward_events ADD COLUMN log_event_id INTEGER",
        "ALTER TABLE reward_events ADD COLUMN memory_indexed INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE reward_events ADD COLUMN voluntary_choice INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE reward_events ADD COLUMN addiction_choice_indexed INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE reward_events ADD COLUMN reality_meal_key TEXT"
    };
    for (size_t i = 0; i < sizeof(required_columns) / sizeof(required_columns[0]); ++i) {
        if (reward_ensure_column("reward_events", required_columns[i],
                                 alter_statements[i]) != SQLITE_OK) {
            fprintf(stderr, "[R2 Reward] Could not migrate reward schema: %s\n",
                    sqlite3_errmsg(reward_db));
            goto schema_failed;
        }
    }
    /* Only newly staged Reality meals carry an exact occurrence key. Legacy
       rows remain unassigned; a matching food name or time is not a receipt. */
    if (sqlite3_exec(reward_db,
        "CREATE UNIQUE INDEX IF NOT EXISTS reward_events_reality_meal_key "
        "ON reward_events(reality_meal_key) WHERE reality_meal_key IS NOT NULL;",
        NULL, NULL, NULL) != SQLITE_OK)
        goto schema_failed;
    sqlite3_stmt *totals = NULL;
    int rc = sqlite3_prepare_v2(reward_db,
        "SELECT 1 FROM reward_totals WHERE id=1 AND updated_at IS NOT NULL AND updated_at<>0",
        -1, &totals, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(totals);
    if (totals) sqlite3_finalize(totals);
    if (rc != SQLITE_ROW ||
        sqlite3_exec(reward_db, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK)
        goto schema_failed;
    return 0;

schema_failed:
    if (!sqlite3_get_autocommit(reward_db))
        (void)sqlite3_exec(reward_db, "ROLLBACK;", NULL, NULL, NULL);
    sqlite3_close(reward_db);
    reward_db = NULL;
    return -1;
}

int r2_reward_init(void)
{
    pthread_mutex_lock(&reward_lock);
    int rc = ensure_db_locked();
    pthread_mutex_unlock(&reward_lock);
    return rc;
}

void r2_reward_shutdown(void)
{
    pthread_mutex_lock(&reward_lock);
    if (reward_db) {
        sqlite3_wal_checkpoint_v2(reward_db, NULL, SQLITE_CHECKPOINT_PASSIVE, NULL, NULL);
        sqlite3_close(reward_db);
        reward_db = NULL;
    }
    pthread_mutex_unlock(&reward_lock);
}

typedef struct {
    sqlite3_int64 id;
    sqlite3_int64 log_event_id;
    int memory_indexed;
    char target[REWARD_TARGET_MAX + 1];
    char source[129];
    int points;
    char reason[REWARD_REASON_MAX + 1];
    sqlite3_int64 occurred_at;
    int modifier;
    sqlite3_int64 expires_at;
    int voluntary_choice;
    int addiction_choice_indexed;
    char meal_key[33];
} PendingReward;

static int copy_reward_text(sqlite3_stmt *st, int column, char *out, size_t capacity)
{
    const unsigned char *text = sqlite3_column_text(st, column);
    if (!text) return -1;
    size_t length = (size_t)sqlite3_column_bytes(st, column);
    if (length >= capacity || memchr(text, '\0', length)) return -1;
    memcpy(out, text, length + 1);
    return 0;
}

static void format_reward_event(const PendingReward *event,
                                char *summary, size_t summary_size,
                                char *details, size_t details_size)
{
    uint64_t duration = event->expires_at > event->occurred_at
        ? (uint64_t)event->expires_at - (uint64_t)event->occurred_at : 0;
    snprintf(summary, summary_size,
        "R2 recorded a %s learning signal (%+d points) for %s.",
        event->points > 0 ? "positive" : "corrective",
        event->points, event->target);
    snprintf(details, details_size,
        "reward_event_id=%lld; target=%s; source=%s; points=%+d; reason=%s; "
        "temporary_enjoyment_modifier=%+d/100; modifier_expires_after_seconds=%llu; "
        "reward_total_is_not_a_measure_of_worth.",
        (long long)event->id, event->target, event->source, event->points,
        event->reason, event->modifier, (unsigned long long)duration);
    if (event->meal_key[0]) {
        size_t used = strlen(details);
        if (used < details_size)
            snprintf(details + used, details_size - used,
                " reality_meal_key=%s; original_occurrence_epoch=%lld;",
                event->meal_key, (long long)event->occurred_at);
    }
}

static int64_t find_existing_log_event(sqlite3_int64 reward_id)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    int64_t event_id = 0;
    char pattern[80];
    snprintf(pattern, sizeof(pattern), "reward_event_id=%lld;*", (long long)reward_id);
    if (sqlite3_open_v2(R2_DIARY_DATABASE, &db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        /* Missing/inaccessible Life Log is an error, not proof that the
           reward has no prior log. Avoid generating a duplicate on retry. */
        return -1;
    }
    int rc = sqlite3_busy_timeout(db, 3000);
    if (rc == SQLITE_OK)
        rc = sqlite3_prepare_v2(db,
            "SELECT id FROM r2_log_events WHERE event_type='enjoyment_changed' "
            "AND details GLOB ? ORDER BY id DESC LIMIT 1", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, pattern, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            event_id = sqlite3_column_int64(st, 0);
            rc = SQLITE_OK;
        } else if (rc == SQLITE_DONE) {
            rc = SQLITE_OK;
        }
    }
    if (st) sqlite3_finalize(st);
    sqlite3_close(db);
    return rc == SQLITE_OK ? event_id : -1;
}

static int ensure_reward_memory_pointer(int64_t log_event_id,
                                        const char *summary)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    int memory_saved = 0;
    int rc;
    char pointer[2048];

    if (log_event_id <= 0 || !summary) return -1;
    if (sqlite3_open_v2(R2_DIARY_DATABASE, &db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return -1;
    }
    sqlite3_busy_timeout(db, 3000);
    rc = sqlite3_prepare_v2(db,
        "SELECT memory_saved FROM r2_log_events WHERE id=?",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, log_event_id);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            memory_saved = sqlite3_column_int(st, 0);
            rc = SQLITE_OK;
        } else if (rc == SQLITE_DONE) {
            rc = SQLITE_NOTFOUND;
        }
    }
    if (st) sqlite3_finalize(st);
    sqlite3_close(db);
    if (rc != SQLITE_OK) return -1;
    if (memory_saved) return 1;

    snprintf(pointer, sizeof(pointer),
        "Life Log event %lld: [world/enjoyment_changed] %.1400s",
        (long long)log_event_id, summary);
    if (r2_save_memory(pointer, "experience") != 0) return 0;

    db = NULL;
    st = NULL;
    if (sqlite3_open_v2(R2_DIARY_DATABASE, &db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return -1;
    }
    sqlite3_busy_timeout(db, 3000);
    rc = sqlite3_prepare_v2(db,
        "UPDATE r2_log_events SET memory_saved=1 WHERE id=?",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, log_event_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(db) != 1) rc = SQLITE_NOTFOUND;
    if (st) sqlite3_finalize(st);
    sqlite3_close(db);
    return rc == SQLITE_DONE ? 1 : -1;
}

static int store_log_link(sqlite3_int64 reward_id, int64_t log_event_id,
                          int memory_indexed)
{
    sqlite3_stmt *st = NULL;
    int rc;
    pthread_mutex_lock(&reward_lock);
    if (ensure_db_locked() != 0) {
        pthread_mutex_unlock(&reward_lock);
        return -1;
    }
    rc = sqlite3_prepare_v2(reward_db,
        "UPDATE reward_events SET log_event_id=?,memory_indexed=? "
        "WHERE id=? AND (log_event_id IS NULL OR log_event_id=0 OR memory_indexed=0)",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, log_event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 2, memory_indexed ? 1 : 0);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 3, reward_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE && sqlite3_changes(reward_db) != 1) rc = SQLITE_NOTFOUND;
    if (st) sqlite3_finalize(st);
    pthread_mutex_unlock(&reward_lock);
    return rc == SQLITE_DONE ? 0 : -1;
}

/* Reward and Addiction use separate databases. Store intent in the reward
   transaction, then deliver using the existing reward_event_id idempotency
   token. If the process dies between databases, startup reconciliation can
   retry without adding a second Addiction choice event. */
static int reward_deliver_addiction_choice(const PendingReward *event)
{
    if (!event || event->id <= 0) return -1;
    if (!event->voluntary_choice || event->addiction_choice_indexed) return 0;

    char summary[REWARD_TARGET_MAX + 128], details[REWARD_DETAILS_CAPACITY];
    format_reward_event(event, summary, sizeof(summary), details, sizeof(details));
    const int enjoyment = event->points >= 0 ?
        50 + event->points * 5 : 50 + event->points * 4;
    if (r2_addiction_record_choice_at(event->target, "activity", enjoyment,
                                      "reinforcement", details, event->occurred_at) != 0)
        return -1;

    pthread_mutex_lock(&reward_lock);
    if (ensure_db_locked() != 0) {
        pthread_mutex_unlock(&reward_lock);
        return -1;
    }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(reward_db,
        "UPDATE reward_events SET addiction_choice_indexed=1 "
        "WHERE id=? AND voluntary_choice=1",
        -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int64(st, 1, event->id);
    if (rc == SQLITE_OK)
        rc = sqlite3_step(st);
    int count = rc == SQLITE_DONE ? sqlite3_changes(reward_db) : 0;
    if (st) sqlite3_finalize(st);
    pthread_mutex_unlock(&reward_lock);
    return rc == SQLITE_DONE && count == 1 ? 0 : -1;
}

/* Persist the reward event, total, and optional idempotency key in one
 * SQLite transaction. A durable once-key without its reward row is not a
 * completed reward: older versions could leave that state after a crash. */
static int reward_apply_internal(const char *target, const char *source, int points,
                                 const char *reason, int voluntary_choice,
                                 int apply_once, const char *meal_key,
                                 sqlite3_int64 meal_time)
{
    if (!valid_text(target, meal_key ? REWARD_TARGET_MAX : REWARD_ORDINARY_TARGET_MAX) ||
        !valid_text(source, 128) || !valid_text(reason, REWARD_REASON_MAX) ||
        points == 0 || points < -7 || points > 5)
        return -1;

    sqlite3_int64 now = (sqlite3_int64)time(NULL);
    if (meal_key && (apply_once || voluntary_choice || strlen(meal_key) != 32 ||
        strspn(meal_key, "0123456789abcdef") != 32 || meal_time <= 0 ||
        meal_time > INT64_MAX - REWARD_DECAY_SECONDS || now <= 0))
        return -1;
    sqlite3_int64 occurred = meal_key ? meal_time : now;
    int modifier = points * 2;
    if (modifier > 10) modifier = 10;
    if (modifier < -14) modifier = -14;
    sqlite3_int64 expires = occurred + REWARD_DECAY_SECONDS;
    int rc;
    sqlite3_int64 reward_id = 0, original_total = 0;
    sqlite3_stmt *st = NULL;
    int duplicate = 0;
    int once_key_exists = 0, once_key_needs_link = 0;
    sqlite3_int64 once_event_id = 0, once_key_created = 0;
    PendingReward prior_event = {0};

    pthread_mutex_lock(&reward_lock);
    if (ensure_db_locked() != 0) {
        pthread_mutex_unlock(&reward_lock);
        return -1;
    }

    if (apply_once && sqlite3_exec(reward_db,
            "CREATE TABLE IF NOT EXISTS reward_once_keys ("
            "target TEXT NOT NULL, source TEXT NOT NULL, created_at INTEGER NOT NULL DEFAULT 0,"
            "reward_event_id INTEGER, PRIMARY KEY(target,source));",
            NULL, NULL, NULL) != SQLITE_OK) {
        pthread_mutex_unlock(&reward_lock);
        return -1;
    }
    /* Earlier idempotency-key tables had only target/source. Add the timestamp
       in place before any INSERT assumes it exists; retain every existing key. */
    if (apply_once &&
        ((reward_ensure_column("reward_once_keys", "created_at",
              "ALTER TABLE reward_once_keys ADD COLUMN created_at INTEGER NOT NULL DEFAULT 0") != SQLITE_OK) ||
         (reward_ensure_column("reward_once_keys", "reward_event_id",
              "ALTER TABLE reward_once_keys ADD COLUMN reward_event_id INTEGER") != SQLITE_OK))) {
        fprintf(stderr, "[R2 Reward] Could not migrate reward idempotency keys: %s\n",
                sqlite3_errmsg(reward_db));
        pthread_mutex_unlock(&reward_lock);
        return -1;
    }

    rc = sqlite3_exec(reward_db, "BEGIN IMMEDIATE;", NULL, NULL, NULL);
    if (rc == SQLITE_OK && meal_key) {
        /* A retained key is success only for the exact original payload.
           The existing ordinary once-key namespace remains unchanged. */
        rc = sqlite3_prepare_v2(reward_db,
            "SELECT target=?2 COLLATE BINARY AND source=?3 COLLATE BINARY "
            "AND points=?4 AND reason=?5 COLLATE BINARY AND occurred_at=?6 "
            "AND modifier=?7 AND expires_at=?8 AND voluntary_choice=0 "
            "FROM reward_events WHERE reality_meal_key=?1 COLLATE BINARY",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, meal_key, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, target, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, source, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 4, points);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 5, reason, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 6, occurred);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 7, modifier);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 8, expires);
        if (rc == SQLITE_OK) {
            int step = sqlite3_step(st);
            if (step == SQLITE_ROW) {
                duplicate = sqlite3_column_int(st, 0) == 1;
                if (!duplicate || sqlite3_step(st) != SQLITE_DONE) rc = SQLITE_CONSTRAINT;
            } else if (step != SQLITE_DONE) rc = step;
        }
        if (sqlite3_finalize(st) != SQLITE_OK) rc = SQLITE_ERROR;
        st = NULL;
    }
    if (rc == SQLITE_OK && apply_once) {
        /* One-time rewards belong to keys, never merely to targets/sources. */
        rc = sqlite3_prepare_v2(reward_db,
            "SELECT COALESCE(reward_event_id,0),created_at "
            "FROM reward_once_keys WHERE target=? AND source=?",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, target, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, source, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) {
            int step_rc = sqlite3_step(st);
            if (step_rc == SQLITE_ROW) {
                once_key_exists = 1;
                once_key_needs_link = sqlite3_column_int64(st, 0) == 0;
                once_event_id = sqlite3_column_int64(st, 0);
                once_key_created = sqlite3_column_int64(st, 1);
            } else if (step_rc != SQLITE_DONE) rc = step_rc;
        }
        if (st) sqlite3_finalize(st);
        st = NULL;
    }
    if (rc == SQLITE_OK && apply_once && once_key_exists && once_event_id == 0) {
        /* Old keys lacked exact IDs. Match the sole historical reward or
           a uniquely timestamp-matched record; preserve ambiguous multirow
           history rather than inventing an ID. A key-only legacy row can
           still be completed by writing its missing reward below. */
        rc = sqlite3_prepare_v2(reward_db,
            "SELECT COUNT(*),COALESCE(MAX(CASE WHEN occurred_at=? THEN id END),MAX(id),0),"
            "SUM(CASE WHEN occurred_at=? THEN 1 ELSE 0 END) "
            "FROM reward_events WHERE target=? AND source=? AND reality_meal_key IS NULL",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, once_key_created);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, once_key_created);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, target, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 4, source, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) {
            int step_rc = sqlite3_step(st);
            if (step_rc == SQLITE_ROW) {
                sqlite3_int64 total = sqlite3_column_int64(st, 0);
                sqlite3_int64 matching = sqlite3_column_int64(st, 2);
                if (total == 0) {
                    once_event_id = 0;
                } else if (total == 1 ||
                           (once_key_created > 0 && matching == 1)) {
                    /* Old one-time keys without timestamps can identify a
                       sole historical event. Multiple candidates still need
                       an original timestamp to resolve their identity. */
                    once_event_id = sqlite3_column_int64(st, 1);
                } else {
                    fprintf(stderr,
                        "[R2 Reward] Legacy one-time key for '%s' / '%s' "
                        "has ambiguous reward history; preserving it for review.\n",
                        target, source);
                    rc = SQLITE_CONSTRAINT;
                }
            } else if (step_rc != SQLITE_DONE) rc = step_rc;
            else rc = SQLITE_CORRUPT;
        }
        if (st) sqlite3_finalize(st);
        st = NULL;
    }
    if (rc == SQLITE_OK && apply_once && once_event_id > 0) {
        rc = sqlite3_prepare_v2(reward_db,
            "SELECT id,target,source,points,reason,occurred_at,modifier,expires_at,"
            "voluntary_choice,addiction_choice_indexed "
            "FROM reward_events WHERE id=? AND target=? AND source=? AND reality_meal_key IS NULL",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, once_event_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, target, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, source, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) {
            int step_rc = sqlite3_step(st);
            if (step_rc == SQLITE_ROW) {
                prior_event.id = sqlite3_column_int64(st, 0);
                prior_event.points = sqlite3_column_int(st, 3);
                if (copy_reward_text(st, 1, prior_event.target, sizeof(prior_event.target)) != 0 ||
                    copy_reward_text(st, 2, prior_event.source, sizeof(prior_event.source)) != 0 ||
                    copy_reward_text(st, 4, prior_event.reason, sizeof(prior_event.reason)) != 0)
                    rc = SQLITE_MISMATCH;
                prior_event.occurred_at = sqlite3_column_int64(st, 5);
                prior_event.modifier = sqlite3_column_int(st, 6);
                prior_event.expires_at = sqlite3_column_int64(st, 7);
                prior_event.voluntary_choice = sqlite3_column_int(st, 8);
                prior_event.addiction_choice_indexed = sqlite3_column_int(st, 9);
                duplicate = 1;
            } else if (step_rc == SQLITE_DONE) rc = SQLITE_CORRUPT;
            else rc = step_rc;
        }
        if (st) sqlite3_finalize(st);
        st = NULL;
    }
    if (rc == SQLITE_OK && duplicate && once_key_needs_link) {
        rc = sqlite3_prepare_v2(reward_db,
            "UPDATE reward_once_keys SET reward_event_id=? "
            "WHERE target=? AND source=? AND COALESCE(reward_event_id,0)=0",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, once_event_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, target, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, source, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (rc == SQLITE_DONE)
            rc = sqlite3_changes(reward_db) == 1 ? SQLITE_OK : SQLITE_CONSTRAINT;
        if (st) sqlite3_finalize(st);
        st = NULL;
    }

    /* A retry with an explicit voluntary-choice request can recover an old
       row that predates delivery tracking; it does not create a new reward. */
    if (rc == SQLITE_OK && duplicate && voluntary_choice &&
        !prior_event.voluntary_choice) {
        sqlite3_stmt *upgrade = NULL;
        rc = sqlite3_prepare_v2(reward_db,
            "UPDATE reward_events SET voluntary_choice=1 WHERE id=?",
            -1, &upgrade, NULL);
        if (rc == SQLITE_OK)
            rc = sqlite3_bind_int64(upgrade, 1, prior_event.id);
        if (rc == SQLITE_OK) rc = sqlite3_step(upgrade);
        if (rc == SQLITE_DONE && sqlite3_changes(reward_db) == 1) {
            prior_event.voluntary_choice = 1;
            rc = SQLITE_OK;
        }
        if (upgrade) sqlite3_finalize(upgrade);
    }

    if (rc == SQLITE_OK && apply_once && !duplicate && !once_key_exists) {
        rc = sqlite3_prepare_v2(reward_db,
            "INSERT INTO reward_once_keys(target,source,created_at) VALUES(?,?,?);",
            -1, &st, NULL);
        if (rc == SQLITE_OK) {
            rc = sqlite3_bind_text(st, 1, target, -1, SQLITE_TRANSIENT);
            if (rc == SQLITE_OK)
                rc = sqlite3_bind_text(st, 2, source, -1, SQLITE_TRANSIENT);
            if (rc == SQLITE_OK)
                rc = sqlite3_bind_int64(st, 3, now);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
            if (rc == SQLITE_DONE)
                rc = sqlite3_changes(reward_db) == 1 ? SQLITE_OK : SQLITE_CONSTRAINT;
        }
        if (st) sqlite3_finalize(st);
        st = NULL;
    }

    /* A meal receipt must prove the event and its exact point increment in
       the same transaction. Do not infer a total from incomplete legacy rows. */
    if (rc == SQLITE_OK && meal_key && !duplicate) {
        rc = sqlite3_prepare_v2(reward_db,
            "SELECT points FROM reward_totals WHERE id=1", -1, &st, NULL);
        if (rc == SQLITE_OK) {
            int step = sqlite3_step(st);
            if (step != SQLITE_ROW || sqlite3_column_type(st, 0) != SQLITE_INTEGER)
                rc = SQLITE_CONSTRAINT;
            else {
                original_total = sqlite3_column_int64(st, 0);
                if ((points > 0 && original_total > INT64_MAX - points) ||
                    (points < 0 && original_total < INT64_MIN - points) ||
                    sqlite3_step(st) != SQLITE_DONE)
                    rc = SQLITE_CONSTRAINT;
            }
        }
        if (sqlite3_finalize(st) != SQLITE_OK) rc = SQLITE_ERROR;
        st = NULL;
    }
    if (rc == SQLITE_OK && !duplicate) {
        rc = sqlite3_prepare_v2(reward_db,
            "INSERT INTO reward_events(target,source,points,reason,occurred_at,modifier,expires_at,voluntary_choice,reality_meal_key)"
            " VALUES(?,?,?,?,?,?,?,?,?)", -1, &st, NULL);
        if (rc == SQLITE_OK) {
            rc = sqlite3_bind_text(st, 1, target, -1, SQLITE_TRANSIENT);
            if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, source, -1, SQLITE_TRANSIENT);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 3, points);
            if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 4, reason, -1, SQLITE_TRANSIENT);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 5, occurred);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 6, modifier);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 7, expires);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 8, voluntary_choice ? 1 : 0);
            if (rc == SQLITE_OK) rc = meal_key ? sqlite3_bind_text(st, 9, meal_key, -1, SQLITE_TRANSIENT)
                                               : sqlite3_bind_null(st, 9);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
            if (rc == SQLITE_DONE) {
                if (sqlite3_changes(reward_db) != 1)
                    rc = SQLITE_CONSTRAINT;
                else {
                    reward_id = sqlite3_last_insert_rowid(reward_db);
                    rc = SQLITE_OK;
                }
            }
        }
        if (st) sqlite3_finalize(st);
        st = NULL;
    }

    if (rc == SQLITE_OK && apply_once && !duplicate) {
        /* The key and event pointer must commit atomically. */
        rc = sqlite3_prepare_v2(reward_db,
            "UPDATE reward_once_keys SET reward_event_id=? "
            "WHERE target=? AND source=? AND COALESCE(reward_event_id,0)=0",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, reward_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, target, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, source, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (rc == SQLITE_DONE)
            rc = sqlite3_changes(reward_db) == 1 ? SQLITE_OK : SQLITE_CONSTRAINT;
        if (st) sqlite3_finalize(st);
        st = NULL;
    }

    if (rc == SQLITE_OK && !duplicate) {
        rc = sqlite3_prepare_v2(reward_db,
            "UPDATE reward_totals SET points=points+?,updated_at=? WHERE id=1",
            -1, &st, NULL);
        if (rc == SQLITE_OK) {
            rc = sqlite3_bind_int(st, 1, points);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, now);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
            if (rc == SQLITE_DONE) {
                if (sqlite3_changes(reward_db) != 1)
                    rc = SQLITE_NOTFOUND;
                else
                    rc = SQLITE_OK;
            }
        }
        if (st) sqlite3_finalize(st);
        st = NULL;
    }

    if (rc == SQLITE_OK && meal_key && !duplicate) {
        rc = sqlite3_prepare_v2(reward_db,
            "SELECT 1 FROM reward_totals WHERE id=1 AND typeof(points)='integer' "
            "AND points=?1 AND updated_at=?2", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, original_total + points);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, now);
        if (rc == SQLITE_OK && (sqlite3_step(st) != SQLITE_ROW || sqlite3_step(st) != SQLITE_DONE))
            rc = SQLITE_CONSTRAINT;
        if (sqlite3_finalize(st) != SQLITE_OK) rc = SQLITE_ERROR;
        st = NULL;
    }
    if (rc == SQLITE_OK && meal_key && !duplicate) {
        rc = sqlite3_prepare_v2(reward_db,
            "SELECT 1 FROM reward_events WHERE id=?1 AND reality_meal_key=?2 COLLATE BINARY "
            "AND target=?3 COLLATE BINARY AND source=?4 COLLATE BINARY "
            "AND points=?5 AND reason=?6 COLLATE BINARY AND occurred_at=?7 "
            "AND modifier=?8 AND expires_at=?9 AND voluntary_choice=0", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, reward_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, meal_key, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, target, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 4, source, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 5, points);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 6, reason, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 7, occurred);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 8, modifier);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 9, expires);
        if (rc == SQLITE_OK && (sqlite3_step(st) != SQLITE_ROW || sqlite3_step(st) != SQLITE_DONE))
            rc = SQLITE_CONSTRAINT;
        if (sqlite3_finalize(st) != SQLITE_OK) rc = SQLITE_ERROR;
        st = NULL;
    }

    if (rc == SQLITE_OK) {
        int commit_rc = sqlite3_exec(reward_db, "COMMIT;", NULL, NULL, NULL);
        if (commit_rc != SQLITE_OK) {
            (void)sqlite3_exec(reward_db, "ROLLBACK;", NULL, NULL, NULL);
            rc = commit_rc;
        }
    } else {
        (void)sqlite3_exec(reward_db, "ROLLBACK;", NULL, NULL, NULL);
    }
    pthread_mutex_unlock(&reward_lock);

    if (rc != SQLITE_OK) return -1;
    if (duplicate) {
        if (meal_key) return 1;
        if (!apply_once) return -1;
        /* The durable old intent, not the caller's current preference,
           determines whether an interrupted cross-organ write needs replay. */
        if (reward_deliver_addiction_choice(&prior_event) != 0) return -1;
        return 1;
    }
    if (reward_id <= 0) return -1;

    /* External side effects happen only after the durable reward transaction.
       Startup reconciliation can reconstruct Life Log links after a crash. */
    PendingReward event = {0};
    event.id = reward_id;
    snprintf(event.target, sizeof(event.target), "%s", target);
    snprintf(event.source, sizeof(event.source), "%s", source);
    event.points = points;
    snprintf(event.reason, sizeof(event.reason), "%s", reason);
    event.occurred_at = occurred;
    event.modifier = modifier;
    event.expires_at = expires;
    event.voluntary_choice = voluntary_choice ? 1 : 0;
    event.addiction_choice_indexed = 0;
    if (meal_key) memcpy(event.meal_key, meal_key, sizeof(event.meal_key));
    char summary[REWARD_TARGET_MAX + 128], details[REWARD_DETAILS_CAPACITY];
    format_reward_event(&event, summary, sizeof(summary), details, sizeof(details));

    if (r2_log_is_initialized()) {
        int64_t log_event_id = r2_log_event_with_memory(R2_LOG_WORLD,
            "enjoyment_changed", summary, details, "Reward.c", 0);
        int linked = 0;
        if (log_event_id > 0) {
            int memory_indexed = ensure_reward_memory_pointer(log_event_id, summary);
            linked = store_log_link(reward_id, log_event_id, memory_indexed > 0) == 0 &&
                     memory_indexed > 0;
        }
        if (!linked)
            fprintf(stderr, "[R2 Reward] Reward committed; Life Log or memory linkage for event %lld remains pending.\n",
                    (long long)reward_id);
    }

    if (voluntary_choice && reward_deliver_addiction_choice(&event) != 0)
        fprintf(stderr,
            "[R2 Reward] Reward committed; Addiction choice for event %lld "
            "is pending durable retry during history reconciliation.\n",
            (long long)event.id);
    return 0;
}

int r2_reward_apply(const char *target, const char *source, int points,
                    const char *reason, int voluntary_choice)
{
    return reward_apply_internal(target, source, points, reason,
                                 voluntary_choice, 0, NULL, 0);
}

int r2_reward_apply_once(const char *target, const char *source, int points,
                         const char *reason, int voluntary_choice)
{
    return reward_apply_internal(target, source, points, reason,
                                 voluntary_choice, 1, NULL, 0);
}

/* Reality owns the qualifying meal and stable key. Delivery never generates
   a voluntary activity choice (Reality delivers its food choice separately). */
int r2_reward_apply_food_once(const char *food, const char *meal_key,
                              int64_t occurred_at)
{
    if (!meal_key) return -1;
    return reward_apply_internal(food, "food_consumed", 2,
        "Food consumption completed and modeled fullness/satisfaction state was updated.",
        0, 0, meal_key, occurred_at);
}

int r2_reward_reconnect_history(int limit)
{
    PendingReward *pending = NULL;
    sqlite3_stmt *st = NULL;
    int rc, count = 0, linked = 0, replay_failed = 0;
    sqlite3_int64 last_seen_id = 0;
    if (!r2_log_is_initialized()) return -1;
    if (limit <= 0) limit = 100;
    if (limit > 500) limit = 500;

    pending = calloc((size_t)limit, sizeof(*pending));
    if (!pending) return -1;
    /* Walk the entire legacy backlog in fixed-size pages. A failed early link
       must not permanently starve later historical events. */
    for (;;) {
        count = 0;
        pthread_mutex_lock(&reward_lock);
        if (ensure_db_locked() != 0) {
            pthread_mutex_unlock(&reward_lock);
            free(pending);
            return -1;
        }
        rc = sqlite3_prepare_v2(reward_db,
            "SELECT id,COALESCE(log_event_id,0),memory_indexed,target,source,points,reason,occurred_at,modifier,expires_at,"
            "voluntary_choice,addiction_choice_indexed,reality_meal_key "
            "FROM reward_events WHERE (log_event_id IS NULL OR log_event_id=0 OR memory_indexed=0 "
            "OR (voluntary_choice=1 AND addiction_choice_indexed=0)) "
            "AND id>? ORDER BY id LIMIT ?", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, last_seen_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 2, limit);
        if (rc == SQLITE_OK) {
            while ((rc = sqlite3_step(st)) == SQLITE_ROW && count < limit) {
                PendingReward *item = &pending[count++];
                item->id = sqlite3_column_int64(st, 0);
                item->log_event_id = sqlite3_column_int64(st, 1);
                item->memory_indexed = sqlite3_column_int(st, 2);
                item->points = sqlite3_column_int(st, 5);
                if (copy_reward_text(st, 3, item->target, sizeof(item->target)) != 0 ||
                    copy_reward_text(st, 4, item->source, sizeof(item->source)) != 0 ||
                    copy_reward_text(st, 6, item->reason, sizeof(item->reason)) != 0 || !item->target[0]) {
                    fprintf(stderr, "[R2 Reward] Event %lld text exceeds the replay format or is unreadable.\n",
                            (long long)item->id);
                    item->target[0] = '\0';
                    replay_failed = 1;
                    continue;
                }
                item->occurred_at = sqlite3_column_int64(st, 7);
                item->modifier = sqlite3_column_int(st, 8);
                item->expires_at = sqlite3_column_int64(st, 9);
                item->voluntary_choice = sqlite3_column_int(st, 10);
                item->addiction_choice_indexed = sqlite3_column_int(st, 11);
                item->meal_key[0] = '\0';
                int keyed = sqlite3_column_type(st, 12) != SQLITE_NULL;
                if ((keyed && (sqlite3_column_type(st, 12) != SQLITE_TEXT ||
                               copy_reward_text(st, 12, item->meal_key, sizeof(item->meal_key)) != 0 ||
                               strlen(item->meal_key) != 32 ||
                               strspn(item->meal_key, "0123456789abcdef") != 32 ||
                               strcmp(item->source, "food_consumed") != 0 ||
                               item->voluntary_choice || item->points != 2 || item->modifier != 4 ||
                               strcmp(item->reason, "Food consumption completed and modeled fullness/satisfaction state was updated.") != 0 ||
                               item->occurred_at <= 0 || item->occurred_at > INT64_MAX - REWARD_DECAY_SECONDS ||
                               item->expires_at != item->occurred_at + REWARD_DECAY_SECONDS)) ||
                    (!keyed && strlen(item->target) > REWARD_ORDINARY_TARGET_MAX)) {
                    item->target[0] = '\0';
                    replay_failed = 1;
                }
            }
        }
        if (st) sqlite3_finalize(st);
        pthread_mutex_unlock(&reward_lock);
        if (rc != SQLITE_DONE && rc != SQLITE_ROW) {
            free(pending);
            return -1;
        }
        if (count == 0) break;
        last_seen_id = pending[count - 1].id;

        for (int i = 0; i < count; ++i) {
            PendingReward *item = &pending[i];
            if (!item->target[0]) continue;
            if (item->voluntary_choice && !item->addiction_choice_indexed) {
                if (reward_deliver_addiction_choice(item) != 0) {
                    fprintf(stderr,
                        "[R2 Reward] Cross-organ Addiction replay remains pending "
                        "for reward event %lld.\n", (long long)item->id);
                    replay_failed = 1;
                }
            }
            int64_t log_event_id = item->log_event_id > 0
                ? item->log_event_id : find_existing_log_event(item->id);
            if (log_event_id < 0) {
                replay_failed = 1;
                continue;
            }
            char summary[REWARD_TARGET_MAX + 128], details[REWARD_DETAILS_CAPACITY];
            format_reward_event(item, summary, sizeof(summary), details, sizeof(details));
            if (log_event_id <= 0)
                log_event_id = r2_log_event_with_memory(R2_LOG_WORLD,
                    "enjoyment_changed", summary, details, "Reward.c", 0);
            if (log_event_id <= 0) {
                replay_failed = 1;
                continue;
            }
            if (!item->memory_indexed || item->log_event_id <= 0) {
                int memory_indexed = ensure_reward_memory_pointer(log_event_id, summary);
                if (store_log_link(item->id, log_event_id, memory_indexed > 0) != 0 ||
                    memory_indexed <= 0)
                    replay_failed = 1;
                else
                    linked++;
            }
        }
    }
    free(pending);
    return replay_failed ? -1 : linked;
}

static double reward_remaining(sqlite3_int64 start, sqlite3_int64 end,
                               sqlite3_int64 now)
{
    if (end <= start || end <= now) return 0.0;
    if (now <= start) return 1.0;
    uint64_t duration = (uint64_t)end - (uint64_t)start;
    uint64_t remaining = (uint64_t)end - (uint64_t)now;
    return (double)remaining / (double)duration;
}

int r2_reward_current_modifier(const char *target)
{
    sqlite3_stmt *st = NULL;
    int result = 0;
    sqlite3_int64 now = (sqlite3_int64)time(NULL);
    if (!valid_text(target, REWARD_TARGET_MAX)) return 0;
    pthread_mutex_lock(&reward_lock);
    if (ensure_db_locked() == 0 &&
        sqlite3_prepare_v2(reward_db,
            "SELECT modifier,occurred_at,expires_at FROM reward_events "
            "WHERE target=? COLLATE NOCASE AND expires_at>? ORDER BY occurred_at DESC,id DESC LIMIT 1",
            -1, &st, NULL) == SQLITE_OK) {
        int rc = sqlite3_bind_text(st, 1, target, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, now);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            int modifier = sqlite3_column_int(st, 0);
            sqlite3_int64 start = sqlite3_column_int64(st, 1);
            sqlite3_int64 end = sqlite3_column_int64(st, 2);
            result = (int)(modifier * reward_remaining(start, end, now));
        }
    }
    if (st) sqlite3_finalize(st);
    pthread_mutex_unlock(&reward_lock);
    return result;
}

char *r2_reward_context(void)
{
    sqlite3_stmt *st = NULL;
    sqlite3_int64 now = (sqlite3_int64)time(NULL);

    pthread_mutex_lock(&reward_lock);
    if (ensure_db_locked() != 0) {
        pthread_mutex_unlock(&reward_lock);
        return strdup("Reward context unavailable: the reward database could not be opened.\n");
    }
    int rc = sqlite3_prepare_v2(reward_db,
        "SELECT points FROM reward_totals WHERE id=1", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(st);
        pthread_mutex_unlock(&reward_lock);
        return strdup("Reward context unavailable: the cumulative reward total could not be read.\n");
    }
    sqlite3_int64 total = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    st = NULL;

    char *out = NULL;
    size_t length = 0;
    FILE *stream = open_memstream(&out, &length);
    if (!stream) {
        pthread_mutex_unlock(&reward_lock);
        return NULL;
    }
    int failed = fprintf(stream,
        "LEARNING/REINFORCEMENT CONTEXT (simulated feedback, not objective worth):\n"
        "Cumulative points: %lld. Positive feedback is +1..+5; corrective feedback is at most -7.\n"
        "Temporary enjoyment modifiers decay over 30 minutes and must not be treated as permanent preferences.\n",
        (long long)total) < 0;

    rc = sqlite3_prepare_v2(reward_db,
        "SELECT target,points,reason,occurred_at,expires_at FROM reward_events "
        "ORDER BY occurred_at DESC,id DESC LIMIT 8", -1, &st, NULL);
    if (rc != SQLITE_OK) failed = 1;
    while (!failed && (rc = sqlite3_step(st)) == SQLITE_ROW) {
        const char *target = (const char *)sqlite3_column_text(st, 0);
        const char *reason = (const char *)sqlite3_column_text(st, 2);
        if ((target ? strlen(target) != (size_t)sqlite3_column_bytes(st, 0)
                    : sqlite3_column_type(st, 0) != SQLITE_NULL) ||
            (reason ? strlen(reason) != (size_t)sqlite3_column_bytes(st, 2)
                    : sqlite3_column_type(st, 2) != SQLITE_NULL)) {
            failed = 1;
            break;
        }
        int points = sqlite3_column_int(st, 1);
        sqlite3_int64 occurred = sqlite3_column_int64(st, 3);
        sqlite3_int64 expires = sqlite3_column_int64(st, 4);
        double remaining = reward_remaining(occurred, expires, now);
        long long modifier = (long long)(points * 2.0 * remaining);
        failed = fprintf(stream,
            "Recent: target=%s; points=%+d; temporary_modifier=%+lld; reason=%s\n",
            target ? target : "unknown", points, modifier, reason ? reason : "") < 0;
    }
    if (!failed && rc != SQLITE_DONE) failed = 1;
    sqlite3_finalize(st);
    if (fclose(stream) != 0) failed = 1;
    pthread_mutex_unlock(&reward_lock);
    if (!failed) return out;
    free(out);
    return strdup("Reward context unavailable: recent reward events could not be read completely.\n");
}

int r2_reward_review_diary(int64_t diary_entry_id, const char *entry)
{
    if (diary_entry_id <= 0 || !entry) return -1;
    /*
     * Diary feedback is intentionally generic. Do not hard-code a person's
     * name or a particular identity correction into R2's learning loop.
     * Successfully persisted diary entries receive the normal +1 signal.
     */
    char reason[160];
    snprintf(reason, sizeof(reason), "Diary entry #%lld was successfully persisted.",
             (long long)diary_entry_id);
    return r2_reward_apply("diary_writing", "diary_review", 1, reason, 0);
}
