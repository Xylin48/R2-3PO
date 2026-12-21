#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *s)
{
    assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);
}

typedef struct {sqlite3 *writer;int fired;} Change;

/* Inject a committed concurrent change after the identity read, immediately
 * before the raw evidence SELECT, after metadata selection on modern SQLite.
 * WAL lets the writer commit during our read. */
static int change_between_reads(unsigned event,void *arg,void *stmt,void *unused)
{
    (void)unused;
    Change *c=arg;
    const char *query=event==SQLITE_TRACE_STMT ? sqlite3_sql(stmt) : NULL;
    if (!c->fired && query && strstr(query,"FROM main.memories") && !strstr(query,"typeof(") && !strstr(query,"octet_length(")) {
        c->fired=1;
        sql(c->writer,"BEGIN IMMEDIATE; UPDATE main.r2_ci_store_identity SET generation=x'01010101010101010101010101010101';"
                      "UPDATE main.memories SET memory='after' WHERE id=1; COMMIT;");
    }
    return 0;
}

int main(void)
{
    sqlite3 *reader=NULL,*writer=NULL;
    char path[]="/tmp/r2-ci-scoped-XXXXXX";
    int fd=mkstemp(path);
    assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(path,&writer)==SQLITE_OK);
    sql(writer,"PRAGMA journal_mode=WAL; CREATE TABLE memories(id INTEGER PRIMARY KEY,memory TEXT,category TEXT,created_at TEXT,updated_at TEXT);"
               "INSERT INTO memories VALUES(1,'before','test','a','b');");
    assert(sqlite3_open_v2(path,&reader,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);
    R2EvidenceScopedPage p={0};
    assert(r2_evidence_read_scoped_sqlite(reader,R2_EVIDENCE_MEMORY,0,1,1,&p)==1);
    assert(!p.page.records && !r2_evidence_generation_valid(&p.generation));
    assert(sqlite3_get_autocommit(reader));
    R2EvidenceGeneration before={0};
    assert(r2_evidence_generation_ensure(writer,&before)==0);
    /* A temp name must not shadow the main source generation/rows. */
    sql(reader,"CREATE TEMP TABLE memories(id INTEGER PRIMARY KEY,memory TEXT,category TEXT,created_at TEXT,updated_at TEXT);"
               "INSERT INTO temp.memories VALUES(1,'shadow','test','a','b');");
    Change change={writer,0};
    assert(sqlite3_trace_v2(reader,SQLITE_TRACE_STMT,change_between_reads,&change)==SQLITE_OK);
    assert(r2_evidence_read_scoped_sqlite(reader,R2_EVIDENCE_MEMORY,0,1,1,&p)==0 && change.fired);
    assert(!memcmp(p.generation.bytes,before.bytes,sizeof(before.bytes)));
    assert(p.page.count==1 && !memcmp(p.page.records[0].fields[0].bytes,"before",6));
    assert(sqlite3_get_autocommit(reader));
    r2_evidence_scoped_release(&p);
    assert(sqlite3_trace_v2(reader,0,NULL,NULL)==SQLITE_OK);
    assert(r2_evidence_read_scoped_sqlite(reader,R2_EVIDENCE_MEMORY,0,1,1,&p)==0);
    assert(p.page.count==1 && p.page.records[0].fields[0].length==5 && !memcmp(p.page.records[0].fields[0].bytes,"after",5));
    R2EvidenceGeneration after={0};
    memset(after.bytes,1,sizeof(after.bytes));
    assert(!memcmp(p.generation.bytes,after.bytes,sizeof(after.bytes)));
    r2_evidence_scoped_release(&p);
    assert(r2_evidence_read_scoped_sqlite(reader,R2_EVIDENCE_MEMORY,1,2,1,&p)==0 && !p.page.count);
    assert(!memcmp(p.generation.bytes,after.bytes,sizeof(after.bytes)));
    r2_evidence_scoped_release(&p);
    sql(reader,"BEGIN;");
    assert(r2_evidence_read_scoped_sqlite(reader,R2_EVIDENCE_MEMORY,0,1,1,&p)==-1);
    assert(!sqlite3_get_autocommit(reader));
    sql(reader,"ROLLBACK;");
    assert(r2_evidence_read_scoped_sqlite(reader,R2_EVIDENCE_LIFE_LOG,0,1,1,&p)==-1);
    assert(!p.page.records && !r2_evidence_generation_valid(&p.generation) && sqlite3_get_autocommit(reader));
    sql(writer,"DELETE FROM main.r2_ci_store_identity;");
    assert(r2_evidence_read_scoped_sqlite(reader,R2_EVIDENCE_MEMORY,0,1,1,&p)==-1);
    assert(!p.page.records && sqlite3_get_autocommit(reader));
    assert(sqlite3_close(reader)==SQLITE_OK && sqlite3_close(writer)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive scoped snapshot fixture passed.");
    return 0;
}
