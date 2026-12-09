/* Phase A fixture: exact owner-scoped snapshots, without changing legacy data.
 * cc -std=c11 -Wall -Wextra -Werror -I. tests/cognitive_evidence_runtime.c -lsqlite3 -o /tmp/r2-evidence-test
 */
#include "r2_evidence_sqlite.h"
#include <assert.h>
#include <stdio.h>

static void sql(sqlite3 *db, const char *statement)
{
    char *error = NULL;
    int rc = sqlite3_exec(db, statement, NULL, NULL, &error);
    if (rc != SQLITE_OK) fprintf(stderr, "%s\n", error ? error : "SQLite failure");
    sqlite3_free(error);
    assert(rc == SQLITE_OK);
}

int main(void)
{
    sqlite3 *db = NULL;
    R2EvidencePage p = {0}, q = {0};
    assert(sqlite3_open(":memory:", &db) == SQLITE_OK);
    sql(db, "CREATE TABLE memories(id INTEGER PRIMARY KEY,memory TEXT,category TEXT,created_at TEXT,updated_at TEXT);"
            "INSERT INTO memories VALUES(1,'same','test','a','b'),(2,'same','test','a','b'),"
            "(4,'prefix'||char(0)||'tail','test','a','b'),(5,x'0041',NULL,'a','b'),"
            "(6,x'',NULL,'a','b');"
            "CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,"
            "monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,"
            "details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
            "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
            "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
            "INSERT INTO r2_log_events VALUES(1,'utc','local',12,7,'conversation','turn','preview',NULL,'core',NULL,0);"
            "INSERT INTO r2_log_conversations VALUES(33,1,'original'||char(0)||'tail','reply');"
            "INSERT INTO r2_log_pending_conversations VALUES(1,'pending','pending reply');");
    sql(db,"CREATE TABLE diary_entries(id INTEGER PRIMARY KEY,entry TEXT,created_at TEXT);"
            "CREATE TABLE r2_diary_entry_links(diary_entry_id INTEGER PRIMARY KEY,log_event_id INTEGER,"
            "relationship TEXT,linked_at TEXT,memory_indexed INTEGER);"
            "CREATE TABLE r2_diary_pending_reflections(diary_entry_id INTEGER PRIMARY KEY,speech_count INTEGER);"
            "CREATE TABLE r2_diary_pending_reflection_tool(diary_entry_id INTEGER PRIMARY KEY,result TEXT);"
            "CREATE TABLE r2_diary_pending_mirrors(diary_entry_id INTEGER PRIMARY KEY);"
            "INSERT INTO diary_entries VALUES(1,'reflection','a'),(2,'reflection','a');"
            "INSERT INTO r2_diary_entry_links VALUES(1,1,'reflection','b',1);"
            "INSERT INTO r2_diary_pending_reflections VALUES(2,3);"
            "INSERT INTO r2_diary_pending_reflection_tool VALUES(2,'tool result');"
            "INSERT INTO r2_diary_pending_mirrors VALUES(2);"
            "CREATE TABLE r2_visual_experiences(id INTEGER PRIMARY KEY,created_utc TEXT,source TEXT,"
            "image_path TEXT,model TEXT,prompt TEXT,description TEXT,width INTEGER,height INTEGER,"
            "frame_number INTEGER,frame_timestamp INTEGER,life_log_event_id INTEGER);"
            "INSERT INTO r2_visual_experiences VALUES(1,'a','camera','old.jpg','vision',NULL,'observed',640,480,12,100,1);"
            "CREATE TABLE r2_sensory_journal(event_id INTEGER PRIMARY KEY,journal_kind TEXT,indexed_utc TEXT);"
            "CREATE TABLE r2_sensory_journal_diary_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER,linked_utc TEXT);"
            "CREATE TABLE r2_sensory_journal_reflection_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER);"
            "INSERT INTO r2_sensory_journal VALUES(1,'conversation','a');"
            "INSERT INTO r2_sensory_journal_diary_links VALUES(1,1,'b');"
            "INSERT INTO r2_sensory_journal_reflection_links VALUES(1,2);"
            "CREATE TABLE r2_log_links(id INTEGER PRIMARY KEY,from_event_id INTEGER,to_event_id INTEGER,"
            "relationship TEXT,notes TEXT,created_utc TEXT);"
            "INSERT INTO r2_log_links VALUES(1,7,2,'supports','original direction','a'),"
            "(2,7,2,'describes',NULL,'b');");
    int writes = sqlite3_total_changes(db);

    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_MEMORY,0,INT64_MAX,2,&p)==0);
    assert(p.count==2 && p.has_more && p.next_after_id==2);
    assert(p.records[0].id==1 && p.records[1].id==2);
    assert(p.records[0].owner==R2_EVIDENCE_MEMORY);
    assert(p.records[0].fields[0].length==4 && !memcmp(p.records[0].fields[0].bytes,"same",4));
    r2_evidence_release(&p);
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_MEMORY,2,5,2,&p)==0);
    assert(p.count==2 && !p.has_more && p.next_after_id==5);
    assert(p.records[0].id==4 && p.records[1].id==5);
    assert(p.records[0].fields[0].type==R2_EVIDENCE_TEXT);
    assert(p.records[0].fields[0].length==11 && !memcmp(p.records[0].fields[0].bytes,"prefix\0tail",11));
    assert(p.records[1].fields[0].type==R2_EVIDENCE_BLOB && p.records[1].fields[0].length==2);
    assert(!memcmp(p.records[1].fields[0].bytes,"\0A",2));
    assert(p.records[1].fields[1].type==R2_EVIDENCE_NULL);
    r2_evidence_release(&p);
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_MEMORY,5,6,1,&p)==0);
    assert(p.count==1 && p.records[0].fields[0].type==R2_EVIDENCE_BLOB &&
           p.records[0].fields[0].length==0);
    r2_evidence_release(&p);

    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_MEMORY,0,1,1,&p)==0);
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_LIFE_LOG,0,1,1,&q)==0);
    assert(p.count==1 && q.count==1 && p.records[0].id==q.records[0].id);
    assert(p.records[0].owner!=q.records[0].owner);
    assert(q.records[0].fields[R2_EVIDENCE_LOG_ARCHIVE_ID].integer==33);
    assert(q.records[0].fields[R2_EVIDENCE_LOG_ARCHIVE_USER].length==13);
    assert(!memcmp(q.records[0].fields[R2_EVIDENCE_LOG_ARCHIVE_USER].bytes,"original\0tail",13));
    assert(!strcmp((char *)q.records[0].fields[R2_EVIDENCE_LOG_PENDING_USER].bytes,"pending"));
    assert(q.records[0].fields[R2_EVIDENCE_LOG_DETAILS].type==R2_EVIDENCE_NULL);
    assert(q.records[0].fields[R2_EVIDENCE_LOG_MONOTONIC].integer==12);
    assert(sqlite3_total_changes(db)==writes);
    r2_evidence_release(&q);

    /* Each representation retains its own identity and explicit owner links. */
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_DIARY,0,2,2,&q)==0);
    assert(q.count==2 && !q.has_more && q.records[0].owner==R2_EVIDENCE_DIARY);
    assert(q.records[0].fields[R2_EVIDENCE_DIARY_LOG_ID].integer==1);
    assert(q.records[1].fields[R2_EVIDENCE_DIARY_LOG_ID].type==R2_EVIDENCE_NULL);
    assert(q.records[1].fields[R2_EVIDENCE_DIARY_PENDING_SPEECH_COUNT].integer==3);
    assert(q.records[1].fields[R2_EVIDENCE_DIARY_PENDING_MIRROR_ID].integer==2);
    assert(!strcmp((char *)q.records[1].fields[R2_EVIDENCE_DIARY_PENDING_TOOL].bytes,"tool result"));
    r2_evidence_release(&q);
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_VISUAL,0,1,1,&q)==0);
    assert(q.count==1 && q.records[0].owner==R2_EVIDENCE_VISUAL);
    assert(q.records[0].fields[R2_EVIDENCE_VISUAL_LOG_ID].integer==1);
    assert(q.records[0].fields[R2_EVIDENCE_VISUAL_WIDTH].integer==640);
    assert(!strcmp((char *)q.records[0].fields[R2_EVIDENCE_VISUAL_SOURCE].bytes,"camera"));
    r2_evidence_release(&q);
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_SENSORY_INDEX,0,1,1,&q)==0);
    assert(q.count==1 && q.records[0].owner==R2_EVIDENCE_SENSORY_INDEX && q.records[0].id==1);
    assert(q.records[0].fields[R2_EVIDENCE_SENSORY_DIARY_ID].integer==1);
    assert(q.records[0].fields[R2_EVIDENCE_SENSORY_REFLECTION_DIARY_ID].integer==2);
    r2_evidence_release(&q);
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_LIFE_LINK,0,2,2,&q)==0);
    assert(q.count==2 && q.records[0].owner==R2_EVIDENCE_LIFE_LINK);
    assert(q.records[0].fields[R2_EVIDENCE_LINK_FROM].integer==7);
    assert(q.records[0].fields[R2_EVIDENCE_LINK_TO].integer==2);
    assert(!strcmp((char *)q.records[0].fields[R2_EVIDENCE_LINK_PREDICATE].bytes,"supports"));
    assert(!strcmp((char *)q.records[1].fields[R2_EVIDENCE_LINK_PREDICATE].bytes,"describes"));
    assert(q.records[1].fields[R2_EVIDENCE_LINK_NOTES].type==R2_EVIDENCE_NULL);
    assert(sqlite3_total_changes(db)==writes);
    r2_evidence_release(&q);

    /* Timestamp equality is not a revision guarantee. Copies stay exact. */
    sql(db,"UPDATE memories SET memory='changed' WHERE id=1;");
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_MEMORY,0,1,1,&q)==0);
    assert(p.records[0].fields[0].length==4 && q.records[0].fields[0].length==7);
    r2_evidence_release(&p);
    r2_evidence_release(&q);
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_MEMORY,2,3,1,&p)==0 && !p.count && p.next_after_id==2);
    r2_evidence_release(&p);
    sql(db,"BEGIN; INSERT INTO memories VALUES(7,'uncommitted','test','a','b');");
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_MEMORY,0,INT64_MAX,64,&p)!=0 && !p.records);
    sql(db,"ROLLBACK;");
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_MEMORY,0,INT64_MAX,65,&p)!=0 && !p.records);
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_MEMORY,-1,1,1,&p)!=0 && !p.records);
    assert(r2_evidence_read_sqlite(NULL,R2_EVIDENCE_MEMORY,0,1,1,&p)!=0 && !p.records);
    sql(db,"DROP TABLE r2_log_conversations;");
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_LIFE_LOG,0,1,1,&p)!=0 && !p.records);
    assert(sqlite3_close(db)==SQLITE_OK);
    puts("Cognitive evidence snapshot fixture passed.");
    return 0;
}
