#ifndef R2_CI_DELIVERY_H
#define R2_CI_DELIVERY_H
#include "r2_ci_thread_reconcile.h"

/* Notifications identify observed changes, not native writer commits.
 * No payload or historical status is copied. Consumers review current
 * observed receipts; transient intermediate states may be coalesced. */
static inline int r2_ci_delivery_token(sqlite3 *db,R2EvidenceGeneration *out);

static inline int r2_ci_delivery_init(sqlite3 *db)
{
    R2EvidenceGeneration target={0};
    if(!db || !sqlite3_get_autocommit(db) || r2_ci_consolidation_token(db,&target) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t exists=0;
    int ok=!r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_change_meta' COLLATE NOCASE;",&exists);
    if(ok && !exists) ok=sqlite3_exec(db,
        "CREATE TABLE main.ci_change_meta(id INTEGER PRIMARY KEY CHECK(id=1),token BLOB NOT NULL CHECK(typeof(token)='blob' AND length(token)=16 AND token<>zeroblob(16)));"
        "INSERT INTO main.ci_change_meta VALUES(1,randomblob(16));"
        "CREATE TABLE main.ci_change(id INTEGER PRIMARY KEY AUTOINCREMENT,owner INTEGER NOT NULL CHECK(owner BETWEEN 1 AND 7),generation BLOB,native_id INTEGER,"
        "CHECK((generation IS NULL AND native_id IS NULL) OR (typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16) AND typeof(native_id)='integer' AND native_id>0)));"
        /* Initial sweep covers pre-journal dependencies without copying all records. */
        "INSERT INTO main.ci_change(owner) VALUES(1),(2),(3),(4),(5),(6),(7);"
        "CREATE TRIGGER main.ci_change_owner_insert AFTER INSERT ON ci_owner_probe BEGIN INSERT INTO ci_change(owner) VALUES(new.owner); END;"
        "CREATE TRIGGER main.ci_change_owner_update AFTER UPDATE ON ci_owner_probe WHEN old.status IS NOT new.status OR old.generation IS NOT new.generation BEGIN INSERT INTO ci_change(owner) VALUES(new.owner); END;"
        "CREATE TRIGGER main.ci_change_record_insert AFTER INSERT ON ci_source_revision BEGIN INSERT INTO ci_change(owner,generation,native_id) VALUES(new.owner,new.generation,new.native_id); END;"
        "CREATE TRIGGER main.ci_change_record_update AFTER UPDATE ON ci_source_revision WHEN old.status IS NOT new.status OR old.revision IS NOT new.revision OR old.digest IS NOT new.digest BEGIN INSERT INTO ci_change(owner,generation,native_id) VALUES(new.owner,new.generation,new.native_id); END;",NULL,NULL,NULL)==SQLITE_OK;
    int64_t n=0;
    if(ok) ok=!r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='trigger' AND name IN('ci_change_owner_insert','ci_change_owner_update','ci_change_record_insert','ci_change_record_update');",&n) && n==4;
    R2EvidenceGeneration journal={0};sqlite3_stmt *shape=NULL;
    if(ok) ok=r2_ci_target_bound(db,&target) && !r2_ci_delivery_token(db,&journal) &&
        sqlite3_prepare_v2(db,"SELECT id,owner,generation,native_id FROM main.ci_change LIMIT 0;",-1,&shape,NULL)==SQLITE_OK;
    if(sqlite3_finalize(shape)!=SQLITE_OK) ok=0;
    return r2_ci_finish(db,ok);
}
static inline int r2_ci_delivery_token(sqlite3 *db,R2EvidenceGeneration *out)
{
    if(!out) return -1;
    *out=(R2EvidenceGeneration){0};if(!db) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT token FROM main.ci_change_meta WHERE id=1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    const void *p=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==16?sqlite3_column_blob(st,0):NULL;
    R2EvidenceGeneration g={0};if(p) memcpy(g.bytes,p,16);
    int ok=p && r2_evidence_generation_valid(&g) && sqlite3_step(st)==SQLITE_DONE;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    *out=g;return 0;
}
/* Additional index-lineage predicate for the consolidation transaction.
 * Its caller separately validates the consolidation target. */
typedef struct {R2EvidenceGeneration target,journal;} R2CIIndexTokens;

/* The paired layout provides externally checked lineage. The source
 * consolidation and change-journal tables remain in the episodic role. */
static inline int r2_ci_index_tokens_tx(sqlite3 *db,R2CIIndexBinding layout,const void *expected,
    const R2CIIndexTokens *projected,R2CIIndexTokens *out)
{
    if(projected) {
        if(!db || sqlite3_get_autocommit(db) || !layout || !layout(db,expected) ||
           !r2_evidence_generation_valid(&projected->target) ||
           !r2_evidence_generation_valid(&projected->journal)) return -1;
        *out=*projected;return 0;
    }
    if((layout?r2_ci_consolidation_token_row(db,&out->target):r2_ci_consolidation_token(db,&out->target)) ||
        r2_ci_delivery_token(db,&out->journal)) return -1;
    return 0;
}

static inline int r2_ci_delivery_journal_bound(sqlite3 *db,const void *expected)
{
    const R2EvidenceGeneration *journal=expected;R2EvidenceGeneration actual={0};
    return r2_evidence_generation_valid(journal) && !r2_ci_delivery_token(db,&actual) &&
        !memcmp(journal->bytes,actual.bytes,16);
}

typedef struct {int64_t id;R2EvidenceOwner owner;R2EvidenceKey key;int exact;} R2CIChange;
/* Fetch next event or exact active event. No source access. */
static inline int r2_ci_delivery_read(sqlite3 *db,int64_t after,int64_t exact,R2CIChange *out)
{
    if(!out) return -1;
    *out=(R2CIChange){0};if(!db || after<0 || exact<0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,exact?"SELECT id,owner,generation,native_id FROM main.ci_change WHERE id=?1;":"SELECT id,owner,generation,native_id FROM main.ci_change WHERE id>?1 ORDER BY id LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,exact?exact:after);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIChange v={0};
    if(found) {
        v.id=sqlite3_column_int64(st,0);int64_t owner=sqlite3_column_int64(st,1);
        int ok=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER &&
            owner>=1 && owner<=7 && v.id>after && (!exact || v.id==exact);
        if(ok) {v.owner=(R2EvidenceOwner)owner;ok=r2_ci_registry_caps(v.owner)!=0;}
        if(sqlite3_column_type(st,2)!=SQLITE_NULL || sqlite3_column_type(st,3)!=SQLITE_NULL) {
            const void *g=sqlite3_column_type(st,2)==SQLITE_BLOB && sqlite3_column_bytes(st,2)==16?sqlite3_column_blob(st,2):NULL;
            v.exact=1;v.key.owner=v.owner;v.key.id=sqlite3_column_int64(st,3);
            if(g) memcpy(v.key.generation.bytes,g,16);
            ok=ok && g && sqlite3_column_type(st,3)==SQLITE_INTEGER && r2_evidence_key_valid(&v.key);
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=v;
    return found;
}
typedef struct {R2EvidenceGeneration target,journal;int64_t done,active,through,after;} R2CIDelivery;
static inline int r2_ci_delivery_cursor_tx(sqlite3 *db,R2CIDelivery *out)
{
    *out=(R2CIDelivery){0};sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT target,journal,done,active,through_id,after_id FROM main.ci_delivery WHERE id=1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    R2CIDelivery v={0};int ok=rc==SQLITE_ROW;
    const void *a=ok && sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==16?sqlite3_column_blob(st,0):NULL;
    const void *b=ok && sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
    if(a && b) {memcpy(v.target.bytes,a,16);memcpy(v.journal.bytes,b,16);}else ok=0;
    for(int i=2;ok && i<6;i++) ok=sqlite3_column_type(st,i)==SQLITE_INTEGER;
    if(ok) {
        v.done=sqlite3_column_int64(st,2);v.active=sqlite3_column_int64(st,3);v.through=sqlite3_column_int64(st,4);v.after=sqlite3_column_int64(st,5);
        ok=r2_evidence_generation_valid(&v.target) && r2_evidence_generation_valid(&v.journal) && v.done>=0 && v.after>=0 && v.through>=v.after && (v.active?v.active>v.done:!v.through && !v.after) && sqlite3_step(st)==SQLITE_DONE;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    *out=v;return 0;
}
static inline int r2_ci_delivery_equal(const R2CIDelivery *a,const R2CIDelivery *b)
{return !memcmp(a->target.bytes,b->target.bytes,16) && !memcmp(a->journal.bytes,b->journal.bytes,16) && a->done==b->done && a->active==b->active && a->through==b->through && a->after==b->after;}
static inline int r2_ci_delivery_workspace_init(sqlite3 *db,sqlite3 *index)
{
    R2CIDelivery want={0};
    if(!r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || !index || !sqlite3_get_autocommit(index) || r2_ci_consolidation_token(index,&want.target) || r2_ci_delivery_token(index,&want.journal) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,"CREATE TABLE IF NOT EXISTS main.ci_delivery(id INTEGER PRIMARY KEY CHECK(id=1),target BLOB NOT NULL,journal BLOB NOT NULL,done INTEGER NOT NULL,active INTEGER NOT NULL,through_id INTEGER NOT NULL,after_id INTEGER NOT NULL);",NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;int rc=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_delivery SELECT 1,?1,?2,0,0,0,0 WHERE NOT EXISTS(SELECT 1 FROM main.ci_delivery WHERE id=1);",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,want.target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,want.journal.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    int inserted=ok?sqlite3_changes(db):0;
    R2CIDelivery actual={0};if(ok) ok=(inserted==0 || inserted==1) && !r2_ci_delivery_cursor_tx(db,&actual) &&
        !memcmp(actual.target.bytes,want.target.bytes,16) && !memcmp(actual.journal.bytes,want.journal.bytes,16) &&
        (!inserted || r2_ci_delivery_equal(&actual,&want));
    return r2_ci_finish(db,ok);
}
/* CAS cursor, after the thread checkpoint commits. Replay is harmless
 * because WAITING reconciliation does not write again. */
static inline int r2_ci_delivery_checkpoint_tx(sqlite3 *db,const R2CIDelivery *old,const R2CIDelivery *next)
{
    if(!db || !old || !next || sqlite3_get_autocommit(db) ||
        sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    R2CIDelivery actual={0};int ok=!r2_ci_delivery_cursor_tx(db,&actual) && r2_ci_delivery_equal(old,&actual);
    sqlite3_stmt *st=NULL;int rc=ok?sqlite3_prepare_v2(db,"UPDATE main.ci_delivery SET done=?1,active=?2,through_id=?3,after_id=?4 WHERE id=1;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,next->done);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,next->active);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,next->through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,next->after);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if(ok) ok=!r2_ci_delivery_cursor_tx(db,&actual) && r2_ci_delivery_equal(next,&actual);
    return ok?0:-1;
}

static inline int r2_ci_delivery_checkpoint(sqlite3 *db,const R2CIDelivery *old,const R2CIDelivery *next)
{
    if(!db || !old || !next || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    return r2_ci_finish(db,!r2_ci_delivery_checkpoint_tx(db,old,next));
}
typedef enum {
    R2_CI_DELIVERY_FAULT_NONE=0,R2_CI_DELIVERY_FAULT_BINDING,
    R2_CI_DELIVERY_FAULT_ACKNOWLEDGED,R2_CI_DELIVERY_FAULT_EVENT,
    R2_CI_DELIVERY_FAULT_DEPENDENT,R2_CI_DELIVERY_FAULT_RECONCILE,
    R2_CI_DELIVERY_FAULT_CHECKPOINT
} R2CIDeliveryFaultStage;
typedef struct {R2CIDeliveryFaultStage stage;int64_t event,thread;} R2CIDeliveryFault;

/* One bounded unit: begin next event, reconcile one dependent, or finish
 * an event. 0 idle, 1 progress, -1 blocked. Serialized worker required.
 * New dependencies admitted behind the cursor require fresh activation
 * validation; this is not a globally atomic or full coverage scan.
 * Fault metadata is diagnostic only; it never permits cursor advancement. */
static inline int r2_ci_delivery_step_using(sqlite3 *db,sqlite3 *index,R2CIDeliveryFault *fault,
    R2CIIndexBinding layout,const void *expected)
{
    R2CIDeliveryFault local={0};
    if(!fault) fault=&local;
    *fault=(R2CIDeliveryFault){.stage=R2_CI_DELIVERY_FAULT_BINDING};
    R2CIDelivery old={0};R2EvidenceGeneration target={0},journal={0};
    if(!db || !index ||
        (layout?(db!=index || sqlite3_get_autocommit(db) || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE ||
                 !layout(db,expected)):
                (!r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || !sqlite3_get_autocommit(index))) ||
        r2_ci_delivery_cursor_tx(db,&old) ||
        (layout?r2_ci_consolidation_token_row(index,&target):r2_ci_consolidation_token(index,&target)) ||
        r2_ci_delivery_token(index,&journal) ||
        memcmp(old.target.bytes,target.bytes,16) || memcmp(old.journal.bytes,journal.bytes,16)) return -1;
    /* Check the acknowledged boundary even while new work is available.
       The journal is not pruned; a missing boundary indicates an
       incompatible restore. This is not a full historical integrity audit. */
    if(old.done) {
        R2CIChange previous={0};
        *fault=(R2CIDeliveryFault){.stage=R2_CI_DELIVERY_FAULT_ACKNOWLEDGED,.event=old.done};
        if(r2_ci_delivery_read(index,0,old.done,&previous)!=1) return -1;
    }
    *fault=(R2CIDeliveryFault){.stage=R2_CI_DELIVERY_FAULT_EVENT,.event=old.active};
    R2CIChange event={0};int rc=r2_ci_delivery_read(index,old.done,0,&event);
    if(rc<0 || (old.active && (rc!=1 || event.id!=old.active))) return -1;
    if(!rc) {*fault=(R2CIDeliveryFault){0};return 0;}
    fault->event=event.id;
    R2CIDelivery next=old;
    if(!old.active) {
        next.active=event.id;
        if(r2_ci_scalar(db,"SELECT COALESCE(MAX(id),0) FROM main.ci_thread;",&next.through) || next.through<0) return -1;
    } else {
        R2CIThreadPage p={0};R2CIPageFault failed={0};
        fault->stage=R2_CI_DELIVERY_FAULT_DEPENDENT;
        int scan=layout?
            r2_ci_thread_dependents_tx(db,event.owner,event.exact?&event.key:NULL,old.after,old.through,1,&p,&failed):
            r2_ci_thread_dependents_observed(db,event.owner,event.exact?&event.key:NULL,old.after,old.through,1,&p,&failed);
        if(scan) {
            fault->thread=failed.id;return -1;
        }
        if(p.count) {
            fault->thread=p.items[0].id;fault->stage=R2_CI_DELIVERY_FAULT_RECONCILE;
            R2CIThread out={0};R2CIThreadReview review={0};
            R2CIThreadReconcile result=layout?
                r2_ci_thread_reconcile_using_tx(db,layout,expected,&p.items[0],&out,&review):
                r2_ci_thread_reconcile(db,index,&p.items[0],&out,&review);
            if(result!=R2_CI_RECONCILE_WAITING && result!=R2_CI_RECONCILE_UNCHANGED) return -1;
            next.after=p.next_after;
        }
        if(!p.has_more) {next.done=old.active;next.active=next.through=next.after=0;}
    }
    fault->stage=R2_CI_DELIVERY_FAULT_CHECKPOINT;
    if(layout?r2_ci_delivery_checkpoint_tx(db,&old,&next):r2_ci_delivery_checkpoint(db,&old,&next)) return -1;
    *fault=(R2CIDeliveryFault){0};return 1;
}

static inline int r2_ci_delivery_step_observed(sqlite3 *db,sqlite3 *index,R2CIDeliveryFault *fault)
{
    return r2_ci_delivery_step_using(db,index,fault,NULL,NULL);
}

static inline int r2_ci_delivery_step(sqlite3 *db,sqlite3 *index)
{
    return r2_ci_delivery_step_observed(db,index,NULL);
}
#endif
