#ifndef R2_CI_EXTENDED_ROOT_VERIFY_H
#define R2_CI_EXTENDED_ROOT_VERIFY_H
#include "r2_ci_extended_gap_verify.h"

/* These cursors attest canonical membership only. Existing receipt,
 * seal, semantic-chain and delivery checks remain authoritative. */
#define R2_CI_ROOT_DEFERRED 1
#define R2_CI_ROOT_ASSESSED 2

static inline int r2_ci_extended_root_epoch(sqlite3 *work,int64_t thread,int lane,int64_t *out)
{
    *out=0;
    if(thread<=0 || (lane!=R2_CI_ROOT_DEFERRED && lane!=R2_CI_ROOT_ASSESSED)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT serial FROM main.ci_extended_root_epoch_v1 WHERE thread=?1 AND lane=?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,2,lane);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        *out=sqlite3_column_int64(st,0);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && *out>0?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

static inline int r2_ci_extended_root_scope_using(const R2CIExtendedScopeInputs *inputs,
    const unsigned char *placement,const R2CIExtendedProgress *p,int lane,unsigned char out[32])
{
    const R2CIExtendedSession *s=&p->session;
    int64_t fence=lane==R2_CI_ROOT_DEFERRED?p->deferred_fence:s->start;
    int64_t fields[]={s->thread,s->candidate,s->epoch,lane,fence,
        inputs->candidate_audit,inputs->global_audit,inputs->work_schema,inputs->index_schema};
    unsigned char base[32];
    if(r2_ci_extended_gap_hash(inputs->names==R2_CI_STAGE_NAMES_LEGACY?
        "R2-CI-root-membership-v2":"R2-CI-root-membership-v2-shared",s->review,s->inventory,fields,
        sizeof(fields)/sizeof(fields[0]),base)) return -1;
    if(!placement) {memcpy(out,base,32);return 0;}
    return r2_ci_extended_gap_hash("R2-CI-prepared-root-scope-v1",base,placement,NULL,0,out);
}

static inline int r2_ci_extended_root_scope_named(sqlite3 *work,sqlite3 *index,R2CIStageNames names,
    const R2CIExtendedProgress *p,int lane,unsigned char out[32])
{
    R2CIExtendedScopeInputs inputs;
    if(r2_ci_extended_scope_inputs(work,index,names,p->session.candidate,&inputs)) return -1;
    return r2_ci_extended_root_scope_using(&inputs,NULL,p,lane,out);
}

static inline int r2_ci_extended_root_scope(sqlite3 *work,sqlite3 *index,
    const R2CIExtendedProgress *p,int lane,unsigned char out[32])
{return r2_ci_extended_root_scope_named(work,index,R2_CI_STAGE_NAMES_LEGACY,p,lane,out);}

static inline int r2_ci_extended_root_resume_tx(sqlite3 *work,int64_t thread,int lane,R2CIExtendedGapCursor *c)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT epoch,observed,checked,proof FROM main.ci_extended_root_cursor_v1 "
        "WHERE thread=?1 AND lane=?2 AND scope=?3;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,2,lane);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,c->scope,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        R2CIExtendedGapCursor prior=*c;
        prior.epoch=sqlite3_column_int64(st,0);prior.observed=sqlite3_column_int64(st,1);
        prior.checked=sqlite3_column_int64(st,2);
        unsigned char saved[32],actual[32];
        int ok=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER &&
            sqlite3_column_type(st,2)==SQLITE_INTEGER && prior.epoch>=0 && prior.observed>0 &&
            prior.checked>0 && prior.checked<=prior.observed &&
            !r2_ci_extended_blob(st,3,saved,32) && !r2_ci_extended_gap_cursor_hash(&prior,actual) &&
            !memcmp(saved,actual,32);
        /* One insert and one extra ordinal cannot have altered any
           existing member of this scope. All updates bump twice. */
        if(ok && ((prior.epoch==c->epoch && prior.observed==c->observed) ||
            (prior.epoch<c->epoch && c->epoch-prior.epoch==1 && prior.observed<c->observed &&
             c->observed-prior.observed==1 && prior.checked==prior.observed))) c->checked=prior.checked;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

static inline int r2_ci_extended_root_save_tx(sqlite3 *work,int64_t thread,int lane,const R2CIExtendedGapCursor *c)
{
    unsigned char proof[32];
    if(r2_ci_extended_gap_cursor_hash(c,proof)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"INSERT INTO main.ci_extended_root_cursor_v1(thread,lane,scope,epoch,observed,checked,proof) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7) ON CONFLICT(thread,lane) DO UPDATE SET scope=excluded.scope,"
        "epoch=excluded.epoch,observed=excluded.observed,checked=excluded.checked,proof=excluded.proof;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,2,lane);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,c->scope,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,c->epoch);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,c->observed);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,c->checked);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,proof,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1?0:-1;
}

static inline int r2_ci_extended_root_page_tx(sqlite3 *work,const R2CIExtendedProgress *p,int lane,
    R2CIExtendedGapCursor *c,R2CIInventoryItem items[R2_CI_INVENTORY_PAGE_MAX],size_t *count)
{
    const char *sql=lane==R2_CI_ROOT_DEFERRED?
        "SELECT a.ordinal,a.ref,a.generation,a.native_id,prev.ref FROM main.ci_extended_deferred_v1 a "
        "LEFT JOIN main.ci_extended_deferred_v1 prev ON prev.thread=a.thread AND prev.fence=a.fence "
        "AND prev.review=a.review AND prev.ordinal=a.ordinal-1 "
        "WHERE a.thread=?1 AND a.fence=?2 AND a.review=?3 AND a.ordinal>?4 ORDER BY a.ordinal LIMIT ?5;":
        "SELECT a.ordinal,a.ref,a.generation,a.native_id,prev.ref FROM main.ci_extended_assessment a "
        "LEFT JOIN main.ci_extended_assessment prev ON prev.thread=a.thread AND prev.start_version=a.start_version "
        "AND prev.ordinal=a.ordinal-1 "
        "WHERE a.thread=?1 AND a.start_version=?2 AND a.ordinal>?4 ORDER BY a.ordinal LIMIT ?5;";
    int64_t tail=lane==R2_CI_ROOT_DEFERRED?p->deferred_after:p->after;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,lane==R2_CI_ROOT_DEFERRED?p->deferred_fence:p->session.start);
    if(rc==SQLITE_OK && lane==R2_CI_ROOT_DEFERRED) rc=sqlite3_bind_blob(st,3,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,c->checked);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,5,R2_CI_INVENTORY_PAGE_MAX+1);
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(c->checked>=c->observed) {rc=SQLITE_ERROR;break;}
        if(*count==R2_CI_INVENTORY_PAGE_MAX) {rc=sqlite3_step(st);break;}
        R2CIInventoryItem item={.ref=sqlite3_column_int64(st,1),
            .key={.owner=R2_EVIDENCE_LIFE_LOG,.id=sqlite3_column_int64(st,3)}};
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_int64(st,0)!=c->checked+1 ||
            sqlite3_column_type(st,1)!=SQLITE_INTEGER || item.ref<=0 || item.ref>tail ||
            (c->checked+1==c->observed && item.ref!=tail) ||
            (c->checked?(sqlite3_column_type(st,4)!=SQLITE_INTEGER ||
                sqlite3_column_int64(st,4)<=0 || sqlite3_column_int64(st,4)>=item.ref):
                sqlite3_column_type(st,4)!=SQLITE_NULL) ||
            sqlite3_column_type(st,3)!=SQLITE_INTEGER ||
            r2_ci_extended_blob(st,2,item.key.generation.bytes,16) || !r2_evidence_key_valid(&item.key)) {
            rc=SQLITE_ERROR;break;
        }
        items[(*count)++]=item;c->checked++;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE &&
        (c->checked==c->observed || *count==R2_CI_INVENTORY_PAGE_MAX)?0:-1;
}

static inline int r2_ci_extended_root_verify_step(sqlite3 *work,sqlite3 *index,
    const R2CIExtendedProgress *p,const R2CIInventoryState *catalog,int lane,R2CIExtendedGapCursor *out)
{
    *out=(R2CIExtendedGapCursor){0};
    if(lane!=R2_CI_ROOT_DEFERRED && lane!=R2_CI_ROOT_ASSESSED) return -1;
    R2CIExtendedGapCursor c={.observed=lane==R2_CI_ROOT_DEFERRED?p->deferred:p->done};
    int64_t thread=p->session.thread;
    if(c.observed<0 || r2_ci_extended_root_scope(work,index,p,lane,c.scope) ||
        sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIInventoryItem items[R2_CI_INVENTORY_PAGE_MAX];size_t count=0;
    int ok=!r2_ci_extended_root_epoch(work,thread,lane,&c.epoch);
    if(ok && c.observed) ok=!r2_ci_extended_root_resume_tx(work,thread,lane,&c);
    if(ok && c.checked<c.observed) ok=!r2_ci_extended_root_page_tx(work,p,lane,&c,items,&count);
    if(r2_ci_finish(work,ok)) return -1;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_extended_gap_index_tx(index,catalog,items,count);
    if(r2_ci_finish(index,n>=0)) return -1;
    if(n!=1) return n;
    unsigned char scope[32];
    if(r2_ci_extended_root_scope(work,index,p,lane,scope)) return -1;
    if(memcmp(scope,c.scope,32)) return 0;
    if(count) {
        if(sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
        int64_t now=0,audit=0,after=0;
        int failed=r2_ci_extended_root_epoch(work,thread,lane,&now) ||
            r2_ci_audit_epoch(work,thread,&audit);
        int same=!failed && now==c.epoch;
        if(same) {
            R2CIExtendedGapCursor saved=c;saved.checked=0;
            failed=r2_ci_extended_root_save_tx(work,thread,lane,&c) ||
                r2_ci_extended_root_resume_tx(work,thread,lane,&saved) || saved.checked!=c.checked ||
                r2_ci_extended_root_epoch(work,thread,lane,&now) || now!=c.epoch ||
                r2_ci_audit_epoch(work,thread,&after) || after!=audit;
        }
        if(failed || !same) {
            (void)r2_ci_finish(work,0);return failed?-1:0;
        }
        if(r2_ci_finish(work,1)) return -1;
    }
    int64_t now=0;
    if(r2_ci_extended_root_epoch(work,thread,lane,&now)) return -1;
    if(now!=c.epoch || c.checked!=c.observed) return 0;
    *out=c;return 1;
}

static inline int r2_ci_extended_root_work_current(sqlite3 *work,int64_t thread,int lane,
    const R2CIExtendedGapCursor *c,int append)
{
    int64_t now=0;
    if(r2_ci_extended_root_epoch(work,thread,lane,&now)) return -1;
    return now>=c->epoch && now-c->epoch==append;
}

/* Shared-file selection owns the validated write transaction. Index
 * membership and workspace proof readback share that snapshot. A
 * partial prefix is durable only after the caller commits. */
/* A prepared prefix is scoped to its physical placement and knowledge
 * identity, not merely equal mutation counters in another clone. */
static inline int r2_ci_extended_root_scope_owned(sqlite3 *work,sqlite3 *index,
    const unsigned char *placement,const R2CIExtendedProgress *p,int lane,unsigned char out[32])
{
    R2CIExtendedScopeInputs inputs;
    if(!work || !index || (work==index?placement!=NULL:placement==NULL) ||
        r2_ci_extended_scope_inputs(work,index,work==index?R2_CI_STAGE_NAMES_INDEX:R2_CI_STAGE_NAMES_LEGACY,
            p->session.candidate,&inputs)) return -1;
    return r2_ci_extended_root_scope_using(&inputs,placement,p,lane,out);
}

static inline int r2_ci_extended_root_verify_owned_tx(sqlite3 *work,sqlite3 *index,
    const unsigned char *placement,
    const R2CIExtendedProgress *p,const R2CIInventoryState *catalog,int lane,R2CIExtendedGapCursor *out)
{
    if(!out) return -1;
    *out=(R2CIExtendedGapCursor){0};
    if(!work || !index || !p || !catalog || sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index) ||
        (work==index?placement!=NULL:placement==NULL) ||
        sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE ||
        (lane!=R2_CI_ROOT_DEFERRED && lane!=R2_CI_ROOT_ASSESSED)) return -1;
    R2CIExtendedGapCursor c={.observed=lane==R2_CI_ROOT_DEFERRED?p->deferred:p->done};
    int64_t thread=p->session.thread,audit=0,after=0,now=0;
    if(c.observed<0 || r2_ci_extended_root_scope_owned(work,index,placement,p,lane,c.scope) ||
        r2_ci_audit_epoch_named(work,work==index?R2_CI_STAGE_NAMES_WORKSPACE:R2_CI_STAGE_NAMES_LEGACY,thread,&audit) ||
        r2_ci_extended_root_epoch(work,thread,lane,&c.epoch)) return -1;
    R2CIInventoryItem items[R2_CI_INVENTORY_PAGE_MAX];size_t count=0;
    if(c.observed && r2_ci_extended_root_resume_tx(work,thread,lane,&c)) return -1;
    if(c.checked<c.observed && r2_ci_extended_root_page_tx(work,p,lane,&c,items,&count)) return -1;
    int n=r2_ci_extended_gap_index_tx(index,catalog,items,count);
    if(n!=1) return n;
    if(count) {
        R2CIExtendedGapCursor saved=c;saved.checked=0;
        if(r2_ci_extended_root_save_tx(work,thread,lane,&c) ||
            r2_ci_extended_root_resume_tx(work,thread,lane,&saved) || saved.checked!=c.checked) return -1;
    }
    unsigned char scope[32];
    if(r2_ci_extended_root_epoch(work,thread,lane,&now) || now!=c.epoch ||
        r2_ci_audit_epoch_named(work,work==index?R2_CI_STAGE_NAMES_WORKSPACE:R2_CI_STAGE_NAMES_LEGACY,thread,&after) || after!=audit ||
        r2_ci_extended_root_scope_owned(work,index,placement,p,lane,scope) ||
        memcmp(scope,c.scope,32)) return -1;
    if(c.checked!=c.observed) return 0;
    *out=c;return 1;
}
static inline int r2_ci_extended_root_verify_shared_tx(sqlite3 *db,
    const R2CIExtendedProgress *p,const R2CIInventoryState *catalog,int lane,R2CIExtendedGapCursor *out)
{return r2_ci_extended_root_verify_owned_tx(db,db,NULL,p,catalog,lane,out);}
#endif
