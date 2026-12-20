#define _POSIX_C_SOURCE 200809L
#include "r2_diary.h"
#include "Log.h"
#include "Reward.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sqlite3.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

/* Swap a validated file/parent for an outside-workspace symlink exactly
 * when the diary filesystem tools begin their descriptor-based walk. */
static int swap_diary_leaf = 0;
static int swap_diary_parent = 0;
static int replace_mirror_directory = 0;
static char replaced_mirror_name[14];
static pthread_mutex_t mirror_gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t mirror_changed = PTHREAD_COND_INITIALIZER;
static int pause_mirror, mirror_paused, mirror_released, search_finished;
static int fail_diary_readdir = 0;
static int fail_diary_fread = 0;
static int grow_diary_fread = 0;
static int fail_diary_getdelim = 0;
static const char *const diary_outside = "/tmp/r2-diary-workspace-outside-sentinel";
static void maybe_swap_checked_workspace_open(const char *path, int flags)
{
    if (swap_diary_leaf && strcmp(path, "note.txt") == 0 &&
        (flags & O_NOFOLLOW)) {
        swap_diary_leaf = 0;
        assert(unlink(R2_WORKSPACE "/workspace-race/note.txt") == 0);
        assert(symlink(diary_outside, R2_WORKSPACE "/workspace-race/note.txt") == 0);
    }
    if (swap_diary_parent && strcmp(path, "workspace-race") == 0 &&
        (flags & O_DIRECTORY) && (flags & O_NOFOLLOW)) {
        swap_diary_parent = 0;
        assert(rename(R2_WORKSPACE "/workspace-race",
                      R2_WORKSPACE "/workspace-race-old") == 0);
        assert(symlink("/tmp", R2_WORKSPACE "/workspace-race") == 0);
    }
}

static void maybe_replace_mirror_directory(int fd, const char *path, int flags)
{
    const size_t length = strlen(path);
    if (fd < 0 || !(flags & O_APPEND) || length != 13 || strcmp(path + 10, ".md"))
        return;
    pthread_mutex_lock(&mirror_gate);
    if (pause_mirror) {
        pause_mirror = 0;
        mirror_paused = 1;
        pthread_cond_broadcast(&mirror_changed);
        while (!mirror_released)
            pthread_cond_wait(&mirror_changed, &mirror_gate);
    }
    pthread_mutex_unlock(&mirror_gate);
    if (replace_mirror_directory) {
        replace_mirror_directory = 0;
        memcpy(replaced_mirror_name, path, length + 1);
        assert(rename(R2_DIARY_DIR, R2_DIARY_DIR ".detached-fixture") == 0);
        assert(mkdir(R2_DIARY_DIR, 0700) == 0);
    }
}

/* Some libc/compiler combinations target openat64 or the fortified
 * __openat64_2 entry point instead of the unfortified openat symbol. */
#define DEFINE_OPENAT_WRAPPER(symbol)                                             \
    int __real_##symbol(int fd, const char *path, int flags, ...);                \
    int __wrap_##symbol(int fd, const char *path, int flags, ...)                 \
    {                                                                             \
        maybe_swap_checked_workspace_open(path, flags);                           \
        if (flags & O_CREAT) {                                                    \
            va_list args;                                                         \
            va_start(args, flags);                                                \
            mode_t mode = va_arg(args, mode_t);                                   \
            va_end(args);                                                         \
            int opened = __real_##symbol(fd, path, flags, mode);                  \
            maybe_replace_mirror_directory(opened, path, flags);                  \
            return opened;                                                        \
        }                                                                         \
        return __real_##symbol(fd, path, flags);                                  \
    }
DEFINE_OPENAT_WRAPPER(openat)
DEFINE_OPENAT_WRAPPER(openat64)
#undef DEFINE_OPENAT_WRAPPER
int __real___openat64_2(int fd, const char *path, int flags);
int __wrap___openat64_2(int fd, const char *path, int flags)
{
    maybe_swap_checked_workspace_open(path, flags);
    return __real___openat64_2(fd, path, flags);
}
int __real___openat_2(int fd, const char *path, int flags);
int __wrap___openat_2(int fd, const char *path, int flags)
{
    maybe_swap_checked_workspace_open(path, flags);
    return __real___openat_2(fd, path, flags);
}

/* Inject real stdio/directory read errors, not merely short EOF reads.
 * Returning a partial report on EIO makes lost data look like no matches. */
struct dirent *__real_readdir(DIR *directory);
struct dirent *__wrap_readdir(DIR *directory)
{
    if (fail_diary_readdir) {
        fail_diary_readdir = 0;
        errno = EIO;
        return NULL;
    }
    return __real_readdir(directory);
}

size_t __real_fread(void *ptr, size_t size, size_t nmemb, FILE *stream);
size_t __wrap_fread(void *ptr, size_t size, size_t nmemb, FILE *stream)
{
    if (fail_diary_fread) {
        fail_diary_fread = 0;
        assert(close(fileno(stream)) == 0);
    }
    if (grow_diary_fread) {
        grow_diary_fread = 0;
        FILE *append = fopen(R2_WORKSPACE "/audit-byte-count-fixture.txt", "ab");
        assert(append && fputs("def", append) >= 0 && fclose(append) == 0);
    }
    return __real_fread(ptr, size, nmemb, stream);
}

ssize_t __real_getdelim(char **ptr, size_t *size, int delimiter, FILE *stream);
ssize_t __wrap_getdelim(char **ptr, size_t *size, int delimiter, FILE *stream)
{
    if (fail_diary_getdelim) {
        fail_diary_getdelim = 0;
        assert(close(fileno(stream)) == 0);
    }
    return __real_getdelim(ptr, size, delimiter, stream);
}

static void verify_workspace_search_allocation(void)
{
    const char *name = "audit-search-boundary.txt";
    const char *path = R2_WORKSPACE "/audit-search-boundary.txt";
    const size_t content_limit = 1024U * 1024U - 1U;
    const char prefix[] = "Line 1: ";
    const char marker[] = "[search results truncated at 1 MiB]\n";
    size_t row_bytes = content_limit - (sizeof(prefix) - 1U);
    char *line = malloc(row_bytes + 1U);
    assert(line);
    memset(line, 'x', row_bytes);
    memcpy(line + 8188, "needle", 6); /* crosses old fgets boundary */
    line[row_bytes - 1U] = '\n';
    line[row_bytes] = '\0';

    FILE *file = fopen(path, "wb");
    assert(file && fwrite(line, 1, row_bytes, file) == row_bytes && fclose(file) == 0);
    char *result = r2_workspace_search(name, "needle");
    assert(result && strlen(result) == content_limit);
    assert(!memcmp(result, prefix, sizeof(prefix) - 1U));
    assert(!memcmp(result + sizeof(prefix) - 1U, line, row_bytes));
    free(result);

    file = fopen(path, "ab");
    assert(file && fputs("needle again\n", file) >= 0 && fclose(file) == 0);
    result = r2_workspace_search(name, "needle");
    assert(result && strlen(result) == content_limit + sizeof(marker) - 1U);
    assert(!memcmp(result + sizeof(prefix) - 1U, line, row_bytes));
    assert(!strcmp(result + content_limit, marker));
    free(result);

    /* Long physical lines must not change the next line number. */
    file = fopen(path, "wb");
    assert(file && fwrite(line, 1, 8195, file) == 8195);
    assert(fputs("\nneedle again\n", file) >= 0 && fclose(file) == 0);
    result = r2_workspace_search(name, "needle");
    assert(result && strstr(result, "\nLine 2: needle again\n"));
    free(result);

    static const char binary[] = {'n','e','e','d','l','e','\0','x','\n'};
    file = fopen(path, "wb");
    assert(file && fwrite(binary, 1, sizeof(binary), file) == sizeof(binary) && fclose(file) == 0);
    assert(!r2_workspace_search(name, "needle"));
    free(line);
    assert(unlink(path) == 0);
}

static void verify_workspace_text_byte_counts(void)
{
    const char *path = R2_WORKSPACE "/audit-byte-count-fixture.txt";
    static const char binary[] = {'A', '\0', 'B'};
    FILE *file = fopen(path, "wb");
    assert(file);
    assert(fwrite(binary, 1, sizeof(binary), file) == sizeof(binary));
    assert(fclose(file) == 0);

    size_t count = 0;
    long next = -1;
    char *raw = r2_workspace_read("audit-byte-count-fixture.txt", &count);
    assert(raw && count == sizeof(binary) && memcmp(raw, binary, count) == 0);
    free(raw);
    raw = r2_workspace_read_chunk("audit-byte-count-fixture.txt", 0, 3, &count, &next);
    assert(raw && count == sizeof(binary) && next == 3 && memcmp(raw, binary, count) == 0);
    free(raw);

    char *reply = r2_diary_tool("FILE_READ", "audit-byte-count-fixture.txt");
    assert(reply && strstr(reply, "Embedded NUL"));
    free(reply);
    reply = r2_diary_tool("FILE_READ_CHUNK", "audit-byte-count-fixture.txt|0|3");
    assert(reply && strstr(reply, "Embedded NUL") && !strstr(reply, "[NEXT_OFFSET="));
    free(reply);

    file = fopen(path, "wb");
    assert(file);
    assert(fwrite("abc", 1, 3, file) == 3);
    assert(fclose(file) == 0);
    reply = r2_diary_tool("FILE_READ_CHUNK", "audit-byte-count-fixture.txt|0|3");
    assert(reply && strcmp(reply, "abc\n\n[CHUNK_BYTES_READ=3]\n[NEXT_OFFSET=3]\n") == 0);
    free(reply);
    reply = r2_diary_tool("FILE_READ_CHUNK", "audit-byte-count-fixture.txt|3|3");
    assert(reply && strcmp(reply, "\n\n[CHUNK_BYTES_READ=0]\n[NEXT_OFFSET=3]\n") == 0);
    free(reply);

    /* strtoull accepts a sign: a negative requested byte count must not
       wrap into a huge unsigned value and silently become a maximum read. */
    const char *invalid_lengths[] = {"-1", " -1", "-0", "-18446744073709551615"};
    for (size_t i = 0; i < sizeof(invalid_lengths) / sizeof(invalid_lengths[0]); ++i) {
        char request[128];
        int n = snprintf(request, sizeof(request), "audit-byte-count-fixture.txt|0|%s",
                         invalid_lengths[i]);
        assert(n > 0 && (size_t)n < sizeof(request));
        reply = r2_diary_tool("FILE_READ_CHUNK", request);
        assert(reply && strstr(reply, "FILE READ CHUNK ERROR:") &&
               !strstr(reply, "[NEXT_OFFSET="));
        free(reply);
    }

    /* Grow the file after the full reader measured it, before fread.
       The old implementation incorrectly returned abc as the entire file. */
    grow_diary_fread = 1;
    count = 12345;
    raw = r2_workspace_read("audit-byte-count-fixture.txt", &count);
    assert(!raw && !grow_diary_fread && count == 12345);
    raw = r2_workspace_read("audit-byte-count-fixture.txt", &count);
    assert(raw && count == 6 && !memcmp(raw, "abcdef", 6));
    free(raw);

    file = fopen(path, "wb");
    assert(file && fclose(file) == 0);
    raw = r2_workspace_read("audit-byte-count-fixture.txt", &count);
    assert(raw && count == 0 && !*raw);
    free(raw);
    assert(unlink(path) == 0);
}

static void verify_diary_workspace_path_swaps(void)
{
    const char *inside = R2_WORKSPACE "/workspace-race/note.txt";
    FILE *file;
    assert(mkdir(R2_WORKSPACE "/workspace-race", 0700) == 0);
    file = fopen(diary_outside, "wb");
    assert(file && fputs("OUTSIDE_PRIVATE_SENTINEL", file) >= 0 && fclose(file) == 0);

    for (int operation = 0; operation < 3; ++operation) {
        file = fopen(inside, "wb");
        assert(file && fputs("inside fixture line\n", file) >= 0 && fclose(file) == 0);
        size_t bytes_read = 0;
        long next_offset = -1;
        if (operation == 0) {
            char *read = r2_workspace_read("workspace-race/note.txt", &bytes_read);
            assert(read && strcmp(read, "inside fixture line\n") == 0);
            free(read);
        } else if (operation == 1) {
            char *read = r2_workspace_read_chunk("workspace-race/note.txt", 0, 4096,
                                                 &bytes_read, &next_offset);
            assert(read && bytes_read == strlen("inside fixture line\n") &&
                   next_offset == (long)bytes_read);
            free(read);
        } else {
            char *result = r2_workspace_search("workspace-race/note.txt", "fixture");
            assert(result && strstr(result, "inside fixture line"));
            free(result);
        }
        swap_diary_leaf = 1;
        char *outside_read = NULL;
        if (operation == 0)
            outside_read = r2_workspace_read("workspace-race/note.txt", NULL);
        else if (operation == 1)
            outside_read = r2_workspace_read_chunk("workspace-race/note.txt", 0,
                                                   4096, NULL, NULL);
        else
            outside_read = r2_workspace_search("workspace-race/note.txt", "SENTINEL");
        if (outside_read || swap_diary_leaf)
            fprintf(stderr, "Diary race fixture: operation=%d, hook_remaining=%d, result=%s\\n",
                    operation, swap_diary_leaf, outside_read ? outside_read : "(null)");
        assert(!outside_read && !swap_diary_leaf);
        free(outside_read);
        assert(unlink(inside) == 0);
    }

    file = fopen(inside, "wb");
    assert(file && fputs("inside list fixture", file) >= 0 && fclose(file) == 0);
    char *listed = r2_workspace_list("workspace-race");
    assert(listed && strstr(listed, "[FILE] note.txt"));
    free(listed);

    /* File and directory I/O failures must not be interpreted as success. */
    fail_diary_fread = 1;
    char *read_error = r2_workspace_read_chunk(
        "workspace-race/note.txt", 0, 4096, NULL, NULL);
    assert(!read_error && !fail_diary_fread);
    free(read_error);

    fail_diary_getdelim = 1;
    read_error = r2_workspace_search("workspace-race/note.txt", "fixture");
    assert(!read_error && !fail_diary_getdelim);
    free(read_error);

    fail_diary_readdir = 1;
    listed = r2_workspace_list("workspace-race");
    assert(!listed && !fail_diary_readdir);
    free(listed);

    swap_diary_parent = 1;
    listed = r2_workspace_list("workspace-race");
    assert(!listed && !swap_diary_parent);
    free(listed);
    assert(unlink(R2_WORKSPACE "/workspace-race") == 0);
    assert(unlink(R2_WORKSPACE "/workspace-race-old/note.txt") == 0);
    assert(rmdir(R2_WORKSPACE "/workspace-race-old") == 0);
    assert(unlink(diary_outside) == 0);
}

static int log_ready = 0;

int r2_log_is_initialized(void)
{
    return log_ready;
}

/* This fixture isolates diary/reward behavior without the Journal engine.
   Production builds link the real exact-ID projection implementation. */
int r2_sj_link_diary_event(int64_t event_id, int64_t diary_entry_id)
{
    (void)event_id;
    (void)diary_entry_id;
    return 0;
}

int r2_addiction_record_choice_at(const char *target, const char *target_type,
                                  int enjoyment_0_100, const char *source,
                                  const char *details, int64_t occurred_at)
{
    (void)target; (void)target_type; (void)enjoyment_0_100;
    (void)source; (void)details; (void)occurred_at;
    return 0;
}

static int reward_total(void)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    int value = -99999;
    char path[1024];
    snprintf(path, sizeof(path), "%s/r2_rewards.db", R2_HOME);
    if (sqlite3_open(path, &db) != SQLITE_OK) return value;
    if (sqlite3_prepare_v2(db, "SELECT points FROM reward_totals WHERE id=1",
                           -1, &st, NULL) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
        value = sqlite3_column_int(st, 0);
    if (st) sqlite3_finalize(st);
    sqlite3_close(db);
    return value;
}

static int reward_link_count(void)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    int value = -1;
    char path[1024];
    snprintf(path, sizeof(path), "%s/r2_rewards.db", R2_HOME);
    if (sqlite3_open(path, &db) != SQLITE_OK) return value;
    if (sqlite3_prepare_v2(db,
        "SELECT COUNT(*) FROM reward_events WHERE log_event_id IS NOT NULL",
        -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        value = sqlite3_column_int(st, 0);
    if (st) sqlite3_finalize(st);
    sqlite3_close(db);
    return value;
}

static int reward_memory_count(void)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    int value = -1;
    char path[1024];
    snprintf(path, sizeof(path), "%s/r2_rewards.db", R2_HOME);
    if (sqlite3_open(path, &db) != SQLITE_OK) return value;
    if (sqlite3_prepare_v2(db,
        "SELECT COUNT(*) FROM reward_events WHERE memory_indexed=1",
        -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        value = sqlite3_column_int(st, 0);
    if (st) sqlite3_finalize(st);
    sqlite3_close(db);
    return value;
}

static int open_test_db(sqlite3 **db)
{
    if (sqlite3_open(R2_DIARY_DATABASE, db) != SQLITE_OK)
        return -1;
    sqlite3_busy_timeout(*db, 3000);
    return sqlite3_exec(*db,
        "CREATE TABLE IF NOT EXISTS r2_log_events ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "local_time TEXT NOT NULL,"
        "category TEXT NOT NULL,"
        "event_type TEXT NOT NULL,"
        "summary TEXT NOT NULL,"
        "details TEXT,"
        "source TEXT,"
        "memory_saved INTEGER NOT NULL DEFAULT 0);"
        "CREATE TABLE IF NOT EXISTS r2_log_conversations ("
        "event_id INTEGER PRIMARY KEY,user_text TEXT NOT NULL,assistant_text TEXT NOT NULL);"
        "CREATE TABLE IF NOT EXISTS memories ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "memory TEXT NOT NULL,"
        "category TEXT NOT NULL,"
        "UNIQUE(memory,category));",
        NULL, NULL, NULL);
}

int r2_save_memory(const char *memory, const char *category)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    int rc;
    if (!memory || open_test_db(&db) != 0) return -1;
    rc = sqlite3_prepare_v2(db,
        "INSERT OR IGNORE INTO memories(memory,category) VALUES(?,?);",
        -1, &st, NULL);
    if (rc == SQLITE_OK) {
        sqlite3_bind_text(st, 1, memory, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, category ? category : "experience",
                          -1, SQLITE_TRANSIENT);
        rc = sqlite3_step(st);
    }
    if (st) sqlite3_finalize(st);
    sqlite3_close(db);
    return rc == SQLITE_DONE ? 0 : -1;
}

int64_t r2_log_event_with_memory(R2LogCategory category,
    const char *event_type, const char *summary, const char *details,
    const char *source, int save_as_memory)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    int rc;
    int64_t id = -1;
    const char *category_name = category == R2_LOG_THINKING ? "thinking" : "other";
    if (open_test_db(&db) != 0) return -1;
    rc = sqlite3_prepare_v2(db,
        "INSERT INTO r2_log_events(local_time,category,event_type,summary,details,source)"
        " VALUES(datetime('now','localtime'),?,?,?,?,?);",
        -1, &st, NULL);
    if (rc == SQLITE_OK) {
        sqlite3_bind_text(st, 1, category_name, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, event_type, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 3, summary, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 4, details ? details : "", -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 5, source ? source : "", -1, SQLITE_TRANSIENT);
        rc = sqlite3_step(st);
        if (rc == SQLITE_DONE) id = sqlite3_last_insert_rowid(db);
    }
    if (st) sqlite3_finalize(st);
    sqlite3_close(db);
    if (rc != SQLITE_DONE || id <= 0) return -1;

    if (save_as_memory) {
        char pointer[1024];
        snprintf(pointer, sizeof(pointer),
            "Life Log event %lld: [%s/%s] %s",
            (long long)id, category_name, event_type, summary);
        if (r2_save_memory(pointer, "experience") == 0) {
            if (open_test_db(&db) == 0) {
                if (sqlite3_prepare_v2(db,
                    "UPDATE r2_log_events SET memory_saved=1 WHERE id=?;",
                    -1, &st, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(st, 1, id);
                    sqlite3_step(st);
                }
                if (st) sqlite3_finalize(st);
                sqlite3_close(db);
            }
        }
    }
    return id;
}

char *r2_retrieve_memory_evidence(const char *query, int *incomplete)
{
    (void)query;
    *incomplete = 0;
    return strdup("Smoke-test retrieved memory: prior learning is available.");
}

static int scalar_int(const char *sql)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    int value = -1;
    if (open_test_db(&db) != 0) return -1;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
        value = sqlite3_column_int(st, 0);
    if (st) sqlite3_finalize(st);
    sqlite3_close(db);
    return value;
}

static int reward_scalar_int(const char *sql)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    int value = -1;
    char path[1024];
    snprintf(path, sizeof(path), "%s/r2_rewards.db", R2_HOME);
    if (sqlite3_open(path, &db) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return -1;
    }
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK &&
        sqlite3_step(st) == SQLITE_ROW)
        value = sqlite3_column_int(st, 0);
    if (st) sqlite3_finalize(st);
    sqlite3_close(db);
    return value;
}

static int create_legacy_reward_db(void)
{
    sqlite3 *db = NULL;
    char path[1024];
    snprintf(path, sizeof(path), "%s/r2_rewards.db", R2_HOME);
    if (sqlite3_open(path, &db) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return -1;
    }
    const char *legacy_schema =
        "CREATE TABLE reward_totals (id INTEGER PRIMARY KEY CHECK(id=1),"
        " points INTEGER NOT NULL DEFAULT 0);"
        "CREATE TABLE reward_events ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, target TEXT NOT NULL,"
        " source TEXT NOT NULL, points INTEGER NOT NULL CHECK(points BETWEEN -7 AND 5 AND points<>0),"
        " reason TEXT NOT NULL, occurred_at INTEGER NOT NULL, modifier INTEGER NOT NULL,"
        " expires_at INTEGER NOT NULL);"
        "CREATE INDEX reward_events_target_time ON reward_events(target,occurred_at);"
        "CREATE TABLE reward_once_keys(target TEXT NOT NULL,source TEXT NOT NULL,"
        "PRIMARY KEY(target,source));"
        "INSERT INTO reward_once_keys(target,source) VALUES('legacy-key-target','legacy-key-source');";
    int rc = sqlite3_exec(db, legacy_schema, NULL, NULL, NULL);
    sqlite3_close(db);
    return rc == SQLITE_OK ? 0 : -1;
}

static void seed_legacy_diary_entries(void)
{
    sqlite3 *db = NULL;
    assert(sqlite3_open(R2_DIARY_DATABASE, &db) == SQLITE_OK);
    assert(sqlite3_exec(db,
        "CREATE TABLE diary_entries ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "entry TEXT NOT NULL,"
        "timestamp TEXT, created TEXT);"
        "INSERT INTO diary_entries(entry,timestamp,created) VALUES"
        "('legacy schema migration fixture','2001-02-03 04:05:06','2000-01-01 00:00:00'),"
        "('legacy alternate date',NULL,'2002-03-04 05:06:07');",
        NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
}

typedef struct {
    int thread_index;
    int entries;
    int failed;
} ConcurrentDiaryWriter;

static void *write_concurrent_diary_entries(void *opaque)
{
    ConcurrentDiaryWriter *writer = (ConcurrentDiaryWriter *)opaque;
    for (int i = 0; i < writer->entries; ++i) {
        char entry[160];
        snprintf(entry, sizeof(entry), "Concurrent diary thread %d entry %d.",
                 writer->thread_index, i);
        if (r2_diary_write(entry) != 0) {
            writer->failed = 1;
            break;
        }
    }
    return NULL;
}

static const char recall_during_mirror_entry[] = "  Latest diary recall fixture — exact text.\nSecond line.  ";

static void *write_diary_before_mirror(void *unused)
{
    (void)unused;
    assert(r2_diary_write(recall_during_mirror_entry) == 0);
    return NULL;
}

static void *recall_diary_during_mirror(void *unused)
{
    (void)unused;
    char *result = r2_diary_search("latest diary recall fixture", 1);
    assert(result && strstr(result, recall_during_mirror_entry));
    free(result);
    pthread_mutex_lock(&mirror_gate);
    search_finished = 1;
    pthread_cond_broadcast(&mirror_changed);
    pthread_mutex_unlock(&mirror_gate);
    return NULL;
}

static void verify_recall_during_mirror(void)
{
    pthread_t writer, reader;
    pthread_mutex_lock(&mirror_gate);
    pause_mirror = 1;
    assert(pthread_create(&writer, NULL, write_diary_before_mirror, NULL) == 0);
    struct timespec deadline;
    assert(clock_gettime(CLOCK_REALTIME, &deadline) == 0);
    deadline.tv_sec += 5;
    int rc = 0;
    while (!mirror_paused && rc == 0)
        rc = pthread_cond_timedwait(&mirror_changed, &mirror_gate, &deadline);
    assert(mirror_paused);
    assert(pthread_create(&reader, NULL, recall_diary_during_mirror, NULL) == 0);
    assert(clock_gettime(CLOCK_REALTIME, &deadline) == 0);
    deadline.tv_sec += 5;
    while (!search_finished && rc == 0)
        rc = pthread_cond_timedwait(&mirror_changed, &mirror_gate, &deadline);
    int recalled_before_release = search_finished;
    mirror_released = 1;
    pthread_cond_broadcast(&mirror_changed);
    pthread_mutex_unlock(&mirror_gate);

    assert(pthread_join(reader, NULL) == 0);
    assert(pthread_join(writer, NULL) == 0);
    assert(recalled_before_release);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_pending_mirrors m "
                      "JOIN diary_entries d ON d.id=m.diary_entry_id "
                      "WHERE instr(d.entry,'Latest diary recall fixture')>0;") == 0);

    const char reflection[] = "Staged reflection awaits separate Markdown publication.";
    int64_t diary_id = 0;
    assert(r2_diary_stage_reflection(reflection, NULL, 0, &diary_id) == 0 && diary_id > 0);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_pending_mirrors m "
                      "JOIN diary_entries d ON d.id=m.diary_entry_id "
                      "WHERE d.entry='Staged reflection awaits separate Markdown publication.';") == 1);
    assert(r2_diary_replay_mirrors() == 0);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_pending_mirrors;") == 0);
    puts("Diary recall read the committed entry while Markdown publication waited.");
}

static int visit_legacy_diary(void *context, int64_t id, const char *row, size_t length)
{
    int *count = context;
    assert(id == 1);
    assert(length == strlen(row));
    assert(strcmp(row, "[2001-02-03 04:05:06]\nlegacy schema migration fixture\n\n") == 0);
    ++*count;
    return 0;
}

static void verify_legacy_diary_migration(void)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    assert(sqlite3_open(R2_DIARY_DATABASE, &db) == SQLITE_OK);
    assert(sqlite3_prepare_v2(db,
        "SELECT entry,created_at FROM diary_entries WHERE entry='legacy schema migration fixture'",
        -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW);
    const unsigned char *entry = sqlite3_column_text(st, 0);
    const unsigned char *created = sqlite3_column_text(st, 1);
    assert(entry && strcmp((const char *)entry, "legacy schema migration fixture") == 0);
    assert(created && strcmp((const char *)created, "2001-02-03 04:05:06") == 0);
    sqlite3_finalize(st);
    assert(sqlite3_prepare_v2(db,
        "SELECT created_at,timestamp,created FROM diary_entries WHERE entry='legacy alternate date'",
        -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW);
    assert(strcmp((const char *)sqlite3_column_text(st, 0), "2002-03-04 05:06:07") == 0);
    assert(sqlite3_column_type(st, 1) == SQLITE_NULL);
    assert(strcmp((const char *)sqlite3_column_text(st, 2), "2002-03-04 05:06:07") == 0);
    sqlite3_finalize(st);
    assert(sqlite3_exec(db,
        "DELETE FROM diary_entries WHERE entry IN ('legacy schema migration fixture','legacy alternate date')",
        NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
}

static void verify_migration_rollback(void)
{
    sqlite3 *db = NULL;
    assert(sqlite3_open(R2_DIARY_DATABASE, &db) == SQLITE_OK);
    assert(sqlite3_exec(db,
        "CREATE TABLE r2_diary_entry_links(diary_entry_id INTEGER PRIMARY KEY,linked_at TEXT NOT NULL);"
        "INSERT INTO r2_diary_entry_links VALUES(1,'');"
        "CREATE TRIGGER ignore_link_timestamp BEFORE UPDATE ON r2_diary_entry_links "
        "BEGIN SELECT RAISE(IGNORE); END;",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_diary_init() == -1);
    assert(scalar_int("SELECT COUNT(*) FROM pragma_table_info('diary_entries') WHERE name='created_at';") == 0);
    assert(scalar_int("SELECT COUNT(*) FROM pragma_table_info('r2_diary_entry_links') WHERE name='log_event_id';") == 0);
    assert(scalar_int("SELECT COUNT(*) FROM diary_entries WHERE timestamp='2001-02-03 04:05:06';") == 1);
    assert(sqlite3_exec(db,
        "DROP TRIGGER ignore_link_timestamp; DELETE FROM r2_diary_entry_links;",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_exec(db,
        "CREATE TRIGGER rewrite_diary_timestamp AFTER UPDATE ON diary_entries "
        "WHEN OLD.entry='legacy schema migration fixture' BEGIN "
        "UPDATE diary_entries SET created_at='2099-01-01 00:00:00' WHERE id=NEW.id; END;",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_diary_init() == -1);
    assert(scalar_int("SELECT COUNT(*) FROM pragma_table_info('diary_entries') WHERE name='created_at';") == 0);
    assert(scalar_int("SELECT COUNT(*) FROM diary_entries WHERE timestamp='2001-02-03 04:05:06';") == 1);
    assert(sqlite3_exec(db, "DROP TRIGGER rewrite_diary_timestamp;",
                        NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(db) == SQLITE_OK);
}

static void verify_mirror_flush_failure(void)
{
    time_t now = time(NULL);
    struct tm local;
    char date[32];
    assert(localtime_r(&now, &local));
    assert(strftime(date, sizeof(date), "%Y-%m-%d", &local));
    char path[1024], backup[1024];
    int n = snprintf(path, sizeof(path), "%s/%s.md", R2_DIARY_DIR, date);
    assert(n > 0 && (size_t)n < sizeof(path));
    n = snprintf(backup, sizeof(backup), "%s.fixture-backup", path);
    assert(n > 0 && (size_t)n < sizeof(backup));
    int moved = rename(path, backup) == 0;
    assert(moved || errno == ENOENT);
    assert(symlink("/dev/full", path) == 0);

    FILE *diagnostic = tmpfile();
    assert(diagnostic);
    int saved_stderr = dup(STDERR_FILENO);
    assert(saved_stderr >= 0);
    assert(dup2(fileno(diagnostic), STDERR_FILENO) == STDERR_FILENO);
    int64_t diary_id = 0;
    int result = r2_diary_write_with_id("mirror flush failure fixture", &diary_id);
    assert(fflush(stderr) == 0);
    assert(dup2(saved_stderr, STDERR_FILENO) == STDERR_FILENO);
    assert(close(saved_stderr) == 0);
    rewind(diagnostic);
    char message[4096];
    size_t count = fread(message, 1, sizeof(message) - 1, diagnostic);
    message[count] = '\0';
    assert(fclose(diagnostic) == 0);
    assert(unlink(path) == 0);
    if (moved) assert(rename(backup, path) == 0);

    assert(result == 0 && diary_id > 0);
    assert(strstr(message, "saved in SQLite; Markdown mirror write failed"));
    assert(scalar_int("SELECT COUNT(*) FROM diary_entries WHERE entry='mirror flush failure fixture';") == 1);

    /* Model a restart after the reservation and a partial append reached
       disk. The repair must add exactly the missing bytes. */
    sqlite3 *db = NULL;
    sqlite3_stmt *st = NULL;
    assert(sqlite3_open(R2_DIARY_DATABASE, &db) == SQLITE_OK);
    assert(sqlite3_prepare_v2(db, "SELECT created_at FROM diary_entries WHERE id=?;", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 1, diary_id) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW);
    char record[256];
    int length = snprintf(record, sizeof(record), "\n\n## %s\n\nmirror flush failure fixture\n",
                          (const char *)sqlite3_column_text(st, 0));
    assert(length > 20 && (size_t)length < sizeof(record));
    sqlite3_finalize(st);

    FILE *file = fopen(path, "a");
    assert(file);
    struct stat state;
    assert(fstat(fileno(file), &state) == 0);
    assert(sqlite3_prepare_v2(db,
        "UPDATE r2_diary_pending_mirrors SET start_offset=?,device=?,inode=? WHERE diary_entry_id=?;",
        -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 1, state.st_size) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 2, (sqlite3_int64)state.st_dev) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 3, (sqlite3_int64)state.st_ino) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 4, diary_id) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_DONE && sqlite3_changes(db) == 1);
    sqlite3_finalize(st);
    assert(sqlite3_close(db) == SQLITE_OK);
    assert(fwrite(record, 1, 20, file) == 20);
    assert(fclose(file) == 0);
    r2_diary_shutdown();
    assert(r2_diary_init() == 0);
    file = fopen(path, "r+");
    assert(file && fseeko(file, state.st_size + 19, SEEK_SET) == 0);
    assert(fputc('X', file) == 'X' && fclose(file) == 0);
    assert(r2_diary_replay_mirrors() == -1);
    struct stat conflict;
    assert(stat(path, &conflict) == 0 && conflict.st_size == state.st_size + 20);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_pending_mirrors;") == 1);
    file = fopen(path, "r+");
    assert(file && fseeko(file, state.st_size + 19, SEEK_SET) == 0);
    assert(fgetc(file) == 'X');
    assert(fseeko(file, state.st_size + 19, SEEK_SET) == 0);
    assert(fputc(record[19], file) == record[19] && fclose(file) == 0);
    assert(sqlite3_open(R2_DIARY_DATABASE, &db) == SQLITE_OK);
    assert(sqlite3_exec(db, "CREATE TRIGGER hold_mirror_ack BEFORE DELETE ON r2_diary_pending_mirrors "
                           "BEGIN SELECT RAISE(IGNORE); END;", NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_diary_replay_mirrors() == -1);
    assert(stat(path, &conflict) == 0 && conflict.st_size == state.st_size + length);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_pending_mirrors;") == 1);
    assert(sqlite3_exec(db, "DROP TRIGGER hold_mirror_ack;"
                           "CREATE TRIGGER requeue_mirror_ack AFTER DELETE ON r2_diary_pending_mirrors "
                           "BEGIN INSERT INTO r2_diary_pending_mirrors(diary_entry_id) "
                           "VALUES(OLD.diary_entry_id); END;", NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_diary_replay_mirrors() == -1);
    assert(stat(path, &conflict) == 0 && conflict.st_size == state.st_size + length);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_pending_mirrors WHERE start_offset IS NOT NULL;") == 1);
    assert(sqlite3_exec(db, "DROP TRIGGER requeue_mirror_ack;", NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(db) == SQLITE_OK);
    r2_diary_shutdown();
    assert(r2_diary_init() == 0);
    assert(r2_diary_replay_mirrors() == 0);
    assert(r2_diary_replay_mirrors() == 0);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_pending_mirrors;") == 0);
    file = fopen(path, "r");
    assert(file && fseeko(file, state.st_size, SEEK_SET) == 0);
    char repaired[256];
    assert(fread(repaired, 1, sizeof(repaired), file) == (size_t)length);
    assert(memcmp(repaired, record, (size_t)length) == 0);
    assert(fclose(file) == 0);

}


static void verify_diary_record_text_types(void)
{
    sqlite3 *writer = NULL;
    assert(sqlite3_open(R2_DIARY_DATABASE, &writer) == SQLITE_OK);
    assert(sqlite3_exec(writer,
        "INSERT INTO r2_log_events(category,event_type,summary,details,source,local_time) "
        "VALUES('world','encoding_fixture','Encoding fixture',CAST('blob details' AS BLOB),"
        "'fixture','2001-01-02 03:04:05');", NULL, NULL, NULL) == SQLITE_OK);
    char *context = r2_diary_build_reflection_context(2);
    assert(context && strstr(context, "Some Life Log events contained unreadable text.") &&
           !strstr(context, "blob details"));
    free(context);
    assert(sqlite3_exec(writer,
        "UPDATE r2_log_events SET details='invalid '||CAST(x'80' AS TEXT) "
        "WHERE event_type='encoding_fixture';", NULL, NULL, NULL) == SQLITE_OK);
    context = r2_diary_build_reflection_context(2);
    assert(context && strstr(context, "Some Life Log events contained unreadable text.") &&
           !strstr(context, "Encoding fixture"));
    free(context);
    assert(sqlite3_exec(writer,
        "UPDATE r2_log_events SET details='valid caf'||CAST(x'C3A9' AS TEXT) "
        "WHERE event_type='encoding_fixture';", NULL, NULL, NULL) == SQLITE_OK);
    context = r2_diary_build_reflection_context(2);
    assert(context && strstr(context, "valid caf\xc3\xa9"));
    free(context);
    assert(sqlite3_exec(writer,
        "WITH RECURSIVE rows(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM rows WHERE n<18) "
        "INSERT INTO r2_log_events(category,event_type,summary,details,source,local_time) "
        "SELECT 'world','bad_encoding_fixture','Unreadable event',CAST('blob' AS BLOB),"
        "'fixture','2001-01-02 03:04:05' FROM rows;", NULL, NULL, NULL) == SQLITE_OK);
    context = r2_diary_build_reflection_context(2);
    assert(context && strstr(context, "Some Life Log events contained unreadable text.") &&
           strstr(context, "valid caf\xc3\xa9") && !strstr(context, "Unreadable event"));
    free(context);
    assert(sqlite3_exec(writer, "DELETE FROM r2_log_events WHERE event_type='bad_encoding_fixture';",
                        NULL, NULL, NULL) == SQLITE_OK);

    assert(sqlite3_exec(writer,
        "INSERT INTO diary_entries(entry,created_at,timestamp) VALUES"
        "(CAST('blob fixture' AS BLOB),'2001-01-02 03:04:05','legacy'),"
        "('malformed fixture '||CAST(x'80' AS TEXT),'2001-01-02 03:04:05','legacy');"
        "INSERT INTO r2_diary_pending_mirrors(diary_entry_id) "
        "SELECT id FROM diary_entries WHERE created_at='2001-01-02 03:04:05';",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_diary_search("blob fixture", 1) == NULL);
    assert(r2_diary_search("malformed fixture", 1) == NULL);
    assert(r2_diary_recent(2) == NULL);
    context = r2_diary_build_reflection_context(1);
    assert(context && strstr(context, "Some diary entries contained unreadable text.") &&
           strstr(context, "Staged reflection awaits separate Markdown publication.") &&
           !strstr(context, "malformed fixture"));
    free(context);
    assert(r2_diary_replay_mirrors() == -1);
    assert(access(R2_DIARY_DIR "/2001-01-02.md", F_OK) == -1 && errno == ENOENT);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_pending_mirrors;") == 2);
    assert(scalar_int("SELECT COUNT(*) FROM diary_entries WHERE created_at='2001-01-02 03:04:05';") == 2);
    int64_t id = -1;
    assert(r2_diary_write_with_id("invalid new entry \x80", &id) == -1 && id == 0);
    assert(r2_diary_write_with_id("Valid caf\xc3\xa9 fixture.", &id) == 0 && id > 0);
    char *text = r2_diary_search("Valid caf", 1);
    assert(text && strstr(text, "Valid caf\xc3\xa9 fixture."));
    free(text);
    assert(sqlite3_close(writer) == SQLITE_OK);
}

static void verify_mirror_symlink_is_not_followed(void)
{
    time_t now = time(NULL);
    struct tm local;
    char date[32], path[1024], backup[1024];
    assert(localtime_r(&now, &local));
    assert(strftime(date, sizeof(date), "%Y-%m-%d", &local));
    int n = snprintf(path, sizeof(path), "%s/%s.md", R2_DIARY_DIR, date);
    assert(n > 0 && (size_t)n < sizeof(path));
    n = snprintf(backup, sizeof(backup), "%s.symlink-fixture-backup", path);
    assert(n > 0 && (size_t)n < sizeof(backup));
    int moved = rename(path, backup) == 0;
    assert(moved || errno == ENOENT);

    const char *outside = "/tmp/r2-diary-mirror-outside-sentinel";
    const char original[] = "OUTSIDE_FILE_MUST_REMAIN_UNCHANGED";
    int outside_fd = open(outside, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    assert(outside_fd >= 0);
    assert(write(outside_fd, original, sizeof(original) - 1) ==
           (ssize_t)(sizeof(original) - 1));
    assert(close(outside_fd) == 0);
    assert(symlink(outside, path) == 0);

    int64_t diary_id = 0;
    assert(r2_diary_write_with_id("mirror symlink guard fixture", &diary_id) == 0);
    assert(diary_id > 0);
    char query[256];
    n = snprintf(query, sizeof(query),
                 "SELECT COUNT(*) FROM r2_diary_pending_mirrors WHERE diary_entry_id=%" PRId64,
                 diary_id);
    assert(n > 0 && (size_t)n < sizeof(query));
    assert(scalar_int(query) == 1);

    outside_fd = open(outside, O_RDONLY | O_NOFOLLOW);
    assert(outside_fd >= 0);
    char actual[128];
    ssize_t read_count = read(outside_fd, actual, sizeof(actual));
    assert(read_count == (ssize_t)(sizeof(original) - 1));
    assert(memcmp(actual, original, sizeof(original) - 1) == 0);
    assert(close(outside_fd) == 0);

    assert(unlink(path) == 0);
    if (moved) assert(rename(backup, path) == 0);
    assert(r2_diary_replay_mirrors() == 0);
    assert(scalar_int(query) == 0);
    char relative[128];
    n = snprintf(relative, sizeof(relative), "R2_Diary/%s.md", date);
    assert(n > 0 && (size_t)n < sizeof(relative));
    char *found = r2_workspace_search(relative, "mirror symlink guard fixture");
    assert(found && strstr(found, "mirror symlink guard fixture"));
    free(found);
    assert(unlink(outside) == 0);
}

static void verify_detached_mirror_is_replayed(void)
{
    const char entry[] = "detached mirror directory fixture";
    replace_mirror_directory = 1;
    assert(r2_diary_write(entry) == 0);
    assert(replace_mirror_directory == 0);
    assert(scalar_int("SELECT COUNT(*) FROM diary_entries "
                      "WHERE entry='detached mirror directory fixture';") == 1);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_pending_mirrors;") == 1);
    assert(r2_diary_replay_mirrors() == -1);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_pending_mirrors;") == 1);
    char empty_path[sizeof(R2_DIARY_DIR) + sizeof(replaced_mirror_name)];
    int n = snprintf(empty_path, sizeof(empty_path), "%s/%s", R2_DIARY_DIR, replaced_mirror_name);
    assert(n > 0 && (size_t)n < sizeof(empty_path));
    struct stat state;
    assert(stat(empty_path, &state) == 0 && state.st_size == 0);
    assert(unlink(empty_path) == 0);
    assert(rmdir(R2_DIARY_DIR) == 0);
    assert(rename(R2_DIARY_DIR ".detached-fixture", R2_DIARY_DIR) == 0);
    assert(r2_diary_replay_mirrors() == 0);
    assert(r2_diary_replay_mirrors() == 0);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_pending_mirrors;") == 0);
    char relative[64];
    n = snprintf(relative, sizeof(relative), "R2_Diary/%s", replaced_mirror_name);
    assert(n > 0 && (size_t)n < sizeof(relative));
    char *matches = r2_workspace_search(relative, entry);
    assert(matches);
    const char *first = strstr(matches, entry);
    assert(first && !strstr(first + sizeof(entry) - 1, entry));
    free(matches);
}

int main(void)
{
    char *context;
    assert(mkdir(R2_ROOT, 0700) == 0 || errno == EEXIST);
    assert(mkdir(R2_HOME, 0700) == 0 || errno == EEXIST);
    seed_legacy_diary_entries();
    verify_migration_rollback();
    assert(r2_diary_init() == 0);
    int legacy_rows = 0;
    assert(r2_diary_visit_search("legacy schema migration fixture", 2,
                                 visit_legacy_diary, &legacy_rows) == 0);
    assert(legacy_rows == 1);
    verify_legacy_diary_migration();
    /* Simulate a ledger created before reward-to-Life-Log columns existed. */
    assert(create_legacy_reward_db() == 0);

    /* This entry is written before the Life Log starts; it must remain
       intact and be linked later rather than being dropped or rewritten. */
    assert(r2_diary_write("Legacy diary entry about learning.") == 0);
    assert(scalar_int("SELECT COUNT(*) FROM diary_entries;") == 1);
    assert(scalar_int("SELECT COUNT(*) FROM diary_entries "
                      "WHERE timestamp=created_at AND timestamp<>'';") == 1);

    /* A skipped authoritative row must not return the previous diary ID,
     * review it for reward, create secondary links, or append a false mirror. */
    sqlite3 *writer = NULL;
    assert(sqlite3_open(R2_DIARY_DATABASE, &writer) == SQLITE_OK);
    assert(sqlite3_exec(writer,
        "CREATE TRIGGER ignore_diary_fixture BEFORE INSERT ON diary_entries "
        "WHEN NEW.entry='ignored diary fixture' BEGIN SELECT RAISE(IGNORE); END;",
        NULL, NULL, NULL) == SQLITE_OK);
    int before_reward = reward_total();
    int64_t ignored_id = -1;
    assert(r2_diary_write_with_id("ignored diary fixture", &ignored_id) == -1);
    assert(ignored_id == 0);
    assert(scalar_int("SELECT COUNT(*) FROM diary_entries;") == 1);
    assert(reward_total() == before_reward);
    assert(sqlite3_exec(writer, "DROP TRIGGER ignore_diary_fixture;", NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_exec(writer,
        "CREATE TRIGGER fail_after_diary_fixture AFTER INSERT ON diary_entries "
        "WHEN NEW.entry='failed diary fixture' BEGIN SELECT RAISE(FAIL,'diary fixture'); END;",
        NULL, NULL, NULL) == SQLITE_OK);
    int64_t failed_id = -1;
    assert(r2_diary_write_with_id("failed diary fixture", &failed_id) == -1);
    assert(failed_id == 0);
    assert(scalar_int("SELECT COUNT(*) FROM diary_entries WHERE entry='failed diary fixture';") == 0);
    assert(reward_total() == before_reward);
    assert(sqlite3_exec(writer, "DROP TRIGGER fail_after_diary_fixture;", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(writer);

    log_ready = 1;
    assert(r2_diary_reconnect_history(10) >= 1);
    assert(r2_reward_reconnect_history(10) >= 1);

    assert(r2_diary_write("New reflection connected to history.") == 0);
    assert(scalar_int("SELECT COUNT(*) FROM diary_entries;") == 2);

    /* Diary review applies generic +1 feedback without name-specific rules. */
    assert(r2_reward_review_diary(100, "I learned something from this experience.") == 0);
    assert(r2_reward_review_diary(101, "I will reflect on what happened.") == 0);
    assert(r2_reward_review_diary(102, "I believe learning takes time.") == 0);
    assert(reward_total() == 5);
    assert(reward_link_count() == 5);
    assert(reward_memory_count() == 5);
    assert(r2_reward_reconnect_history(10) == 0);
    assert(scalar_int("SELECT COUNT(*) FROM r2_log_events "
                      "WHERE event_type='enjoyment_changed';") == 5);
    assert(r2_reward_current_modifier("diary_writing") >= 0);
    assert(r2_reward_current_modifier("diary_writing") <= 10);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_entry_links "
                      "WHERE log_event_id IS NOT NULL;") == 2);
    assert(scalar_int("SELECT COUNT(*) FROM r2_diary_entry_links "
                      "WHERE memory_indexed=1;") == 2);
    assert(scalar_int("SELECT COUNT(*) FROM r2_log_events "
                      "WHERE event_type='diary_entry_linked';") == 2);
    /* The event contains only a pointer; private diary prose is not copied
       into the factual Life Log or Observer-facing summaries. */
    assert(scalar_int("SELECT COUNT(*) FROM r2_log_events "
                      "WHERE details LIKE '%Legacy diary entry about learning%' "
                      "OR summary LIKE '%Legacy diary entry about learning%';") == 0);
    context = r2_diary_build_reflection_context(10);
    assert(context != NULL);
    assert(strstr(context, "Legacy diary entry about learning.") != NULL);
    assert(strstr(context, "New reflection connected to history.") != NULL);
    assert(strstr(context, "RECENT LIFE LOG EVENTS") != NULL);
    assert(strstr(context, "RELEVANT PERSISTENT MEMORIES") != NULL);
    assert(strstr(context, "Smoke-test retrieved memory") != NULL);
    free(context);

    /* Reconciliation is idempotent: a second pass must not duplicate events. */
    assert(r2_diary_reconnect_history(10) == 0);
    assert(scalar_int("SELECT COUNT(*) FROM r2_log_events "
                      "WHERE event_type='diary_entry_linked';") == 2);

    /* Foreground and background reflection can write concurrently. Each
       diary row must keep its own ID/link, and the Markdown append sequence
       must not race another writer. */
    {
        enum { WRITER_COUNT = 8, ENTRIES_PER_WRITER = 4 };
        pthread_t threads[WRITER_COUNT];
        ConcurrentDiaryWriter writers[WRITER_COUNT] = {0};
        for (int i = 0; i < WRITER_COUNT; ++i) {
            writers[i].thread_index = i;
            writers[i].entries = ENTRIES_PER_WRITER;
            assert(pthread_create(&threads[i], NULL,
                                  write_concurrent_diary_entries,
                                  &writers[i]) == 0);
        }
        for (int i = 0; i < WRITER_COUNT; ++i) {
            assert(pthread_join(threads[i], NULL) == 0);
            assert(writers[i].failed == 0);
        }
        assert(scalar_int("SELECT COUNT(*) FROM diary_entries "
                          "WHERE entry LIKE 'Concurrent diary thread %';") ==
               WRITER_COUNT * ENTRIES_PER_WRITER);
        assert(scalar_int("SELECT COUNT(*) FROM r2_diary_entry_links l "
                          "JOIN diary_entries d ON d.id=l.diary_entry_id "
                          "WHERE d.entry LIKE 'Concurrent diary thread %' "
                          "AND l.log_event_id>0 AND l.memory_indexed=1;") ==
               WRITER_COUNT * ENTRIES_PER_WRITER);
        assert(scalar_int("SELECT COUNT(DISTINCT l.log_event_id) "
                          "FROM r2_diary_entry_links l "
                          "JOIN diary_entries d ON d.id=l.diary_entry_id "
                          "WHERE d.entry LIKE 'Concurrent diary thread %';") ==
               WRITER_COUNT * ENTRIES_PER_WRITER);
        assert(scalar_int("SELECT COUNT(*) FROM r2_log_events "
                          "WHERE event_type='diary_entry_linked';") ==
               2 + WRITER_COUNT * ENTRIES_PER_WRITER);
        assert(r2_diary_reconnect_history(100) == 0);
    }

    /* The old key-only table is migrated lazily when the idempotent API is
       first used. Replaying the same reward must not increment totals twice. */
    int before_legacy_probe = reward_total();
    assert(r2_reward_apply_once("legacy-key-target", "legacy-key-source", 1,
                                "Legacy idempotency migration probe", 0) == 0);
    assert(reward_total() == before_legacy_probe + 1);
    assert(r2_reward_apply_once("legacy-key-target", "legacy-key-source", 1,
                                "Legacy idempotency migration probe", 0) == 1);
    assert(reward_total() == before_legacy_probe + 1);
    assert(reward_scalar_int("SELECT COUNT(*) FROM pragma_table_info('reward_once_keys') "
                             "WHERE name='created_at';") == 1);
    assert(reward_scalar_int("SELECT COUNT(*) FROM reward_once_keys k "
                             "JOIN reward_events e ON e.id=k.reward_event_id "
                             "WHERE k.target='legacy-key-target' AND k.source='legacy-key-source' "
                             "AND k.created_at=0 AND e.target=k.target AND e.source=k.source "
                             "AND e.reason='Legacy idempotency migration probe';") == 1);

    /* A legacy backlog larger than the page size must be fully reconnected
       in a single pass. Previously, only the first LIMIT rows were visited. */
    {
        enum { BACKLOG_ROWS = 13, PAGE_SIZE = 4 };
        int diary_before = scalar_int(
            "SELECT COUNT(*) FROM r2_diary_entry_links WHERE memory_indexed=1");
        int rewards_before = reward_link_count();
        sqlite3 *fixture = NULL;
        sqlite3_stmt *insert = NULL;
        assert(sqlite3_open(R2_DIARY_DATABASE, &fixture) == SQLITE_OK);
        assert(sqlite3_prepare_v2(fixture,
            "INSERT INTO diary_entries(entry,created_at,timestamp) VALUES(?,?,?)",
            -1, &insert, NULL) == SQLITE_OK);
        for (int i = 0; i < BACKLOG_ROWS; ++i) {
            char entry[128];
            snprintf(entry, sizeof(entry), "Unlinked legacy diary backlog item %d", i);
            assert(sqlite3_bind_text(insert, 1, entry, -1, SQLITE_TRANSIENT) == SQLITE_OK);
            assert(sqlite3_bind_text(insert, 2, "2002-03-04 05:06:07", -1,
                                     SQLITE_STATIC) == SQLITE_OK);
            assert(sqlite3_bind_text(insert, 3, "2002-03-04 05:06:07", -1,
                                     SQLITE_STATIC) == SQLITE_OK);
            assert(sqlite3_step(insert) == SQLITE_DONE);
            assert(sqlite3_reset(insert) == SQLITE_OK);
            assert(sqlite3_clear_bindings(insert) == SQLITE_OK);
        }
        sqlite3_finalize(insert);
        sqlite3_close(fixture);

        char reward_path[1024];
        snprintf(reward_path, sizeof(reward_path), "%s/r2_rewards.db", R2_HOME);
        assert(sqlite3_open(reward_path, &fixture) == SQLITE_OK);
        assert(sqlite3_prepare_v2(fixture,
            "INSERT INTO reward_events(target,source,points,reason,occurred_at,modifier,expires_at) "
            "VALUES('legacy backlog','old system',1,?,1000,1,2000)",
            -1, &insert, NULL) == SQLITE_OK);
        for (int i = 0; i < BACKLOG_ROWS; ++i) {
            char reason[128];
            snprintf(reason, sizeof(reason), "Unlinked legacy reward backlog item %d", i);
            assert(sqlite3_bind_text(insert, 1, reason, -1, SQLITE_TRANSIENT) == SQLITE_OK);
            assert(sqlite3_step(insert) == SQLITE_DONE);
            assert(sqlite3_reset(insert) == SQLITE_OK);
            assert(sqlite3_clear_bindings(insert) == SQLITE_OK);
        }
        sqlite3_finalize(insert);
        sqlite3_close(fixture);

        assert(r2_diary_reconnect_history(PAGE_SIZE) == BACKLOG_ROWS);
        assert(r2_reward_reconnect_history(PAGE_SIZE) == BACKLOG_ROWS);
        assert(scalar_int(
            "SELECT COUNT(*) FROM r2_diary_entry_links WHERE memory_indexed=1")
            == diary_before + BACKLOG_ROWS);
        assert(reward_link_count() == rewards_before + BACKLOG_ROWS);
        assert(r2_diary_reconnect_history(PAGE_SIZE) == 0);
        assert(r2_reward_reconnect_history(PAGE_SIZE) == 0);
    }

    /* A negative legacy placeholder, a misleading event from another source,
       and a blocked seed must not stop later pages or shorten timestamps. */
    assert(sqlite3_open(R2_DIARY_DATABASE, &writer) == SQLITE_OK);
    assert(sqlite3_exec(writer,
        "INSERT INTO diary_entries(entry,created_at,timestamp) VALUES"
        "('negative pointer fixture',printf('%0900d',0)||'TIME-END','legacy'),"
        "('blocked seed fixture','2004-01-02','legacy'),"
        "('later page fixture','2004-01-03','legacy');"
        "INSERT INTO r2_diary_entry_links(diary_entry_id,log_event_id,linked_at,memory_indexed) "
        "SELECT id,-7,'legacy',1 FROM diary_entries WHERE entry='negative pointer fixture';"
        "INSERT INTO r2_log_events(local_time,category,event_type,summary,details,source) "
        "SELECT 'legacy','thinking','diary_entry_linked','wrong owner',"
        "'diary_entry_id='||id||'; misleading','other module' "
        "FROM diary_entries WHERE entry='negative pointer fixture';"
        "CREATE TRIGGER block_seed BEFORE INSERT ON r2_diary_entry_links "
        "WHEN NEW.diary_entry_id=(SELECT id FROM diary_entries WHERE entry='blocked seed fixture') "
        "BEGIN SELECT RAISE(IGNORE); END;",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(r2_diary_reconnect_history(1) == 2);
    assert(scalar_int(
        "SELECT COUNT(*) FROM diary_entries d JOIN r2_diary_entry_links l ON l.diary_entry_id=d.id "
        "JOIN r2_log_events e ON e.id=l.log_event_id WHERE d.entry='negative pointer fixture' "
        "AND l.linked_at=d.created_at AND e.source='r2_diary.c' AND e.memory_saved=1 "
        "AND instr(e.details,'created_at='||d.created_at||';')>0;") == 1);
    assert(r2_diary_reconnect_history(1) == -1);
    assert(sqlite3_exec(writer, "DROP TRIGGER block_seed;", NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(writer) == SQLITE_OK);
    assert(r2_diary_reconnect_history(1) == 1);
    assert(r2_diary_reconnect_history(1) == 0);

    verify_mirror_flush_failure();
    verify_mirror_symlink_is_not_followed();
    verify_detached_mirror_is_replayed();
    verify_workspace_search_allocation();
    verify_workspace_text_byte_counts();
    verify_diary_workspace_path_swaps();
    verify_recall_during_mirror();
    verify_diary_record_text_types();
    r2_diary_shutdown();
    assert(r2_diary_recent(1) == NULL);
    puts("Diary/Life Log/memory integration smoke test passed.");
    return 0;
}
