#ifndef R2_CI_THREAD_H
#define R2_CI_THREAD_H
#include "r2_ci_workspace.h"
#include "r2_ci_registry.h"
#include "r2_ci_consolidation.h"

#define R2_CI_THREAD_DEPS 16
#define R2_CI_THREAD_NOTE 1024
/* Durable continuation metadata in the existing workspace store. ACTIVE is
 * last recorded attention, not a live worker or an authorized action. */
typedef enum { R2_CI_THREAD_SUSPENDED=1,R2_CI_THREAD_WAITING,
    R2_CI_THREAD_ACTIVE,R2_CI_THREAD_COMPLETED,R2_CI_THREAD_ABANDONED } R2CIThreadState;
typedef struct {
    R2EvidenceGeneration store,target;
    int64_t id,version,stage;
    R2CIThreadState state;
    char note[R2_CI_THREAD_NOTE+1];
    size_t count;
    R2CIRevision deps[R2_CI_THREAD_DEPS];
    /* Exact last loaded/committed checkpoint; not a persisted field. */
    unsigned char checkpoint_digest[R2_CI_DIGEST_BYTES];
} R2CIThread;

static inline int r2_ci_thread_valid(const R2CIThread *t)
{
    if (!t || !r2_evidence_generation_valid(&t->store) || !r2_evidence_generation_valid(&t->target) ||
        t->id<0 || t->version<0 || (!t->id)!=( !t->version) || t->stage<0 ||
        t->state<1 || t->state>5 || !memchr(t->note,0,sizeof(t->note)) || t->count>R2_CI_THREAD_DEPS) return 0;
    for(size_t i=0;i<t->count;i++) {
        const R2CIRevision *r=&t->deps[i];
        if(!r2_evidence_key_valid(&r->key) || r->status!=R2_CI_RESOLVED || r->known!=R2_CI_REV_PRESENT || r->revision<=0 || r->observation<r->revision) return 0;
        for(size_t j=0;j<i;j++) if(r2_evidence_key_equal(&r->key,&t->deps[j].key)) return 0;
    }
    return 1;
}
/* The version is a counter, not the identity of the loaded checkpoint.
 * Encode only persisted content; never include the RAM-only base digest.
 * Status and known are implicit resolved/present for validated dependencies. */
static inline int r2_ci_thread_checkpoint_digest(const R2CIThread *t,unsigned char out[R2_CI_DIGEST_BYTES])
{
    if(!out) return -1;
    memset(out,0,R2_CI_DIGEST_BYTES);
    if(!r2_ci_thread_valid(t) || !t->id || !t->version) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    static const unsigned char domain[]="R2 thread checkpoint v1";
    size_t note_len=strlen(t->note);
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        EVP_DigestUpdate(ctx,domain,sizeof(domain))==1 &&
        EVP_DigestUpdate(ctx,t->store.bytes,sizeof(t->store.bytes))==1 &&
        EVP_DigestUpdate(ctx,t->target.bytes,sizeof(t->target.bytes))==1 &&
        r2_ci_digest_u64(ctx,(uint64_t)t->id) &&
        r2_ci_digest_u64(ctx,(uint64_t)t->version) &&
        r2_ci_digest_u64(ctx,(uint64_t)t->stage) &&
        r2_ci_digest_u64(ctx,(uint64_t)t->state) &&
        r2_ci_digest_u64(ctx,(uint64_t)note_len) &&
        EVP_DigestUpdate(ctx,t->note,note_len)==1 &&
        r2_ci_digest_u64(ctx,(uint64_t)t->count);
    for(size_t i=0;ok && i<t->count;i++) {
        const R2CIRevision *r=&t->deps[i];
        ok=EVP_DigestUpdate(ctx,r->key.generation.bytes,sizeof(r->key.generation.bytes))==1 &&
            r2_ci_digest_u64(ctx,(uint64_t)r->key.owner) &&
            r2_ci_digest_u64(ctx,(uint64_t)r->key.id) &&
            r2_ci_digest_u64(ctx,(uint64_t)r->observation) &&
            r2_ci_digest_u64(ctx,(uint64_t)r->revision) &&
            EVP_DigestUpdate(ctx,r->digest,sizeof(r->digest))==1;
    }
    unsigned int n=0;
    if(ok) ok=EVP_DigestFinal_ex(ctx,out,&n)==1 && n==R2_CI_DIGEST_BYTES;
    EVP_MD_CTX_free(ctx);
    if(!ok) memset(out,0,R2_CI_DIGEST_BYTES);
    return ok?0:-1;
}
static inline int r2_ci_thread_init(sqlite3 *db)
{
    if(!r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,"CREATE TABLE IF NOT EXISTS main.ci_thread(id INTEGER PRIMARY KEY AUTOINCREMENT,version INTEGER NOT NULL CHECK(version>0),target BLOB NOT NULL CHECK(typeof(target)='blob' AND length(target)=16),stage INTEGER NOT NULL CHECK(stage>=0),state INTEGER NOT NULL CHECK(state BETWEEN 1 AND 5),note TEXT NOT NULL CHECK(length(CAST(note AS BLOB))<=1024));"
        "CREATE TABLE IF NOT EXISTS main.ci_thread_dep(thread INTEGER NOT NULL REFERENCES ci_thread(id),ordinal INTEGER NOT NULL CHECK(ordinal BETWEEN 0 AND 15),generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16),owner INTEGER NOT NULL CHECK(owner BETWEEN 1 AND 7),native_id INTEGER NOT NULL CHECK(native_id>0),observation INTEGER NOT NULL,revision INTEGER NOT NULL CHECK(revision>0 AND observation>=revision),digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),PRIMARY KEY(thread,ordinal),UNIQUE(thread,generation,owner,native_id));"
        "CREATE INDEX IF NOT EXISTS main.ci_thread_dep_source ON ci_thread_dep(generation,owner,native_id,thread);"
        "CREATE INDEX IF NOT EXISTS main.ci_thread_state ON ci_thread(state,id);",NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if(ok) ok=sqlite3_prepare_v2(db,"SELECT t.id,t.version,t.target,t.stage,t.state,t.note,d.ordinal,d.generation,d.owner,d.native_id,d.observation,d.revision,d.digest FROM main.ci_thread t JOIN main.ci_thread_dep d ON d.thread=t.id LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if(sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(db,ok);
}
static inline int r2_ci_thread_load_tx(sqlite3 *db,int64_t id,R2CIThread *out)
{
    *out=(R2CIThread){0};R2CIThread t={.id=id};sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT t.version,t.target,t.stage,t.state,t.note,m.store FROM main.ci_thread t CROSS JOIN main.ci_workspace_meta m WHERE t.id=?1 AND m.id=1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        const void *target=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
        const void *store=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==16?sqlite3_column_blob(st,5):NULL;
        const unsigned char *note=sqlite3_column_type(st,4)==SQLITE_TEXT?sqlite3_column_text(st,4):NULL;
        int n=sqlite3_column_bytes(st,4);
        if(!target || !store || !note || n<0 || n>R2_CI_THREAD_NOTE || memchr(note,0,(size_t)n) || sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_type(st,2)!=SQLITE_INTEGER || sqlite3_column_type(st,3)!=SQLITE_INTEGER) rc=SQLITE_ERROR;
        else {
            int64_t state=sqlite3_column_int64(st,3);
            if(state<R2_CI_THREAD_SUSPENDED || state>R2_CI_THREAD_ABANDONED) rc=SQLITE_ERROR;
            else {memcpy(t.target.bytes,target,16);memcpy(t.store.bytes,store,16);memcpy(t.note,note,(size_t)n);t.version=sqlite3_column_int64(st,0);t.stage=sqlite3_column_int64(st,2);t.state=(R2CIThreadState)state;rc=sqlite3_step(st);}
        }
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    st=NULL;rc=sqlite3_prepare_v2(db,"SELECT ordinal,generation,owner,native_id,observation,revision,digest FROM main.ci_thread_dep WHERE thread=?1 ORDER BY ordinal LIMIT 17;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(t.count>=R2_CI_THREAD_DEPS || sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_int64(st,0)!=(int64_t)t.count) {rc=SQLITE_ERROR;break;}
        R2CIRevision *r=&t.deps[t.count];
        const void *g=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
        const void *d=sqlite3_column_type(st,6)==SQLITE_BLOB && sqlite3_column_bytes(st,6)==32?sqlite3_column_blob(st,6):NULL;
        int ok=g && d;for(int i=2;ok && i<=5;i++) ok=sqlite3_column_type(st,i)==SQLITE_INTEGER;
        int64_t owner=sqlite3_column_int64(st,2);
        if(!ok || owner<1 || owner>7) {rc=SQLITE_ERROR;break;}
        memcpy(r->key.generation.bytes,g,16);memcpy(r->digest,d,32);r->key.owner=(R2EvidenceOwner)owner;r->key.id=sqlite3_column_int64(st,3);r->observation=sqlite3_column_int64(st,4);r->revision=sqlite3_column_int64(st,5);r->status=R2_CI_RESOLVED;r->known=R2_CI_REV_PRESENT;t.count++;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || !r2_ci_thread_valid(&t) || t.version<=0 ||
        r2_ci_thread_checkpoint_digest(&t,t.checkpoint_digest)) return -1;
    *out=t;return 1;
}
static inline int r2_ci_thread_load(sqlite3 *db,int64_t id,R2CIThread *out)
{
    if(!out) return -1;
    *out=(R2CIThread){0};
    if(id<=0 || !r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIThread t={0};int rc=r2_ci_thread_load_tx(db,id,&t);
    if(r2_ci_finish(db,rc>=0)) return -1;
    if(rc==1) *out=t;
    return rc;
}
static inline int r2_ci_thread_equal(const R2CIThread *a,const R2CIThread *b)
{
    if(a->id!=b->id || a->version!=b->version || a->stage!=b->stage || a->state!=b->state || a->count!=b->count || strcmp(a->note,b->note) || memcmp(a->store.bytes,b->store.bytes,16) || memcmp(a->target.bytes,b->target.bytes,16)) return 0;
    for(size_t i=0;i<a->count;i++) if(a->deps[i].observation!=b->deps[i].observation || !r2_ci_revision_matches(&a->deps[i],&b->deps[i])) return 0;
    return 1;
}
/* Prepare a new suspended thread tied to these particular stores. */
static inline int r2_ci_thread_prepare(sqlite3 *db,sqlite3 *index,R2CIThread *out)
{
    if(!out) return -1;
    *out=(R2CIThread){0};R2CIWorkspace w={0};R2CIThread t={.state=R2_CI_THREAD_SUSPENDED};
    if(!index || r2_ci_workspace_load(db,&w) || !sqlite3_get_autocommit(index) || r2_ci_consolidation_token(index,&t.target)) return -1;
    t.store=w.store;*out=t;return 0;
}
/* Internal transaction-owned checkpoint write. Caller verifies target and
 * fresh evidence when needed, owns rollback/commit and publishes only after
 * commit. This allows creation receipts and checkpoints to commit together. */
static inline int r2_ci_thread_save_tx(sqlite3 *db,R2CIThread *t)
{
    if(!db || sqlite3_get_autocommit(db) || !r2_ci_thread_valid(t) || t->version==INT64_MAX) return -1;
    R2CIWorkspace w={0};R2CIThread next=*t;
    int ok=r2_ci_workspace_load_tx(db,&w)==0 && !memcmp(w.store.bytes,t->store.bytes,16);
    if(!ok) return -1;
    if(t->id) {
        R2CIThread old={0};int rc=r2_ci_thread_load_tx(db,t->id,&old);
        if(rc<0) return -1;
        if(rc!=1 || old.version!=t->version || old.state>=R2_CI_THREAD_COMPLETED ||
            memcmp(old.target.bytes,t->target.bytes,16) ||
            memcmp(old.checkpoint_digest,t->checkpoint_digest,R2_CI_DIGEST_BYTES)) return 1;
    }
    sqlite3_stmt *st=NULL;next.version++;
    int rc=sqlite3_prepare_v2(db,t->id?"UPDATE main.ci_thread SET version=?1,target=?2,stage=?3,state=?4,note=?5 WHERE id=?6 AND version=?7;":"INSERT INTO main.ci_thread(version,target,stage,state,note) VALUES(?1,?2,?3,?4,?5);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,next.version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,next.target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,next.stage);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,4,next.state);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,5,next.note,-1,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK && t->id) rc=sqlite3_bind_int64(st,6,t->id);
    if(rc==SQLITE_OK && t->id) rc=sqlite3_bind_int64(st,7,t->version);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(!t->id) next.id=sqlite3_last_insert_rowid(db);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1 && next.id>0;st=NULL;
    rc=ok?sqlite3_prepare_v2(db,"DELETE FROM main.ci_thread_dep WHERE thread=?1;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,next.id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;st=NULL;
    rc=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_thread_dep VALUES(?1,?2,?3,?4,?5,?6,?7,?8);",-1,&st,NULL):SQLITE_ERROR;
    for(size_t i=0;rc==SQLITE_OK && i<next.count;i++) {
        const R2CIRevision *r=&next.deps[i];
        rc=sqlite3_bind_int64(st,1,next.id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,(int64_t)i);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,r->key.generation.bytes,16,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,4,r->key.owner);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,r->key.id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,r->observation);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,7,r->revision);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,8,r->digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(db)==1?sqlite3_reset(st):SQLITE_ERROR;
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_OK;
    R2CIThread saved={0};if(ok) ok=r2_ci_thread_load_tx(db,next.id,&saved)==1 && r2_ci_thread_equal(&next,&saved);
    if(!ok) return -1;
    *t=saved;return 0;
}
/* Return 0 committed, 1 stale/unavailable evidence or competing checkpoint,
 * -1 error. Active checkpoints require fresh exact dependency resolution.
 * Suspended/terminal checkpoints preserve progress even during source outage.
 * Caller owns the thread, serializes connections and decides when to resume.
 * No source lock spans a workspace transaction; no global atomic snapshot. */
static inline int r2_ci_thread_save(sqlite3 *db,sqlite3 *index,R2CIThread *t,R2CISourceReader read,void *ctx)
{
    R2EvidenceGeneration target={0};
    if(!r2_ci_thread_valid(t) || t->version==INT64_MAX || !r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || !index || !sqlite3_get_autocommit(index) || r2_ci_consolidation_token(index,&target) || memcmp(target.bytes,t->target.bytes,16)) return -1;
    R2CIThread next=*t;
    if(t->state==R2_CI_THREAD_ACTIVE) {
        if(!read) return -1;
        unsigned probed=0;
        for(size_t i=0;i<t->count;i++) {
            const R2CIRevision *r=&t->deps[i];unsigned mask=1u<<r->key.owner;
            if(!(probed&mask)) {R2CIRegistryOwner o={0};int rc=r2_ci_registry_probe_bound(index,r->key.owner,read,ctx,r2_ci_target_bound,&target,&o);if(rc) return rc;if(o.status!=R2_CI_RESOLVED || memcmp(o.last_generation.bytes,r->key.generation.bytes,16)) return 1;probed|=mask;}
            R2CIRevision now={0};R2EvidenceScopedPage p={0};int rc=r2_ci_revision_refresh_bound(index,&r->key,read,ctx,r2_ci_target_bound,&target,&now,&p);r2_evidence_scoped_release(&p);
            if(rc) return rc;
            if(!r2_ci_revision_matches(r,&now) || now.observation<r->observation) return 1;
            next.deps[i]=now;
        }
        if(t->count) {R2CIResolution status[R2_CI_THREAD_DEPS];if(r2_ci_registry_dependencies(index,next.deps,next.count,status)) return -1;for(size_t i=0;i<next.count;i++) if(status[i]!=R2_CI_RESOLVED) return 1;}
    }
    if(!r2_ci_target_bound(index,&target) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int rc=r2_ci_thread_save_tx(db,&next);
    if(rc) {
        r2_ci_finish(db,0);
        return sqlite3_get_autocommit(db)?rc:-1;
    }
    if(r2_ci_finish(db,1)) return -1;
    *t=next;return 0;
}
/* Bounded discovery, not a scheduler: load complete thread checkpoints
 * in one snapshot. A recorded ACTIVE thread still needs reconciliation. */
#define R2_CI_THREAD_PAGE_MAX 8
typedef struct {
    R2CIThread items[R2_CI_THREAD_PAGE_MAX];
    size_t count;
    int64_t next_after;
    int has_more;
} R2CIThreadPage;
static inline int r2_ci_thread_page(sqlite3 *db,R2CIThreadState state,int64_t after,int64_t through,size_t limit,R2CIThreadPage *out)
{
    if(!out) return -1;
    *out=(R2CIThreadPage){0};
    if(state<1 || state>5 || after<0 || through<after || !limit || limit>R2_CI_THREAD_PAGE_MAX || !r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIThreadPage p={.next_after=after};sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT id FROM main.ci_thread WHERE state=?1 AND id>?2 AND id<=?3 ORDER BY id LIMIT ?4;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,state);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,(int64_t)limit+1);
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t id=sqlite3_column_int64(st,0);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=p.next_after || id>through) {rc=SQLITE_ERROR;break;}
        if(p.count==limit) {p.has_more=1;rc=SQLITE_DONE;break;}
        if(r2_ci_thread_load_tx(db,id,&p.items[p.count])!=1 || p.items[p.count].state!=state) {rc=SQLITE_ERROR;break;}
        p.count++;p.next_after=id;
    }
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(r2_ci_finish(db,ok)) return -1;
    *out=p;return 0;
}
#endif
