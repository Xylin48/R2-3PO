/*
 * ============================================================
 * R2-3PO LIFE LOG
 * ============================================================
 *
 * Log.c maintains a durable chronological record of R2's actual
 * operation, observations, system state, and milestones.
 *
 * This is NOT the private reflective diary:
 *
 *   r2_diary.c  -> first-person reflection and diary writing
 *   Log.c       -> factual event chronology and system history
 *   r2.c        -> existing conversation, memory, and model core
 *
 * The Life Log uses the existing R2 SQLite database but owns a
 * separate connection and creates only r2_log_* tables. It does
 * not alter memories or diary_entries.
 *
 * Build with the existing R2 modules and SQLite:
 *   gcc ... r2.c shell.c r2_diary.c Log.c Ears.c Eyes.c ...
 * ============================================================
 */

#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "Log.h"
#include "r2_evidence_identity_sqlite.h"
#include "SensoryJournal.h"
#include "Addiction.h"
#include "r2.h"
#include "r2_diary.h"
#include "r2_input.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/types.h>

#ifdef __linux__
#include <sys/sysinfo.h>
#endif

#include <sqlite3.h>

#define R2_LOG_MAX_TEXT       65536
#define R2_LOG_DEFAULT_LIMIT  25
#define R2_LOG_MAX_LIMIT      500

static sqlite3 *log_db = NULL;
static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t log_location_lock = PTHREAD_MUTEX_INITIALIZER;
static int log_initialized = 0;
static int64_t current_session_id = 0;
static struct timespec process_start_time;
static int process_clock_ready = 0;
static int log_link_locked(int64_t from_event_id, int64_t to_event_id,
                           const char *relationship, const char *notes);
static int log_link_context_review_locked(int64_t archive_id, int64_t conversation_id);
static int log_session_end_locked(const char *reason);

/* ------------------------------------------------------------
 * SMALL INTERNAL HELPERS
 * ------------------------------------------------------------ */

static const char *category_name(R2LogCategory category)
{
    switch (category) {
        case R2_LOG_SYSTEM:     return "system";
        case R2_LOG_LIFECYCLE:  return "lifecycle";
        case R2_LOG_SENSORY:    return "sensory";
        case R2_LOG_THINKING:   return "thinking";
        case R2_LOG_FILESYSTEM: return "filesystem";
        case R2_LOG_MEDIA:      return "media";
        case R2_LOG_WORLD:      return "world";
        case R2_LOG_MILESTONE:  return "milestone";
        case R2_LOG_MEMORY:     return "memory";
        case R2_LOG_EXPERIMENT: return "experiment";
        case R2_LOG_ERROR:      return "error";
        case R2_LOG_EMOTION:    return "emotion";
        case R2_LOG_BELIEF:     return "belief";
        case R2_LOG_CONTINUITY: return "continuity";
        case R2_LOG_CONVERSATION:return "conversation";
        case R2_LOG_HYPOTHETICAL:return "hypothetical";
        default:                return "other";
    }
}

static void timestamp_pair(char *utc, size_t utc_size,
                           char *local, size_t local_size)
{
    time_t now = time(NULL);
    struct tm tm_utc;
    struct tm tm_local;

    if (utc && utc_size) {
        if (gmtime_r(&now, &tm_utc))
            strftime(utc, utc_size, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
        else
            snprintf(utc, utc_size, "unavailable");
    }

    if (local && local_size) {
        if (localtime_r(&now, &tm_local))
            strftime(local, local_size, "%Y-%m-%d %H:%M:%S %z",
                     &tm_local);
        else
            snprintf(local, local_size, "unavailable");
    }
}

void r2_log_local_time(char *out, size_t size)
{
    timestamp_pair(NULL, 0, out, size);
}

uint64_t r2_log_elapsed_ms(void)
{
    struct timespec now;

    if (!process_clock_ready)
        return 0;

    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        return 0;

    int64_t seconds = (int64_t)now.tv_sec -
                      (int64_t)process_start_time.tv_sec;
    int64_t nanoseconds = (int64_t)now.tv_nsec -
                          (int64_t)process_start_time.tv_nsec;

    if (nanoseconds < 0) {
        seconds--;
        nanoseconds += 1000000000LL;
    }

    if (seconds < 0)
        return 0;

    return (uint64_t)seconds * 1000ULL +
           (uint64_t)nanoseconds / 1000000ULL;
}

static int exec_sql(const char *sql)
{
    char *error = NULL;
    int rc = sqlite3_exec(log_db, sql, NULL, NULL, &error);

    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Life Log] SQLite error: %s\n",
                error ? error : sqlite3_errmsg(log_db));
        sqlite3_free(error);
        return -1;
    }

    return 0;
}

/* Call with log_lock held and an owned write transaction. */
static int log_finish_write(int saved)
{
    if (saved && exec_sql("COMMIT;") == 0) return 0;
    if (!sqlite3_get_autocommit(log_db)) (void)exec_sql("ROLLBACK;");
    return -1;
}

static int bind_optional_text(sqlite3_stmt *statement, int index,
                              const char *value)
{
    if (value)
        return sqlite3_bind_text(statement, index, value, -1,
                                 SQLITE_TRANSIENT);

    return sqlite3_bind_null(statement, index);
}

static int valid_text(const char *value)
{
    return value && value[0] != '\0';
}

typedef enum {
    LOG_TEXT_ERROR = -1,
    LOG_TEXT_OK = 0,
    LOG_TEXT_UNREPRESENTABLE
} LogTextResult;

/* Formatting a prefix of a stored text field would misrepresent the record. */
static LogTextResult log_read_text_fields(sqlite3_stmt *statement, int first, int count,
                                         const char **fields)
{
    for (int i = 0; i < count; ++i) {
        int column = first + i;
        int type = sqlite3_column_type(statement, column);
        const char *value = (const char *)sqlite3_column_text(statement, column);
        if (!value && type != SQLITE_NULL) return LOG_TEXT_ERROR;
        if (value && strlen(value) != (size_t)sqlite3_column_bytes(statement, column))
            return LOG_TEXT_UNREPRESENTABLE;
        fields[i] = value;
    }
    return LOG_TEXT_OK;
}

/* Validate source fields before SQLite formatting or outcome aggregation. */
static void log_evidence_text_valid(sqlite3_context *context, int argc, sqlite3_value **args)
{
    (void)argc;
    if (sqlite3_value_type(args[0]) != SQLITE_TEXT) {
        sqlite3_result_int(context, 0);
        return;
    }
    const char *value = (const char *)sqlite3_value_text(args[0]);
    if (!value) {
        sqlite3_result_error_nomem(context);
        return;
    }
    sqlite3_result_int(context, *value && strlen(value) == (size_t)sqlite3_value_bytes(args[0]) &&
                       r2_input_is_utf8(value));
}

/* SQLite folds ASCII case for these literal topic searches.
 * Non-ASCII bytes go to the normal SQL comparison. */
static int log_text_has_ascii_byte(const unsigned char *text, size_t length, unsigned char byte)
{
    if (byte >= 0x80 || memchr(text, byte, length)) return 1;
    if (byte >= 'A' && byte <= 'Z') return memchr(text, byte + ('a' - 'A'), length) != NULL;
    if (byte >= 'a' && byte <= 'z') return memchr(text, byte - ('a' - 'A'), length) != NULL;
    return 0;
}

/* A first or last byte missing from every possible match makes a folded
 * copy unnecessary. Positive candidates still use SQLite's exact search. */
static void log_text_candidate(sqlite3_context *context, int argc, sqlite3_value **args)
{
    (void)argc;
    if (sqlite3_value_type(args[0]) == SQLITE_NULL || sqlite3_value_type(args[1]) == SQLITE_NULL)
        return;
    const unsigned char *text = sqlite3_value_text(args[0]);
    const unsigned char *term = sqlite3_value_text(args[1]);
    if (!text || !term) {
        sqlite3_result_error_nomem(context);
        return;
    }
    int length = sqlite3_value_bytes(args[0]);
    int term_length = sqlite3_value_bytes(args[1]);
    if (!term_length || term_length > length) {
        sqlite3_result_int(context, !term_length);
        return;
    }

    size_t last = (size_t)term_length - 1;
    size_t positions = (size_t)length - last;
    sqlite3_result_int(context, log_text_has_ascii_byte(text + last, positions, term[last]) &&
                                (!last || log_text_has_ascii_byte(text, positions, term[0])));
}

static int log_scope_word_byte(unsigned char byte)
{
    return isalnum(byte) || byte == '_' || byte >= 0x80;
}

/* Scope labels are literal phrases. Keep the database's ASCII case folding
 * and do not allow a match inside a larger word or a UTF-8 sequence. */
static void log_scope_mentioned(sqlite3_context *context, int argc, sqlite3_value **args)
{
    (void)argc;
    if (sqlite3_value_type(args[0]) != SQLITE_TEXT || sqlite3_value_type(args[1]) != SQLITE_TEXT) {
        sqlite3_result_int(context, 0);
        return;
    }
    const char *query = (const char *)sqlite3_value_text(args[0]);
    const char *scope = (const char *)sqlite3_value_text(args[1]);
    if (!query || !scope) {
        sqlite3_result_error_nomem(context);
        return;
    }
    size_t length = strlen(scope);
    int matched = 0;
    if (length) {
        const char *at = query;
        while ((at = strstr(at, scope))) {
            if ((at == query || !log_scope_word_byte((unsigned char)at[-1]) ||
                 !log_scope_word_byte((unsigned char)scope[0])) &&
                (!log_scope_word_byte((unsigned char)at[length]) ||
                 !log_scope_word_byte((unsigned char)scope[length - 1]))) {
                matched = 1;
                break;
            }
            ++at;
        }
    }
    sqlite3_result_int(context, matched);
}

/* Grow to preserve complete selected query records; never clip their text. */
static int append_text(char **buffer, size_t *length, size_t *capacity,
                       const char *format, ...)
{
    va_list args;
    va_list copy;
    int needed;

    va_start(args, format);
    va_copy(copy, args);
    needed = vsnprintf(NULL, 0, format, copy);
    va_end(copy);

    if (needed < 0) {
        va_end(args);
        return -1;
    }

    if (*length == SIZE_MAX || (size_t)needed > SIZE_MAX - *length - 1) {
        va_end(args);
        errno = EOVERFLOW;
        return -1;
    }

    size_t required = *length + (size_t)needed + 1;

    if (required > *capacity) {
        size_t next = *capacity ? *capacity : 4096;

        while (next < required) {
            if (next > SIZE_MAX / 2) {
                next = required;
                break;
            }
            next *= 2;
        }

        char *grown = realloc(*buffer, next);
        if (!grown) {
            va_end(args);
            return -1;
        }

        *buffer = grown;
        *capacity = next;
    }

    vsnprintf(*buffer + *length, *capacity - *length, format, args);
    *length += (size_t)needed;
    va_end(args);
    return 0;
}

static int log_column_exists(const char *table, const char *column)
{
    char sql[256];
    int n = snprintf(sql, sizeof(sql), "PRAGMA table_info(%s)", table);
    if (n < 0 || (size_t)n >= sizeof(sql)) return -1;
    sqlite3_stmt *st = NULL;
    int found = 0;
    int rc = sqlite3_prepare_v2(log_db, sql, -1, &st, NULL);
    if (rc == SQLITE_OK) {
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            const unsigned char *name = sqlite3_column_text(st, 1);
            if (!name) {
                rc = SQLITE_NOMEM;
                break;
            }
            if (!strcasecmp((const char *)name, column))
                found = 1;
        }
    }
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? found : -1;
}

static int log_ensure_column(const char *table, const char *column,
                             const char *definition)
{
    int exists = log_column_exists(table, column);
    if (exists < 0) return SQLITE_ERROR;
    if (exists) return SQLITE_OK;
    char sql[512];
    int n = snprintf(sql, sizeof(sql), "ALTER TABLE %s ADD COLUMN %s %s;",
                     table, column, definition);
    if (n < 0 || (size_t)n >= sizeof(sql)) return SQLITE_TOOBIG;
    return sqlite3_exec(log_db, sql, NULL, NULL, NULL);
}

/* Fresh archives already have UNIQUE(event_id). Older beta archives
 * acquire event_id by ALTER TABLE, so they need a nonunique lookup
 * index. Never enforce uniqueness retroactively or discard old rows. */
static int log_archive_event_index_exists(void)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT EXISTS(SELECT 1 FROM pragma_index_list('r2_log_conversations','main') l "
        "JOIN pragma_index_xinfo(l.name,'main') x "
        "WHERE l.partial=0 AND x.seqno=0 AND x.key=1 "
        "AND x.name='event_id' COLLATE NOCASE AND x.coll='BINARY');",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int found = rc == SQLITE_ROW ? sqlite3_column_int(st, 0) : -1;
    if (rc == SQLITE_ROW) rc = sqlite3_step(st);
    return sqlite3_finalize(st) == SQLITE_OK && rc == SQLITE_DONE ? found : -1;
}

static int log_ensure_archive_event_index(void)
{
    int indexed = log_archive_event_index_exists();
    if (indexed < 0) return -1;
    if (indexed) return 0;
    if (exec_sql("CREATE INDEX IF NOT EXISTS r2_log_conversations_event_idx "
                 "ON r2_log_conversations(event_id COLLATE BINARY);") != 0) return -1;
    return log_archive_event_index_exists() == 1 ? 0 : -1;
}

static int migrate_legacy_log_schema(void)
{
    static const char *const columns[][3] = {
        {"r2_log_sessions","started_utc","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_sessions","started_local","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_sessions","ended_utc","TEXT"},
        {"r2_log_sessions","ended_local","TEXT"},
        {"r2_log_sessions","start_monotonic_ms","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_sessions","end_monotonic_ms","INTEGER"},
        {"r2_log_sessions","process_id","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_sessions","end_reason","TEXT"},

        {"r2_log_events","utc_time","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_events","local_time","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_events","monotonic_ms","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_events","session_id","INTEGER"},
        {"r2_log_events","category","TEXT NOT NULL DEFAULT 'system'"},
        {"r2_log_events","event_type","TEXT NOT NULL DEFAULT 'legacy'"},
        {"r2_log_events","summary","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_events","details","TEXT"},
        {"r2_log_events","source","TEXT"},
        {"r2_log_events","related_event_id","INTEGER"},
        {"r2_log_events","memory_saved","INTEGER NOT NULL DEFAULT 0"},

        {"r2_log_activity_sessions","activity_key","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_activity_sessions","activity_name","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_activity_sessions","started_utc","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_activity_sessions","started_local","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_activity_sessions","started_epoch","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_activity_sessions","start_monotonic_ms","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_activity_sessions","ended_utc","TEXT"},
        {"r2_log_activity_sessions","ended_local","TEXT"},
        {"r2_log_activity_sessions","ended_epoch","INTEGER"},
        {"r2_log_activity_sessions","duration_ms","INTEGER"},
        {"r2_log_activity_sessions","last_verified_state","TEXT"},
        {"r2_log_activity_sessions","stop_reason","TEXT"},
        {"r2_log_activity_sessions","start_event_id","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_activity_sessions","end_event_id","INTEGER"},
        {"r2_log_activity_sessions","status","TEXT NOT NULL DEFAULT 'active'"},

        {"r2_log_location_state","current_location","TEXT NOT NULL DEFAULT 'home'"},
        {"r2_log_location_state","is_home","INTEGER NOT NULL DEFAULT 1"},
        {"r2_log_location_state","was_away","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_location_state","welcome_pending","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_location_state","updated_utc","TEXT NOT NULL DEFAULT ''"},

        {"r2_log_milestones","milestone_key","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_milestones","description","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_milestones","first_event_id","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_milestones","recorded_utc","TEXT NOT NULL DEFAULT ''"},

        {"r2_log_conversations","event_id","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_conversations","user_text","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_conversations","assistant_text","TEXT NOT NULL DEFAULT ''"},

        {"r2_log_inner_states","event_id","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_inner_states","state_kind","TEXT NOT NULL DEFAULT 'unknown'"},
        {"r2_log_inner_states","description","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_inner_states","evidence","TEXT"},
        {"r2_log_inner_states","confidence","REAL"},
        {"r2_log_inner_states","origin","TEXT"},

        {"r2_log_beliefs","belief_key","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_beliefs","belief","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_beliefs","evidence","TEXT"},
        {"r2_log_beliefs","confidence","REAL"},
        {"r2_log_beliefs","status","TEXT NOT NULL DEFAULT 'tentative'"},
        {"r2_log_beliefs","origin","TEXT"},
        {"r2_log_beliefs","first_seen_utc","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_beliefs","last_updated_utc","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_beliefs","last_event_id","INTEGER NOT NULL DEFAULT 0"},

        {"r2_log_continuity","item_key","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_continuity","item_type","TEXT NOT NULL DEFAULT 'task'"},
        {"r2_log_continuity","title","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_continuity","description","TEXT"},
        {"r2_log_continuity","status","TEXT NOT NULL DEFAULT 'open'"},
        {"r2_log_continuity","next_action","TEXT"},
        {"r2_log_continuity","origin","TEXT"},
        {"r2_log_continuity","first_seen_utc","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_continuity","last_updated_utc","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_continuity","completed_utc","TEXT"},
        {"r2_log_continuity","last_event_id","INTEGER NOT NULL DEFAULT 0"},

        {"r2_log_links","from_event_id","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_links","to_event_id","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_links","relationship","TEXT NOT NULL DEFAULT 'related'"},
        {"r2_log_links","notes","TEXT"},
        {"r2_log_links","created_utc","TEXT NOT NULL DEFAULT ''"},

        {"r2_log_hypotheticals","event_id","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_hypotheticals","scenario","TEXT NOT NULL DEFAULT ''"},
        {"r2_log_hypotheticals","assumptions","TEXT"},
        {"r2_log_hypotheticals","predicted_outcome","TEXT"},
        {"r2_log_hypotheticals","conclusion","TEXT"},
        {"r2_log_hypotheticals","origin","TEXT"},

        {"r2_log_context_reviews","conversation_event_id","INTEGER"},
        {"r2_log_system_snapshots","event_id","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_system_snapshots","hostname","TEXT"},
        {"r2_log_system_snapshots","operating_system","TEXT"},
        {"r2_log_system_snapshots","kernel_release","TEXT"},
        {"r2_log_system_snapshots","machine","TEXT"},
        {"r2_log_system_snapshots","process_id","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_system_snapshots","process_elapsed_ms","INTEGER NOT NULL DEFAULT 0"},
        {"r2_log_system_snapshots","system_uptime_seconds","INTEGER"},
        {"r2_log_system_snapshots","total_ram_bytes","INTEGER"},
        {"r2_log_system_snapshots","free_ram_bytes","INTEGER"},
        {"r2_log_system_snapshots","workspace_total_bytes","INTEGER"},
        {"r2_log_system_snapshots","workspace_free_bytes","INTEGER"}
    };

    for (size_t i = 0; i < sizeof(columns) / sizeof(columns[0]); ++i) {
        if (log_ensure_column(columns[i][0], columns[i][1], columns[i][2]) != SQLITE_OK) {
            fprintf(stderr, "[R2 Log] Could not migrate %s.%s: %s\n",
                    columns[i][0], columns[i][1], sqlite3_errmsg(log_db));
            return -1;
        }
    }

    /* Older beta tables used event_id/related_event_id for links. Preserve
       those actual endpoints when upgrading to the current column names. */
    int old_from = log_column_exists("r2_log_links", "event_id");
    int old_to = log_column_exists("r2_log_links", "related_event_id");
    if (old_from < 0 || old_to < 0) return -1;
    if (old_from &&
        exec_sql("UPDATE r2_log_links SET from_event_id=event_id "
                 "WHERE (from_event_id IS NULL OR from_event_id<=0) AND event_id>0;") != 0)
        return -1;
    if (old_to &&
        exec_sql("UPDATE r2_log_links SET to_event_id=related_event_id "
                 "WHERE (to_event_id IS NULL OR to_event_id<=0) AND related_event_id>0;") != 0)
        return -1;

    /* Existing tables are upgraded before indexes are created, so a missing
       column from an older beta cannot abort the entire Life Log startup. */
    if (log_ensure_archive_event_index() != 0) return -1;
    return exec_sql(
        "CREATE INDEX IF NOT EXISTS r2_log_events_time_idx ON r2_log_events(id);"
        "CREATE INDEX IF NOT EXISTS r2_log_events_category_idx ON r2_log_events(category,id);"
        "CREATE INDEX IF NOT EXISTS r2_log_events_turn_discovery_idx ON r2_log_events(id) WHERE "
        R2_EVIDENCE_LOG_TURN_FILTER("") ";"
        "CREATE INDEX IF NOT EXISTS r2_log_activity_key_idx ON r2_log_activity_sessions(activity_key,status);"
        "CREATE INDEX IF NOT EXISTS r2_log_inner_states_kind_idx ON r2_log_inner_states(state_kind,id);"
        "CREATE INDEX IF NOT EXISTS r2_log_continuity_status_idx ON r2_log_continuity(status,item_type);");
}

static int ensure_tables(void)
{
    static const char *schema =
        "CREATE TABLE IF NOT EXISTS r2_log_sessions ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " started_utc TEXT NOT NULL,"
        " started_local TEXT NOT NULL,"
        " ended_utc TEXT,"
        " ended_local TEXT,"
        " start_monotonic_ms INTEGER NOT NULL,"
        " end_monotonic_ms INTEGER,"
        " process_id INTEGER NOT NULL,"
        " end_reason TEXT"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_events ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " utc_time TEXT NOT NULL,"
        " local_time TEXT NOT NULL,"
        " monotonic_ms INTEGER NOT NULL,"
        " session_id INTEGER,"
        " category TEXT NOT NULL,"
        " event_type TEXT NOT NULL,"
        " summary TEXT NOT NULL,"
        " details TEXT,"
        " source TEXT,"
        " related_event_id INTEGER,"
        " memory_saved INTEGER NOT NULL DEFAULT 0,"
        " FOREIGN KEY(session_id) REFERENCES r2_log_sessions(id),"
        " FOREIGN KEY(related_event_id) REFERENCES r2_log_events(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_reality_keys ("
        " delivery_key TEXT PRIMARY KEY NOT NULL,"
        " event_id INTEGER NOT NULL UNIQUE REFERENCES r2_log_events(id),"
        " remember INTEGER NOT NULL CHECK(remember IN (0,1))"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_visual_keys ("
        " archive_key TEXT PRIMARY KEY NOT NULL,"
        " event_id INTEGER NOT NULL UNIQUE REFERENCES r2_log_events(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_activity_sessions ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " activity_key TEXT NOT NULL,"
        " activity_name TEXT NOT NULL,"
        " started_utc TEXT NOT NULL,"
        " started_local TEXT NOT NULL,"
        " started_epoch INTEGER NOT NULL,"
        " start_monotonic_ms INTEGER NOT NULL,"
        " ended_utc TEXT,"
        " ended_local TEXT,"
        " ended_epoch INTEGER,"
        " duration_ms INTEGER,"
        " last_verified_state TEXT,"
        " stop_reason TEXT,"
        " start_event_id INTEGER NOT NULL,"
        " end_event_id INTEGER,"
        " status TEXT NOT NULL DEFAULT 'active',"
        " FOREIGN KEY(start_event_id) REFERENCES r2_log_events(id),"
        " FOREIGN KEY(end_event_id) REFERENCES r2_log_events(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_location_state ("
        " id INTEGER PRIMARY KEY CHECK(id=1),"
        " current_location TEXT NOT NULL,"
        " is_home INTEGER NOT NULL DEFAULT 1,"
        " was_away INTEGER NOT NULL DEFAULT 0,"
        " welcome_pending INTEGER NOT NULL DEFAULT 0,"
        " updated_utc TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_milestones ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " milestone_key TEXT NOT NULL UNIQUE,"
        " description TEXT NOT NULL,"
        " first_event_id INTEGER NOT NULL,"
        " recorded_utc TEXT NOT NULL,"
        " FOREIGN KEY(first_event_id) REFERENCES r2_log_events(id)"
        ");"

        "CREATE TABLE IF NOT EXISTS r2_log_conversations ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " event_id INTEGER NOT NULL UNIQUE,"
        " user_text TEXT NOT NULL,"
        " assistant_text TEXT NOT NULL,"
        " FOREIGN KEY(event_id) REFERENCES r2_log_events(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_pending_conversations ("
        " event_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id),"
        " user_text TEXT NOT NULL, assistant_text TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_pending_turn_links ("
        " event_id INTEGER NOT NULL REFERENCES r2_log_events(id),"
        " kind INTEGER NOT NULL CHECK(kind IN (0,1)),"
        " target_id INTEGER NOT NULL CHECK(target_id>0),"
        " PRIMARY KEY(event_id,kind,target_id)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_pending_turn_sources ("
        " event_id INTEGER NOT NULL REFERENCES r2_log_events(id),"
        " ordinal INTEGER NOT NULL CHECK(ordinal>=0),"
        " kind INTEGER NOT NULL CHECK(kind BETWEEN 0 AND 8),"
        " source TEXT NOT NULL CHECK(length(source)>0),"
        " PRIMARY KEY(event_id,ordinal)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_pending_hands ("
        " event_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id),"
        " archive_path TEXT"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_hands_results ("
        " outcome_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id),"
        " result TEXT NOT NULL, delivered_to INTEGER REFERENCES r2_log_events(id)"
        ");"
        "CREATE INDEX IF NOT EXISTS r2_log_hands_results_pending "
        "ON r2_log_hands_results(outcome_id) WHERE delivered_to IS NULL;"
        "CREATE TABLE IF NOT EXISTS r2_log_pending_learning ("
        " event_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id),"
        " user_text TEXT NOT NULL, assistant_text TEXT NOT NULL, tool_result TEXT"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_pending_self_reports ("
        " event_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id),"
        " assistant_text TEXT NOT NULL, extraction TEXT"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_self_report_records ("
        " parent_event_id INTEGER NOT NULL REFERENCES r2_log_pending_self_reports(event_id) ON DELETE CASCADE,"
        " ordinal INTEGER NOT NULL, child_event_id INTEGER NOT NULL REFERENCES r2_log_events(id),"
        " PRIMARY KEY(parent_event_id,ordinal)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_structured_revisions ("
        " event_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id),"
        " record_key TEXT NOT NULL, item_type TEXT, status TEXT NOT NULL,"
        " description TEXT, next_action TEXT, evidence TEXT, confidence REAL,"
        " CHECK(confidence IS NULL OR (confidence>=0 AND confidence<=1)),"
        " CHECK((item_type IS NULL AND description IS NULL AND next_action IS NULL)"
        " OR (item_type IS NOT NULL AND confidence IS NULL))"
        ");"
        "CREATE TRIGGER IF NOT EXISTS r2_log_structured_revision_no_update "
        "BEFORE UPDATE ON r2_log_structured_revisions BEGIN "
        "SELECT RAISE(ABORT,'immutable structured revision'); END;"
        "CREATE TRIGGER IF NOT EXISTS r2_log_structured_revision_no_delete "
        "BEFORE DELETE ON r2_log_structured_revisions BEGIN "
        "SELECT RAISE(ABORT,'immutable structured revision'); END;"
        "CREATE TRIGGER IF NOT EXISTS r2_log_structured_revision_no_replace "
        "BEFORE INSERT ON r2_log_structured_revisions WHEN EXISTS("
        "SELECT 1 FROM r2_log_structured_revisions WHERE event_id=NEW.event_id) BEGIN "
        "SELECT RAISE(ABORT,'immutable structured revision'); END;"
        "CREATE TABLE IF NOT EXISTS r2_log_inner_states ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " event_id INTEGER NOT NULL,"
        " state_kind TEXT NOT NULL,"
        " description TEXT NOT NULL,"
        " evidence TEXT,"
        " confidence REAL,"
        " origin TEXT,"
        " FOREIGN KEY(event_id) REFERENCES r2_log_events(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_beliefs ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " belief_key TEXT NOT NULL UNIQUE,"
        " belief TEXT NOT NULL,"
        " evidence TEXT,"
        " confidence REAL,"
        " status TEXT NOT NULL,"
        " origin TEXT,"
        " first_seen_utc TEXT NOT NULL,"
        " last_updated_utc TEXT NOT NULL,"
        " last_event_id INTEGER NOT NULL,"
        " FOREIGN KEY(last_event_id) REFERENCES r2_log_events(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_continuity ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " item_key TEXT NOT NULL UNIQUE,"
        " item_type TEXT NOT NULL,"
        " title TEXT NOT NULL,"
        " description TEXT,"
        " status TEXT NOT NULL,"
        " next_action TEXT,"
        " origin TEXT,"
        " first_seen_utc TEXT NOT NULL,"
        " last_updated_utc TEXT NOT NULL,"
        " completed_utc TEXT,"
        " last_event_id INTEGER NOT NULL,"
        " FOREIGN KEY(last_event_id) REFERENCES r2_log_events(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_links ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " from_event_id INTEGER NOT NULL,"
        " to_event_id INTEGER NOT NULL,"
        " relationship TEXT NOT NULL,"
        " notes TEXT,"
        " created_utc TEXT NOT NULL,"
        " UNIQUE(from_event_id, to_event_id, relationship),"
        " FOREIGN KEY(from_event_id) REFERENCES r2_log_events(id),"
        " FOREIGN KEY(to_event_id) REFERENCES r2_log_events(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_sensory_journal_reflection_links ("
        " event_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id),"
        " diary_entry_id INTEGER NOT NULL REFERENCES diary_entries(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_hypotheticals ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " event_id INTEGER NOT NULL UNIQUE,"
        " scenario TEXT NOT NULL,"
        " assumptions TEXT,"
        " predicted_outcome TEXT,"
        " conclusion TEXT,"
        " origin TEXT,"
        " FOREIGN KEY(event_id) REFERENCES r2_log_events(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_context_reviews ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " request TEXT NOT NULL,"
        " original_context TEXT NOT NULL,"
        " review_notes TEXT NOT NULL,"
        " conversation_event_id INTEGER,"
        " created_utc TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_log_reflection_reviews ("
        " event_id INTEGER NOT NULL REFERENCES r2_log_events(id),"
        " ordinal INTEGER NOT NULL,"
        " archive_id INTEGER NOT NULL REFERENCES r2_log_context_reviews(id),"
        " PRIMARY KEY(event_id,ordinal));"
        "CREATE TABLE IF NOT EXISTS r2_log_system_snapshots ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " event_id INTEGER NOT NULL,"
        " hostname TEXT,"
        " operating_system TEXT,"
        " kernel_release TEXT,"
        " machine TEXT,"
        " process_id INTEGER NOT NULL,"
        " process_elapsed_ms INTEGER NOT NULL,"
        " system_uptime_seconds INTEGER,"
        " total_ram_bytes INTEGER,"
        " free_ram_bytes INTEGER,"
        " workspace_total_bytes INTEGER,"
        " workspace_free_bytes INTEGER,"
        " FOREIGN KEY(event_id) REFERENCES r2_log_events(id)"
        ");";

    if (exec_sql(schema) != 0 || migrate_legacy_log_schema() != 0)
        return -1;

    return exec_sql("CREATE INDEX IF NOT EXISTS r2_log_links_target_idx "
                    "ON r2_log_links(to_event_id,relationship,from_event_id);"
                    "CREATE TABLE IF NOT EXISTS r2_log_learning_trials("
                    "event_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id),"
                    "scope TEXT NOT NULL COLLATE NOCASE, choice TEXT NOT NULL COLLATE NOCASE,"
                    "outcome INTEGER NOT NULL CHECK(outcome IN(-1,0,1)));"
                    "CREATE INDEX IF NOT EXISTS r2_log_learning_trials_scope_idx "
                    "ON r2_log_learning_trials(scope,choice,event_id);"
                    "CREATE INDEX IF NOT EXISTS r2_log_activity_start_event_idx "
                    "ON r2_log_activity_sessions(start_event_id);"
                    "CREATE INDEX IF NOT EXISTS r2_log_activity_end_event_idx "
                    "ON r2_log_activity_sessions(end_event_id);"
                    "CREATE INDEX IF NOT EXISTS r2_log_continuity_intention_key_idx "
                    "ON r2_log_continuity(item_key COLLATE NOCASE);"
                    "CREATE TABLE IF NOT EXISTS r2_log_intention_checkpoints("
                    "item_key TEXT PRIMARY KEY COLLATE NOCASE,"
                    "checkpoint_event_id INTEGER NOT NULL REFERENCES r2_log_events(id),"
                    "condition_type TEXT NOT NULL, status TEXT NOT NULL "
                    "CHECK(status IN('paused','cancelled','completed')));");
}

typedef struct R2LegacyLogLinkBackfill {
    const char *table;
    const char *link_column;
    const char *summary_expression;
    const char *details_expression;
} R2LegacyLogLinkBackfill;

/* SQLite text can contain NUL bytes. Encode such a legacy value losslessly
 * so the recovered event remains usable through the text recall interface. */
static char *log_legacy_text(sqlite3_stmt *st, int column)
{
    const unsigned char *value = sqlite3_column_text(st, column);
    if (!value) return NULL; /* These queries use COALESCE. */
    size_t length = (size_t)sqlite3_column_bytes(st, column);
    char *encoded = NULL;
    const char *text = r2_log_render_archive_text(value, length, &encoded);
    return encoded ? encoded : text ? strdup(text) : NULL;
}

static int64_t log_insert_event_locked(R2LogCategory category,
                                       const char *event_type, const char *summary,
                                       const char *details, const char *source);

/* Startup owns log_lock and the schema migration transaction. */
static int log_backfill_one_legacy_link(const R2LegacyLogLinkBackfill *spec)
{
    if (!spec || !spec->table || !spec->link_column ||
        !spec->summary_expression || !spec->details_expression)
        return -1;

    char select_sql[4096];
    int n = snprintf(select_sql, sizeof(select_sql),
        "SELECT t.id, COALESCE((%s),''), COALESCE((%s),'') "
        "FROM %s AS t WHERE t.%s IS NULL OR t.%s<=0 OR NOT EXISTS "
        "(SELECT 1 FROM r2_log_events e WHERE e.id=t.%s) "
        "ORDER BY t.id LIMIT 1;",
        spec->summary_expression, spec->details_expression,
        spec->table, spec->link_column, spec->link_column, spec->link_column);
    if (n < 0 || (size_t)n >= sizeof(select_sql))
        return -1;

    for (;;) {
        sqlite3_stmt *st = NULL;
        int rc = sqlite3_prepare_v2(log_db, select_sql, -1, &st, NULL);
        if (rc != SQLITE_OK) {
            if (st) sqlite3_finalize(st);
            fprintf(stderr, "[R2 Log] Could not inspect legacy link %s.%s: %s\n",
                    spec->table, spec->link_column, sqlite3_errmsg(log_db));
            return -1;
        }
        rc = sqlite3_step(st);
        if (rc == SQLITE_DONE) {
            sqlite3_finalize(st);
            return 0;
        }
        if (rc != SQLITE_ROW) {
            fprintf(stderr, "[R2 Log] Could not read legacy link %s.%s: %s\n",
                    spec->table, spec->link_column, sqlite3_errmsg(log_db));
            sqlite3_finalize(st);
            return -1;
        }

        sqlite3_int64 row_id = sqlite3_column_int64(st, 0);
        char *legacy_summary = log_legacy_text(st, 1);
        char *legacy_details = log_legacy_text(st, 2);
        sqlite3_finalize(st);
        st = NULL;

        char source[256], summary[512];
        snprintf(source, sizeof(source), "LogMigration:%s:%lld",
                 spec->table, (long long)row_id);
        snprintf(summary, sizeof(summary), "Recovered legacy %s record #%lld",
                 spec->table, (long long)row_id);

        int64_t event_id = -1;
        rc = sqlite3_prepare_v2(log_db,
            "SELECT id FROM r2_log_events WHERE event_type=? AND source=? "
            "ORDER BY id DESC LIMIT 1;", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, "legacy_log_link_restored", -1, SQLITE_STATIC);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, source, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) event_id = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
        st = NULL;

        char *details = NULL;
        if (rc == SQLITE_DONE && legacy_summary && legacy_details &&
            asprintf(&details, "table=%s; legacy_id=%lld; legacy_summary=%s; legacy_details=%s",
                     spec->table, (long long)row_id, legacy_summary, legacy_details) >= 0)
            event_id = log_insert_event_locked(R2_LOG_THINKING, "legacy_log_link_restored",
                                               summary, details, source);
        free(details);
        free(legacy_summary);
        free(legacy_details);
        if (event_id <= 0) {
            fprintf(stderr, "[R2 Log] Could not create a Life Log link for %s row %lld.\n",
                    spec->table, (long long)row_id);
            return -1;
        }

        char update_sql[1024];
        n = snprintf(update_sql, sizeof(update_sql),
            "UPDATE %s SET %s=? WHERE id=? AND "
            "(%s IS NULL OR %s<=0 OR NOT EXISTS "
            "(SELECT 1 FROM r2_log_events e WHERE e.id=%s));",
            spec->table, spec->link_column, spec->link_column,
            spec->link_column, spec->link_column);
        if (n < 0 || (size_t)n >= sizeof(update_sql))
            return -1;
        rc = sqlite3_prepare_v2(log_db, update_sql, -1, &st, NULL);
        if (rc != SQLITE_OK) {
            if (st) sqlite3_finalize(st);
            return -1;
        }
        rc = sqlite3_bind_int64(st, 1, event_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, row_id);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        int changed = sqlite3_changes(log_db);
        sqlite3_finalize(st);
        if (rc != SQLITE_DONE || changed != 1) {
            fprintf(stderr, "[R2 Log] Could not repair Life Log relationship for %s row %lld.\n",
                    spec->table, (long long)row_id);
            return -1;
        }

        /* UPDATE's row count does not prove the final value after triggers. */
        n = snprintf(update_sql, sizeof(update_sql),
            "SELECT 1 FROM %s t JOIN r2_log_events e ON e.id=t.%s "
            "WHERE t.id=? AND t.%s=?;",
            spec->table, spec->link_column, spec->link_column);
        if (n < 0 || (size_t)n >= sizeof(update_sql))
            return -1;
        st = NULL;
        rc = sqlite3_prepare_v2(log_db, update_sql, -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, row_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, event_id);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        sqlite3_finalize(st);
        if (rc != SQLITE_ROW) {
            fprintf(stderr, "[R2 Log] Repaired Life Log relationship did not persist for %s row %lld.\n",
                    spec->table, (long long)row_id);
            return -1;
        }
    }
}

static int log_validate_required_event_links(void)
{
    static const char *const queries[] = {
        "SELECT COUNT(*) FROM r2_log_activity_sessions s LEFT JOIN r2_log_events e ON e.id=s.start_event_id WHERE e.id IS NULL;",
        "SELECT COUNT(*) FROM r2_log_milestones m LEFT JOIN r2_log_events e ON e.id=m.first_event_id WHERE e.id IS NULL;",
        "SELECT COUNT(*) FROM r2_log_conversations c LEFT JOIN r2_log_events e ON e.id=c.event_id WHERE e.id IS NULL;",
        "SELECT COUNT(*) FROM r2_log_inner_states s LEFT JOIN r2_log_events e ON e.id=s.event_id WHERE e.id IS NULL;",
        "SELECT COUNT(*) FROM r2_log_beliefs b LEFT JOIN r2_log_events e ON e.id=b.last_event_id WHERE e.id IS NULL;",
        "SELECT COUNT(*) FROM r2_log_continuity c LEFT JOIN r2_log_events e ON e.id=c.last_event_id WHERE e.id IS NULL;",
        "SELECT COUNT(*) FROM r2_log_structured_revisions r LEFT JOIN r2_log_events e ON e.id=r.event_id "
        "WHERE e.id IS NULL OR (r.item_type IS NULL AND e.event_type IS NOT 'belief_updated') "
        "OR (r.item_type IS NOT NULL AND e.event_type IS NOT 'continuity_updated');",
        "SELECT COUNT(*) FROM r2_log_hypotheticals h LEFT JOIN r2_log_events e ON e.id=h.event_id WHERE e.id IS NULL;",
        "SELECT COUNT(*) FROM r2_log_system_snapshots s LEFT JOIN r2_log_events e ON e.id=s.event_id WHERE e.id IS NULL;",
        "SELECT COUNT(*) FROM r2_log_links l LEFT JOIN r2_log_events f ON f.id=l.from_event_id LEFT JOIN r2_log_events t ON t.id=l.to_event_id WHERE f.id IS NULL OR t.id IS NULL;"
    };
    for (size_t i = 0; i < sizeof(queries) / sizeof(queries[0]); ++i) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(log_db, queries[i], -1, &st, NULL) != SQLITE_OK) {
            if (st) sqlite3_finalize(st);
            return -1;
        }
        int rc = sqlite3_step(st);
        sqlite3_int64 broken = rc == SQLITE_ROW ? sqlite3_column_int64(st, 0) : -1;
        sqlite3_finalize(st);
        if (broken != 0) {
            fprintf(stderr, "[R2 Log] Required event relationships remain broken (check %zu: %lld).\n",
                    i + 1, (long long)broken);
            return -1;
        }
    }
    return 0;
}

static int log_restore_missing_event_links(void)
{
    static const R2LegacyLogLinkBackfill backfills[] = {
        {"r2_log_activity_sessions", "start_event_id",
         "COALESCE(t.activity_name,'Legacy activity session')",
         "'activity_key='||COALESCE(t.activity_key,'')||'; started_utc='||COALESCE(t.started_utc,'')||'; status='||COALESCE(t.status,'')"},
        {"r2_log_milestones", "first_event_id",
         "COALESCE(t.description,t.milestone_key,'Legacy milestone')",
         "'milestone_key='||COALESCE(t.milestone_key,'')"},
        {"r2_log_conversations", "event_id",
         "COALESCE(t.user_text,'Legacy conversation')",
         "'assistant_text='||COALESCE(t.assistant_text,'')"},
        {"r2_log_inner_states", "event_id",
         "COALESCE(t.description,t.state_kind,'Legacy inner state')",
         "'state_kind='||COALESCE(t.state_kind,'')||'; evidence='||COALESCE(t.evidence,'')||'; confidence='||COALESCE(CAST(t.confidence AS TEXT),'')||'; origin='||COALESCE(t.origin,'')"},
        {"r2_log_beliefs", "last_event_id",
         "COALESCE(t.belief,t.belief_key,'Legacy belief')",
         "'belief_key='||COALESCE(t.belief_key,'')||'; evidence='||COALESCE(t.evidence,'')||'; status='||COALESCE(t.status,'')||'; origin='||COALESCE(t.origin,'')"},
        {"r2_log_continuity", "last_event_id",
         "COALESCE(t.title,t.item_key,'Legacy continuity item')",
         "'item_key='||COALESCE(t.item_key,'')||'; item_type='||COALESCE(t.item_type,'')||'; description='||COALESCE(t.description,'')||'; status='||COALESCE(t.status,'')||'; next_action='||COALESCE(t.next_action,'')"},
        {"r2_log_hypotheticals", "event_id",
         "COALESCE(t.scenario,'Legacy hypothetical')",
         "'assumptions='||COALESCE(t.assumptions,'')||'; predicted_outcome='||COALESCE(t.predicted_outcome,'')||'; conclusion='||COALESCE(t.conclusion,'')||'; origin='||COALESCE(t.origin,'')"},
        {"r2_log_system_snapshots", "event_id",
         "COALESCE(t.hostname,'')||' '||COALESCE(t.operating_system,'')",
         "'kernel='||COALESCE(t.kernel_release,'')||'; machine='||COALESCE(t.machine,'')||'; pid='||COALESCE(CAST(t.process_id AS TEXT),'')||'; elapsed_ms='||COALESCE(CAST(t.process_elapsed_ms AS TEXT),'')"}
    };
    for (size_t i = 0; i < sizeof(backfills) / sizeof(backfills[0]); ++i) {
        if (log_backfill_one_legacy_link(&backfills[i]) != 0)
            return -1;
    }
    return log_validate_required_event_links();
}

/* ------------------------------------------------------------
 * INITIALIZATION / SHUTDOWN
 * ------------------------------------------------------------ */

static int log_ensure_location_baseline(void)
{
    /* Startup at home is not a return-home event. Preserve an existing row. */
    if (exec_sql("INSERT OR IGNORE INTO r2_log_location_state "
                 "(id,current_location,is_home,was_away,updated_utc) "
                 "VALUES (1,'home',1,0,strftime('%Y-%m-%dT%H:%M:%SZ','now'));") != 0)
        return -1;

    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT 1 FROM r2_log_location_state WHERE id=1;", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_ROW ? 0 : -1;
}

int r2_log_init(void)
{
    int rc;

    pthread_mutex_lock(&log_lock);

    if (log_initialized) {
        pthread_mutex_unlock(&log_lock);
        return 0;
    }

    if (clock_gettime(CLOCK_MONOTONIC, &process_start_time) == 0)
        process_clock_ready = 1;

    rc = sqlite3_open_v2(
        R2_DIARY_DATABASE,
        &log_db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
        SQLITE_OPEN_FULLMUTEX,
        NULL
    );

    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Life Log] Cannot open %s: %s\n",
                R2_DIARY_DATABASE,
                log_db ? sqlite3_errmsg(log_db) : "unknown error");

        if (log_db)
            sqlite3_close(log_db);

        log_db = NULL;
        pthread_mutex_unlock(&log_lock);
        return -1;
    }

    int initialized = sqlite3_create_function_v2(log_db, "r2_evidence_text_valid", 1,
        SQLITE_UTF8 | SQLITE_DETERMINISTIC, NULL, log_evidence_text_valid, NULL, NULL, NULL) == SQLITE_OK &&
        sqlite3_create_function_v2(log_db, "r2_scope_mentioned", 2,
            SQLITE_UTF8 | SQLITE_DETERMINISTIC, NULL, log_scope_mentioned, NULL, NULL, NULL) == SQLITE_OK &&
        sqlite3_create_function_v2(log_db, "r2_text_candidate", 2,
            SQLITE_UTF8 | SQLITE_DETERMINISTIC, NULL, log_text_candidate, NULL, NULL, NULL) == SQLITE_OK &&
        sqlite3_busy_timeout(log_db, 5000) == SQLITE_OK &&
        exec_sql("PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; PRAGMA foreign_keys=ON;") == 0 &&
        exec_sql("BEGIN IMMEDIATE;") == 0;
    if (initialized) {
        int saved = ensure_tables() == 0 &&
                    log_ensure_location_baseline() == 0 &&
                    log_restore_missing_event_links() == 0;
        initialized = log_finish_write(saved) == 0;
    }
    if (!initialized) {
        fprintf(stderr, "[R2 Life Log] Could not initialize durable storage, legacy relationships or location state.\n");
        sqlite3_close(log_db);
        log_db = NULL;
        pthread_mutex_unlock(&log_lock);
        return -1;
    }

    log_initialized = 1;
    pthread_mutex_unlock(&log_lock);

    /* Legacy restoration committed with the schema. The Sensory Journal
       derives its index from the authoritative events at its own startup. */
    (void)r2_log_replay_conversation_archives();

    if (r2_log_session_start() != 0) {
        fprintf(stderr,
                "[R2 Life Log] Warning: database initialized, "
                "but session start could not be recorded.\n");
    }

    r2_log_event(
        R2_LOG_LIFECYCLE,
        "life_log_initialized",
        "R2 Life Log initialized.",
        "The chronological event log is available.",
        "Log.c"
    );

    r2_log_milestone(
        "life_log_first_initialized",
        "R2 Life Log was initialized for the first time.",
        "First initialization is recorded once and is not replaced "
        "by later starts."
    );

    fprintf(stderr, "[R2 Life Log] Initialized: %s\n",
            R2_DIARY_DATABASE);
    return 0;
}

void r2_log_shutdown(void)
{
    sqlite3 *to_close = NULL;

    pthread_mutex_lock(&log_lock);
    if (!log_initialized) {
        pthread_mutex_unlock(&log_lock);
        return;
    }
    if (log_session_end_locked("normal_shutdown") != 0)
        fprintf(stderr, "[R2 Life Log] Could not commit session end before shutdown.\n");

    if (log_db) {
        sqlite3_wal_checkpoint_v2(log_db, NULL,
                                  SQLITE_CHECKPOINT_PASSIVE,
                                  NULL, NULL);
        to_close = log_db;
        log_db = NULL;
    }

    log_initialized = 0;
    current_session_id = 0;

    pthread_mutex_unlock(&log_lock);

    if (to_close)
        sqlite3_close(to_close);

    fprintf(stderr, "[R2 Life Log] Shutdown.\n");
}

int r2_log_is_initialized(void)
{
    int result;

    pthread_mutex_lock(&log_lock);
    result = log_initialized && log_db != NULL;
    pthread_mutex_unlock(&log_lock);

    return result;
}

/* ------------------------------------------------------------
 * EVENT RECORDING
 * ------------------------------------------------------------ */

static int64_t log_insert_event_locked(R2LogCategory category,
                                       const char *event_type, const char *summary,
                                       const char *details, const char *source)
{
    sqlite3_stmt *statement = NULL;
    char utc[40];
    char local[48];
    int64_t inserted_id = -1;
    timestamp_pair(utc, sizeof(utc), local, sizeof(local));

    int rc = sqlite3_prepare_v2(
        log_db,
        "INSERT INTO r2_log_events "
        "(utc_time, local_time, monotonic_ms, session_id, category, "
        "event_type, summary, details, source) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);",
        -1, &statement, NULL
    );

    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(statement, 1, utc, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 2, local, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK)
            rc = sqlite3_bind_int64(statement, 3, (sqlite3_int64)r2_log_elapsed_ms());
        if (rc == SQLITE_OK) {
            if (current_session_id > 0)
                rc = sqlite3_bind_int64(statement, 4, current_session_id);
            else
                rc = sqlite3_bind_null(statement, 4);
        }
        if (rc == SQLITE_OK)
            rc = sqlite3_bind_text(statement, 5, category_name(category), -1, SQLITE_STATIC);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 6, event_type, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 7, summary, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = bind_optional_text(statement, 8, details);
        if (rc == SQLITE_OK) rc = bind_optional_text(statement, 9, source);
        if (rc == SQLITE_OK) rc = sqlite3_step(statement);

        if (rc == SQLITE_DONE && sqlite3_changes(log_db) == 1)
            inserted_id = sqlite3_last_insert_rowid(log_db);
        else if (rc == SQLITE_DONE)
            fprintf(stderr, "[R2 Life Log] Event insert did not create a row.\n");
        else
            fprintf(stderr, "[R2 Life Log] Insert/bind failed: %s (SQLite code %d)\n",
                    sqlite3_errmsg(log_db), rc);
    } else {
        fprintf(stderr, "[R2 Life Log] Prepare failed: %s\n",
                sqlite3_errmsg(log_db));
    }

    sqlite3_finalize(statement);
    return inserted_id;
}

int64_t r2_log_event(R2LogCategory category, const char *event_type,
                     const char *summary, const char *details, const char *source)
{
    if (!valid_text(event_type) || !valid_text(summary))
        return -1;
    if (strlen(event_type) > 128 || strlen(summary) > 8192) {
        errno = E2BIG;
        return -1;
    }

    pthread_mutex_lock(&log_lock);
    int64_t inserted_id = log_initialized && log_db
        ? log_insert_event_locked(category, event_type, summary, details, source) : -1;
    pthread_mutex_unlock(&log_lock);

    /* Index original Life Log events without duplicating their text. */
    if (inserted_id > 0) {
        const char *journal_category = NULL;
        switch (category) {
            case R2_LOG_SENSORY: journal_category = "sensory"; break;
            case R2_LOG_THINKING: journal_category = "thinking"; break;
            case R2_LOG_CONVERSATION: journal_category = "conversation"; break;
            default: break;
        }
        if (journal_category)
            r2_sj_index_event(inserted_id, journal_category, event_type, source);
    }
    return inserted_id;
}

/* Return 0 for no candidate, a positive ID for a single exact candidate,
 * and -1 for mismatched/ambiguous history or an SQLite failure. The caller
 * holds log_lock and owns the write transaction. */
static int64_t log_find_gameboy_locked(const char *source, int64_t console_event_id,
                                      const char *summary, const char *details,
                                      const char *legacy_summary, const char *legacy_details)
{
    sqlite3_stmt *st = NULL;
    char pattern[96], legacy_source[96];
    snprintf(pattern, sizeof(pattern), "%%; console_event_id=%lld;%%",
             (long long)console_event_id);
    snprintf(legacy_source, sizeof(legacy_source), "GameBoyAdvance.py:event:%lld",
             (long long)console_event_id);
    int legacy_identity = strcmp(source, legacy_source) == 0;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT id,CASE "
        "WHEN category='media' AND event_type='virtual_game_event' AND source COLLATE BINARY=?1 "
        "AND typeof(summary)='text' AND summary COLLATE BINARY=?2 "
        "AND typeof(details)='text' AND details COLLATE BINARY=?3 THEN 1 "
        "WHEN (?7 AND ((category='world' AND event_type='gameboy_game_event' AND source='GameBoyAdvance') "
        "OR (category='media' AND event_type='virtual_game_event' AND source COLLATE BINARY=?1))) "
        "AND typeof(summary)='text' AND summary COLLATE BINARY=?4 "
        "AND typeof(details)='text' AND details COLLATE BINARY=?5 THEN 1 ELSE 0 END "
        "FROM r2_log_events WHERE source COLLATE BINARY=?1 OR "
        "(?7 AND event_type='gameboy_game_event' AND source='GameBoyAdvance' AND details LIKE ?6)",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 1, source);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 2, summary);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 3, details);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 4, legacy_summary);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 5, legacy_details);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 6, pattern);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 7, legacy_identity);
    int64_t id = -1;
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_DONE) id = 0;
        else if (rc == SQLITE_ROW && sqlite3_column_int(st, 1) == 1) {
            id = sqlite3_column_int64(st, 0);
            if (id <= 0 || sqlite3_step(st) != SQLITE_DONE) id = -1;
        }
    }
    sqlite3_finalize(st);
    return id;
}

int64_t r2_log_save_gameboy_once(const char *source, int64_t console_event_id,
                                const char *summary, const char *details,
                                const char *legacy_summary, const char *legacy_details)
{
    if (console_event_id <= 0 || !valid_text(source) || !valid_text(summary) ||
        !valid_text(details) || strlen(summary) > 8192)
        return -1;
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    int64_t id = log_find_gameboy_locked(source, console_event_id, summary, details,
                                         legacy_summary, legacy_details);
    if (id == 0) {
        id = log_insert_event_locked(R2_LOG_MEDIA, "virtual_game_event", summary, details, source);
        /* Do not permit a newly inserted row to match merely the legacy form. */
        if (id > 0 && log_find_gameboy_locked(source, console_event_id, summary, details,
                                               NULL, NULL) != id)
            id = -1;
    }
    int saved = log_finish_write(id > 0);
    pthread_mutex_unlock(&log_lock);
    return saved == 0 ? id : -1;
}

/* A sampled source is evidence for one accepted conversation, not a
 * standalone event that can survive a failed provenance relationship. */
int64_t r2_log_conversation_source(int64_t turn_event_id, const char *event_type,
                                  const char *summary, const char *details,
                                  const char *source, const char *relationship)
{
    if (turn_event_id <= 0 || !valid_text(event_type) || !valid_text(summary) ||
        !valid_text(details) || !valid_text(source) || !valid_text(relationship) ||
        strlen(event_type) > 128 || strlen(summary) > 8192 || strlen(relationship) > 128)
        return -1;

    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }

    int64_t event_id = log_insert_event_locked(R2_LOG_CONVERSATION, event_type,
                                               summary, details, source);
    int saved = event_id > 0 &&
        log_link_locked(turn_event_id, event_id, relationship, source) == 0;
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);
    if (result != 0) return -1;
    r2_sj_index_event(event_id, "conversation", event_type, source);
    return event_id;
}

int r2_log_save_shared_sensory(sqlite3 *peer, const char *event_type, const char *summary,
                                const char *details, const char *source,
                                int (*save)(sqlite3 *, int64_t, void *), void *context)
{
    if (!peer || !save || !valid_text(event_type) || !valid_text(summary) ||
        strlen(event_type) > 128 || strlen(summary) > 8192)
        return -1;

    pthread_mutex_lock(&log_lock);
    const char *life_path = log_initialized && log_db ? sqlite3_db_filename(log_db, "main") : NULL;
    const char *peer_path = sqlite3_db_filename(peer, "main");
    if (!life_path || !*life_path || !peer_path || strcmp(life_path, peer_path) != 0) {
        pthread_mutex_unlock(&log_lock);
        return 1;
    }

    int rc = sqlite3_exec(log_db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Life Log] Could not start shared sensory write: %s\n", sqlite3_errmsg(log_db));
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    int64_t event_id = log_insert_event_locked(R2_LOG_SENSORY, event_type, summary, details, source);
    int saved = event_id > 0 && save(log_db, event_id, context) == SQLITE_DONE;
    if (saved)
        saved = sqlite3_exec(log_db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK;
    if (!saved) {
        const char *reason = sqlite3_errcode(log_db) == SQLITE_OK
            ? "a required row was rejected or cancelled" : sqlite3_errmsg(log_db);
        fprintf(stderr, "[R2 Life Log] Shared sensory write failed: %s\n", reason);
        if (!sqlite3_get_autocommit(log_db))
            (void)sqlite3_exec(log_db, "ROLLBACK", NULL, NULL, NULL);
    }
    pthread_mutex_unlock(&log_lock);
    if (!saved) return -1;

    /* Journal indexing runs after commit. Journal startup can rebuild it. */
    r2_sj_index_event(event_id, "sensory", event_type, source);
    return 0;
}

static int log_ack_learning_locked(int64_t event_id)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "DELETE FROM r2_log_pending_learning WHERE event_id=?;", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) return -1;
    rc = sqlite3_prepare_v2(log_db,
        "SELECT 1 FROM r2_log_pending_learning WHERE event_id=?;", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? 0 : -1;
}

int r2_log_ack_learning(int64_t event_id)
{
    if (event_id <= 0) return -1;
    pthread_mutex_lock(&log_lock);
    int result = -1;
    if (log_initialized && log_db && exec_sql("BEGIN IMMEDIATE;") == 0)
        result = log_finish_write(log_ack_learning_locked(event_id) == 0);
    pthread_mutex_unlock(&log_lock);
    return result;
}

/* Check the learning event and its original evidence link after the
 * memory callback and pending-row acknowledgement have finished. */
static int log_learning_receipt_locked(int64_t event_id, int64_t source_event_id,
                                       const char *memory, const char *category)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT 1 FROM r2_log_events e WHERE e.id=?1 "
        "AND typeof(e.category)='text' AND e.category COLLATE BINARY='memory' "
        "AND typeof(e.event_type)='text' AND e.event_type COLLATE BINARY='memory_saved' "
        "AND typeof(e.summary)='text' AND e.summary COLLATE BINARY="
        "'A persistent memory was saved from an evaluated exchange or observation.' "
        "AND typeof(e.details)='text' AND CAST(e.details AS BLOB)=CAST(?2 AS BLOB) "
        "AND typeof(e.source)='text' AND CAST(e.source AS BLOB)=CAST(?3 AS BLOB) "
        "AND (?4<=0 OR ((SELECT COUNT(*) FROM r2_log_links l "
        "WHERE l.from_event_id=e.id AND l.relationship COLLATE BINARY='memory_learned_from')=1 "
        "AND EXISTS(SELECT 1 FROM r2_log_links l JOIN r2_log_events parent ON parent.id=l.to_event_id "
        "WHERE l.from_event_id=e.id AND l.to_event_id=?4 "
        "AND typeof(l.relationship)='text' AND l.relationship COLLATE BINARY='memory_learned_from' "
        "AND typeof(l.notes)='text' AND l.notes COLLATE BINARY='evidence evaluation')));",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, memory, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, category, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 4, source_event_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_ROW) rc = sqlite3_step(st);
    else if (rc == SQLITE_DONE) rc = SQLITE_NOTFOUND;
    return sqlite3_finalize(st) == SQLITE_OK && rc == SQLITE_DONE ? 0 : -1;
}

int r2_log_save_learning(sqlite3 *peer, const char *memory, const char *category,
                         int64_t source_event_id,
                         int (*save)(sqlite3 *, const char *, const char *))
{
    if (!peer || !save || !valid_text(memory) || !valid_text(category))
        return -1;
    pthread_mutex_lock(&log_lock);
    const char *life_path = log_initialized && log_db
        ? sqlite3_db_filename(log_db, "main") : NULL;
    const char *peer_path = sqlite3_db_filename(peer, "main");
    if (!life_path || !*life_path || !peer_path || strcmp(life_path, peer_path) != 0 ||
        exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }

    /* An exact decision already committed for this source owns its original
       event and memory write. A second source is independent evidence. */
    if (source_event_id > 0) {
        sqlite3_stmt *st = NULL;
        int rc = sqlite3_prepare_v2(log_db,
            "SELECT DISTINCT e.id FROM r2_log_links l "
            "JOIN r2_log_events e ON e.id=l.from_event_id "
            "WHERE l.to_event_id=? AND l.relationship COLLATE BINARY='memory_learned_from' "
            "AND e.category='memory' AND e.event_type='memory_saved' "
            "AND e.details COLLATE BINARY=? AND e.source COLLATE BINARY=? LIMIT 2;",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, source_event_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text64(st, 2, memory, strlen(memory), SQLITE_TRANSIENT, SQLITE_UTF8);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text64(st, 3, category, strlen(category), SQLITE_TRANSIENT, SQLITE_UTF8);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        int have_candidate = rc == SQLITE_ROW;
        int64_t existing = 0;
        if (have_candidate) {
            if (sqlite3_column_type(st, 0) == SQLITE_INTEGER)
                existing = sqlite3_column_int64(st, 0);
            rc = sqlite3_step(st);
        }
        int complete = sqlite3_finalize(st) == SQLITE_OK && rc == SQLITE_DONE;
        if (have_candidate || !complete) {
            int saved = complete && existing > 0 &&
                log_learning_receipt_locked(existing, source_event_id, memory, category) == 0 &&
                log_ack_learning_locked(source_event_id) == 0 &&
                log_learning_receipt_locked(existing, source_event_id, memory, category) == 0;
            int result = log_finish_write(saved);
            pthread_mutex_unlock(&log_lock);
            return result;
        }
    }

    int64_t learning = log_insert_event_locked(R2_LOG_MEMORY, "memory_saved",
        "A persistent memory was saved from an evaluated exchange or observation.",
        memory, category);
    int saved = learning > 0 &&
        (source_event_id <= 0 || log_link_locked(learning, source_event_id,
            "memory_learned_from", "evidence evaluation") == 0) &&
        save(log_db, memory, category) == 0 &&
        (source_event_id <= 0 || log_ack_learning_locked(source_event_id) == 0) &&
        log_learning_receipt_locked(learning, source_event_id, memory, category) == 0;
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);
    return result;
}

int64_t r2_log_save_visual_once(const char *archive_key, const char *description, const char *source)
{
    const char *type = "visual_experience";
    const char *summary = "R2's vision model interpreted a real captured frame.";
    if (!valid_text(archive_key) || !valid_text(description) || !valid_text(source))
        return -1;

    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db ||
        sqlite3_exec(log_db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }

    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT e.id FROM r2_log_visual_keys k JOIN r2_log_events e ON e.id=k.event_id "
        "WHERE k.archive_key=? AND e.category='sensory' AND e.event_type='visual_experience' "
        "AND e.details COLLATE BINARY=? AND e.source COLLATE BINARY=?",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 1, archive_key);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 2, description);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 3, source);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int64_t id = rc == SQLITE_ROW ? sqlite3_column_int64(st, 0) : -1;
    sqlite3_finalize(st);

    if (rc == SQLITE_DONE) {
        id = log_insert_event_locked(R2_LOG_SENSORY, type, summary, description, source);
        if (id > 0) {
            st = NULL;
            rc = sqlite3_prepare_v2(log_db,
                "INSERT INTO r2_log_visual_keys(archive_key,event_id) VALUES(?,?)",
                -1, &st, NULL);
            if (rc == SQLITE_OK) rc = bind_optional_text(st, 1, archive_key);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, id);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
            if (rc == SQLITE_DONE && sqlite3_changes(log_db) != 1) rc = SQLITE_CONSTRAINT;
            sqlite3_finalize(st);
        }
    }

    if (id > 0 && (rc == SQLITE_DONE || rc == SQLITE_ROW)) {
        st = NULL;
        rc = sqlite3_prepare_v2(log_db,
            "SELECT 1 FROM r2_log_visual_keys k JOIN r2_log_events e ON e.id=k.event_id "
            "WHERE k.archive_key=? COLLATE BINARY AND e.id=? "
            "AND e.category='sensory' AND e.event_type='visual_experience' "
            "AND e.details=? COLLATE BINARY AND e.source=? COLLATE BINARY",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 1, archive_key);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, id);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 3, description);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 4, source);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) rc = sqlite3_step(st);
        else if (rc == SQLITE_DONE) rc = SQLITE_CONSTRAINT;
        if (rc == SQLITE_ROW) rc = SQLITE_CONSTRAINT;
        sqlite3_finalize(st);
    }
    if (id <= 0 || rc != SQLITE_DONE ||
        sqlite3_exec(log_db, "COMMIT", NULL, NULL, NULL) != SQLITE_OK) {
        if (!sqlite3_get_autocommit(log_db))
            (void)sqlite3_exec(log_db, "ROLLBACK", NULL, NULL, NULL);
        id = -1;
    }
    pthread_mutex_unlock(&log_lock);
    if (id > 0) r2_sj_index_event(id, "sensory", type, source);
    return id;
}

/* Preserve the producer's occurrence rather than assigning publication time
 * or the current (possibly restarted) Life Log session to old experience. */
void r2_log_capture_occurrence(R2LogOccurrence *occurrence)
{
    if (!occurrence) return;
    *occurrence = (R2LogOccurrence){0};
    pthread_mutex_lock(&log_lock);
    timestamp_pair(occurrence->utc, sizeof(occurrence->utc),
                   occurrence->local, sizeof(occurrence->local));
    if (log_initialized && log_db) {
        occurrence->monotonic_ms = (int64_t)r2_log_elapsed_ms();
        occurrence->session_id = current_session_id;
    }
    pthread_mutex_unlock(&log_lock);
}

/* 0 = absent key, >0 = exact original event, -1 = damaged or unavailable
 * receipt. The LEFT JOIN deliberately distinguishes a missing event from
 * a key that has never been published. Caller owns log_lock/transaction. */
static int64_t log_find_reality_locked(const char *key, const R2LogOccurrence *o,
    const char *type, const char *summary, const char *details, int remember, int *saved)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT k.event_id,e.memory_saved,CASE WHEN "
        "e.id=k.event_id AND k.remember=?2 AND e.category='world' "
        "AND e.source='Reality.c' COLLATE BINARY "
        "AND e.event_type=?3 COLLATE BINARY AND e.summary=?4 COLLATE BINARY "
        "AND e.details IS ?5 COLLATE BINARY AND e.utc_time=?6 COLLATE BINARY "
        "AND e.local_time=?7 COLLATE BINARY AND e.monotonic_ms=?8 "
        "AND e.session_id IS ?9 AND typeof(e.memory_saved)='integer' "
        "AND e.memory_saved IN (0,1) THEN 1 ELSE 0 END "
        "FROM r2_log_reality_keys k LEFT JOIN r2_log_events e ON e.id=k.event_id "
        "WHERE k.delivery_key=?1 COLLATE BINARY", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 1, key);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 2, remember);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 3, type);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 4, summary);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 5, details);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 6, o->utc);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 7, o->local);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 8, o->monotonic_ms);
    if (rc == SQLITE_OK) rc = o->session_id > 0
        ? sqlite3_bind_int64(st, 9, o->session_id) : sqlite3_bind_null(st, 9);
    int64_t id = -1;
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_DONE) id = 0;
        else if (rc == SQLITE_ROW && sqlite3_column_int(st, 2) == 1) {
            id = sqlite3_column_int64(st, 0);
            *saved = sqlite3_column_int(st, 1);
            if (id <= 0 || sqlite3_step(st) != SQLITE_DONE) id = -1;
        }
    }
    if (sqlite3_finalize(st) != SQLITE_OK) id = -1;
    return id;
}

int64_t r2_log_save_reality_once(const char *key, const R2LogOccurrence *o,
    const char *type, const char *summary, const char *details, int remember)
{
    if (!key || strlen(key) != 32 || strspn(key, "0123456789abcdef") != 32 ||
        !o || !memchr(o->utc, 0, sizeof(o->utc)) ||
        !memchr(o->local, 0, sizeof(o->local)) || !valid_text(o->utc) ||
        !valid_text(o->local) || o->monotonic_ms < 0 || o->session_id < 0 ||
        !valid_text(type) || !valid_text(summary) || strlen(type) > 128 ||
        strlen(summary) > 8192 || (remember != 0 && remember != 1))
        return -1;
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    int saved = 0;
    int64_t id = log_find_reality_locked(key, o, type, summary, details, remember, &saved);
    if (id == 0) {
        sqlite3_stmt *st = NULL;
        int rc = sqlite3_prepare_v2(log_db,
            "INSERT INTO r2_log_events(utc_time,local_time,monotonic_ms,session_id,category,"
            "event_type,summary,details,source) VALUES(?,?,?,?,'world',?,?,?,'Reality.c')",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 1, o->utc);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 2, o->local);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 3, o->monotonic_ms);
        if (rc == SQLITE_OK) rc = o->session_id > 0
            ? sqlite3_bind_int64(st, 4, o->session_id) : sqlite3_bind_null(st, 4);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 5, type);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 6, summary);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 7, details);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        id = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1
            ? sqlite3_last_insert_rowid(log_db) : -1;
        if (sqlite3_finalize(st) != SQLITE_OK) id = -1;
        st = NULL;
        if (id > 0) {
            rc = sqlite3_prepare_v2(log_db,
                "INSERT INTO r2_log_reality_keys(delivery_key,event_id,remember) VALUES(?,?,?)",
                -1, &st, NULL);
            if (rc == SQLITE_OK) rc = bind_optional_text(st, 1, key);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, id);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 3, remember);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
            if (rc != SQLITE_DONE || sqlite3_changes(log_db) != 1) id = -1;
            if (sqlite3_finalize(st) != SQLITE_OK) id = -1;
        }
        if (id > 0 && (log_find_reality_locked(key, o, type, summary, details,
                                               remember, &saved) != id || saved))
            id = -1;
    }
    int result = log_finish_write(id > 0);
    pthread_mutex_unlock(&log_lock);
    if (result != 0) return -1;
    if (!remember || saved) return id;

    /* The existing memory owner matches exact memory/category bytes before
     * insertion. Retrying after its commit but before the marker therefore
     * refreshes the same pointer, not a second memory or occurrence. */
    char *memory = NULL;
    if (asprintf(&memory, "Life Log event %" PRId64 ": [world/%s] %s",
                 id, type, summary) < 0)
        return -1;
    result = r2_save_memory(memory, "experience");
    free(memory);
    if (result != 0) return -1;

    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    int valid = log_find_reality_locked(key, o, type, summary, details,
                                        remember, &saved) == id;
    if (valid && !saved) {
        sqlite3_stmt *st = NULL;
        int rc = sqlite3_prepare_v2(log_db,
            "UPDATE r2_log_events SET memory_saved=1 WHERE id=? AND memory_saved=0",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, id);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        valid = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
        if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
        valid = valid && log_find_reality_locked(key, o, type, summary, details,
                                                 remember, &saved) == id && saved;
    }
    result = log_finish_write(valid);
    pthread_mutex_unlock(&log_lock);
    return result == 0 ? id : -1;
}

/* Check a stable source identifier before replaying an outbox event. */
int r2_log_event_exists(const char *event_type, const char *source)
{
    sqlite3_stmt *statement = NULL;
    int exists = 0;
    int rc;
    if (!valid_text(event_type) || !valid_text(source)) return 0;

    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db) {
        pthread_mutex_unlock(&log_lock);
        return 0;
    }
    rc = sqlite3_prepare_v2(log_db,
        "SELECT 1 FROM r2_log_events WHERE event_type=? AND source=? LIMIT 1",
        -1, &statement, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 1, event_type, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 2, source, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) exists = sqlite3_step(statement) == SQLITE_ROW;
    if (statement) sqlite3_finalize(statement);
    pthread_mutex_unlock(&log_lock);
    return exists;
}

int64_t r2_log_event_with_memory(
    R2LogCategory category,
    const char *event_type,
    const char *summary,
    const char *details,
    const char *source,
    int save_as_memory
)
{
    int64_t event_id = r2_log_event(
        category, event_type, summary, details, source
    );

    if (event_id < 0 || !save_as_memory)
        return event_id;

    /*
     * Save only a concise index/pointer in ordinary memory.
     * The full factual event remains in r2_log_events.
     * This call happens outside log_lock to avoid lock coupling.
     */
    char *memory = NULL;
    if (asprintf(&memory, "Life Log event %" PRId64 ": [%s/%s] %s",
                 event_id, category_name(category), event_type, summary) < 0)
        return event_id;
    int memory_result = r2_save_memory(memory, "experience");
    free(memory);

    if (memory_result == 0) {
        sqlite3_stmt *statement = NULL;
        int update_rc = SQLITE_ERROR;
        int updated_rows = 0;

        pthread_mutex_lock(&log_lock);
        if (log_initialized && log_db &&
            sqlite3_prepare_v2(
                log_db,
                "UPDATE r2_log_events SET memory_saved=1 WHERE id=?;",
                -1, &statement, NULL
            ) == SQLITE_OK) {
            if (sqlite3_bind_int64(statement, 1, event_id) == SQLITE_OK) {
                update_rc = sqlite3_step(statement);
                if (update_rc == SQLITE_DONE)
                    updated_rows = sqlite3_changes(log_db);
            } else {
                update_rc = sqlite3_errcode(log_db);
            }
        } else if (log_initialized && log_db) {
            update_rc = sqlite3_errcode(log_db);
        }
        sqlite3_finalize(statement);
        pthread_mutex_unlock(&log_lock);

        if (update_rc != SQLITE_DONE || updated_rows != 1) {
            fprintf(stderr,
                    "[R2 Life Log] Memory pointer was saved, but event %lld "
                    "could not be marked memory_saved (sqlite rc=%d, rows=%d).\n",
                    (long long)event_id, update_rc, updated_rows);
        }
    }

    return event_id;
}

/* The caller holds log_lock and owns the event transaction. A successful
 * SQLite step is not sufficient evidence that the queued fields survived. */
static int log_staged_fields_match_locked(const char *sql, int64_t event_id,
                                           const char *const *expected, size_t count)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db, sql, -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    int matches = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW;
    for (size_t i = 0; matches && i < count; ++i) {
        int column = (int)i;
        int type = sqlite3_column_type(st, column);
        if (!expected[i]) {
            matches = type == SQLITE_NULL;
        } else {
            const unsigned char *value = type == SQLITE_TEXT ? sqlite3_column_text(st, column) : NULL;
            size_t length = strlen(expected[i]);
            matches = value && (size_t)sqlite3_column_bytes(st, column) == length &&
                memcmp(value, expected[i], length) == 0;
        }
    }
    if (matches) matches = sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) matches = 0;
    return matches;
}

/* The searchable event is already committed. Publish and acknowledge the
 * archive in a second transaction so an archive failure cannot lose the turn. */
static int log_publish_conversation_archive_locked(int64_t event_id)
{
    if (exec_sql("BEGIN IMMEDIATE;") != 0) return -1;
    sqlite3_stmt *statement = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT p.user_text,p.assistant_text,e.details "
        "FROM r2_log_pending_conversations p JOIN r2_log_events e ON e.id=p.event_id "
        "WHERE p.event_id=? AND e.category='conversation' AND e.event_type='conversation_turn';",
        -1, &statement, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(statement);
    const char *fields[3];
    char *user = NULL, *assistant = NULL;
    if (rc == SQLITE_ROW &&
        sqlite3_column_type(statement, 0) == SQLITE_TEXT &&
        sqlite3_column_type(statement, 1) == SQLITE_TEXT &&
        sqlite3_column_type(statement, 2) == SQLITE_TEXT &&
        log_read_text_fields(statement, 0, 3, fields) == 0 &&
        valid_text(fields[0]) && valid_text(fields[1]) &&
        r2_log_details_include_conversation(fields[2], fields[0], fields[1])) {
        user = sqlite3_mprintf("%s", fields[0]);
        assistant = sqlite3_mprintf("%s", fields[1]);
        rc = sqlite3_step(statement);
    }
    int ready = rc == SQLITE_DONE && user && assistant;
    if (sqlite3_finalize(statement) != SQLITE_OK) ready = 0;
    statement = NULL;
    rc = ready ? sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) "
        "SELECT p.event_id,p.user_text,p.assistant_text FROM r2_log_pending_conversations p "
        "WHERE p.event_id=? AND NOT EXISTS "
        "(SELECT 1 FROM r2_log_conversations c WHERE c.event_id=p.event_id);",
        -1, &statement, NULL) : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(statement);
    if (sqlite3_finalize(statement) != SQLITE_OK) rc = SQLITE_ERROR;
    statement = NULL;
    if (rc == SQLITE_DONE) {
        rc = sqlite3_prepare_v2(log_db,
            "DELETE FROM r2_log_pending_conversations WHERE event_id=?;",
            -1, &statement, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 1, event_id);
        if (rc == SQLITE_OK) rc = sqlite3_step(statement);
    }
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    if (sqlite3_finalize(statement) != SQLITE_OK) saved = 0;
    const char *expected[] = {user, assistant};
    saved = saved && log_staged_fields_match_locked(
        "SELECT user_text,assistant_text FROM r2_log_conversations WHERE event_id=?1 "
        "AND NOT EXISTS (SELECT 1 FROM r2_log_pending_conversations WHERE event_id=?1);",
        event_id, expected, 2);
    sqlite3_free(user);
    sqlite3_free(assistant);
    return log_finish_write(saved);
}

typedef struct {
    int kind;
    int64_t target;
} LogTurnLink;

static int log_turn_link_matches_locked(int64_t event_id, const LogTurnLink *link)
{
    const char *sql = link->kind == 0
        ? "SELECT 1 FROM r2_log_links l "
          "JOIN r2_log_events s ON s.id=l.to_event_id "
          "JOIN r2_log_events e ON e.id=l.from_event_id "
          "WHERE l.from_event_id=?1 AND l.to_event_id=?2 "
          "AND l.relationship COLLATE BINARY='speech_was_transcribed_for_turn' "
          "AND s.category='sensory' AND s.event_type='speech_transcribed' "
          "AND e.category='conversation' AND e.event_type='conversation_turn';"
        : "SELECT 1 FROM r2_log_context_reviews r "
          "JOIN r2_log_events e ON e.id=r.conversation_event_id "
          "WHERE r.conversation_event_id=?1 AND typeof(r.conversation_event_id)='integer' "
          "AND r.id=?2 AND e.category='conversation' AND e.event_type='conversation_turn';";
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db, sql, -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, link->target);
    int matches = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
                  sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) matches = 0;
    return matches;
}

/* Publish evidence independently of the conversation text archive. Read
 * the original queue before writing, and confirm each association after
 * acknowledgement has run its own SQLite changes. */
static int log_publish_turn_links_locked(int64_t event_id)
{
    if (exec_sql("BEGIN IMMEDIATE;") != 0) return -1;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT kind,target_id FROM r2_log_pending_turn_links WHERE event_id=?;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    LogTurnLink *links = NULL;
    size_t count = 0, capacity = 0;
    if (rc == SQLITE_OK) {
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            if (sqlite3_column_type(st, 0) != SQLITE_INTEGER ||
                sqlite3_column_type(st, 1) != SQLITE_INTEGER)
                break;
            int64_t kind = sqlite3_column_int64(st, 0);
            int64_t target = sqlite3_column_int64(st, 1);
            if ((kind != 0 && kind != 1) || target <= 0) break;
            if (count == capacity) {
                if (capacity > SIZE_MAX / 2U) break;
                size_t next = capacity ? capacity * 2U : 8U;
                LogTurnLink *grown = reallocarray(links, next, sizeof(*links));
                if (!grown) break;
                links = grown;
                capacity = next;
            }
            links[count++] = (LogTurnLink){(int)kind, target};
        }
    }
    int saved = rc == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
    for (size_t i = 0; saved && i < count; ++i) {
        const LogTurnLink *link = &links[i];
        if (link->kind == 0) {
            saved = log_link_locked(event_id, link->target,
                "speech_was_transcribed_for_turn",
                "Exact locally recognized audio event; availability alone is not interpretation.") == 0;
        } else {
            saved = log_link_context_review_locked(link->target, event_id) == 0;
        }
    }
    if (saved) {
        st = NULL;
        rc = sqlite3_prepare_v2(log_db,
            "DELETE FROM r2_log_pending_turn_links WHERE event_id=?;", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        saved = rc == SQLITE_DONE && (uint64_t)sqlite3_changes64(log_db) == count;
        if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
    }
    if (saved) {
        st = NULL;
        rc = sqlite3_prepare_v2(log_db,
            "SELECT 1 FROM r2_log_pending_turn_links WHERE event_id=?;", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
        saved = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_DONE;
        if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
    }
    for (size_t i = 0; saved && i < count; ++i)
        saved = log_turn_link_matches_locked(event_id, &links[i]);
    free(links);
    return log_finish_write(saved);
}

static int log_stage_turn_links_locked(int64_t event_id, int kind,
                                       const int64_t *ids, size_t count, size_t *unique)
{
    if (!count) return 0;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_pending_turn_links(event_id,kind,target_id) VALUES(?1,?2,?3) "
        "ON CONFLICT(event_id,kind,target_id) DO NOTHING;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 2, kind);
    for (size_t i = 0; rc == SQLITE_OK && i < count; ++i) {
        rc = sqlite3_bind_int64(st, 3, ids[i]);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (rc == SQLITE_DONE && sqlite3_changes(log_db) == 1) {
            ++*unique;
        } else if (rc == SQLITE_DONE) {
            /* An ignored write is valid only for duplicate supplied input. */
            size_t earlier = 0;
            while (earlier < i && ids[earlier] != ids[i]) ++earlier;
            if (earlier == i) rc = SQLITE_CONSTRAINT;
        }
        if (rc == SQLITE_DONE) rc = sqlite3_reset(st);
    }
    if (sqlite3_finalize(st) != SQLITE_OK) rc = SQLITE_ERROR;
    return rc == SQLITE_OK ? 0 : -1;
}

static int log_staged_turn_links_match_locked(int64_t event_id,
    const int64_t *speech_ids, size_t speech_count,
    const int64_t *review_ids, size_t review_count, size_t expected)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT kind,target_id FROM r2_log_pending_turn_links WHERE event_id=?;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    size_t seen = 0;
    if (rc == SQLITE_OK) {
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            if (seen == expected || sqlite3_column_type(st, 0) != SQLITE_INTEGER ||
                sqlite3_column_type(st, 1) != SQLITE_INTEGER)
                break;
            int64_t kind = sqlite3_column_int64(st, 0);
            int64_t target = sqlite3_column_int64(st, 1);
            if (kind != 0 && kind != 1) break;
            const int64_t *ids = kind == 0 ? speech_ids : review_ids;
            size_t count = kind == 0 ? speech_count : review_count;
            size_t i = 0;
            while (i < count && ids[i] != target) ++i;
            if (i == count) break;
            ++seen;
        }
    }
    if (sqlite3_finalize(st) != SQLITE_OK) return 0;
    return rc == SQLITE_DONE && seen == expected;
}

/* An availability snapshot is owned by the accepted turn. Render its
 * original semantics from the typed staged identity, never from live input. */
typedef struct {
    int64_t ordinal, published_id;
    R2LogTurnSourceKind kind;
    char *source;
} LogTurnSourceDelivery;

static int log_valid_turn_source(const R2LogTurnSource *source)
{
    return source && source->kind >= R2_LOG_TURN_VISUAL_FILE &&
           source->kind <= R2_LOG_TURN_DESKTOP_ADDITIONAL && valid_text(source->source);
}

static int log_stage_turn_sources_locked(int64_t event_id,
    const R2LogTurnSource *sources, size_t count)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_pending_turn_sources(event_id,ordinal,kind,source) VALUES(?1,?2,?3,?4)",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    for (size_t i = 0; rc == SQLITE_OK && i < count; ++i) {
        rc = sqlite3_bind_int64(st, 2, (int64_t)i);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 3, sources[i].kind);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text64(st, 4, sources[i].source,
            strlen(sources[i].source), SQLITE_STATIC, SQLITE_UTF8);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (rc == SQLITE_DONE) rc = sqlite3_changes(log_db) == 1
            ? sqlite3_reset(st) : SQLITE_CONSTRAINT;
    }
    if (sqlite3_finalize(st) != SQLITE_OK) rc = SQLITE_ERROR;
    if (rc != SQLITE_OK) return 0;
    st = NULL;
    rc = sqlite3_prepare_v2(log_db,
        "SELECT ordinal,kind,source FROM r2_log_pending_turn_sources WHERE event_id=? ORDER BY ordinal",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    size_t i = 0;
    if (rc == SQLITE_OK) {
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            if (i == count || sqlite3_column_type(st, 0) != SQLITE_INTEGER ||
                sqlite3_column_int64(st, 0) != (int64_t)i ||
                sqlite3_column_type(st, 1) != SQLITE_INTEGER ||
                sqlite3_column_int(st, 1) != (int)sources[i].kind ||
                sqlite3_column_type(st, 2) != SQLITE_TEXT) break;
            const unsigned char *stored = sqlite3_column_text(st, 2);
            size_t bytes = strlen(sources[i].source);
            if (!stored || (size_t)sqlite3_column_bytes(st, 2) != bytes ||
                memcmp(stored, sources[i].source, bytes)) break;
            ++i;
        }
    }
    return sqlite3_finalize(st) == SQLITE_OK && rc == SQLITE_DONE && i == count;
}

static int log_render_turn_source(int64_t turn, const LogTurnSourceDelivery *d,
    const char **type, const char **summary, char **details, const char **relationship)
{
    if (d->kind >= R2_LOG_TURN_VISUAL_FILE && d->kind <= R2_LOG_TURN_VISUAL_WINDOW) {
        *type = "conversation_during_visual_media";
        *summary = "A visual media source was open at conversation turn finalization.";
        *relationship = "conversation_occurred_during_media";
        const char *origin = d->kind == R2_LOG_TURN_VISUAL_VLC ? "VLC window" :
            d->kind == R2_LOG_TURN_VISUAL_WINDOW ? "active video window" : "file";
        return asprintf(details, "conversation_event_id=%" PRId64 "\nvisual_source=%s\n"
            "visual_origin=%s\nsampled_at=turn_finalization\n"
            "A visual media source was open at turn finalization; "
            "attention and interpretation are not established.", turn, d->source, origin);
    }
    if (d->kind == R2_LOG_TURN_DISPLAY) {
        *type = "conversation_with_media_display_available";
        *summary = "A separate video display was available at conversation turn finalization.";
        *relationship = "media_display_was_available";
        return asprintf(details, "conversation_event_id=%" PRId64 "\nmedia_display=%s\n"
            "sampled_at=turn_finalization\n"
            "display_available=1; attended=not_established; interpreted=not_established",
            turn, d->source);
    }
    const char *origin, *route, *availability;
    *type = "conversation_during_audio_input";
    *relationship = "conversation_occurred_during_audio";
    if (d->kind >= R2_LOG_TURN_EARS_FILE && d->kind <= R2_LOG_TURN_EARS_UNKNOWN) {
        origin = d->kind == R2_LOG_TURN_EARS_FILE ? "file" :
            d->kind == R2_LOG_TURN_EARS_LIVE ? "live_recording" : "unknown";
        route = "primary_ears";
        *summary = "An Ears source was open at conversation turn finalization.";
        availability = "Ears source was open";
    } else if (d->kind == R2_LOG_TURN_DESKTOP_PRIMARY) {
        origin = "desktop_playback"; route = "primary_desktop";
        *summary = "A desktop audio source was open at conversation turn finalization.";
        availability = "Desktop source was open";
    } else if (d->kind == R2_LOG_TURN_DESKTOP_ADDITIONAL) {
        origin = "desktop_playback"; route = "additional_desktop";
        *summary = "An independent desktop capture worker was active at conversation turn finalization.";
        availability = "Desktop capture worker was active";
    } else return -1;
    return asprintf(details, "conversation_event_id=%" PRId64 "\naudio_origin=%s\naudio_route=%s\n"
        "sampled_at=turn_finalization\n%s; transcription and interpretation are not established.",
        turn, origin, route, availability);
}

/* Every child, exact link and ACK commit in one Life Log transaction. The
 * original turn's clock/session witnesses the sample, not the retry clock. */
static int log_publish_one_turn_source_locked(int64_t turn, LogTurnSourceDelivery *d)
{
    const char *type = NULL, *summary = NULL, *relationship = NULL;
    char *details = NULL;
    if (log_render_turn_source(turn, d, &type, &summary, &details, &relationship) < 0)
        return -1;
    if (exec_sql("BEGIN IMMEDIATE;") != 0) { free(details); return -1; }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_events(utc_time,local_time,monotonic_ms,session_id,"
        "category,event_type,summary,details,source) "
        "SELECT t.utc_time,t.local_time,t.monotonic_ms,t.session_id,'conversation',?1,?2,?3,?4 "
        "FROM r2_log_events t JOIN r2_log_pending_turn_sources p ON p.event_id=t.id "
        "WHERE t.id=?5 AND t.category='conversation' AND t.event_type='conversation_turn' "
        "AND p.ordinal=?6 AND p.kind=?7 AND p.source COLLATE BINARY=?4",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 1, type);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 2, summary);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 3, details);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 4, d->source);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 5, turn);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 6, d->ordinal);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 7, d->kind);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int64_t id = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1
        ? sqlite3_last_insert_rowid(log_db) : -1;
    if (sqlite3_finalize(st) != SQLITE_OK) id = -1;
    int saved = id > 0 && log_link_locked(turn, id, relationship, d->source) == 0;
    if (saved) {
        st = NULL;
        rc = sqlite3_prepare_v2(log_db,
            "DELETE FROM r2_log_pending_turn_sources WHERE event_id=?1 AND ordinal=?2 "
            "AND kind=?3 AND source COLLATE BINARY=?4", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, turn);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, d->ordinal);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 3, d->kind);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 4, d->source);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
        if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
    }
    if (saved) {
        st = NULL;
        rc = sqlite3_prepare_v2(log_db,
            "SELECT 1 FROM r2_log_events e JOIN r2_log_events t ON t.id=?1 "
            "JOIN r2_log_links l ON l.from_event_id=t.id AND l.to_event_id=e.id "
            "WHERE e.id=?2 AND t.category='conversation' AND t.event_type='conversation_turn' "
            "AND e.category='conversation' AND e.event_type COLLATE BINARY=?3 "
            "AND e.summary COLLATE BINARY=?4 AND e.details COLLATE BINARY=?5 "
            "AND e.source COLLATE BINARY=?6 AND e.utc_time IS t.utc_time COLLATE BINARY "
            "AND e.local_time IS t.local_time COLLATE BINARY AND e.monotonic_ms IS t.monotonic_ms "
            "AND e.session_id IS t.session_id AND l.relationship COLLATE BINARY=?7 "
            "AND l.notes COLLATE BINARY=?6 AND NOT EXISTS(SELECT 1 "
            "FROM r2_log_pending_turn_sources p WHERE p.event_id=?1 AND p.ordinal=?8)",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, turn);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, id);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 3, type);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 4, summary);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 5, details);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 6, d->source);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 7, relationship);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 8, d->ordinal);
        saved = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW && sqlite3_step(st) == SQLITE_DONE;
        if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
    }
    free(details);
    if (log_finish_write(saved) != 0) return -1;
    d->published_id = id;
    return 0;
}

/* Each exact source is independent. A failed display edge must not block
 * the other sampled sources in the same turn. */
static int log_publish_turn_sources_locked(int64_t turn,
    LogTurnSourceDelivery **deliveries, size_t *count)
{
    *deliveries = NULL;
    *count = 0;
    size_t capacity = 0;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT ordinal,kind,source FROM r2_log_pending_turn_sources WHERE event_id=? ORDER BY ordinal",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, turn);
    if (rc == SQLITE_OK) {
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            if (sqlite3_column_type(st, 0) != SQLITE_INTEGER ||
                sqlite3_column_type(st, 1) != SQLITE_INTEGER ||
                sqlite3_column_type(st, 2) != SQLITE_TEXT) break;
            int64_t ordinal = sqlite3_column_int64(st, 0);
            int64_t kind = sqlite3_column_int64(st, 1);
            const char *source = (const char *)sqlite3_column_text(st, 2);
            if (ordinal < 0 || kind < R2_LOG_TURN_VISUAL_FILE ||
                kind > R2_LOG_TURN_DESKTOP_ADDITIONAL || !valid_text(source) ||
                strlen(source) != (size_t)sqlite3_column_bytes(st, 2)) break;
            if (*count == capacity) {
                if (capacity > SIZE_MAX / 2) break;
                size_t next = capacity ? capacity * 2 : 8;
                LogTurnSourceDelivery *grown = reallocarray(*deliveries, next, sizeof(**deliveries));
                if (!grown) break;
                *deliveries = grown;
                capacity = next;
            }
            char *copy = strdup(source);
            if (!copy) break;
            (*deliveries)[(*count)++] = (LogTurnSourceDelivery){
                .ordinal = ordinal, .kind = (R2LogTurnSourceKind)kind, .source = copy};
        }
    }
    int result = rc == SQLITE_DONE ? 0 : -1;
    if (sqlite3_finalize(st) != SQLITE_OK) result = -1;
    if (result != 0) return result;
    for (size_t i = 0; i < *count; ++i)
        if (log_publish_one_turn_source_locked(turn, &(*deliveries)[i]) != 0) result = -1;
    return result;
}

/* The journal is a derived index; call it outside the Life Log lock,
 * including during bounded periodic replay. Startup rebuild covers the
 * stop after commit and before this optional indexing call. */
static void log_index_turn_sources(LogTurnSourceDelivery *deliveries, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        LogTurnSourceDelivery *d = &deliveries[i];
        if (d->published_id > 0) {
            const char *type = d->kind <= R2_LOG_TURN_VISUAL_WINDOW
                ? "conversation_during_visual_media"
                : d->kind == R2_LOG_TURN_DISPLAY ? "conversation_with_media_display_available"
                : "conversation_during_audio_input";
            r2_sj_index_event(d->published_id, "conversation", type, d->source);
        }
        free(d->source);
    }
    free(deliveries);
}

static int log_replay_finish(R2LogReplayCursor *cursor, int error)
{
    int result = error || cursor->failed ? -1 : 0;
    *cursor = (R2LogReplayCursor){0};
    return result;
}

int r2_log_replay_step(int lane, R2LogReplayCursor *cursor, unsigned limit,
                       int (*yield)(void))
{
    if (!cursor || !limit || limit > 100 ||
        (lane != R2_LOG_REPLAY_CONVERSATIONS && lane != R2_LOG_REPLAY_REFLECTIONS))
        return -1;
    int conversation = lane == R2_LOG_REPLAY_CONVERSATIONS;
    for (unsigned unit = 0; unit < limit; ++unit) {
        if (yield && yield()) return 1;
        int lock = yield ? pthread_mutex_trylock(&log_lock) : pthread_mutex_lock(&log_lock);
        if (lock != 0)
            return yield && lock == EBUSY ? 1 : log_replay_finish(cursor, 1);
        if (!log_initialized || !log_db) {
            pthread_mutex_unlock(&log_lock);
            return log_replay_finish(cursor, 1);
        }
        if (!cursor->active) {
            sqlite3_stmt *bound = NULL;
            int rc = sqlite3_prepare_v2(log_db, conversation ?
                "SELECT MAX(COALESCE((SELECT MAX(event_id) FROM r2_log_pending_conversations),0),"
                "COALESCE((SELECT MAX(event_id) FROM r2_log_pending_turn_links),0),"
                "COALESCE((SELECT MAX(event_id) FROM r2_log_pending_turn_sources),0));" :
                "SELECT COALESCE(MAX(diary_entry_id),0) FROM r2_diary_pending_reflections;",
                -1, &bound, NULL);
            if (rc == SQLITE_OK) rc = sqlite3_step(bound);
            int valid = rc == SQLITE_ROW && sqlite3_column_type(bound, 0) == SQLITE_INTEGER;
            int64_t through = valid ? sqlite3_column_int64(bound, 0) : -1;
            if (valid) valid = through >= 0 && sqlite3_step(bound) == SQLITE_DONE;
            if (sqlite3_finalize(bound) != SQLITE_OK) valid = 0;
            if (!valid) {
                pthread_mutex_unlock(&log_lock);
                return log_replay_finish(cursor, 1);
            }
            *cursor = (R2LogReplayCursor){.through = through, .active = 1};
        }
        if (cursor->after >= cursor->through) {
            pthread_mutex_unlock(&log_lock);
            return log_replay_finish(cursor, 0);
        }
        sqlite3_stmt *st = NULL;
        int rc = sqlite3_prepare_v2(log_db, conversation ?
            "WITH next_event(id) AS (SELECT MIN(id) FROM ("
            "SELECT MIN(event_id) AS id FROM r2_log_pending_conversations WHERE event_id>?1 AND event_id<=?2 "
            "UNION ALL SELECT MIN(event_id) FROM r2_log_pending_turn_links WHERE event_id>?1 AND event_id<=?2 "
            "UNION ALL SELECT MIN(event_id) FROM r2_log_pending_turn_sources WHERE event_id>?1 AND event_id<=?2)) "
            "SELECT id,EXISTS(SELECT 1 FROM r2_log_pending_conversations WHERE event_id=next_event.id),"
            "EXISTS(SELECT 1 FROM r2_log_pending_turn_links WHERE event_id=next_event.id),"
            "EXISTS(SELECT 1 FROM r2_log_pending_turn_sources WHERE event_id=next_event.id) "
            "FROM next_event WHERE id IS NOT NULL;" :
            "SELECT diary_entry_id FROM r2_diary_pending_reflections "
            "WHERE diary_entry_id>?1 AND diary_entry_id<=?2 ORDER BY diary_entry_id LIMIT 1;",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, cursor->after);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, cursor->through);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        int64_t id = 0;
        int archive = 0, links = 0, sources = 0;
        if (rc == SQLITE_ROW) {
            if (sqlite3_column_type(st, 0) != SQLITE_INTEGER)
                rc = SQLITE_CORRUPT;
            else {
                id = sqlite3_column_int64(st, 0);
                if (conversation) {
                    archive = sqlite3_column_int(st, 1);
                    links = sqlite3_column_int(st, 2);
                    sources = sqlite3_column_int(st, 3);
                }
                if (id <= cursor->after || id > cursor->through)
                    rc = SQLITE_CORRUPT;
            }
        }
        if (sqlite3_finalize(st) != SQLITE_OK) rc = SQLITE_ERROR;
        if (rc != SQLITE_ROW) {
            if (rc != SQLITE_DONE)
                fprintf(stderr, "[R2 Life Log] Could not read pending evidence lane %d: %s\n",
                        lane, sqlite3_errmsg(log_db));
            pthread_mutex_unlock(&log_lock);
            return log_replay_finish(cursor, rc != SQLITE_DONE);
        }
        if (yield && yield()) {
            pthread_mutex_unlock(&log_lock);
            return 1;
        }
        LogTurnSourceDelivery *published_sources = NULL;
        size_t published_count = 0;
        if (conversation) {
            if (archive && log_publish_conversation_archive_locked(id) != 0) {
                cursor->failed = 1;
                fprintf(stderr, "[R2 Life Log] Conversation archive remains pending for event #%" PRId64 ".\n", id);
            }
            if (links && log_publish_turn_links_locked(id) != 0) {
                cursor->failed = 1;
                fprintf(stderr, "[R2 Life Log] Conversation evidence remains pending for event #%" PRId64 ".\n", id);
            }
            if (sources && log_publish_turn_sources_locked(id, &published_sources, &published_count) != 0) {
                cursor->failed = 1;
                fprintf(stderr, "[R2 Life Log] Sampled sources remain pending for event #%" PRId64 ".\n", id);
            }
        }
        pthread_mutex_unlock(&log_lock);
        log_index_turn_sources(published_sources, published_count);
        if (!conversation && r2_log_complete_reflection(id) < 0)
            cursor->failed = 1;
        /* Failed writes retain their outbox rows. Advance this sweep so
           one blocked older identity cannot starve later pending evidence. */
        cursor->after = id;
        if (cursor->after == cursor->through)
            return log_replay_finish(cursor, 0);
    }
    return 1;
}

static int log_replay_full(int lane)
{
    R2LogReplayCursor cursor = {0};
    int rc;
    do {
        rc = r2_log_replay_step(lane, &cursor, 100, NULL);
    } while (rc > 0);
    return rc;
}

int r2_log_replay_conversation_archives(void)
{
    return log_replay_full(R2_LOG_REPLAY_CONVERSATIONS);
}

/*
 * Store the exact visible conversation turn in both the searchable
 * chronological event stream and the dedicated conversation table.
 * The dedicated table is for durable full-text continuity; the event
 * details make the same turn discoverable through r2_log_search().
 */
static const char log_conversation_tool_prefix[] =
    R2_LOG_CONVERSATION_TOOL_PREFIX;

/* Queue the exact source text inside the authoritative event transaction. */
static int log_stage_self_report_locked(int64_t event_id, const char *text)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_pending_self_reports(event_id,assistant_text) VALUES(?,?);",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    /* The caller retains the text through finalization and verification. */
    if (rc == SQLITE_OK) rc = sqlite3_bind_text64(st, 2, text, strlen(text), SQLITE_STATIC, SQLITE_UTF8);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
    const char *expected[] = {text, NULL};
    return saved && log_staged_fields_match_locked(
        "SELECT assistant_text,extraction FROM r2_log_pending_self_reports WHERE event_id=?",
        event_id, expected, 2);
}

/* Reflection rows use an empty user field in the existing queue schema.
 * The authoritative source event determines whether this is private. */
static int log_stage_learning_locked(int64_t event_id, const char *user,
                                     const char *reply, const char *tool_result)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_pending_learning(event_id,user_text,assistant_text,tool_result) VALUES(?,?,?,?);",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text64(st, 2, user, strlen(user), SQLITE_STATIC, SQLITE_UTF8);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text64(st, 3, reply, strlen(reply), SQLITE_STATIC, SQLITE_UTF8);
    if (rc == SQLITE_OK && tool_result)
        rc = sqlite3_bind_text64(st, 4, tool_result, strlen(tool_result), SQLITE_STATIC, SQLITE_UTF8);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
    const char *expected[] = {user, reply, tool_result};
    return saved && log_staged_fields_match_locked(
        "SELECT user_text,assistant_text,tool_result FROM r2_log_pending_learning WHERE event_id=?",
        event_id, expected, 3);
}

static int64_t log_conversation_turn_with_evidence(const char *user_text, const char *assistant_text,
                                                    const int64_t *speech_ids, size_t speech_count,
                                                    const int64_t *review_ids, size_t review_count,
                                                    const char *tool_result, R2LogTurnDisposition learning,
                                                    const R2LogTurnSource *sources, size_t source_count)
{
    if (!valid_text(user_text) || !valid_text(assistant_text) ||
        (speech_count && !speech_ids) || (review_count && !review_ids) ||
        (source_count && !sources) || source_count > INT64_MAX ||
        learning < R2_LOG_TURN_ARCHIVE_ONLY || learning > R2_LOG_TURN_LEARN_FROM_REPLY)
        return -1;
    for (size_t i = 0; i < source_count; ++i)
        if (!log_valid_turn_source(&sources[i])) return -1;

    size_t user_len = strlen(user_text);
    size_t assistant_len = strlen(assistant_text);
    const char user_prefix[] = R2_LOG_CONVERSATION_USER_PREFIX;
    const char *reply_prefix =
        (learning == R2_LOG_TURN_ARCHIVE_NOTICE || learning == R2_LOG_TURN_LEARN_FROM_EVIDENCE)
        ? R2_LOG_CONVERSATION_NOTICE_PREFIX : "\nR2 REPLIED:\n";
    size_t reply_prefix_len = strlen(reply_prefix);
    size_t tool_len = tool_result ? strlen(tool_result) : 0;
    size_t overhead = (sizeof(user_prefix) - 1) + reply_prefix_len +
                      (tool_len ? sizeof(log_conversation_tool_prefix) - 1 : 0);
    if (user_len > SIZE_MAX - overhead ||
        assistant_len > SIZE_MAX - overhead - user_len ||
        tool_len > SIZE_MAX - overhead - user_len - assistant_len) {
        errno = EOVERFLOW;
        return -1;
    }
    size_t details_size = user_len + assistant_len + tool_len + overhead;
    if (details_size == SIZE_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    /* details_size counts text bytes, not the terminating NUL copied below.
       Both the ordinary turn and the tool-result form need that final byte. */
    char *details = malloc(details_size + 1);
    if (!details) return -1;
    memcpy(details, user_prefix, sizeof(user_prefix) - 1);
    memcpy(details + sizeof(user_prefix) - 1, user_text, user_len);
    memcpy(details + sizeof(user_prefix) - 1 + user_len,
           reply_prefix, reply_prefix_len);
    memcpy(details + sizeof(user_prefix) - 1 + user_len + reply_prefix_len,
           assistant_text, assistant_len + 1);
    if (tool_len) {
        char *tool_at = details + sizeof(user_prefix) - 1 + user_len +
                        reply_prefix_len + assistant_len;
        memcpy(tool_at, log_conversation_tool_prefix, sizeof(log_conversation_tool_prefix) - 1);
        memcpy(tool_at + sizeof(log_conversation_tool_prefix) - 1, tool_result, tool_len + 1);
    }

    char summary[1024];
    size_t preview = user_len;
    if (preview > 800) preview = 800;
    while (preview && ((unsigned char)user_text[preview] & 0xc0) == 0x80) --preview;
    snprintf(summary, sizeof(summary),
             "Conversation turn: %.*s",
             (int)preview, user_text);
    sqlite3_stmt *statement = NULL;
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        free(details);
        return -1;
    }
    int64_t event_id = log_insert_event_locked(R2_LOG_CONVERSATION, "conversation_turn",
                                               summary, details, "r2_talk");
    int rc = event_id <= 0 ? SQLITE_ERROR : sqlite3_prepare_v2(
        log_db,
        "INSERT INTO r2_log_pending_conversations "
        "(event_id,user_text,assistant_text) VALUES(?,?,?);",
        -1, &statement, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text64(statement, 2, user_text, (sqlite3_uint64)user_len, SQLITE_STATIC, SQLITE_UTF8);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text64(statement, 3, assistant_text, (sqlite3_uint64)assistant_len, SQLITE_STATIC, SQLITE_UTF8);
    if (rc == SQLITE_OK) rc = sqlite3_step(statement);
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    if (sqlite3_finalize(statement) != SQLITE_OK) saved = 0;
    if (saved && (learning == R2_LOG_TURN_LEARN_FROM_EVIDENCE ||
                  learning == R2_LOG_TURN_LEARN_FROM_REPLY)) {
        const char *learning_reply = learning == R2_LOG_TURN_LEARN_FROM_REPLY ? assistant_text : "";
        saved = log_stage_learning_locked(event_id, user_text, learning_reply, tool_result);
        if (saved && learning == R2_LOG_TURN_LEARN_FROM_REPLY)
            saved = log_stage_self_report_locked(event_id, assistant_text);
    }
    size_t staged_links = 0;
    saved = saved && log_stage_turn_links_locked(event_id, 0, speech_ids, speech_count, &staged_links) == 0 &&
                    log_stage_turn_links_locked(event_id, 1, review_ids, review_count, &staged_links) == 0 &&
                    log_staged_turn_links_match_locked(event_id, speech_ids, speech_count,
                                                       review_ids, review_count, staged_links);
    const char *event_expected[] = {category_name(R2_LOG_CONVERSATION),
                                    "conversation_turn", summary, details, "r2_talk"};
    if (saved) saved = log_staged_fields_match_locked(
        "SELECT category,event_type,summary,details,source FROM r2_log_events WHERE id=?",
        event_id, event_expected, sizeof(event_expected) / sizeof(event_expected[0]));
    free(details);

    const char *archive_expected[] = {user_text, assistant_text};
    if (saved) saved = log_staged_fields_match_locked(
        "SELECT user_text,assistant_text FROM r2_log_pending_conversations WHERE event_id=?",
        event_id, archive_expected, 2);
    if (saved && (learning == R2_LOG_TURN_LEARN_FROM_EVIDENCE || learning == R2_LOG_TURN_LEARN_FROM_REPLY)) {
        const char *learning_expected[] = {user_text,
            learning == R2_LOG_TURN_LEARN_FROM_REPLY ? assistant_text : "", tool_result};
        saved = log_staged_fields_match_locked(
            "SELECT user_text,assistant_text,tool_result FROM r2_log_pending_learning WHERE event_id=?",
            event_id, learning_expected, 3);
        if (saved && learning == R2_LOG_TURN_LEARN_FROM_REPLY) {
            const char *report_expected[] = {assistant_text, NULL};
            saved = log_staged_fields_match_locked(
                "SELECT assistant_text,extraction FROM r2_log_pending_self_reports WHERE event_id=?",
                event_id, report_expected, 2);
        }
    }
    if (saved) saved = log_stage_turn_sources_locked(event_id, sources, source_count);
    int result = log_finish_write(saved);
    LogTurnSourceDelivery *published_sources = NULL;
    size_t published_count = 0;
    if (result == 0 && log_publish_conversation_archive_locked(event_id) != 0)
        fprintf(stderr, "[R2 Life Log] Conversation archive remains pending for event #%" PRId64 ".\n", event_id);
    if (result == 0 && (speech_count || review_count) &&
        log_publish_turn_links_locked(event_id) != 0)
        fprintf(stderr, "[R2 Life Log] Conversation evidence remains pending for event #%" PRId64 ".\n", event_id);
    if (result == 0 && source_count &&
        log_publish_turn_sources_locked(event_id, &published_sources, &published_count) != 0)
        fprintf(stderr, "[R2 Life Log] Sampled sources remain pending for event #%" PRId64 ".\n", event_id);
    pthread_mutex_unlock(&log_lock);
    if (result != 0) return -1;
    r2_sj_index_event(event_id, "conversation", "conversation_turn", "r2_talk");
    log_index_turn_sources(published_sources, published_count);
    return event_id;
}

int64_t r2_log_conversation_turn_sampled(const char *user_text, const char *assistant_text,
    const int64_t *speech_ids, size_t speech_count, const int64_t *review_ids,
    size_t review_count, const char *tool_result, const R2LogTurnSource *sources,
    size_t source_count, R2LogTurnDisposition disposition)
{
    return log_conversation_turn_with_evidence(user_text, assistant_text, speech_ids, speech_count,
        review_ids, review_count, tool_result, disposition, sources, source_count);
}

int64_t r2_log_conversation_turn_with_evidence(const char *user_text, const char *assistant_text,
                                               const int64_t *speech_ids, size_t speech_count,
                                               const int64_t *review_ids, size_t review_count,
                                               const char *tool_result)
{
    return log_conversation_turn_with_evidence(user_text, assistant_text, speech_ids, speech_count,
                                               review_ids, review_count, tool_result, R2_LOG_TURN_ARCHIVE_ONLY, NULL, 0);
}

int64_t r2_log_conversation_turn_for_learning(const char *user_text, const char *assistant_text,
                                              const int64_t *speech_ids, size_t speech_count,
                                              const int64_t *review_ids, size_t review_count,
                                              const char *tool_result)
{
    return log_conversation_turn_with_evidence(user_text, assistant_text, speech_ids, speech_count,
                                               review_ids, review_count, tool_result, R2_LOG_TURN_LEARN_FROM_REPLY, NULL, 0);
}

int64_t r2_log_conversation_turn_with_notice(const char *user_text, const char *notice,
                                             const int64_t *speech_ids, size_t speech_count,
                                             const int64_t *review_ids, size_t review_count,
                                             const char *tool_result)
{
    return log_conversation_turn_with_evidence(user_text, notice, speech_ids, speech_count,
                                               review_ids, review_count, tool_result, R2_LOG_TURN_ARCHIVE_NOTICE, NULL, 0);
}

int64_t r2_log_conversation_turn_with_fallback(const char *user_text, const char *assistant_text,
                                               const int64_t *speech_ids, size_t speech_count,
                                               const int64_t *review_ids, size_t review_count,
                                               const char *tool_result)
{
    return log_conversation_turn_with_evidence(user_text, assistant_text, speech_ids, speech_count,
                                               review_ids, review_count, tool_result, R2_LOG_TURN_LEARN_FROM_EVIDENCE, NULL, 0);
}

int64_t r2_log_conversation_turn_with_links(const char *user_text, const char *assistant_text,
                                            const int64_t *speech_ids, size_t speech_count,
                                            const int64_t *review_ids, size_t review_count)
{
    return r2_log_conversation_turn_with_evidence(user_text, assistant_text, speech_ids,
                                                  speech_count, review_ids, review_count, NULL);
}

int64_t r2_log_conversation_turn(const char *user_text, const char *assistant_text)
{
    return r2_log_conversation_turn_with_links(user_text, assistant_text, NULL, 0, NULL, 0);
}

int64_t r2_log_conversation_before(int64_t before, char **user, char **assistant)
{
    *user = NULL;
    *assistant = NULL;
    pthread_mutex_lock(&log_lock);
    sqlite3_stmt *st = NULL;
    /* A committed pending row remains authoritative while archive publication
       is blocked. Read it and its event in the same SQLite snapshot. */
    int rc = log_initialized && log_db ? sqlite3_prepare_v2(log_db,
        "SELECT e.id,e.details,"
        "CASE WHEN p.event_id IS NULL THEN c.user_text ELSE p.user_text END,"
        "CASE WHEN p.event_id IS NULL THEN c.assistant_text ELSE p.assistant_text END "
        "FROM r2_log_events e LEFT JOIN r2_log_pending_conversations p ON p.event_id=e.id "
        "LEFT JOIN r2_log_conversations c ON c.event_id=e.id "
        "WHERE e.category='conversation' AND e.event_type='conversation_turn' AND e.id<=?1 "
        "ORDER BY e.id DESC LIMIT 1;", -1, &st, NULL) : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, before > 0 ? before - 1 : INT64_MAX);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int64_t id = rc == SQLITE_DONE ? 0 : -1;
    const char *fields[3];
    if (rc == SQLITE_ROW && sqlite3_column_type(st, 1) == SQLITE_TEXT &&
        sqlite3_column_type(st, 2) == SQLITE_TEXT && sqlite3_column_type(st, 3) == SQLITE_TEXT &&
        log_read_text_fields(st, 1, 3, fields) == 0 && valid_text(fields[1]) &&
        valid_text(fields[2]) && r2_log_details_include_conversation(fields[0], fields[1], fields[2])) {
        const char *boundary = fields[0] + sizeof(R2_LOG_CONVERSATION_USER_PREFIX) - 1 + strlen(fields[1]);
        int notice = strncmp(boundary, R2_LOG_CONVERSATION_NOTICE_PREFIX,
                             sizeof(R2_LOG_CONVERSATION_NOTICE_PREFIX) - 1) == 0;
        *user = strdup(fields[1]);
        if (!notice) *assistant = strdup(fields[2]);
        if (*user && (notice || *assistant)) id = sqlite3_column_int64(st, 0);
    }
    if (sqlite3_finalize(st) != SQLITE_OK) id = -1;
    pthread_mutex_unlock(&log_lock);
    if (id <= 0) {
        free(*user);
        free(*assistant);
        *user = NULL;
        *assistant = NULL;
    }
    return id;
}

int64_t r2_log_latest_conversation(char **user, char **assistant)
{
    return r2_log_conversation_before(0, user, assistant);
}

/* ------------------------------------------------------------
 * SESSION / FIRSTS
 * ------------------------------------------------------------ */

int r2_log_session_start(void)
{
    sqlite3_stmt *statement = NULL;
    char utc[40];
    char local[48];
    int rc;
    int64_t id = -1;

    timestamp_pair(utc, sizeof(utc), local, sizeof(local));

    pthread_mutex_lock(&log_lock);

    if (!log_initialized || !log_db || current_session_id > 0 ||
        exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }

    rc = sqlite3_prepare_v2(
        log_db,
        "INSERT INTO r2_log_sessions "
        "(started_utc, started_local, start_monotonic_ms, process_id) "
        "VALUES (?, ?, ?, ?);",
        -1, &statement, NULL
    );

    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 1, utc, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 2, local, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int64(statement, 3, (sqlite3_int64)r2_log_elapsed_ms());
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(statement, 4, (int)getpid());
    if (rc == SQLITE_OK) rc = sqlite3_step(statement);
    if (rc == SQLITE_DONE && sqlite3_changes(log_db) == 1)
        id = sqlite3_last_insert_rowid(log_db);

    sqlite3_finalize(statement);

    int saved = id > 0;
    if (saved) {
        current_session_id = id;
        saved = log_insert_event_locked(R2_LOG_LIFECYCLE, "session_started",
                     "R2 process session started.",
                     "A new session record was created.", "Log.c") > 0;
    }
    int result = log_finish_write(saved);
    if (result != 0) current_session_id = 0;
    pthread_mutex_unlock(&log_lock);
    return result;
}

/* The caller owns log_lock until both the row and final event are committed. */
static int log_session_end_locked(const char *reason)
{
    sqlite3_stmt *statement = NULL;
    char utc[40];
    char local[48];
    int rc;
    int64_t session_id;

    timestamp_pair(utc, sizeof(utc), local, sizeof(local));

    if (!log_initialized || !log_db || current_session_id <= 0)
        return 0;
    if (exec_sql("BEGIN IMMEDIATE;") != 0)
        return -1;

    session_id = current_session_id;

    rc = sqlite3_prepare_v2(
        log_db,
        "UPDATE r2_log_sessions SET ended_utc=?, ended_local=?, "
        "end_monotonic_ms=?, end_reason=? WHERE id=? AND ended_utc IS NULL;",
        -1, &statement, NULL
    );

    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 1, utc, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 2, local, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int64(statement, 3, (sqlite3_int64)r2_log_elapsed_ms());
    if (rc == SQLITE_OK) rc = bind_optional_text(statement, 4, reason);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 5, session_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(statement);
    if (rc == SQLITE_DONE && sqlite3_changes(log_db) != 1) rc = SQLITE_NOTFOUND;

    sqlite3_finalize(statement);
    int saved = rc == SQLITE_DONE;
    if (saved)
        saved = log_insert_event_locked(R2_LOG_LIFECYCLE, "session_ended",
                 "R2 process session ended.",
                 reason ? reason : "No shutdown reason supplied.",
                 "Log.c") > 0;
    int result = log_finish_write(saved);
    if (result == 0) current_session_id = 0;
    return result;
}

int r2_log_session_end(const char *reason)
{
    pthread_mutex_lock(&log_lock);
    int result = log_session_end_locked(reason);
    pthread_mutex_unlock(&log_lock);
    return result;
}

int64_t r2_log_milestone(
    const char *milestone_key,
    const char *description,
    const char *details
)
{
    sqlite3_stmt *statement = NULL;
    char utc[40];

    if (!valid_text(milestone_key) || !valid_text(description) || strlen(description) > 8192)
        return -1;

    /*
     * Check before creating the event: repeat boots must not create
     * duplicate "first" milestones.
     */
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    int lookup_rc = sqlite3_prepare_v2(log_db,
        "SELECT 1 FROM r2_log_milestones WHERE milestone_key=?;",
        -1, &statement, NULL);
    if (lookup_rc == SQLITE_OK)
        lookup_rc = sqlite3_bind_text(statement, 1, milestone_key, -1, SQLITE_TRANSIENT);
    if (lookup_rc == SQLITE_OK) lookup_rc = sqlite3_step(statement);
    sqlite3_finalize(statement);
    statement = NULL;
    if (lookup_rc != SQLITE_DONE) {
        (void)log_finish_write(0);
        pthread_mutex_unlock(&log_lock);
        return lookup_rc == SQLITE_ROW ? 0 : -1;
    }

    int64_t event_id = log_insert_event_locked(R2_LOG_MILESTONE, "milestone",
                                               description, details, milestone_key);
    timestamp_pair(utc, sizeof(utc), NULL, 0);
    int rc = event_id <= 0 ? SQLITE_ERROR : sqlite3_prepare_v2(
        log_db,
        "INSERT INTO r2_log_milestones "
        "(milestone_key, description, first_event_id, recorded_utc) "
        "VALUES (?, ?, ?, ?);",
        -1, &statement, NULL
    );

    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 1, milestone_key, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 2, description, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 3, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 4, utc, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_step(statement);
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    sqlite3_finalize(statement);
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);

    return result == 0 ? event_id : -1;
}

/* ------------------------------------------------------------
 * SPECIALIZED EVENT HELPERS
 * ------------------------------------------------------------ */

int64_t r2_log_sensory(const char *sense, const char *observation,
                      const char *details, const char *source)
{
    if (!valid_text(sense) || !valid_text(observation))
        return -1;

    return r2_log_event(R2_LOG_SENSORY, sense, observation,
                        details, source ? source : "sensory");
}

int64_t r2_log_thinking(const char *thought_kind, const char *summary,
                        const char *details)
{
    if (!valid_text(thought_kind) || !valid_text(summary))
        return -1;

    return r2_log_event(R2_LOG_THINKING, thought_kind, summary,
                        details, "internal_thinking");
}

/* Called under log_lock inside an owned write transaction. Match the
 * authoritative receipt, not a successful-looking UPDATE/INSERT. */
static int log_hands_receipt_matches(int64_t event, const char *archive_path)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT 1 FROM r2_log_pending_hands p JOIN r2_log_events e ON e.id=p.event_id "
        "WHERE p.event_id=? AND p.archive_path IS ? COLLATE BINARY "
        "AND e.event_type='hands_task_queued';", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 2, archive_path);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_ROW;
}

int64_t r2_log_accept_hands(const char *task_id, const char *command)
{
    if (!valid_text(task_id) || !valid_text(command)) return -1;
    pthread_mutex_lock(&log_lock);
    int64_t event = -1;
    if (log_initialized && log_db && exec_sql("BEGIN IMMEDIATE;") == 0) {
        char *summary = NULL;
        if (asprintf(&summary, "Hands task %s was accepted into the background queue.", task_id) >= 0)
            event = log_insert_event_locked(R2_LOG_FILESYSTEM, "hands_task_queued",
                                            summary, command, task_id);
        free(summary);
        sqlite3_stmt *st = NULL;
        int rc = event > 0 ? sqlite3_prepare_v2(log_db,
            "INSERT INTO r2_log_pending_hands(event_id) VALUES(?);", -1, &st, NULL) : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
        sqlite3_finalize(st);
        if (log_finish_write(saved && log_hands_receipt_matches(event, NULL)) != 0) event = -1;
    }
    pthread_mutex_unlock(&log_lock);
    return event;
}

int r2_log_arm_hands(int64_t event, const char *archive_path)
{
    if (event <= 0 || !valid_text(archive_path)) return -1;
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "UPDATE r2_log_pending_hands SET archive_path=? WHERE event_id=? AND archive_path IS NULL;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, archive_path, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, event);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    sqlite3_finalize(st);
    int result = log_finish_write(saved && log_hands_receipt_matches(event, archive_path));
    pthread_mutex_unlock(&log_lock);
    return result;
}

/* The outcome and removal of its pending receipt commit together. */
static int log_finish_hands(int64_t event, int recovered, int launched, int return_code,
                            const char *handoff)
{
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT p.archive_path,e.source FROM r2_log_pending_hands p "
        "JOIN r2_log_events e ON e.id=p.event_id WHERE p.event_id=? "
        "AND e.event_type='hands_task_queued';", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int64_t outcome = -1;
    if (rc == SQLITE_ROW) {
        const char *archive = (const char *)sqlite3_column_text(st, 0);
        const char *task_id = (const char *)sqlite3_column_text(st, 1);
        const char *state = "The background command did not launch.";
        if (recovered)
            state = archive ? "The prior runtime ended near or after launch. Command outcome is unknown."
                            : "The prior runtime ended before the background command could launch.";
        else if (launched)
            state = return_code >= 0 ? "The background command returned a confirmed exit status."
                                     : "The background command launched, but a complete outcome could not be confirmed.";
        char *details = NULL;
        int n = 0;
        if (archive && (recovered || (launched && return_code < 0)))
            n = asprintf(&details, "Possible output archive: %s", archive);
        else if (launched && !recovered)
            n = asprintf(&details, "Exit code: %d\nOutput archive: %s", return_code,
                         archive ? archive : "(unavailable)");
        if (n >= 0)
            outcome = log_insert_event_locked(R2_LOG_FILESYSTEM, "hands_task_outcome", state, details, task_id);
        free(details);
    }
    sqlite3_finalize(st);
    int saved = outcome > 0 && log_link_locked(outcome, event, "hands_outcome_for", NULL) == 0;
    if (saved && handoff) {
        st = NULL;
        rc = sqlite3_prepare_v2(log_db,
            "INSERT INTO r2_log_hands_results(outcome_id,result) VALUES(?,?);", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, outcome);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text64(st, 2, handoff, strlen(handoff), SQLITE_TRANSIENT, SQLITE_UTF8);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
        sqlite3_finalize(st);
    }
    if (saved) {
        st = NULL;
        rc = sqlite3_prepare_v2(log_db, "DELETE FROM r2_log_pending_hands WHERE event_id=?;",
                                -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
        sqlite3_finalize(st);
    }
    if (saved) {
        /* The final state must contain the exact outbox payload (if any),
           the outcome link and no pending receipt. Check after DELETE too. */
        st = NULL;
        rc = sqlite3_prepare_v2(log_db,
            "SELECT 1 WHERE NOT EXISTS(SELECT 1 FROM r2_log_pending_hands WHERE event_id=?1) "
            "AND EXISTS(SELECT 1 FROM r2_log_links WHERE from_event_id=?2 AND to_event_id=?1 "
            "AND relationship='hands_outcome_for') "
            "AND EXISTS(SELECT 1 FROM r2_log_events WHERE id=?2 AND event_type='hands_task_outcome') "
            "AND ((?3 IS NULL AND NOT EXISTS(SELECT 1 FROM r2_log_hands_results WHERE outcome_id=?2)) "
            "OR EXISTS(SELECT 1 FROM r2_log_hands_results WHERE outcome_id=?2 "
            "AND result=?3 COLLATE BINARY AND delivered_to IS NULL));", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, outcome);
        if (rc == SQLITE_OK) rc = handoff
            ? sqlite3_bind_text64(st, 3, handoff, strlen(handoff), SQLITE_TRANSIENT, SQLITE_UTF8)
            : sqlite3_bind_null(st, 3);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        saved = rc == SQLITE_ROW;
        sqlite3_finalize(st);
    }
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);
    return result;
}

int r2_log_finish_hands(int64_t event, int launched, int return_code, const char *handoff)
{
    return log_finish_hands(event, 0, launched, return_code, handoff);
}

int r2_log_recover_hands(void)
{
    int64_t after = 0;
    int failed = 0;
    for (;;) {
        pthread_mutex_lock(&log_lock);
        sqlite3_stmt *st = NULL;
        int rc = log_initialized && log_db ? sqlite3_prepare_v2(log_db,
            "SELECT event_id FROM r2_log_pending_hands WHERE event_id>? ORDER BY event_id LIMIT 1;",
            -1, &st, NULL) : SQLITE_ERROR;
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, after);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) after = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
        pthread_mutex_unlock(&log_lock);
        if (rc != SQLITE_ROW) return rc == SQLITE_DONE && !failed ? 0 : -1;
        if (log_finish_hands(after, 1, 0, -1, NULL) != 0) failed = 1;
    }
}

char *r2_log_next_hands_result(int64_t *outcome)
{
    if (!outcome) return NULL;
    *outcome = 0;
    pthread_mutex_lock(&log_lock);
    sqlite3_stmt *st = NULL;
    int rc = log_initialized && log_db ? sqlite3_prepare_v2(log_db,
        "SELECT outcome_id,result FROM r2_log_hands_results "
        "WHERE delivered_to IS NULL ORDER BY outcome_id LIMIT 1;", -1, &st, NULL) : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    char *result = NULL;
    if (rc == SQLITE_ROW) {
        const char *value = (const char *)sqlite3_column_text(st, 1);
        if (value && strlen(value) == (size_t)sqlite3_column_bytes(st, 1))
            result = strdup(value);
        if (result) *outcome = sqlite3_column_int64(st, 0);
    }
    sqlite3_finalize(st);
    pthread_mutex_unlock(&log_lock);
    return result;
}

int r2_log_deliver_hands_result(int64_t outcome, int64_t turn)
{
    if (outcome <= 0 || turn <= 0) return -1;
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "UPDATE r2_log_hands_results SET delivered_to=?1 WHERE outcome_id=?2 AND delivered_to IS NULL "
        "AND EXISTS(SELECT 1 FROM r2_log_events WHERE id=?1 AND event_type='conversation_turn') "
        "AND EXISTS(SELECT 1 FROM r2_log_events WHERE id=?2 AND event_type='hands_task_outcome');",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, turn);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, outcome);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    sqlite3_finalize(st);
    saved = saved && log_link_locked(turn, outcome, "hands_result_in_context", NULL) == 0;
    if (saved) {
        st = NULL;
        rc = sqlite3_prepare_v2(log_db,
            "SELECT 1 FROM r2_log_hands_results WHERE outcome_id=? AND delivered_to=?;",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, outcome);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, turn);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        saved = rc == SQLITE_ROW;
        sqlite3_finalize(st);
    }
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);
    return result;
}

int64_t r2_log_file_event(const char *action, const char *path,
                          const char *result, const char *details)
{
    if (!valid_text(action) || !valid_text(path) || !valid_text(result))
        return -1;

    char *summary = NULL;
    if (asprintf(&summary, "%s: %s (%s)", action, path, result) < 0) return -1;
    int64_t id = r2_log_event(R2_LOG_FILESYSTEM, action, summary, details, "filesystem");
    free(summary);
    return id;
}

int64_t r2_log_media_event(const char *action, const char *media_type,
                           const char *path_or_identifier,
                           const char *details)
{
    if (!valid_text(action) || !valid_text(media_type) ||
        !valid_text(path_or_identifier))
        return -1;

    char *summary = NULL;
    if (asprintf(&summary, "%s %s: %s", action, media_type, path_or_identifier) < 0)
        return -1;
    int64_t event_id = r2_log_event(R2_LOG_MEDIA, action, summary, details, "media");
    free(summary);
    return event_id;
}

int64_t r2_log_world_event(const char *object_or_device,
                           const char *event, const char *result,
                           const char *details)
{
    if (!valid_text(object_or_device) || !valid_text(event) ||
        !valid_text(result))
        return -1;

    char *summary = NULL;
    if (asprintf(&summary, "%s: %s — %s", object_or_device, event, result) < 0)
        return -1;
    int64_t id = r2_log_event(R2_LOG_WORLD, event, summary, details, "world");
    free(summary);
    return id;
}


/* ------------------------------------------------------------
 * GENERIC ACTIVITY SESSION TRACKER
 * ------------------------------------------------------------ */
/* The event and duration-bearing row are one receipt. Verify both before
 * committing, including the original start identity on end. */
static int log_activity_receipt_matches_locked(
    int64_t activity_id, const char *key, const char *name,
    const char *started_utc, const char *started_local,
    sqlite3_int64 started_epoch, sqlite3_int64 started_monotonic,
    int64_t start_event_id, int64_t end_event_id,
    const char *ended_utc, const char *ended_local, sqlite3_int64 ended_epoch,
    sqlite3_int64 duration_ms, const char *state, const char *reason,
    const char *summary, const char *details)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT 1 FROM r2_log_activity_sessions a "
        "JOIN r2_log_events e ON e.id=?1 "
        "WHERE a.id=?2 AND a.activity_key COLLATE BINARY=?3 "
        "AND a.activity_name COLLATE BINARY=?4 "
        "AND a.started_utc COLLATE BINARY=?5 AND a.started_local COLLATE BINARY=?6 "
        "AND a.started_epoch=?7 AND a.start_monotonic_ms=?8 AND a.start_event_id=?9 "
        "AND a.end_event_id IS ?10 AND a.ended_utc COLLATE BINARY IS ?11 "
        "AND a.ended_local COLLATE BINARY IS ?12 AND a.ended_epoch IS ?13 "
        "AND a.duration_ms IS ?14 AND a.last_verified_state COLLATE BINARY IS ?15 "
        "AND a.stop_reason COLLATE BINARY IS ?16 AND a.status=?17 "
        "AND e.category='media' AND e.event_type=?18 AND e.summary COLLATE BINARY=?19 "
        "AND e.details COLLATE BINARY=?20 AND e.source COLLATE BINARY=?3 "
        "AND EXISTS (SELECT 1 FROM r2_log_events WHERE id=a.start_event_id)",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, end_event_id > 0 ? end_event_id : start_event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, activity_id);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 3, key);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 4, name);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 5, started_utc);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 6, started_local);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 7, started_epoch);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 8, started_monotonic);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 9, start_event_id);
    if (rc == SQLITE_OK) rc = end_event_id > 0 ? sqlite3_bind_int64(st, 10, end_event_id) : sqlite3_bind_null(st, 10);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 11, ended_utc);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 12, ended_local);
    if (rc == SQLITE_OK) rc = end_event_id > 0 ? sqlite3_bind_int64(st, 13, ended_epoch) : sqlite3_bind_null(st, 13);
    if (rc == SQLITE_OK) rc = duration_ms >= 0 ? sqlite3_bind_int64(st, 14, duration_ms) : sqlite3_bind_null(st, 14);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 15, state);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 16, reason);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 17, end_event_id > 0 ? "ended" : "active");
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 18, end_event_id > 0 ? "activity_ended" : "activity_started");
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 19, summary);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 20, details);
    int matches = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
        sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return matches;
}

static int64_t log_activity_start_with_choice(const char *activity_key,
                                             const char *activity_name,
                                             const char *details, int record_choice);

int64_t r2_log_activity_start(const char *activity_key,
                              const char *activity_name,
                              const char *details)
{
    return log_activity_start_with_choice(activity_key, activity_name, details, 1);
}

static int64_t log_activity_start_with_choice(const char *activity_key,
                                             const char *activity_name,
                                             const char *details, int record_choice)
{
    sqlite3_stmt *statement = NULL;
    char utc[40], local[48], event_details[4096], summary[1024];
    int rc;
    if (!valid_text(activity_key) || !valid_text(activity_name) ||
        strlen(activity_key) > 256 || strlen(activity_name) > 512 ||
        (details && strlen(details) > 3000)) return -1;

    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    rc = sqlite3_prepare_v2(log_db,
        "SELECT 1 FROM r2_log_activity_sessions "
        "WHERE activity_key=? AND status='active' LIMIT 1",
        -1, &statement, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 1, activity_key, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) {
        int step_rc = sqlite3_step(statement);
        if (step_rc == SQLITE_ROW)
            rc = SQLITE_CONSTRAINT;
        else if (step_rc == SQLITE_DONE)
            rc = SQLITE_OK;
        else
            rc = step_rc;
    }
    if (statement) sqlite3_finalize(statement);
    statement = NULL;
    if (rc != SQLITE_OK) {
        (void)log_finish_write(0);
        pthread_mutex_unlock(&log_lock);
        return -1;
    }

    snprintf(event_details, sizeof(event_details), "activity_key=%s%s%s",
             activity_key, details && *details ? "; " : "",
             details && *details ? details : "");
    snprintf(summary, sizeof(summary), "R2 started activity '%s'.", activity_name);
    int64_t event_id = log_insert_event_locked(R2_LOG_MEDIA, "activity_started",
        summary, event_details, activity_key);

    timestamp_pair(utc, sizeof(utc), local, sizeof(local));
    sqlite3_int64 started_epoch = (sqlite3_int64)time(NULL);
    sqlite3_int64 started_monotonic = (sqlite3_int64)r2_log_elapsed_ms();
    rc = event_id <= 0 ? SQLITE_ERROR : sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_activity_sessions "
        "(activity_key,activity_name,started_utc,started_local,started_epoch,"
        "start_monotonic_ms,start_event_id,status) VALUES (?,?,?,?,?,?,?,'active')",
        -1, &statement, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 1, activity_key, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 2, activity_name, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 3, utc, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 4, local, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 5, started_epoch);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 6, started_monotonic);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 7, (sqlite3_int64)event_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(statement);
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    sqlite3_finalize(statement);
    int64_t activity_id = saved ? sqlite3_last_insert_rowid(log_db) : -1;
    saved = saved && activity_id > 0 && log_activity_receipt_matches_locked(
        activity_id, activity_key, activity_name, utc, local, started_epoch,
        started_monotonic, event_id, 0, NULL, NULL, 0, -1, NULL, NULL,
        summary, event_details);
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);
    if (result != 0) return -1;

    /* Every explicitly started activity is a voluntary choice signal for the
       shared preference evaluator. Start/end events are not double-counted. */
    if (record_choice)
        (void)r2_addiction_record_choice(activity_name, "activity", 50,
                                         "activity_start", event_details);
    return event_id;
}

int64_t r2_log_activity_end(const char *activity_key,
                            const char *last_verified_state,
                            const char *stop_reason,
                            const char *details)
{
    sqlite3_stmt *statement = NULL;
    char *activity_name = NULL, *start_local = NULL, *start_utc = NULL;
    char utc[40], local[48];
    char *event_details = NULL, *summary = NULL;
    const char *state_text = valid_text(last_verified_state) ? last_verified_state : "unknown";
    const char *reason_text = valid_text(stop_reason) ? stop_reason : "unknown";
    sqlite3_int64 activity_id = 0;
    sqlite3_int64 started_epoch = 0, started_monotonic = 0, start_session = 0;
    sqlite3_int64 start_event_id = 0;
    sqlite3_int64 ended_epoch = (sqlite3_int64)time(NULL);
    sqlite3_int64 duration_ms = -1;
    int rc;
    if (!valid_text(activity_key) || strlen(activity_key) > 256 ||
        (last_verified_state && strlen(last_verified_state) > 1024) ||
        (stop_reason && strlen(stop_reason) > 1024) ||
        (details && strlen(details) > 2000)) return -1;
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    rc = sqlite3_prepare_v2(log_db,
        "SELECT a.activity_name,a.started_local,a.started_utc,a.started_epoch,"
        "a.start_monotonic_ms,e.session_id,a.id,a.start_event_id "
        "FROM r2_log_activity_sessions a LEFT JOIN r2_log_events e ON e.id=a.start_event_id "
        "WHERE a.activity_key=? AND a.status='active' ORDER BY a.id DESC LIMIT 1", -1, &statement, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 1, activity_key, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_step(statement);
    if (rc == SQLITE_ROW) {
        const char *fields[3];
        if (log_read_text_fields(statement, 0, 3, fields) == 0 &&
            fields[0] && fields[1] && fields[2]) {
            activity_name = strdup(fields[0]);
            start_local = strdup(fields[1]);
            start_utc = strdup(fields[2]);
        }
        started_epoch = sqlite3_column_int64(statement, 3);
        started_monotonic = sqlite3_column_int64(statement, 4);
        start_session = sqlite3_column_int64(statement, 5);
        activity_id = sqlite3_column_int64(statement, 6);
        start_event_id = sqlite3_column_int64(statement, 7);
    }
    sqlite3_finalize(statement);
    statement = NULL;

    uint64_t elapsed = r2_log_elapsed_ms();
    if (start_session > 0 && start_session == current_session_id &&
        started_monotonic >= 0 && elapsed >= (uint64_t)started_monotonic) {
        duration_ms = (sqlite3_int64)(elapsed - (uint64_t)started_monotonic);
    } else if (started_epoch > 0 && ended_epoch >= started_epoch &&
               ended_epoch - started_epoch <= INT64_MAX / 1000) {
        duration_ms = (ended_epoch - started_epoch) * 1000;
    }

    int64_t event_id = -1;
    if (activity_id > 0 && start_event_id > 0 && activity_name && start_local && start_utc &&
        asprintf(&summary, "R2 ended activity '%s'; last verified state: %s; stop reason: %s.",
                 activity_name, state_text, reason_text) >= 0 &&
        asprintf(&event_details,
                 "activity_key=%s; activity=%s; started=%s; duration_seconds=%.3f; "
                 "duration_ms=%lld; last_verified_state=%s; stop_reason=%s%s%s",
                 activity_key, activity_name, start_local,
                 duration_ms >= 0 ? duration_ms / 1000.0 : -1.0,
                 (long long)duration_ms, state_text, reason_text,
                 details && *details ? "; " : "", details && *details ? details : "") >= 0) {
        event_id = log_insert_event_locked(R2_LOG_MEDIA, "activity_ended",
                                           summary, event_details, activity_key);
    }
    timestamp_pair(utc, sizeof(utc), local, sizeof(local));
    rc = event_id <= 0 ? SQLITE_ERROR : sqlite3_prepare_v2(log_db,
        "UPDATE r2_log_activity_sessions SET ended_utc=?,ended_local=?,ended_epoch=?,"
        "duration_ms=?,last_verified_state=?,stop_reason=?,end_event_id=?,status='ended' "
        /* Finish exactly the session whose start data was read. Older
           duplicate legacy sessions must not share this duration or event. */
        "WHERE id=? AND status='active'",
        -1, &statement, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 1, utc, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 2, local, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 3, ended_epoch);
    if (rc == SQLITE_OK) rc = duration_ms >= 0
        ? sqlite3_bind_int64(statement, 4, duration_ms)
        : sqlite3_bind_null(statement, 4);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 5, state_text, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 6, reason_text, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 7, (sqlite3_int64)event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 8, activity_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(statement);
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    sqlite3_finalize(statement);
    saved = saved && log_activity_receipt_matches_locked(
        activity_id, activity_key, activity_name, start_utc, start_local,
        started_epoch, started_monotonic, start_event_id, event_id,
        utc, local, ended_epoch, duration_ms, state_text, reason_text,
        summary, event_details);
    int result = log_finish_write(saved);
    free(summary);
    free(event_details);
    free(activity_name);
    free(start_local);
    free(start_utc);
    pthread_mutex_unlock(&log_lock);
    return result == 0 ? event_id : -1;
}


/* Reconcile the selected console using its actual session identity, not the
 * caller or the command verb. The caller serializes status observations. */
static pthread_mutex_t log_gameboy_activity_lock = PTHREAD_MUTEX_INITIALIZER;

/* 0: no record, positive: exact active receipt, -1: failed/ambiguous/ended.
 * A console session identity must never be reopened as a second activity. */
static int64_t log_gameboy_active_event(const char *key)
{
    sqlite3_stmt *st = NULL;
    int64_t id = -1;
    pthread_mutex_lock(&log_lock);
    int rc = log_initialized && log_db ? sqlite3_prepare_v2(log_db,
        "SELECT a.start_event_id,a.status,e.category,e.event_type,e.source "
        "FROM r2_log_activity_sessions a LEFT JOIN r2_log_events e ON e.id=a.start_event_id "
        "WHERE a.activity_key COLLATE BINARY=?1", -1, &st, NULL) : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 1, key);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_DONE) id = 0;
        else if (rc == SQLITE_ROW) {
            const char *fields[4];
            if (log_read_text_fields(st, 1, 4, fields) == 0 &&
                fields[0] && !strcmp(fields[0], "active") &&
                fields[1] && !strcmp(fields[1], "media") &&
                fields[2] && !strcmp(fields[2], "activity_started") &&
                fields[3] && !strcmp(fields[3], key)) {
                id = sqlite3_column_int64(st, 0);
                if (id <= 0 || sqlite3_step(st) != SQLITE_DONE) id = -1;
            }
        }
    }
    sqlite3_finalize(st);
    pthread_mutex_unlock(&log_lock);
    return id;
}

/* Copy one stale key before calling the public end transaction. Generic
 * pre-upgrade keys have no console session identity, so do not guess which
 * running session they describe. Retire them only when no game is running. */
static int log_gameboy_stale_key(const char *physical, const char *virtual,
                                 char **out)
{
    sqlite3_stmt *st = NULL;
    *out = NULL;
    pthread_mutex_lock(&log_lock);
    int rc = log_initialized && log_db ? sqlite3_prepare_v2(log_db,
        "SELECT activity_key FROM r2_log_activity_sessions WHERE status='active' "
        "AND (activity_key IN ('gameboy:physical','gameboy:virtual') "
        "OR activity_key GLOB 'gameboy:gba-*') "
        "AND (?1 IS NULL OR activity_key NOT IN (?1,?2,'gameboy:physical','gameboy:virtual')) "
        "ORDER BY id LIMIT 1", -1, &st, NULL) : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 1, physical);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 2, virtual);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int result = rc == SQLITE_DONE ? 0 : -1;
    if (rc == SQLITE_ROW) {
        const char *key = NULL;
        if (log_read_text_fields(st, 0, 1, &key) == 0 &&
            valid_text(key) && strlen(key) <= 256) {
            *out = strdup(key);
            if (*out) result = 1;
        }
    }
    sqlite3_finalize(st);
    pthread_mutex_unlock(&log_lock);
    return result;
}

int r2_log_gameboy_reconcile_activity(const char *session_id, const char *title,
                                       const char *started_at, int record_choice)
{
    char physical[256], virtual[256];
    char *name = NULL, *virtual_name = NULL, *details = NULL, *virtual_details = NULL;
    const char *physical_key = NULL, *virtual_key = NULL;
    int result = -1;
    if (session_id) {
        if (strncmp(session_id, "gba-", 4) || !session_id[4] || strlen(session_id) > 160 ||
            strspn(session_id, "abcdefghijklmnopqrstuvwxyz0123456789-") != strlen(session_id) ||
            !valid_text(started_at))
            return -1;
        const char *game = valid_text(title) ? title : "unknown game";
        int p = snprintf(physical, sizeof(physical), "gameboy:%s", session_id);
        int v = snprintf(virtual, sizeof(virtual), "gameboy:%s:virtual", session_id);
        if (p < 0 || (size_t)p >= sizeof(physical) || v < 0 || (size_t)v >= sizeof(virtual))
            return -1;
        physical_key = physical;
        virtual_key = virtual;
        if (asprintf(&name, "Playing %s on Game Boy Advance", game) < 0 ||
            asprintf(&virtual_name, "Playing %s inside the game", game) < 0 ||
            asprintf(&details, "context=physical; device=GameBoyAdvance; session_id=%s; "
                     "game_title=%s; verified_emulator_started_at=%s; "
                     "the game's virtual events remain separate from physical Reality. "
                     "Activity timing begins when R2 records this observation.",
                     session_id, game, started_at) < 0 ||
            asprintf(&virtual_details, "context=virtual; device=GameBoyAdvance; session_id=%s; "
                     "game_title=%s; verified_emulator_started_at=%s; "
                     "in-game events are not physical-life events and require independent verification. "
                     "Activity timing begins when R2 records this observation.",
                     session_id, game, started_at) < 0)
            goto cleanup;
    }

    pthread_mutex_lock(&log_gameboy_activity_lock);
    for (;;) {
        char *stale = NULL;
        int next = log_gameboy_stale_key(physical_key, virtual_key, &stale);
        if (next < 0) goto unlock;
        if (next == 0) break;
        int legacy = !strcmp(stale, "gameboy:physical") || !strcmp(stale, "gameboy:virtual");
        int64_t ended = r2_log_activity_end(stale, "unknown",
            session_id ? "verified different selected console session" :
                         "no running game in the selected console",
            legacy ? "Legacy activity had no console session identity. Closure is an observation, not an exact emulator exit time." :
                     "Session is no longer current in the selected console. Closure is an observation, not an exact emulator exit time; no in-game save is asserted.");
        free(stale);
        if (ended <= 0) goto unlock;
    }

    if (physical_key) {
        int64_t physical_event = log_gameboy_active_event(physical_key);
        if (physical_event == 0)
            physical_event = log_activity_start_with_choice(physical_key, name, details, record_choice);
        if (physical_event <= 0) goto unlock;
        int64_t virtual_event = log_gameboy_active_event(virtual_key);
        if (virtual_event == 0)
            virtual_event = log_activity_start_with_choice(virtual_key, virtual_name,
                                                          virtual_details, 0);
        if (virtual_event <= 0) goto unlock;
        if (r2_log_link(physical_event, virtual_event,
                        "physical_and_virtual_views_of_same_session", session_id) != 0)
            goto unlock;
    }
    result = 0;
unlock:
    pthread_mutex_unlock(&log_gameboy_activity_lock);
cleanup:
    free(name);
    free(virtual_name);
    free(details);
    free(virtual_details);
    return result;
}


/* ------------------------------------------------------------
 * PERSISTENT LOCATION TRANSITIONS
 * ------------------------------------------------------------ */
/* The caller holds log_location_lock, but not log_lock while writing memory. */
static int log_deliver_welcome_home(void)
{
    const char *query = "SELECT welcome_pending FROM r2_log_location_state WHERE id=1";
    sqlite3_stmt *statement = NULL;
    pthread_mutex_lock(&log_lock);
    int pending = -1;
    if (log_initialized && log_db &&
        sqlite3_prepare_v2(log_db, query, -1, &statement, NULL) == SQLITE_OK &&
        sqlite3_step(statement) == SQLITE_ROW)
        pending = sqlite3_column_int(statement, 0);
    sqlite3_finalize(statement);
    pthread_mutex_unlock(&log_lock);
    if (pending <= 0) return pending;

    /* The memory writer deduplicates the exact memory and category. Replay
       after a committed write only refreshes the existing memory. */
    if (r2_save_memory("Welcome Home. You have returned home after being away.",
                       "private_notification") != 0)
        return -1;

    pthread_mutex_lock(&log_lock);
    int result = -1;
    if (log_initialized && log_db &&
        exec_sql("UPDATE r2_log_location_state SET welcome_pending=0 "
                 "WHERE id=1 AND welcome_pending=1;") == 0 &&
        sqlite3_changes(log_db) == 1)
        result = 0;
    pthread_mutex_unlock(&log_lock);
    return result;
}

static int log_stage_location_transition(const char *location, int is_home)
{
    sqlite3_stmt *statement = NULL;
    char previous[257] = "home";
    int previous_home = 1, was_away = 0, should_welcome = 0, rc;
    char summary[640], details[1200];
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    rc = sqlite3_prepare_v2(log_db,
        "SELECT current_location,is_home,was_away FROM r2_log_location_state WHERE id=1",
        -1, &statement, NULL);
    const char *old;
    if (rc == SQLITE_OK && sqlite3_step(statement) == SQLITE_ROW &&
        log_read_text_fields(statement, 0, 1, &old) == 0 &&
        (!old || strlen(old) < sizeof(previous))) {
        if (old) strcpy(previous, old);
        previous_home = sqlite3_column_int(statement, 1);
        was_away = sqlite3_column_int(statement, 2);
    } else {
        if (statement) sqlite3_finalize(statement);
        (void)log_finish_write(0);
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    sqlite3_finalize(statement);
    statement = NULL;
    if (!strcasecmp(previous, location) && previous_home == !!is_home) {
        (void)log_finish_write(0);
        pthread_mutex_unlock(&log_lock);
        return 0;
    }
    should_welcome = is_home && !previous_home && was_away;
    rc = sqlite3_prepare_v2(log_db,
        "UPDATE r2_log_location_state SET current_location=?,is_home=?,"
        "was_away=?,welcome_pending=?,"
        "updated_utc=strftime('%Y-%m-%dT%H:%M:%SZ','now') WHERE id=1",
        -1, &statement, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 1, location, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(statement, 2, is_home ? 1 : 0);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(statement, 3, is_home ? 0 : 1);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(statement, 4, should_welcome);
    if (rc == SQLITE_OK) rc = sqlite3_step(statement);
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    sqlite3_finalize(statement);
    snprintf(summary, sizeof(summary), "R2 moved to %s.", location);
    snprintf(details, sizeof(details),
             "Previous location=%s; destination=%s; destination classified as %s.",
             previous, location, is_home ? "home" : "away");
    if (saved)
        saved = log_insert_event_locked(R2_LOG_WORLD, "location_changed", summary, details,
                                        "world_location") > 0;
    if (saved && should_welcome)
        saved = log_insert_event_locked(R2_LOG_CONTINUITY, "internal_notification",
                           "Private Welcome Home notification recorded for R2.",
                           "Triggered only by a persisted away-to-home transition.",
                           "world_location") > 0;
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);
    return result;
}

int r2_log_location_transition(const char *location, int is_home)
{
    if (!valid_text(location) || strlen(location) > 256) return -1;
    pthread_mutex_lock(&log_location_lock);
    int result = log_deliver_welcome_home();
    if (result == 0) result = log_stage_location_transition(location, is_home);
    if (result == 0) result = log_deliver_welcome_home();
    pthread_mutex_unlock(&log_location_lock);
    return result;
}


/* ------------------------------------------------------------
 * STRUCTURED STATE / BELIEF / CONTINUITY / HYPOTHETICAL RECORDS
 * ------------------------------------------------------------ */

/* Build a bounded details string without silently overflowing a fixed buffer. */
static char *format_record_details(const char *format, ...)
{
    va_list args, copy;
    va_start(args, format);
    va_copy(copy, args);
    int needed = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (needed < 0 || (size_t)needed > R2_LOG_MAX_TEXT) {
        va_end(args);
        errno = E2BIG;
        return NULL;
    }

    char *text = malloc((size_t)needed + 1);
    if (text)
        vsnprintf(text, (size_t)needed + 1, format, args);
    va_end(args);
    return text;
}

static int valid_confidence(double confidence)
{
    return isfinite(confidence) && (confidence < 0.0 || confidence <= 1.0);
}

static int bind_confidence(sqlite3_stmt *statement, int index,
                           double confidence)
{
    return confidence < 0.0
        ? sqlite3_bind_null(statement, index)
        : sqlite3_bind_double(statement, index, confidence);
}

static void log_structured_insert_error(const char *record_type)
{
    fprintf(stderr, "[R2 Life Log] Could not store %s: %s\n",
            record_type, log_db ? sqlite3_errmsg(log_db) : "database unavailable");
}

/* Save the exact accepted extraction before writing any of its records. */
int r2_log_save_self_report(int64_t event_id, const char *extraction)
{
    if (event_id <= 0 || !valid_text(extraction)) return -1;
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }

    /* Preserve the exact source reply as well as the extraction. A write
       that changed either field is not a valid receipt for publication. */
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT assistant_text FROM r2_log_pending_self_reports "
        "WHERE event_id=? AND extraction IS NULL;", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    char *source = NULL;
    if (rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
        sqlite3_column_type(st, 0) == SQLITE_TEXT) {
        const unsigned char *value = sqlite3_column_text(st, 0);
        if (value && strlen((const char *)value) == (size_t)sqlite3_column_bytes(st, 0))
            source = strdup((const char *)value);
        if (sqlite3_step(st) != SQLITE_DONE) { free(source); source = NULL; }
    }
    if (sqlite3_finalize(st) != SQLITE_OK) { free(source); source = NULL; }
    st = NULL;
    rc = source ? sqlite3_prepare_v2(log_db,
        "UPDATE r2_log_pending_self_reports SET extraction=? WHERE event_id=? AND extraction IS NULL;",
        -1, &st, NULL) : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_bind_text64(st, 1, extraction, strlen(extraction), SQLITE_TRANSIENT, SQLITE_UTF8);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
    const char *expected[] = {source, extraction};
    saved = saved && log_staged_fields_match_locked(
        "SELECT assistant_text,extraction FROM r2_log_pending_self_reports WHERE event_id=?",
        event_id, expected, 2);
    free(source);
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);
    return result;
}

int r2_log_ack_self_report(int64_t event_id)
{
    if (event_id <= 0) return -1;
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "DELETE FROM r2_log_pending_self_reports WHERE event_id=?;", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
    st = NULL;
    if (saved) {
        rc = sqlite3_prepare_v2(log_db,
            "SELECT 1 FROM r2_log_pending_self_reports WHERE event_id=?1 "
            "UNION ALL SELECT 1 FROM r2_log_self_report_records WHERE parent_event_id=?1;",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        saved = rc == SQLITE_DONE;
        if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
    }
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);
    return result;
}

/* Return 1 for one typed receipt, 0 for an absent receipt, -1 for a
 * malformed or failed lookup. Caller owns the transaction and log_lock. */
static int log_read_structured_receipt_locked(int64_t parent, int64_t ordinal,
                                               int64_t *child)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT child_event_id FROM r2_log_self_report_records WHERE parent_event_id=? AND ordinal=?;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, parent);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, ordinal);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int result = rc == SQLITE_DONE ? 0 : -1;
    if (rc == SQLITE_ROW && sqlite3_column_type(st, 0) == SQLITE_INTEGER) {
        int64_t value = sqlite3_column_int64(st, 0);
        if (value > 0 && value != parent && sqlite3_step(st) == SQLITE_DONE) {
            *child = value;
            result = 1;
        }
    }
    if (sqlite3_finalize(st) != SQLITE_OK) result = -1;
    return result;
}

static int log_structured_edge_matches_locked(int64_t parent, int64_t child,
                                               const char *relationship, const char *evidence)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT 1 FROM r2_log_links WHERE from_event_id=?1 AND to_event_id=?2 "
        "AND relationship COLLATE BINARY=?3 AND "
        "((?4 IS NULL AND notes IS NULL) OR "
        "(typeof(notes)='text' AND notes COLLATE BINARY=?4));",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, parent);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, child);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 3, relationship);
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 4, evidence);
    int matches = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
        sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) matches = 0;
    return matches;
}

typedef struct {
    const char *key, *item_type, *status, *description, *next_action, *evidence;
    double confidence;
} LogStructuredRevision;

static int log_bind_structured_revision(sqlite3_stmt *st, int64_t event_id,
                                        const LogStructuredRevision *revision)
{
    int rc = sqlite3_bind_int64(st, 1, event_id);
    const char *fields[] = {revision->key, revision->item_type, revision->status,
                            revision->description, revision->next_action, revision->evidence};
    for (size_t i = 0; rc == SQLITE_OK && i < sizeof(fields) / sizeof(fields[0]); ++i)
        rc = bind_optional_text(st, (int)i + 2, fields[i]);
    if (rc == SQLITE_OK) rc = bind_confidence(st, 8, revision->confidence);
    return rc;
}

/* 1 for an exact retained revision, 0 for legacy absence, -1 for a
 * different revision or a failed observation. Never infer from a projection. */
static int log_structured_revision_matches_locked(int64_t event_id,
                                                  const LogStructuredRevision *revision)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT record_key IS ?2 AND item_type IS ?3 AND status IS ?4 "
        "AND description IS ?5 AND next_action IS ?6 AND evidence IS ?7 AND confidence IS ?8 "
        "FROM r2_log_structured_revisions WHERE event_id=?1;", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = log_bind_structured_revision(st, event_id, revision);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int result = rc == SQLITE_DONE ? 0 : -1;
    if (rc == SQLITE_ROW && sqlite3_column_int(st, 0) == 1 && sqlite3_step(st) == SQLITE_DONE)
        result = 1;
    return sqlite3_finalize(st) == SQLITE_OK ? result : -1;
}

static int log_save_structured_revision_locked(int64_t event_id,
                                               const LogStructuredRevision *revision)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_structured_revisions "
        "(event_id,record_key,item_type,status,description,next_action,evidence,confidence) "
        "VALUES(?,?,?,?,?,?,?,?);", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = log_bind_structured_revision(st, event_id, revision);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    return sqlite3_finalize(st) == SQLITE_OK && saved &&
        log_structured_revision_matches_locked(event_id, revision) == 1;
}

/* A new event leaves the transaction and lock owned by the caller. A receipt
 * returns the original child ID with neither the transaction nor lock held. */
static int64_t log_begin_structured(R2LogCategory category, const char *event_type,
                                    const char *summary, const char *details, const char *origin,
                                    int64_t parent, int64_t ordinal, const char *relationship,
                                    const char *evidence, const LogStructuredRevision *revision,
                                    int *replayed)
{
    *replayed = 0;
    pthread_mutex_lock(&log_lock);
    if (log_initialized && log_db && exec_sql("BEGIN IMMEDIATE;") == 0) {
        if (ordinal >= 0) {
            int64_t existing = -1;
            int receipt = log_read_structured_receipt_locked(parent, ordinal, &existing);
            if (receipt != 0) {
                const char *expected[] = {category_name(category), event_type, summary, details, origin};
                int matches = receipt == 1 &&
                    log_staged_fields_match_locked(
                        "SELECT category,event_type,summary,details,source FROM r2_log_events WHERE id=?",
                        existing, expected, 5) &&
                    log_structured_edge_matches_locked(parent, existing, relationship, evidence) &&
                    (!revision || log_structured_revision_matches_locked(existing, revision) >= 0);
                (void)log_finish_write(0);
                pthread_mutex_unlock(&log_lock);
                *replayed = matches;
                return matches ? existing : -1;
            }
        }
        int64_t event_id = log_insert_event_locked(category, event_type, summary, details, origin);
        if (event_id > 0) {
            const char *expected[] = {category_name(category), event_type, summary, details, origin};
            if (log_staged_fields_match_locked(
                "SELECT category,event_type,summary,details,source FROM r2_log_events WHERE id=?",
                event_id, expected, 5) &&
                (!revision || log_save_structured_revision_locked(event_id, revision)))
                return event_id;
        }
        (void)log_finish_write(0);
    }
    pthread_mutex_unlock(&log_lock);
    return -1;
}

/* A late extraction still records history. The current projection belongs
 * to the newest source turn, or to a later direct update with no source turn. */
static int log_projection_is_newer(const char *query, const char *key, int64_t parent)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db, query, -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, parent);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return rc == SQLITE_ROW ? 1 : rc == SQLITE_DONE ? 0 : -1;
}

static int64_t log_finish_structured(int64_t event_id, sqlite3_stmt *st, int rc,
                                    const char *record_type, int64_t parent_event_id,
                                    const char *relationship, const char *evidence, int64_t ordinal,
                                    int history_only)
{
    int saved = history_only || (rc == SQLITE_DONE && sqlite3_changes(log_db) == 1);
    if (!saved) log_structured_insert_error(record_type);
    sqlite3_finalize(st);
    if (saved && parent_event_id > 0)
        saved = log_link_locked(parent_event_id, event_id, relationship, evidence) == 0;
    if (saved && ordinal >= 0) {
        st = NULL;
        rc = sqlite3_prepare_v2(log_db,
            "INSERT INTO r2_log_self_report_records(parent_event_id,ordinal,child_event_id) VALUES(?,?,?);",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, parent_event_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, ordinal);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 3, event_id);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
        if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
        int64_t actual = -1;
        saved = saved && log_read_structured_receipt_locked(parent_event_id, ordinal, &actual) == 1 &&
            actual == event_id &&
            log_structured_edge_matches_locked(parent_event_id, event_id, relationship, evidence);
    }
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);
    return result == 0 ? event_id : -1;
}

int64_t r2_log_inner_state_record(const char *state_kind, const char *description,
                                         const char *evidence, double confidence,
                                         const char *origin, int64_t parent_event_id, int64_t ordinal)
{
    if (!valid_text(state_kind) || !valid_text(description) ||
        strlen(state_kind) > 128 || strlen(description) > 8192 ||
        (evidence && strlen(evidence) > R2_LOG_MAX_TEXT) ||
        (origin && strlen(origin) > 512) || !valid_confidence(confidence))
        return -1;

    int replayed;
    int64_t event_id = log_begin_structured(
        R2_LOG_THINKING, "inner_state_recorded",
        description, evidence, origin, parent_event_id, ordinal,
        "extracts_self_state", evidence, NULL, &replayed);
    if (event_id < 0) return event_id;
    if (replayed) {
        r2_sj_index_event(event_id, "thinking", "inner_state_recorded", origin);
        return event_id;
    }

    sqlite3_stmt *st = NULL;
    int rc;
    rc = sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_inner_states "
        "(event_id,state_kind,description,evidence,confidence,origin) "
        "VALUES(?,?,?,?,?,?);", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(st, 1, event_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, state_kind, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, description, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 4, evidence);
        if (rc == SQLITE_OK) rc = bind_confidence(st, 5, confidence);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 6, origin);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
    }
    event_id = log_finish_structured(event_id, st, rc, "inner state", parent_event_id,
                                     "extracts_self_state", evidence, ordinal, 0);
    if (event_id > 0) r2_sj_index_event(event_id, "thinking", "inner_state_recorded", origin);
    return event_id;
}

int64_t r2_log_inner_state_with_evidence(const char *state_kind, const char *description,
                                         const char *evidence, double confidence,
                                         const char *origin, int64_t parent_event_id)
{
    return r2_log_inner_state_record(state_kind, description, evidence, confidence, origin, parent_event_id, -1);
}

int64_t r2_log_inner_state(const char *state_kind, const char *description,
                           const char *evidence, double confidence, const char *origin)
{
    return r2_log_inner_state_with_evidence(state_kind, description, evidence, confidence, origin, 0);
}

int64_t r2_log_belief_record(const char *belief_key, const char *belief,
                                    const char *evidence, double confidence,
                                    const char *status, const char *origin, int64_t parent_event_id, int64_t ordinal)
{
    if (!valid_text(belief_key) || !valid_text(belief) ||
        !valid_text(status) || strlen(belief_key) > 512 ||
        strlen(belief) > 8192 || strlen(status) > 128 ||
        (evidence && strlen(evidence) > R2_LOG_MAX_TEXT) ||
        (origin && strlen(origin) > 512) || !valid_confidence(confidence))
        return -1;

    char *details = format_record_details(
        "Status: %s\nEvidence: %s", status, evidence ? evidence : "(none)");
    if (!details) return -1;
    int replayed;
    const LogStructuredRevision revision = {
        .key=belief_key, .status=status, .evidence=evidence, .confidence=confidence
    };
    int64_t event_id = log_begin_structured(
        R2_LOG_BELIEF, "belief_updated", belief, details, origin, parent_event_id, ordinal,
        "supports_belief_record", evidence, &revision, &replayed);
    free(details);
    if (event_id < 0 || replayed) return event_id;

    if (ordinal >= 0) {
        int newer = log_projection_is_newer(
            "SELECT 1 FROM r2_log_beliefs p WHERE p.belief_key=?1 AND COALESCE("
            "(SELECT MAX(from_event_id) FROM r2_log_links WHERE to_event_id=p.last_event_id "
            "AND relationship='supports_belief_record'),p.last_event_id)>?2;",
            belief_key, parent_event_id);
        if (newer != 0)
            return log_finish_structured(event_id, NULL, SQLITE_ERROR, "belief", parent_event_id,
                                         "supports_belief_record", evidence, ordinal, newer > 0);
    }

    char utc[40];
    timestamp_pair(utc, sizeof(utc), NULL, 0);
    sqlite3_stmt *st = NULL;
    int rc;
    rc = sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_beliefs "
        "(belief_key,belief,evidence,confidence,status,origin,first_seen_utc,"
        "last_updated_utc,last_event_id) VALUES(?,?,?,?,?,?,?,?,?) "
        "ON CONFLICT(belief_key) DO UPDATE SET "
        "belief=excluded.belief,evidence=excluded.evidence,"
        "confidence=excluded.confidence,status=excluded.status,"
        "origin=excluded.origin,last_updated_utc=excluded.last_updated_utc,"
        "last_event_id=excluded.last_event_id;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(st, 1, belief_key, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, belief, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 3, evidence);
        if (rc == SQLITE_OK) rc = bind_confidence(st, 4, confidence);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 5, status, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 6, origin);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 7, utc, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 8, utc, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 9, event_id);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
    }
    return log_finish_structured(event_id, st, rc, "belief", parent_event_id,
                                 "supports_belief_record", evidence, ordinal, 0);
}

int64_t r2_log_belief_with_evidence(const char *belief_key, const char *belief,
                                    const char *evidence, double confidence,
                                    const char *status, const char *origin, int64_t parent_event_id)
{
    return r2_log_belief_record(belief_key, belief, evidence, confidence, status, origin, parent_event_id, -1);
}

int64_t r2_log_belief(const char *belief_key, const char *belief, const char *evidence,
                      double confidence, const char *status, const char *origin)
{
    return r2_log_belief_with_evidence(belief_key, belief, evidence, confidence, status, origin, 0);
}

int64_t r2_log_continuity_record(const char *item_key, const char *item_type, const char *title,
                                        const char *description, const char *status, const char *next_action,
                                        const char *origin, int64_t parent_event_id, const char *evidence, int64_t ordinal)
{
    if (!valid_text(item_key) || !valid_text(item_type) ||
        !valid_text(title) || !valid_text(status) ||
        strlen(item_key) > 512 || strlen(item_type) > 128 ||
        strlen(title) > 8192 || strlen(status) > 128 ||
        (description && strlen(description) > R2_LOG_MAX_TEXT) ||
        (next_action && strlen(next_action) > R2_LOG_MAX_TEXT) ||
        (origin && strlen(origin) > 512))
        return -1;

    char *details = format_record_details(
        "Status: %s\nDescription: %s\nNext action: %s",
        status, description ? description : "(none)",
        next_action ? next_action : "(none)");
    if (!details) return -1;
    int replayed;
    const LogStructuredRevision revision = {
        .key=item_key, .item_type=item_type, .status=status, .description=description,
        .next_action=next_action, .evidence=evidence, .confidence=-1
    };
    int64_t event_id = log_begin_structured(
        R2_LOG_CONTINUITY, "continuity_updated", title, details, origin, parent_event_id, ordinal,
        "updates_continuity", evidence, &revision, &replayed);
    free(details);
    if (event_id < 0 || replayed) return event_id;

    if (ordinal >= 0) {
        int newer = log_projection_is_newer(
            "SELECT 1 FROM r2_log_continuity p WHERE p.item_key=?1 AND COALESCE("
            "(SELECT MAX(from_event_id) FROM r2_log_links WHERE to_event_id=p.last_event_id "
            "AND relationship='updates_continuity'),p.last_event_id)>?2;",
            item_key, parent_event_id);
        if (newer != 0)
            return log_finish_structured(event_id, NULL, SQLITE_ERROR, "continuity item", parent_event_id,
                                         "updates_continuity", evidence, ordinal, newer > 0);
    }

    char utc[40];
    timestamp_pair(utc, sizeof(utc), NULL, 0);
    sqlite3_stmt *st = NULL;
    int rc;
    rc = sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_continuity "
        "(item_key,item_type,title,description,status,next_action,origin,"
        "first_seen_utc,last_updated_utc,completed_utc,last_event_id) "
        "VALUES(?,?,?,?,?,?,?,?,?,"
        "CASE WHEN lower(?) IN ('completed','complete','done','closed','resolved') "
        "THEN ? ELSE NULL END,?) "
        "ON CONFLICT(item_key) DO UPDATE SET "
        "item_type=excluded.item_type,title=excluded.title,"
        "description=excluded.description,status=excluded.status,"
        "next_action=excluded.next_action,origin=excluded.origin,"
        "last_updated_utc=excluded.last_updated_utc,"
        "completed_utc=CASE "
        "WHEN lower(excluded.status) IN ('completed','complete','done','closed','resolved') "
        "THEN excluded.last_updated_utc "
        "WHEN lower(excluded.status) IN ('open','active','in_progress','pending','todo') "
        "THEN NULL ELSE r2_log_continuity.completed_utc END,"
        "last_event_id=excluded.last_event_id;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_text(st, 1, item_key, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, item_type, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, title, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 4, description);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 5, status, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 6, next_action);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 7, origin);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 8, utc, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 9, utc, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 10, status, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 11, utc, -1, SQLITE_TRANSIENT);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 12, event_id);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
    }
    return log_finish_structured(event_id, st, rc, "continuity item", parent_event_id,
                                 "updates_continuity", evidence, ordinal, 0);
}

int64_t r2_log_continuity_with_evidence(const char *item_key, const char *item_type, const char *title,
                                        const char *description, const char *status, const char *next_action,
                                        const char *origin, int64_t parent_event_id, const char *evidence)
{
    return r2_log_continuity_record(item_key, item_type, title, description, status, next_action, origin, parent_event_id, evidence, -1);
}

int64_t r2_log_continuity(const char *item_key, const char *item_type, const char *title,
                          const char *description, const char *status, const char *next_action,
                          const char *origin)
{
    return r2_log_continuity_with_evidence(item_key, item_type, title, description, status,
                                          next_action, origin, 0, NULL);
}

/* A historical edge is immutable and retries identify it by endpoints and
 * relationship. For a new edge, verify the exact notes and timestamp too. */
static int log_find_link_locked(int64_t from_event_id, int64_t to_event_id,
                                const char *relationship, const char *notes,
                                const char *utc)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT CASE WHEN ?5 IS NULL THEN 1 ELSE "
        "((?4 IS NULL AND l.notes IS NULL) OR "
        "(typeof(l.notes)='text' AND l.notes COLLATE BINARY=?4)) "
        "AND typeof(l.created_utc)='text' AND l.created_utc COLLATE BINARY=?5 END "
        "FROM r2_log_links l "
        "JOIN r2_log_events f ON f.id=l.from_event_id "
        "JOIN r2_log_events t ON t.id=l.to_event_id "
        "WHERE l.from_event_id=?1 AND l.to_event_id=?2 "
        "AND l.relationship COLLATE BINARY=?3;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, from_event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, to_event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, relationship, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK)
        rc = notes ? sqlite3_bind_text64(st, 4, notes, strlen(notes),
                                         SQLITE_TRANSIENT, SQLITE_UTF8)
                   : sqlite3_bind_null(st, 4);
    if (rc == SQLITE_OK)
        rc = utc ? sqlite3_bind_text(st, 5, utc, -1, SQLITE_TRANSIENT)
                 : sqlite3_bind_null(st, 5);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int result = -1;
    if (rc == SQLITE_DONE) result = 0;
    else if (rc == SQLITE_ROW && sqlite3_column_int(st, 0) == 1 &&
             sqlite3_step(st) == SQLITE_DONE) result = 1;
    sqlite3_finalize(st);
    return result;
}

static int log_link_locked(int64_t from_event_id, int64_t to_event_id,
                           const char *relationship, const char *notes)
{
    int existing = log_find_link_locked(from_event_id, to_event_id, relationship, NULL, NULL);
    if (existing != 0) return existing == 1 ? 0 : -1;

    char utc[40];
    timestamp_pair(utc, sizeof(utc), NULL, 0);
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_links "
        "(from_event_id,to_event_id,relationship,notes,created_utc) "
        "SELECT ?1,?2,?3,?4,?5 "
        "WHERE EXISTS(SELECT 1 FROM r2_log_events WHERE id=?1) "
        "AND EXISTS(SELECT 1 FROM r2_log_events WHERE id=?2);",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, from_event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, to_event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, relationship, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK)
        rc = notes ? sqlite3_bind_text64(st, 4, notes, strlen(notes),
                                         SQLITE_TRANSIENT, SQLITE_UTF8)
                   : sqlite3_bind_null(st, 4);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 5, utc, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int inserted = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    sqlite3_finalize(st);
    if (!inserted ||
        log_find_link_locked(from_event_id, to_event_id, relationship, notes, utc) != 1) {
        log_structured_insert_error("event link receipt");
        return -1;
    }
    return 0;
}

int r2_log_link(int64_t from_event_id, int64_t to_event_id,
                const char *relationship, const char *notes)
{
    if (from_event_id <= 0 || to_event_id <= 0 ||
        !valid_text(relationship) || strlen(relationship) > 128)
        return -1;

    pthread_mutex_lock(&log_lock);
    int rc = -1;
    if (log_initialized && log_db && exec_sql("BEGIN IMMEDIATE;") == 0)
        rc = log_finish_write(log_link_locked(from_event_id, to_event_id,
                                              relationship, notes) == 0);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

/* An exact reflection association is unique in both directions. */
static int log_reflection_diary_matches_locked(int64_t event_id, int64_t diary_id)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT event_id,diary_entry_id FROM r2_sensory_journal_reflection_links "
        "WHERE event_id=?1 OR diary_entry_id=?2;", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, diary_id);
    int matches = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
        sqlite3_column_type(st, 0) == SQLITE_INTEGER &&
        sqlite3_column_int64(st, 0) == event_id &&
        sqlite3_column_type(st, 1) == SQLITE_INTEGER &&
        sqlite3_column_int64(st, 1) == diary_id && sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) matches = 0;
    return matches;
}

/* Compare both directions of each copied set before discarding the source. */
static int log_reflection_evidence_matches_locked(int64_t event_id, int64_t diary_id)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT NOT EXISTS(SELECT ordinal,archive_id FROM r2_diary_pending_reflection_reviews "
        "WHERE diary_entry_id=?2 EXCEPT SELECT ordinal,archive_id FROM r2_log_reflection_reviews WHERE event_id=?1) "
        "AND NOT EXISTS(SELECT ordinal,archive_id FROM r2_log_reflection_reviews WHERE event_id=?1 "
        "EXCEPT SELECT ordinal,archive_id FROM r2_diary_pending_reflection_reviews WHERE diary_entry_id=?2) "
        "AND NOT EXISTS(SELECT speech_event_id FROM r2_diary_pending_reflection_speech WHERE diary_entry_id=?2 "
        "EXCEPT SELECT to_event_id FROM r2_log_links WHERE from_event_id=?1 "
        "AND relationship='speech_was_transcribed_for_reflection' "
        "AND typeof(notes)='text' AND notes COLLATE BINARY="
        "'Exact locally recognized audio event; availability alone is not interpretation.') "
        "AND NOT EXISTS(SELECT to_event_id FROM r2_log_links WHERE from_event_id=?1 "
        "AND relationship='speech_was_transcribed_for_reflection' "
        "EXCEPT SELECT speech_event_id FROM r2_diary_pending_reflection_speech WHERE diary_entry_id=?2);",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, diary_id);
    int matches = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
        sqlite3_column_int(st, 0) == 1 && sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) matches = 0;
    return matches;
}

/* Each row contains the evidence kind, review ordinal (zero for speech),
 * and original source ID. The stable order permits an exact set comparison. */
typedef int64_t LogReflectionEvidenceRow[3];

static int log_read_reflection_evidence_locked(int64_t event_id,
    LogReflectionEvidenceRow **rows, size_t *count)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT 0 AS kind,0 AS ordinal,CASE WHEN typeof(notes)='text' AND notes COLLATE BINARY="
        "'Exact locally recognized audio event; availability alone is not interpretation.' "
        "THEN to_event_id ELSE NULL END AS target FROM r2_log_links "
        "WHERE from_event_id=?1 AND relationship='speech_was_transcribed_for_reflection' "
        "UNION ALL SELECT 1,ordinal,archive_id FROM r2_log_reflection_reviews WHERE event_id=?1 "
        "ORDER BY kind,ordinal,target;", -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
    size_t capacity = 0;
    if (rc == SQLITE_OK) {
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            if (sqlite3_column_type(st, 1) != SQLITE_INTEGER ||
                sqlite3_column_type(st, 2) != SQLITE_INTEGER)
                break;
            if (*count == capacity) {
                if (capacity > SIZE_MAX / 2U) break;
                size_t next = capacity ? capacity * 2U : 8U;
                LogReflectionEvidenceRow *grown = reallocarray(*rows, next, sizeof(**rows));
                if (!grown) break;
                *rows = grown;
                capacity = next;
            }
            for (int i = 0; i < 3; ++i)
                (*rows)[*count][i] = sqlite3_column_int64(st, i);
            ++*count;
        }
    }
    int saved = rc == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
    return saved;
}

static int log_reflection_pending_absent_locked(int64_t diary_id)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT 1 FROM r2_diary_pending_reflections WHERE diary_entry_id=?1 "
        "UNION ALL SELECT 1 FROM r2_diary_pending_reflection_speech WHERE diary_entry_id=?1 "
        "UNION ALL SELECT 1 FROM r2_diary_pending_reflection_reviews WHERE diary_entry_id=?1 "
        "UNION ALL SELECT 1 FROM r2_diary_pending_reflection_tool WHERE diary_entry_id=?1;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, diary_id);
    int absent = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) absent = 0;
    return absent;
}

int64_t r2_log_complete_reflection(int64_t diary_id)
{
    if (diary_id <= 0)
        return -1;
    const char *type = "reflection_completed";
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }

    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT d.entry,p.speech_count,t.result,t.diary_entry_id IS NOT NULL "
        "FROM r2_diary_pending_reflections p LEFT JOIN diary_entries d ON d.id=p.diary_entry_id "
        "LEFT JOIN r2_diary_pending_reflection_tool t ON t.diary_entry_id=p.diary_entry_id "
        "WHERE p.diary_entry_id=?;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, diary_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_DONE) {
        sqlite3_finalize(st);
        (void)exec_sql("ROLLBACK;");
        pthread_mutex_unlock(&log_lock);
        return 0; /* No pending completion to consume. */
    }
    const char *entry_value = rc == SQLITE_ROW &&
        sqlite3_column_type(st, 0) == SQLITE_TEXT
        ? (const char *)sqlite3_column_text(st, 0) : NULL;
    sqlite3_int64 expected = rc == SQLITE_ROW &&
        sqlite3_column_type(st, 1) == SQLITE_INTEGER ? sqlite3_column_int64(st, 1) : -1;
    int has_tool = rc == SQLITE_ROW && sqlite3_column_int(st, 3);
    const char *tool_value = has_tool && sqlite3_column_type(st, 2) == SQLITE_TEXT
        ? (const char *)sqlite3_column_text(st, 2) : NULL;
    char *entry = valid_text(entry_value) &&
        strlen(entry_value) == (size_t)sqlite3_column_bytes(st, 0)
        ? strdup(entry_value) : NULL;
    char *tool = valid_text(tool_value) &&
        strlen(tool_value) == (size_t)sqlite3_column_bytes(st, 2)
        ? strdup(tool_value) : NULL;
    int valid = rc == SQLITE_ROW && expected >= 0 && entry &&
        (!has_tool || tool) && sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    st = NULL;
    int64_t event_id = valid ? log_insert_event_locked(R2_LOG_THINKING, type,
        "Private diary reflection was written.", entry, "internal_thinking") : -1;
    int saved = event_id > 0 && log_stage_self_report_locked(event_id, entry) &&
        (!has_tool || log_stage_learning_locked(event_id, "", entry, tool));
    if (saved) {
        rc = sqlite3_prepare_v2(log_db,
            "INSERT INTO r2_sensory_journal_reflection_links(event_id,diary_entry_id) VALUES(?,?);",
            -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, diary_id);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
        sqlite3_finalize(st);
    }
    if (saved) {
        st = NULL;
        rc = sqlite3_prepare_v2(log_db,
            "SELECT e.id,p.ordinal FROM r2_diary_pending_reflection_speech p "
            "LEFT JOIN r2_log_events e ON e.id=p.speech_event_id "
            "AND e.category='sensory' AND e.event_type='speech_transcribed' "
            "WHERE p.diary_entry_id=? ORDER BY p.ordinal;", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, diary_id);
        sqlite3_int64 count = 0;
        if (rc == SQLITE_OK) {
            while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
                if (count == expected ||
                    sqlite3_column_type(st, 0) != SQLITE_INTEGER ||
                    sqlite3_column_type(st, 1) != SQLITE_INTEGER ||
                    sqlite3_column_int64(st, 1) != count) break;
                ++count;
                if (log_link_locked(event_id, sqlite3_column_int64(st, 0),
                        "speech_was_transcribed_for_reflection",
                        "Exact locally recognized audio event; availability alone is not interpretation.") != 0)
                    break;
            }
        }
        saved = rc == SQLITE_DONE && count == expected;
        sqlite3_finalize(st);
    }
    sqlite3_int64 reviewed = 0;
    if (saved) {
        st = NULL;
        rc = sqlite3_prepare_v2(log_db,
            "INSERT INTO r2_log_reflection_reviews(event_id,ordinal,archive_id) "
            "SELECT ?1,ordinal,archive_id FROM r2_diary_pending_reflection_reviews "
            "WHERE diary_entry_id=?2;", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event_id);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, diary_id);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        saved = rc == SQLITE_DONE;
        if (saved) reviewed = sqlite3_changes64(log_db);
        sqlite3_finalize(st);
    }
    LogReflectionEvidenceRow *before = NULL, *after = NULL;
    size_t before_count = 0, after_count = 0;
    if (saved) saved = log_reflection_diary_matches_locked(event_id, diary_id) &&
        log_reflection_evidence_matches_locked(event_id, diary_id) &&
        log_read_reflection_evidence_locked(event_id, &before, &before_count);
    if (saved) {
        const struct {
            const char *sql;
            sqlite3_int64 count;
        } deletions[] = {
            {"DELETE FROM r2_diary_pending_reflection_reviews WHERE diary_entry_id=?;", reviewed},
            {"DELETE FROM r2_diary_pending_reflection_speech WHERE diary_entry_id=?;", expected},
            {"DELETE FROM r2_diary_pending_reflection_tool WHERE diary_entry_id=?;", has_tool},
            {"DELETE FROM r2_diary_pending_reflections WHERE diary_entry_id=?;", 1}
        };
        for (size_t i = 0; saved && i < sizeof(deletions) / sizeof(deletions[0]); ++i) {
            st = NULL;
            rc = sqlite3_prepare_v2(log_db, deletions[i].sql, -1, &st, NULL);
            if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, diary_id);
            if (rc == SQLITE_OK) rc = sqlite3_step(st);
            saved = rc == SQLITE_DONE && sqlite3_changes64(log_db) == deletions[i].count;
            sqlite3_finalize(st);
        }
    }
    const char *entry_expected[] = {entry};
    const char *event_expected[] = {"thinking", type, "Private diary reflection was written.",
                                    entry, "internal_thinking"};
    const char *self_expected[] = {entry, NULL};
    const char *learning_expected[] = {"", entry, tool};
    if (saved) saved = log_reflection_pending_absent_locked(diary_id) &&
        log_read_reflection_evidence_locked(event_id, &after, &after_count) &&
        before_count == after_count &&
        (!before_count || memcmp(before, after, before_count * sizeof(*before)) == 0) &&
        log_reflection_diary_matches_locked(event_id, diary_id) &&
        log_staged_fields_match_locked("SELECT entry FROM diary_entries WHERE id=?",
                                      diary_id, entry_expected, 1) &&
        log_staged_fields_match_locked(
            "SELECT category,event_type,summary,details,source FROM r2_log_events WHERE id=?",
            event_id, event_expected, 5) &&
        log_staged_fields_match_locked(
            "SELECT assistant_text,extraction FROM r2_log_pending_self_reports WHERE event_id=?",
            event_id, self_expected, 2) &&
        (!has_tool || log_staged_fields_match_locked(
            "SELECT user_text,assistant_text,tool_result FROM r2_log_pending_learning WHERE event_id=?",
            event_id, learning_expected, 3));
    free(before);
    free(after);
    free(entry);
    free(tool);
    if (saved)
        saved = exec_sql("COMMIT;") == 0;
    if (!saved) {
        fprintf(stderr, "[R2 Life Log] Could not confirm reflection completion for diary %lld.\n",
                (long long)diary_id);
        if (!sqlite3_get_autocommit(log_db))
            (void)exec_sql("ROLLBACK;");
    }
    pthread_mutex_unlock(&log_lock);
    if (!saved) return -1;

    r2_sj_index_event(event_id, "thinking", type, "internal_thinking");
    return event_id;
}

int r2_log_replay_reflections(void)
{
    return log_replay_full(R2_LOG_REPLAY_REFLECTIONS);
}

static int64_t log_hypothetical_record(const char *scenario, const char *assumptions,
                                       const char *predicted_outcome, const char *conclusion,
                                       const char *origin, int64_t parent_event_id,
                                       const char *relationship, const char *evidence,
                                       int (*save_branch)(sqlite3 *, int64_t, void *), void *branch, int64_t ordinal)
{
    /* Explicit Choice Lab branches keep the full scenario in the same
     * transaction as their Life Log event. The extracted-record limit still
     * applies to standalone hypotheses emitted by the model. */
    if (!valid_text(scenario) || (!save_branch && strlen(scenario) > 8192) ||
        (assumptions && strlen(assumptions) > R2_LOG_MAX_TEXT) ||
        (predicted_outcome && strlen(predicted_outcome) > R2_LOG_MAX_TEXT) ||
        (conclusion && strlen(conclusion) > R2_LOG_MAX_TEXT) ||
        (origin && strlen(origin) > 512))
        return -1;

    char *details = format_record_details(
        "Assumptions: %s\nPredicted outcome: %s\nConclusion: %s",
        assumptions ? assumptions : "(none)",
        predicted_outcome ? predicted_outcome : "(none)",
        conclusion ? conclusion : "(none)");
    if (!details) return -1;
    int replayed;
    int64_t event_id = log_begin_structured(
        R2_LOG_HYPOTHETICAL, "hypothetical_recorded", scenario, details, origin, parent_event_id, ordinal,
        relationship, evidence, NULL, &replayed);
    free(details);
    if (event_id < 0 || replayed) return event_id;

    sqlite3_stmt *st = NULL;
    int rc;
    rc = sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_hypotheticals "
        "(event_id,scenario,assumptions,predicted_outcome,conclusion,origin) "
        "VALUES(?,?,?,?,?,?);", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_int64(st, 1, event_id);
        if (rc == SQLITE_OK)
            rc = sqlite3_bind_text64(st, 2, scenario, strlen(scenario), SQLITE_TRANSIENT, SQLITE_UTF8);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 3, assumptions);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 4, predicted_outcome);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 5, conclusion);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 6, origin);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
    }
    if (save_branch && rc == SQLITE_DONE && sqlite3_changes(log_db) == 1) {
        sqlite3_finalize(st);
        st = NULL;
        rc = save_branch(log_db, event_id, branch);
    }
    return log_finish_structured(event_id, st, rc, "hypothetical", parent_event_id,
                                 relationship, evidence, ordinal, 0);
}

int64_t r2_log_hypothetical_record(const char *scenario, const char *assumptions,
                                          const char *predicted_outcome, const char *conclusion,
                                          const char *origin, int64_t parent_event_id,
                                          const char *evidence, int64_t ordinal)
{
    return log_hypothetical_record(scenario, assumptions, predicted_outcome, conclusion,
                                   origin, parent_event_id, "contains_hypothetical", evidence, NULL, NULL, ordinal);
}

int64_t r2_log_hypothetical_with_evidence(const char *scenario, const char *assumptions,
                                          const char *predicted_outcome, const char *conclusion,
                                          const char *origin, int64_t parent_event_id,
                                          const char *evidence)
{
    return r2_log_hypothetical_record(scenario, assumptions, predicted_outcome, conclusion,
                                   origin, parent_event_id, evidence, -1);
}

int64_t r2_log_hypothetical_with_branch(const char *scenario, const char *assumptions,
                                        const char *predicted_outcome, const char *conclusion,
                                        int64_t evidence_event_id,
                                        int (*save_branch)(sqlite3 *, int64_t, void *), void *branch)
{
    if (!save_branch) return -1;
    return log_hypothetical_record(scenario, assumptions, predicted_outcome, conclusion,
        "Alternate-Self Lab; hypothetical only", evidence_event_id, "evidence_for_hypothesis",
        "Evidence is referenced for comparison; it is not altered by this branch.", save_branch, branch, -1);
}

int64_t r2_log_hypothetical(const char *scenario, const char *assumptions,
                            const char *predicted_outcome, const char *conclusion,
                            const char *origin)
{
    return r2_log_hypothetical_with_evidence(scenario, assumptions, predicted_outcome,
                                            conclusion, origin, 0, NULL);
}

/* Keep complete processing snapshots outside ordinary event recall so later
 * requests cannot recursively retrieve copies of previous snapshots. */
int64_t r2_log_archive_context_review(const char *request, const char *original,
                                       const char *notes)
{
    if (!request || !original || !notes) return -1;
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "INSERT INTO r2_log_context_reviews(request,original_context,review_notes) VALUES(?,?,?);",
        -1, &st, NULL);
    const char *fields[] = {request, original, notes, NULL};
    for (int i = 0; i < 3 && rc == SQLITE_OK; ++i)
        rc = sqlite3_bind_text64(st, i + 1, fields[i], strlen(fields[i]), SQLITE_TRANSIENT, SQLITE_UTF8);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int64_t id = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1
        ? sqlite3_last_insert_rowid(log_db) : -1;
    int saved = sqlite3_finalize(st) == SQLITE_OK && id > 0 &&
        log_staged_fields_match_locked(
            "SELECT request,original_context,review_notes,conversation_event_id "
            "FROM r2_log_context_reviews WHERE id=?", id, fields, 4);
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);
    return result == 0 ? id : -1;
}

/* Caller owns the log lock and an existing write transaction. Verify the
 * exact source row as well as the conversation association before commit. */
static int log_link_context_review_locked(int64_t archive_id, int64_t conversation_id)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT request,original_context,review_notes FROM r2_log_context_reviews "
        "WHERE id=? AND (conversation_event_id IS NULL OR conversation_event_id=?);",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, archive_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, conversation_id);
    char *fields[3] = {NULL};
    int valid = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW;
    for (int i = 0; valid && i < 3; ++i) {
        const char *value = sqlite3_column_type(st, i) == SQLITE_TEXT
            ? (const char *)sqlite3_column_text(st, i) : NULL;
        if (!value || strlen(value) != (size_t)sqlite3_column_bytes(st, i) ||
            !(fields[i] = strdup(value))) valid = 0;
    }
    if (valid) valid = sqlite3_step(st) == SQLITE_DONE;
    if (sqlite3_finalize(st) != SQLITE_OK) valid = 0;
    st = NULL;
    rc = valid ? sqlite3_prepare_v2(log_db,
        "UPDATE r2_log_context_reviews SET conversation_event_id=?1 WHERE id=?2 "
        "AND (conversation_event_id IS NULL OR conversation_event_id=?1) "
        "AND EXISTS(SELECT 1 FROM r2_log_events WHERE id=?1 AND event_type='conversation_turn');",
        -1, &st, NULL) : SQLITE_ERROR;
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, conversation_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, archive_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int linked = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    if (sqlite3_finalize(st) != SQLITE_OK) linked = 0;
    st = NULL;
    if (linked) {
        rc = sqlite3_prepare_v2(log_db,
            "SELECT r.conversation_event_id FROM r2_log_context_reviews r "
            "JOIN r2_log_events e ON e.id=r.conversation_event_id "
            "WHERE r.id=?1 AND e.event_type='conversation_turn';", -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, archive_id);
        linked = rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW &&
            sqlite3_column_type(st, 0) == SQLITE_INTEGER &&
            sqlite3_column_int64(st, 0) == conversation_id &&
            sqlite3_step(st) == SQLITE_DONE;
        if (sqlite3_finalize(st) != SQLITE_OK) linked = 0;
    }
    const char *expected[] = {fields[0], fields[1], fields[2]};
    linked = linked && log_staged_fields_match_locked(
        "SELECT request,original_context,review_notes FROM r2_log_context_reviews WHERE id=?",
        archive_id, expected, 3);
    for (int i = 0; i < 3; ++i) free(fields[i]);
    return linked ? 0 : -1;
}

int r2_log_link_context_review(int64_t archive_id, int64_t conversation_id)
{
    if (archive_id <= 0 || conversation_id <= 0) return -1;
    pthread_mutex_lock(&log_lock);
    int rc = -1;
    if (log_initialized && log_db && exec_sql("BEGIN IMMEDIATE;") == 0)
        rc = log_finish_write(log_link_context_review_locked(archive_id, conversation_id) == 0);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

char *r2_log_read_context_review(int64_t id)
{
    if (id <= 0) return NULL;
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db) {
        pthread_mutex_unlock(&log_lock);
        return NULL;
    }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(log_db,
        "SELECT r.request,r.original_context,r.review_notes,r.conversation_event_id,e.id "
        "FROM r2_log_context_reviews r LEFT JOIN r2_log_events e "
        "ON e.id=r.conversation_event_id AND e.event_type='conversation_turn' WHERE r.id=?;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, id);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    char *out = NULL;
    char *reflections = NULL;
    sqlite3_stmt *links = NULL;
    if (rc == SQLITE_ROW) {
        const char *fields[3];
        for (int i = 0; i < 3; ++i) {
            fields[i] = sqlite3_column_type(st, i) == SQLITE_TEXT
                ? (const char *)sqlite3_column_text(st, i) : NULL;
            if (!fields[i] || strlen(fields[i]) != (size_t)sqlite3_column_bytes(st, i) ||
                !r2_input_is_utf8(fields[i]))
                goto done;
        }
        char linked[64] = "pending";
        if (sqlite3_column_type(st, 3) != SQLITE_NULL) {
            if (sqlite3_column_type(st, 3) != SQLITE_INTEGER ||
                sqlite3_column_type(st, 4) != SQLITE_INTEGER ||
                sqlite3_column_int64(st, 3) <= 0 ||
                sqlite3_column_int64(st, 3) != sqlite3_column_int64(st, 4))
                goto done;
            snprintf(linked, sizeof(linked), "%lld", (long long)sqlite3_column_int64(st, 3));
        }
        int link_rc = sqlite3_prepare_v2(log_db,
            "SELECT DISTINCT e.id,l.diary_entry_id FROM r2_log_reflection_reviews rr "
            "LEFT JOIN r2_log_events e ON e.id=rr.event_id AND e.category='thinking' "
            "AND e.event_type='reflection_completed' "
            "LEFT JOIN r2_sensory_journal_reflection_links l ON l.event_id=e.id "
            "WHERE rr.archive_id=? ORDER BY e.id;", -1, &links, NULL);
        if (link_rc == SQLITE_OK) link_rc = sqlite3_bind_int64(links, 1, id);
        size_t length = 0, capacity = 0;
        if (link_rc != SQLITE_OK) goto done;
        while ((link_rc = sqlite3_step(links)) == SQLITE_ROW) {
            if (sqlite3_column_type(links, 0) != SQLITE_INTEGER ||
                sqlite3_column_type(links, 1) != SQLITE_INTEGER ||
                sqlite3_column_int64(links, 0) <= 0 || sqlite3_column_int64(links, 1) <= 0 ||
                append_text(&reflections, &length, &capacity,
                    "Reflection event ID: %lld (diary entry #%lld)\n",
                    (long long)sqlite3_column_int64(links, 0),
                    (long long)sqlite3_column_int64(links, 1)) != 0)
                goto done;
        }
        if (link_rc != SQLITE_DONE) goto done;
        if (asprintf(&out,
            "CONTEXT REVIEW SNAPSHOT\nConversation event ID: %s\n%sRequest:\n%s\n\n"
            "ORIGINAL HISTORICAL CONTEXT:\n%s\n\n"
            "MODEL REVIEW NOTES (interpretations, not new observations):\n%s",
            reflections && sqlite3_column_type(st, 3) == SQLITE_NULL ? "none" : linked,
            reflections ? reflections : "", fields[0], fields[1], fields[2]) < 0)
            out = NULL;
        if (sqlite3_step(st) != SQLITE_DONE) { free(out); out = NULL; }
    }
done:
    if (sqlite3_finalize(links) != SQLITE_OK) { free(out); out = NULL; }
    free(reflections);
    if (sqlite3_finalize(st) != SQLITE_OK) { free(out); out = NULL; }
    pthread_mutex_unlock(&log_lock);
    return out;
}

char *r2_log_status_report(void)
{
    static const char *const queries[] = {
        "SELECT COUNT(*) FROM r2_log_events;",
        "SELECT COUNT(*) FROM r2_log_sessions;",
        /* An accepted turn may still await archive publication. */
        "SELECT COUNT(*) FROM (SELECT event_id FROM r2_log_conversations "
        "UNION SELECT event_id FROM r2_log_pending_conversations);",
        "SELECT COUNT(*) FROM r2_log_inner_states;",
        "SELECT COUNT(*) FROM r2_log_beliefs;",
        "SELECT COUNT(*) FROM r2_log_continuity;",
        "SELECT COUNT(*) FROM r2_log_links;",
        "SELECT COUNT(*) FROM r2_log_hypotheticals;"
    };
    static const char *const labels[] = {
        "Events", "Sessions", "Conversation turns", "Inner-state records",
        "Belief keys", "Continuity items", "Event links", "Hypothetical records"
    };
    char *output = NULL;
    size_t length = 0, capacity = 0;
    sqlite3_stmt *st = NULL;
    int64_t counts[sizeof(queries) / sizeof(queries[0])] = {0};
    int rc = SQLITE_OK;

    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db) {
        pthread_mutex_unlock(&log_lock);
        return NULL;
    }

    for (size_t i = 0; i < sizeof(queries) / sizeof(queries[0]); ++i) {
        rc = sqlite3_prepare_v2(log_db, queries[i], -1, &st, NULL);
        if (rc != SQLITE_OK || sqlite3_step(st) != SQLITE_ROW) {
            sqlite3_finalize(st);
            st = NULL;
            pthread_mutex_unlock(&log_lock);
            free(output);
            return NULL;
        }
        counts[i] = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
        st = NULL;
    }

    if (append_text(&output, &length, &capacity,
                    "R2 LIFE LOG STATUS\n"
                    "==================\n"
                    "Current session ID: %" PRId64 "\n",
                    current_session_id) != 0) {
        pthread_mutex_unlock(&log_lock);
        free(output);
        return NULL;
    }
    for (size_t i = 0; i < sizeof(queries) / sizeof(queries[0]); ++i) {
        if (append_text(&output, &length, &capacity,
                        "%s: %" PRId64 "\n", labels[i], counts[i]) != 0) {
            pthread_mutex_unlock(&log_lock);
            free(output);
            return NULL;
        }
    }

    rc = sqlite3_prepare_v2(log_db,
        "SELECT id,utc_time,category,event_type,summary "
        "FROM r2_log_events ORDER BY id DESC LIMIT 1;",
        -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_step(st);

    if (rc == SQLITE_ROW) {
        const char *fields[4];
        if (log_read_text_fields(st, 1, 4, fields) != 0 ||
            append_text(&output, &length, &capacity,
                        "Latest event: #%" PRId64 " at %s (%s/%s)\n"
                        "  %s\n",
                        sqlite3_column_int64(st, 0),
                        fields[0] ? fields[0] : "unknown time",
                        fields[1] ? fields[1] : "unknown",
                        fields[2] ? fields[2] : "unknown",
                        fields[3] ? fields[3] : "") != 0) {
            sqlite3_finalize(st);
            pthread_mutex_unlock(&log_lock);
            free(output);
            return NULL;
        }
    } else if (rc == SQLITE_DONE) {
        if (append_text(&output, &length, &capacity,
                        "Latest event: none\n") != 0) {
            sqlite3_finalize(st);
            pthread_mutex_unlock(&log_lock);
            free(output);
            return NULL;
        }
    } else {
        sqlite3_finalize(st);
        pthread_mutex_unlock(&log_lock);
        free(output);
        return NULL;
    }
    sqlite3_finalize(st);
    pthread_mutex_unlock(&log_lock);
    return output;
}

/* ------------------------------------------------------------
 * SYSTEM SELF-AWARENESS SNAPSHOT
 * ------------------------------------------------------------ */

int r2_log_system_snapshot(const char *reason)
{
    struct utsname uts;
    struct statvfs fs;
    char details[8192];
    char summary[512];
    char hostname[256] = "unavailable";
    const char *os_name = "unavailable";
    const char *kernel = "unavailable";
    const char *machine = "unavailable";
    uint64_t total_ram = 0;
    uint64_t free_ram = 0;
    int64_t system_uptime = -1;
    uint64_t disk_total = 0;
    uint64_t disk_free = 0;
    double load_average[3] = {0.0, 0.0, 0.0};
    int have_load_average = 0;
    int have_uts = 0;
    int have_fs = 0;
    int have_mem = 0;
    int64_t event_id;

    if (uname(&uts) == 0) {
        have_uts = 1;
        os_name = uts.sysname;
        kernel = uts.release;
        machine = uts.machine;
    }

    if (gethostname(hostname, sizeof(hostname) - 1) != 0)
        snprintf(hostname, sizeof(hostname), "unavailable");
    hostname[sizeof(hostname) - 1] = '\0';

#ifdef __linux__
    {
        struct sysinfo info;
        if (sysinfo(&info) == 0) {
            have_mem = 1;
            system_uptime = (int64_t)info.uptime;
            total_ram = (uint64_t)info.totalram * info.mem_unit;
            free_ram = (uint64_t)info.freeram * info.mem_unit;
        }
    }
#endif

    if (getloadavg(load_average, 3) == 3)
        have_load_average = 1;

    if (statvfs(R2_ROOT, &fs) == 0) {
        have_fs = 1;
        disk_total = (uint64_t)fs.f_blocks * fs.f_frsize;
        disk_free = (uint64_t)fs.f_bavail * fs.f_frsize;
    }

    uint64_t elapsed = r2_log_elapsed_ms();
    int summary_len = snprintf(summary, sizeof(summary),
             "R2 system state snapshot%s%s",
             reason && *reason ? ": " : "",
             reason && *reason ? reason : "");

    int details_len = snprintf(details, sizeof(details),
             "hostname=%s\n"
             "os=%s\n"
             "kernel=%s\n"
             "machine=%s\n"
             "process_id=%ld\n"
             "process_elapsed_ms=%" PRIu64 "\n"
             "system_uptime_seconds=%" PRId64 "\n"
             "total_ram_bytes=%" PRIu64 "\n"
             "free_ram_bytes=%" PRIu64 "\n"
             "ram_available=%s\n"
             "load_average_1m=%.2f\n"
             "load_average_5m=%.2f\n"
             "load_average_15m=%.2f\n"
             "load_average_available=%s\n"
             "workspace=%s\n"
             "workspace_disk_total_bytes=%" PRIu64 "\n"
             "workspace_disk_available_bytes=%" PRIu64 "\n"
             "uname_available=%s\n"
             "workspace_statvfs_available=%s\n",
             hostname, os_name, kernel, machine, (long)getpid(),
             elapsed, system_uptime, total_ram, free_ram,
             have_mem ? "yes" : "no",
             load_average[0], load_average[1], load_average[2],
             have_load_average ? "yes" : "no",
             R2_ROOT, disk_total, disk_free,
             have_uts ? "yes" : "no", have_fs ? "yes" : "no");

    if (summary_len < 0 || (size_t)summary_len >= sizeof(summary) ||
        details_len < 0 || (size_t)details_len >= sizeof(details))
        return -1;

    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }

    event_id = log_insert_event_locked(R2_LOG_SYSTEM, "system_snapshot",
                                       summary, details, "system_self_awareness");
    sqlite3_stmt *statement = NULL;
    int rc = event_id > 0 ? sqlite3_prepare_v2(
        log_db,
        "INSERT INTO r2_log_system_snapshots "
        "(event_id, hostname, operating_system, kernel_release, machine, "
        "process_id, process_elapsed_ms, system_uptime_seconds, "
        "total_ram_bytes, free_ram_bytes, workspace_total_bytes, "
        "workspace_free_bytes) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);",
        -1, &statement, NULL
    ) : SQLITE_ERROR;

    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 2, hostname, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 3, os_name, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 4, kernel, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(statement, 5, machine, -1, SQLITE_TRANSIENT);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(statement, 6, (int)getpid());
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(statement, 7, (sqlite3_int64)elapsed);
    if (rc == SQLITE_OK) rc = system_uptime >= 0
        ? sqlite3_bind_int64(statement, 8, system_uptime)
        : sqlite3_bind_null(statement, 8);
    if (rc == SQLITE_OK) rc = have_mem
        ? sqlite3_bind_int64(statement, 9, (sqlite3_int64)total_ram)
        : sqlite3_bind_null(statement, 9);
    if (rc == SQLITE_OK) rc = have_mem
        ? sqlite3_bind_int64(statement, 10, (sqlite3_int64)free_ram)
        : sqlite3_bind_null(statement, 10);
    if (rc == SQLITE_OK) rc = have_fs
        ? sqlite3_bind_int64(statement, 11, (sqlite3_int64)disk_total)
        : sqlite3_bind_null(statement, 11);
    if (rc == SQLITE_OK) rc = have_fs
        ? sqlite3_bind_int64(statement, 12, (sqlite3_int64)disk_free)
        : sqlite3_bind_null(statement, 12);
    if (rc == SQLITE_OK) rc = sqlite3_step(statement);

    int saved = rc == SQLITE_DONE && sqlite3_changes(log_db) == 1;
    sqlite3_finalize(statement);
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);
    return result;
}

/* ------------------------------------------------------------
 * SEARCH / RECENT HISTORY
 * ------------------------------------------------------------ */

static int normalize_limit(int limit)
{
    if (limit <= 0)
        return R2_LOG_DEFAULT_LIMIT;
    if (limit > R2_LOG_MAX_LIMIT)
        return R2_LOG_MAX_LIMIT;
    return limit;
}

static int event_id_seen(const int64_t *ids, size_t count, int64_t id)
{
    for (size_t i = 0; i < count; ++i)
        if (ids[i] == id) return 1;
    return 0;
}

static int log_record_span(R2LogRecordBatch *batch, int64_t id,
                             size_t start, size_t end,
                             size_t details_offset, size_t details_length)
{
    if (!batch) return 0;
    if (end < start || batch->count >= SIZE_MAX / sizeof(*batch->records)) return -1;
    R2LogRecordSpan *grown = realloc(batch->records,
                                    (batch->count + 1) * sizeof(*grown));
    if (!grown) return -1;
    batch->records = grown;
    batch->records[batch->count++] = (R2LogRecordSpan){id, start, end - start,
                                                          details_offset, details_length};
    return 0;
}

/* Retain the original pair whenever a selected event has a legacy preview. */
static int append_archived_conversation(sqlite3_stmt *archive, int64_t event_id,
                                        const char *details, int model_turn, char **out,
                                        size_t *length, size_t *capacity)
{
    int rc = sqlite3_reset(archive);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(archive, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(archive);
    if (rc == SQLITE_DONE) return 0;
    if (rc != SQLITE_ROW) return -1;
    const char *fields[2] = {NULL, NULL};
    char *owned[2] = {NULL, NULL};
    int result = LOG_TEXT_ERROR;
    for (int i = 0; i < 2; ++i) {
        const unsigned char *value = sqlite3_column_text(archive, i);
        size_t bytes = (size_t)sqlite3_column_bytes(archive, i);
        /* The terminal can render raw bytes for inspection. Model recall
           must not present a malformed turn as dialogue, even in hex. */
        if (model_turn && value &&
            (memchr(value, 0, bytes) || !r2_input_is_utf8((const char *)value))) {
            result = LOG_TEXT_UNREPRESENTABLE;
            break;
        }
        fields[i] = r2_log_render_archive_text(value, bytes, &owned[i]);
        if (!fields[i]) break;
    }
    if (fields[0] && fields[1]) {
        if (!owned[0] && !owned[1] &&
            r2_log_details_include_conversation(details, fields[0], fields[1]))
            result = 0;
        else
            result = append_text(out, length, capacity,
                "  %s [%" PRId64 "] (historical dialogue):\n"
                "    Original user message: %s\n"
                "    Original R2 response: %s\n",
                sqlite3_column_int(archive, 2) ? "Accepted pending conversation" : "Archived conversation",
                event_id, fields[0], fields[1]);
    }
    free(owned[0]);
    free(owned[1]);
    return result;
}

/* Startup registration and failed model requests describe the runtime,
 * rather than experiences. Imagination used its module as the origin. */
#define LOG_CONVERSATIONAL_EVENT(prefix) \
    "NOT (COALESCE(" prefix "source,'')='r2_init' AND " \
    "COALESCE(" prefix "category,'') IN ('continuity','lifecycle','system')) " \
    "AND NOT (COALESCE(" prefix "source,'')='Imagination.c' AND " \
    "COALESCE(" prefix "category,'')='continuity' AND " \
    "COALESCE(" prefix "event_type,'')='continuity_updated') " \
    "AND NOT (COALESCE(" prefix "source,'')='Log.c' AND " \
    "COALESCE(" prefix "category,'')='lifecycle' AND " \
    "COALESCE(" prefix "event_type,'')='life_log_initialized') " \
    "AND NOT (COALESCE(" prefix "source,'')='life_log_first_initialized' AND " \
    "COALESCE(" prefix "category,'')='milestone') " \
    "AND COALESCE(" prefix "event_type,'') NOT IN ('ollama_transport_failure','ollama_http_failure')"

typedef enum {
    LOG_QUERY_OPERATIONAL,
    LOG_QUERY_CONVERSATIONAL,
    LOG_QUERY_RECENT_EXPERIENCES,
} LogQueryKind;

/* Called only while the parent SELECT still holds its read snapshot and
 * log_lock is owned. Observe the exact emitted native identity, never the
 * SQL lookahead, excluded row, or a guessed record from rendered prose. */
static void log_observe_selected_cue(sqlite3 *connection, const R2LogRecordBatch *batch,
    const R2EvidenceGeneration *generation, size_t limit,
    R2LogCueObserver observe, void *context, int64_t id)
{
    if (!observe || !batch || !batch->count || batch->count > limit ||
        !r2_evidence_generation_valid(generation) || id <= 0) return;
    R2EvidencePage p = {0};
    if (!r2_evidence_read_snapshot_sqlite(connection, R2_EVIDENCE_LIFE_LOG, id-1, id, 1, &p) &&
        p.count == 1 && p.records && !p.has_more && p.next_after_id == id &&
        p.records[0].id == id && r2_evidence_record_valid(&p.records[0]))
        observe(context, batch->count-1, generation, &p.records[0]);
    r2_evidence_release(&p);
}

/* Structured retrieval can report a row-level omission. SQLite conversion
 * failures still fail the query because the original bytes were never read. */
static LogTextResult log_search_text_fields(sqlite3_stmt *st, int first, int count,
                                           const char **fields, int structured)
{
    LogTextResult result = log_read_text_fields(st, first, count, fields);
    if (result == LOG_TEXT_OK && structured)
        for (int i = 0; i < count; ++i)
            if (fields[i] && !r2_input_is_utf8(fields[i]))
                return LOG_TEXT_UNREPRESENTABLE;
    return result;
}

static char *query_events(const char *query, int limit, R2LogRecordBatch *batch,
                          LogQueryKind kind, const int64_t *selected_ids, size_t selected_count,
                          int earlier, int model_recall, R2EvidenceGeneration *generation, size_t observe_limit,
                          R2LogCueObserver observe, void *context)
{
    sqlite3_stmt *statement = NULL;
    sqlite3_stmt *link_statement = NULL;
    sqlite3_stmt *archive = NULL;
    char *output = NULL;
    size_t length = 0;
    size_t capacity = 0;
    int64_t seen_ids[512];
    size_t seen_count = 0;
    int linked_total = 0;
    int rc;

    limit = normalize_limit(limit);
    /* Structured retrieval needs one extra row to distinguish an exact fit
       from a bounded result. The probe is never copied into the batch. */
    /* A foreground cue may overlap every earlier cue. Scan past retained
       IDs to the next new direct match or the one-row completeness probe.
       The original SQL limit remains in force for legacy callers. */
    /* Allow up to one additional page of unreadable direct rows. The
       C-side probes still bound output when earlier cues excluded IDs. */
    int query_limit = selected_count ? -1 : limit + (batch ? limit + 1 : 0);
    int selected_events = 0;
    int unreadable_events = 0;
    int conversational = kind != LOG_QUERY_OPERATIONAL;
    int generation_read = 0;
    if (generation) *generation = (R2EvidenceGeneration){0};

    pthread_mutex_lock(&log_lock);

    if (!log_initialized || !log_db) {
        pthread_mutex_unlock(&log_lock);
        return NULL;
    }

    const char *sql_recent =
        "SELECT id, utc_time, local_time, category, event_type, summary, "
        "details, source, memory_saved FROM r2_log_events "
        "ORDER BY id DESC LIMIT ?;";

    /* These records come from actions and captured observations. The
       producer still supplies the source and any limits on its observation. */
    const char *sql_recent_experiences =
        "SELECT id, utc_time, local_time, category, event_type, summary, "
        "details, source, memory_saved FROM r2_log_events WHERE "
        "(category='world' AND (source='world' OR "
        "(source='Reality.c' AND event_type IN ('object_added','object_moved','object_removed',"
        "'fridge_item_taken','fridge_item_stored','fridge_food_consumed','food_consumed',"
        "'sleep_completed','purchase','tv_power','tv_source_selected','tv_rf_tuned',"
        "'tv_device_connected','tv_device_disconnected','vcr_tape_inserted','vcr_tape_ejected',"
        "'vcr_transport_changed')))) "
        "OR (category='media' AND event_type IN ('activity_ended','virtual_game_event')) "
        "OR (category='sensory' AND event_type IN ('visual_experience','speech_transcribed')) "
        "ORDER BY id DESC LIMIT ?;";

#define LOG_TOPIC_SEARCH \
        "SELECT id, utc_time, local_time, category, event_type, summary, " \
        "details, source, memory_saved FROM r2_log_events " \
        "WHERE (?3=0 OR (" LOG_CONVERSATIONAL_EVENT("") ")) AND (" \
        "instr(lower(summary),lower(?1))>0 OR " \
        "CASE WHEN r2_text_candidate(details,?1) THEN instr(lower(details),lower(?1))>0 ELSE 0 END " \
        "OR instr(lower(event_type),lower(?1))>0 OR instr(lower(category),lower(?1))>0 " \
        "OR instr(lower(source),lower(?1))>0 " \
        "OR EXISTS (SELECT 1 FROM r2_log_conversations c WHERE c.event_id=r2_log_events.id " \
        "AND (CASE WHEN r2_text_candidate(c.user_text,?1) THEN instr(lower(c.user_text),lower(?1))>0 ELSE 0 END " \
        "OR CASE WHEN r2_text_candidate(c.assistant_text,?1) THEN instr(lower(c.assistant_text),lower(?1))>0 ELSE 0 END))) "
    const char *sql_search = earlier ? LOG_TOPIC_SEARCH "ORDER BY id ASC LIMIT ?2;" :
        LOG_TOPIC_SEARCH "ORDER BY id DESC LIMIT ?2;";
#undef LOG_TOPIC_SEARCH

    const char *sql = query ? sql_search : sql_recent;
    if (kind == LOG_QUERY_RECENT_EXPERIENCES) sql = sql_recent_experiences;
    rc = sqlite3_prepare_v2(log_db, sql, -1, &statement, NULL);

    if (rc != SQLITE_OK) {
        sqlite3_finalize(statement);
        pthread_mutex_unlock(&log_lock);
        return NULL;
    }

    if (query) {
        rc = sqlite3_bind_text64(statement, 1, query, strlen(query), SQLITE_TRANSIENT, SQLITE_UTF8);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(statement, 2, query_limit);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int(statement, 3, conversational);
    } else {
        rc = sqlite3_bind_int(statement, 1, query_limit);
    }
    if (rc == SQLITE_OK) {
        /* Same authority as r2_log_conversation_before: an accepted pending
           pair is available to recall before the secondary archive commits. */
        const char *dialogue_sql = model_recall
            ? "SELECT user_text,assistant_text,1 FROM r2_log_pending_conversations WHERE event_id=?1 "
              "UNION ALL SELECT user_text,assistant_text,0 FROM r2_log_conversations WHERE event_id=?1 "
              "AND NOT EXISTS (SELECT 1 FROM r2_log_pending_conversations WHERE event_id=?1);"
            : "SELECT user_text,assistant_text,0 FROM r2_log_conversations WHERE event_id=?1;";
        rc = sqlite3_prepare_v2(log_db, dialogue_sql, -1, &archive, NULL);
    }
    if (rc != SQLITE_OK) {
        sqlite3_finalize(archive);
        sqlite3_finalize(statement);
        pthread_mutex_unlock(&log_lock);
        return NULL;
    }

    if (query && !earlier) {
        const char *sql_links =
            "SELECT l.relationship, l.notes, e.id, e.category, e.event_type, "
            "e.summary, e.details, e.source, e.utc_time, e.local_time, "
            "l.from_event_id, l.to_event_id "
            "FROM r2_log_links l JOIN r2_log_events e ON e.id = "
            "CASE WHEN l.from_event_id = ?1 THEN l.to_event_id ELSE l.from_event_id END "
            "WHERE (l.from_event_id = ?1 OR l.to_event_id = ?1) "
            "AND (?2=0 OR (" LOG_CONVERSATIONAL_EVENT("e.") ")) "
            "ORDER BY l.id DESC LIMIT ?3;";
        rc = sqlite3_prepare_v2(log_db, sql_links, -1, &link_statement, NULL);
        if (rc != SQLITE_OK) {
            sqlite3_finalize(statement);
            sqlite3_finalize(link_statement);
            sqlite3_finalize(archive);
            pthread_mutex_unlock(&log_lock);
            return NULL;
        }
    }

    output = malloc(4096);
    if (!output) {
        sqlite3_finalize(statement);
        sqlite3_finalize(link_statement);
        sqlite3_finalize(archive);
        pthread_mutex_unlock(&log_lock);
        return NULL;
    }

    output[0] = '\0';
    capacity = 4096;

    while ((rc = sqlite3_step(statement)) == SQLITE_ROW) {
        /* The stepped parent SELECT retains its native SQLite snapshot.
           Pin identity here, not in an independent read before/after
           topic selection. Linked rows use this same connection. */
        if (generation && !generation_read) {
            generation_read = 1;
            (void)r2_evidence_generation_read(log_db, generation);
        }
        int64_t id = sqlite3_column_int64(statement, 0);
        int previously_selected = event_id_seen(selected_ids, selected_count, id);
        if (!previously_selected && batch && selected_events == limit) {
            batch->incomplete = 1;
            rc = SQLITE_DONE; /* The extra new row was a probe, not a returned record. */
            break;
        }
        if (previously_selected && !link_statement) continue;
        const char *fields[7];
        LogTextResult text = log_search_text_fields(statement, 1, 7, fields, batch != NULL);
        if (text == LOG_TEXT_UNREPRESENTABLE && batch) {
            batch->incomplete = 1;
            if (++unreadable_events > limit) {
                rc = SQLITE_DONE;
                break;
            }
            continue;
        }
        if (text != LOG_TEXT_OK) break;
        if (!previously_selected) ++selected_events;
        /* A retained event can still be a relationship seed on this cue,
           particularly if it was reached as a linked event on an earlier cue. */
        int base_already_seen = previously_selected ||
            (query && event_id_seen(seen_ids, seen_count, id));
        int memory_saved = sqlite3_column_int(statement, 8);

        if (!base_already_seen) {
        size_t record_start = length;
        if (append_text(&output, &length, &capacity,
                        "[%" PRId64 "] %s | %s | %s/%s\n"
                        "  Summary: %s\n"
                        "  Source: %s%s\n",
                        id,
                        fields[0] ? fields[0] : "unknown UTC time",
                        fields[1] ? fields[1] : "unknown local time",
                        fields[2] ? fields[2] : "unknown",
                        fields[3] ? fields[3] : "unknown",
                        fields[4] ? fields[4] : "",
                        fields[6] ? fields[6] : "unspecified",
                        conversational ? "" :
                            memory_saved ? " | Memory indexed: yes" : " | Memory indexed: no") != 0) {
            free(output);
            output = NULL;
            break;
        }

        size_t details_offset = 0, details_length = 0;
        if (fields[5] && *fields[5]) {
            details_offset = length + sizeof("  Details: ") - 1;
            details_length = strlen(fields[5]);
            if (append_text(&output, &length, &capacity,
                            "  Details: %s\n", fields[5]) != 0) {
                free(output);
                output = NULL;
                break;
            }
        }

        int archive_result = append_archived_conversation(archive, id, fields[5],
            model_recall && fields[3] && !strcmp(fields[3], "conversation_turn"), &output, &length, &capacity);
        if (archive_result == LOG_TEXT_UNREPRESENTABLE) {
            length = record_start;
            output[length] = '\0';
            --selected_events;
            batch->incomplete = 1;
            if (++unreadable_events > limit) {
                rc = SQLITE_DONE;
                break;
            }
            continue;
        }
        if (archive_result != LOG_TEXT_OK ||
            append_text(&output, &length, &capacity, "\n") != 0) {
            free(output);
            output = NULL;
            break;
        }

        if (log_record_span(batch, id, record_start, length, details_offset, details_length) != 0) {
            free(output); output = NULL; break;
        }
        if (query && seen_count < sizeof(seen_ids) / sizeof(seen_ids[0]))
            seen_ids[seen_count++] = id;
        log_observe_selected_cue(log_db,batch,generation,observe_limit,observe,context,id);
        }

        if (query && link_statement && (linked_total < 8 || batch)) {
            sqlite3_reset(link_statement);
            sqlite3_clear_bindings(link_statement);
            int link_bind_rc = sqlite3_bind_int64(link_statement, 1, id);
            if (link_bind_rc == SQLITE_OK)
                link_bind_rc = sqlite3_bind_int(link_statement, 2, conversational);
            if (link_bind_rc == SQLITE_OK)
                link_bind_rc = sqlite3_bind_int(link_statement, 3, selected_count ? -1 : 5);
            if (link_bind_rc != SQLITE_OK) {
                free(output);
                output = NULL;
                break;
            }

            int link_rc = SQLITE_OK;
            int links_for_event = 0;
            int examined_links = 0;
            while ((link_rc = sqlite3_step(link_statement)) == SQLITE_ROW) {
                int64_t linked_id = sqlite3_column_int64(link_statement, 2);
                /* Previously returned endpoints do not consume this cue's
                   link scan or output quota, even across multiple edges. */
                if (event_id_seen(selected_ids, selected_count, linked_id))
                    continue;
                if (++examined_links > 4) {
                    if (batch) batch->incomplete = 1;
                    link_rc = SQLITE_DONE; /* Probe beyond the link scan bound. */
                    break;
                }
                if (linked_id == id || event_id_seen(seen_ids, seen_count, linked_id))
                    continue;
                if (linked_total >= 8 || links_for_event >= 2) {
                    if (batch) batch->incomplete = 1;
                    continue;
                }
                const char *edge[2], *linked_fields[7];
                LogTextResult linked_text = log_search_text_fields(link_statement, 0, 2, edge, batch != NULL);
                if (linked_text == LOG_TEXT_OK)
                    linked_text = log_search_text_fields(link_statement, 3, 7, linked_fields, batch != NULL);
                if (linked_text == LOG_TEXT_UNREPRESENTABLE && batch) {
                    batch->incomplete = 1;
                    continue;
                }
                if (linked_text != LOG_TEXT_OK) break;
                size_t record_start = length;

                if (append_text(&output, &length, &capacity,
                                "  Linked event [%" PRId64 "] via %s | %s/%s\n"
                                "    Summary: %s\n"
                                "    Source: %s\n"
                                "    Recorded: %s | %s\n",
                                linked_id,
                                edge[0] ? edge[0] : "related",
                                linked_fields[0] ? linked_fields[0] : "unknown",
                                linked_fields[1] ? linked_fields[1] : "unknown",
                                linked_fields[2] ? linked_fields[2] : "",
                                linked_fields[4] ? linked_fields[4] : "unspecified",
                                valid_text(linked_fields[5]) ? linked_fields[5] : "unknown UTC time",
                                valid_text(linked_fields[6]) ? linked_fields[6] : "unknown local time") != 0) {
                    free(output);
                    output = NULL;
                    break;
                }
                /* Structured linked records can be admitted independently
                   of their seed. Preserve the stored direction on the row
                   itself; do not infer it from the surrounding prose. */
                if (batch && append_text(&output, &length, &capacity,
                        "    Relationship: event [%" PRId64 "] -> event [%" PRId64 "]\n",
                        (int64_t)sqlite3_column_int64(link_statement, 10),
                        (int64_t)sqlite3_column_int64(link_statement, 11)) != 0) {
                    free(output);
                    output = NULL;
                    break;
                }
                if (edge[1] && *edge[1] &&
                    append_text(&output, &length, &capacity,
                                "    Link notes: %s\n", edge[1]) != 0) {
                    free(output);
                    output = NULL;
                    break;
                }
                size_t details_offset = 0, details_length = 0;
                if (linked_fields[3] && *linked_fields[3]) {
                    details_offset = length + sizeof("    Details: ") - 1;
                    details_length = strlen(linked_fields[3]);
                    if (append_text(&output, &length, &capacity,
                                    "    Details: %s\n", linked_fields[3]) != 0) {
                        free(output);
                        output = NULL;
                        break;
                    }
                }
                int archive_result = append_archived_conversation(archive, linked_id, linked_fields[3],
                    model_recall && linked_fields[1] && !strcmp(linked_fields[1], "conversation_turn"),
                    &output, &length, &capacity);
                if (archive_result == LOG_TEXT_UNREPRESENTABLE) {
                    length = record_start;
                    output[length] = '\0';
                    batch->incomplete = 1;
                    continue;
                }
                if (archive_result != LOG_TEXT_OK ||
                    append_text(&output, &length, &capacity, "\n") != 0) {
                    free(output);
                    output = NULL;
                    break;
                }
                if (log_record_span(batch, linked_id, record_start, length, details_offset, details_length) != 0) {
                    free(output); output = NULL; break;
                }
                if (seen_count < sizeof(seen_ids) / sizeof(seen_ids[0]))
                    seen_ids[seen_count++] = linked_id;
                log_observe_selected_cue(log_db,batch,generation,observe_limit,observe,context,linked_id);
                ++linked_total;
                ++links_for_event;
            }
            if (!output) break;
            if (link_rc != SQLITE_DONE) {
                free(output);
                output = NULL;
                break;
            }
        }
    }

    if (rc != SQLITE_DONE) {
        free(output);
        output = NULL;
    }

    if (output && length == 0) {
        const char *empty = batch && batch->incomplete
            ? "No complete Life Log records selected.\n"
            : selected_count ? "No additional Life Log records selected for that search.\n"
            : query ? "No Life Log events matched that search.\n"
                    : "The Life Log contains no events yet.\n";
        snprintf(output, capacity, "%s", empty);
    }
    sqlite3_finalize(statement);
    sqlite3_finalize(link_statement);
    sqlite3_finalize(archive);
    pthread_mutex_unlock(&log_lock);
    return output;
}

char *r2_log_recent(int limit)
{
    return query_events(NULL, limit, NULL, LOG_QUERY_OPERATIONAL, NULL, 0, 0, 0, NULL, 0, NULL, NULL);
}

char *r2_log_search(const char *query, int limit)
{
    if (!valid_text(query))
        return r2_log_recent(limit);

    return query_events(query, limit, NULL, LOG_QUERY_OPERATIONAL, NULL, 0, 0, 0, NULL, 0, NULL, NULL);
}

static int search_record_batch(const char *query, int limit, R2LogRecordBatch *batch,
                               LogQueryKind kind)
{
    if (!batch) { errno = EINVAL; return -1; }
    memset(batch, 0, sizeof(*batch));
    batch->text = query_events(valid_text(query) ? query : NULL, limit, batch, kind, NULL, 0, 0,
        kind == LOG_QUERY_CONVERSATIONAL, NULL, 0, NULL, NULL);
    if (!batch->text) { r2_log_release_records(batch); return -1; }
    return 0;
}

int r2_log_search_records(const char *query, int limit, R2LogRecordBatch *batch)
{
    return search_record_batch(query, limit, batch, LOG_QUERY_OPERATIONAL);
}

int r2_log_search_conversation_records(const char *query, int limit, R2LogRecordBatch *batch)
{
    return search_record_batch(query, limit, batch, LOG_QUERY_CONVERSATIONAL);
}

static int search_additional_records_observed(const char *query, int limit, int include_operational,
    const int64_t *selected_ids, size_t selected_count, R2LogRecordBatch *batch, int earlier,
    R2EvidenceGeneration *generation, size_t observe_limit,
    R2LogCueObserver observe, void *context)
{
    if (generation) *generation = (R2EvidenceGeneration){0};
    if (!batch) { errno = EINVAL; return -1; }
    memset(batch, 0, sizeof(*batch));
    if (!valid_text(query) || (selected_count && !selected_ids)) {
        errno = EINVAL;
        return -1;
    }
    batch->text = query_events(query, limit, batch,
        include_operational ? LOG_QUERY_OPERATIONAL : LOG_QUERY_CONVERSATIONAL,
        selected_ids, selected_count, earlier, 1, generation, observe_limit, observe, context);
    if (!batch->text) {
        if (generation) *generation = (R2EvidenceGeneration){0};
        r2_log_release_records(batch);
        return -1;
    }
    return 0;
}

int r2_log_search_additional_records_observed(const char *query, int limit, int include_operational,
    const int64_t *selected_ids, size_t selected_count, R2LogRecordBatch *batch,
    R2EvidenceGeneration *generation, size_t observe_limit,
    R2LogCueObserver observe, void *context)
{
    return search_additional_records_observed(query,limit,include_operational,selected_ids,selected_count,
        batch,0,generation,observe_limit,observe,context);
}

int r2_log_search_earlier_record_observed(const char *query, int include_operational,
    const int64_t *selected_ids, size_t selected_count, R2LogRecordBatch *batch,
    R2EvidenceGeneration *generation, R2LogCueObserver observe, void *context)
{
    return search_additional_records_observed(query,1,include_operational,selected_ids,selected_count,
        batch,1,generation,1,observe,context);
}

int r2_log_search_additional_records_scoped(const char *query, int limit, int include_operational,
    const int64_t *selected_ids, size_t selected_count, R2LogRecordBatch *batch,
    R2EvidenceGeneration *generation)
{
    return r2_log_search_additional_records_observed(query,limit,include_operational,
        selected_ids,selected_count,batch,generation,0,NULL,NULL);
}

int r2_log_search_additional_records(const char *query, int limit, int include_operational,
    const int64_t *selected_ids, size_t selected_count, R2LogRecordBatch *batch)
{
    return r2_log_search_additional_records_scoped(query, limit, include_operational,
        selected_ids, selected_count, batch, NULL);
}

int r2_log_recent_experiences(int limit, R2LogRecordBatch *batch)
{
    return search_record_batch(NULL, limit, batch, LOG_QUERY_RECENT_EXPERIENCES);
}

/* The same owner lock covers the full SQLite statement snapshot. */
int r2_log_evidence_enroll(R2EvidenceGeneration *out)
{
    pthread_mutex_lock(&log_lock);
    int rc = r2_evidence_generation_ensure(log_initialized ? log_db : NULL,out);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_evidence_scoped_page(int64_t after, int64_t through,
                                  size_t limit, R2EvidenceScopedPage *out)
{
    pthread_mutex_lock(&log_lock);
    int rc = r2_evidence_read_scoped_sqlite(log_initialized ? log_db : NULL,R2_EVIDENCE_LIFE_LOG,
                                            after,through,limit,out);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_evidence_scoped_page_with_limit(int64_t after, int64_t through,
                                          size_t limit, R2EvidenceScopedPage *out)
{
    pthread_mutex_lock(&log_lock);
    int rc = r2_evidence_read_scoped_detail_sqlite(log_initialized ? log_db : NULL,
        R2_EVIDENCE_LIFE_LOG,after,through,limit,1,out);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_turn_discovery_page(int64_t after,int64_t through,
                               size_t limit,R2EvidenceScopedPage *out)
{
    pthread_mutex_lock(&log_lock);
    int rc=r2_evidence_read_turn_discovery_sqlite(log_initialized ? log_db : NULL,
        after,through,limit,out);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_evidence_page(int64_t after_id, int64_t through_id,
                         size_t limit, R2EvidencePage *page)
{
    pthread_mutex_lock(&log_lock);
    int rc = r2_evidence_read_sqlite(log_initialized ? log_db : NULL,
        R2_EVIDENCE_LIFE_LOG, after_id, through_id, limit, page);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_evidence_get(int64_t id, R2EvidencePage *page)
{
    if (id <= 0) {
        if (page) *page = (R2EvidencePage){0};
        return -1;
    }
    return r2_log_evidence_page(id - 1, id, 1, page);
}

int r2_log_link_evidence_scoped_page(int64_t after, int64_t through,
                                  size_t limit, R2EvidenceScopedPage *out)
{
    pthread_mutex_lock(&log_lock);
    int rc = r2_evidence_read_scoped_sqlite(log_initialized ? log_db : NULL,R2_EVIDENCE_LIFE_LINK,
                                            after,through,limit,out);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_relation_evidence_bundle(int64_t edge_id,R2EvidenceRelationBundle *out)
{
    pthread_mutex_lock(&log_lock);
    int rc = r2_evidence_read_relation_bundle_sqlite(log_initialized ? log_db : NULL,edge_id,out);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_relation_evidence_next(int64_t after,int64_t through,R2EvidenceRelationBundle *out)
{
    pthread_mutex_lock(&log_lock);
    int rc = r2_evidence_read_relation_next_sqlite(log_initialized ? log_db : NULL,after,through,out);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_evidence_bounds(R2EvidenceOwner owner,R2EvidenceBounds *out)
{
    pthread_mutex_lock(&log_lock);
    int rc = r2_evidence_read_bounds_sqlite(log_initialized ? log_db : NULL,owner,out);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_activity_evidence_next(int64_t after,int64_t through,R2EvidenceActivityBundle *out)
{
    pthread_mutex_lock(&log_lock);
    int rc = r2_evidence_read_activity_next_sqlite(log_initialized ? log_db : NULL,
                                                   after,through,out);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_activity_evidence_bundle(int64_t session_id,R2EvidenceActivityBundle *out)
{
    pthread_mutex_lock(&log_lock);
    int rc = r2_evidence_read_activity_bundle_sqlite(log_initialized ? log_db : NULL,
                                                     session_id,out);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_activity_evidence_scoped_page(int64_t after, int64_t through,
                                        size_t limit, R2EvidenceScopedPage *out)
{
    pthread_mutex_lock(&log_lock);
    int rc = r2_evidence_read_scoped_sqlite(log_initialized ? log_db : NULL,
                                            R2_EVIDENCE_ACTIVITY, after,through,limit,out);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_link_evidence_page(int64_t after_id, int64_t through_id,
                            size_t limit, R2EvidencePage *page)
{
    pthread_mutex_lock(&log_lock);
    int rc = r2_evidence_read_sqlite(log_initialized ? log_db : NULL,
        R2_EVIDENCE_LIFE_LINK, after_id, through_id, limit, page);
    pthread_mutex_unlock(&log_lock);
    return rc;
}

int r2_log_link_evidence_get(int64_t id, R2EvidencePage *page)
{
    if (id <= 0) {
        if (page) *page = (R2EvidencePage){0};
        return -1;
    }
    return r2_log_link_evidence_page(id - 1, id, 1, page);
}

void r2_log_release_records(R2LogRecordBatch *batch)
{
    if (!batch) return;
    free(batch->text);
    free(batch->records);
    memset(batch, 0, sizeof(*batch));
}

/* Only a committed activity start/end pair with a known checkpoint can
 * anchor these records. The outcome remains an explicit assessment. */
#define LOG_ACTIVITY_EVIDENCE \
    " FROM r2_log_activity_sessions a " \
    "JOIN r2_log_events b ON b.id=a.start_event_id AND b.category='media' " \
    "AND b.event_type='activity_started' AND b.source=a.activity_key " \
    "JOIN r2_log_events e ON e.id=a.end_event_id AND e.category='media' " \
    "AND e.event_type='activity_ended' AND e.source=a.activity_key "
#define LOG_ACTIVITY_CHECKPOINT_CANDIDATE \
    "a.status='ended' AND b.id<e.id AND a.last_verified_state IS NOT NULL " \
    "AND (typeof(a.last_verified_state)<>'text' OR instr(a.last_verified_state,char(0))>0 " \
    "OR (length(trim(a.last_verified_state))>0 " \
    "AND lower(trim(a.last_verified_state)) NOT IN ('unknown','unavailable','unverified'))) " \
    "AND (SELECT COUNT(*) FROM r2_log_activity_sessions exact WHERE exact.end_event_id=e.id)=1"
#define LOG_VERIFIED_ACTIVITY \
    LOG_ACTIVITY_CHECKPOINT_CANDIDATE " AND r2_evidence_text_valid(a.last_verified_state)"

static int cognitive_label(const char *text)
{
    return valid_text(text) && text[strspn(text, " ")] && strlen(text) <= 128 && !strpbrk(text, "\r\n\t") &&
           r2_input_is_utf8(text);
}

/* Statements used here either insert one verified row, or leave the
 * original intact. The readback also covers an idempotent retry. */
static int write_cognitive_record(const char *sql, const char *receipt, int64_t event,
                                  const char *first, const char *second, int outcome)
{
    pthread_mutex_lock(&log_lock);
    if (!log_initialized || !log_db || exec_sql("BEGIN IMMEDIATE;") != 0) {
        pthread_mutex_unlock(&log_lock);
        return -1;
    }
    const char *statements[] = {sql, receipt};
    int saved = 1;
    for (size_t i = 0; saved && i < sizeof(statements) / sizeof(statements[0]); ++i) {
        sqlite3_stmt *st = NULL;
        int rc = sqlite3_prepare_v2(log_db, statements[i], -1, &st, NULL);
        if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, event);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 2, first);
        if (rc == SQLITE_OK) rc = bind_optional_text(st, 3, second);
        if (rc == SQLITE_OK && sqlite3_bind_parameter_count(st) == 4)
            rc = sqlite3_bind_int(st, 4, outcome);
        if (rc == SQLITE_OK) rc = sqlite3_step(st);
        saved = i == 0 ? rc == SQLITE_DONE : rc == SQLITE_ROW && sqlite3_step(st) == SQLITE_DONE;
        if (sqlite3_finalize(st) != SQLITE_OK) saved = 0;
    }
    int result = log_finish_write(saved);
    pthread_mutex_unlock(&log_lock);
    return result;
}

int r2_log_record_trial(int64_t end_event, const char *scope, const char *choice, int outcome)
{
    if (end_event <= 0 || !cognitive_label(scope) || !cognitive_label(choice) ||
        outcome < -1 || outcome > 1) return -1;
    return write_cognitive_record(
        "INSERT INTO r2_log_learning_trials(event_id,scope,choice,outcome) "
        "SELECT e.id,?2,?3,?4" LOG_ACTIVITY_EVIDENCE
        "WHERE e.id=?1 AND " LOG_VERIFIED_ACTIVITY " ON CONFLICT(event_id) DO NOTHING;",
        "SELECT 1" LOG_ACTIVITY_EVIDENCE
        "JOIN r2_log_learning_trials t ON t.event_id=e.id WHERE e.id=?1 "
        "AND t.scope=?2 AND t.choice=?3 AND t.outcome=?4 AND " LOG_VERIFIED_ACTIVITY ";",
        end_event, scope, choice, outcome);
}

int r2_log_pause_intention(const char *key, int64_t end_event, const char *condition_type)
{
    if (end_event <= 0 || !cognitive_label(key) || !cognitive_label(condition_type))
        return -1;
    return write_cognitive_record(
        "INSERT INTO r2_log_intention_checkpoints(item_key,checkpoint_event_id,condition_type,status) "
        "SELECT ?2,e.id,?3,'paused'" LOG_ACTIVITY_EVIDENCE
        "WHERE e.id=?1 AND " LOG_VERIFIED_ACTIVITY " "
        "ON CONFLICT(item_key) DO UPDATE SET checkpoint_event_id=excluded.checkpoint_event_id,"
        "condition_type=excluded.condition_type,status='paused' "
        "WHERE excluded.checkpoint_event_id>r2_log_intention_checkpoints.checkpoint_event_id;",
        "SELECT 1" LOG_ACTIVITY_EVIDENCE
        "JOIN r2_log_intention_checkpoints i ON i.checkpoint_event_id=e.id WHERE e.id=?1 "
        "AND i.item_key=?2 AND i.condition_type=?3 AND i.status='paused' AND " LOG_VERIFIED_ACTIVITY ";",
        end_event, key, condition_type, 0);
}

int r2_log_close_intention(const char *key, const char *status)
{
    if (!cognitive_label(key) || !status ||
        (strcmp(status, "cancelled") && strcmp(status, "completed"))) return -1;
    return write_cognitive_record(
        "UPDATE r2_log_intention_checkpoints SET status=?3 WHERE ?1=0 AND item_key=?2 "
        "AND status='paused';",
        "SELECT 1 FROM r2_log_intention_checkpoints WHERE ?1=0 AND item_key=?2 AND status=?3;",
        0, key, status, 0);
}

/* Query results are derived from stable source IDs; none overwrites the
 * evidence or makes a repeated query a new observation. */
static char *read_cognitive_records(const char *sql, const char *cue, const char *qualifier,
                                    size_t limit, int *incomplete)
{
    if (incomplete) *incomplete = 0;
    pthread_mutex_lock(&log_lock);
    sqlite3_stmt *st = NULL;
    int rc = log_initialized && log_db ? sqlite3_prepare_v2(log_db, sql, -1, &st, NULL) : SQLITE_MISUSE;
    if (rc == SQLITE_OK) rc = bind_optional_text(st, 1, cue);
    if (rc == SQLITE_OK && sqlite3_bind_parameter_count(st) == 2)
        rc = bind_optional_text(st, 2, qualifier);
    char *text = malloc(1);
    size_t length = 0, capacity = 1;
    if (text) text[0] = '\0';
    if (rc == SQLITE_OK && text) {
        size_t count = 0;
        while (count < limit && (rc = sqlite3_step(st)) == SQLITE_ROW) {
            const char *row;
            if (log_read_text_fields(st, 0, 1, &row) != 0 || !row || !r2_input_is_utf8(row)) {
                if (!incomplete || sqlite3_errcode(log_db) == SQLITE_NOMEM) break;
                *incomplete = 1;
                continue;
            }
            if (sqlite3_column_count(st) == 2 && sqlite3_column_int(st, 1)) {
                if (!incomplete) break;
                *incomplete = 1;
            }
            if (append_text(&text, &length, &capacity, "%s", row) != 0) break;
            ++count;
        }
        if (count == limit) {
            rc = incomplete ? sqlite3_step(st) : SQLITE_DONE;
            if (rc == SQLITE_ROW) {
                *incomplete = 1;
                rc = SQLITE_DONE;
            }
        }
    }
    if (sqlite3_finalize(st) != SQLITE_OK) rc = SQLITE_ERROR;
    pthread_mutex_unlock(&log_lock);
    if (rc == SQLITE_DONE) return text;
    free(text);
    return NULL;
}

static char *read_lesson(const char *scope, const char *mentioned, int *incomplete)
{
    return read_cognitive_records(
        "WITH verified AS (SELECT t.scope,t.choice,t.outcome,e.id" LOG_ACTIVITY_EVIDENCE
        "JOIN r2_log_learning_trials t ON t.event_id=e.id WHERE " LOG_VERIFIED_ACTIVITY
        " AND r2_evidence_text_valid(t.scope) AND r2_evidence_text_valid(t.choice)"
        " AND (t.scope=?1 OR r2_scope_mentioned(lower(?2),lower(t.scope)))),"
        "selected_scope AS (SELECT DISTINCT scope FROM verified "
        "ORDER BY length(scope) DESC,scope LIMIT 1),"
        "scores AS (SELECT scope,choice,COUNT(*) samples,AVG(outcome) score,"
        "SUM(outcome=1) wins,SUM(outcome=-1) losses,MAX(id) revision FROM verified "
        "WHERE scope=(SELECT scope FROM selected_scope) GROUP BY choice),"
        "ranked AS (SELECT *,DENSE_RANK() OVER (ORDER BY score DESC) rank,"
        "COUNT(*) OVER () alternatives,COUNT(*) OVER (PARTITION BY score) tied FROM scores) "
        "SELECT printf('%s / %s: %s (success %lld, failure %lld, neutral %lld; latest evidence #%lld)\n',"
        "scope,"
        "CASE WHEN rank=1 AND alternatives>1 AND tied=1 AND score>0 THEN 'Prefer on recorded outcomes' "
        "WHEN rank=1 THEN 'No supported preference' ELSE 'Alternative' END,"
        "choice,wins,losses,samples-wins-losses,revision) "
        "FROM ranked ORDER BY score DESC,choice COLLATE NOCASE,choice LIMIT 9;",
        scope, mentioned, 8, incomplete);
}

char *r2_log_lesson(const char *scope)
{
    return cognitive_label(scope) ? read_lesson(scope, NULL, NULL) : NULL;
}

char *r2_log_lesson_for_query(const char *query)
{
    return r2_log_lesson_for_context(query, NULL);
}

char *r2_log_lesson_for_context(const char *query, int *incomplete)
{
    return valid_text(query) ? read_lesson(NULL, query, incomplete) : NULL;
}

/* SQLite printf('%s', field) can erase bytes after an embedded NUL. Check
 * matched source fields before rendering so partial reads can flag that row. */
char *r2_log_episodes_for_context(const char *cue, const char *qualifier, int *incomplete)
{
    if (!cognitive_label(cue) || (qualifier && !cognitive_label(qualifier))) return NULL;
    return read_cognitive_records(
        "WITH candidates AS (SELECT a.activity_name name,a.last_verified_state checkpoint,e.local_time time,"
        "b.id first_id,e.id last_id,t.scope,t.choice,t.outcome,t.event_id IS NOT NULL AND "
        "NOT (r2_evidence_text_valid(t.scope) AND r2_evidence_text_valid(t.choice) "
        "AND typeof(t.outcome)='integer' AND t.outcome IN(-1,0,1)) assessment_invalid,"
        "lower(a.activity_name||' '||a.activity_key||' '||a.last_verified_state||' '||"
        "e.local_time||' '||coalesce(t.scope,'')||' '||coalesce(t.choice,'')) search_text"
        LOG_ACTIVITY_EVIDENCE
        "LEFT JOIN r2_log_learning_trials t ON t.event_id=e.id WHERE " LOG_ACTIVITY_CHECKPOINT_CANDIDATE "),"
        "ranked AS (SELECT *,COUNT(*) OVER () total FROM candidates "
        "WHERE instr(search_text,lower(?1))>0 AND (?2 IS NULL OR instr(search_text,lower(?2))>0)) "
        "SELECT CASE WHEN r2_evidence_text_valid(name) AND (time='' OR r2_evidence_text_valid(time)) "
        "AND r2_evidence_text_valid(checkpoint) "
        "THEN printf('%s [events #%lld and #%lld; %s] %s. %s\n',"
        "CASE WHEN total>1 THEN 'Candidate episode (multiple matches)' ELSE 'Candidate episode' END,"
        "first_id,last_id,time,name,checkpoint||CASE WHEN outcome IS NULL OR assessment_invalid THEN '' "
        "ELSE printf(' (assessed %s / %s: %s)',scope,choice,"
        "CASE outcome WHEN 1 THEN 'success' WHEN -1 THEN 'failure' ELSE 'neutral' END) END) END "
        ",assessment_invalid FROM ranked ORDER BY last_id DESC;", cue, qualifier, 6, incomplete);
}

char *r2_log_episodes(const char *cue, const char *qualifier)
{
    return r2_log_episodes_for_context(cue, qualifier, NULL);
}

char *r2_log_intentions_for_context(const char *cue, const char *qualifier, int *incomplete)
{
    if ((cue && !cognitive_label(cue)) || (qualifier && !cognitive_label(qualifier)))
        return NULL;
    return read_cognitive_records(
        "WITH continuity AS (SELECT p.item_key,p.status,p.last_event_id,COALESCE("
        "(SELECT MAX(l.from_event_id) FROM r2_log_links l WHERE l.to_event_id=p.last_event_id "
        "AND l.relationship='updates_continuity'),p.last_event_id) source_id FROM r2_log_continuity p),"
        "candidates AS (SELECT i.item_key,i.condition_type,e.id checkpoint_id,a.last_verified_state,"
        "lower(i.item_key||' '||a.activity_name||' '||a.last_verified_state) search_text,"
        "(SELECT MIN(c.id) FROM r2_log_events c WHERE c.id>e.id AND c.event_type=i.condition_type "
        "AND c.category IN('world','media','sensory')) condition_event" LOG_ACTIVITY_EVIDENCE
        "JOIN r2_log_intention_checkpoints i ON i.checkpoint_event_id=e.id "
        "WHERE " LOG_ACTIVITY_CHECKPOINT_CANDIDATE " AND i.status='paused' "
        "AND COALESCE((SELECT lower(p.status) FROM continuity p WHERE p.item_key=i.item_key COLLATE NOCASE "
        "AND p.source_id>=e.id ORDER BY p.source_id DESC,p.last_event_id DESC LIMIT 1),'open') NOT IN "
        "('cancelled','canceled','completed','complete','done','closed','resolved')) "
        "SELECT CASE WHEN r2_evidence_text_valid(item_key) AND r2_evidence_text_valid(condition_type) "
        "AND r2_evidence_text_valid(last_verified_state) THEN "
        "printf('%s: %s [checkpoint event #%lld] %s\n',item_key,"
        "CASE WHEN condition_event IS NULL THEN 'waiting for '||condition_type "
        "ELSE printf('eligible to reconsider (condition event #%lld)',condition_event) END,"
        "checkpoint_id,last_verified_state) END FROM candidates "
        "WHERE (?1 IS NULL OR instr(search_text,lower(?1))>0) "
        "AND (?2 IS NULL OR instr(search_text,lower(?2))>0) "
        "ORDER BY checkpoint_id DESC,item_key;", cue, qualifier, 6, incomplete);
}

char *r2_log_intentions_matching(const char *cue, const char *qualifier)
{
    return r2_log_intentions_for_context(cue, qualifier, NULL);
}

char *r2_log_intentions(const char *cue)
{
    return r2_log_intentions_matching(cue, NULL);
}
