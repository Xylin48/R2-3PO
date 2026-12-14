#ifndef R2_CI_INVENTORY_NATIVE_H
#define R2_CI_INVENTORY_NATIVE_H
#include "r2_ci_inventory_native_state.h"
#include "r2_ci_inventory_page.h"
#include "r2_ci_inventory_build.h"
#include "r2_ci_reasoning_receipt.h"

/* No native payload is retained by this derived pass. An attempted gap
 * is explicit; resolved receipts preserve the actual observation and
 * whether the native root had admissible user text. */
typedef struct {
    R2CIResolution status;
    R2CIRevision receipt;
    int admissible;
} R2CIInventoryNativeObservation;
typedef enum {
    R2_CI_INV_SWEEP_ERROR=-1,R2_CI_INV_SWEEP_IDLE=0,R2_CI_INV_SWEEP_PROGRESS,
    R2_CI_INV_SWEEP_NEED_CATALOG,R2_CI_INV_SWEEP_RETRY,R2_CI_INV_SWEEP_READ_REQUIRED
} R2CIInventorySweepResult;

static inline int r2_ci_inventory_native_write_tx(sqlite3 *db,const R2CIInventoryNativeState *v)
{
    if(!db || sqlite3_get_autocommit(db) || !r2_ci_inventory_native_valid(v)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_inventory_native_pass(candidate,target,journal,pass,membership,catalog_epoch,classification_through,"
        "cue_through,total,cursor,visited,resolved,admissible,checked_epoch,check_cursor,checked,current,current_text,completed_at,phase,catalog_digest) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19,?20,?21) "
        "ON CONFLICT(candidate) DO UPDATE SET target=excluded.target,journal=excluded.journal,pass=excluded.pass,"
        "membership=excluded.membership,catalog_epoch=excluded.catalog_epoch,classification_through=excluded.classification_through,"
        "cue_through=excluded.cue_through,total=excluded.total,cursor=excluded.cursor,visited=excluded.visited,"
        "resolved=excluded.resolved,admissible=excluded.admissible,checked_epoch=excluded.checked_epoch,check_cursor=excluded.check_cursor,"
        "checked=excluded.checked,current=excluded.current,current_text=excluded.current_text,completed_at=excluded.completed_at,"
        "phase=excluded.phase,catalog_digest=excluded.catalog_digest;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,v->target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,v->journal.bytes,16,SQLITE_TRANSIENT);
    const int64_t values[]={v->pass,v->membership,v->catalog_epoch,v->classification_through,v->cue_through,v->total,
        v->after,v->visited,v->resolved,v->admissible,v->checked_epoch,v->check_after,v->checked,v->current,v->current_text,
        v->completed_at,v->phase};
    for(size_t i=0;rc==SQLITE_OK && i<sizeof(values)/sizeof(values[0]);i++) rc=sqlite3_bind_int64(st,(int)i+4,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,21,v->catalog_digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1) return -1;
    R2CIInventoryNativeState saved={0};
    return r2_ci_inventory_native_read_tx(db,v->candidate,&saved)==1 &&
        r2_ci_inventory_native_same(v,&saved)?0:-1;
}
static inline int r2_ci_inventory_native_catalog_tx(sqlite3 *db,const R2CIInventoryNativeState *v)
{
    R2CIInventoryState catalog={0};int n=r2_ci_inventory_read_tx(db,v->candidate,&catalog);
    if(n!=1) return n;
    return catalog.complete && catalog.boundary.epoch==v->catalog_epoch &&
        catalog.boundary.classification_through==v->classification_through &&
        catalog.boundary.cue_through==v->cue_through && catalog.sources==v->total &&
        !memcmp(catalog.digest,v->catalog_digest,32);
}

/* Check the boundary again after all derived writes, including their
 * triggers. The observed epoch here is the one captured inside this
 * transaction, not the frozen catalog epoch from the start of the pass. */
static inline int r2_ci_inventory_native_commit_bound_owned_tx(sqlite3 *db,const R2CIInventoryBoundary *before,
    const R2CIInventoryNativeState *next,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{
    R2CIInventoryBoundary after={0};
    return r2_ci_inventory_boundary_tx(db,next->candidate,&after)==1 &&
        r2_ci_inventory_boundary_same(before,&after) &&
        r2_ci_inventory_native_binding_owned_tx(db,&after,next,layout,expected,projected)==1 &&
        r2_ci_inventory_native_catalog_tx(db,next)==1;
}

static inline int r2_ci_inventory_native_commit_bound_tx(sqlite3 *db,const R2CIInventoryBoundary *before,
    const R2CIInventoryNativeState *next,R2CIIndexBinding layout,const void *expected)
{return r2_ci_inventory_native_commit_bound_owned_tx(db,before,next,layout,expected,NULL);}

/* The read pass owns this frozen cache generation until validation
 * completes. Unlike public current-catalog paging, this internal read
 * permits observed content changes, never membership changes. */
static inline int r2_ci_inventory_native_next_tx(sqlite3 *db,const R2CIInventoryNativeState *v,
    int64_t after,int64_t visited,R2CIInventoryItem *out)
{
    *out=(R2CIInventoryItem){0};
    if(after<0 || visited<0 || visited>=v->total || (after==0)!=(visited==0)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT s.source,s.roles,r.generation,r.owner,r.native_id FROM main.ci_inventory_source s "
        "LEFT JOIN main.ci_ref r ON r.id=s.source WHERE s.candidate=?1 AND s.epoch=?2 AND s.source>?3 "
        "ORDER BY s.source LIMIT 2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,v->catalog_epoch);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,after);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    R2CIInventoryItem item={0};
    int ok=rc==SQLITE_ROW;
    if(ok) {
        item.ref=sqlite3_column_int64(st,0);int64_t roles=sqlite3_column_int64(st,1);
        ok=sqlite3_column_type(st,0)==SQLITE_INTEGER && item.ref>after &&
            sqlite3_column_type(st,1)==SQLITE_INTEGER && roles>0 && roles<=31 &&
            !r2_ci_relation_key(st,2,&item.key) &&
            (item.key.owner==R2_EVIDENCE_LIFE_LOG || item.key.owner==R2_EVIDENCE_SENSORY_INDEX);
        item.roles=(unsigned)roles;
    }
    if(ok) {
        rc=sqlite3_step(st);
        if(visited+1==v->total) ok=rc==SQLITE_DONE;
        else {ok=rc==SQLITE_ROW;if(ok) rc=sqlite3_step(st);}
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok || rc!=SQLITE_DONE) return -1;
    *out=item;return 0;
}
static inline int r2_ci_inventory_native_item_same(const R2CIInventoryItem *a,const R2CIInventoryItem *b)
{
    return a->ref==b->ref && a->roles==b->roles && r2_evidence_key_equal(&a->key,&b->key);
}
static inline int r2_ci_inventory_native_observation_valid(const R2CIInventoryItem *item,
    const R2CIInventoryNativeObservation *o)
{
    if(!item || !o || o->status<R2_CI_RESOLVED || o->status>R2_CI_INVALID ||
        (o->admissible!=0 && o->admissible!=1)) return 0;
    if(o->status!=R2_CI_RESOLVED) return !o->admissible && !o->receipt.revision && !o->receipt.observation;
    const R2CIRevision *r=&o->receipt;
    return r2_evidence_key_equal(&item->key,&r->key) && r->status==R2_CI_RESOLVED &&
        r->known==R2_CI_REV_PRESENT && r->revision>0 && r->observation>=r->revision &&
        (!o->admissible || item->key.owner==R2_EVIDENCE_LIFE_LOG);
}
static inline int r2_ci_inventory_native_source_read_tx(sqlite3 *db,const R2CIInventoryNativeState *v,
    const R2CIInventoryItem *item,R2CIInventoryNativeObservation *out)
{
    *out=(R2CIInventoryNativeObservation){0};
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT generation,owner,native_id,roles,status,observation,revision,digest,admissible "
        "FROM main.ci_inventory_native_source WHERE candidate=?1 AND source=?2 AND pass=?3;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,item->ref);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,v->pass);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    R2CIInventoryNativeObservation o={0};
    if(rc==SQLITE_ROW) {
        R2EvidenceKey key={0};
        int64_t status=sqlite3_column_int64(st,4),admissible=sqlite3_column_int64(st,8);
        int ok=!r2_ci_relation_key(st,0,&key) && r2_evidence_key_equal(&key,&item->key) &&
            sqlite3_column_type(st,3)==SQLITE_INTEGER && sqlite3_column_int64(st,3)==item->roles &&
            sqlite3_column_type(st,4)==SQLITE_INTEGER && status>=R2_CI_RESOLVED && status<=R2_CI_INVALID &&
            sqlite3_column_type(st,8)==SQLITE_INTEGER && (admissible==0 || admissible==1);
        o.status=(R2CIResolution)status;o.admissible=(int)admissible;
        if(ok && o.status==R2_CI_RESOLVED) {
            o.receipt.key=key;o.receipt.status=R2_CI_RESOLVED;o.receipt.known=R2_CI_REV_PRESENT;
            o.receipt.observation=sqlite3_column_int64(st,5);o.receipt.revision=sqlite3_column_int64(st,6);
            ok=sqlite3_column_type(st,5)==SQLITE_INTEGER && sqlite3_column_type(st,6)==SQLITE_INTEGER &&
                !r2_ci_inventory_native_blob(st,7,o.receipt.digest,32);
        } else if(ok) ok=sqlite3_column_type(st,5)==SQLITE_NULL && sqlite3_column_type(st,6)==SQLITE_NULL &&
            sqlite3_column_type(st,7)==SQLITE_NULL;
        rc=ok && r2_ci_inventory_native_observation_valid(item,&o)?sqlite3_step(st):SQLITE_ERROR;
    } else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *out=o;return 0;
}
static inline int r2_ci_inventory_native_source_write_tx(sqlite3 *db,const R2CIInventoryNativeState *v,
    const R2CIInventoryItem *item,const R2CIInventoryNativeObservation *o)
{
    if(!r2_ci_inventory_native_observation_valid(item,o)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_inventory_native_source(candidate,source,pass,generation,owner,native_id,roles,status,observation,revision,digest,admissible) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12) ON CONFLICT(candidate,source) DO UPDATE SET "
        "pass=excluded.pass,generation=excluded.generation,owner=excluded.owner,native_id=excluded.native_id,roles=excluded.roles,"
        "status=excluded.status,observation=excluded.observation,revision=excluded.revision,digest=excluded.digest,admissible=excluded.admissible "
        "WHERE ci_inventory_native_source.pass<excluded.pass;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,item->ref);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,v->pass);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,item->key.generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,5,item->key.owner);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,item->key.id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,7,(int)item->roles);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,8,o->status);
    if(rc==SQLITE_OK && o->status==R2_CI_RESOLVED) rc=sqlite3_bind_int64(st,9,o->receipt.observation);
    if(rc==SQLITE_OK && o->status==R2_CI_RESOLVED) rc=sqlite3_bind_int64(st,10,o->receipt.revision);
    if(rc==SQLITE_OK && o->status==R2_CI_RESOLVED) rc=sqlite3_bind_blob(st,11,o->receipt.digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,12,o->admissible);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1) return -1;
    R2CIInventoryNativeObservation saved={0};
    if(r2_ci_inventory_native_source_read_tx(db,v,item,&saved) || saved.status!=o->status || saved.admissible!=o->admissible) return -1;
    if(o->status==R2_CI_RESOLVED && (!r2_ci_revision_matches(&o->receipt,&saved.receipt) ||
        o->receipt.observation!=saved.receipt.observation)) return -1;
    return 0;
}

/* Return 0 actual attempted observation, 1 concurrent registry retry,
 * -1 source/transaction error. Never hold an index transaction during
 * the owner callbacks. A gap is not a semantic assessment. */
static inline int r2_ci_inventory_native_refresh_using(sqlite3 *db,const R2CIInventoryItem *item,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *expected,R2CIInventoryNativeObservation *out)
{
    *out=(R2CIInventoryNativeObservation){0};
    if(!read || !sqlite3_get_autocommit(db)) return -1;
    R2CIRegistryOwner owner={0};
    int n=r2_ci_registry_probe_using(db,item->key.owner,read,source,layout,expected,NULL,NULL,&owner);
    if(n) return n<0?-1:1;
    R2CIInventoryNativeObservation v={.status=owner.status};
    if(owner.status==R2_CI_RESOLVED) {
        if(memcmp(owner.last_generation.bytes,item->key.generation.bytes,16)) v.status=R2_CI_GENERATION_CHANGED;
        else {
            R2CIRevision receipt={0};R2EvidenceScopedPage p={0};
            n=r2_ci_revision_refresh_using(db,&item->key,read,source,layout,expected,NULL,NULL,&receipt,&p);
            if(!n) {
                v.status=receipt.status;
                if(v.status==R2_CI_RESOLVED) {
                    v.receipt=receipt;
                    if(p.page.count!=1 || !p.page.records) n=-1;
                    else if(item->key.owner==R2_EVIDENCE_LIFE_LOG)
                        v.admissible=r2_ci_reasoning_admissible_user(r2_ci_reasoning_user(p.page.records));
                }
            }
            r2_evidence_scoped_release(&p);
            if(n) return n<0?-1:1;
        }
    }
    if(!r2_ci_inventory_native_observation_valid(item,&v)) return -1;
    *out=v;return 0;
}

static inline int r2_ci_inventory_native_refresh(sqlite3 *db,const R2CIInventoryItem *item,
    R2CISourceReader read,void *source,R2CIInventoryNativeObservation *out)
{return r2_ci_inventory_native_refresh_using(db,item,read,source,NULL,NULL,out);}

/* One seed, one native dependency read, or one receipt validation.
 * A changed observed epoch resets validation, not the native cursor.
 * A changed membership boundary requires a new catalog/pass. Periodic
 * revisits use the same existing 900-second history cadence. */
/* The caller owns the exact write snapshot. READ_REQUIRED transfers
 * only the saved pass and next identity, never a native payload. */
static inline R2CIInventorySweepResult r2_ci_inventory_native_prepare_owned_tx(sqlite3 *db,int64_t candidate,int64_t now,
    R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected,
    R2CIInventoryNativeState *out,R2CIInventoryItem *selected)
{
    if(!out || !selected) return R2_CI_INV_SWEEP_ERROR;
    *out=(R2CIInventoryNativeState){0};*selected=(R2CIInventoryItem){0};
    if(!db || candidate<=0 || now<0 || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return R2_CI_INV_SWEEP_ERROR;
    if(layout && !layout(db,expected)) goto error;
    R2CIInventoryBoundary b={0};
    int n=r2_ci_inventory_boundary_tx(db,candidate,&b);
    if(n!=1 || !b.extended || b.pending)
        return n<0 || (layout && !layout(db,expected))?R2_CI_INV_SWEEP_ERROR:R2_CI_INV_SWEEP_IDLE;
    R2CIInventoryNativeState old={0};
    int found=r2_ci_inventory_native_read_tx(db,candidate,&old);
    int bound=found==1?r2_ci_inventory_native_binding_owned_tx(db,&b,&old,layout,expected,projected):found;
    if(found<0 || bound<0) goto error;
    if(bound && old.phase!=R2_CI_INV_NATIVE_COMPLETE) {
        int frozen=r2_ci_inventory_native_catalog_tx(db,&old);
        if(frozen<0) goto error;
        if(!frozen) bound=0;
    }
    if(!bound || old.phase==R2_CI_INV_NATIVE_COMPLETE) {
        R2CIInventoryState catalog={0};n=r2_ci_inventory_observed_tx(db,candidate,&catalog);
        if(n<0) goto error;
        if(!n) return layout && !layout(db,expected)?R2_CI_INV_SWEEP_ERROR:R2_CI_INV_SWEEP_NEED_CATALOG;
        if(bound && old.checked_epoch==b.epoch && old.total==catalog.sources &&
            (now<old.completed_at || now-old.completed_at<900)) {
            if(layout && !layout(db,expected)) return R2_CI_INV_SWEEP_ERROR;
            *out=old;return R2_CI_INV_SWEEP_IDLE;
        }
        if(found && old.pass==INT64_MAX) goto error;
        R2CIInventoryNativeState next={.candidate=candidate,.pass=found?old.pass+1:1,
            .catalog_epoch=b.epoch,.classification_through=b.classification_through,.cue_through=b.cue_through,
            .total=catalog.sources,.phase=R2_CI_INV_NATIVE_READ};
        memcpy(next.catalog_digest,catalog.digest,32);
        R2CIIndexTokens tokens={0};
        if(r2_ci_inventory_membership_tx(db,candidate,&next.membership) ||
            r2_ci_index_tokens_tx(db,layout,expected,projected,&tokens)) goto error;
        next.target=tokens.target;next.journal=tokens.journal;
        if(r2_ci_inventory_native_write_tx(db,&next)) goto error;
        if(!r2_ci_inventory_native_commit_bound_owned_tx(db,&b,&next,layout,expected,projected))
            return R2_CI_INV_SWEEP_ERROR;
        *out=next;return R2_CI_INV_SWEEP_PROGRESS;
    }
    R2CIInventoryItem item={0};
    if(old.phase==R2_CI_INV_NATIVE_VALIDATE) {
        R2CIInventoryNativeState next=old;
        if(next.checked_epoch!=b.epoch) {
            next.checked_epoch=b.epoch;next.check_after=next.checked=next.current=next.current_text=0;
        }
        R2CIInventoryNativeObservation o={0};
        if(r2_ci_inventory_native_next_tx(db,&next,next.check_after,next.checked,&item) ||
            r2_ci_inventory_native_source_read_tx(db,&next,&item,&o)) goto error;
        int64_t checked_after=next.check_after,checked_count=next.checked;
        int current_receipt=o.status==R2_CI_RESOLVED &&
            r2_ci_registry_dependency_tx(db,&o.receipt)==R2_CI_RESOLVED;
        if(current_receipt) {
            next.current++;next.current_text+=o.admissible;
        }
        next.check_after=item.ref;next.checked++;
        if(next.checked==next.total) {next.phase=R2_CI_INV_NATIVE_COMPLETE;next.completed_at=now;}
        if(r2_ci_inventory_native_write_tx(db,&next)) goto error;
        R2CIInventoryItem checked_item={0};R2CIInventoryNativeObservation saved={0};
        if(!r2_ci_inventory_native_commit_bound_owned_tx(db,&b,&next,layout,expected,projected) ||
            r2_ci_inventory_native_next_tx(db,&next,checked_after,checked_count,&checked_item) ||
            !r2_ci_inventory_native_item_same(&item,&checked_item) ||
            r2_ci_inventory_native_source_read_tx(db,&next,&item,&saved) ||
            saved.status!=o.status || saved.admissible!=o.admissible ||
            (o.status==R2_CI_RESOLVED &&
                (!r2_ci_revision_matches(&o.receipt,&saved.receipt) ||
                 o.receipt.observation!=saved.receipt.observation ||
                 current_receipt!=(r2_ci_registry_dependency_tx(db,&saved.receipt)==R2_CI_RESOLVED))))
            goto error;
        *out=next;return R2_CI_INV_SWEEP_PROGRESS;
    }
    if(r2_ci_inventory_native_next_tx(db,&old,old.after,old.visited,&item) ||
        (layout && !layout(db,expected))) goto error;
    *out=old;*selected=item;return R2_CI_INV_SWEEP_READ_REQUIRED;
error:
    return R2_CI_INV_SWEEP_ERROR;
}

static inline R2CIInventorySweepResult r2_ci_inventory_native_record_owned_tx(sqlite3 *db,
    const R2CIInventoryNativeState *prior,const R2CIInventoryItem *selected,
    const R2CIInventoryNativeObservation *observed,R2CIIndexBinding layout,const void *expected,
    const R2CIIndexTokens *projected,R2CIInventoryNativeState *out)
{
    if(!out) return R2_CI_INV_SWEEP_ERROR;
    *out=(R2CIInventoryNativeState){0};
    if(!db || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE || !prior ||
        prior->phase!=R2_CI_INV_NATIVE_READ || !r2_ci_inventory_native_valid(prior) ||
        !r2_ci_inventory_native_observation_valid(selected,observed) ||
        (layout && !layout(db,expected))) return R2_CI_INV_SWEEP_ERROR;
    R2CIInventoryNativeState old=*prior;R2CIInventoryItem item=*selected;
    R2CIInventoryNativeObservation observation=*observed;int64_t candidate=old.candidate;
    R2CIInventoryNativeState actual={0};R2CIInventoryItem current={0};
    R2CIInventoryBoundary b={0};int n=0,bound=0;
    n=r2_ci_inventory_boundary_tx(db,candidate,&b);
    if(n<0) goto error;
    bound=n==1?r2_ci_inventory_native_binding_owned_tx(db,&b,&old,layout,expected,projected):0;
    if(bound<0) goto error;
    n=r2_ci_inventory_native_read_tx(db,candidate,&actual);
    if(n<0) goto error;
    int frozen=bound?r2_ci_inventory_native_catalog_tx(db,&old):0;
    if(frozen<0) goto error;
    if(!bound || !frozen || n!=1 || !r2_ci_inventory_native_same(&old,&actual))
        return layout && !layout(db,expected)?R2_CI_INV_SWEEP_ERROR:R2_CI_INV_SWEEP_RETRY;
    if(r2_ci_inventory_native_next_tx(db,&old,old.after,old.visited,&current) ||
        !r2_ci_inventory_native_item_same(&item,&current)) goto error;
    if(r2_ci_inventory_native_source_write_tx(db,&old,&item,&observation)) goto error;
    R2CIInventoryNativeState next=old;
    next.after=item.ref;next.visited++;next.resolved+=observation.status==R2_CI_RESOLVED;
    next.admissible+=observation.admissible;
    if(next.visited==next.total) {next.phase=R2_CI_INV_NATIVE_VALIDATE;next.checked_epoch=b.epoch;}
    if(r2_ci_inventory_native_write_tx(db,&next)) goto error;
    R2CIInventoryNativeObservation saved={0};
    if(!r2_ci_inventory_native_commit_bound_owned_tx(db,&b,&next,layout,expected,projected) ||
        r2_ci_inventory_native_next_tx(db,&old,old.after,old.visited,&current) ||
        !r2_ci_inventory_native_item_same(&item,&current) ||
        r2_ci_inventory_native_source_read_tx(db,&next,&item,&saved) ||
        saved.status!=observation.status || saved.admissible!=observation.admissible ||
        (observation.status==R2_CI_RESOLVED &&
            (!r2_ci_revision_matches(&observation.receipt,&saved.receipt) ||
             observation.receipt.observation!=saved.receipt.observation)))
        goto error;
    *out=next;return R2_CI_INV_SWEEP_PROGRESS;
error:
    return R2_CI_INV_SWEEP_ERROR;
}
static inline R2CIInventorySweepResult r2_ci_inventory_native_step_using(sqlite3 *db,int64_t candidate,int64_t now,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *expected,R2CIInventoryNativeState *out)
{
    if(!out) return R2_CI_INV_SWEEP_ERROR;
    *out=(R2CIInventoryNativeState){0};
    if(!db || candidate<=0 || now<0 || !read || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_INV_SWEEP_ERROR;
    R2CIInventoryNativeState old={0};R2CIInventoryItem item={0};
    R2CIInventorySweepResult n=r2_ci_inventory_native_prepare_owned_tx(db,candidate,now,layout,expected,NULL,&old,&item);
    if(r2_ci_finish(db,n>=0)) return R2_CI_INV_SWEEP_ERROR;
    if(n!=R2_CI_INV_SWEEP_READ_REQUIRED) {if(n>=0) *out=old;return n;}
    R2CIInventoryNativeObservation observation={0};
    int fresh=r2_ci_inventory_native_refresh_using(db,&item,read,source,layout,expected,&observation);
    if(fresh) return fresh<0?R2_CI_INV_SWEEP_ERROR:R2_CI_INV_SWEEP_RETRY;
    if(sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_INV_SWEEP_ERROR;
    R2CIInventoryNativeState next={0};
    n=r2_ci_inventory_native_record_owned_tx(db,&old,&item,&observation,layout,expected,NULL,&next);
    if(r2_ci_finish(db,n>=0)) return R2_CI_INV_SWEEP_ERROR;
    if(n==R2_CI_INV_SWEEP_PROGRESS) *out=next;
    return n;
}

static inline R2CIInventorySweepResult r2_ci_inventory_native_step(sqlite3 *db,int64_t candidate,int64_t now,
    R2CISourceReader read,void *source,R2CIInventoryNativeState *out)
{return r2_ci_inventory_native_step_using(db,candidate,now,read,source,NULL,NULL,out);}
#endif
