#ifndef R2_CI_EXTENDED_GAP_VERIFY_H
#define R2_CI_EXTENDED_GAP_VERIFY_H
#include "r2_ci_audit_epoch.h"
#include "r2_ci_extended_state.h"

typedef struct {
    int64_t epoch,observed,checked;
    unsigned char scope[32];
} R2CIExtendedGapCursor;

static inline int r2_ci_extended_gap_hash(const char *domain,
    const unsigned char first[32],const unsigned char second[32],
    const int64_t *fields,size_t count,unsigned char out[32])
{
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    unsigned int size=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,domain,strlen(domain)) &&
        r2_ci_concept_hash_bytes(ctx,first,32) &&
        (!second || r2_ci_concept_hash_bytes(ctx,second,32));
    for(size_t i=0;ok && i<count;i++) ok=r2_ci_digest_u64(ctx,(uint64_t)fields[i]);
    ok=ok && EVP_DigestFinal_ex(ctx,out,&size)==1 && size==32;
    EVP_MD_CTX_free(ctx);
    return ok?0:-1;
}

static inline int r2_ci_extended_gap_epoch(sqlite3 *work,int64_t thread,int64_t *out)
{
    *out=0;
    if(thread<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT serial FROM main.ci_extended_gap_epoch_v1 WHERE thread=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        *out=sqlite3_column_int64(st,0);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && *out>0?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

typedef struct {
    R2CIStageNames names;
    int64_t candidate_audit,global_audit,work_schema,index_schema;
} R2CIExtendedScopeInputs;

/* Read once for related scopes in the same pair of owner snapshots. */
static inline int r2_ci_extended_scope_inputs(sqlite3 *work,sqlite3 *index,R2CIStageNames names,
    int64_t candidate,R2CIExtendedScopeInputs *out)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_INDEX) return -1;
    *out=(R2CIExtendedScopeInputs){.names=names};
    if(r2_ci_audit_epoch_named(index,names,candidate,&out->candidate_audit) ||
        r2_ci_audit_epoch_named(index,names,0,&out->global_audit) ||
        r2_ci_scalar(work,"PRAGMA main.schema_version;",&out->work_schema) ||
        r2_ci_scalar(index,"PRAGMA main.schema_version;",&out->index_schema)) return -1;
    return 0;
}

static inline int r2_ci_extended_gap_scope_using(const R2CIExtendedScopeInputs *inputs,
    const unsigned char *placement,const R2CIExtendedProgress *p,unsigned char out[32])
{
    const R2CIExtendedSession *s=&p->session;
    int64_t fields[]={s->thread,s->candidate,s->epoch,p->gap_fence,
        inputs->candidate_audit,inputs->global_audit,inputs->work_schema,inputs->index_schema};
    unsigned char base[32];
    if(r2_ci_extended_gap_hash(inputs->names==R2_CI_STAGE_NAMES_LEGACY?
        "R2-CI-gap-catalog-v2":"R2-CI-gap-catalog-v2-shared",s->review,s->inventory,fields,
        sizeof(fields)/sizeof(fields[0]),base)) return -1;
    if(!placement) {memcpy(out,base,32);return 0;}
    return r2_ci_extended_gap_hash("R2-CI-prepared-gap-scope-v1",base,placement,NULL,0,out);
}

static inline int r2_ci_extended_gap_scope_named(sqlite3 *work,sqlite3 *index,R2CIStageNames names,
    const R2CIExtendedProgress *p,unsigned char out[32])
{
    R2CIExtendedScopeInputs inputs;
    if(r2_ci_extended_scope_inputs(work,index,names,p->session.candidate,&inputs)) return -1;
    return r2_ci_extended_gap_scope_using(&inputs,NULL,p,out);
}

static inline int r2_ci_extended_gap_scope(sqlite3 *work,sqlite3 *index,
    const R2CIExtendedProgress *p,unsigned char out[32])
{return r2_ci_extended_gap_scope_named(work,index,R2_CI_STAGE_NAMES_LEGACY,p,out);}

static inline int r2_ci_extended_gap_cursor_hash(const R2CIExtendedGapCursor *c,unsigned char out[32])
{
    const int64_t fields[]={c->epoch,c->observed,c->checked};
    return r2_ci_extended_gap_hash("R2-CI-gap-cursor-v1",c->scope,NULL,fields,
        sizeof(fields)/sizeof(fields[0]),out);
}

/* Exactly one ordinary gap append advances the gap epoch by one.
 * A replacement cannot increase the count. Changes to a verified row,
 * concurrent writes, a new catalog or a new pass require revalidation. */
static inline int r2_ci_extended_gap_resume_tx(sqlite3 *work,int64_t thread,R2CIExtendedGapCursor *c)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT epoch,observed,checked,proof FROM main.ci_extended_gap_cursor_v1 "
        "WHERE thread=?1 AND scope=?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,c->scope,32,SQLITE_TRANSIENT);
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
        if(ok && ((prior.epoch==c->epoch && prior.observed==c->observed) ||
            (prior.epoch<c->epoch && c->epoch-prior.epoch==1 && prior.observed<c->observed &&
             c->observed-prior.observed==1 && prior.checked==prior.observed))) c->checked=prior.checked;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

static inline int r2_ci_extended_gap_save_tx(sqlite3 *work,int64_t thread,const R2CIExtendedGapCursor *c)
{
    unsigned char proof[32];
    if(r2_ci_extended_gap_cursor_hash(c,proof)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"INSERT INTO main.ci_extended_gap_cursor_v1(thread,scope,epoch,observed,checked,proof) "
        "VALUES(?1,?2,?3,?4,?5,?6) ON CONFLICT(thread) DO UPDATE SET scope=excluded.scope,epoch=excluded.epoch,"
        "observed=excluded.observed,checked=excluded.checked,proof=excluded.proof;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,c->scope,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,c->epoch);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,c->observed);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,c->checked);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,proof,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1?0:-1;
}

static inline int r2_ci_extended_gap_page_tx(sqlite3 *work,const R2CIExtendedProgress *p,
    R2CIExtendedGapCursor *c,R2CIInventoryItem items[R2_CI_INVENTORY_PAGE_MAX],size_t *count)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT ordinal,ref,generation,native_id FROM main.ci_extended_gap "
        "WHERE thread=?1 AND review=?2 AND fence=?3 AND ordinal>?4 ORDER BY ordinal LIMIT ?5;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,p->gap_fence);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,c->checked);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,5,R2_CI_INVENTORY_PAGE_MAX+1);
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(c->checked>=c->observed) {rc=SQLITE_ERROR;break;}
        if(*count==R2_CI_INVENTORY_PAGE_MAX) {rc=sqlite3_step(st);break;}
        R2CIInventoryItem item={.ref=sqlite3_column_int64(st,1),
            .key={.owner=R2_EVIDENCE_LIFE_LOG,.id=sqlite3_column_int64(st,3)}};
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_int64(st,0)!=c->checked+1 ||
            sqlite3_column_type(st,1)!=SQLITE_INTEGER || item.ref<=0 ||
            sqlite3_column_type(st,3)!=SQLITE_INTEGER ||
            r2_ci_extended_blob(st,2,item.key.generation.bytes,16) || !r2_evidence_key_valid(&item.key)) {
            rc=SQLITE_ERROR;break;
        }
        items[(*count)++]=item;c->checked++;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE &&
        (c->checked==c->observed || *count==R2_CI_INVENTORY_PAGE_MAX)?0:-1;
}

static inline int r2_ci_extended_gap_index_tx(sqlite3 *index,const R2CIInventoryState *catalog,
    const R2CIInventoryItem *items,size_t count)
{
    R2CIInventoryState now={0};
    int n=r2_ci_inventory_observed_tx(index,catalog->boundary.candidate,&now);
    if(n!=1) return n;
    if(!r2_ci_inventory_state_same(catalog,&now)) return 0;
    if(!count) return 1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,"SELECT r.generation,r.owner,r.native_id FROM main.ci_inventory_source s "
        "JOIN main.ci_ref r ON r.id=s.source WHERE s.candidate=?1 AND s.epoch=?2 AND s.source=?3;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,catalog->boundary.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,catalog->boundary.epoch);
    for(size_t i=0;rc==SQLITE_OK && i<count;i++) {
        R2EvidenceKey key={0};
        rc=sqlite3_bind_int64(st,3,items[i].ref);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        rc=rc==SQLITE_ROW && !r2_ci_relation_key(st,0,&key) &&
            r2_evidence_key_equal(&key,&items[i].key) && sqlite3_step(st)==SQLITE_DONE?
            sqlite3_reset(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_OK?1:-1;
}

/* One keyset page on one scheduler visit. The two derived stores retain
 * separate snapshots. A saved cursor records checked observed catalog
 * membership only, never validates missing source content as evidence. */
static inline int r2_ci_extended_gap_verify_step(sqlite3 *work,sqlite3 *index,
    const R2CIExtendedProgress *p,const R2CIInventoryState *catalog,R2CIExtendedGapCursor *out)
{
    *out=(R2CIExtendedGapCursor){0};
    if(p->gaps<0) return -1;
    R2CIExtendedGapCursor cursor={.observed=p->gaps};
    int64_t thread=p->session.thread;
    if(r2_ci_extended_gap_scope(work,index,p,cursor.scope) ||
        sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIInventoryItem items[R2_CI_INVENTORY_PAGE_MAX];size_t count=0;
    int ok=!r2_ci_extended_gap_epoch(work,thread,&cursor.epoch);
    if(ok && cursor.observed) ok=!r2_ci_extended_gap_resume_tx(work,thread,&cursor);
    if(ok && cursor.checked<cursor.observed)
        ok=!r2_ci_extended_gap_page_tx(work,p,&cursor,items,&count);
    if(r2_ci_finish(work,ok)) return -1;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_extended_gap_index_tx(index,catalog,count?items:NULL,count);
    if(r2_ci_finish(index,n>=0)) return -1;
    if(n!=1) return n;
    unsigned char scope[32];
    if(r2_ci_extended_gap_scope(work,index,p,scope)) return -1;
    if(memcmp(scope,cursor.scope,32)) return 0;
    if(count) {
        if(sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
        int64_t current=0,audit=0,after=0;
        int failed=r2_ci_extended_gap_epoch(work,thread,&current) ||
            r2_ci_audit_epoch(work,thread,&audit);
        int same=!failed && current==cursor.epoch;
        if(same) {
            R2CIExtendedGapCursor saved=cursor;
            saved.checked=0;
            failed=r2_ci_extended_gap_save_tx(work,thread,&cursor) ||
                r2_ci_extended_gap_resume_tx(work,thread,&saved) || saved.checked!=cursor.checked ||
                r2_ci_extended_gap_epoch(work,thread,&current) || current!=cursor.epoch ||
                r2_ci_audit_epoch(work,thread,&after) || after!=audit;
        }
        if(failed || !same) {
            (void)r2_ci_finish(work,0);
            return failed?-1:0;
        }
        if(r2_ci_finish(work,1)) return -1;
    }
    int64_t current=0;
    if(r2_ci_extended_gap_epoch(work,thread,&current)) return -1;
    if(current!=cursor.epoch || cursor.checked!=cursor.observed) return 0;
    *out=cursor;return 1;
}

static inline int r2_ci_extended_gap_work_current(sqlite3 *work,int64_t thread,const R2CIExtendedGapCursor *c)
{
    int64_t current=0;
    if(r2_ci_extended_gap_epoch(work,thread,&current)) return -1;
    return current==c->epoch;
}

/* Shared-file selection owns the validated write transaction. Index
 * membership and workspace proof readback share that snapshot. A
 * partial prefix is durable only after the caller commits. */
/* A prepared prefix is scoped to its physical placement and knowledge
 * identity, not merely equal mutation counters in another clone. */
static inline int r2_ci_extended_gap_scope_owned(sqlite3 *work,sqlite3 *index,
    const unsigned char *placement,const R2CIExtendedProgress *p,unsigned char out[32])
{
    R2CIExtendedScopeInputs inputs;
    if(!work || !index || (work==index?placement!=NULL:placement==NULL) ||
        r2_ci_extended_scope_inputs(work,index,work==index?R2_CI_STAGE_NAMES_INDEX:R2_CI_STAGE_NAMES_LEGACY,
            p->session.candidate,&inputs)) return -1;
    return r2_ci_extended_gap_scope_using(&inputs,placement,p,out);
}

static inline int r2_ci_extended_gap_verify_owned_tx(sqlite3 *work,sqlite3 *index,
    const unsigned char *placement,
    const R2CIExtendedProgress *p,const R2CIInventoryState *catalog,R2CIExtendedGapCursor *out)
{
    if(!out) return -1;
    *out=(R2CIExtendedGapCursor){0};
    if(!work || !index || !p || !catalog || sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index) ||
        (work==index?placement!=NULL:placement==NULL) ||
        sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE) return -1;
    R2CIExtendedGapCursor c={.observed=p->gaps};
    int64_t thread=p->session.thread,audit=0,after=0,now=0;
    if(c.observed<0 || r2_ci_extended_gap_scope_owned(work,index,placement,p,c.scope) ||
        r2_ci_audit_epoch_named(work,work==index?R2_CI_STAGE_NAMES_WORKSPACE:R2_CI_STAGE_NAMES_LEGACY,thread,&audit) ||
        r2_ci_extended_gap_epoch(work,thread,&c.epoch)) return -1;
    R2CIInventoryItem items[R2_CI_INVENTORY_PAGE_MAX];size_t count=0;
    if(c.observed && r2_ci_extended_gap_resume_tx(work,thread,&c)) return -1;
    if(c.checked<c.observed && r2_ci_extended_gap_page_tx(work,p,&c,items,&count)) return -1;
    int n=r2_ci_extended_gap_index_tx(index,catalog,count?items:NULL,count);
    if(n!=1) return n;
    if(count) {
        R2CIExtendedGapCursor saved=c;saved.checked=0;
        if(r2_ci_extended_gap_save_tx(work,thread,&c) ||
            r2_ci_extended_gap_resume_tx(work,thread,&saved) || saved.checked!=c.checked) return -1;
    }
    unsigned char scope[32];
    if(r2_ci_extended_gap_epoch(work,thread,&now) || now!=c.epoch ||
        r2_ci_audit_epoch_named(work,work==index?R2_CI_STAGE_NAMES_WORKSPACE:R2_CI_STAGE_NAMES_LEGACY,thread,&after) || after!=audit ||
        r2_ci_extended_gap_scope_owned(work,index,placement,p,scope) ||
        memcmp(scope,c.scope,32)) return -1;
    if(c.checked!=c.observed) return 0;
    *out=c;return 1;
}
static inline int r2_ci_extended_gap_verify_shared_tx(sqlite3 *db,
    const R2CIExtendedProgress *p,const R2CIInventoryState *catalog,R2CIExtendedGapCursor *out)
{return r2_ci_extended_gap_verify_owned_tx(db,db,NULL,p,catalog,out);}
#endif
