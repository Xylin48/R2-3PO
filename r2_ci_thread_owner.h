#ifndef R2_CI_THREAD_OWNER_H
#define R2_CI_THREAD_OWNER_H
#include "r2_ci_thread.h"

/* A caller-issued stable operation token identifies one cognitive task
 * admission. The first initial dependency is its recorded origin, not
 * an authorization to act. Other dependencies and the continuation may
 * change later; the initial admission receipt remains immutable. */
typedef struct {
    R2EvidenceGeneration operation;
    R2EvidenceKey origin;
    int64_t origin_revision;
    unsigned char origin_digest[32],initial_digest[32];
    R2CIThread thread;
} R2CIOwnedThread;

typedef enum {R2_CI_ADMIT_ERROR=-1,R2_CI_ADMIT_CREATED=0,R2_CI_ADMIT_REPLAY,
    R2_CI_ADMIT_CONFLICT,R2_CI_ADMIT_UNRESOLVED} R2CIAdmission;

static inline int r2_ci_thread_owner_init(sqlite3 *db)
{
    if(!r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,"CREATE TABLE IF NOT EXISTS main.ci_thread_origin(operation BLOB PRIMARY KEY NOT NULL CHECK(typeof(operation)='blob' AND length(operation)=16 AND operation<>zeroblob(16)),"
        "thread INTEGER NOT NULL UNIQUE REFERENCES ci_thread(id),generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16),"
        "owner INTEGER NOT NULL CHECK(owner BETWEEN 1 AND 7),native_id INTEGER NOT NULL CHECK(native_id>0),origin_revision INTEGER NOT NULL CHECK(origin_revision>0),"
        "origin_digest BLOB NOT NULL CHECK(typeof(origin_digest)='blob' AND length(origin_digest)=32),format INTEGER NOT NULL CHECK(format=1),"
        "initial_digest BLOB NOT NULL CHECK(typeof(initial_digest)='blob' AND length(initial_digest)=32));"
        "CREATE INDEX IF NOT EXISTS main.ci_thread_origin_source ON ci_thread_origin(generation,owner,native_id,thread);",NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if(ok) ok=sqlite3_prepare_v2(db,"SELECT o.operation,o.thread,o.generation,o.owner,o.native_id,o.origin_revision,o.origin_digest,o.format,o.initial_digest FROM main.ci_thread_origin o JOIN main.ci_thread t ON t.id=o.thread LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if(sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(db,ok);
}

/* Versioned exact-field fingerprint of the initial checkpoint proposal.
 * Observation counters are excluded: rereading identical evidence is not
 * a different task. Order is significant. No struct padding or prose copy. */
static inline int r2_ci_thread_initial_digest(const R2CIThread *t,unsigned char out[32])
{
    if(!out) return -1;
    memset(out,0,32);
    if(!r2_ci_thread_valid(t) || t->id || t->version || !t->count || t->state!=R2_CI_THREAD_SUSPENDED) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();if(!ctx) return -1;
    size_t n=strlen(t->note);
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 && EVP_DigestUpdate(ctx,"R2-thread-admission-v1",sizeof("R2-thread-admission-v1")-1)==1 &&
        EVP_DigestUpdate(ctx,t->store.bytes,16)==1 && EVP_DigestUpdate(ctx,t->target.bytes,16)==1 &&
        r2_ci_digest_u64(ctx,(uint64_t)t->state) && r2_ci_digest_u64(ctx,(uint64_t)t->stage) &&
        r2_ci_digest_u64(ctx,n) && EVP_DigestUpdate(ctx,t->note,n)==1 && r2_ci_digest_u64(ctx,t->count);
    for(size_t i=0;ok && i<t->count;i++) {
        const R2CIRevision *r=&t->deps[i];
        ok=EVP_DigestUpdate(ctx,r->key.generation.bytes,16)==1 && r2_ci_digest_u64(ctx,r->key.owner) &&
            r2_ci_digest_u64(ctx,(uint64_t)r->key.id) && r2_ci_digest_u64(ctx,(uint64_t)r->revision) && EVP_DigestUpdate(ctx,r->digest,32)==1;
    }
    unsigned int len=0;if(ok) ok=EVP_DigestFinal_ex(ctx,out,&len)==1 && len==32;
    EVP_MD_CTX_free(ctx);if(!ok) memset(out,0,32);return ok?0:-1;
}

static inline int r2_ci_thread_origin_read_tx(sqlite3 *db,const R2EvidenceGeneration *operation,R2CIOwnedThread *out)
{
    *out=(R2CIOwnedThread){0};sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT thread,generation,owner,native_id,origin_revision,origin_digest,format,initial_digest FROM main.ci_thread_origin WHERE operation=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,operation->bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;int64_t id=0;R2CIOwnedThread v={.operation=*operation};
    if(found) {
        const void *g=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
        const void *d=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==32?sqlite3_column_blob(st,5):NULL;
        const void *h=sqlite3_column_type(st,7)==SQLITE_BLOB && sqlite3_column_bytes(st,7)==32?sqlite3_column_blob(st,7):NULL;
        int ok=g && d && h;
        for(int i=0;ok && i<7;i++) if(i!=1 && i!=5) ok=sqlite3_column_type(st,i)==SQLITE_INTEGER;
        if(ok) {
            id=sqlite3_column_int64(st,0);memcpy(v.origin.generation.bytes,g,16);memcpy(v.origin_digest,d,32);memcpy(v.initial_digest,h,32);
            v.origin.owner=sqlite3_column_int(st,2);v.origin.id=sqlite3_column_int64(st,3);v.origin_revision=sqlite3_column_int64(st,4);
            ok=id>0 && r2_evidence_key_valid(&v.origin) && v.origin_revision>0 && sqlite3_column_int64(st,6)==1;
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    if(r2_ci_thread_load_tx(db,id,&v.thread)!=1) return -1;
    *out=v;return 1;
}

/* Recover admission by operation token, including terminal threads. This
 * returns stored state only, never fresh evidence or a resume decision. */
static inline int r2_ci_thread_origin_read(sqlite3 *db,const R2EvidenceGeneration *operation,R2CIOwnedThread *out)
{
    if(!out) return -1;
    *out=(R2CIOwnedThread){0};
    if(!r2_evidence_generation_valid(operation) || !r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIOwnedThread v={0};int rc=r2_ci_thread_origin_read_tx(db,operation,&v);
    if(r2_ci_finish(db,rc>=0)) return -1;
    if(rc==1) *out=v;
    return rc;
}

static inline int r2_ci_thread_origin_matches(const R2CIOwnedThread *v,const R2CIThread *t,const unsigned char digest[32])
{
    return !memcmp(v->thread.store.bytes,t->store.bytes,16) && !memcmp(v->thread.target.bytes,t->target.bytes,16) &&
        r2_evidence_key_equal(&v->origin,&t->deps[0].key) && v->origin_revision==t->deps[0].revision &&
        !memcmp(v->origin_digest,t->deps[0].digest,32) && !memcmp(v->initial_digest,digest,32);
}

/* New admission is suspended and needs an observed origin receipt in the
 * target index. Replay works after source outage or task completion. Caller
 * must durably retain its token before submission. The thread plus admission
 * receipt commit atomically. No workspace transaction spans source access. */
static inline R2CIAdmission r2_ci_thread_admit(sqlite3 *db,sqlite3 *index,const R2EvidenceGeneration *operation,
    const R2CIThread *proposal,R2CIOwnedThread *out)
{
    if(!out) return R2_CI_ADMIT_ERROR;
    *out=(R2CIOwnedThread){0};unsigned char digest[32];R2EvidenceGeneration target={0};
    if(!r2_evidence_generation_valid(operation) || r2_ci_thread_initial_digest(proposal,digest) ||
        !r2_ci_workspace_db_ready(db) || !sqlite3_get_autocommit(db) || !index || !sqlite3_get_autocommit(index) ||
        r2_ci_consolidation_token(index,&target) || memcmp(target.bytes,proposal->target.bytes,16)) return R2_CI_ADMIT_ERROR;
    R2CIRevision origin={0};int observed=r2_ci_revision_read(index,&proposal->deps[0].key,&origin);
    int eligible=observed==1 && r2_ci_revision_matches(&origin,&proposal->deps[0]) && origin.observation>=proposal->deps[0].observation;
    if(sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_ADMIT_ERROR;
    R2CIWorkspace w={0};if(r2_ci_workspace_load_tx(db,&w) || memcmp(w.store.bytes,proposal->store.bytes,16)) {r2_ci_finish(db,0);return R2_CI_ADMIT_ERROR;}
    R2CIOwnedThread v={0};int found=r2_ci_thread_origin_read_tx(db,operation,&v);
    if(found<0) {r2_ci_finish(db,0);return R2_CI_ADMIT_ERROR;}
    if(found) {
        if(!r2_ci_thread_origin_matches(&v,proposal,digest)) {r2_ci_finish(db,0);return R2_CI_ADMIT_CONFLICT;}
        if(r2_ci_finish(db,1)) return R2_CI_ADMIT_ERROR;
        *out=v;return R2_CI_ADMIT_REPLAY;
    }
    if(!eligible) {r2_ci_finish(db,0);return observed<0?R2_CI_ADMIT_ERROR:R2_CI_ADMIT_UNRESOLVED;}
    R2CIThread t=*proposal;int ok=r2_ci_thread_save_tx(db,&t)==0;
    sqlite3_stmt *st=NULL;int rc=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_thread_origin VALUES(?1,?2,?3,?4,?5,?6,?7,1,?8);",-1,&st,NULL):SQLITE_ERROR;
    const R2CIRevision *r=&proposal->deps[0];
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,operation->bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t.id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,r->key.generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,4,r->key.owner);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,r->key.id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,r->revision);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,r->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,8,digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if(ok) ok=r2_ci_thread_origin_read_tx(db,operation,&v)==1 && r2_ci_thread_origin_matches(&v,proposal,digest) && r2_ci_thread_equal(&v.thread,&t);
    if(r2_ci_finish(db,ok)) return R2_CI_ADMIT_ERROR;
    *out=v;return R2_CI_ADMIT_CREATED;
}
#endif
