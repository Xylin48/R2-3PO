#define _POSIX_C_SOURCE 200809L
#include "Addiction.h"
#include "Log.h"
#include "r2_diary.h"

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <sqlite3.h>

int r2_log_is_initialized(void) { return 0; }
int64_t r2_log_event_with_memory(R2LogCategory category, const char *event_type,
    const char *summary, const char *details, const char *source, int save_as_memory)
{
    (void)category; (void)event_type; (void)summary; (void)details;
    (void)source; (void)save_as_memory;
    return -1;
}

static int scalar_int(sqlite3 *db, const char *sql)
{
    sqlite3_stmt *st = NULL;
    int value = -1;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
        value = sqlite3_column_int(st, 0);
    if (st) sqlite3_finalize(st);
    return value;
}

int main(void)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/r2_addictions.db", R2_HOME);
    assert(mkdir(R2_ROOT, 0700) == 0 || errno == EEXIST);
    assert(mkdir(R2_HOME, 0700) == 0 || errno == EEXIST);

    sqlite3 *db = NULL;
    assert(sqlite3_open(path, &db) == SQLITE_OK);
    const char *legacy =
        "CREATE TABLE addiction_targets ("
        "target TEXT PRIMARY KEY COLLATE NOCASE,"
        "enjoyment INTEGER NOT NULL DEFAULT 50,"
        "status TEXT NOT NULL DEFAULT 'inactive',"
        "first_seen INTEGER NOT NULL,last_chosen INTEGER);"
        "INSERT INTO addiction_targets(target,enjoyment,status,first_seen,last_chosen)"
        " VALUES('old target',73,'inactive',100,NULL);"
        "CREATE TABLE addiction_events ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,target TEXT NOT NULL,"
        "event_kind TEXT NOT NULL,enjoyment INTEGER NOT NULL,occurred_at INTEGER NOT NULL);"
        "INSERT INTO addiction_events(target,event_kind,enjoyment,occurred_at)"
        " VALUES('old target','choice',73,100);";
    assert(sqlite3_exec(db, legacy, NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);

    assert(r2_addiction_init() == 0);

    /* A failed second write must roll back the target upsert and event insert
       together; otherwise the model can learn a choice it never recorded. */
    assert(sqlite3_open(path, &db) == SQLITE_OK);
    assert(sqlite3_exec(db,
        "CREATE TRIGGER fail_addiction_choice_timestamp "
        "BEFORE UPDATE OF last_chosen ON addiction_targets "
        "BEGIN SELECT RAISE(ABORT,'injected choice timestamp failure'); END;",
        NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    assert(r2_addiction_record_choice("old target", "activity", 22,
                                      "failure-injection", "must roll back") == -1);
    assert(sqlite3_open(path, &db) == SQLITE_OK);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_events WHERE source='failure-injection'") == 0);
    assert(scalar_int(db, "SELECT enjoyment FROM addiction_targets WHERE target='old target'") == 73);
    assert(sqlite3_exec(db, "DROP TRIGGER fail_addiction_choice_timestamp;", NULL, NULL, NULL) == SQLITE_OK);

    /* A failed event insert must not leave a changed enjoyment score behind. */
    assert(sqlite3_exec(db,
        "CREATE TRIGGER fail_addiction_enjoyment_event "
        "BEFORE INSERT ON addiction_events WHEN NEW.event_kind='enjoyment' "
        "BEGIN SELECT RAISE(ABORT,'injected enjoyment event failure'); END;",
        NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    assert(r2_addiction_rate_enjoyment("old target", "activity", 11,
                                       "failure-injection", "must roll back") == -1);
    assert(sqlite3_open(path, &db) == SQLITE_OK);
    assert(scalar_int(db, "SELECT enjoyment FROM addiction_targets WHERE target='old target'") == 73);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_events WHERE event_kind='enjoyment'") == 0);
    assert(sqlite3_exec(db, "DROP TRIGGER fail_addiction_enjoyment_event;", NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_exec(db,
        "CREATE TRIGGER ignore_preference_update BEFORE UPDATE OF enjoyment ON addiction_targets "
        "WHEN OLD.target='old target' BEGIN SELECT RAISE(IGNORE); END;",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_addiction_rate_enjoyment("old target", "activity", 11,
                                      "ignored-preference", "must not record") == -1);
    assert(r2_addiction_record_choice("old target", "activity", 11,
                                      "ignored-preference", "must not record") == -1);
    assert(scalar_int(db, "SELECT enjoyment FROM addiction_targets WHERE target='old target'") == 73);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_events WHERE source='ignored-preference'") == 0);
    assert(sqlite3_exec(db, "DROP TRIGGER ignore_preference_update;", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);

    assert(r2_addiction_record_choice("old target", "activity", 73,
                                      "legacy-smoke", "new write after migration") == 0);
    r2_addiction_shutdown();

    assert(sqlite3_open(path, &db) == SQLITE_OK);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_events") == 2);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_events WHERE source='legacy-smoke'") == 1);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_targets WHERE target='old target' AND enjoyment=73") == 1);

    sqlite3_stmt *st = NULL;
    assert(sqlite3_prepare_v2(db, "PRAGMA table_info(addiction_events)",
                              -1, &st, NULL) == SQLITE_OK);
    int has_source = 0, has_details = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char *name = sqlite3_column_text(st, 1);
        if (name && strcmp((const char *)name, "source") == 0) has_source = 1;
        if (name && strcmp((const char *)name, "details") == 0) has_details = 1;
    }
    sqlite3_finalize(st);
    assert(has_source && has_details);
    assert(sqlite3_exec(db,
        "CREATE TRIGGER skip_choice BEFORE INSERT ON addiction_events "
        "WHEN NEW.target='skip' BEGIN SELECT RAISE(IGNORE); END;", NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_addiction_record_choice("skip", "activity", 66, "fixture", NULL) == -1);
    assert(r2_addiction_rate_enjoyment("skip", "activity", 66, "fixture", NULL) == -1);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_targets WHERE target='skip'") == 0);
    char target[257];
    memset(target, 't', sizeof(target) - 1);
    strcpy(target + 240, "LONG-TARGET-END");
    assert(r2_addiction_record_choice(target, "complete-kind", 66,
        "reinforcement", "reward_event_id=7; previous format") == 0);
    assert(r2_addiction_record_choice(target, "complete-kind", 66,
        "reinforcement", "reward_event_id=7; complete format") == 0);
    assert(r2_addiction_record_choice(target, "complete-kind", 66,
        "reinforcement", "reward_event_id=70; independent choice") == 0);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_events WHERE source='reinforcement'") == 2);
    char *report = r2_addiction_report();
    assert(report && strstr(report, target));
    free(report);

    /* Replay an older choice after a recent choice. The original event
       dates, earliest known encounter and newest choice must remain distinct. */
    assert(r2_addiction_record_choice("late choice", "activity", 80, "fixture", NULL) == 0);
    assert(r2_addiction_record_choice_at("late choice", "activity", 80,
        "reinforcement", "reward_event_id=800; original", 100) == 0);
    assert(r2_addiction_record_choice_at("late choice", "activity", 80,
        "reinforcement", "reward_event_id=800; retry", 100) == 0);
    assert(r2_addiction_record_choice_at("late choice", "activity", 80,
        "reinforcement", "reward_event_id=801; later original", 200) == 0);
    assert(scalar_int(db, "SELECT count(*) FROM addiction_events WHERE target='late choice'") == 3);
    assert(scalar_int(db, "SELECT count(*) FROM addiction_events WHERE target='late choice' "
                          "AND source='reinforcement' AND occurred_at IN (100,200)") == 2);
    assert(scalar_int(db, "SELECT first_seen=100 AND last_chosen>200 FROM addiction_targets "
                          "WHERE target='late choice'") == 1);
    assert(r2_addiction_record_choice_at("unknown occurrence", "activity", 80,
        "reinforcement", "reward_event_id=802; unknown original date", 0) == 0);
    assert(scalar_int(db, "SELECT count(*) FROM addiction_events WHERE target='unknown occurrence' "
                          "AND occurred_at=0") == 1);
    assert(scalar_int(db, "SELECT first_seen=0 AND last_chosen IS NULL FROM addiction_targets "
                          "WHERE target='unknown occurrence'") == 1);
    report = r2_addiction_report();
    assert(report && strstr(report, "late choice [activity] enjoyment=80/100; choices/14d=1;") &&
           strstr(report, "unknown occurrence [activity] enjoyment=80/100; choices/14d=0;"));
    free(report);

    /* A coherent current label must age even if no new choice is written.
       The report remains read-only; an actual evaluation write can then
       record the transition without changing the underlying occurrences. */
    int64_t now = (int64_t)time(NULL);
    assert(now > 30 * 86400);
    assert(r2_addiction_rate_enjoyment("ageing habit", "activity", 80, "fixture", NULL) == 0);
    for (int i = 0; i < 8; ++i)
        assert(r2_addiction_record_choice_at("ageing habit", "activity", 80, "fixture",
            NULL, now - (1 + 2 * (i % 3)) * 86400) == 0);
    assert(scalar_int(db, "SELECT status='active' FROM addiction_targets WHERE target='ageing habit'") == 1);
    assert(sqlite3_exec(db,
        "UPDATE addiction_events SET occurred_at=occurred_at-30*86400 WHERE target='ageing habit';"
        "UPDATE addiction_targets SET first_seen=first_seen-30*86400,last_chosen=last_chosen-30*86400 "
        "WHERE target='ageing habit';", NULL, NULL, NULL) == SQLITE_OK);
    report = r2_addiction_report();
    assert(report && strstr(report, "ageing habit [activity] enjoyment=80/100; choices/14d=0; "
                                    "choice_days=0; status=dormant; last_recorded_status=active"));
    free(report);
    assert(scalar_int(db, "SELECT status='active' FROM addiction_targets WHERE target='ageing habit'") == 1);
    assert(r2_addiction_rate_enjoyment("ageing habit", "activity", 80, "fixture", NULL) == 0);
    assert(scalar_int(db, "SELECT status='dormant' FROM addiction_targets WHERE target='ageing habit'") == 1);
    report = r2_addiction_report();
    assert(report && strstr(report, "ageing habit [activity] enjoyment=80/100; choices/14d=0; "
                                    "choice_days=0; status=dormant\n"));
    free(report);
    assert(r2_addiction_record_choice("ageing habit", "activity", 80, "fixture", NULL) == 0);
    assert(scalar_int(db, "SELECT status='inactive' FROM addiction_targets WHERE target='ageing habit'") == 1);
    /* An exact unknown score is different from a measured neutral score,
       and replay of an older acknowledged meal must not overwrite a rating. */
    const char *choice = "00000000000000000000000000000001";
    const char *rating = "00000000000000000000000000000002";
    const char *second = "00000000000000000000000000000003";
    assert(r2_addiction_deliver_food_once("receipt meal", choice, -1, 0, "same details", now-100) == 0);
    assert(r2_addiction_deliver_food_once("receipt meal", choice, 50, 0, "same details", now-100) == -1);
    assert(sqlite3_exec(db,
        "CREATE TRIGGER rewrite_food_target AFTER UPDATE OF status ON addiction_targets "
        "WHEN NEW.target='receipt meal' BEGIN UPDATE addiction_targets SET enjoyment=10 WHERE target=NEW.target; END;",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_addiction_deliver_food_once("receipt meal", rating, 90, 1, "rating", now-90) == -1);
    assert(scalar_int(db, "SELECT enjoyment FROM addiction_targets WHERE target='receipt meal'") == 50);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_events WHERE target='receipt meal'") == 1);
    assert(sqlite3_exec(db, "DROP TRIGGER rewrite_food_target", NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_addiction_deliver_food_once("receipt meal", rating, 90, 1, "rating", now-90) == 0);
    assert(r2_addiction_deliver_food_once("receipt meal", choice, -1, 0, "same details", now-100) == 0);
    assert(scalar_int(db, "SELECT enjoyment FROM addiction_targets WHERE target='receipt meal'") == 90);
    assert(r2_addiction_deliver_food_once("receipt meal", second, 90, 0, "second meal", now-80) == 0);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_events WHERE target='receipt meal' AND event_kind='choice'") == 2);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_events WHERE target='receipt meal' "
        "AND enjoyment=50 AND reality_food_score=-1") == 1);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_events WHERE target='old target' "
        "AND reality_food_key IS NOT NULL") == 0);
    r2_addiction_shutdown();
    assert(r2_addiction_init() == 0);
    assert(r2_addiction_deliver_food_once("receipt meal", rating, 90, 1, "rating", now-90) == 0);
    assert(r2_addiction_deliver_food_once("receipt meal", rating, 89, 1, "rating", now-90) == -1);
    assert(scalar_int(db, "SELECT COUNT(*) FROM addiction_events WHERE target='receipt meal'") == 3);
    r2_addiction_shutdown();
    sqlite3_close(db);
    puts("Addiction legacy-schema migration smoke passed.");
    return 0;
}
