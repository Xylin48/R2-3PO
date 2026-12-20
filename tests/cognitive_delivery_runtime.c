#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_delivery.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static R2CIRevision refresh(sqlite3 *idx,sqlite3 *src,R2EvidenceKey key)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};assert(!r2_ci_revision_refresh(idx,&key,reader,src,&r,&p));
    r2_evidence_scoped_release(&p);return r;
}
static R2CIThread thread(sqlite3 *db,sqlite3 *idx,sqlite3 *src,R2CIRevision r)
{
    R2CIThread t={0};assert(!r2_ci_thread_prepare(db,idx,&t));
    t.deps[0]=r;t.count=1;t.state=R2_CI_THREAD_ACTIVE;t.stage=4;strcpy(t.note,"pending comparison");
    assert(!r2_ci_thread_save(db,idx,&t,reader,src));return t;
}
static void drain(sqlite3 *db,sqlite3 *idx)
{
    for(int i=0;i<100;i++){int rc=r2_ci_delivery_step(db,idx);assert(rc>=0);if(!rc)return;}
    assert(!"delivery did not drain within fixture bound");
}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*db=NULL;
    char ip[]="/tmp/r2-ci-delivery-index-XXXXXX",wp[]="/tmp/r2-ci-delivery-work-XXXXXX";
    int fd=mkstemp(ip);assert(fd>=0 && !close(fd));fd=mkstemp(wp);assert(fd>=0 && !close(fd));
    assert(sqlite3_open(":memory:",&src)==SQLITE_OK && sqlite3_open(ip,&idx)==SQLITE_OK && sqlite3_open(wp,&db)==SQLITE_OK);
    sql(src,"CREATE TABLE memories(id INTEGER PRIMARY KEY,memory,category,created_at,updated_at);INSERT INTO memories VALUES(1,'one','a','a','a'),(2,'two','a','a','a');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    assert(!r2_ci_init(idx) && !r2_ci_revision_init(idx) && !r2_ci_registry_init(idx) && !r2_ci_consolidation_init(idx));
    size_t q[5]={1,1,1,1,1};assert(!r2_ci_workspace_db_init(db,q) && !r2_ci_thread_init(db) && !r2_ci_thread_reconcile_init(db));
    R2EvidenceKey k={g,R2_EVIDENCE_MEMORY,1},k2={g,R2_EVIDENCE_MEMORY,2};
    R2CIRevision a=refresh(idx,src,k),b=refresh(idx,src,k2);
    R2CIThread one=thread(db,idx,src,a),two=thread(db,idx,src,a),other=thread(db,idx,src,b),saved={0};
    /* Change before journal enrollment: bootstrap detects the stale thread. */
    sql(src,"UPDATE memories SET memory='new one' WHERE id=1;");a=refresh(idx,src,k);
    assert(!r2_ci_delivery_init(idx) && !r2_ci_delivery_init(idx) && scalar(idx,"SELECT count(*) FROM ci_change;")==7);
    assert(r2_ci_delivery_init(src)==-1 && !r2_ci_delivery_workspace_init(db,idx));
    /* Enrollment must not accept a journal whose identity or event table
       was lost. Do not manufacture a replacement token or reset a cursor. */
    sql(idx,"CREATE TEMP TABLE saved_journal AS SELECT * FROM main.ci_change_meta;DELETE FROM main.ci_change_meta;");
    assert(r2_ci_delivery_init(idx)==-1 && sqlite3_get_autocommit(idx));
    sql(idx,"INSERT INTO main.ci_change_meta SELECT * FROM temp.saved_journal;DROP TABLE temp.saved_journal;");
    sql(idx,"ALTER TABLE main.ci_change RENAME TO saved_change_table;");
    assert(r2_ci_delivery_init(idx)==-1 && sqlite3_get_autocommit(idx));
    sql(idx,"ALTER TABLE main.saved_change_table RENAME TO ci_change;");
    sql(db,"DELETE FROM ci_delivery;CREATE TEMP TRIGGER distort_initial_cursor AFTER INSERT ON main.ci_delivery "
        "BEGIN UPDATE ci_delivery SET done=7 WHERE id=new.id; END;");
    assert(r2_ci_delivery_workspace_init(db,idx)==-1 && sqlite3_get_autocommit(db) &&
        !scalar(db,"SELECT count(*) FROM ci_delivery;"));
    sql(db,"DROP TRIGGER temp.distort_initial_cursor;");
    assert(!r2_ci_delivery_workspace_init(db,idx));
    /* A restored invalid integer must not alias a real owner after C narrowing. */
    R2CIDelivery initial={0},unchanged={0};R2CIDeliveryFault malformed={0};R2CIChange change={0};
    assert(!r2_ci_delivery_cursor_tx(db,&initial));
    sql(idx,"PRAGMA ignore_check_constraints=ON;UPDATE ci_change SET owner=4294967297 WHERE id=1;");
    assert(r2_ci_delivery_read(idx,0,1,&change)==-1 && !change.id);
    assert(r2_ci_delivery_step_observed(db,idx,&malformed)==-1 && malformed.stage==R2_CI_DELIVERY_FAULT_EVENT &&
        !r2_ci_delivery_cursor_tx(db,&unchanged) && r2_ci_delivery_equal(&initial,&unchanged));
    sql(idx,"UPDATE ci_change SET owner=1 WHERE id=1;PRAGMA ignore_check_constraints=OFF;");
    assert(r2_ci_delivery_read(idx,0,1,&change)==1 && change.owner==R2_EVIDENCE_MEMORY && !change.exact);
    drain(db,idx);
    assert(r2_ci_thread_load(db,one.id,&saved)==1 && saved.state==R2_CI_THREAD_WAITING && saved.stage==4);
    one.deps[0]=a;assert(r2_ci_thread_load(db,one.id,&one)==1);one.deps[0]=a;one.state=R2_CI_THREAD_ACTIVE;assert(!r2_ci_thread_save(db,idx,&one,reader,src));
    assert(r2_ci_thread_load(db,two.id,&two)==1);two.deps[0]=a;two.state=R2_CI_THREAD_ACTIVE;assert(!r2_ci_thread_save(db,idx,&two,reader,src));
    assert(scalar(idx,"SELECT count(*) FROM ci_change;")==7);
    /* Notification failure rolls back the revision update itself. */
    sql(src,"UPDATE memories SET memory='third' WHERE id=1;");
    sql(idx,"CREATE TRIGGER block_event BEFORE INSERT ON ci_change BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    R2CIRevision fail={0};R2EvidenceScopedPage payload={0};
    assert(r2_ci_revision_refresh(idx,&k,reader,src,&fail,&payload)==-1 && !payload.page.records);
    assert(r2_ci_revision_read(idx,&k,&fail)==1 && fail.revision==a.revision);
    sql(idx,"DROP TRIGGER block_event;");a=refresh(idx,src,k);
    assert(scalar(idx,"SELECT count(*) FROM ci_change;")==8);
    assert(r2_ci_delivery_step(db,idx)==1);R2CIDelivery cursor={0};assert(!r2_ci_delivery_cursor_tx(db,&cursor) && cursor.active==8 && cursor.after==0);
    sql(db,"CREATE TRIGGER block_cursor BEFORE UPDATE ON ci_delivery BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    R2CIDeliveryFault fault={0};
    assert(r2_ci_delivery_step_observed(db,idx,&fault)==-1 &&
        fault.stage==R2_CI_DELIVERY_FAULT_CHECKPOINT && fault.event==8 && fault.thread==one.id);
    assert(r2_ci_thread_load(db,one.id,&saved)==1 && saved.state==R2_CI_THREAD_WAITING && saved.version==one.version+1);
    int64_t version=saved.version;assert(!r2_ci_delivery_cursor_tx(db,&cursor) && cursor.active==8 && !cursor.after);
    sql(db,"DROP TRIGGER block_cursor;");
    assert(sqlite3_close(db)==SQLITE_OK && sqlite3_close(idx)==SQLITE_OK && sqlite3_open(wp,&db)==SQLITE_OK && sqlite3_open(ip,&idx)==SQLITE_OK && !r2_ci_init(idx));
    assert(!r2_ci_delivery_workspace_init(db,idx));
    /* Repairable bad dependent cannot be acknowledged or skipped.
       First replay the already committed checkpoint without new writes. */
    assert(r2_ci_delivery_step_observed(db,idx,&fault)==1 && !fault.stage);
    assert(!r2_ci_delivery_cursor_tx(db,&cursor) && cursor.active==8 && cursor.after==one.id);
    R2CIDelivery held=cursor;
    char *edit=sqlite3_mprintf("UPDATE ci_thread SET note=zeroblob(1) WHERE id=%lld;",(long long)two.id);
    assert(edit);sql(db,edit);sqlite3_free(edit);
    assert(r2_ci_delivery_step_observed(db,idx,&fault)==-1 &&
        fault.stage==R2_CI_DELIVERY_FAULT_DEPENDENT && fault.event==8 && fault.thread==two.id);
    assert(!r2_ci_delivery_cursor_tx(db,&cursor) && r2_ci_delivery_equal(&held,&cursor));
    assert(sqlite3_get_autocommit(db) && sqlite3_get_autocommit(idx));
    sql(db,"UPDATE ci_thread SET note='pending comparison' WHERE typeof(note)='blob';");
    sql(db,"CREATE TRIGGER block_thread BEFORE UPDATE ON ci_thread BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_delivery_step_observed(db,idx,&fault)==-1 &&
        fault.stage==R2_CI_DELIVERY_FAULT_RECONCILE && fault.event==8 && fault.thread==two.id);
    assert(!r2_ci_delivery_cursor_tx(db,&cursor) && r2_ci_delivery_equal(&held,&cursor));
    assert(r2_ci_thread_load(db,two.id,&saved)==1 && saved.state==R2_CI_THREAD_ACTIVE && saved.version==two.version);
    sql(db,"DROP TRIGGER block_thread;");
    drain(db,idx);
    assert(r2_ci_thread_load(db,one.id,&saved)==1 && saved.version==version);
    assert(r2_ci_thread_load(db,two.id,&saved)==1 && saved.state==R2_CI_THREAD_WAITING);
    assert(r2_ci_thread_load(db,other.id,&saved)==1 && saved.state==R2_CI_THREAD_ACTIVE);
    R2CIRegistryOwner probe={0};assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_MEMORY,reader,NULL,&probe));
    drain(db,idx);assert(r2_ci_thread_load(db,other.id,&saved)==1 && saved.state==R2_CI_THREAD_WAITING);
    assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_MEMORY,reader,src,&probe));drain(db,idx);
    assert(r2_ci_thread_load(db,other.id,&saved)==1 && saved.state==R2_CI_THREAD_WAITING);
    int64_t events=scalar(idx,"SELECT count(*) FROM ci_change;");assert(events==10);
    assert(!r2_ci_delivery_init(idx) && scalar(idx,"SELECT count(*) FROM ci_change;")==events);
    /* A missing acknowledged boundary is an error even with newer work
       available. An active event also cannot be replaced by a later row. */
    assert(!r2_ci_delivery_cursor_tx(db,&cursor) && cursor.done==10 && !cursor.active);
    held=cursor;
    sql(idx,"CREATE TEMP TABLE saved_change AS SELECT * FROM main.ci_change WHERE id=10;"
        "DELETE FROM main.ci_change WHERE id=10;INSERT INTO main.ci_change(owner) VALUES(1);");
    assert(r2_ci_delivery_step_observed(db,idx,&fault)==-1 &&
        fault.stage==R2_CI_DELIVERY_FAULT_ACKNOWLEDGED && fault.event==10);
    assert(!r2_ci_delivery_cursor_tx(db,&cursor) && r2_ci_delivery_equal(&held,&cursor));
    sql(idx,"INSERT INTO main.ci_change SELECT * FROM temp.saved_change;DROP TABLE temp.saved_change;");
    assert(r2_ci_delivery_step_observed(db,idx,&fault)==1 && !fault.stage);
    assert(!r2_ci_delivery_cursor_tx(db,&cursor) && cursor.active==11 && cursor.done==10);
    held=cursor;
    sql(idx,"CREATE TEMP TABLE saved_change AS SELECT * FROM main.ci_change WHERE id=11;"
        "DELETE FROM main.ci_change WHERE id=11;INSERT INTO main.ci_change(owner) VALUES(2);");
    assert(r2_ci_delivery_step_observed(db,idx,&fault)==-1 &&
        fault.stage==R2_CI_DELIVERY_FAULT_EVENT && fault.event==11);
    assert(!r2_ci_delivery_cursor_tx(db,&cursor) && r2_ci_delivery_equal(&held,&cursor));
    sql(idx,"INSERT INTO main.ci_change SELECT * FROM temp.saved_change;DROP TABLE temp.saved_change;");
    drain(db,idx);
    assert(!r2_ci_delivery_cursor_tx(db,&cursor) && cursor.done==12 && !cursor.active);
    sql(src,"INSERT INTO memories VALUES(3,'prefix','a','a','a');");
    R2EvidenceKey prefix_key={g,R2_EVIDENCE_MEMORY,3};
    R2CIRevision prefix=refresh(idx,src,prefix_key);
    drain(db,idx);
    int64_t frontier[2]={0};
    for(int i=0;i<2*R2_CI_THREAD_PAGE_MAX+2;i++) {
        R2CIThread terminal={0};assert(!r2_ci_thread_prepare(db,idx,&terminal));
        terminal.deps[0]=prefix;terminal.count=1;terminal.state=R2_CI_THREAD_COMPLETED;
        assert(!r2_ci_thread_save(db,idx,&terminal,reader,src));
        if(i==R2_CI_THREAD_PAGE_MAX-1) frontier[0]=terminal.id;
        if(i==2*R2_CI_THREAD_PAGE_MAX-1) frontier[1]=terminal.id;
    }
    R2CIThread live=thread(db,idx,src,prefix);
    sql(src,"UPDATE memories SET memory='changed prefix' WHERE id=3;");
    (void)refresh(idx,src,prefix_key);
    assert(r2_ci_delivery_step(db,idx)==1 && !r2_ci_delivery_cursor_tx(db,&cursor) && cursor.active && !cursor.after);
    int64_t event_id=cursor.active;
    for(size_t i=0;i<2;i++) {
        assert(r2_ci_delivery_step(db,idx)==1 && !r2_ci_delivery_cursor_tx(db,&cursor) &&
            cursor.active==event_id && cursor.after==frontier[i]);
        assert(r2_ci_thread_load(db,live.id,&saved)==1 && saved.version==live.version && saved.state==R2_CI_THREAD_ACTIVE);
    }
    assert(r2_ci_delivery_step(db,idx)==1 && !r2_ci_delivery_cursor_tx(db,&cursor) && cursor.done==event_id && !cursor.active);
    assert(r2_ci_thread_load(db,live.id,&saved)==1 && saved.version==live.version+1 && saved.state==R2_CI_THREAD_WAITING);
    sql(idx,"UPDATE ci_change_meta SET token=randomblob(16);");assert(r2_ci_delivery_step(db,idx)==-1 && r2_ci_delivery_workspace_init(db,idx)==-1);
    assert(sqlite3_close(db)==SQLITE_OK && sqlite3_close(idx)==SQLITE_OK && sqlite3_close(src)==SQLITE_OK && !unlink(wp) && !unlink(ip));
    puts("Cognitive durable observed-change delivery fixture passed.");return 0;
}
