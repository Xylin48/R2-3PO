#ifndef R2_CI_PROSPECTIVE_SCAN_H
#define R2_CI_PROSPECTIVE_SCAN_H
#include "r2_ci_prospective.h"
#include "r2_ci_page_fault.h"

/* Indexed reminder discovery. Each page evaluates one workspace snapshot
 * against one observed registry snapshot. No reminder is consumed. */
#define R2_CI_TRIGGER_PAGE_MAX 8
typedef struct {
    R2CITrigger trigger;
    R2CIProspect result;
} R2CITriggerCandidate;
typedef struct {
    R2EvidenceGeneration workspace,target;
    int64_t workspace_generation,next_after;
    size_t count;
    int has_more;
    R2CITriggerCandidate items[R2_CI_TRIGGER_PAGE_MAX];
} R2CITriggerPage;
static inline int r2_ci_trigger_scan_init(sqlite3 *db)
{
    if(!r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,"CREATE INDEX IF NOT EXISTS main.ci_trigger_source ON ci_trigger(kind,state,generation,owner,native_id,id);"
        "CREATE INDEX IF NOT EXISTS main.ci_trigger_kind ON ci_trigger(kind,state,id);",NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}
/* kind=0: all armed reminders; TIME: only due; CONTEXT/REVISION:
 * exact source key. Returns assessed candidates including unknown or
 * obsolete. Cursor is trigger ID, not priority. No scan completeness
 * under concurrent edits and no wall-time bound. */
static inline int r2_ci_trigger_page_observed_using(sqlite3 *db,sqlite3 *index,R2CITriggerKind kind,const R2EvidenceKey *key,
    int64_t now,int64_t after,int64_t through,size_t limit,R2CITriggerPage *out,R2CIPageFault *fault,
    R2CIIndexBinding layout,const void *expected)
{
    if(fault) *fault=(R2CIPageFault){0};
    if(!out) return -1;
    *out=(R2CITriggerPage){0};
    if(!db || !index || (layout?db!=index:db==index) ||
        (!layout && (!r2_ci_workspace_db_ready(db) || !r2_ci_schema_ready(index))) ||
        !sqlite3_get_autocommit(db) || !sqlite3_get_autocommit(index) || kind<0 || kind>R2_CI_TRIGGER_REVISION ||
        ((kind>=R2_CI_TRIGGER_CONTEXT)?!r2_evidence_key_valid(key):key!=NULL) ||
        now<0 || after<0 || through<after || !limit || limit>R2_CI_TRIGGER_PAGE_MAX || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    if(layout && !layout(db,expected)) return r2_ci_finish(db,0);
    const char *sql=kind==0?"SELECT id FROM main.ci_trigger WHERE state=1 AND id>?1 AND id<=?2 ORDER BY id LIMIT ?3;":
        kind==R2_CI_TRIGGER_TIME?"SELECT id FROM main.ci_trigger WHERE state=1 AND kind=1 AND id>?1 AND id<=?2 AND due<=?4 ORDER BY id LIMIT ?3;":
        "SELECT id FROM main.ci_trigger WHERE state=1 AND id>?1 AND id<=?2 AND kind=?4 AND generation=?5 AND owner=?6 AND native_id=?7 ORDER BY id LIMIT ?3;";
    R2CIWorkspace w={0};R2CITriggerPage p={.next_after=after};R2CIThread threads[R2_CI_TRIGGER_PAGE_MAX]={0};sqlite3_stmt *st=NULL;
    int ok=!r2_ci_workspace_load_tx(db,&w);
    if(ok) {p.workspace=w.store;p.workspace_generation=w.generation;}
    int rc=ok?sqlite3_prepare_v2(db,sql,-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,(int64_t)limit+1);
    if(rc==SQLITE_OK && kind) rc=sqlite3_bind_int64(st,4,kind==R2_CI_TRIGGER_TIME?now:kind);
    if(rc==SQLITE_OK && key) rc=sqlite3_bind_blob(st,5,key->generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK && key) rc=sqlite3_bind_int(st,6,key->owner);
    if(rc==SQLITE_OK && key) rc=sqlite3_bind_int64(st,7,key->id);
    R2CIPageFault local={0};
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t id=sqlite3_column_int64(st,0);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=p.next_after || id>through) {rc=SQLITE_ERROR;break;}
        if(p.count==limit) {p.has_more=1;rc=SQLITE_DONE;break;}
        R2CITrigger *t=&p.items[p.count].trigger;
        if(r2_ci_trigger_read_tx(db,id,t)!=1 || t->state!=R2_CI_TRIGGER_ARMED || (kind && t->kind!=kind) ||
            (kind==R2_CI_TRIGGER_TIME && t->due>now) || (key && !r2_evidence_key_equal(key,&t->key)) ||
            r2_ci_thread_load_tx(db,t->thread,&threads[p.count])!=1) {
            local=(R2CIPageFault){.id=id,.before=p.count};rc=SQLITE_ERROR;break;
        }
        p.next_after=id;p.count++;
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(layout) {
        if(!ok) {
            r2_ci_finish(db,0);
            if(fault && sqlite3_get_autocommit(db)) *fault=local;
            return -1;
        }
    } else {
        if(r2_ci_finish(db,ok)) {
            if(fault && sqlite3_get_autocommit(db)) *fault=local;
            return -1;
        }
        if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    }
    ok=!(layout?r2_ci_consolidation_token_row(index,&p.target):r2_ci_consolidation_token(index,&p.target));
    for(size_t i=0;ok && i<p.count;i++) {
        ok=!memcmp(threads[i].target.bytes,p.target.bytes,16);
        if(ok) {p.items[i].result=r2_ci_trigger_condition_tx(index,&p.items[i].trigger,&threads[i],&w,now);ok=p.items[i].result!=R2_CI_PROSPECT_ERROR;}
        if(!ok) local=(R2CIPageFault){.id=p.items[i].trigger.id,.before=i};
    }
    if(ok && layout) ok=layout(index,expected);
    if(r2_ci_finish(index,ok)) {
        if(fault && sqlite3_get_autocommit(index)) *fault=local;
        return -1;
    }
    *out=p;return 0;
}

/* Caller owns both read snapshots, including the bound canonical token(s).
 * No transaction lifecycle or native source access belongs to this page. */
static inline int r2_ci_trigger_page_owned_tx(sqlite3 *db,sqlite3 *index,R2CITriggerKind kind,const R2EvidenceKey *key,
    int64_t now,int64_t after,int64_t through,size_t limit,R2CITriggerPage *out,R2CIPageFault *fault,
    R2CIIndexBinding layout,const void *expected,const R2EvidenceGeneration *target_token)
{
    if(fault) *fault=(R2CIPageFault){0};
    if(!out) return -1;
    *out=(R2CITriggerPage){0};
    if(!db || !index || !layout || !target_token || !r2_evidence_generation_valid(target_token) ||
        sqlite3_get_autocommit(db) || sqlite3_get_autocommit(index) || !layout(index,expected) ||
        after<0 || through<after || !limit || limit>R2_CI_TRIGGER_PAGE_MAX || kind<0 || kind>R2_CI_TRIGGER_REVISION ||
        ((kind>=R2_CI_TRIGGER_CONTEXT)?!r2_evidence_key_valid(key):key!=NULL) || now<0) return -1;
    const char *sql=kind==0?"SELECT id FROM main.ci_trigger WHERE state=1 AND id>?1 AND id<=?2 ORDER BY id LIMIT ?3;":
        kind==R2_CI_TRIGGER_TIME?"SELECT id FROM main.ci_trigger WHERE state=1 AND kind=1 AND id>?1 AND id<=?2 AND due<=?4 ORDER BY id LIMIT ?3;":
        "SELECT id FROM main.ci_trigger WHERE state=1 AND id>?1 AND id<=?2 AND kind=?4 AND generation=?5 AND owner=?6 AND native_id=?7 ORDER BY id LIMIT ?3;";
    R2CIWorkspace w={0};R2CITriggerPage p={.next_after=after};R2CIThread threads[R2_CI_TRIGGER_PAGE_MAX]={0};sqlite3_stmt *st=NULL;
    int ok=!r2_ci_workspace_load_tx(db,&w);
    if(ok) {p.workspace=w.store;p.workspace_generation=w.generation;}
    int rc=ok?sqlite3_prepare_v2(db,sql,-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,(int64_t)limit+1);
    if(rc==SQLITE_OK && kind) rc=sqlite3_bind_int64(st,4,kind==R2_CI_TRIGGER_TIME?now:kind);
    if(rc==SQLITE_OK && key) rc=sqlite3_bind_blob(st,5,key->generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK && key) rc=sqlite3_bind_int(st,6,key->owner);
    if(rc==SQLITE_OK && key) rc=sqlite3_bind_int64(st,7,key->id);
    R2CIPageFault local={0};
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t id=sqlite3_column_int64(st,0);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=p.next_after || id>through) {rc=SQLITE_ERROR;break;}
        if(p.count==limit) {p.has_more=1;rc=SQLITE_DONE;break;}
        R2CITrigger *t=&p.items[p.count].trigger;
        if(r2_ci_trigger_read_tx(db,id,t)!=1 || t->state!=R2_CI_TRIGGER_ARMED || (kind && t->kind!=kind) ||
            (kind==R2_CI_TRIGGER_TIME && t->due>now) || (key && !r2_evidence_key_equal(key,&t->key)) ||
            r2_ci_thread_load_tx(db,t->thread,&threads[p.count])!=1) {
            local=(R2CIPageFault){.id=id,.before=p.count};rc=SQLITE_ERROR;break;
        }
        p.next_after=id;p.count++;
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(!ok) {if(fault) *fault=local;return -1;}
    p.target=*target_token;ok=1;
    for(size_t i=0;ok && i<p.count;i++) {
        ok=!memcmp(threads[i].target.bytes,p.target.bytes,16);
        if(ok) {p.items[i].result=r2_ci_trigger_condition_tx(index,&p.items[i].trigger,&threads[i],&w,now);ok=p.items[i].result!=R2_CI_PROSPECT_ERROR;}
        if(!ok) local=(R2CIPageFault){.id=p.items[i].trigger.id,.before=i};
    }
    if(ok && layout) ok=layout(index,expected);
    if(!ok) {if(fault) *fault=local;return -1;}
    *out=p;return 0;
}

static inline int r2_ci_trigger_page_observed(sqlite3 *db,sqlite3 *index,R2CITriggerKind kind,const R2EvidenceKey *key,
    int64_t now,int64_t after,int64_t through,size_t limit,R2CITriggerPage *out,R2CIPageFault *fault)
{
    return r2_ci_trigger_page_observed_using(db,index,kind,key,now,after,through,limit,out,fault,NULL,NULL);
}
static inline int r2_ci_trigger_page(sqlite3 *db,sqlite3 *index,R2CITriggerKind kind,const R2EvidenceKey *key,
    int64_t now,int64_t after,int64_t through,size_t limit,R2CITriggerPage *out)
{
    return r2_ci_trigger_page_observed(db,index,kind,key,now,after,through,limit,out,NULL);
}
#endif
