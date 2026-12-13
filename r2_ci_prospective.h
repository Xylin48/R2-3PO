#ifndef R2_CI_PROSPECTIVE_H
#define R2_CI_PROSPECTIVE_H
#include "r2_ci_thread_reconcile.h"

/* A reminder to reconsider cognitive work, not a native activity intention.
 * One immutable trigger per thread checkpoint; cancellation is terminal.
 * Clock supplied by caller (UTC epoch seconds). No action or auto-resume. */
typedef enum {R2_CI_TRIGGER_TIME=1,R2_CI_TRIGGER_CONTEXT,R2_CI_TRIGGER_REVISION} R2CITriggerKind;
typedef enum {R2_CI_TRIGGER_ARMED=1,R2_CI_TRIGGER_CANCELLED,R2_CI_TRIGGER_REVIEWED} R2CITriggerState;
typedef struct {
    int64_t id,thread,checkpoint,due,baseline;
    R2CITriggerKind kind;
    R2CITriggerState state;
    R2EvidenceKey key;
    R2EvidenceGeneration store;
} R2CITrigger;
static inline int r2_ci_trigger_valid(const R2CITrigger *t)
{
    return t && t->id>=0 && t->thread>0 && t->checkpoint>0 && r2_evidence_generation_valid(&t->store) && t->state>=1 && t->state<=3 &&
        ((t->kind==R2_CI_TRIGGER_TIME && t->due>0 && !t->baseline && !t->key.owner && !t->key.id && !r2_evidence_generation_valid(&t->key.generation)) ||
        (t->kind==R2_CI_TRIGGER_CONTEXT && !t->due && !t->baseline && r2_evidence_key_valid(&t->key)) ||
        (t->kind==R2_CI_TRIGGER_REVISION && !t->due && t->baseline>0 && r2_evidence_key_valid(&t->key)));
}
static inline int r2_ci_trigger_init(sqlite3 *db)
{
    if(!r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,"CREATE TABLE IF NOT EXISTS main.ci_trigger(id INTEGER PRIMARY KEY AUTOINCREMENT,thread INTEGER NOT NULL REFERENCES ci_thread(id),checkpoint INTEGER NOT NULL CHECK(checkpoint>0),kind INTEGER NOT NULL CHECK(kind BETWEEN 1 AND 3),state INTEGER NOT NULL CHECK(state BETWEEN 1 AND 3),due INTEGER NOT NULL,baseline INTEGER NOT NULL,generation BLOB,owner INTEGER NOT NULL,native_id INTEGER NOT NULL,UNIQUE(thread,checkpoint),CHECK((kind=1 AND due>0 AND baseline=0 AND generation IS NULL AND owner=0 AND native_id=0) OR (kind IN(2,3) AND due=0 AND typeof(generation)='blob' AND length(generation)=16 AND owner BETWEEN 1 AND 7 AND native_id>0 AND ((kind=2 AND baseline=0) OR (kind=3 AND baseline>0)))));"
        "CREATE INDEX IF NOT EXISTS main.ci_trigger_state ON ci_trigger(state,id);",NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}
static inline int r2_ci_trigger_read_tx(sqlite3 *db,int64_t id,R2CITrigger *out)
{
    *out=(R2CITrigger){0};sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT t.thread,t.checkpoint,t.kind,t.state,t.due,t.baseline,t.generation,t.owner,t.native_id,m.store FROM main.ci_trigger t CROSS JOIN main.ci_workspace_meta m WHERE t.id=?1 AND m.id=1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CITrigger v={.id=id};
    if(found) {
        int ok=1;for(int i=0;i<9;i++) if(i!=6 && sqlite3_column_type(st,i)!=SQLITE_INTEGER) ok=0;
        int64_t kind=sqlite3_column_int64(st,2),state=sqlite3_column_int64(st,3),owner=sqlite3_column_int64(st,7);
        ok=ok && kind>=R2_CI_TRIGGER_TIME && kind<=R2_CI_TRIGGER_REVISION &&
            state>=R2_CI_TRIGGER_ARMED && state<=R2_CI_TRIGGER_REVIEWED && owner>=0 && owner<=7;
        v.thread=sqlite3_column_int64(st,0);v.checkpoint=sqlite3_column_int64(st,1);
        if(ok) {v.kind=(R2CITriggerKind)kind;v.state=(R2CITriggerState)state;v.key.owner=(R2EvidenceOwner)owner;}
        v.due=sqlite3_column_int64(st,4);v.baseline=sqlite3_column_int64(st,5);v.key.id=sqlite3_column_int64(st,8);
        const void *g=sqlite3_column_type(st,6)==SQLITE_BLOB && sqlite3_column_bytes(st,6)==16?sqlite3_column_blob(st,6):NULL;
        const void *s=sqlite3_column_type(st,9)==SQLITE_BLOB && sqlite3_column_bytes(st,9)==16?sqlite3_column_blob(st,9):NULL;
        if(kind==R2_CI_TRIGGER_TIME) ok=ok && sqlite3_column_type(st,6)==SQLITE_NULL;
        else if(g) memcpy(v.key.generation.bytes,g,16);else ok=0;
        if(s) memcpy(v.store.bytes,s,16);else ok=0;
        rc=ok && r2_ci_trigger_valid(&v)?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=v;
    return found;
}
static inline int r2_ci_trigger_same(const R2CITrigger *a,const R2CITrigger *b)
{
    return a->id==b->id && a->thread==b->thread && a->checkpoint==b->checkpoint && a->kind==b->kind && a->due==b->due && a->baseline==b->baseline && !memcmp(a->store.bytes,b->store.bytes,16) && (a->kind==R2_CI_TRIGGER_TIME || r2_evidence_key_equal(&a->key,&b->key));
}
/* Arm against the exact suspended/waiting checkpoint. Revision baseline
 * must be one of its dependencies. Exact repeat recovers existing receipt;
 * never rearms a cancelled or reviewed reminder. */
static inline int r2_ci_trigger_arm(sqlite3 *db,const R2CIThread *thread,R2CITrigger *t)
{
    if(!r2_ci_thread_valid(thread) || thread->id<=0 || !r2_ci_trigger_valid(t) || t->id || t->state!=R2_CI_TRIGGER_ARMED || t->thread!=thread->id || t->checkpoint!=thread->version || memcmp(t->store.bytes,thread->store.bytes,16) || !r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIThread current={0};int ok=r2_ci_thread_load_tx(db,t->thread,&current)==1 && r2_ci_thread_equal(thread,&current) && (current.state==R2_CI_THREAD_SUSPENDED || current.state==R2_CI_THREAD_WAITING);
    if(ok && t->kind==R2_CI_TRIGGER_REVISION) {ok=0;for(size_t i=0;i<current.count;i++) if(r2_evidence_key_equal(&current.deps[i].key,&t->key) && current.deps[i].revision==t->baseline) ok=1;}
    sqlite3_stmt *st=NULL;int rc=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_trigger(thread,checkpoint,kind,state,due,baseline,generation,owner,native_id) SELECT ?1,?2,?3,1,?4,?5,?6,?7,?8 WHERE NOT EXISTS(SELECT 1 FROM main.ci_trigger WHERE thread=?1 AND checkpoint=?2);",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t->checkpoint);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,t->kind);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,t->due);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,t->baseline);
    if(rc==SQLITE_OK) rc=t->kind==R2_CI_TRIGGER_TIME?sqlite3_bind_null(st,6):sqlite3_bind_blob(st,6,t->key.generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,7,t->key.owner);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,8,t->key.id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int inserted=sqlite3_changes(db);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && (inserted==0 || inserted==1);st=NULL;
    rc=ok?sqlite3_prepare_v2(db,"SELECT id FROM main.ci_trigger WHERE thread=?1 AND checkpoint=?2;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t->checkpoint);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t id=rc==SQLITE_ROW?sqlite3_column_int64(st,0):0;
    if(rc==SQLITE_ROW) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && id>0;
    R2CITrigger actual={0},want=*t;want.id=id;
    if(ok) ok=r2_ci_trigger_read_tx(db,id,&actual)==1 && r2_ci_trigger_same(&actual,&want) && (!inserted || actual.state==R2_CI_TRIGGER_ARMED);
    if(r2_ci_finish(db,ok)) return -1;
    *t=actual;return 0;
}
/* Caller explicitly closes reminder bookkeeping, not the cognitive task
 * or physical intention. No inferred completion. */
static inline int r2_ci_trigger_close(sqlite3 *db,const R2CITrigger *t,R2CITriggerState state)
{
    if(!r2_ci_trigger_valid(t) || t->id<=0 || t->state!=R2_CI_TRIGGER_ARMED || (state!=R2_CI_TRIGGER_CANCELLED && state!=R2_CI_TRIGGER_REVIEWED) || !r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CITrigger current={0};int ok=r2_ci_trigger_read_tx(db,t->id,&current)==1 && r2_ci_trigger_same(t,&current) && current.state==R2_CI_TRIGGER_ARMED;
    sqlite3_stmt *st=NULL;int rc=ok?sqlite3_prepare_v2(db,"UPDATE main.ci_trigger SET state=?1 WHERE id=?2 AND state=1;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,state);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t->id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if(ok) ok=r2_ci_trigger_read_tx(db,t->id,&current)==1 && r2_ci_trigger_same(t,&current) && current.state==state;
    return r2_ci_finish(db,ok);
}
typedef enum {R2_CI_PROSPECT_ERROR=-1,R2_CI_PROSPECT_WAIT=0,R2_CI_PROSPECT_RECONSIDER,R2_CI_PROSPECT_OBSOLETE,R2_CI_PROSPECT_UNKNOWN,R2_CI_PROSPECT_CLOSED} R2CIProspect;
/* Evaluate the loaded checkpoint in a caller-owned registry snapshot. */
static inline R2CIProspect r2_ci_trigger_condition_tx(sqlite3 *index,const R2CITrigger *t,const R2CIThread *thread,const R2CIWorkspace *w,int64_t now)
{
    R2CIProspect result=R2_CI_PROSPECT_WAIT;
    {
        if(t->state!=R2_CI_TRIGGER_ARMED) result=R2_CI_PROSPECT_CLOSED;
        else if(thread->version!=t->checkpoint || (thread->state!=R2_CI_THREAD_SUSPENDED && thread->state!=R2_CI_THREAD_WAITING)) result=R2_CI_PROSPECT_OBSOLETE;
        else if(t->kind==R2_CI_TRIGGER_TIME) result=now>=t->due?R2_CI_PROSPECT_RECONSIDER:R2_CI_PROSPECT_WAIT;
        else if(t->kind==R2_CI_TRIGGER_CONTEXT) {
            for(size_t i=0;i<w->count;i++) if(w->items[i].state==R2_CI_ACTIVE && r2_evidence_key_equal(&w->items[i].receipt.key,&t->key)) {
                result=r2_ci_registry_dependency_tx(index,&w->items[i].receipt)==R2_CI_RESOLVED?R2_CI_PROSPECT_RECONSIDER:R2_CI_PROSPECT_UNKNOWN;break;
            }
        } else {
            const R2CIRevision *baseline=NULL;
            for(size_t i=0;i<thread->count;i++) if(r2_evidence_key_equal(&thread->deps[i].key,&t->key) &&
                thread->deps[i].revision==t->baseline) baseline=&thread->deps[i];
            if(!baseline) return R2_CI_PROSPECT_ERROR;
            R2CIRevision r={0};int found=r2_ci_revision_read_tx(index,&t->key,&r);
            if(found<0) return R2_CI_PROSPECT_ERROR;
            else if(!found || r2_ci_registry_dependency_tx(index,&r)!=R2_CI_RESOLVED ||
                r.revision<baseline->revision || r.observation<baseline->observation ||
                (r.revision==baseline->revision && !r2_ci_revision_matches(baseline,&r)) ||
                (r.revision>baseline->revision && r.observation-baseline->observation<r.revision-baseline->revision))
                result=R2_CI_PROSPECT_UNKNOWN;
            else if(r.revision>baseline->revision) result=R2_CI_PROSPECT_RECONSIDER;
        }
    }
    return result;
}
/* Read-only evaluation of current checkpoint and trigger. A due condition
 * means reconsider, NOT ready to execute. Registry observations are not
 * fresh source reads. No automatic state change or timer. */
static inline R2CIProspect r2_ci_trigger_evaluate(sqlite3 *db,sqlite3 *index,int64_t id,int64_t now,R2CITrigger *out)
{
    if(!out) return R2_CI_PROSPECT_ERROR;
    *out=(R2CITrigger){0};
    if(id<=0 || now<0 || !r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || !index || !sqlite3_get_autocommit(index) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PROSPECT_ERROR;
    R2CITrigger t={0};R2CIThread thread={0};R2CIWorkspace w={0};
    int ok=r2_ci_trigger_read_tx(db,id,&t)==1 && r2_ci_thread_load_tx(db,t.thread,&thread)==1 && !r2_ci_workspace_load_tx(db,&w);
    if(r2_ci_finish(db,ok)) return R2_CI_PROSPECT_ERROR;
    R2EvidenceGeneration target={0};
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PROSPECT_ERROR;
    ok=!r2_ci_consolidation_token(index,&target) && !memcmp(target.bytes,thread.target.bytes,16);
    R2CIProspect result=ok?r2_ci_trigger_condition_tx(index,&t,&thread,&w,now):R2_CI_PROSPECT_ERROR;
    ok=ok && result!=R2_CI_PROSPECT_ERROR;
    if(r2_ci_finish(index,ok)) return R2_CI_PROSPECT_ERROR;
    *out=t;return result;
}
#endif
