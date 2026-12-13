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

int main(void)
{
    turn_discovery();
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
