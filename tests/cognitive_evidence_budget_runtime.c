#include "r2_evidence_identity_sqlite.h"
#include <assert.h>
#include <stdio.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static void turn_discovery(void)
{
    sqlite3 *db=NULL;assert(!sqlite3_open(":memory:",&db));
    sql(db,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time,local_time,monotonic_ms,session_id,category,event_type COLLATE NOCASE,summary,details,source,related_event_id,memory_saved);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id UNIQUE,user_text,assistant_text);"
        "CREATE TABLE r2_log_pending_conversations(event_id PRIMARY KEY,user_text,assistant_text);"
        "INSERT INTO r2_log_events VALUES"
        "(1,NULL,NULL,NULL,NULL,'system','startup',NULL,zeroblob(8388608),NULL,NULL,NULL),"
        "(2,NULL,NULL,NULL,NULL,'conversation','CONVERSATION_TURN',NULL,NULL,NULL,NULL,NULL),"
        "(3,NULL,NULL,NULL,NULL,'conversation',CAST('conversation_turn' AS BLOB),NULL,NULL,NULL,NULL,NULL),"
        "(4,NULL,NULL,NULL,NULL,'conversation','conversation_turn'||char(0),NULL,NULL,NULL,NULL,NULL),"
        "(5,NULL,NULL,NULL,NULL,'legacy','conversation_turn',NULL,NULL,NULL,NULL,NULL),"
        "(6,NULL,NULL,NULL,NULL,'conversation','conversation_turn',NULL,zeroblob(8388608),NULL,NULL,NULL),"
        "(7,NULL,NULL,NULL,NULL,'system','continuity',NULL,NULL,NULL,NULL,NULL),"
        "(8,NULL,NULL,NULL,NULL,'conversation','conversation_turn',NULL,NULL,NULL,NULL,NULL),"
        "(9,NULL,NULL,NULL,NULL,'system','reflection',NULL,NULL,NULL,NULL,NULL);"
        "INSERT INTO r2_log_pending_conversations VALUES(8,'original','reply');");
    R2EvidenceScopedPage p={0};R2EvidenceGeneration g={0};
    assert(!r2_evidence_generation_ensure(db,&g));int writes=sqlite3_total_changes(db);
    assert(r2_evidence_read_scoped_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,0,9,1,1,&p)==R2_EVIDENCE_PAYLOAD_TOO_LARGE);
    assert(p.oversized.id==1 && !p.oversized.conversation_turn);r2_evidence_scoped_release(&p);
    assert(!r2_evidence_read_turn_discovery_sqlite(db,0,9,1,&p));
    assert(!memcmp(p.generation.bytes,g.bytes,16) && p.page.count==1 && p.page.records[0].id==5 && p.page.has_more);
    assert(p.page.records[0].fields[R2_EVIDENCE_LOG_ARCHIVE_ID].type==R2_EVIDENCE_NULL);
    r2_evidence_scoped_release(&p);
    assert(r2_evidence_read_turn_discovery_sqlite(db,5,9,1,&p)==R2_EVIDENCE_PAYLOAD_TOO_LARGE);
    assert(p.oversized.id==6 && p.oversized.conversation_turn);r2_evidence_scoped_release(&p);
    assert(!r2_evidence_read_turn_discovery_sqlite(db,6,9,1,&p));
    assert(p.page.count==1 && p.page.records[0].id==8 && !p.page.has_more);
    assert(p.page.records[0].fields[R2_EVIDENCE_LOG_PENDING_USER].length==8 &&
        !memcmp(p.page.records[0].fields[R2_EVIDENCE_LOG_PENDING_USER].bytes,"original",8));
    r2_evidence_scoped_release(&p);
    assert(!r2_evidence_read_turn_discovery_sqlite(db,8,9,1,&p) && !p.page.count && p.page.next_after_id==8);
    r2_evidence_scoped_release(&p);
    assert(!r2_evidence_read_scoped_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,6,7,1,1,&p) && p.page.count==1 && p.page.records[0].id==7);
    r2_evidence_scoped_release(&p);
    assert(sqlite3_total_changes(db)==writes && sqlite3_close(db)==SQLITE_OK);
}

typedef struct {const char *raw,*metadata,*identity,*storage;int raw_count,metadata_count,identity_count,storage_count,exact_count;char *expanded;} ProjectionTrace;
static int projection_trace(unsigned event,void *context,void *statement,void *unused)
{
    (void)event;(void)unused;
    ProjectionTrace *t=context;sqlite3_stmt *st=statement;
    const char *query=sqlite3_sql(st);
    if(query && !strcmp(query,t->raw)){
        ++t->raw_count;sqlite3_free(t->expanded);t->expanded=sqlite3_expanded_sql(st);
    }else if(query && !strcmp(query,t->metadata)) ++t->metadata_count;
    else if(query && t->identity && !strcmp(query,t->identity)) ++t->identity_count;
    else if(query && t->storage && !strcmp(query,t->storage)) ++t->storage_count;
    else if(query && !strncmp(query,"SELECT \"",8) && strstr(query," WHERE _rowid_=?1;")) ++t->exact_count;
    return 0;
}
static void metadata_projection(void)
{
    sqlite3 *db=NULL;assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    sql(db,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);"
        "INSERT INTO memories VALUES(1,'a'||char(0)||char(128512),x'',NULL,NULL),"
        "(2,CAST(zeroblob(16777216) AS TEXT),NULL,NULL,NULL),(3,'tail',NULL,NULL,NULL);");
    int supported=r2_evidence_metadata_supported(db);assert(supported>=0);
    ProjectionTrace trace={0};size_t fields=0;
    const R2EvidenceStorageColumn *storage=NULL;
    assert(!r2_evidence_queries_all(R2_EVIDENCE_MEMORY,0,&trace.raw,&trace.metadata,&trace.identity,&trace.storage,&storage,&fields));
    assert(fields==R2_EVIDENCE_MEMORY_FIELDS);
    assert(sqlite3_trace_v2(db,SQLITE_TRACE_STMT,projection_trace,&trace)==SQLITE_OK);
    R2EvidencePage p={0};
    assert(!r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,0,3,1,8,&p));
    assert(p.count==1 && p.next_after_id==1 && p.has_more);
    assert(p.records[0].fields[0].length==6 && !memcmp(p.records[0].fields[0].bytes,"a\0\xf0\x9f\x98\x80",6));
    assert(p.records[0].fields[1].type==R2_EVIDENCE_BLOB && p.records[0].fields[1].length==0);
    if(supported){
        assert(trace.metadata_count==1 && trace.raw_count==1 && trace.expanded);
        assert(strstr(trace.expanded,"id>0 AND id<=1 ORDER BY id LIMIT 1;") && !trace.identity_count);
    } else if(trace.storage_count) {
        assert(trace.storage_count==1 && trace.raw_count==1 && !trace.metadata_count && !trace.identity_count &&
            trace.expanded && strstr(trace.expanded,"id>0 AND id<=1 ORDER BY id LIMIT 1;"));
    } else {
        assert(trace.raw_count==1 && !trace.metadata_count && trace.identity_count==1 &&
            trace.expanded && strstr(trace.expanded,"id>0 AND id<=3 ORDER BY id LIMIT 1;"));
    }
    r2_evidence_release(&p);
    trace.raw_count=trace.metadata_count=0;
    assert(r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,1,3,2,8,&p)==R2_EVIDENCE_PAYLOAD_TOO_LARGE);
    assert(!p.records && sqlite3_get_autocommit(db));
    if(supported)assert(trace.metadata_count==1 && trace.raw_count==0);
    /* A later oversized row must not leak into the payload SELECT. */
    trace.raw_count=trace.metadata_count=0;
    assert(!r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,0,3,3,8,&p));
    assert(p.count==1 && p.has_more && p.next_after_id==1);
    if(supported)assert(trace.metadata_count==1 && trace.raw_count==1 &&
        strstr(trace.expanded,"id>0 AND id<=1 ORDER BY id LIMIT 1;"));
    r2_evidence_release(&p);
#ifndef SQLITE_OMIT_INCRBLOB
    /* Force the old UTF-8 stored-length path even on current SQLite. */
    if(sqlite3_libversion_number()>=3037000) {
        trace.raw_count=trace.storage_count=0;
        assert(!r2_evidence_read_metadata_mode_sqlite(db,trace.raw,trace.storage,storage,
            R2_EVIDENCE_MEMORY,0,3,3,8,fields,&p,NULL));
        assert(p.count==1 && p.has_more && p.next_after_id==1 &&
            p.records[0].fields[0].length==6 && p.records[0].fields[1].length==0 &&
            trace.storage_count==1 && trace.raw_count==1 &&
            strstr(trace.expanded,"id>0 AND id<=1 ORDER BY id LIMIT 1;"));
        r2_evidence_release(&p);trace.raw_count=trace.storage_count=0;
        assert(r2_evidence_read_metadata_mode_sqlite(db,trace.raw,trace.storage,storage,
            R2_EVIDENCE_MEMORY,1,3,3,8,fields,&p,NULL)==R2_EVIDENCE_PAYLOAD_TOO_LARGE);
        assert(!p.records && !trace.raw_count && trace.storage_count==1 && sqlite3_get_autocommit(db));
    }
#endif
    /* A parent SELECT already owns its snapshot even in autocommit. */
    sqlite3_stmt *parent=NULL;
    assert(sqlite3_prepare_v2(db,"SELECT id FROM memories ORDER BY id;",-1,&parent,NULL)==SQLITE_OK);
    assert(sqlite3_step(parent)==SQLITE_ROW && sqlite3_get_autocommit(db));
    assert(!r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,2,3,1,5,&p));
    assert(p.count==1 && p.records[0].id==3 && sqlite3_get_autocommit(db));
    assert(sqlite3_step(parent)==SQLITE_ROW && sqlite3_column_int64(parent,0)==2);
    r2_evidence_release(&p);assert(sqlite3_finalize(parent)==SQLITE_OK);
    sql(db,"BEGIN;");
    assert(!r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,2,3,1,5,&p));
    assert(!sqlite3_get_autocommit(db));r2_evidence_release(&p);sql(db,"ROLLBACK;");
    /* Read-uncommitted mode deliberately retains the original
       single-statement raw lookahead; two reads may not be isolated. */
    sql(db,"PRAGMA read_uncommitted=ON;");
    trace.raw_count=trace.metadata_count=trace.identity_count=trace.storage_count=0;
    assert(!r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,0,3,1,8,&p));
    assert(p.count==1 && p.has_more && trace.raw_count==1 && !trace.metadata_count &&
        !trace.identity_count && !trace.storage_count && trace.expanded && strstr(trace.expanded,"LIMIT 2;"));
    r2_evidence_release(&p);
    assert(sqlite3_trace_v2(db,0,NULL,NULL)==SQLITE_OK);sqlite3_free(trace.expanded);
    assert(sqlite3_close(db)==SQLITE_OK);
    /* UTF-16 disk lengths are not the adapter's UTF-8 byte budget. */
    assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    sql(db,"PRAGMA encoding='UTF-16le';CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);"
        "INSERT INTO memories VALUES(1,'a'||char(0)||char(128512),x'',NULL,NULL),"
        "(2,zeroblob(16777216),NULL,NULL,NULL);");
    assert(r2_evidence_metadata_supported(db)==0);
    trace.raw_count=trace.metadata_count=trace.identity_count=trace.storage_count=trace.exact_count=0;trace.expanded=NULL;
    assert(sqlite3_trace_v2(db,SQLITE_TRACE_STMT,projection_trace,&trace)==SQLITE_OK);
    assert(!r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,0,2,1,8,&p));
    assert(p.count==1 && p.records[0].fields[0].length==6 && p.has_more);
    assert(trace.raw_count==1 && !trace.metadata_count && trace.expanded);
#ifndef SQLITE_OMIT_INCRBLOB
    if(sqlite3_libversion_number()>=3037000)
        assert(trace.storage_count==1 && trace.exact_count==1 && !trace.identity_count &&
            strstr(trace.expanded,"id>0 AND id<=1 ORDER BY id LIMIT 1;"));
    else
#endif
        assert(trace.identity_count==1 && !trace.storage_count &&
            strstr(trace.expanded,"id>0 AND id<=2 ORDER BY id LIMIT 1;"));
    assert(sqlite3_get_autocommit(db));r2_evidence_release(&p);
    assert(sqlite3_trace_v2(db,0,NULL,NULL)==SQLITE_OK);sqlite3_free(trace.expanded);
    assert(sqlite3_close(db)==SQLITE_OK);
}

static void metadata_join(void)
{
    sqlite3 *db=NULL;assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    sql(db,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id,user_text,assistant_text);"
        "CREATE INDEX archive_event ON r2_log_conversations(event_id);"
        "CREATE TABLE r2_log_pending_conversations(event_id PRIMARY KEY,user_text,assistant_text);"
        "INSERT INTO r2_log_events(id,event_type) VALUES(1,'conversation_turn'),(2,'conversation_turn'),(3,'conversation_turn');"
        "INSERT INTO r2_log_conversations VALUES(11,1,'old','answer'),(22,2,CAST(zeroblob(16777216) AS TEXT),'answer');"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'new','reply');");
    int supported=r2_evidence_metadata_supported(db);assert(supported>=0);
    ProjectionTrace trace={0};size_t fields=0;
    const R2EvidenceStorageColumn *storage=NULL;
    assert(!r2_evidence_queries_all(R2_EVIDENCE_LIFE_LOG,1,&trace.raw,&trace.metadata,&trace.identity,&trace.storage,&storage,&fields));
    assert(sqlite3_trace_v2(db,SQLITE_TRACE_STMT,projection_trace,&trace)==SQLITE_OK);
    R2EvidencePage p={0};R2EvidencePayloadLimit large={0};
    assert(!r2_evidence_read_snapshot_budget_mode_sqlite(db,R2_EVIDENCE_LIFE_LOG,0,3,3,100,&p,&large,1));
    assert(p.count==1 && p.next_after_id==1 && p.has_more);
    assert(p.records[0].fields[R2_EVIDENCE_LOG_ARCHIVE_ID].integer==11);
    assert(p.records[0].fields[R2_EVIDENCE_LOG_ARCHIVE_USER].length==3);
    assert(p.records[0].fields[R2_EVIDENCE_LOG_PENDING_USER].length==3);
    if(supported)assert(trace.metadata_count==1 && trace.raw_count==1 &&
        strstr(trace.expanded,"e.id>0 AND e.id<=1"));
    r2_evidence_release(&p);trace.raw_count=trace.metadata_count=0;
    assert(r2_evidence_read_snapshot_budget_mode_sqlite(db,R2_EVIDENCE_LIFE_LOG,1,3,3,100,&p,&large,1)==R2_EVIDENCE_PAYLOAD_TOO_LARGE);
    assert(large.id==2 && large.conversation_turn && !p.records);
    if(supported)assert(trace.metadata_count==1 && trace.raw_count==0);
#ifndef SQLITE_OMIT_INCRBLOB
    if(sqlite3_libversion_number()>=3037000) {
        trace.raw_count=trace.storage_count=0;
        assert(!r2_evidence_read_metadata_mode_sqlite(db,trace.raw,trace.storage,storage,
            R2_EVIDENCE_LIFE_LOG,0,3,3,100,fields,&p,&large));
        assert(p.count==1 && p.has_more && p.records[0].fields[R2_EVIDENCE_LOG_ARCHIVE_ID].integer==11 &&
            p.records[0].fields[R2_EVIDENCE_LOG_ARCHIVE_USER].length==3 &&
            p.records[0].fields[R2_EVIDENCE_LOG_PENDING_USER].length==3 &&
            trace.raw_count==1 && trace.storage_count==1);
        r2_evidence_release(&p);trace.raw_count=trace.storage_count=0;
        assert(r2_evidence_read_metadata_mode_sqlite(db,trace.raw,trace.storage,storage,
            R2_EVIDENCE_LIFE_LOG,1,3,3,100,fields,&p,&large)==R2_EVIDENCE_PAYLOAD_TOO_LARGE);
        assert(!p.records && large.id==2 && large.conversation_turn &&
            !trace.raw_count && trace.storage_count==1);
    }
#endif
    /* Duplicate joined identities remain malformed, even in lookahead. */
    sql(db,"INSERT INTO r2_log_conversations VALUES(12,1,'duplicate','reply');");
    assert(r2_evidence_read_snapshot_budget_mode_sqlite(db,R2_EVIDENCE_LIFE_LOG,0,3,1,100,&p,&large,1)==-1);
    assert(!p.records);
    /* Force the isolated legacy reader even on current SQLite, using a
       UTF-16 database. The ID-only projection must retain duplicate
       joined rows rather than hiding them behind the next ID cursor. */
    assert(sqlite3_trace_v2(db,0,NULL,NULL)==SQLITE_OK);sqlite3_free(trace.expanded);
    assert(sqlite3_close(db)==SQLITE_OK);
    assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    sql(db,"PRAGMA encoding='UTF-16le';"
        "CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id,user_text,assistant_text);"
        "CREATE TABLE r2_log_pending_conversations(event_id PRIMARY KEY,user_text,assistant_text,_rowid_ INTEGER);"
        "INSERT INTO r2_log_events(id,event_type) VALUES(1,'conversation_turn'),(2,'conversation_turn');"
        "INSERT INTO r2_log_conversations VALUES(11,1,'one'||char(0),'answer'),(12,1,'duplicate','reply');");
    trace.raw_count=trace.metadata_count=trace.identity_count=0;trace.expanded=NULL;
    assert(sqlite3_trace_v2(db,SQLITE_TRACE_STMT,projection_trace,&trace)==SQLITE_OK);
    assert(r2_evidence_read_snapshot_budget_mode_sqlite(db,R2_EVIDENCE_LIFE_LOG,0,2,1,100,&p,&large,1)==-1);
    assert(!p.records && sqlite3_get_autocommit(db) && trace.raw_count==1 &&
        trace.identity_count==1 && !trace.metadata_count);
    assert(sqlite3_trace_v2(db,0,NULL,NULL)==SQLITE_OK);sqlite3_free(trace.expanded);
    assert(sqlite3_close(db)==SQLITE_OK);
}

static void utf16_projection(void)
{
#ifndef SQLITE_OMIT_INCRBLOB
    if(sqlite3_libversion_number()<3037000) return;
    for(int big_endian=0;big_endian<2;big_endian++) {
        sqlite3 *db=NULL;assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
        sql(db,big_endian?"PRAGMA encoding='UTF-16be';":"PRAGMA encoding='UTF-16le';");
        sql(db,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved);"
            "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id,user_text,assistant_text);"
            "CREATE INDEX archive_event ON r2_log_conversations(event_id);"
            "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text,assistant_text);"
            "INSERT INTO r2_log_events(id,event_type,details) VALUES"
            "(1,'conversation_turn','ok'),"
            "(2,'conversation_turn',replace(hex(zeroblob(4097)),'0','a')),"
            "(3,'conversation_turn',replace(hex(zeroblob(1023)),'0','a')||'a'||char(128512,233,30028)),"
            "(4,'conversation_turn',replace(hex(zeroblob(1024)),'0','a')||char(0));"
            "INSERT INTO r2_log_events(id,event_type,summary,details) VALUES"
            "(5,'conversation_turn',replace(hex(zeroblob(2048)),'0','a'),'ambiguous'||char(0));"
            "INSERT INTO r2_log_events(id,utc_time,local_time,event_type) VALUES"
            "(6,replace(hex(zeroblob(2048)),'0','a'),'ambiguous'||char(0),'conversation_turn'),"
            "(7,replace(hex(zeroblob(2048)),'0','a'),'ambiguous'||char(0),zeroblob(8192));"
            "INSERT INTO r2_log_events(id,event_type) VALUES(8,'conversation_turn'),(9,'conversation_turn');"
            "INSERT INTO r2_log_events(id,utc_time,event_type) VALUES"
            "(10,replace(hex(zeroblob(2048)),'0','a'),replace(hex(zeroblob(2048)),'0','a')||char(0));"
            "INSERT INTO r2_log_events(id,event_type,details) VALUES(11,'conversation_turn','12345678');"
            "INSERT INTO r2_log_conversations VALUES(80,8,replace(hex(zeroblob(8192)),'0','a')||char(0),zeroblob(32768)),"
            "(90,9,'a'||char(0)||char(128512),'reply');"
            "INSERT INTO r2_log_pending_conversations VALUES(9,'new','pending');");
        ProjectionTrace trace={0};size_t fields=0;
        const R2EvidenceStorageColumn *storage=NULL;
        assert(!r2_evidence_queries_all(R2_EVIDENCE_LIFE_LOG,0,&trace.raw,&trace.metadata,
            &trace.identity,&trace.storage,&storage,&fields));
        assert(sqlite3_trace_v2(db,SQLITE_TRACE_STMT,projection_trace,&trace)==SQLITE_OK);
        R2EvidencePage page={0};R2EvidencePayloadLimit oversized={0};
        assert(!r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,0,2,2,21,&page,&oversized));
        assert(page.count==1 && page.records[0].id==1 && page.next_after_id==1 && page.has_more &&
            trace.storage_count==1 && trace.raw_count==1 && !trace.identity_count);
        r2_evidence_release(&page);trace.raw_count=trace.storage_count=0;
        assert(r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,1,2,1,8212,&page,&oversized)==
            R2_EVIDENCE_PAYLOAD_TOO_LARGE);
        assert(!page.records && oversized.id==2 && oversized.conversation_turn &&
            trace.storage_count==1 && !trace.raw_count && sqlite3_get_autocommit(db));
        trace.raw_count=trace.storage_count=0;
        assert(!r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,1,2,1,8213,&page,&oversized));
        assert(page.count==1 && page.records[0].id==2 && page.records[0].fields[7].length==8194 &&
            !page.has_more && trace.storage_count==1 && trace.raw_count==1 && !oversized.id);
        r2_evidence_release(&page);
        /* A supplementary code point uses four bytes. Its two UTF-16
           units can cross the 4 KiB read boundary. BMP text contributes
           two and three bytes independently of native byte order. */
        trace.raw_count=trace.storage_count=0;
        assert(r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,2,3,1,2074,&page,&oversized)==
            R2_EVIDENCE_PAYLOAD_TOO_LARGE);
        assert(!page.records && oversized.id==3 && oversized.conversation_turn &&
            trace.storage_count==1 && !trace.raw_count);
        trace.raw_count=trace.storage_count=0;
        assert(!r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,2,3,1,2075,&page,&oversized));
        assert(page.count==1 && page.records[0].fields[7].length==2056 &&
            !memcmp(page.records[0].fields[7].bytes+2047,"\xf0\x9f\x98\x80\xc3\xa9\xe7\x95\x8c",9) &&
            trace.storage_count==1 && trace.raw_count==1 && !oversized.id);
        r2_evidence_release(&page);
        trace.raw_count=trace.storage_count=trace.exact_count=0;
        assert(r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,3,4,1,100,&page,&oversized)==
            R2_EVIDENCE_PAYLOAD_TOO_LARGE);
        assert(!page.records && oversized.id==4 && oversized.conversation_turn &&
            trace.storage_count==1 &&
            trace.exact_count==!r2_evidence_utf16_stored_bound_supported() &&
            !trace.raw_count && sqlite3_get_autocommit(db));
        trace.raw_count=trace.storage_count=trace.exact_count=0;
        assert(r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,3,4,1,2067,&page,&oversized)==
            R2_EVIDENCE_PAYLOAD_TOO_LARGE);
        assert(!page.records && oversized.id==4 && oversized.conversation_turn &&
            trace.storage_count==1 && trace.exact_count==1 && !trace.raw_count);
        trace.raw_count=trace.storage_count=trace.exact_count=0;
        assert(!r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,3,4,1,2068,&page,&oversized));
        const R2EvidenceField *ambiguous=&page.records[0].fields[7];
        assert(page.count==1 && page.next_after_id==4 && !page.has_more && !oversized.id &&
            ambiguous->length==2049 && ambiguous->bytes[2047]=='a' && ambiguous->bytes[2048]==0 &&
            trace.storage_count==1 && trace.exact_count==1 && trace.raw_count==1);
        r2_evidence_release(&page);
        /* Exact prefix rejection must not fall back because an
           unneeded later field has ambiguous UTF-16 storage. Retain
           exact turn reporting even when the rejection precedes it. */
        for(int64_t id=5;id<=7;id++) {
            trace.raw_count=trace.storage_count=0;
            assert(r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,id-1,id,1,100,&page,&oversized)==
                R2_EVIDENCE_PAYLOAD_TOO_LARGE);
            assert(!page.records && oversized.id==id && oversized.conversation_turn==(id!=7) &&
                trace.storage_count==1 && !trace.raw_count && sqlite3_get_autocommit(db));
        }
        trace.raw_count=trace.storage_count=0;
        assert(!r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,0,7,7,21,&page,&oversized));
        assert(page.count==1 && page.next_after_id==1 && page.has_more && !oversized.id &&
            trace.storage_count==1 && trace.raw_count==1);
        r2_evidence_release(&page);
        /* The other archived field and raw joined row are never
           selected on refusal. Admitted archive and pending bytes
           remain separately readable. */
        trace.raw_count=trace.storage_count=trace.exact_count=0;
        assert(r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,7,9,2,100,&page,&oversized)==
            R2_EVIDENCE_PAYLOAD_TOO_LARGE);
        assert(!page.records && oversized.id==8 && oversized.conversation_turn &&
            trace.storage_count==1 &&
            trace.exact_count==!r2_evidence_utf16_stored_bound_supported() && !trace.raw_count);
        trace.raw_count=trace.storage_count=trace.exact_count=0;
        assert(!r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,8,9,1,100,&page,&oversized));
        assert(page.count==1 && page.next_after_id==9 && !page.has_more &&
            page.records[0].fields[R2_EVIDENCE_LOG_ARCHIVE_USER].length==6 &&
            !memcmp(page.records[0].fields[R2_EVIDENCE_LOG_ARCHIVE_USER].bytes,"a\0\xf0\x9f\x98\x80",6) &&
            page.records[0].fields[R2_EVIDENCE_LOG_PENDING_USER].length==3 &&
            !memcmp(page.records[0].fields[R2_EVIDENCE_LOG_PENDING_USER].bytes,"new",3) &&
            trace.storage_count==1 && trace.exact_count==1 && trace.raw_count==1);
        r2_evidence_release(&page);
        trace.raw_count=trace.storage_count=trace.exact_count=0;
        assert(r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,9,10,1,100,&page,&oversized)==
            R2_EVIDENCE_PAYLOAD_TOO_LARGE);
        assert(!page.records && oversized.id==10 && !oversized.conversation_turn &&
            trace.storage_count==1 &&
            trace.exact_count==!r2_evidence_utf16_stored_bound_supported() && !trace.raw_count);
        /* Inject malformed native UTF-16 without passing through a
           binding conversion. Derive its exact accepted bytes from
           SQLite itself, since invalid sequences vary by build. */
        const unsigned units[]={0xfeff,0xdc00,'a',0xd800,'b',0xffff,0,'z'};
        unsigned char native[2*sizeof(units)/sizeof(*units)];
        for(size_t i=0;i<sizeof(units)/sizeof(*units);i++) {
            native[2*i+big_endian]=(unsigned char)units[i];
            native[2*i+!big_endian]=(unsigned char)(units[i]>>8);
        }
        sqlite3_blob *blob=NULL;
        assert(sqlite3_blob_open(db,"main","r2_log_events","details",11,1,&blob)==SQLITE_OK &&
            sqlite3_blob_bytes(blob)==(int)sizeof(native) &&
            sqlite3_blob_write(blob,native,sizeof(native),0)==SQLITE_OK &&
            sqlite3_blob_close(blob)==SQLITE_OK);
        sqlite3_stmt *exact=NULL;
        assert(sqlite3_prepare_v2(db,"SELECT details FROM r2_log_events WHERE id=11;",-1,&exact,NULL)==SQLITE_OK &&
            sqlite3_step(exact)==SQLITE_ROW);
        const unsigned char *converted=sqlite3_column_text(exact,0);
        int converted_bytes=sqlite3_column_bytes(exact,0);
        unsigned char expected[4*sizeof(units)/sizeof(*units)];
        assert(converted && converted_bytes>0 && converted_bytes<=(int)sizeof(expected));
        memcpy(expected,converted,(size_t)converted_bytes);
        assert(sqlite3_step(exact)==SQLITE_DONE && sqlite3_finalize(exact)==SQLITE_OK);
        size_t exact_budget=(size_t)converted_bytes+19; /* tag and both terminators */
        sql(db,"BEGIN;");
        assert(r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,10,11,1,exact_budget-1,&page,&oversized)==
            R2_EVIDENCE_PAYLOAD_TOO_LARGE);
        assert(!page.records && oversized.id==11 && oversized.conversation_turn &&
            !sqlite3_get_autocommit(db) && !sqlite3_next_stmt(db,NULL));
        assert(!r2_evidence_read_snapshot_budget_detail_sqlite(db,R2_EVIDENCE_LIFE_LOG,10,11,1,exact_budget,&page,&oversized));
        assert(page.count==1 && page.next_after_id==11 && !page.has_more && !oversized.id &&
            page.records[0].fields[7].length==(size_t)converted_bytes &&
            !memcmp(page.records[0].fields[7].bytes,expected,(size_t)converted_bytes) &&
            !sqlite3_get_autocommit(db) && !sqlite3_next_stmt(db,NULL));
        r2_evidence_release(&page);sql(db,"ROLLBACK;");
        assert(sqlite3_trace_v2(db,0,NULL,NULL)==SQLITE_OK);sqlite3_free(trace.expanded);
        assert(sqlite3_close(db)==SQLITE_OK);
    }
#endif
}

static void storage_shape_fallback(void)
{
#ifndef SQLITE_OMIT_INCRBLOB
    if(sqlite3_libversion_number()<3037000) return;
    sqlite3 *db=NULL;assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    sql(db,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at,_rowid_ INTEGER);"
        "INSERT INTO memories VALUES(1,'exact','cat',NULL,NULL,999);");
    const char *raw=NULL,*metadata=NULL,*storage_sql=NULL;
    const R2EvidenceStorageColumn *storage=NULL;size_t fields=0;R2EvidencePage p={0};
    assert(!r2_evidence_queries_all(R2_EVIDENCE_MEMORY,0,&raw,&metadata,NULL,&storage_sql,&storage,&fields));
    assert(r2_evidence_read_metadata_mode_sqlite(db,raw,storage_sql,storage,
        R2_EVIDENCE_MEMORY,0,1,1,16,fields,&p,NULL)==R2_EVIDENCE_STORAGE_UNSUPPORTED);
    assert(!p.records && sqlite3_get_autocommit(db));
    assert(!r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,0,1,1,16,&p));
    assert(p.count==1 && p.records[0].fields[0].length==5);
    r2_evidence_release(&p);sql(db,"DROP TABLE memories;"
        "CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at) WITHOUT ROWID;"
        "INSERT INTO memories VALUES(1,'exact','cat',NULL,NULL);");
    assert(r2_evidence_read_metadata_mode_sqlite(db,raw,storage_sql,storage,
        R2_EVIDENCE_MEMORY,0,1,1,16,fields,&p,NULL)==R2_EVIDENCE_STORAGE_UNSUPPORTED);
    assert(!p.records && sqlite3_get_autocommit(db));
    assert(!r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,0,1,1,16,&p));
    assert(p.count==1 && p.records[0].fields[0].length==5);
    r2_evidence_release(&p);sql(db,"DROP TABLE memories;"
        "CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at);"
        "INSERT INTO memories VALUES(1,'exact','cat',NULL);"
        "ALTER TABLE memories ADD COLUMN updated_at TEXT DEFAULT 'legacy';");
    /* The SQL default is logically present but may have no physical
       serial value in an older row. Read its exact SQLite value. */
    assert(!r2_evidence_read_metadata_mode_sqlite(db,raw,storage_sql,storage,
        R2_EVIDENCE_MEMORY,0,1,1,32,fields,&p,NULL));
    assert(p.count==1 && p.records[0].fields[R2_EVIDENCE_MEMORY_UPDATED].length==6 &&
        !memcmp(p.records[0].fields[R2_EVIDENCE_MEMORY_UPDATED].bytes,"legacy",6) && sqlite3_get_autocommit(db));
    r2_evidence_release(&p);
    assert(!r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,0,1,1,32,&p));
    assert(p.count==1 && p.records[0].fields[R2_EVIDENCE_MEMORY_UPDATED].length==6 &&
        !memcmp(p.records[0].fields[R2_EVIDENCE_MEMORY_UPDATED].bytes,"legacy",6));
    r2_evidence_release(&p);assert(sqlite3_close(db)==SQLITE_OK);
#endif
}

int main(void)
{
    turn_discovery();
    metadata_projection();
    metadata_join();
    utf16_projection();
    storage_shape_fallback();
    sqlite3 *db=NULL;assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    sql(db,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);"
        "INSERT INTO memories VALUES(1,'abc','x',NULL,NULL),(3,'d'||char(0)||'e',x'00ff',NULL,NULL),"
        "(5,NULL,42,NULL,NULL),(6,zeroblob(8388608),NULL,NULL,NULL);");
    R2EvidencePage p={0};
    assert(r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,0,5,3,6,&p)==0);
    assert(p.count==1 && p.next_after_id==1 && p.has_more && p.records[0].fields[0].length==3);
    r2_evidence_release(&p);
    /* Second row needs seven bytes including both terminators. A partial
     * copy must be freed and never returned as a truncated observation. */
    assert(r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,1,5,3,6,&p)==R2_EVIDENCE_PAYLOAD_TOO_LARGE);
    assert(!p.records && !p.count && !p.next_after_id && !p.has_more);
    assert(r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,0,5,3,12,&p)==0);
    assert(p.count==1 && p.has_more && p.next_after_id==1);
    r2_evidence_release(&p);
    assert(r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,1,5,3,7,&p)==0);
    assert(p.count==2 && !p.has_more && p.next_after_id==5);
    assert(p.records[0].fields[0].length==3 && !memcmp(p.records[0].fields[0].bytes,"d\0e",3));
    assert(p.records[0].fields[1].type==R2_EVIDENCE_BLOB && p.records[0].fields[1].length==2);
    assert(p.records[1].fields[1].integer==42);
    r2_evidence_release(&p);
    assert(r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,3,5,1,0,&p)==0 && p.count==1);
    r2_evidence_release(&p);
    assert(r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,5,5,1,0,&p)==0 && !p.count);
    r2_evidence_release(&p);
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(db,&g)==0);
    int writes=sqlite3_total_changes(db);
    R2EvidenceScopedPage scoped={0};
    assert(r2_evidence_read_scoped_sqlite(db,R2_EVIDENCE_MEMORY,0,6,4,&scoped)==0);
    assert(scoped.page.count==3 && scoped.page.next_after_id==5 && scoped.page.has_more);
    r2_evidence_scoped_release(&scoped);
    assert(r2_evidence_read_scoped_sqlite(db,R2_EVIDENCE_MEMORY,5,6,1,&scoped)==-1);
    assert(!scoped.page.records && !r2_evidence_generation_valid(&scoped.generation) && sqlite3_get_autocommit(db));
    /* Explicit internal larger-budget read proves the original is intact. */
    assert(r2_evidence_read_snapshot_budget_sqlite(db,R2_EVIDENCE_MEMORY,5,6,1,8388609,&p)==0 && p.count==1);
    assert(p.records[0].fields[0].type==R2_EVIDENCE_BLOB && p.records[0].fields[0].length==8388608);
    r2_evidence_release(&p);
    assert(sqlite3_total_changes(db)==writes && sqlite3_close(db)==SQLITE_OK);
    puts("Cognitive evidence payload budget fixture passed.");return 0;
}
