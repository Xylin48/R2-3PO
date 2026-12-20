#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define R2_HOME "."
#include "../Reward.c"

/* Isolate reward persistence from the rest of the robot during this schema test. */
int r2_log_is_initialized(void) { return 0; }
int64_t r2_log_event_with_memory(R2LogCategory category, const char *event_type,
    const char *summary, const char *details, const char *source, int save_as_memory)
{
    (void)category; (void)event_type; (void)summary; (void)details;
    (void)source; (void)save_as_memory;
    return -1;
}
int r2_save_memory(const char *memory, const char *category)
{
    (void)memory; (void)category;
    return 0;
}
int r2_addiction_record_choice_at(const char *target, const char *target_type,
    int enjoyment_0_100, const char *source, const char *details, int64_t occurred_at)
{
    (void)target; (void)target_type; (void)enjoyment_0_100;
    (void)source; (void)details; (void)occurred_at;
    return 0;
}

static int scalar(sqlite3 *db, const char *sql)
{
    sqlite3_stmt *st = NULL;
    int value = -1;
    assert(sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW);
    value = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return value;
}

int main(void)
{
    char root[] = "/tmp/r2-reward-legacy-schema-smoke-XXXXXX";
    assert(mkdtemp(root) && chdir(root) == 0);

    sqlite3 *legacy = NULL;
    assert(sqlite3_open(REWARD_DB_PATH, &legacy) == SQLITE_OK);
    assert(sqlite3_exec(legacy,
        "CREATE TABLE reward_totals (id INTEGER PRIMARY KEY CHECK(id=1), points INTEGER NOT NULL DEFAULT 0);"
        "INSERT INTO reward_totals(id,points) VALUES(1,4);"
        "CREATE TABLE reward_events ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,target TEXT NOT NULL,source TEXT NOT NULL,"
        "points INTEGER NOT NULL CHECK(points BETWEEN -7 AND 5 AND points<>0),"
        "reason TEXT NOT NULL,occurred_at INTEGER NOT NULL,modifier INTEGER NOT NULL,expires_at INTEGER NOT NULL);"
        "INSERT INTO reward_events(target,source,points,reason,occurred_at,modifier,expires_at)"
        " VALUES('old target','old source',1,'preserve this row',100,2,1900);"
        "CREATE TABLE reward_once_keys (target TEXT NOT NULL,source TEXT NOT NULL,PRIMARY KEY(target,source));"
        "INSERT INTO reward_once_keys(target,source) VALUES('old target','old key');",
        NULL, NULL, NULL) == SQLITE_OK);
    /* A suppressed migration update must not publish an incomplete ledger. */
    assert(sqlite3_exec(legacy,
        "CREATE TRIGGER ignore_total_migration BEFORE UPDATE ON reward_totals "
        "BEGIN SELECT RAISE(IGNORE); END;",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_reward_init() == -1);
    assert(reward_db == NULL);
    assert(scalar(legacy, "SELECT COUNT(*) FROM pragma_table_info('reward_totals') WHERE name='updated_at'") == 0);
    assert(scalar(legacy, "SELECT points FROM reward_totals WHERE id=1") == 4);
    assert(sqlite3_exec(legacy, "DROP TRIGGER ignore_total_migration;", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(legacy);

    /* A missing Life Log is an unavailable connection, not evidence that a
       reward never had an event. Do not create duplicate history on retry. */
    assert(find_existing_log_event(42) == -1);

    /* Opening an older ledger must add missing fields without replacing history. */
    assert(r2_reward_init() == 0);
    assert(r2_reward_apply("new target", "new source", 1,
                           "write after additive migration", 0) == 0);
    assert(r2_reward_apply_once("once target", "once source", 2,
                                "legacy idempotency schema", 0) == 0);
    assert(r2_reward_apply_once("once target", "once source", 2,
                                "legacy idempotency schema", 0) == 1);

    assert(scalar(reward_db, "SELECT points FROM reward_totals WHERE id=1") == 7);
    assert(scalar(reward_db, "SELECT COUNT(*) FROM reward_events WHERE target='old target' AND reason='preserve this row'") == 1);
    assert(scalar(reward_db, "SELECT COUNT(*) FROM reward_events") == 3);
    assert(reward_column_exists("reward_totals", "updated_at"));
    assert(reward_column_exists("reward_events", "log_event_id"));
    assert(reward_column_exists("reward_events", "memory_indexed"));
    assert(reward_column_exists("reward_once_keys", "created_at"));
    assert(scalar(reward_db, "SELECT updated_at>0 FROM reward_totals WHERE id=1") == 1);
    assert(scalar(reward_db, "SELECT created_at=0 FROM reward_once_keys WHERE target='old target' AND source='old key'") == 1);
    assert(scalar(reward_db, "SELECT COUNT(*) FROM reward_once_keys WHERE target='old target' AND source='old key'") == 1);
    assert(scalar(reward_db, "SELECT COUNT(*) FROM reward_once_keys WHERE target='once target' AND source='once source'") == 1);

    assert(sqlite3_exec(reward_db,
        "CREATE TRIGGER skip_reward BEFORE INSERT ON reward_events WHEN NEW.target='skip' "
        "BEGIN SELECT RAISE(IGNORE); END;", NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_reward_apply_once("skip", "once", 1, "not committed", 0) == -1);
    assert(scalar(reward_db, "SELECT points FROM reward_totals WHERE id=1") == 7);
    assert(scalar(reward_db, "SELECT COUNT(*) FROM reward_once_keys WHERE target='skip'") == 0);
    assert(sqlite3_exec(reward_db, "DROP TRIGGER skip_reward", NULL, NULL, NULL) == SQLITE_OK);
    char reason[1025];
    memset(reason, 'a', sizeof(reason) - 1);
    strcpy(reason + 1007, "REWARD-REASON-END");
    for (int i = 0; i < 8; ++i)
        assert(r2_reward_apply("complete record", "fixture", 1, reason, 0) == 0);
    char *context = r2_reward_context();
    assert(context);
    const char *match = context;
    for (int i = 0; i < 8; ++i) {
        match = strstr(match, "REWARD-REASON-END");
        assert(match);
        ++match;
    }
    free(context);

    /* Exact occurrence receipts survive restart and never refresh an old
       modifier. Two meals with the same name are separate outcomes. */
    const char *k1 = "00000000000000000000000000000001";
    const char *k2 = "00000000000000000000000000000002";
    int64_t old = (int64_t)time(NULL) - 3600;
    int total = scalar(reward_db, "SELECT points FROM reward_totals WHERE id=1");
    /* A trigger can rewrite a successful UPDATE without an SQLite error.
       The keyed reward must not acknowledge an incorrect cumulative total. */
    assert(sqlite3_exec(reward_db,
        "CREATE TRIGGER rewrite_meal_total AFTER UPDATE OF points ON reward_totals "
        "BEGIN UPDATE reward_totals SET points=NEW.points-1 WHERE id=NEW.id; END;",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_reward_apply_food_once("delayed meal", k1, old) == -1);
    assert(scalar(reward_db, "SELECT points FROM reward_totals WHERE id=1") == total);
    assert(scalar(reward_db, "SELECT COUNT(*) FROM reward_events WHERE reality_meal_key IS NOT NULL") == 0);
    assert(sqlite3_exec(reward_db, "DROP TRIGGER rewrite_meal_total", NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_reward_apply_food_once("delayed meal", k1, old) == 0);
    assert(r2_reward_current_modifier("delayed meal") == 0);
    assert(r2_reward_apply_food_once("delayed meal", k2, old) == 0);
    assert(r2_reward_apply_food_once("delayed meal", k1, old) == 1);
    assert(r2_reward_apply_food_once("delayed meal", k1, old + 1) == -1);
    assert(r2_reward_apply_food_once("other meal", k1, old) == -1);
    assert(scalar(reward_db, "SELECT points FROM reward_totals WHERE id=1") == total + 4);
    assert(scalar(reward_db, "SELECT COUNT(*) FROM reward_events WHERE target='delayed meal' "
        "AND expires_at=occurred_at+1800 AND voluntary_choice=0") == 2);
    assert(scalar(reward_db, "SELECT COUNT(*) FROM reward_events WHERE target='old target' "
        "AND reality_meal_key IS NULL") == 1);
    assert(r2_reward_apply("ordered meal", "fixture", -3, "newer correction", 0) == 0);
    assert(r2_reward_apply_food_once("ordered meal", "00000000000000000000000000000003",
        (int64_t)time(NULL)-60) == 0);
    int current = r2_reward_current_modifier("ordered meal");
    assert(current >= -6 && current <= -5);
    assert(sqlite3_exec(reward_db,
        "INSERT INTO reward_once_keys(target,source,created_at) VALUES('delayed meal','food_consumed',0)",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_reward_apply_once("delayed meal", "food_consumed", 1, "ordinary once", 0) == 0);
    assert(scalar(reward_db, "SELECT COUNT(*) FROM reward_once_keys k JOIN reward_events e "
        "ON e.id=k.reward_event_id WHERE k.target='delayed meal' AND e.reality_meal_key IS NULL") == 1);
    r2_reward_shutdown();
    assert(r2_reward_init() == 0);
    total = scalar(reward_db, "SELECT points FROM reward_totals WHERE id=1");
    assert(r2_reward_apply_food_once("delayed meal", k2, old) == 1);
    assert(scalar(reward_db, "SELECT points FROM reward_totals WHERE id=1") == total);
    r2_reward_shutdown();
    assert(unlink(REWARD_DB_PATH) == 0);
    assert(chdir("/") == 0 && rmdir(root) == 0);
    puts("Reward ledger additive migration preserved legacy rows and allowed writable/idempotent operations.");
    return 0;
}
