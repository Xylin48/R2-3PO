#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_evidence_sqlite.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *s)
{
    assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);
}

int main(void)
{
    sqlite3 *db=NULL,*other=NULL;
    char path[]="/tmp/r2-ci-identity-XXXXXX";
    int fd=mkstemp(path);
    assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(path,&db)==SQLITE_OK);
    sql(db,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory TEXT,category TEXT,created_at TEXT,updated_at TEXT);"
           "INSERT INTO memories VALUES(1,'same','test','a','b'),(2,'same','test','a','b');");
    R2EvidenceGeneration g={0},again={0},g2={0};
    assert(r2_evidence_generation_read(db,&g)==0 && !r2_evidence_generation_valid(&g));
    assert(r2_evidence_generation_ensure(db,&g)==0 && r2_evidence_generation_valid(&g));
    assert(sqlite3_close(db)==SQLITE_OK);
    assert(sqlite3_open_v2(path,&db,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);
    assert(r2_evidence_generation_read(db,&again)==1 && !memcmp(g.bytes,again.bytes,sizeof(g.bytes)));
    R2EvidencePage p={0},q={0};
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_MEMORY,0,2,2,&p)==0 && p.count==2);
    assert(sqlite3_close(db)==SQLITE_OK);
    assert(sqlite3_open(path,&db)==SQLITE_OK);
    int changes=sqlite3_total_changes(db);
    assert(r2_evidence_generation_ensure(db,&again)==0 && sqlite3_total_changes(db)==changes);
    assert(!memcmp(g.bytes,again.bytes,sizeof(g.bytes)));
    assert(sqlite3_open(":memory:",&other)==SQLITE_OK);
    assert(r2_evidence_generation_ensure(other,&g2)==0 && memcmp(g.bytes,g2.bytes,sizeof(g.bytes)));
    R2EvidenceKey k={g,R2_EVIDENCE_MEMORY,1},same={again,R2_EVIDENCE_MEMORY,1};
    R2EvidenceKey diff={g,R2_EVIDENCE_MEMORY,2},replacement={g2,R2_EVIDENCE_MEMORY,1};
    assert(r2_evidence_key_equal(&k,&same) && !r2_evidence_key_equal(&k,&diff));
    assert(r2_evidence_snapshot_equal(&k,&p.records[0],&same,&p.records[0])==1);
    assert(r2_evidence_snapshot_equal(&k,&p.records[0],&diff,&p.records[1])==0);
    assert(r2_evidence_snapshot_equal(&k,&p.records[0],&replacement,&p.records[0])==0);
    assert(r2_evidence_snapshot_equal(&k,&p.records[1],&same,&p.records[0])==-1);
    sql(db,"UPDATE memories SET memory='same'||char(0)||'tail' WHERE id=1;");
    assert(r2_evidence_read_sqlite(db,R2_EVIDENCE_MEMORY,0,1,1,&q)==0 && q.count==1);
    assert(r2_evidence_snapshot_equal(&k,&p.records[0],&same,&q.records[0])==0);
    assert(q.records[0].fields[0].length==9);
    r2_evidence_release(&p);r2_evidence_release(&q);
    sql(db,"BEGIN;");
    assert(r2_evidence_generation_ensure(db,&again)==-1 && !sqlite3_get_autocommit(db));
    sql(db,"ROLLBACK;");
    sql(other,"DELETE FROM r2_ci_store_identity;");
    assert(r2_evidence_generation_read(other,&again)==-1);
    assert(r2_evidence_generation_ensure(other,&again)==-1 && !r2_evidence_generation_valid(&again));
    sql(other,"DROP TABLE r2_ci_store_identity; CREATE VIEW r2_ci_store_identity AS SELECT 1 AS id,randomblob(16) AS generation;");
    assert(r2_evidence_generation_ensure(other,&again)==-1);
    assert(sqlite3_close(other)==SQLITE_OK);
    assert(sqlite3_close(db)==SQLITE_OK && unlink(path)==0);

    R2EvidenceNativeRefs refs={0};
    R2EvidenceRecord r={.owner=R2_EVIDENCE_SENSORY_INDEX,.id=7,.field_count=R2_EVIDENCE_SENSORY_FIELDS};
    r.fields[R2_EVIDENCE_SENSORY_DIARY_ID]=(R2EvidenceField){.type=R2_EVIDENCE_INTEGER,.integer=3};
    r.fields[R2_EVIDENCE_SENSORY_REFLECTION_DIARY_ID]=(R2EvidenceField){.type=R2_EVIDENCE_INTEGER,.integer=4};
    assert(r2_evidence_native_refs(&r,&refs)==0 && refs.count==3);
    assert(refs.refs[0].role==R2_EVIDENCE_REF_INDEXED_EVENT && refs.refs[0].id==7 && refs.refs[0].owner==R2_EVIDENCE_LIFE_LOG);
    assert(refs.refs[1].role==R2_EVIDENCE_REF_INDEX_DIARY && refs.refs[1].id==3);
    assert(refs.refs[2].role==R2_EVIDENCE_REF_REFLECTION_DIARY && refs.refs[2].id==4);
    r.fields[R2_EVIDENCE_SENSORY_REFLECTION_DIARY_ID].integer=-1;
    assert(r2_evidence_native_refs(&r,&refs)==-1 && refs.count==0);
    r=(R2EvidenceRecord){.owner=R2_EVIDENCE_LIFE_LINK,.id=7,.field_count=R2_EVIDENCE_LINK_FIELDS};
    r.fields[R2_EVIDENCE_LINK_FROM]=(R2EvidenceField){.type=R2_EVIDENCE_INTEGER,.integer=9};
    r.fields[R2_EVIDENCE_LINK_TO]=(R2EvidenceField){.type=R2_EVIDENCE_INTEGER,.integer=2};
    assert(r2_evidence_native_refs(&r,&refs)==0 && refs.count==2);
    assert(refs.refs[0].role==R2_EVIDENCE_REF_EDGE_FROM && refs.refs[0].id==9);
    assert(refs.refs[1].role==R2_EVIDENCE_REF_EDGE_TO && refs.refs[1].id==2);
    r.fields[R2_EVIDENCE_LINK_TO]=(R2EvidenceField){0};
    assert(r2_evidence_native_refs(&r,&refs)==-1 && refs.count==0);
    r=(R2EvidenceRecord){.owner=R2_EVIDENCE_DIARY,.id=7,.field_count=R2_EVIDENCE_DIARY_FIELDS};
    assert(r2_evidence_native_refs(&r,&refs)==0 && refs.count==0);
    r.fields[R2_EVIDENCE_DIARY_LOG_ID]=(R2EvidenceField){.type=R2_EVIDENCE_INTEGER,.integer=0};
    assert(r2_evidence_native_refs(&r,&refs)==0 && refs.count==0);
    r.fields[R2_EVIDENCE_DIARY_LOG_ID].integer=9;
    assert(r2_evidence_native_refs(&r,&refs)==0 && refs.count==1 && refs.refs[0].role==R2_EVIDENCE_REF_DIARY_LOG);
    r=(R2EvidenceRecord){.owner=R2_EVIDENCE_VISUAL,.id=7,.field_count=R2_EVIDENCE_VISUAL_FIELDS};
    r.fields[R2_EVIDENCE_VISUAL_LOG_ID]=(R2EvidenceField){.type=R2_EVIDENCE_INTEGER,.integer=9};
    assert(r2_evidence_native_refs(&r,&refs)==0 && refs.count==1 && refs.refs[0].role==R2_EVIDENCE_REF_VISUAL_LOG);
    puts("Cognitive evidence identity fixture passed.");
    return 0;
}
