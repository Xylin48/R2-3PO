#ifndef R2_EVIDENCE_SQLITE_H
#define R2_EVIDENCE_SQLITE_H

#include "r2_evidence.h"
#include <sqlite3.h>
#include <string.h>

/* Private implementation shared by the existing owner connections.
 * Caller holds the owner's lock for prepare through finalize. */
static inline int r2_evidence_copy_field(sqlite3_stmt *st, int column,
                                         R2EvidenceField *field)
{
    int type = sqlite3_column_type(st, column);
    switch (type) {
        case SQLITE_NULL: field->type = R2_EVIDENCE_NULL; return 0;
        case SQLITE_INTEGER:
            field->type = R2_EVIDENCE_INTEGER;
            field->integer = sqlite3_column_int64(st, column);
            return 0;
        case SQLITE_FLOAT:
            field->type = R2_EVIDENCE_REAL;
            field->real = sqlite3_column_double(st, column);
            return 0;
        case SQLITE_TEXT:
        case SQLITE_BLOB: {
            const void *value = type == SQLITE_TEXT
                ? (const void *)sqlite3_column_text(st, column)
                : sqlite3_column_blob(st, column);
            int length = sqlite3_column_bytes(st, column);
            if (length < 0 || (!value && (length || type == SQLITE_TEXT)) ||
                (!value && sqlite3_errcode(sqlite3_db_handle(st)) == SQLITE_NOMEM))
                return -1;
            field->bytes = malloc((size_t)length + 1);
            if (!field->bytes) return -1;
            if (length) memcpy(field->bytes, value, (size_t)length);
            field->bytes[length] = 0; /* convenience only; length is authoritative */
            field->length = (size_t)length;
            field->type = type == SQLITE_TEXT ? R2_EVIDENCE_TEXT : R2_EVIDENCE_BLOB;
            return 0;
        }
        default: return -1;
    }
}

/* Internal: caller owns the statement or an explicitly opened read transaction. */
static inline int r2_evidence_read_snapshot_sqlite(sqlite3 *connection,
    R2EvidenceOwner owner, int64_t after_id, int64_t through_id,
    size_t limit, R2EvidencePage *page)
{
    if (!page) return -1;
    *page = (R2EvidencePage){0};
    if (!connection || after_id < 0 || through_id < after_id ||
        !limit || limit > R2_EVIDENCE_MAX_PAGE) return -1;

    const char *sql;
    size_t fields;
    if (owner == R2_EVIDENCE_MEMORY) {
        sql = "SELECT id,memory,category,created_at,updated_at FROM main.memories "
              "WHERE id>?1 AND id<=?2 ORDER BY id LIMIT ?3;";
        fields = R2_EVIDENCE_MEMORY_FIELDS;
    } else if (owner == R2_EVIDENCE_LIFE_LOG) {
        /* Do not substitute a legacy preview for the original dialogue.
         * Retain both archive and pending fields as separate evidence. */
        sql = "SELECT e.id,e.utc_time,e.local_time,e.monotonic_ms,e.session_id,"
              "e.category,e.event_type,e.summary,e.details,e.source,"
              "e.related_event_id,e.memory_saved,c.id,c.user_text,c.assistant_text,"
              "p.user_text,p.assistant_text FROM main.r2_log_events e "
              "LEFT JOIN main.r2_log_conversations c ON c.event_id=e.id "
              "LEFT JOIN main.r2_log_pending_conversations p ON p.event_id=e.id "
              "WHERE e.id>?1 AND e.id<=?2 ORDER BY e.id LIMIT ?3;";
        fields = R2_EVIDENCE_LOG_FIELDS;
    } else if (owner == R2_EVIDENCE_DIARY) {
        sql = "SELECT d.id,d.entry,d.created_at,l.log_event_id,l.relationship,"
              "l.linked_at,l.memory_indexed,p.speech_count,t.result,m.diary_entry_id "
              "FROM main.diary_entries d LEFT JOIN main.r2_diary_entry_links l ON l.diary_entry_id=d.id "
              "LEFT JOIN main.r2_diary_pending_reflections p ON p.diary_entry_id=d.id "
              "LEFT JOIN main.r2_diary_pending_reflection_tool t ON t.diary_entry_id=d.id "
              "LEFT JOIN main.r2_diary_pending_mirrors m ON m.diary_entry_id=d.id "
              "WHERE d.id>?1 AND d.id<=?2 ORDER BY d.id LIMIT ?3;";
        fields = R2_EVIDENCE_DIARY_FIELDS;
    } else if (owner == R2_EVIDENCE_VISUAL) {
        sql = "SELECT id,created_utc,source,image_path,model,prompt,description,"
              "width,height,frame_number,frame_timestamp,life_log_event_id "
              "FROM main.r2_visual_experiences WHERE id>?1 AND id<=?2 ORDER BY id LIMIT ?3;";
        fields = R2_EVIDENCE_VISUAL_FIELDS;
    } else if (owner == R2_EVIDENCE_SENSORY_INDEX) {
        sql = "SELECT j.event_id,j.journal_kind,j.indexed_utc,d.diary_entry_id,"
              "d.linked_utc,r.diary_entry_id FROM main.r2_sensory_journal j "
              "LEFT JOIN main.r2_sensory_journal_diary_links d ON d.event_id=j.event_id "
              "LEFT JOIN main.r2_sensory_journal_reflection_links r ON r.event_id=j.event_id "
              "WHERE j.event_id>?1 AND j.event_id<=?2 ORDER BY j.event_id LIMIT ?3;";
        fields = R2_EVIDENCE_SENSORY_FIELDS;
    } else if (owner == R2_EVIDENCE_LIFE_LINK) {
        sql = "SELECT id,from_event_id,to_event_id,relationship,notes,created_utc "
              "FROM main.r2_log_links WHERE id>?1 AND id<=?2 ORDER BY id LIMIT ?3;";
        fields = R2_EVIDENCE_LINK_FIELDS;
    } else if (owner == R2_EVIDENCE_ACTIVITY) {
        sql = "SELECT a.id,a.activity_key,a.activity_name,a.started_utc,a.started_local,"
              "a.started_epoch,a.start_monotonic_ms,a.ended_utc,a.ended_local,a.ended_epoch,"
              "a.duration_ms,a.last_verified_state,a.stop_reason,a.start_event_id,a.end_event_id,a.status,"
              "NOT EXISTS(SELECT 1 FROM main.r2_log_activity_sessions b WHERE b.id<>a.id AND "
              "(b.start_event_id=a.start_event_id OR (a.end_event_id IS NOT NULL AND b.end_event_id=a.end_event_id))) "
              "FROM main.r2_log_activity_sessions a WHERE a.id>?1 AND a.id<=?2 ORDER BY a.id LIMIT ?3;";
        fields = R2_EVIDENCE_ACTIVITY_FIELDS;
    } else return -1;
    if (fields > R2_EVIDENCE_MAX_FIELDS) return -1;

    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(connection, sql, -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, after_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, through_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 3, (int)limit + 1);
    if (rc == SQLITE_OK && sqlite3_column_count(st) != (int)fields + 1)
        rc = SQLITE_ERROR;
    if (rc != SQLITE_OK) goto fail;

    page->records = calloc(limit, sizeof(*page->records));
    if (!page->records) goto fail;
    page->next_after_id = after_id;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        int64_t id = sqlite3_column_int64(st, 0);
        /* Detect malformed/duplicated joined identities, including a probe. */
        if (sqlite3_column_type(st, 0) != SQLITE_INTEGER ||
            id <= page->next_after_id || id > through_id) goto fail;
        if (page->count == limit) {
            page->has_more = 1;
            rc = SQLITE_DONE;
            break;
        }
        R2EvidenceRecord *record = &page->records[page->count++];
        record->owner = owner;
        record->id = id;
        record->field_count = fields;
        for (size_t i = 0; i < fields; ++i)
            if (r2_evidence_copy_field(st, (int)i + 1, &record->fields[i]) != 0)
                goto fail;
        page->next_after_id = id;
    }
    if (rc != SQLITE_DONE) goto fail;
    if (sqlite3_finalize(st) != SQLITE_OK) {
        st = NULL;
        goto fail;
    }
    return 0;
fail:
    sqlite3_finalize(st);
    r2_evidence_release(page);
    return -1;
}

/* Preserve the existing committed-only adapter contract. */
static inline int r2_evidence_read_sqlite(sqlite3 *connection,
    R2EvidenceOwner owner, int64_t after_id, int64_t through_id,
    size_t limit, R2EvidencePage *page)
{
    if (!page) return -1;
    *page = (R2EvidencePage){0};
    if (!connection || !sqlite3_get_autocommit(connection)) return -1;
    return r2_evidence_read_snapshot_sqlite(connection,owner,after_id,
                                           through_id,limit,page);
}

#endif
