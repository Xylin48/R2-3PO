#include "r2_evidence_identity_sqlite.h"
#include <assert.h>
#include <stdio.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
int main(void)
{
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
