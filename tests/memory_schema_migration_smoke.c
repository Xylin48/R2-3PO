#define _GNU_SOURCE
#define main r2_program_main
#include "../r2.c"
#undef main

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef R2_ROOT
#error R2_ROOT must be set to an isolated test directory
#endif

static int migration_step_budget(void *remaining)
{
    return --*(int *)remaining <= 0;
}

int main(void)
{
    if (mkdir(R2_ROOT, 0755) != 0 && errno != EEXIST) {
        perror("mkdir R2_ROOT");
        return 1;
    }
    if (mkdir(R2_HOME, 0755) != 0 && errno != EEXIST) {
        perror("mkdir R2_HOME");
        return 1;
    }

    sqlite3 *legacy = NULL;
    assert(sqlite3_open(DB_PATH, &legacy) == SQLITE_OK);
    char *error = NULL;
    int rc = sqlite3_exec(legacy,
        "CREATE TABLE memories ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "content TEXT NOT NULL,"
        "source TEXT NOT NULL,"
        "timestamp TEXT NOT NULL);"
        "INSERT INTO memories(content,source,timestamp) VALUES("
        "'Mother is an important relationship',"
        "'relationship',"
        "'2025-10-01T12:34:56');",
        NULL, NULL, &error);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "Could not create legacy fixture: %s\n",
                error ? error : sqlite3_errmsg(legacy));
        sqlite3_free(error);
        sqlite3_close(legacy);
        return 1;
    }
    /* SQLite reports success for a BEFORE UPDATE RAISE(IGNORE). The
       migration must not commit empty canonical columns over real history. */
    assert(sqlite3_exec(legacy,
        "CREATE TRIGGER ignore_legacy_backfill BEFORE UPDATE ON memories "
        "BEGIN SELECT RAISE(IGNORE); END;", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(legacy);
    assert(init_db() == -1);
    assert(db_column_exists(db, "memories", "memory") == 0);
    assert(db_column_exists(NULL, "memories", "memory") == -1);
    assert(sqlite3_close(db) == SQLITE_OK);
    db = NULL;
    assert(sqlite3_open(DB_PATH, &legacy) == SQLITE_OK);
    assert(sqlite3_exec(legacy, "DROP TRIGGER ignore_legacy_backfill;"
                        "CREATE TRIGGER rewrite_legacy_backfill AFTER UPDATE OF memory ON memories "
                        "BEGIN UPDATE memories SET memory='rewritten legacy evidence' WHERE id=NEW.id; END;",
                        NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(legacy);
    assert(init_db() == -1);
    assert(db_column_exists(db, "memories", "memory") == 0);
    assert(sqlite3_close(db) == SQLITE_OK);
    db = NULL;
    assert(sqlite3_open(DB_PATH, &legacy) == SQLITE_OK);
    assert(sqlite3_exec(legacy, "DROP TRIGGER rewrite_legacy_backfill;",
                        NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(legacy);

    assert(init_db() == 0);

    sqlite3_stmt *st = NULL;
    assert(sqlite3_prepare_v2(db,
        "SELECT memory,category,created_at,updated_at FROM memories WHERE id=1",
        -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW);
    const char *memory = (const char *)sqlite3_column_text(st, 0);
    const char *category = (const char *)sqlite3_column_text(st, 1);
    const char *created = (const char *)sqlite3_column_text(st, 2);
    const char *updated = (const char *)sqlite3_column_text(st, 3);
    assert(memory && !strcmp(memory, "Mother is an important relationship"));
    assert(category && !strcmp(category, "relationship"));
    assert(created && !strcmp(created, "2025-10-01T12:34:56"));
    assert(updated && !strcmp(updated, "2025-10-01T12:34:56"));
    sqlite3_finalize(st);

    /* An additive migration leaves legacy NOT NULL columns in place. A real
       save must still satisfy those old constraints and keep old readers useful. */
    assert(save_memory("New memory after legacy migration", "relationship") == 0);
    assert(sqlite3_prepare_v2(db,
        "SELECT memory,category,created_at,updated_at,content,source,timestamp "
        "FROM memories WHERE memory='New memory after legacy migration'",
        -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(st, 0),
                   "New memory after legacy migration"));
    assert(!strcmp((const char *)sqlite3_column_text(st, 1), "relationship"));
    assert(sqlite3_column_text(st, 2) && sqlite3_column_text(st, 3));
    assert(!strcmp((const char *)sqlite3_column_text(st, 4),
                   "New memory after legacy migration"));
    assert(!strcmp((const char *)sqlite3_column_text(st, 5), "relationship"));
    assert(sqlite3_column_text(st, 6) &&
           strlen((const char *)sqlite3_column_text(st, 6)) > 0);
    sqlite3_finalize(st);

    /* A successful statement is not evidence that its exact text survived
       triggers. Both canonical and legacy insert fields must survive. */
    assert(db_exec("CREATE TRIGGER rewrite_memory_insert AFTER INSERT ON memories "
                   "BEGIN UPDATE memories SET memory='rewritten' WHERE id=NEW.id; END;") == 0);
    assert(save_memory("Rejected canonical insert", "relationship") == -1);
    assert(db_exec("DROP TRIGGER rewrite_memory_insert;"
                   "CREATE TRIGGER rewrite_memory_alias AFTER INSERT ON memories "
                   "BEGIN UPDATE memories SET content='rewritten' WHERE id=NEW.id; END;") == 0);
    assert(save_memory("Rejected alias insert", "relationship") == -1);
    assert(db_exec("DROP TRIGGER rewrite_memory_alias;"
                   "CREATE TRIGGER ignored_memory_insert BEFORE INSERT ON memories "
                   "BEGIN SELECT RAISE(IGNORE); END;") == 0);
    assert(save_memory("Ignored insert", "relationship") == -1);
    assert(db_exec("DROP TRIGGER ignored_memory_insert;") == 0);
    assert(sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM memories;", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 2);
    sqlite3_finalize(st);

    /* Duplicate history is retained, not collapsed. A partial ignored
       refresh or rewritten identity must roll back the entire refresh. */
    assert(db_exec("INSERT INTO memories(content,source,timestamp,memory,category,created_at,updated_at) "
                   "SELECT content,source,timestamp,memory,category,created_at,updated_at "
                   "FROM memories WHERE id=1;"
                   "CREATE TRIGGER ignore_one_refresh BEFORE UPDATE OF updated_at ON memories "
                   "WHEN OLD.id=1 BEGIN SELECT RAISE(IGNORE); END;") == 0);
    assert(save_memory("Mother is an important relationship", "relationship") == -1);
    assert(db_exec("DROP TRIGGER ignore_one_refresh;"
                   "CREATE TRIGGER rewrite_refresh AFTER UPDATE OF updated_at ON memories "
                   "WHEN OLD.id=1 BEGIN UPDATE memories SET memory='rewritten' WHERE id=NEW.id; END;") == 0);
    assert(save_memory("Mother is an important relationship", "relationship") == -1);
    assert(db_exec("DROP TRIGGER rewrite_refresh;"
                   "CREATE TRIGGER rewrite_refresh_time AFTER UPDATE OF updated_at ON memories "
                   "WHEN OLD.id=1 BEGIN UPDATE memories SET updated_at='wrong' WHERE id=NEW.id; END;") == 0);
    assert(save_memory("Mother is an important relationship", "relationship") == -1);
    assert(db_exec("DROP TRIGGER rewrite_refresh_time;") == 0);
    assert(sqlite3_prepare_v2(db,
        "SELECT COUNT(*) FROM memories WHERE memory='Mother is an important relationship' "
        "AND updated_at='2025-10-01T12:34:56';", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 2);
    sqlite3_finalize(st);
    assert(save_memory("Mother is an important relationship", "relationship") == 0);
    assert(sqlite3_prepare_v2(db,
        "SELECT COUNT(*) FROM memories WHERE memory='Mother is an important relationship' "
        "AND updated_at!='2025-10-01T12:34:56' AND created_at='2025-10-01T12:34:56';",
        -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 2);
    sqlite3_finalize(st);

    /* Legacy backfill must look up each staged value by its original ID.
       A full staging scan per row exceeds this SQLite instruction budget
       by orders of magnitude, independently of machine speed. */
    assert(db_exec("WITH RECURSIVE rows(n) AS ("
                   "SELECT 1 UNION ALL SELECT n+1 FROM rows WHERE n<8192) "
                   "INSERT INTO memories(content,source,timestamp) "
                   "SELECT 'legacy note '||n,'legacy_bulk','time-'||n FROM rows;") == 0);
    int remaining_steps = 3000;
    sqlite3_progress_handler(db, 1000, migration_step_budget, &remaining_steps);
    assert(db_exec("BEGIN IMMEDIATE;") == 0);
    assert(migrate_memory_schema() == 0);
    assert(db_exec("COMMIT;") == 0);
    sqlite3_progress_handler(db, 0, NULL, NULL);
    assert(sqlite3_prepare_v2(db,
        "SELECT COUNT(*) FROM memories WHERE source='legacy_bulk' AND memory=content "
        "AND category=source AND created_at=timestamp AND updated_at=timestamp;",
        -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 8192);
    sqlite3_finalize(st);

    assert(sqlite3_close(db) == SQLITE_OK);
    db = NULL;
    puts("Legacy memory schema migration preserved content, category, and timestamps.");
    return 0;
}
