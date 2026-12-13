/* Include the production implementation so this test exercises its real
   legacy-schema migration and insert helper against SQLite. */
#include "../Visual.c"

#include <assert.h>
#include <stdio.h>
#include <unistd.h>

/* These inference/logging dependencies are not exercised by this database
   migration test; keep the test local and independent of an Ollama server. */
int r2_ollama_context_tokens(void) { return 8192; }
int r2_ollama_chat_url(char *out, size_t out_cap)
{
    if (!out || out_cap < sizeof("http://127.0.0.1:11434")) return -1;
    snprintf(out, out_cap, "%s", "http://127.0.0.1:11434");
    return 0;
}
int r2_ollama_vision_request_begin(void) { return 1; }
void r2_ollama_vision_request_end(void) {}
int r2_ollama_vision_request_should_abort(void) { return 0; }
int64_t r2_log_sensory(const char *sense, const char *observation,
                       const char *details, const char *source)
{
    (void)sense; (void)observation; (void)details; (void)source;
    return 1;
}

int r2_log_is_initialized(void) { return 0; }
int64_t r2_log_save_visual_once(const char *key, const char *description, const char *source)
{
    (void)key; (void)description; (void)source;
    return -1;
}

int r2_log_save_shared_sensory(sqlite3 *peer, const char *type, const char *summary,
                              const char *details, const char *source,
                              int (*save)(sqlite3 *, int64_t, void *), void *context)
{
    (void)peer; (void)type; (void)summary; (void)details; (void)source;
    (void)save; (void)context;
    return 1;
}

static int visit_legacy_visual(void *context, int64_t id, const char *row, size_t length)
{
    int *count = context;
    assert(id == 1);
    assert(length == strlen(row));
    assert(strcmp(row, "[2020-01-02T03:04:05Z] source=legacy-camera model=unknown "
                       "image=/legacy/old.jpg\nold frame\n\n") == 0);
    ++*count;
    return 0;
}

typedef struct {
    int count;
    int64_t previous_id;
} VisualRecallFixture;

static int visit_recall_fixture(void *context, int64_t id, const char *row, size_t length)
{
    VisualRecallFixture *fixture = context;
    assert(fixture->count < 2 && id > 0 && length == strlen(row));
    assert(strstr(row, "source=visual-recall-fixture"));
    if (fixture->count == 0)
        assert(strstr(row, "newer complete observation"));
    else {
        assert(id < fixture->previous_id);
        assert(strstr(row, "older complete caf\xC3\xA9 observation"));
    }
    fixture->previous_id = id;
    ++fixture->count;
    return 0;
}

static void check_malformed_visual_retrieval(void)
{
    const char *paths[] = {"/recall/older.jpg", "/recall/nul.jpg",
                           "/recall/newer.jpg", "/recall/invalid.jpg"};
    const char *descriptions[] = {"older complete caf\xC3\xA9 observation", "bad nul fixture",
                                  "newer complete observation", "bad utf8 fixture"};
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i)
        assert(visual_insert_compat(visual_db, "2026-10-16T07:00:00Z", "visual-recall-fixture",
            paths[i], "fixture model", NULL, descriptions[i],
            640, 480, 7, 123456, 0, NULL, 0) == SQLITE_DONE);
    assert(sqlite3_exec(visual_db,
        "UPDATE r2_visual_experiences SET description='bad'||char(0)||'tail' "
        "WHERE image_path='/recall/nul.jpg';"
        "UPDATE r2_visual_experiences SET description=CAST(X'FF' AS TEXT) "
        "WHERE image_path='/recall/invalid.jpg';", NULL, NULL, NULL) == SQLITE_OK);

    VisualRecallFixture fixture = {0};
    assert(r2_visual_visit_search("visual-recall-fixture", 2,
        visit_recall_fixture, &fixture) == 1 && fixture.count == 2);
    fixture = (VisualRecallFixture){0};
    assert(r2_visual_visit_recent(2, visit_recall_fixture, &fixture) == 1 &&
        fixture.count == 2);
    assert(!r2_visual_search("visual-recall-fixture", 2));
    char *valid = r2_visual_search("older complete", 2);
    assert(valid && strstr(valid, descriptions[0]));
    free(valid);

    sqlite3_stmt *st = NULL;
    assert(sqlite3_prepare_v2(visual_db,
        "SELECT hex(description) FROM r2_visual_experiences WHERE image_path='/recall/invalid.jpg'",
        -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(st, 0), "FF"));
    assert(sqlite3_finalize(st) == SQLITE_OK);
    assert(sqlite3_exec(visual_db,
        "DELETE FROM r2_visual_experiences WHERE source='visual-recall-fixture'",
        NULL, NULL, NULL) == SQLITE_OK);
}

int main(void)
{
    char root[] = "/tmp/r2-visual-legacy-smoke-XXXXXX";
    assert(mkdtemp(root));
    char path[PATH_MAX], library[PATH_MAX];
    assert(snprintf(path, sizeof(path), "%s/legacy.db", root) < (int)sizeof(path));
    assert(snprintf(library, sizeof(library), "%s/archive", root) < (int)sizeof(library));
    assert(unsetenv("DISPLAY") == 0);
    sqlite3 *legacy_db = NULL;
    assert(sqlite3_open(path, &legacy_db) == SQLITE_OK);

    assert(sqlite3_exec(legacy_db,
        "CREATE TABLE r2_visual_experiences ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "created_at TEXT,"
        "timestamp TEXT NOT NULL,"
        "file_path TEXT,"
        "path TEXT NOT NULL,"
        "source TEXT NOT NULL,"
        "description TEXT NOT NULL);"
        "INSERT INTO r2_visual_experiences(created_at,timestamp,file_path,path,source,description) "
        "VALUES('2020-01-02T03:04:05Z','2020-01-02T03:04:05Z',"
        "'/legacy/old.jpg','/legacy/old.jpg','legacy-camera','old frame'),"
        "(NULL,'2020-02-03T04:05:06Z','','/legacy/alternate.jpg','another camera','alternate aliases');",
        NULL, NULL, NULL) == SQLITE_OK);

    assert(sqlite3_exec(legacy_db,
        "CREATE TABLE r2_visual_pending_archives ("
        "id INTEGER PRIMARY KEY,image_path TEXT NOT NULL UNIQUE,created_utc TEXT NOT NULL,"
        "source TEXT NOT NULL,model TEXT NOT NULL,prompt TEXT,description TEXT NOT NULL,"
        "width INTEGER NOT NULL,height INTEGER NOT NULL,frame_number INTEGER NOT NULL,"
        "frame_timestamp INTEGER NOT NULL,jpeg BLOB NOT NULL);"
        "INSERT INTO r2_visual_pending_archives VALUES(91,'/legacy/missing.jpg','original date',"
        "'original source','original model','original question','original interpretation',"
        "640,480,7,123456,X'001122FF');", NULL, NULL, NULL) == SQLITE_OK);

    assert(sqlite3_exec(legacy_db, "CREATE TRIGGER deny_backfill "
        "BEFORE UPDATE ON r2_visual_experiences BEGIN SELECT RAISE(ABORT, 'fixture'); END",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(legacy_db) == SQLITE_OK);
    assert(r2_visual_init(path, library) == -1 && !r2_visual_is_initialized());
    assert(sqlite3_open(path, &legacy_db) == SQLITE_OK);
    assert(!visual_column_exists(legacy_db, "created_utc"));
    assert(!visual_column_exists(legacy_db, "life_log_event_id"));
    sqlite3_stmt *migration = NULL;
    assert(sqlite3_prepare_v2(legacy_db, "SELECT withdrawn FROM r2_visual_pending_archives",
        -1, &migration, NULL) == SQLITE_ERROR);
    sqlite3_finalize(migration);
    assert(sqlite3_exec(legacy_db, "DROP TRIGGER deny_backfill", NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_exec(legacy_db, "CREATE TRIGGER ignore_backfill "
        "BEFORE UPDATE ON r2_visual_experiences BEGIN SELECT RAISE(IGNORE); END",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(legacy_db) == SQLITE_OK);
    assert(r2_visual_init(path, library) == -1 && !r2_visual_is_initialized());
    assert(sqlite3_open(path, &legacy_db) == SQLITE_OK);
    assert(visual_column_exists(legacy_db, "created_utc") == 0);
    assert(visual_column_exists(NULL, "created_at") == -1);
    assert(visual_column_exists(legacy_db, "created_at") == 1);
    assert(sqlite3_exec(legacy_db, "DROP TRIGGER ignore_backfill", NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(legacy_db) == SQLITE_OK);
    assert(r2_visual_init(path, path) == -1 && !r2_visual_is_initialized());
    assert(r2_visual_init(path, library) == 0);
    migration = NULL;
    assert(sqlite3_prepare_v2(visual_db,
        "SELECT withdrawn,source,prompt,description,hex(jpeg) FROM r2_visual_pending_archives WHERE id=91",
        -1, &migration, NULL) == SQLITE_OK && sqlite3_step(migration) == SQLITE_ROW);
    assert(sqlite3_column_int(migration, 0) == 0);
    assert(!strcmp((const char *)sqlite3_column_text(migration, 1), "original source"));
    assert(!strcmp((const char *)sqlite3_column_text(migration, 2), "original question"));
    assert(!strcmp((const char *)sqlite3_column_text(migration, 3), "original interpretation"));
    assert(!strcmp((const char *)sqlite3_column_text(migration, 4), "001122FF"));
    sqlite3_finalize(migration);
    int legacy_rows = 0;
    assert(r2_visual_visit_search("legacy-camera", 2, visit_legacy_visual, &legacy_rows) == 0);
    assert(legacy_rows == 1);
    char *legacy = r2_visual_search("old frame", 2);
    assert(legacy && strstr(legacy, "image=/legacy/old.jpg\nold frame\n\n"));
    free(legacy);
    legacy = r2_visual_search("alternate aliases", 2);
    assert(legacy && strstr(legacy, "[2020-02-03T04:05:06Z] source=another camera "
                                  "model=unknown image=/legacy/alternate.jpg"));
    free(legacy);
    check_malformed_visual_retrieval();

    sqlite3_stmt *st = NULL;
    assert(sqlite3_prepare_v2(visual_db,
        "SELECT created_utc,image_path FROM r2_visual_experiences WHERE description='old frame'",
        -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW);
    assert(strcmp((const char *)sqlite3_column_text(st, 0), "2020-01-02T03:04:05Z") == 0);
    assert(strcmp((const char *)sqlite3_column_text(st, 1), "/legacy/old.jpg") == 0);
    sqlite3_finalize(st);

    assert(visual_insert_compat(visual_db, "2026-10-16T07:00:00Z", "Eyes",
        "/new/frame.jpg", "qwen3.5:9b", NULL, "new frame",
        640, 480, 7, 123456, 0, NULL, 0) == SQLITE_DONE);

    assert(sqlite3_prepare_v2(visual_db,
        "SELECT created_utc,image_path,created_at,timestamp,file_path,path "
        "FROM r2_visual_experiences WHERE description='new frame'",
        -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW);
    for (int i = 0; i < 6; ++i) {
        const char *expected = (i == 1 || i == 4 || i == 5)
            ? "/new/frame.jpg" : "2026-10-16T07:00:00Z";
        assert(strcmp((const char *)sqlite3_column_text(st, i), expected) == 0);
    }
    sqlite3_finalize(st);
    assert(sqlite3_exec(visual_db,
        "CREATE TRIGGER revert_withdrawal AFTER UPDATE OF withdrawn ON r2_visual_pending_archives "
        "BEGIN UPDATE r2_visual_pending_archives SET withdrawn=0 WHERE id=NEW.id; END",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(visual_withdraw_archive(visual_db, "/legacy/missing.jpg") == SQLITE_CONSTRAINT);
    assert(sqlite3_exec(visual_db, "DROP TRIGGER revert_withdrawal", NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_exec(visual_db,
        "CREATE TRIGGER restore_pending AFTER DELETE ON r2_visual_pending_archives "
        "BEGIN INSERT INTO r2_visual_pending_archives(id,image_path,created_utc,source,model,prompt,"
        "description,width,height,frame_number,frame_timestamp,jpeg,withdrawn) VALUES(OLD.id,"
        "OLD.image_path,OLD.created_utc,OLD.source,OLD.model,OLD.prompt,OLD.description,"
        "OLD.width,OLD.height,OLD.frame_number,OLD.frame_timestamp,OLD.jpeg,OLD.withdrawn); END",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_exec(visual_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK);
    assert(visual_finish_transaction(visual_db,
        visual_drop_pending(visual_db, "/legacy/missing.jpg", 0)) == SQLITE_CONSTRAINT);
    assert(sqlite3_exec(visual_db, "DROP TRIGGER restore_pending", NULL, NULL, NULL) == SQLITE_OK);
    assert(visual_withdraw_archive(visual_db, "/legacy/missing.jpg") == SQLITE_DONE);
    assert(sqlite3_prepare_v2(visual_db,
        "SELECT 1 FROM r2_visual_pending_archives WHERE id=91",
        -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    /* Exact pending metadata and image bytes must survive as one write. */
    R2VisionFrame frame = {.format.width=640, .format.height=480,
                           .frame_number=7, .timestamp=123456};
    const unsigned char jpeg[] = {0, 0xff, 0x11, 0};
    VisualExperience experience = {&frame, "fixture date", "fixture source", "/fixture.jpg",
                                    "fixture model", "", "fixture description", 0, 0};
    assert(sqlite3_exec(visual_db,
        "CREATE TRIGGER rewrite_pending_bytes AFTER INSERT ON r2_visual_pending_archives "
        "BEGIN UPDATE r2_visual_pending_archives SET jpeg=X'00000000' WHERE id=NEW.id; END",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(visual_stage_archive(visual_db, &experience, jpeg, sizeof(jpeg)) == SQLITE_CONSTRAINT);
    assert(sqlite3_exec(visual_db, "DROP TRIGGER rewrite_pending_bytes", NULL, NULL, NULL) == SQLITE_OK);
    assert(visual_stage_archive(visual_db, &experience, jpeg, sizeof(jpeg)) == SQLITE_DONE);
    assert(sqlite3_exec(visual_db,
        "CREATE TRIGGER rewrite_experience AFTER INSERT ON r2_visual_experiences "
        "BEGIN UPDATE r2_visual_experiences SET file_path='/wrong.jpg' WHERE id=NEW.id; END",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_exec(visual_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK);
    assert(visual_finish_transaction(visual_db, visual_save_experience(visual_db, 0, &experience)) == SQLITE_CONSTRAINT);
    assert(sqlite3_prepare_v2(visual_db,
        "SELECT hex(jpeg) FROM r2_visual_pending_archives WHERE image_path='/fixture.jpg'",
        -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(st, 0), "00FF1100"));
    sqlite3_finalize(st);
    assert(sqlite3_exec(visual_db, "DROP TRIGGER rewrite_experience", NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_exec(visual_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK);
    assert(visual_finish_transaction(visual_db, visual_save_experience(visual_db, 0, &experience)) == SQLITE_DONE);
    r2_visual_shutdown();
    assert(unlink(path) == 0);
    assert(rmdir(library) == 0);
    assert(rmdir(root) == 0);
    puts("Legacy visual schema migration preserves old rows and supports new writes.");
    return 0;
}
