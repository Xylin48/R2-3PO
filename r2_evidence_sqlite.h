#ifndef R2_EVIDENCE_SQLITE_H
#define R2_EVIDENCE_SQLITE_H

#include "r2_evidence.h"
#include <limits.h>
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
#define R2_EVIDENCE_RAW_COLUMN(a,t,c) "," a c
#define R2_EVIDENCE_COST_COLUMN(a,t,c) \
    "+CASE WHEN typeof(" a c ") IN('text','blob') THEN octet_length(" a c ")+1 ELSE 0 END"
#define R2_EVIDENCE_STORAGE_COLUMN(a,t,c) ",typeof(" a c ")," a "_rowid_"
#define R2_EVIDENCE_STORAGE_DESCRIPTOR(a,t,c) {t,c},
#define R2_EVIDENCE_MEMORY_COLUMNS(F) F("","memories","memory") F("","memories","category") F("","memories","created_at") F("","memories","updated_at")
#define R2_EVIDENCE_LOG_COLUMNS(F) \
    F("e.","r2_log_events","utc_time") F("e.","r2_log_events","local_time") F("e.","r2_log_events","monotonic_ms") F("e.","r2_log_events","session_id") \
    F("e.","r2_log_events","category") F("e.","r2_log_events","event_type") F("e.","r2_log_events","summary") F("e.","r2_log_events","details") F("e.","r2_log_events","source") \
    F("e.","r2_log_events","related_event_id") F("e.","r2_log_events","memory_saved") F("c.","r2_log_conversations","id") F("c.","r2_log_conversations","user_text") \
    F("c.","r2_log_conversations","assistant_text") F("p.","r2_log_pending_conversations","user_text") F("p.","r2_log_pending_conversations","assistant_text")
#define R2_EVIDENCE_DIARY_COLUMNS(F) \
    F("d.","diary_entries","entry") F("d.","diary_entries","created_at") F("l.","r2_diary_entry_links","log_event_id") F("l.","r2_diary_entry_links","relationship") \
    F("l.","r2_diary_entry_links","linked_at") F("l.","r2_diary_entry_links","memory_indexed") F("p.","r2_diary_pending_reflections","speech_count") F("t.","r2_diary_pending_reflection_tool","result") F("m.","r2_diary_pending_mirrors","diary_entry_id")
#define R2_EVIDENCE_VISUAL_COLUMNS(F) \
    F("","r2_visual_experiences","created_utc") F("","r2_visual_experiences","source") F("","r2_visual_experiences","image_path") F("","r2_visual_experiences","model") F("","r2_visual_experiences","prompt") F("","r2_visual_experiences","description") \
    F("","r2_visual_experiences","width") F("","r2_visual_experiences","height") F("","r2_visual_experiences","frame_number") F("","r2_visual_experiences","frame_timestamp") F("","r2_visual_experiences","life_log_event_id")
#define R2_EVIDENCE_SENSORY_COLUMNS(F) \
    F("j.","r2_sensory_journal","journal_kind") F("j.","r2_sensory_journal","indexed_utc") F("d.","r2_sensory_journal_diary_links","diary_entry_id") F("d.","r2_sensory_journal_diary_links","linked_utc") F("r.","r2_sensory_journal_reflection_links","diary_entry_id")
#define R2_EVIDENCE_LINK_COLUMNS(F) \
    F("","r2_log_links","from_event_id") F("","r2_log_links","to_event_id") F("","r2_log_links","relationship") F("","r2_log_links","notes") F("","r2_log_links","created_utc")
#define R2_EVIDENCE_ACTIVITY_COLUMNS(F) \
    F("a.","r2_log_activity_sessions","activity_key") F("a.","r2_log_activity_sessions","activity_name") F("a.","r2_log_activity_sessions","started_utc") F("a.","r2_log_activity_sessions","started_local") \
    F("a.","r2_log_activity_sessions","started_epoch") F("a.","r2_log_activity_sessions","start_monotonic_ms") F("a.","r2_log_activity_sessions","ended_utc") F("a.","r2_log_activity_sessions","ended_local") \
    F("a.","r2_log_activity_sessions","ended_epoch") F("a.","r2_log_activity_sessions","duration_ms") F("a.","r2_log_activity_sessions","last_verified_state") F("a.","r2_log_activity_sessions","stop_reason") \
    F("a.","r2_log_activity_sessions","start_event_id") F("a.","r2_log_activity_sessions","end_event_id") F("a.","r2_log_activity_sessions","status")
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

typedef struct {const char *table,*column;} R2EvidenceStorageColumn;
static const R2EvidenceStorageColumn r2_evidence_storage_memory[]={
    R2_EVIDENCE_MEMORY_COLUMNS(R2_EVIDENCE_STORAGE_DESCRIPTOR)
};
_Static_assert(sizeof(r2_evidence_storage_memory)/sizeof(R2EvidenceStorageColumn)==R2_EVIDENCE_MEMORY_FIELDS,
    "native storage projection width");
static const R2EvidenceStorageColumn r2_evidence_storage_log[]={
    R2_EVIDENCE_LOG_COLUMNS(R2_EVIDENCE_STORAGE_DESCRIPTOR)
};
_Static_assert(sizeof(r2_evidence_storage_log)/sizeof(R2EvidenceStorageColumn)==R2_EVIDENCE_LOG_FIELDS,
    "native storage projection width");
static const R2EvidenceStorageColumn r2_evidence_storage_diary[]={
    R2_EVIDENCE_DIARY_COLUMNS(R2_EVIDENCE_STORAGE_DESCRIPTOR)
};
_Static_assert(sizeof(r2_evidence_storage_diary)/sizeof(R2EvidenceStorageColumn)==R2_EVIDENCE_DIARY_FIELDS,
    "native storage projection width");
static const R2EvidenceStorageColumn r2_evidence_storage_visual[]={
    R2_EVIDENCE_VISUAL_COLUMNS(R2_EVIDENCE_STORAGE_DESCRIPTOR)
};
_Static_assert(sizeof(r2_evidence_storage_visual)/sizeof(R2EvidenceStorageColumn)==R2_EVIDENCE_VISUAL_FIELDS,
    "native storage projection width");
static const R2EvidenceStorageColumn r2_evidence_storage_sensory[]={
    R2_EVIDENCE_SENSORY_COLUMNS(R2_EVIDENCE_STORAGE_DESCRIPTOR)
};
_Static_assert(sizeof(r2_evidence_storage_sensory)/sizeof(R2EvidenceStorageColumn)==R2_EVIDENCE_SENSORY_FIELDS,
    "native storage projection width");
static const R2EvidenceStorageColumn r2_evidence_storage_link[]={
    R2_EVIDENCE_LINK_COLUMNS(R2_EVIDENCE_STORAGE_DESCRIPTOR)
};
_Static_assert(sizeof(r2_evidence_storage_link)/sizeof(R2EvidenceStorageColumn)==R2_EVIDENCE_LINK_FIELDS,
    "native storage projection width");
static const R2EvidenceStorageColumn r2_evidence_storage_activity[]={
    R2_EVIDENCE_ACTIVITY_COLUMNS(R2_EVIDENCE_STORAGE_DESCRIPTOR) {NULL,NULL}
};
_Static_assert(sizeof(r2_evidence_storage_activity)/sizeof(R2EvidenceStorageColumn)==R2_EVIDENCE_ACTIVITY_FIELDS,
    "native storage projection width");

static inline int r2_evidence_queries_all(R2EvidenceOwner owner,int turns_only,
    const char **raw,const char **metadata,const char **identity,const char **storage,const R2EvidenceStorageColumn **columns,size_t *fields)
{
    switch(owner) {
    case R2_EVIDENCE_MEMORY:
        *raw="SELECT id" R2_EVIDENCE_MEMORY_COLUMNS(R2_EVIDENCE_RAW_COLUMN) R2_EVIDENCE_SIMPLE_RANGE("memories");
        *metadata="SELECT id,0" R2_EVIDENCE_MEMORY_COLUMNS(R2_EVIDENCE_COST_COLUMN) ",0" R2_EVIDENCE_SIMPLE_RANGE("memories");
        if(identity) *identity="SELECT id" R2_EVIDENCE_SIMPLE_RANGE("memories");
        if(storage) *storage="SELECT id" R2_EVIDENCE_MEMORY_COLUMNS(R2_EVIDENCE_STORAGE_COLUMN) R2_EVIDENCE_SIMPLE_RANGE("memories");
        if(columns) *columns=r2_evidence_storage_memory;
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
        if(storage) *storage=turns_only?
            "SELECT e.id" R2_EVIDENCE_LOG_COLUMNS(R2_EVIDENCE_STORAGE_COLUMN) R2_EVIDENCE_LOG_FROM
            R2_EVIDENCE_LOG_RANGE " AND " R2_EVIDENCE_LOG_TURN_FILTER("e.") R2_EVIDENCE_LOG_ORDER:
            "SELECT e.id" R2_EVIDENCE_LOG_COLUMNS(R2_EVIDENCE_STORAGE_COLUMN) R2_EVIDENCE_LOG_FROM R2_EVIDENCE_LOG_RANGE R2_EVIDENCE_LOG_ORDER;
        if(columns) *columns=r2_evidence_storage_log;
        *fields=R2_EVIDENCE_LOG_FIELDS;return 0;
    case R2_EVIDENCE_DIARY:
        *raw="SELECT d.id" R2_EVIDENCE_DIARY_COLUMNS(R2_EVIDENCE_RAW_COLUMN) R2_EVIDENCE_DIARY_FROM;
        *metadata="SELECT d.id,0" R2_EVIDENCE_DIARY_COLUMNS(R2_EVIDENCE_COST_COLUMN) ",0" R2_EVIDENCE_DIARY_FROM;
        if(identity) *identity="SELECT d.id" R2_EVIDENCE_DIARY_FROM;
        if(storage) *storage="SELECT d.id" R2_EVIDENCE_DIARY_COLUMNS(R2_EVIDENCE_STORAGE_COLUMN) R2_EVIDENCE_DIARY_FROM;
        if(columns) *columns=r2_evidence_storage_diary;
        *fields=R2_EVIDENCE_DIARY_FIELDS;return 0;
    case R2_EVIDENCE_VISUAL:
        *raw="SELECT id" R2_EVIDENCE_VISUAL_COLUMNS(R2_EVIDENCE_RAW_COLUMN) R2_EVIDENCE_SIMPLE_RANGE("r2_visual_experiences");
        *metadata="SELECT id,0" R2_EVIDENCE_VISUAL_COLUMNS(R2_EVIDENCE_COST_COLUMN) ",0" R2_EVIDENCE_SIMPLE_RANGE("r2_visual_experiences");
        if(identity) *identity="SELECT id" R2_EVIDENCE_SIMPLE_RANGE("r2_visual_experiences");
        if(storage) *storage="SELECT id" R2_EVIDENCE_VISUAL_COLUMNS(R2_EVIDENCE_STORAGE_COLUMN) R2_EVIDENCE_SIMPLE_RANGE("r2_visual_experiences");
        if(columns) *columns=r2_evidence_storage_visual;
        *fields=R2_EVIDENCE_VISUAL_FIELDS;return 0;
    case R2_EVIDENCE_SENSORY_INDEX:
        *raw="SELECT j.event_id" R2_EVIDENCE_SENSORY_COLUMNS(R2_EVIDENCE_RAW_COLUMN) R2_EVIDENCE_SENSORY_FROM;
        *metadata="SELECT j.event_id,0" R2_EVIDENCE_SENSORY_COLUMNS(R2_EVIDENCE_COST_COLUMN) ",0" R2_EVIDENCE_SENSORY_FROM;
        if(identity) *identity="SELECT j.event_id" R2_EVIDENCE_SENSORY_FROM;
        if(storage) *storage="SELECT j.event_id" R2_EVIDENCE_SENSORY_COLUMNS(R2_EVIDENCE_STORAGE_COLUMN) R2_EVIDENCE_SENSORY_FROM;
        if(columns) *columns=r2_evidence_storage_sensory;
        *fields=R2_EVIDENCE_SENSORY_FIELDS;return 0;
    case R2_EVIDENCE_LIFE_LINK:
        *raw="SELECT id" R2_EVIDENCE_LINK_COLUMNS(R2_EVIDENCE_RAW_COLUMN) R2_EVIDENCE_SIMPLE_RANGE("r2_log_links");
        *metadata="SELECT id,0" R2_EVIDENCE_LINK_COLUMNS(R2_EVIDENCE_COST_COLUMN) ",0" R2_EVIDENCE_SIMPLE_RANGE("r2_log_links");
        if(identity) *identity="SELECT id" R2_EVIDENCE_SIMPLE_RANGE("r2_log_links");
        if(storage) *storage="SELECT id" R2_EVIDENCE_LINK_COLUMNS(R2_EVIDENCE_STORAGE_COLUMN) R2_EVIDENCE_SIMPLE_RANGE("r2_log_links");
        if(columns) *columns=r2_evidence_storage_link;
        *fields=R2_EVIDENCE_LINK_FIELDS;return 0;
    case R2_EVIDENCE_ACTIVITY:
        *raw="SELECT a.id" R2_EVIDENCE_ACTIVITY_COLUMNS(R2_EVIDENCE_RAW_COLUMN)
            R2_EVIDENCE_ACTIVITY_BOUNDARIES R2_EVIDENCE_ACTIVITY_FROM;
        /* The additional boundary expression is always integer/NULL,
           and has no adapter-owned text or blob cost. */
        *metadata="SELECT a.id,0" R2_EVIDENCE_ACTIVITY_COLUMNS(R2_EVIDENCE_COST_COLUMN) ",0" R2_EVIDENCE_ACTIVITY_FROM;
        if(identity) *identity="SELECT a.id" R2_EVIDENCE_ACTIVITY_FROM;
        if(storage) *storage="SELECT a.id" R2_EVIDENCE_ACTIVITY_COLUMNS(R2_EVIDENCE_STORAGE_COLUMN) ",'integer',NULL" R2_EVIDENCE_ACTIVITY_FROM;
        if(columns) *columns=r2_evidence_storage_activity;
        *fields=R2_EVIDENCE_ACTIVITY_FIELDS;return 0;
    default:return -1;
    }
}
static inline int r2_evidence_queries_with_ids(R2EvidenceOwner owner,int turns_only,
    const char **raw,const char **metadata,const char **identity,size_t *fields)
{return r2_evidence_queries_all(owner,turns_only,raw,metadata,identity,NULL,NULL,fields);}
/* Keep the existing internal query selection interface. */
static inline int r2_evidence_queries(R2EvidenceOwner owner,int turns_only,
    const char **raw,const char **metadata,size_t *fields)
{return r2_evidence_queries_with_ids(owner,turns_only,raw,metadata,NULL,fields);}
#undef R2_EVIDENCE_RAW_COLUMN
#undef R2_EVIDENCE_COST_COLUMN
#undef R2_EVIDENCE_STORAGE_COLUMN
#undef R2_EVIDENCE_STORAGE_DESCRIPTOR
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

typedef enum {
    R2_EVIDENCE_ENCODING_UNKNOWN=0,R2_EVIDENCE_ENCODING_UTF8,
    R2_EVIDENCE_ENCODING_UTF16LE,R2_EVIDENCE_ENCODING_UTF16BE
} R2EvidenceEncoding;

static inline int r2_evidence_main_encoding(sqlite3 *db)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"PRAGMA main.encoding;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    const unsigned char *encoding=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_TEXT?
        sqlite3_column_text(st,0):NULL;
    int value=R2_EVIDENCE_ENCODING_UNKNOWN;
    if(encoding) {
        int bytes=sqlite3_column_bytes(st,0);
        if(bytes==5 && !memcmp(encoding,"UTF-8",5)) value=R2_EVIDENCE_ENCODING_UTF8;
        if(bytes==8 && !memcmp(encoding,"UTF-16le",8)) value=R2_EVIDENCE_ENCODING_UTF16LE;
        if(bytes==8 && !memcmp(encoding,"UTF-16be",8)) value=R2_EVIDENCE_ENCODING_UTF16BE;
    }
    if(encoding) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    return value;
}
static inline int r2_evidence_metadata_supported(sqlite3 *db)
{
    if(sqlite3_libversion_number()<3043000) return 0;
    int encoding=r2_evidence_main_encoding(db);
    if(encoding<0) return -1;
    return encoding==R2_EVIDENCE_ENCODING_UTF8?r2_evidence_snapshot_isolated(db):0;
}

static inline int r2_evidence_bind_range(sqlite3_stmt *st,int64_t after,int64_t through,int limit)
{
    int rc=sqlite3_bind_int64(st,1,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,limit);
    return rc;
}

/* Older SQLite exposes an exact stored TEXT/BLOB byte length through
 * the read-only incremental BLOB handle. Only use that path for ordinary
 * main rowid tables with an unshadowed _rowid_ and ordinary stored
 * columns. A view, virtual/generated column or WITHOUT ROWID table
 * retains the original compatible reader. An unstored ALTER TABLE
 * default can instead be read by exact, independently pinned rowid.
 * No schema/data changes or per-connection SQL function registration.
 * SQLITE_OMIT_INCRBLOB builds may compile out this optional path. */
#define R2_EVIDENCE_STORAGE_UNSUPPORTED (-3)
static inline int r2_evidence_storage_shape(sqlite3 *db,const R2EvidenceStorageColumn *columns,size_t fields)
{
    if(!columns || !fields || fields>R2_EVIDENCE_MAX_FIELDS || sqlite3_libversion_number()<3037000)
        return 0;
    /* Pin the actual main schema before authenticating the rowid
       alias. A deferred BEGIN alone is not a read snapshot. */
    sqlite3_stmt *pin=NULL;
    int pinned=sqlite3_prepare_v2(db,"SELECT count(*) FROM main.sqlite_schema;",-1,&pin,NULL);
    if(pinned==SQLITE_OK) pinned=sqlite3_step(pin);
    if(pinned==SQLITE_ROW && sqlite3_column_type(pin,0)==SQLITE_INTEGER) pinned=sqlite3_step(pin);
    if(sqlite3_finalize(pin)!=SQLITE_OK || pinned!=SQLITE_DONE ||
        sqlite3_txn_state(db,"main")==SQLITE_TXN_NONE) return -1;
    for(size_t i=0;i<fields;i++) {
        const char *table=columns[i].table;
        if(!table) continue;
        int seen=0;
        for(size_t j=0;j<i;j++) if(columns[j].table && !strcmp(table,columns[j].table)) seen=1;
        if(seen) continue;
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(db,
            "SELECT wr FROM pragma_table_list() WHERE schema='main' AND name=? COLLATE NOCASE AND type='table';",
            -1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,1,table,-1,SQLITE_STATIC);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        int ordinary=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER && !sqlite3_column_int(st,0);
        if(rc==SQLITE_ROW) rc=sqlite3_step(st);
        int end=sqlite3_finalize(st);
        if(rc!=SQLITE_DONE || end!=SQLITE_OK)
            return rc==SQLITE_ERROR && (end==SQLITE_OK || end==SQLITE_ERROR)?0:-1;
        if(!ordinary) return 0;
        st=NULL;rc=sqlite3_prepare_v2(db,"SELECT name,hidden FROM pragma_table_xinfo(?,'main');",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,1,table,-1,SQLITE_STATIC);
        unsigned found=0,want=0;
        for(size_t j=i;j<fields;j++) if(columns[j].table && !strcmp(table,columns[j].table)) want|=1u<<j;
        int usable=1;
        if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
            if(sqlite3_column_type(st,0)!=SQLITE_TEXT || sqlite3_column_type(st,1)!=SQLITE_INTEGER) {usable=0;break;}
            const char *name=(const char *)sqlite3_column_text(st,0);
            if(!name) {usable=0;break;}
            /* Older incremental APIs address physical field positions.
               Reject any generated/hidden column, not merely one of
               our selected fields, and any shadow of the rowid alias. */
            if(!sqlite3_stricmp(name,"_rowid_") || sqlite3_column_int(st,1)) {usable=0;break;}
            for(size_t j=i;j<fields;j++)
                if((want&(1u<<j)) && !sqlite3_stricmp(name,columns[j].column) && !sqlite3_column_int(st,1))
                    found|=1u<<j;
        }
        end=sqlite3_finalize(st);
        if(end!=SQLITE_OK || (rc!=SQLITE_DONE && rc!=SQLITE_ROW)) return -1;
        if(!usable || found!=want) return 0;
    }
    return 1;
}

#ifndef SQLITE_OMIT_INCRBLOB
/* A measured field may have no physical serial value (an older ALTER
 * default), or need SQLite's exact native-to-UTF8 conversion. The
 * storage projection has already authenticated the owning ordinary
 * main rowid table, column and rowid within the same pinned snapshot.
 * Read just this one logical field, not the complete raw joined row.
 * This retains SQLite's own conversion, including ambiguous text,
 * without allocating an adapter copy or selecting unrelated fields.
 * The engine can still materialize this selected field. */
static inline int r2_evidence_storage_exact_cost(sqlite3 *db,
    const R2EvidenceStorageColumn *column,sqlite3_int64 rowid,int type,
    int compare_turn,int *length,int *turn)
{
    char *sql=sqlite3_mprintf("SELECT \"%w\" FROM main.\"%w\" WHERE _rowid_=?1;",
        column->column,column->table);
    if(!sql) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    sqlite3_free(sql);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,rowid);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW && sqlite3_column_count(st)==1 &&
        sqlite3_column_type(st,0)==type;
    if(ok) {
        const void *value=type==SQLITE_TEXT?(const void*)sqlite3_column_text(st,0):
            sqlite3_column_blob(st,0);
        int n=sqlite3_column_bytes(st,0);
        ok=n>=0 && (value || (!n && type==SQLITE_BLOB &&
            sqlite3_errcode(db)!=SQLITE_NOMEM));
        if(ok) {
            *length=n;
            if(compare_turn) *turn=n==17 && !memcmp(value,"conversation_turn",17);
            ok=sqlite3_step(st)==SQLITE_DONE;
        }
    }
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}

/* SQLite does not guarantee the conversion of malformed UTF across
 * releases. Use the lower bound only with the reviewed native converters
 * (3.37.2 and 3.46.1, including the measured Ubuntu 3.46.1 build). */
static inline int r2_evidence_utf16_stored_bound_supported(void)
{
    const char *source=sqlite3_sourceid();
    return !strcmp(source,"2022-01-06 13:25:41 872ba256cbf61d9290b571c0e6d82a20c224ca3ad82971edc46b29818d5d17a0") ||
        !strcmp(source,"2024-08-13 09:16:08 c9c2ab54ba1f5f46360f1b4f35d849cd3f080e6fc2b6c60e91b16c63f69a1e33") ||
        !strcmp(source,"2024-08-13 09:16:08 c9c2ab54ba1f5f46360f1b4f35d849cd3f080e6fc2b6c60e91b16c63f69aalt1");
}

/* Measure well-formed UTF-16 without producing a second payload.
 * Keep ambiguous legacy values on SQLite's original converter and
 * validate the entire value when the stored bound cannot refuse it. */
static inline int r2_evidence_utf16_cost(sqlite3_blob *blob,int bytes,int little_endian,
    int compare_turn,int *length,int *turn)
{
    if(bytes%2) return R2_EVIDENCE_STORAGE_UNSUPPORTED;
    static const char tag[]="conversation_turn";
    int matches=compare_turn && bytes==2*((int)sizeof(tag)-1);
    unsigned high_surrogate=0;
    int64_t utf8_bytes=0;
    unsigned char buf[4096];
    for(int offset=0;offset<bytes;) {
        int take=bytes-offset<(int)sizeof(buf)?bytes-offset:(int)sizeof(buf);
        if(sqlite3_blob_read(blob,buf,take,offset)!=SQLITE_OK) return -1;
        for(int i=0;i<take;i+=2) {
            unsigned scalar=buf[i+(little_endian?0:1)] | ((unsigned)buf[i+(little_endian?1:0)]<<8);
            if(matches && scalar!=(unsigned char)tag[(offset+i)/2]) matches=0;
            if(high_surrogate) {
                if(scalar<0xdc00 || scalar>0xdfff) return R2_EVIDENCE_STORAGE_UNSUPPORTED;
                scalar=0x10000+((high_surrogate-0xd800)<<10)+(scalar-0xdc00);
                high_surrogate=0;
            } else if(scalar>=0xd800 && scalar<=0xdfff) {
                if(scalar>=0xdc00) return R2_EVIDENCE_STORAGE_UNSUPPORTED;
                high_surrogate=scalar;
                continue;
            }
            if(!scalar || scalar==0xfeff || (scalar>=0xfdd0 && scalar<=0xfdef) ||
                (scalar&0xffff)>=0xfffe) return R2_EVIDENCE_STORAGE_UNSUPPORTED;
            utf8_bytes+=scalar<0x80?1:scalar<0x800?2:scalar<0x10000?3:4;
        }
        offset+=take;
    }
    if(high_surrogate || utf8_bytes>INT_MAX) return R2_EVIDENCE_STORAGE_UNSUPPORTED;
    *length=(int)utf8_bytes;
    if(compare_turn) *turn=matches;
    return 0;
}
#endif

static inline int r2_evidence_storage_cost(sqlite3 *db,sqlite3_stmt *st,
    const R2EvidenceStorageColumn *columns,size_t fields,R2EvidenceOwner owner,int encoding,
    size_t remaining,int need_turn,int64_t *out,int *turn)
{
#ifdef SQLITE_OMIT_INCRBLOB
    (void)db;(void)st;(void)columns;(void)fields;(void)owner;(void)encoding;
    (void)remaining;(void)need_turn;(void)out;(void)turn;
    return R2_EVIDENCE_STORAGE_UNSUPPORTED;
#else
    int64_t total=0;*turn=0;
    int utf16_bound=encoding!=R2_EVIDENCE_ENCODING_UTF8 &&
        r2_evidence_utf16_stored_bound_supported();
    for(size_t i=0;i<fields;i++) {
        /* The original copy loop stops at the first unaffordable
           field. Its only later access is the Life Log type on an
           oversized FIRST record when the caller requested detail.
           An exact rejected prefix needs no cost for later fields. */
        int rejected=(uint64_t)total>(uint64_t)remaining;
        int tag=need_turn && owner==R2_EVIDENCE_LIFE_LOG && i==R2_EVIDENCE_LOG_TYPE;
        if(rejected) {
            if(!need_turn || owner!=R2_EVIDENCE_LIFE_LOG || i>R2_EVIDENCE_LOG_TYPE) break;
            if(!tag) continue;
        }
        int typecol=(int)(2*i+1),rowcol=typecol+1;
        if(sqlite3_column_type(st,typecol)!=SQLITE_TEXT) return -1;
        const char *kind=(const char *)sqlite3_column_text(st,typecol);
        if(!kind) return -1;
        int is_text=!strcmp(kind,"text"),is_blob=!strcmp(kind,"blob");
        if(!is_text && !is_blob) {
            if(strcmp(kind,"null") && strcmp(kind,"integer") && strcmp(kind,"real")) return -1;
            continue;
        }
        /* After rejection, a non-TEXT type cannot be a turn tag.
           There is no reason to open its payload just for reporting. */
        if(rejected && !is_text) break;
        if(!columns[i].table || !columns[i].column || sqlite3_column_type(st,rowcol)!=SQLITE_INTEGER)
            return R2_EVIDENCE_STORAGE_UNSUPPORTED;
        sqlite3_int64 rowid=sqlite3_column_int64(st,rowcol);
        sqlite3_blob *blob=NULL;
        int rc=sqlite3_blob_open(db,"main",columns[i].table,columns[i].column,rowid,0,&blob);
        int length=0,measured=0,compare_turn=tag && is_text;
        if(rc!=SQLITE_OK) {
            /* An older physical row may have no serial value for a
               logically present default. Read its exact logical value. */
            if(blob && sqlite3_blob_close(blob)!=SQLITE_OK) return -1;
            if(rc!=SQLITE_ERROR) return -1;
            measured=R2_EVIDENCE_STORAGE_UNSUPPORTED;
        } else {
            int bytes=sqlite3_blob_bytes(blob);length=bytes;
            if(bytes<0) measured=-1;
            else if(is_text && encoding!=R2_EVIDENCE_ENCODING_UTF8) {
                /* Both converters drop a trailing partial unit. Each
                   completed unit emits at least one byte on its own,
                   or joins a surrogate pair that emits four. Allow
                   for a discarded leading BOM as well. Include the
                   field terminator only in the admission comparison. */
                int minimum=bytes/2-1;
                size_t available=rejected?0:remaining-(size_t)total;
                if(utf16_bound && minimum>0 && (size_t)minimum+1>available &&
                    (!compare_turn || minimum>17) &&
                    bytes<=sqlite3_limit(db,SQLITE_LIMIT_LENGTH,-1) &&
                    (int64_t)(bytes&~1)*2+1<=INT_MAX) {
                    /* A lower bound is sufficient only for refusal.
                       It can never become an admitted field length. */
                    length=minimum;
                    if(compare_turn) *turn=0;
                } else {
                    measured=r2_evidence_utf16_cost(blob,bytes,encoding==R2_EVIDENCE_ENCODING_UTF16LE,
                        compare_turn,&length,turn);
                }
            } else if(compare_turn && bytes==17) {
                char turn_bytes[17];
                rc=sqlite3_blob_read(blob,turn_bytes,sizeof(turn_bytes),0);
                if(rc!=SQLITE_OK) measured=-1;
                else *turn=!memcmp(turn_bytes,"conversation_turn",sizeof(turn_bytes));
            }
            if(sqlite3_blob_close(blob)!=SQLITE_OK) return -1;
        }
        if(measured==R2_EVIDENCE_STORAGE_UNSUPPORTED)
            measured=r2_evidence_storage_exact_cost(db,&columns[i],rowid,
                is_text?SQLITE_TEXT:SQLITE_BLOB,compare_turn,&length,turn);
        if(measured) return measured;
        if(rejected) break;
        total+=(int64_t)length+1;
    }
    *out=total;return 0;
#endif
}

/* Metadata and payload SELECTs share the original owner's snapshot.
 * Examine only the bounded metadata page, then fetch exactly its
 * affordable prefix. No raw lookahead or oversized row is selected.
 * The exact native bytes, field types, duplicate identity rejection,
 * byte terminators and cursor/oversize distinction remain authoritative.
 * This bounds selected payload, not SQLite's entire page cache or VM. */
static inline int r2_evidence_read_metadata_mode_sqlite(sqlite3 *db,const char *raw_sql,const char *meta_sql,
    const R2EvidenceStorageColumn *storage,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,size_t budget,size_t fields,R2EvidencePage *page,R2EvidencePayloadLimit *oversized)
{
    /* An active parent SELECT (e.g. native cue observation) already pins
       main even in autocommit mode; do not release its transaction. */
    int own=sqlite3_get_autocommit(db) && sqlite3_txn_state(db,"main")==SQLITE_TXN_NONE;
    if(own && sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    sqlite3_stmt *raw=NULL,*meta=NULL;int status=-1,more=0;
    int64_t ids[R2_EVIDENCE_MAX_PAGE],last=after;
    size_t costs[R2_EVIDENCE_MAX_PAGE],count=0,remaining=budget;
    R2EvidencePayloadLimit rejected={0};
    int rc=SQLITE_OK,encoding=R2_EVIDENCE_ENCODING_UNKNOWN;
    if(storage) {
        encoding=r2_evidence_main_encoding(db);
        if(encoding<0) goto done;
        int compatible=encoding==R2_EVIDENCE_ENCODING_UNKNOWN?0:r2_evidence_snapshot_isolated(db);
        if(compatible!=1) {status=compatible==0?R2_EVIDENCE_STORAGE_UNSUPPORTED:-1;goto done;}
        int shape=r2_evidence_storage_shape(db,storage,fields);
        if(shape!=1) {status=shape==0?R2_EVIDENCE_STORAGE_UNSUPPORTED:-1;goto done;}
    }
    rc=sqlite3_prepare_v2(db,raw_sql,-1,&raw,NULL);
    if(rc!=SQLITE_OK || sqlite3_column_count(raw)!=(int)fields+1) goto done;
    rc=sqlite3_prepare_v2(db,meta_sql,-1,&meta,NULL);
    if(rc!=SQLITE_OK || sqlite3_column_count(meta)!=(storage?(int)(2*fields+1):3) ||
        r2_evidence_bind_range(meta,after,through,(int)limit+1)!=SQLITE_OK) goto done;
    while((rc=sqlite3_step(meta))==SQLITE_ROW) {
        int64_t id=sqlite3_column_int64(meta,0);
        if(sqlite3_column_type(meta,0)!=SQLITE_INTEGER || id<=last || id>through) goto done;
        if(count==limit) {more=1;break;}
        int64_t cost=0;int turn=0;
        if(storage) {
            int measured=r2_evidence_storage_cost(db,meta,storage,fields,owner,encoding,
                remaining,!count && oversized && owner==R2_EVIDENCE_LIFE_LOG,&cost,&turn);
            if(measured) {status=measured;goto done;}
        } else {
            cost=sqlite3_column_int64(meta,1);
            if(sqlite3_column_type(meta,1)!=SQLITE_INTEGER || cost<0) goto done;
        }
        if((uint64_t)cost>(uint64_t)remaining) {
            if(!count) {
                if(oversized && owner==R2_EVIDENCE_LIFE_LOG) {
                    if(!storage) {
                        if(sqlite3_column_type(meta,2)!=SQLITE_INTEGER) goto done;
                        turn=sqlite3_column_int(meta,2);
                    }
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
        if(status==R2_EVIDENCE_STORAGE_UNSUPPORTED) {
            if(sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(db)) status=-1;
        } else if((status==0 || status==R2_EVIDENCE_PAYLOAD_TOO_LARGE) &&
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

static inline int r2_evidence_read_metadata_sqlite(sqlite3 *db,const char *raw_sql,const char *meta_sql,
    R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,size_t budget,size_t fields,
    R2EvidencePage *page,R2EvidencePayloadLimit *oversized)
{return r2_evidence_read_metadata_mode_sqlite(db,raw_sql,meta_sql,NULL,owner,after,through,limit,budget,fields,page,oversized);}

/* Older SQLite and UTF-16 stores may still require exact native payload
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

    const char *sql=NULL,*metadata=NULL,*identity=NULL,*storage_sql=NULL;size_t fields=0;
    const R2EvidenceStorageColumn *storage=NULL;
    if(r2_evidence_queries_all(owner,turns_only,&sql,&metadata,&identity,&storage_sql,&storage,&fields) ||
        fields>R2_EVIDENCE_MAX_FIELDS) return -1;
    int supported=r2_evidence_metadata_supported(connection);
    if(supported<0) return -1;
    if(supported) return r2_evidence_read_metadata_sqlite(connection,sql,metadata,owner,
        after_id,through_id,limit,payload_budget,fields,page,oversized);

#ifndef SQLITE_OMIT_INCRBLOB
    /* The incremental reader uses exact stored lengths for UTF-8 and
       BLOBs. For reviewed UTF-16 builds a stored lower bound can refuse
       an oversized field without reading it. Otherwise measure exact
       UTF-16 cost or use SQLite's single-field conversion for ambiguous
       text and unstored defaults. Unknown shapes use the original reader. */
    if(sqlite3_libversion_number()>=3037000) {
        int result=r2_evidence_read_metadata_mode_sqlite(connection,sql,storage_sql,storage,
            owner,after_id,through_id,limit,payload_budget,fields,page,oversized);
        if(result!=R2_EVIDENCE_STORAGE_UNSUPPORTED) return result;
    }
#endif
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
