#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include "SensoryJournal.h"
#include "r2_evidence_identity_sqlite.h"
#include "Log.h"
#include "r2_diary.h"

#include <pthread.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <stdint.h>

static sqlite3 *sj_db;
static pthread_mutex_t sj_lock = PTHREAD_MUTEX_INITIALIZER;
static int sj_ready;

static int sj_exec(const char *sql)
{
    char *err = NULL;
    int rc = sqlite3_exec(sj_db, sql, NULL, NULL, &err);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "[R2 Sensory Journal] SQLite error: %s\n",
                err ? err : (sj_db ? sqlite3_errmsg(sj_db) : "no database"));
        sqlite3_free(err);
        return -1;
    }
    return 0;
}

static int sj_column_exists(const char *table, const char *column)
{
    char sql[256];
    int n = snprintf(sql, sizeof(sql), "PRAGMA table_info(%s)", table);
    if (n < 0 || (size_t)n >= sizeof(sql)) return -1;
    sqlite3_stmt *st = NULL;
    int found = 0;
    int rc = sqlite3_prepare_v2(sj_db, sql, -1, &st, NULL);
    if (rc == SQLITE_OK) {
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            const unsigned char *name = sqlite3_column_text(st, 1);
            if (!name) {
                rc = SQLITE_NOMEM;
                break;
            }
            if (sqlite3_stricmp((const char *)name, column) == 0)
                found = 1;
        }
    }
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? found : -1;
}

static int sj_ensure_column(const char *table, const char *column,
                            const char *declaration)
{
    int exists = sj_column_exists(table, column);
    if (exists < 0) return SQLITE_ERROR;
    if (exists) return SQLITE_OK;
    char sql[512];
    int n = snprintf(sql, sizeof(sql),
                     "ALTER TABLE %s ADD COLUMN %s %s;",
                     table, column, declaration);
    if (n < 0 || (size_t)n >= sizeof(sql)) return SQLITE_TOOBIG;
    return sqlite3_exec(sj_db, sql, NULL, NULL, NULL);
}

static int sj_index_complete(void)
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(sj_db,
        "SELECT e.id FROM r2_log_events e "
        "WHERE e.category IN ('sensory','thinking','conversation') "
        "AND NOT EXISTS (SELECT 1 FROM r2_sensory_journal j WHERE j.event_id=e.id) LIMIT 1;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    if (rc == SQLITE_ROW)
        fprintf(stderr, "[R2 Sensory Journal] Reconciliation left event %lld unindexed.\n",
                (long long)sqlite3_column_int64(st, 0));
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

int r2_sj_init(void)
{
    pthread_mutex_lock(&sj_lock);
    if (sj_ready) {
        pthread_mutex_unlock(&sj_lock);
        return 0;
    }
    if (sqlite3_open_v2(R2_DIARY_DATABASE, &sj_db,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
            NULL) != SQLITE_OK) {
        fprintf(stderr, "[R2 Sensory Journal] Cannot open %s\n", R2_DIARY_DATABASE);
        if (sj_db) sqlite3_close(sj_db);
        sj_db = NULL;
        pthread_mutex_unlock(&sj_lock);
        return -1;
    }
    if (sqlite3_busy_timeout(sj_db, 5000) != SQLITE_OK ||
        sj_exec("PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;") != 0) {
        if (sj_db) sqlite3_close(sj_db);
        sj_db = NULL;
        pthread_mutex_unlock(&sj_lock);
        return -1;
    }
    const char *schema =
        "CREATE TABLE IF NOT EXISTS r2_sensory_journal ("
        " event_id INTEGER PRIMARY KEY,"
        " journal_kind TEXT NOT NULL,"
        " indexed_utc TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,"
        " FOREIGN KEY(event_id) REFERENCES r2_log_events(id)"
        ");"
        "CREATE INDEX IF NOT EXISTS r2_sensory_journal_kind_idx "
        "ON r2_sensory_journal(journal_kind,event_id);"
        "CREATE TABLE IF NOT EXISTS r2_sensory_journal_diary_links ("
        " event_id INTEGER PRIMARY KEY,"
        " diary_entry_id INTEGER NOT NULL,"
        " linked_utc TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,"
        " FOREIGN KEY(event_id) REFERENCES r2_log_events(id),"
        " FOREIGN KEY(diary_entry_id) REFERENCES diary_entries(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS r2_sensory_journal_reflection_links ("
        " event_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id),"
        " diary_entry_id INTEGER NOT NULL REFERENCES diary_entries(id)"
        ");"
        "CREATE INDEX IF NOT EXISTS r2_sensory_journal_diary_entry_idx "
        "ON r2_sensory_journal_diary_links(diary_entry_id);";
    if (sj_exec("BEGIN IMMEDIATE;") != 0 || sj_exec(schema) != 0 ||
        sj_ensure_column("r2_sensory_journal", "indexed_utc",
                         "TEXT NOT NULL DEFAULT ''") != SQLITE_OK ||
        sj_ensure_column("r2_sensory_journal_diary_links", "linked_utc",
                         "TEXT NOT NULL DEFAULT ''") != SQLITE_OK ||
        sj_exec(
            "UPDATE r2_sensory_journal SET indexed_utc=CURRENT_TIMESTAMP "
            "WHERE indexed_utc IS NULL OR indexed_utc='';"
            "UPDATE r2_sensory_journal_diary_links SET linked_utc=CURRENT_TIMESTAMP "
            "WHERE linked_utc IS NULL OR linked_utc='';"
            "INSERT OR IGNORE INTO r2_sensory_journal_diary_links(event_id,diary_entry_id,linked_utc) "
            "SELECT e.id,d.id,CURRENT_TIMESTAMP FROM r2_log_events e "
            "JOIN diary_entries d ON d.entry=e.details "
            "WHERE e.category='thinking' "
            "AND e.event_type IN ('diary_entry_written','reflection_completed') "
            "AND NOT EXISTS (SELECT 1 FROM r2_sensory_journal_reflection_links r WHERE r.event_id=e.id) "
            "AND (SELECT COUNT(*) FROM diary_entries match_row "
            "WHERE match_row.entry=e.details)=1;"
            "INSERT OR IGNORE INTO r2_sensory_journal(event_id,journal_kind,indexed_utc) "
            "SELECT id,category,CURRENT_TIMESTAMP FROM r2_log_events "
            "WHERE category IN ('sensory','thinking','conversation');") != 0) {
        goto failed;
    }
    /* The diary organ's own entry-to-event table is authoritative. Its
       stable IDs survive identical diary prose and old database schemas. */
    int diary_id_column = sj_column_exists("r2_diary_entry_links", "diary_entry_id");
    int log_id_column = sj_column_exists("r2_diary_entry_links", "log_event_id");
    if (diary_id_column < 0 || log_id_column < 0)
        goto failed;
    if (diary_id_column && log_id_column &&
        sj_exec("INSERT OR REPLACE INTO r2_sensory_journal_diary_links "
                "(event_id,diary_entry_id,linked_utc) "
                "SELECT e.id,d.id,CURRENT_TIMESTAMP "
                "FROM r2_diary_entry_links l "
                "JOIN r2_log_events e ON e.id=l.log_event_id "
                "JOIN diary_entries d ON d.id=l.diary_entry_id "
                "WHERE e.category='thinking' AND e.event_type='diary_entry_linked' "
                "AND (SELECT COUNT(*) FROM r2_diary_entry_links exact "
                "WHERE exact.log_event_id=e.id)=1;") != 0) {
        goto failed;
    }
    if (!sj_index_complete() || sj_exec("COMMIT;") != 0)
        goto failed;
    sj_ready = 1;
    pthread_mutex_unlock(&sj_lock);
    fprintf(stderr, "[R2 Sensory Journal] Initialized.\n");
    return 0;

failed:
    fprintf(stderr, "[R2 Sensory Journal] Migration or reconciliation failed: %s\n",
            sqlite3_errmsg(sj_db));
    if (!sqlite3_get_autocommit(sj_db))
        (void)sj_exec("ROLLBACK;");
    sqlite3_close(sj_db);
    sj_db = NULL;
    pthread_mutex_unlock(&sj_lock);
    return -1;
}

void r2_sj_shutdown(void)
{
    pthread_mutex_lock(&sj_lock);
    if (sj_db) sqlite3_close(sj_db);
    sj_db = NULL;
    sj_ready = 0;
    pthread_mutex_unlock(&sj_lock);
}

int r2_sj_evidence_enroll(R2EvidenceGeneration *out)
{
    pthread_mutex_lock(&sj_lock);
    int rc = r2_evidence_generation_ensure(sj_ready ? sj_db : NULL,out);
    pthread_mutex_unlock(&sj_lock);
    return rc;
}

int r2_sj_evidence_scoped_page(int64_t after, int64_t through,
                                  size_t limit, R2EvidenceScopedPage *out)
{
    pthread_mutex_lock(&sj_lock);
    int rc = r2_evidence_read_scoped_sqlite(sj_ready ? sj_db : NULL,R2_EVIDENCE_SENSORY_INDEX,
                                            after,through,limit,out);
    pthread_mutex_unlock(&sj_lock);
    return rc;
}

int r2_sj_evidence_page(int64_t after_id, int64_t through_id,
                            size_t limit, R2EvidencePage *page)
{
    pthread_mutex_lock(&sj_lock);
    int rc = r2_evidence_read_sqlite(sj_ready ? sj_db : NULL,
        R2_EVIDENCE_SENSORY_INDEX, after_id, through_id, limit, page);
    pthread_mutex_unlock(&sj_lock);
    return rc;
}

int r2_sj_evidence_get(int64_t id, R2EvidencePage *page)
{
    if (id <= 0) {
        if (page) *page = (R2EvidencePage){0};
        return -1;
    }
    return r2_sj_evidence_page(id - 1, id, 1, page);
}

void r2_sj_index_event(int64_t event_id, const char *category,
                       const char *event_type, const char *source)
{
    if (event_id <= 0 || !category || !event_type) return;
    const char *kind = NULL;
    if (!strcmp(category, "sensory")) kind = "sensory";
    else if (!strcmp(category, "thinking")) kind = "thinking";
    else if (!strcmp(category, "conversation")) kind = "conversation";
    else return;

    pthread_mutex_lock(&sj_lock);
    if (!sj_ready || !sj_db) {
        pthread_mutex_unlock(&sj_lock);
        return;
    }
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(sj_db,
            "INSERT OR IGNORE INTO r2_sensory_journal(event_id,journal_kind,indexed_utc) "
            "VALUES(?,?,CURRENT_TIMESTAMP);",
            -1, &st, NULL) == SQLITE_OK) {
        int bind_rc = sqlite3_bind_int64(st, 1, event_id);
        if (bind_rc == SQLITE_OK)
            bind_rc = sqlite3_bind_text(st, 2, kind, -1, SQLITE_STATIC);
        int step_rc = bind_rc == SQLITE_OK ? sqlite3_step(st) : bind_rc;
        if (step_rc != SQLITE_DONE)
            fprintf(stderr, "[R2 Sensory Journal] Index failed: %s\n", sqlite3_errmsg(sj_db));
    }
    sqlite3_finalize(st);

    /* Link diary-writing events to the original diary row without copying it. */
    if (!strcmp(category, "thinking") &&
        (!strcmp(event_type, "diary_entry_written") ||
         !strcmp(event_type, "reflection_completed"))) {
        sqlite3_stmt *link = NULL;
        int link_rc = sqlite3_prepare_v2(sj_db,
            "INSERT OR IGNORE INTO r2_sensory_journal_diary_links(event_id,diary_entry_id,linked_utc) "
            "SELECT e.id,d.id,CURRENT_TIMESTAMP FROM r2_log_events e "
            "JOIN diary_entries d ON d.entry=e.details "
            "WHERE e.id=? AND e.category='thinking' "
            "AND e.event_type IN ('diary_entry_written','reflection_completed') "
            "AND NOT EXISTS (SELECT 1 FROM r2_sensory_journal_reflection_links r WHERE r.event_id=e.id) "
            "AND (SELECT COUNT(*) FROM diary_entries match_row "
                "WHERE match_row.entry=e.details)=1 "
                "ORDER BY d.id DESC LIMIT 1;",
            -1, &link, NULL);
        if (link_rc == SQLITE_OK) {
            link_rc = sqlite3_bind_int64(link, 1, event_id);
            if (link_rc == SQLITE_OK) link_rc = sqlite3_step(link);
            if (link_rc != SQLITE_DONE)
                fprintf(stderr, "[R2 Sensory Journal] Diary link failed: %s\n",
                        sqlite3_errmsg(sj_db));
        } else {
            fprintf(stderr, "[R2 Sensory Journal] Diary link query failed: %s\n",
                    sqlite3_errmsg(sj_db));
        }
        sqlite3_finalize(link);
    }
    pthread_mutex_unlock(&sj_lock);
    (void)source;
}

/* After diary.c has committed its exact authoritative diary-to-log pointer,
   establish the Journal projection using IDs, never matching diary prose.
   Before journal startup, r2_sj_init reconciles this exact link from the
   durable r2_diary_entry_links table. */
int r2_sj_link_diary_event(int64_t event_id, int64_t diary_entry_id)
{
    if (event_id <= 0 || diary_entry_id <= 0) return -1;
    pthread_mutex_lock(&sj_lock);
    if (!sj_ready || !sj_db) {
        pthread_mutex_unlock(&sj_lock);
        return 0; /* The diary link is durable; startup backfill owns it. */
    }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(sj_db,
        "INSERT OR REPLACE INTO r2_sensory_journal_diary_links "
        "(event_id,diary_entry_id,linked_utc) "
        "SELECT e.id,d.id,CURRENT_TIMESTAMP FROM r2_log_events e "
        "JOIN r2_diary_entry_links l ON l.log_event_id=e.id AND l.diary_entry_id=? "
        "JOIN diary_entries d ON d.id=l.diary_entry_id "
        "WHERE e.id=? AND e.category='thinking' "
        "AND e.event_type='diary_entry_linked' "
        "AND (SELECT COUNT(*) FROM r2_diary_entry_links exact "
        "WHERE exact.log_event_id=e.id)=1;",
        -1, &st, NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int64(st, 1, diary_entry_id);
    if (rc == SQLITE_OK)
        rc = sqlite3_bind_int64(st, 2, event_id);
    if (rc == SQLITE_OK)
        rc = sqlite3_step(st);
    int changed = rc == SQLITE_DONE ? sqlite3_changes(sj_db) : 0;
    if (rc != SQLITE_DONE || changed != 1)
        fprintf(stderr,
                "[R2 Sensory Journal] Exact diary link failed (event=%lld, entry=%lld): %s\n",
                (long long)event_id, (long long)diary_entry_id, sqlite3_errmsg(sj_db));
    sqlite3_finalize(st);
    pthread_mutex_unlock(&sj_lock);
    return rc == SQLITE_DONE && changed == 1 ? 0 : -1;
}

int r2_sj_link_reflection(int64_t event_id, int64_t diary_entry_id)
{
    if (event_id <= 0 || diary_entry_id <= 0) return -1;
    pthread_mutex_lock(&sj_lock);
    if (!sj_ready || !sj_db) { pthread_mutex_unlock(&sj_lock); return -1; }
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(sj_db,
        "INSERT INTO r2_sensory_journal_reflection_links(event_id,diary_entry_id) "
        "SELECT e.id,d.id FROM r2_log_events e JOIN diary_entries d ON d.id=? "
        "WHERE e.id=? AND e.category='thinking' AND e.event_type='reflection_completed' "
        "ON CONFLICT(event_id) DO UPDATE SET diary_entry_id=excluded.diary_entry_id "
        "WHERE r2_sensory_journal_reflection_links.diary_entry_id=excluded.diary_entry_id;",
        -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, diary_entry_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(st);
    int changed = rc == SQLITE_DONE ? sqlite3_changes(sj_db) : 0;
    sqlite3_finalize(st);
    pthread_mutex_unlock(&sj_lock);
    return rc == SQLITE_DONE && changed == 1 ? 0 : -1;
}

int64_t r2_sj_note(const char *note, const char *details)
{
    if (!note || !*note) return -1;
    return r2_log_thinking("sensory_journal_note", note,
                           details ? details : "Explicit journal note recorded.");
}

static char *sj_query(const char *query, int limit)
{
    if (limit < 1) limit = 25;
    if (limit > 200) limit = 200;
    pthread_mutex_lock(&sj_lock);
    if (!sj_ready || !sj_db) {
        pthread_mutex_unlock(&sj_lock);
        return NULL;
    }

    /* Exact diary identity belongs to the authoritative diary table,
       not to the asynchronously written Journal projection. */
    int diary_entry_id = sj_column_exists("r2_diary_entry_links", "diary_entry_id");
    int diary_event_id = sj_column_exists("r2_diary_entry_links", "log_event_id");
    if (diary_entry_id < 0 || diary_event_id < 0) {
        pthread_mutex_unlock(&sj_lock);
        return NULL;
    }
    const char *exact_diary_link = diary_entry_id && diary_event_id
        ? "(SELECT CASE WHEN COUNT(*)=1 AND COUNT(entry.id)=1 "
          "THEN MIN(exact.diary_entry_id) END FROM r2_diary_entry_links exact "
          "LEFT JOIN diary_entries entry ON entry.id=exact.diary_entry_id "
          "WHERE exact.log_event_id=e.id)"
        : "NULL";
    const char *sql_select =
        "SELECT e.id,e.utc_time,e.local_time,e.category,e.event_type,e.summary,"
        "e.details,e.source,CASE WHEN e.event_type='diary_entry_linked' THEN ";
    const char *other_diary_link =
        " ELSE COALESCE(r.diary_entry_id,CASE WHEN "
        "e.event_type IN ('diary_entry_written','reflection_completed') "
        "AND (NOT EXISTS (SELECT 1 FROM diary_entries linked "
        "WHERE linked.id=d.diary_entry_id AND linked.entry=e.details) "
        "OR (SELECT COUNT(*) FROM diary_entries match_row WHERE match_row.entry=e.details)<>1) "
        "THEN NULL ELSE d.diary_entry_id END) END";
    /* The Life Log event is the authoritative Journal record. Its materialized
       index is maintained for compatibility and metadata, but a separate
       index write must not determine whether a committed event is visible. */
    const char *from =
        " FROM r2_log_events e "
        "LEFT JOIN r2_sensory_journal_diary_links d ON d.event_id=e.id "
        "LEFT JOIN r2_sensory_journal_reflection_links r ON r.event_id=e.id ";
    const char *categories = " WHERE e.category IN ('sensory','thinking','conversation') ";
    const char *search =
        "AND (instr(lower(e.summary),lower(?1))>0 OR instr(lower(e.details),lower(?1))>0 "
        "OR instr(lower(e.event_type),lower(?1))>0 OR instr(lower(e.category),lower(?1))>0 "
        "OR instr(lower(e.source),lower(?1))>0";
    int event_id = sj_column_exists("r2_log_conversations", "event_id");
    int user_text = sj_column_exists("r2_log_conversations", "user_text");
    int assistant_text = sj_column_exists("r2_log_conversations", "assistant_text");
    if (event_id < 0 || user_text < 0 || assistant_text < 0) {
        pthread_mutex_unlock(&sj_lock);
        return NULL;
    }
    int archive_available = event_id && user_text && assistant_text;
    char *sql = sqlite3_mprintf("%s%s%s%s%s%s%s%s%s%s ORDER BY e.id DESC LIMIT %s;",
        sql_select, exact_diary_link, other_diary_link,
        archive_available ? ",c.user_text,c.assistant_text" : ",NULL,NULL", from,
        archive_available ? "LEFT JOIN r2_log_conversations c ON c.event_id=e.id " : "",
        categories, query ? search : "",
        query && archive_available ? " OR instr(lower(c.user_text),lower(?1))>0 "
                                      "OR instr(lower(c.assistant_text),lower(?1))>0" : "",
        query ? ")" : "", query ? "?2" : "?1");
    sqlite3_stmt *st = NULL;
    int prepare_rc = sql ? sqlite3_prepare_v2(sj_db, sql, -1, &st, NULL) : SQLITE_NOMEM;
    sqlite3_free(sql);
    if (prepare_rc != SQLITE_OK) {
        pthread_mutex_unlock(&sj_lock);
        return NULL;
    }
    if (query) {
        int bind_rc = sqlite3_bind_text64(st, 1, query, strlen(query), SQLITE_TRANSIENT, SQLITE_UTF8);
        if (bind_rc == SQLITE_OK) bind_rc = sqlite3_bind_int(st, 2, limit);
        if (bind_rc != SQLITE_OK) {
            sqlite3_finalize(st);
            pthread_mutex_unlock(&sj_lock);
            return NULL;
        }
    } else if (sqlite3_bind_int(st, 1, limit) != SQLITE_OK) {
        sqlite3_finalize(st);
        pthread_mutex_unlock(&sj_lock);
        return NULL;
    }

    size_t cap = 4096, len = 0;
    char *out = malloc(cap);
    if (!out) { sqlite3_finalize(st); pthread_mutex_unlock(&sj_lock); return NULL; }
    out[0] = '\0';
    int rc;
    int serialization_failed = 0;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        const unsigned char *utc = sqlite3_column_text(st, 1);
        const unsigned char *local = sqlite3_column_text(st, 2);
        const unsigned char *kind = sqlite3_column_text(st, 3);
        const unsigned char *type = sqlite3_column_text(st, 4);
        const unsigned char *summary = sqlite3_column_text(st, 5);
        const unsigned char *details = sqlite3_column_text(st, 6);
        const unsigned char *source = sqlite3_column_text(st, 7);
        const unsigned char *diary_id = sqlite3_column_text(st, 8);
        const char *archive_user = (const char *)sqlite3_column_text(st, 9);
        const char *archive_reply = (const char *)sqlite3_column_text(st, 10);
        const unsigned char *fields[] = {
            utc, local, kind, type, summary, details, source, diary_id
        };
        for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
            int column = (int)i + 1;
            if ((!fields[i] && sqlite3_column_type(st, column) != SQLITE_NULL) ||
                (fields[i] && strlen((const char *)fields[i]) != (size_t)sqlite3_column_bytes(st, column))) {
                serialization_failed = 1;
                break;
            }
        }
        if (serialization_failed) break;
        /* Archived beta dialogue may contain embedded NULs even when the
           authoritative event has a lossless textual migration record. */
        char *owned_user = NULL, *owned_reply = NULL;
        const char *raw_user = archive_user, *raw_reply = archive_reply;
        if (raw_user)
            archive_user = r2_log_render_archive_text((const unsigned char *)raw_user,
                (size_t)sqlite3_column_bytes(st, 9), &owned_user);
        if (raw_reply)
            archive_reply = r2_log_render_archive_text((const unsigned char *)raw_reply,
                (size_t)sqlite3_column_bytes(st, 10), &owned_reply);
        if ((!archive_user && (raw_user || sqlite3_column_type(st, 9) != SQLITE_NULL)) ||
            (!archive_reply && (raw_reply || sqlite3_column_type(st, 10) != SQLITE_NULL))) {
            free(owned_user);
            free(owned_reply);
            serialization_failed = 1;
            break;
        }
        int show_archive = owned_user || owned_reply ||
            ((archive_user || archive_reply) &&
             !r2_log_details_include_conversation((const char *)details, archive_user, archive_reply));
        char *row = NULL;
        int needed = asprintf(&row,
            "[%lld] %s | %s | %s/%s\n  %s\n  Source: %s\n  Diary link: %s\n  %s%s%s%s%s\n\n",
            (long long)sqlite3_column_int64(st, 0),
            utc ? (const char *)utc : "unknown UTC",
            local ? (const char *)local : "unknown local",
            kind ? (const char *)kind : "unknown",
            type ? (const char *)type : "unknown",
            summary ? (const char *)summary : "",
            source ? (const char *)source : "unspecified",
            diary_id ? (const char *)diary_id : "none",
            details ? (const char *)details : "",
            show_archive ? "\n  Archived user message:\n" : "",
            show_archive ? (archive_user ? archive_user : "(unavailable)") : "",
            show_archive ? "\n  Archived R2 reply:\n" : "",
            show_archive ? (archive_reply ? archive_reply : "(unavailable)") : "");
        free(owned_user);
        free(owned_reply);
        if (needed < 0) {
            serialization_failed = 1;
            break;
        }
        if (len == SIZE_MAX || (size_t)needed > SIZE_MAX - len - 1) {
            free(row);
            serialization_failed = 1;
            errno = EOVERFLOW;
            break;
        }
        size_t required = len + (size_t)needed + 1;
        if (required > cap) {
            size_t next = cap;
            while (next < required) {
                if (next > SIZE_MAX / 2) { next = required; break; }
                next *= 2;
            }
            char *grown = realloc(out, next);
            if (!grown) { free(row); serialization_failed = 1; break; }
            out = grown;
            cap = next;
        }
        memcpy(out + len, row, (size_t)needed + 1);
        free(row);
        len += (size_t)needed;
    }
    sqlite3_finalize(st);
    pthread_mutex_unlock(&sj_lock);
    if (serialization_failed || rc != SQLITE_DONE) {
        free(out);
        return NULL;
    }
    if (out && len == 0)
        snprintf(out, cap, "%s", query ? "No Sensory Journal entries matched.\n" :
                                      "The Sensory Journal contains no entries yet.\n");
    return out;
}

char *r2_sj_recent(int limit) { return sj_query(NULL, limit); }
char *r2_sj_search(const char *query, int limit)
{
    if (!query || !*query) return r2_sj_recent(limit);
    return sj_query(query, limit);
}

long r2_sj_count(void)
{
    pthread_mutex_lock(&sj_lock);
    if (!sj_ready || !sj_db) {
        pthread_mutex_unlock(&sj_lock);
        return -1;
    }
    sqlite3_stmt *st = NULL;
    long count = -1;
    int rc = sqlite3_prepare_v2(sj_db,
        "SELECT COUNT(*) FROM r2_log_events "
        "WHERE category IN ('sensory','thinking','conversation');", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW)
            count = (long)sqlite3_column_int64(st, 0);
    }
    sqlite3_finalize(st);
    pthread_mutex_unlock(&sj_lock);
    return count;
}
