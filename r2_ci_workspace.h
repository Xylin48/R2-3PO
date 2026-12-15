#ifndef R2_CI_WORKSPACE_H
#define R2_CI_WORKSPACE_H

#include "r2_ci_revision.h"

#define R2_CI_WORKSPACE_MAX 64
#define R2_CI_WORKSPACE_CLASSES 5
#define R2_CI_WORKSPACE_APPLICATION_ID 1379021655

typedef enum {R2_CI_FOCUS_REQUEST=1,R2_CI_FOCUS_DIALOGUE,R2_CI_FOCUS_STATE,
    R2_CI_FOCUS_TASK,R2_CI_FOCUS_BACKGROUND} R2CIFocusClass;
typedef enum {R2_CI_ACTIVE=1,R2_CI_SUSPENDED=2} R2CIActivationState;
typedef struct {
    int64_t id;
    R2CIRevision receipt;
    R2CIFocusClass priority;
    R2CIActivationState state;
} R2CIActivation;
typedef struct {
    R2EvidenceGeneration store;
    int64_t generation,checkpoint,next_id;
    /* In-memory receipt of the exact last loaded/committed checkpoint.
       Not a new database field or a hash of native source text. */
    unsigned char checkpoint_digest[R2_CI_DIGEST_BYTES];
    size_t count,quota[R2_CI_WORKSPACE_CLASSES];
    R2CIActivation items[R2_CI_WORKSPACE_MAX];
} R2CIWorkspace;

/* Initial evidence-reference working set only: no task execution, raw
 * current user message, or uncommitted thought is stored/evicted here. */
static inline int r2_ci_workspace_valid(const R2CIWorkspace *w)
{
    if (!w || w->generation<0 || w->checkpoint<0 || w->checkpoint>w->generation ||
        w->next_id<=0 || w->count>R2_CI_WORKSPACE_MAX) return 0;
    size_t total=0,used[R2_CI_WORKSPACE_CLASSES]={0};
    for (size_t i=0;i<R2_CI_WORKSPACE_CLASSES;i++) {
        if (w->quota[i]>R2_CI_WORKSPACE_MAX-total) return 0;
        total+=w->quota[i];
    }
    if (!total) return 0;
    for (size_t i=0;i<w->count;i++) {
        const R2CIActivation *a=&w->items[i];
        if (a->id<=0 || a->id>=w->next_id || !r2_evidence_key_valid(&a->receipt.key) ||
            a->receipt.status!=R2_CI_RESOLVED || a->receipt.known!=R2_CI_REV_PRESENT ||
            a->receipt.revision<=0 || a->receipt.observation<a->receipt.revision ||
            a->priority<1 || a->priority>R2_CI_WORKSPACE_CLASSES ||
            (a->state!=R2_CI_ACTIVE && a->state!=R2_CI_SUSPENDED) || ++used[a->priority-1]>w->quota[a->priority-1]) return 0;
        for (size_t j=0;j<i;j++) if (a->id==w->items[j].id || r2_evidence_key_equal(&a->receipt.key,&w->items[j].receipt.key)) return 0;
    }
    return 1;
}

/* Canonical bounded checkpoint fingerprint. Ignore the RAM-only base
 * receipt and checkpoint number; encode every persisted field explicitly.
 * Item order is the owner's increasing activation-ID order. */
static inline int r2_ci_workspace_digest(const R2CIWorkspace *w,unsigned char out[R2_CI_DIGEST_BYTES])
{
    if(!out) return -1;
    memset(out,0,R2_CI_DIGEST_BYTES);
    if(!r2_ci_workspace_valid(w) || !r2_evidence_generation_valid(&w->store)) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    static const unsigned char domain[]="R2 workspace checkpoint v1";
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        EVP_DigestUpdate(ctx,domain,sizeof(domain))==1 &&
        EVP_DigestUpdate(ctx,w->store.bytes,sizeof(w->store.bytes))==1 &&
        r2_ci_digest_u64(ctx,(uint64_t)w->generation) &&
        r2_ci_digest_u64(ctx,(uint64_t)w->next_id) &&
        r2_ci_digest_u64(ctx,(uint64_t)w->count);
    for(size_t i=0;ok && i<R2_CI_WORKSPACE_CLASSES;i++)
        ok=r2_ci_digest_u64(ctx,(uint64_t)w->quota[i]);
    for(size_t i=0;ok && i<w->count;i++) {
        const R2CIActivation *a=&w->items[i];
        const R2CIRevision *r=&a->receipt;
        ok=(!i || w->items[i-1].id<a->id) &&
            r2_ci_digest_u64(ctx,(uint64_t)a->id) &&
            EVP_DigestUpdate(ctx,r->key.generation.bytes,sizeof(r->key.generation.bytes))==1 &&
            r2_ci_digest_u64(ctx,(uint64_t)r->key.owner) &&
            r2_ci_digest_u64(ctx,(uint64_t)r->key.id) &&
            r2_ci_digest_u64(ctx,(uint64_t)r->observation) &&
            r2_ci_digest_u64(ctx,(uint64_t)r->revision) &&
            EVP_DigestUpdate(ctx,r->digest,sizeof(r->digest))==1 &&
            r2_ci_digest_u64(ctx,(uint64_t)a->priority) &&
            r2_ci_digest_u64(ctx,(uint64_t)a->state);
    }
    unsigned int n=0;
    if(ok) ok=EVP_DigestFinal_ex(ctx,out,&n)==1 && n==R2_CI_DIGEST_BYTES;
    EVP_MD_CTX_free(ctx);
    if(!ok) memset(out,0,R2_CI_DIGEST_BYTES);
    return ok?0:-1;
}

static inline int r2_ci_workspace_setup(R2CIWorkspace *w,const size_t quota[R2_CI_WORKSPACE_CLASSES])
{
    if (!w || !quota) return -1;
    *w=(R2CIWorkspace){.next_id=1};memcpy(w->quota,quota,sizeof(w->quota));
    if (r2_ci_workspace_valid(w)) return 0;
    *w=(R2CIWorkspace){0};return -1;
}

/* Explicit activation/rebinding; only a matching observed resolved receipt
 * is admitted. Class reservations prevent optional background material
 * from consuming request capacity. No automatic eviction. 1 capacity full. */
/* Only the caller which read the exact current receipt may use this
 * mutation helper. Public activation performs that read itself. */
static inline int r2_ci_workspace_activate_observed(R2CIWorkspace *w,const R2CIRevision *receipt,
    const R2CIRevision *observed,R2CIFocusClass priority,int64_t *id)
{
    if (!id) return -1;
    *id=0;
    if (!r2_ci_workspace_valid(w) || !receipt || priority<1 || priority>R2_CI_WORKSPACE_CLASSES) return -1;
    if(!observed || !r2_ci_revision_matches(receipt,observed) ||
        receipt->observation>observed->observation) return -1;
    R2CIRevision current=*observed;
    size_t pos=w->count,used=0;
    for (size_t i=0;i<w->count;i++) {
        if (r2_evidence_key_equal(&w->items[i].receipt.key,&current.key)) pos=i;
        else if (w->items[i].priority==priority) used++;
    }
    /* Rebinding must follow the saved receipt, not just the current
     * index's observation counter. Use the same order as cue admission. */
    if(pos<w->count && !r2_ci_revision_continues(&w->items[pos].receipt,&current)) return -1;
    if (used>=w->quota[priority-1]) return 1;
    if (pos<w->count && w->items[pos].priority==priority && w->items[pos].state==R2_CI_ACTIVE && r2_ci_revision_matches(&w->items[pos].receipt,&current)) {
        *id=w->items[pos].id;return 0;
    }
    if (w->generation==INT64_MAX || (pos==w->count && (w->count==R2_CI_WORKSPACE_MAX || w->next_id==INT64_MAX))) return -1;
    int64_t activation=pos==w->count?w->next_id++:w->items[pos].id;
    if (pos==w->count) w->count++;
    w->items[pos]=(R2CIActivation){activation,current,priority,R2_CI_ACTIVE};
    w->generation++;*id=activation;return 0;
}

static inline int r2_ci_workspace_activate(R2CIWorkspace *w,sqlite3 *index,
    const R2CIRevision *receipt,R2CIFocusClass priority,int64_t *id)
{
    if(!id) return -1;
    *id=0;
    if(!r2_ci_workspace_valid(w) || !receipt || priority<1 || priority>R2_CI_WORKSPACE_CLASSES) return -1;
    R2CIRevision current={0};
    if(r2_ci_revision_read(index,&receipt->key,&current)!=1) return -1;
    return r2_ci_workspace_activate_observed(w,receipt,&current,priority,id);
}

/* Suspend or retire only the activation, never the underlying source. */
static inline int r2_ci_workspace_deactivate(R2CIWorkspace *w,int64_t id,int retire)
{
    if (!r2_ci_workspace_valid(w) || id<=0 || (retire!=0 && retire!=1)) return -1;
    for (size_t i=0;i<w->count;i++) if (w->items[i].id==id) {
        if (!retire && w->items[i].state==R2_CI_SUSPENDED) return 0;
        if (w->generation==INT64_MAX) return -1;
        if (retire) {
            memmove(&w->items[i],&w->items[i+1],(w->count-i-1)*sizeof(w->items[0]));
            w->items[--w->count]=(R2CIActivation){0};
        } else w->items[i].state=R2_CI_SUSPENDED;
        w->generation++;return 0;
    }
    return -1;
}

typedef enum {R2_CI_WORKSPACE_ERROR=-1,R2_CI_WORKSPACE_READY=0,R2_CI_WORKSPACE_STALE,
    R2_CI_WORKSPACE_UNAVAILABLE,R2_CI_WORKSPACE_INACTIVE,R2_CI_WORKSPACE_RETRY} R2CIWorkspaceResult;

/* Never expose payload from a restored/active reference without a fresh
 * owner read. An observed revision change requires explicit rebinding. */
static inline R2CIWorkspaceResult r2_ci_workspace_resolve_using(const R2CIWorkspace *w,sqlite3 *index,
    int64_t id,R2CISourceReader read,void *context,R2CIIndexBinding layout,const void *expected,
    R2EvidenceScopedPage *out)
{
    if (!out) return R2_CI_WORKSPACE_ERROR;
    *out=(R2EvidenceScopedPage){0};
    if (!r2_ci_workspace_valid(w) || id<=0 || !read) return R2_CI_WORKSPACE_ERROR;
    for (size_t i=0;i<w->count;i++) if (w->items[i].id==id) {
        const R2CIActivation *a=&w->items[i];
        if (a->state!=R2_CI_ACTIVE) return R2_CI_WORKSPACE_INACTIVE;
        R2CIRevision current={0};
        int rc=r2_ci_revision_refresh_using(index,&a->receipt.key,read,context,layout,expected,NULL,NULL,&current,out);
        if (rc!=0) return rc==1?R2_CI_WORKSPACE_RETRY:R2_CI_WORKSPACE_ERROR;
        if (r2_ci_revision_matches(&a->receipt,&current)) {
            if (current.observation>=a->receipt.observation) return R2_CI_WORKSPACE_READY;
            r2_evidence_scoped_release(out);
            return R2_CI_WORKSPACE_STALE;
        }
        r2_evidence_scoped_release(out);
        return current.status==R2_CI_RESOLVED || current.status==R2_CI_MISSING || current.status==R2_CI_GENERATION_CHANGED
            ?R2_CI_WORKSPACE_STALE:R2_CI_WORKSPACE_UNAVAILABLE;
    }
    return R2_CI_WORKSPACE_INACTIVE;
}

static inline R2CIWorkspaceResult r2_ci_workspace_resolve(const R2CIWorkspace *w,sqlite3 *index,
    int64_t id,R2CISourceReader read,void *context,R2EvidenceScopedPage *out)
{
    return r2_ci_workspace_resolve_using(w,index,id,read,context,NULL,NULL,out);
}

/* Separate optional checkpoint store, never initialize over a legacy DB. */
static inline int r2_ci_workspace_db_ready(sqlite3 *db)
{
    int64_t id=0,v=0;
    return db && r2_ci_scalar(db,"PRAGMA main.application_id;",&id)==0 &&
        r2_ci_scalar(db,"PRAGMA main.user_version;",&v)==0 && id==R2_CI_WORKSPACE_APPLICATION_ID && v==1;
}
static inline int r2_ci_workspace_db_init(sqlite3 *db,const size_t quota[R2_CI_WORKSPACE_CLASSES])
{
    R2CIWorkspace w={0};
    if (!db || r2_ci_workspace_setup(&w,quota) || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t id=0,v=0,n=0;
    int ok=r2_ci_scalar(db,"PRAGMA main.application_id;",&id)==0 && r2_ci_scalar(db,"PRAGMA main.user_version;",&v)==0;
    if (ok && id==0 && v==0) {
        ok=r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE name NOT GLOB 'sqlite_*';",&n)==0 && !n;
        if (ok) ok=sqlite3_exec(db,
            "CREATE TABLE main.ci_workspace_meta(id INTEGER PRIMARY KEY CHECK(id=1),store BLOB NOT NULL CHECK(typeof(store)='blob' AND length(store)=16 AND store<>zeroblob(16)),generation INTEGER NOT NULL CHECK(generation>=0),next_id INTEGER NOT NULL CHECK(next_id>0),q1 INTEGER NOT NULL,q2 INTEGER NOT NULL,q3 INTEGER NOT NULL,q4 INTEGER NOT NULL,q5 INTEGER NOT NULL);"
            "CREATE TABLE main.ci_workspace_item(id INTEGER PRIMARY KEY CHECK(id>0),generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16),owner INTEGER NOT NULL CHECK(owner BETWEEN 1 AND 7),native_id INTEGER NOT NULL CHECK(native_id>0),observation INTEGER NOT NULL,revision INTEGER NOT NULL,digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),priority INTEGER NOT NULL,state INTEGER NOT NULL,UNIQUE(generation,owner,native_id));"
            "PRAGMA main.application_id=1379021655;PRAGMA main.user_version=1;",NULL,NULL,NULL)==SQLITE_OK;
        sqlite3_stmt *st=NULL;
        int rc=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_workspace_meta VALUES(1,randomblob(16),0,1,?1,?2,?3,?4,?5);",-1,&st,NULL):SQLITE_ERROR;
        for (int i=0;rc==SQLITE_OK && i<5;i++) rc=sqlite3_bind_int64(st,i+1,(int64_t)quota[i]);
        if (rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    } else if (ok) ok=r2_ci_workspace_db_ready(db);
    /* Existing checkpoint quotas are not silently changed by initialization. */
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,"SELECT q1,q2,q3,q4,q5 FROM main.ci_workspace_meta WHERE id=1;",-1,&st,NULL):SQLITE_ERROR;
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=ok && rc==SQLITE_ROW;
    for (int i=0;ok && i<5;i++) ok=sqlite3_column_type(st,i)==SQLITE_INTEGER && sqlite3_column_int64(st,i)==(int64_t)quota[i];
    if (ok) ok=sqlite3_step(st)==SQLITE_DONE;
    if (sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(db,ok);
}

static inline int r2_ci_workspace_load_tx(sqlite3 *db,R2CIWorkspace *out)
{
    R2CIWorkspace w={0};sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT generation,next_id,q1,q2,q3,q4,q5,store FROM main.ci_workspace_meta WHERE id=1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW;
    for (int i=0;ok && i<7;i++) ok=sqlite3_column_type(st,i)==SQLITE_INTEGER;
    if (ok) {
        w.generation=w.checkpoint=sqlite3_column_int64(st,0);w.next_id=sqlite3_column_int64(st,1);
        for (int i=0;i<5;i++) {int64_t q=sqlite3_column_int64(st,i+2);if (q<0 || q>R2_CI_WORKSPACE_MAX) ok=0;else w.quota[i]=(size_t)q;}
        const void *store=sqlite3_column_type(st,7)==SQLITE_BLOB && sqlite3_column_bytes(st,7)==16?sqlite3_column_blob(st,7):NULL;
        if (store) memcpy(w.store.bytes,store,16);else ok=0;
        if (ok) ok=r2_evidence_generation_valid(&w.store) && sqlite3_step(st)==SQLITE_DONE;
    }
    if (sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    st=NULL;rc=sqlite3_prepare_v2(db,"SELECT id,generation,owner,native_id,observation,revision,digest,priority,state FROM main.ci_workspace_item ORDER BY id LIMIT 65;",-1,&st,NULL);
    if (rc==SQLITE_OK) while ((rc=sqlite3_step(st))==SQLITE_ROW) {
        if (w.count>=R2_CI_WORKSPACE_MAX) {rc=SQLITE_ERROR;break;}
        R2CIActivation *a=&w.items[w.count];
        const void *g=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
        const void *d=sqlite3_column_type(st,6)==SQLITE_BLOB && sqlite3_column_bytes(st,6)==32?sqlite3_column_blob(st,6):NULL;
        ok=g && d;
        for (int i=0;ok && i<9;i++) if (i!=1 && i!=6) ok=sqlite3_column_type(st,i)==SQLITE_INTEGER;
        if (!ok) {rc=SQLITE_ERROR;break;}
        int64_t owner=sqlite3_column_int64(st,2),priority=sqlite3_column_int64(st,7),state=sqlite3_column_int64(st,8);
        if (owner<1 || owner>7 || priority<1 || priority>R2_CI_WORKSPACE_CLASSES ||
            (state!=R2_CI_ACTIVE && state!=R2_CI_SUSPENDED)) {rc=SQLITE_ERROR;break;}
        a->id=sqlite3_column_int64(st,0);memcpy(a->receipt.key.generation.bytes,g,16);
        a->receipt.key.owner=(R2EvidenceOwner)owner;a->receipt.key.id=sqlite3_column_int64(st,3);
        a->receipt.observation=sqlite3_column_int64(st,4);a->receipt.revision=sqlite3_column_int64(st,5);
        memcpy(a->receipt.digest,d,32);a->receipt.status=R2_CI_RESOLVED;a->receipt.known=R2_CI_REV_PRESENT;
        a->priority=(R2CIFocusClass)priority;a->state=(R2CIActivationState)state;w.count++;
    }
    if (sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || !r2_ci_workspace_valid(&w) ||
        r2_ci_workspace_digest(&w,w.checkpoint_digest)) return -1;
    *out=w;return 0;
}

static inline int r2_ci_workspace_load(sqlite3 *db,R2CIWorkspace *out)
{
    if (!out) return -1;
    *out=(R2CIWorkspace){0};
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_workspace_db_ready(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIWorkspace w={0};int ok=r2_ci_workspace_load_tx(db,&w)==0;
    if (r2_ci_finish(db,ok)) return -1;
    *out=w;return 0;
}

static inline int r2_ci_workspace_equal(const R2CIWorkspace *a,const R2CIWorkspace *b)
{
    if (a->generation!=b->generation || a->next_id!=b->next_id || a->count!=b->count ||
        memcmp(a->store.bytes,b->store.bytes,16) || memcmp(a->quota,b->quota,sizeof(a->quota))) return 0;
    for (size_t i=0;i<a->count;i++) {
        const R2CIActivation *x=&a->items[i],*y=&b->items[i];
        if (x->id!=y->id || x->priority!=y->priority || x->state!=y->state ||
            x->receipt.observation!=y->receipt.observation || !r2_ci_revision_matches(&x->receipt,&y->receipt)) return 0;
    }
    return 1;
}

/* Persist one coherent bounded working set, not source data. Compare
 * both the generation and exact loaded checkpoint receipt inside the
 * write transaction. A copied branch can have the same counter but
 * different activations; a counter alone is not a compare-and-swap.
 * Caller serializes access to RAM workspace and each SQLite connection. */
static inline int r2_ci_workspace_checkpoint_tx(sqlite3 *db,const R2CIWorkspace *w)
{
    if (!db || !w || !r2_ci_workspace_valid(w) || sqlite3_get_autocommit(db) ||
        sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    R2CIWorkspace previous={0};
    int ok=r2_ci_workspace_load_tx(db,&previous)==0 && previous.generation==w->checkpoint &&
        !memcmp(previous.store.bytes,w->store.bytes,16) &&
        !memcmp(previous.checkpoint_digest,w->checkpoint_digest,sizeof(w->checkpoint_digest)) &&
        !memcmp(previous.quota,w->quota,sizeof(w->quota)) && previous.next_id<=w->next_id;
    if (ok && w->generation==w->checkpoint) return r2_ci_workspace_equal(w,&previous)?0:-1;
    if (ok) ok=sqlite3_exec(db,"DELETE FROM main.ci_workspace_item;",NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_workspace_item VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9);",-1,&st,NULL):SQLITE_ERROR;
    for (size_t i=0;rc==SQLITE_OK && i<w->count;i++) {
        const R2CIActivation *a=&w->items[i];
        rc=sqlite3_bind_int64(st,1,a->id);
        if (rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,a->receipt.key.generation.bytes,16,SQLITE_TRANSIENT);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,a->receipt.key.owner);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,a->receipt.key.id);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,a->receipt.observation);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,a->receipt.revision);
        if (rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,a->receipt.digest,32,SQLITE_TRANSIENT);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,8,a->priority);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,9,a->state);
        if (rc==SQLITE_OK) rc=sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(db)==1?sqlite3_reset(st):SQLITE_ERROR;
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_OK;
    st=NULL;rc=ok?sqlite3_prepare_v2(db,"UPDATE main.ci_workspace_meta SET generation=?1,next_id=?2 WHERE id=1 AND generation=?3;",-1,&st,NULL):SQLITE_ERROR;
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,w->generation);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,w->next_id);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,w->checkpoint);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    R2CIWorkspace saved={0};
    if (ok) ok=r2_ci_workspace_load_tx(db,&saved)==0 && r2_ci_workspace_equal(w,&saved);
    return ok?0:-1;
}


/* Legacy entry point retains the original readiness and commit contract.
 * The transaction-only implementation never changes the caller's RAM
 * checkpoint; only the owner of a successful COMMIT may advance it. */
static inline int r2_ci_workspace_checkpoint(sqlite3 *db,R2CIWorkspace *w)
{
    unsigned char digest[R2_CI_DIGEST_BYTES];
    if(!db || !w || !r2_ci_workspace_valid(w) || !sqlite3_get_autocommit(db) ||
        !r2_ci_workspace_db_ready(db) || r2_ci_workspace_digest(w,digest) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=!r2_ci_workspace_checkpoint_tx(db,w);
    if(r2_ci_finish(db,ok)) return -1;
    w->checkpoint=w->generation;
    memcpy(w->checkpoint_digest,digest,sizeof(digest));
    return 0;
}

#endif
