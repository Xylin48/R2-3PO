#ifndef R2_EVIDENCE_SQLITE_H
#define R2_EVIDENCE_SQLITE_H

#include "r2_evidence.h"
#include <sqlite3.h>
#include <string.h>

/* Limit adapter-owned text/blob allocations, including terminators.
 * SQLite internal working memory and fixed record arrays are separate. */
#define R2_EVIDENCE_DEFAULT_PAYLOAD_BUDGET (8u * 1024u * 1024u)

/* Keep the exact discovery predicate and the native partial index aligned. */
#define R2_EVIDENCE_LOG_TURN_FILTER(alias) \
    "typeof(" alias "event_type)='text' AND " alias "event_type COLLATE BINARY='conversation_turn'"

/* Private implementation shared by the existing owner connections.
 * Caller holds the owner's lock for prepare through finalize. */
static inline int r2_evidence_copy_field(sqlite3_stmt *st, int column,
                                         R2EvidenceField *field, size_t *remaining)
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
            size_t need = (size_t)length + 1;
            if (need > *remaining) return R2_EVIDENCE_PAYLOAD_TOO_LARGE;
            field->bytes = malloc(need);
            if (!field->bytes) return -1;
            if (length) memcpy(field->bytes, value, (size_t)length);
            field->bytes[length] = 0; /* convenience only; length is authoritative */
            *remaining -= need;
            field->length = (size_t)length;
            field->type = type == SQLITE_TEXT ? R2_EVIDENCE_TEXT : R2_EVIDENCE_BLOB;
            return 0;
        }
        default: return -1;
    }
}

/* Generate raw and metadata projections from the same native field list.
 * No stored length column, shadow payload or truncated native record. */
#define R2_EVIDENCE_RAW_COLUMN(x) "," x
#define R2_EVIDENCE_COST_COLUMN(x) \
    "+CASE WHEN typeof(" x ") IN('text','blob') THEN octet_length(" x ")+1 ELSE 0 END"
#define R2_EVIDENCE_MEMORY_COLUMNS(F) F("memory") F("category") F("created_at") F("updated_at")
#define R2_EVIDENCE_LOG_COLUMNS(F) \
    F("e.utc_time") F("e.local_time") F("e.monotonic_ms") F("e.session_id") \
    F("e.category") F("e.event_type") F("e.summary") F("e.details") F("e.source") \
    F("e.related_event_id") F("e.memory_saved") F("c.id") F("c.user_text") \
    F("c.assistant_text") F("p.user_text") F("p.assistant_text")
#define R2_EVIDENCE_DIARY_COLUMNS(F) \
    F("d.entry") F("d.created_at") F("l.log_event_id") F("l.relationship") \
    F("l.linked_at") F("l.memory_indexed") F("p.speech_count") F("t.result") F("m.diary_entry_id")
#define R2_EVIDENCE_VISUAL_COLUMNS(F) \
    F("created_utc") F("source") F("image_path") F("model") F("prompt") F("description") \
    F("width") F("height") F("frame_number") F("frame_timestamp") F("life_log_event_id")
#define R2_EVIDENCE_SENSORY_COLUMNS(F) \
    F("j.journal_kind") F("j.indexed_utc") F("d.diary_entry_id") F("d.linked_utc") F("r.diary_entry_id")
#define R2_EVIDENCE_LINK_COLUMNS(F) \
    F("from_event_id") F("to_event_id") F("relationship") F("notes") F("created_utc")
#define R2_EVIDENCE_ACTIVITY_COLUMNS(F) \
    F("a.activity_key") F("a.activity_name") F("a.started_utc") F("a.started_local") \
    F("a.started_epoch") F("a.start_monotonic_ms") F("a.ended_utc") F("a.ended_local") \
    F("a.ended_epoch") F("a.duration_ms") F("a.last_verified_state") F("a.stop_reason") \
    F("a.start_event_id") F("a.end_event_id") F("a.status")
/* Only compare the bounded event-type value for oversized reporting.
 * CASE is lazy; a huge malformed TEXT type must not be materialized
 * just to decide whether it spells the 17-byte conversation_turn tag. */
#define R2_EVIDENCE_LOG_TURN_METADATA \
    ",CASE WHEN typeof(e.event_type)='text' THEN CASE WHEN octet_length(e.event_type)=17 " \
    "THEN e.event_type COLLATE BINARY='conversation_turn' ELSE 0 END ELSE 0 END"
#define R2_EVIDENCE_LOG_FROM \
    " FROM main.r2_log_events e LEFT JOIN main.r2_log_conversations c ON c.event_id=e.id " \
    "LEFT JOIN main.r2_log_pending_conversations p ON p.event_id=e.id "
#define R2_EVIDENCE_LOG_RANGE "WHERE e.id>?1 AND e.id<=?2"
#define R2_EVIDENCE_LOG_ORDER " ORDER BY e.id LIMIT ?3;"
#define R2_EVIDENCE_DIARY_FROM \
    " FROM main.diary_entries d LEFT JOIN main.r2_diary_entry_links l ON l.diary_entry_id=d.id " \
    "LEFT JOIN main.r2_diary_pending_reflections p ON p.diary_entry_id=d.id " \
    "LEFT JOIN main.r2_diary_pending_reflection_tool t ON t.diary_entry_id=d.id " \
    "LEFT JOIN main.r2_diary_pending_mirrors m ON m.diary_entry_id=d.id " \
    "WHERE d.id>?1 AND d.id<=?2 ORDER BY d.id LIMIT ?3;"
#define R2_EVIDENCE_SENSORY_FROM \
    " FROM main.r2_sensory_journal j LEFT JOIN main.r2_sensory_journal_diary_links d ON d.event_id=j.event_id " \
    "LEFT JOIN main.r2_sensory_journal_reflection_links r ON r.event_id=j.event_id " \
    "WHERE j.event_id>?1 AND j.event_id<=?2 ORDER BY j.event_id LIMIT ?3;"
#define R2_EVIDENCE_ACTIVITY_FROM \
    " FROM main.r2_log_activity_sessions a WHERE a.id>?1 AND a.id<=?2 ORDER BY a.id LIMIT ?3;"
#define R2_EVIDENCE_ACTIVITY_BOUNDARIES \
    ",NOT EXISTS(SELECT 1 FROM main.r2_log_activity_sessions b " \
    "WHERE b.start_event_id=a.start_event_id AND b.id<>a.id) AND " \
    "(a.end_event_id IS NULL OR NOT EXISTS(SELECT 1 FROM main.r2_log_activity_sessions b " \
    "WHERE b.end_event_id=a.end_event_id AND b.id<>a.id))"
#define R2_EVIDENCE_SIMPLE_RANGE(table) \
    " FROM main." table " WHERE id>?1 AND id<=?2 ORDER BY id LIMIT ?3;"

static inline int r2_evidence_queries_with_ids(R2EvidenceOwner owner,int turns_only,
    const char **raw,const char **metadata,const char **identity,size_t *fields)
{
    switch(owner) {
    case R2_EVIDENCE_MEMORY:
        *raw="SELECT id" R2_EVIDENCE_MEMORY_COLUMNS(R2_EVIDENCE_RAW_COLUMN) R2_EVIDENCE_SIMPLE_RANGE("memories");
        *metadata="SELECT id,0" R2_EVIDENCE_MEMORY_COLUMNS(R2_EVIDENCE_COST_COLUMN) ",0" R2_EVIDENCE_SIMPLE_RANGE("memories");
        if(identity) *identity="SELECT id" R2_EVIDENCE_SIMPLE_RANGE("memories");
        *fields=R2_EVIDENCE_MEMORY_FIELDS;return 0;
    case R2_EVIDENCE_LIFE_LOG:
        *raw=turns_only?
            "SELECT e.id" R2_EVIDENCE_LOG_COLUMNS(R2_EVIDENCE_RAW_COLUMN) R2_EVIDENCE_LOG_FROM
            R2_EVIDENCE_LOG_RANGE " AND " R2_EVIDENCE_LOG_TURN_FILTER("e.") R2_EVIDENCE_LOG_ORDER:
            "SELECT e.id" R2_EVIDENCE_LOG_COLUMNS(R2_EVIDENCE_RAW_COLUMN) R2_EVIDENCE_LOG_FROM
            R2_EVIDENCE_LOG_RANGE R2_EVIDENCE_LOG_ORDER;
        *metadata=turns_only?
            "SELECT e.id,0" R2_EVIDENCE_LOG_COLUMNS(R2_EVIDENCE_COST_COLUMN) R2_EVIDENCE_LOG_TURN_METADATA
            R2_EVIDENCE_LOG_FROM R2_EVIDENCE_LOG_RANGE " AND " R2_EVIDENCE_LOG_TURN_FILTER("e.") R2_EVIDENCE_LOG_ORDER:
            "SELECT e.id,0" R2_EVIDENCE_LOG_COLUMNS(R2_EVIDENCE_COST_COLUMN) R2_EVIDENCE_LOG_TURN_METADATA
            R2_EVIDENCE_LOG_FROM R2_EVIDENCE_LOG_RANGE R2_EVIDENCE_LOG_ORDER;
        if(identity) *identity=turns_only?
            "SELECT e.id" R2_EVIDENCE_LOG_FROM R2_EVIDENCE_LOG_RANGE " AND "
            R2_EVIDENCE_LOG_TURN_FILTER("e.") R2_EVIDENCE_LOG_ORDER:
            "SELECT e.id" R2_EVIDENCE_LOG_FROM R2_EVIDENCE_LOG_RANGE R2_EVIDENCE_LOG_ORDER;
        *fields=R2_EVIDENCE_LOG_FIELDS;return 0;
    case R2_EVIDENCE_DIARY:
        *raw="SELECT d.id" R2_EVIDENCE_DIARY_COLUMNS(R2_EVIDENCE_RAW_COLUMN) R2_EVIDENCE_DIARY_FROM;
        *metadata="SELECT d.id,0" R2_EVIDENCE_DIARY_COLUMNS(R2_EVIDENCE_COST_COLUMN) ",0" R2_EVIDENCE_DIARY_FROM;
        if(identity) *identity="SELECT d.id" R2_EVIDENCE_DIARY_FROM;
        *fields=R2_EVIDENCE_DIARY_FIELDS;return 0;
    case R2_EVIDENCE_VISUAL:
        *raw="SELECT id" R2_EVIDENCE_VISUAL_COLUMNS(R2_EVIDENCE_RAW_COLUMN) R2_EVIDENCE_SIMPLE_RANGE("r2_visual_experiences");
        *metadata="SELECT id,0" R2_EVIDENCE_VISUAL_COLUMNS(R2_EVIDENCE_COST_COLUMN) ",0" R2_EVIDENCE_SIMPLE_RANGE("r2_visual_experiences");
        if(identity) *identity="SELECT id" R2_EVIDENCE_SIMPLE_RANGE("r2_visual_experiences");
        *fields=R2_EVIDENCE_VISUAL_FIELDS;return 0;
    case R2_EVIDENCE_SENSORY_INDEX:
        *raw="SELECT j.event_id" R2_EVIDENCE_SENSORY_COLUMNS(R2_EVIDENCE_RAW_COLUMN) R2_EVIDENCE_SENSORY_FROM;
        *metadata="SELECT j.event_id,0" R2_EVIDENCE_SENSORY_COLUMNS(R2_EVIDENCE_COST_COLUMN) ",0" R2_EVIDENCE_SENSORY_FROM;
        if(identity) *identity="SELECT j.event_id" R2_EVIDENCE_SENSORY_FROM;
        *fields=R2_EVIDENCE_SENSORY_FIELDS;return 0;
    case R2_EVIDENCE_LIFE_LINK:
        *raw="SELECT id" R2_EVIDENCE_LINK_COLUMNS(R2_EVIDENCE_RAW_COLUMN) R2_EVIDENCE_SIMPLE_RANGE("r2_log_links");
        *metadata="SELECT id,0" R2_EVIDENCE_LINK_COLUMNS(R2_EVIDENCE_COST_COLUMN) ",0" R2_EVIDENCE_SIMPLE_RANGE("r2_log_links");
        if(identity) *identity="SELECT id" R2_EVIDENCE_SIMPLE_RANGE("r2_log_links");
        *fields=R2_EVIDENCE_LINK_FIELDS;return 0;
    case R2_EVIDENCE_ACTIVITY:
        *raw="SELECT a.id" R2_EVIDENCE_ACTIVITY_COLUMNS(R2_EVIDENCE_RAW_COLUMN)
            R2_EVIDENCE_ACTIVITY_BOUNDARIES R2_EVIDENCE_ACTIVITY_FROM;
        /* The additional boundary expression is always integer/NULL,
           and has no adapter-owned text or blob cost. */
        *metadata="SELECT a.id,0" R2_EVIDENCE_ACTIVITY_COLUMNS(R2_EVIDENCE_COST_COLUMN) ",0" R2_EVIDENCE_ACTIVITY_FROM;
        if(identity) *identity="SELECT a.id" R2_EVIDENCE_ACTIVITY_FROM;
        *fields=R2_EVIDENCE_ACTIVITY_FIELDS;return 0;
    default:return -1;
    }
}
/* Keep the existing internal query selection interface. */
static inline int r2_evidence_queries(R2EvidenceOwner owner,int turns_only,
    const char **raw,const char **metadata,size_t *fields)
{return r2_evidence_queries_with_ids(owner,turns_only,raw,metadata,NULL,fields);}
#undef R2_EVIDENCE_RAW_COLUMN
#undef R2_EVIDENCE_COST_COLUMN
#undef R2_EVIDENCE_MEMORY_COLUMNS
#undef R2_EVIDENCE_LOG_COLUMNS
#undef R2_EVIDENCE_DIARY_COLUMNS
#undef R2_EVIDENCE_VISUAL_COLUMNS
#undef R2_EVIDENCE_SENSORY_COLUMNS
#undef R2_EVIDENCE_LINK_COLUMNS
#undef R2_EVIDENCE_ACTIVITY_COLUMNS
#undef R2_EVIDENCE_LOG_TURN_METADATA
#undef R2_EVIDENCE_LOG_FROM
#undef R2_EVIDENCE_LOG_RANGE
#undef R2_EVIDENCE_LOG_ORDER
#undef R2_EVIDENCE_DIARY_FROM
#undef R2_EVIDENCE_SENSORY_FROM
#undef R2_EVIDENCE_ACTIVITY_FROM
#undef R2_EVIDENCE_ACTIVITY_BOUNDARIES
#undef R2_EVIDENCE_SIMPLE_RANGE

static inline int r2_evidence_snapshot_isolated(sqlite3 *db)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"PRAGMA read_uncommitted;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int isolated=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER &&
        sqlite3_column_int(st,0)==0;
    if(rc==SQLITE_ROW) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    return isolated;
}

/* SQLite 3.43+ can obtain octet_length() of a stored TEXT/BLOB column
 * from record metadata without reading the value's overflow pages.
 * UTF-8 is required: a UTF-16 storage length is not the number of bytes
 * sqlite3_column_text() returns. Keep the original exact reader for
 * older libraries, other encodings and read-uncommitted connections. */
static inline int r2_evidence_metadata_supported(sqlite3 *db)
{
    if(sqlite3_libversion_number()<3043000) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"PRAGMA main.encoding;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    const unsigned char *encoding=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_TEXT?
        sqlite3_column_text(st,0):NULL;
    int utf8=encoding && sqlite3_column_bytes(st,0)==5 && !memcmp(encoding,"UTF-8",5);
    if(encoding) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!utf8) return 0;
    return r2_evidence_snapshot_isolated(db);
}

static inline int r2_evidence_bind_range(sqlite3_stmt *st,int64_t after,int64_t through,int limit)
{
    int rc=sqlite3_bind_int64(st,1,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,limit);
    return rc;
}

/* Metadata and payload SELECTs share the original owner's snapshot.
 * Examine only the bounded metadata page, then fetch exactly its
 * affordable prefix. No raw lookahead or oversized row is selected.
 * The exact native bytes, field types, duplicate identity rejection,
 * byte terminators and cursor/oversize distinction remain authoritative.
 * This bounds selected payload, not SQLite's entire page cache or VM. */
static inline int r2_evidence_read_metadata_sqlite(sqlite3 *db,const char *raw_sql,const char *meta_sql,
    R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,size_t budget,size_t fields,
    R2EvidencePage *page,R2EvidencePayloadLimit *oversized)
{
    /* An active parent SELECT (e.g. native cue observation) already pins
       main even in autocommit mode; do not release its transaction. */
    int own=sqlite3_get_autocommit(db) && sqlite3_txn_state(db,"main")==SQLITE_TXN_NONE;
    if(own && sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    sqlite3_stmt *raw=NULL,*meta=NULL;int status=-1,more=0;
    int64_t ids[R2_EVIDENCE_MAX_PAGE],last=after;
    size_t costs[R2_EVIDENCE_MAX_PAGE],count=0,remaining=budget;
    R2EvidencePayloadLimit rejected={0};
    int rc=sqlite3_prepare_v2(db,raw_sql,-1,&raw,NULL);
    if(rc!=SQLITE_OK || sqlite3_column_count(raw)!=(int)fields+1) goto done;
    rc=sqlite3_prepare_v2(db,meta_sql,-1,&meta,NULL);
    if(rc!=SQLITE_OK || sqlite3_column_count(meta)!=3 ||
        r2_evidence_bind_range(meta,after,through,(int)limit+1)!=SQLITE_OK) goto done;
    while((rc=sqlite3_step(meta))==SQLITE_ROW) {
        int64_t id=sqlite3_column_int64(meta,0);
        if(sqlite3_column_type(meta,0)!=SQLITE_INTEGER || id<=last || id>through) goto done;
        if(count==limit) {more=1;break;}
        int64_t cost=sqlite3_column_int64(meta,1);
        if(sqlite3_column_type(meta,1)!=SQLITE_INTEGER || cost<0) goto done;
        if((uint64_t)cost>(uint64_t)remaining) {
            if(!count) {
                if(oversized && owner==R2_EVIDENCE_LIFE_LOG) {
                    if(sqlite3_column_type(meta,2)!=SQLITE_INTEGER) goto done;
                    int turn=sqlite3_column_int(meta,2);
                    if(turn!=0 && turn!=1) goto done;
                    rejected=(R2EvidencePayloadLimit){.id=id,.conversation_turn=turn};
                }
                status=R2_EVIDENCE_PAYLOAD_TOO_LARGE;goto done;
            }
            more=1;break;
        }
        ids[count]=id;costs[count++]=(size_t)cost;
        remaining-=(size_t)cost;last=id;
    }
    if(rc!=SQLITE_DONE && !(more && rc==SQLITE_ROW)) goto done;
    rc=sqlite3_finalize(meta);meta=NULL;
    if(rc!=SQLITE_OK) goto done;
    page->records=calloc(limit,sizeof(*page->records));
    if(!page->records) goto done;
    page->next_after_id=after;
    remaining=budget;
    if(count) {
        if(r2_evidence_bind_range(raw,after,last,(int)count)!=SQLITE_OK) goto done;
        for(size_t i=0;i<count;i++) {
            if(sqlite3_step(raw)!=SQLITE_ROW || sqlite3_column_type(raw,0)!=SQLITE_INTEGER ||
                sqlite3_column_int64(raw,0)!=ids[i]) goto done;
            R2EvidenceRecord *r=&page->records[page->count++];
            r->owner=owner;r->id=ids[i];r->field_count=fields;
            size_t before=remaining;
            for(size_t j=0;j<fields;j++)
                if(r2_evidence_copy_field(raw,(int)j+1,&r->fields[j],&remaining)) goto done;
            /* Do not silently accept a storage/encoding/query mismatch. */
            if(before-remaining!=costs[i]) goto done;
            page->next_after_id=ids[i];
        }
        if(sqlite3_step(raw)!=SQLITE_DONE) goto done;
    }
    page->has_more=more;status=0;
done:
    if(sqlite3_finalize(raw)!=SQLITE_OK) status=-1;
    if(sqlite3_finalize(meta)!=SQLITE_OK) status=-1;
    if(own) {
        if((status==0 || status==R2_EVIDENCE_PAYLOAD_TOO_LARGE) &&
            sqlite3_exec(db,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(db)) {
            /* Successful read-only release. */
        } else {
            if(!sqlite3_get_autocommit(db)) (void)sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL);
            status=-1;
        }
    }
    if(status) r2_evidence_release(page);
    if(status==R2_EVIDENCE_PAYLOAD_TOO_LARGE && oversized) *oversized=rejected;
    return status;
}

/* Older SQLite and UTF-16 stores still require exact native payload
 * conversion for admitted rows. A full page needs only an identity
 * lookahead, however, not the next potentially enormous native value.
 * Replay the bounded identity prefix in the SAME pinned snapshot;
 * preserve duplicate joined-ID detection (including the lookahead)
 * rather than skipping duplicate IDs with a fresh after_id cursor. */
static inline int r2_evidence_identity_lookahead_sqlite(sqlite3 *db,const char *ids,
    int64_t after,int64_t through,size_t limit,R2EvidencePage *page)
{
    if(!page || page->count!=limit || !ids) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,ids,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=r2_evidence_bind_range(st,after,through,(int)limit+1);
    int ok=rc==SQLITE_OK && sqlite3_column_count(st)==1;
    for(size_t i=0;ok && i<limit;i++) {
        rc=sqlite3_step(st);
        ok=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER &&
            sqlite3_column_int64(st,0)==page->records[i].id;
    }
    if(ok) {
        rc=sqlite3_step(st);
        if(rc==SQLITE_ROW) {
            int64_t id=sqlite3_column_int64(st,0);
            ok=sqlite3_column_type(st,0)==SQLITE_INTEGER && id>page->next_after_id && id<=through;
            if(ok) {page->has_more=1;rc=sqlite3_step(st);}
        }
    }
    return sqlite3_finalize(st)==SQLITE_OK && ok && rc==SQLITE_DONE?0:-1;
}

/* Internal: caller owns the statement or an explicitly opened read transaction.
 * Return -2 if the first complete record cannot fit, -1 for other errors.
 * A later oversized row is deferred to the next page, never truncated. */
static inline int r2_evidence_read_snapshot_budget_mode_sqlite(sqlite3 *connection,
    R2EvidenceOwner owner, int64_t after_id, int64_t through_id,
    size_t limit, size_t payload_budget, R2EvidencePage *page, R2EvidencePayloadLimit *oversized,
    int turns_only)
{
    if (oversized) *oversized = (R2EvidencePayloadLimit){0};
    if (!page) return -1;
    *page = (R2EvidencePage){0};
    if (!connection || after_id < 0 || through_id < after_id ||
        !limit || limit > R2_EVIDENCE_MAX_PAGE || (turns_only != 0 && turns_only != 1) ||
        (turns_only && owner != R2_EVIDENCE_LIFE_LOG)) return -1;

    const char *sql=NULL,*metadata=NULL,*identity=NULL;size_t fields=0;
    if(r2_evidence_queries_with_ids(owner,turns_only,&sql,&metadata,&identity,&fields) ||
        fields>R2_EVIDENCE_MAX_FIELDS) return -1;
    int supported=r2_evidence_metadata_supported(connection);
    if(supported<0) return -1;
    if(supported) return r2_evidence_read_metadata_sqlite(connection,sql,metadata,owner,
        after_id,through_id,limit,payload_budget,fields,page,oversized);

    /* Preserve exact output and cursor semantics on older libraries and
       encodings. With a pinned isolated snapshot, avoid raw lookahead
       even when byte-cost metadata is unavailable. A read-uncommitted
       connection retains the original single-statement reader. */
    int isolated=r2_evidence_snapshot_isolated(connection);
    if(isolated<0) return -1;
    int own=isolated && sqlite3_get_autocommit(connection) &&
        sqlite3_txn_state(connection,"main")==SQLITE_TXN_NONE;
    if(own && sqlite3_exec(connection,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2EvidencePayloadLimit rejected={0};
    int status=-1;
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(connection, sql, -1, &st, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 1, after_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(st, 2, through_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(st, 3, (int)limit + (isolated?0:1));
    if (rc == SQLITE_OK && sqlite3_column_count(st) != (int)fields + 1)
        rc = SQLITE_ERROR;
    if (rc != SQLITE_OK) goto fail;

    page->records = calloc(limit, sizeof(*page->records));
    if (!page->records) goto fail;
    page->next_after_id = after_id;
    size_t remaining = payload_budget;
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
        int copied = 0;
        for (size_t i = 0; i < fields; ++i) {
            copied = r2_evidence_copy_field(st, (int)i + 1, &record->fields[i], &remaining);
            if (copied) break;
        }
        if (copied == R2_EVIDENCE_PAYLOAD_TOO_LARGE) {
            /* Drop only the partially copied row. Cursor remains at the
             * last complete record. The next read retries this native ID. */
            for (size_t i = 0; i < fields; ++i) free(record->fields[i].bytes);
            *record = (R2EvidenceRecord){0};
            --page->count;
            if (!page->count) {
                if (oversized && owner == R2_EVIDENCE_LIFE_LOG) {
                    int column = R2_EVIDENCE_LOG_TYPE + 1;
                    int type = sqlite3_column_type(st, column);
                    const unsigned char *kind = type == SQLITE_TEXT ? sqlite3_column_text(st, column) : NULL;
                    if (type == SQLITE_TEXT && !kind) goto fail;
                    static const char turn[] = "conversation_turn";
                    rejected.id = id;
                    rejected.conversation_turn = kind &&
                        sqlite3_column_bytes(st, column) == (int)sizeof(turn) - 1 &&
                        !memcmp(kind, turn, sizeof(turn) - 1);
                }
                status=R2_EVIDENCE_PAYLOAD_TOO_LARGE;
                goto finish;
            }
            page->has_more = 1;
            rc = SQLITE_DONE;
            break;
        }
        if (copied) goto fail;
        page->next_after_id = id;
    }
    if (rc != SQLITE_DONE) goto fail;
    status=0;
    goto finish;
fail:
    status=-1;
finish:
    if(sqlite3_finalize(st)!=SQLITE_OK) status=-1;
    if(!status && isolated && page->count==limit && !page->has_more &&
        r2_evidence_identity_lookahead_sqlite(connection,identity,after_id,through_id,limit,page)) status=-1;
    if(own) {
        if((status==0 || status==R2_EVIDENCE_PAYLOAD_TOO_LARGE) &&
            sqlite3_exec(connection,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(connection)) {
            /* Successful read-only release. */
        } else {
            if(!sqlite3_get_autocommit(connection)) (void)sqlite3_exec(connection,"ROLLBACK;",NULL,NULL,NULL);
            status=-1;
        }
    }
    if(status) r2_evidence_release(page);
    if(status==R2_EVIDENCE_PAYLOAD_TOO_LARGE && oversized) *oversized=rejected;
    return status;
}

static inline int r2_evidence_read_snapshot_budget_detail_sqlite(sqlite3 *connection,
    R2EvidenceOwner owner, int64_t after_id, int64_t through_id,
    size_t limit, size_t payload_budget, R2EvidencePage *page, R2EvidencePayloadLimit *oversized)
{
    return r2_evidence_read_snapshot_budget_mode_sqlite(connection,owner,after_id,through_id,
        limit,payload_budget,page,oversized,0);
}

static inline int r2_evidence_read_snapshot_budget_sqlite(sqlite3 *connection,
    R2EvidenceOwner owner, int64_t after_id, int64_t through_id,
    size_t limit, size_t payload_budget, R2EvidencePage *page)
{
    return r2_evidence_read_snapshot_budget_detail_sqlite(connection,owner,after_id,through_id,
        limit,payload_budget,page,NULL);
}

/* Existing owner APIs retain 0/-1 status and complete-record semantics.
 * An over-budget first row is unavailable to this page, not absent. */
static inline int r2_evidence_read_snapshot_sqlite(sqlite3 *connection,
    R2EvidenceOwner owner, int64_t after_id, int64_t through_id,
    size_t limit, R2EvidencePage *page)
{
    return r2_evidence_read_snapshot_budget_sqlite(connection,owner,after_id,
        through_id,limit,R2_EVIDENCE_DEFAULT_PAYLOAD_BUDGET,page)==0 ? 0 : -1;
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
