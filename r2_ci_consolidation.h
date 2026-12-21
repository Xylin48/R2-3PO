#ifndef R2_CI_CONSOLIDATION_H
#define R2_CI_CONSOLIDATION_H

#include "r2_ci_revision.h"

/* First deterministic intermediate job: bind one observed turn revision.
 * Queue is a dedicated optional database. No source text or executable
 * instruction is stored. Caller owns one serialized worker per queue. */
#define R2_CI_QUEUE_APP_ID 1379021656
#define R2_CI_TURN_BIND_FORMAT 1

typedef enum {R2_CI_JOB_PENDING=1,R2_CI_JOB_CLAIMED,R2_CI_JOB_DEFERRED,
    R2_CI_JOB_SUPERSEDED,R2_CI_JOB_ACKED} R2CIJobState;
typedef struct {
    R2EvidenceGeneration queue,target;
    R2CIRevision input;
    int64_t id,attempt,episode;
    R2CIJobState state;
} R2CIJob;

static inline int r2_ci_job_input_valid(const R2CIRevision *r)
{
    return r && r2_evidence_key_valid(&r->key) && r->key.owner==R2_EVIDENCE_LIFE_LOG &&
        r->status==R2_CI_RESOLVED && r->known==R2_CI_REV_PRESENT &&
        r->revision>0 && r->observation>=r->revision;
}

/* A resolved or absent record may dispose of a previously queued
 * turn only if its observed content history can follow that receipt.
 * Temporary unavailability and generation changes keep their original
 * disposition semantics; they are not resolved content continuations. */
static inline int r2_ci_job_observation_compatible(const R2CIRevision *input,const R2CIRevision *current)
{
    if(!r2_ci_job_input_valid(input) || !current ||
        !r2_evidence_key_equal(&input->key,&current->key) ||
        current->observation<input->observation) return 0;
    if(current->status==R2_CI_RESOLVED)
        return r2_ci_revision_continues(input,current);
    if(current->status==R2_CI_MISSING)
        return current->known==R2_CI_REV_MISSING && current->revision>input->revision &&
            current->revision-input->revision<=current->observation-input->observation;
    return 1;
}

/* Bind exact operation identity, including method version. A digest is
 * used for change detection, never for merging different native IDs. */
static inline int r2_ci_job_bind(sqlite3_stmt *st,const R2CIRevision *r)
{
    int rc=r2_ci_bind_key(st,&r->key);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,r->revision);
    if (rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,r->digest,sizeof(r->digest),SQLITE_TRANSIENT);
    return rc;
}

/* Row validation is independent of physical application_id. Call only
 * inside a role-validated layout boundary; the public legacy wrapper
 * retains its original physical readiness check. */
static inline int r2_ci_consolidation_token_row(sqlite3 *db,R2EvidenceGeneration *out)
{
    if(!out) return -1;
    *out=(R2EvidenceGeneration){0};
    if(!db) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"SELECT token FROM main.ci_consolidation_meta WHERE id=1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    R2EvidenceGeneration g={0};
    const void *p=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==16?sqlite3_column_blob(st,0):NULL;
    if (p) memcpy(g.bytes,p,16);
    int ok=p && r2_evidence_generation_valid(&g) && sqlite3_step(st)==SQLITE_DONE;
    if (sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    *out=g;return 0;
}

static inline int r2_ci_consolidation_token(sqlite3 *db,R2EvidenceGeneration *out)
{
    if(!out) return -1;
    *out=(R2EvidenceGeneration){0};
    return r2_ci_schema_ready(db)?r2_ci_consolidation_token_row(db,out):-1;
}

static inline int r2_ci_queue_token_row(sqlite3 *db,R2EvidenceGeneration *out,R2EvidenceGeneration *target)
{
    if(!out || !target) return -1;
    *out=(R2EvidenceGeneration){0};*target=(R2EvidenceGeneration){0};
    if(!db) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"SELECT token,target FROM main.ci_queue_meta WHERE id=1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    R2EvidenceGeneration g={0};
    const void *p=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==16?sqlite3_column_blob(st,0):NULL;
    if (p) memcpy(g.bytes,p,16);
    R2EvidenceGeneration t={0};
    const void *q=rc==SQLITE_ROW && sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
    if (q) memcpy(t.bytes,q,16);
    int ok=p && q && r2_evidence_generation_valid(&g) && r2_evidence_generation_valid(&t) && sqlite3_step(st)==SQLITE_DONE;
    if (sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    *out=g;*target=t;return 0;
}

static inline int r2_ci_queue_token(sqlite3 *db,R2EvidenceGeneration *out,R2EvidenceGeneration *target)
{
    if(!out || !target) return -1;
    *out=(R2EvidenceGeneration){0};*target=(R2EvidenceGeneration){0};int64_t id=0,v=0;
    if(!db || r2_ci_scalar(db,"PRAGMA main.application_id;",&id) ||
        r2_ci_scalar(db,"PRAGMA main.user_version;",&v) || id!=R2_CI_QUEUE_APP_ID || v!=1) return -1;
    return r2_ci_queue_token_row(db,out,target);
}

static inline int r2_ci_queue_init(sqlite3 *db,sqlite3 *index)
{
    R2EvidenceGeneration expected={0};
    if (!db || !index || db==index || !sqlite3_get_autocommit(index) || r2_ci_consolidation_token(index,&expected) ||
        !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t id=0,v=0,n=0;
    int ok=!r2_ci_scalar(db,"PRAGMA main.application_id;",&id) && !r2_ci_scalar(db,"PRAGMA main.user_version;",&v);
    if (ok && !id && !v) {
        ok=!r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE name NOT GLOB 'sqlite_*';",&n) && !n;
        if (ok) ok=sqlite3_exec(db,
            "CREATE TABLE main.ci_queue_meta(id INTEGER PRIMARY KEY CHECK(id=1),token BLOB NOT NULL CHECK(typeof(token)='blob' AND length(token)=16 AND token<>zeroblob(16)),target BLOB NOT NULL CHECK(typeof(target)='blob' AND length(target)=16 AND target<>zeroblob(16)));"
            "CREATE TABLE main.ci_job(id INTEGER PRIMARY KEY AUTOINCREMENT,generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16),"
            "owner INTEGER NOT NULL CHECK(owner=2),native_id INTEGER NOT NULL CHECK(native_id>0),revision INTEGER NOT NULL CHECK(revision>0),"
            "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),observation INTEGER NOT NULL CHECK(observation>=revision),"
            "method INTEGER NOT NULL CHECK(method=1),state INTEGER NOT NULL DEFAULT 1 CHECK(state BETWEEN 1 AND 5),"
            "attempt INTEGER NOT NULL DEFAULT 0 CHECK(attempt>=0),episode INTEGER CHECK(episode>0),"
            "CHECK((state=5 AND episode IS NOT NULL) OR (state<>5 AND episode IS NULL)),UNIQUE(generation,owner,native_id,revision,digest,method));"
            "CREATE INDEX main.ci_job_ready ON ci_job(state,id);"
            "PRAGMA main.application_id=1379021656;PRAGMA main.user_version=1;",NULL,NULL,NULL)==SQLITE_OK;
        sqlite3_stmt *meta=NULL;int rc=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_queue_meta VALUES(1,randomblob(16),?1);",-1,&meta,NULL):SQLITE_ERROR;
        if (rc==SQLITE_OK) rc=sqlite3_bind_blob(meta,1,expected.bytes,16,SQLITE_TRANSIENT);
        if (rc==SQLITE_OK) rc=sqlite3_step(meta);
        ok=sqlite3_finalize(meta)==SQLITE_OK && rc==SQLITE_DONE;
    }
    R2EvidenceGeneration token={0},target={0};sqlite3_stmt *st=NULL;
    if (ok) ok=r2_ci_queue_token(db,&token,&target)==0 && !memcmp(target.bytes,expected.bytes,16) && sqlite3_prepare_v2(db,"SELECT id,generation,owner,native_id,revision,digest,observation,method,state,attempt,episode FROM main.ci_job LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if (sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    if(ok) ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_job_claim_owner("
        "job INTEGER PRIMARY KEY REFERENCES ci_job(id),"
        "attempt INTEGER NOT NULL CHECK(attempt>0),"
        "owner BLOB NOT NULL CHECK(typeof(owner)='blob' AND length(owner)=16 AND owner<>zeroblob(16)));",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}

/* The transaction owner selects the identity reader. The legacy reader
 * retains the physical queue ID check; a different layout must supply
 * its own independently validated identity contract, not a boolean bypass. */
typedef int (*R2CIQueueIdentityReader)(sqlite3 *,const void *,R2EvidenceGeneration *,R2EvidenceGeneration *);

static inline int r2_ci_queue_legacy_identity(sqlite3 *db,const void *context,
    R2EvidenceGeneration *queue,R2EvidenceGeneration *target)
{
    (void)context;
    return r2_ci_queue_token(db,queue,target);
}

static inline int r2_ci_job_read_using_tx(sqlite3 *db,int64_t id,R2CIQueueIdentityReader identity,
    const void *context,R2CIJob *out)
{
    if(!out) return -1;
    *out=(R2CIJob){0};R2CIJob j={.id=id};
    if (!db || !identity || id<=0 || identity(db,context,&j.queue,&j.target)) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"SELECT generation,owner,native_id,revision,digest,observation,method,state,attempt,episode FROM main.ci_job WHERE id=?1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if (found) {
        const void *g=sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==16?sqlite3_column_blob(st,0):NULL;
        const void *d=sqlite3_column_type(st,4)==SQLITE_BLOB && sqlite3_column_bytes(st,4)==32?sqlite3_column_blob(st,4):NULL;
        int ok=g && d;
        for (int i=1;ok && i<9;i++) if (i!=4) ok=sqlite3_column_type(st,i)==SQLITE_INTEGER;
        sqlite3_int64 owner=sqlite3_column_int64(st,1),state=sqlite3_column_int64(st,7);
        ok=ok && owner==R2_EVIDENCE_LIFE_LOG && state>=R2_CI_JOB_PENDING && state<=R2_CI_JOB_ACKED;
        if (ok) {
            memcpy(j.input.key.generation.bytes,g,16);memcpy(j.input.digest,d,32);
            j.input.key.owner=(R2EvidenceOwner)owner;j.input.key.id=sqlite3_column_int64(st,2);
            j.input.revision=sqlite3_column_int64(st,3);j.input.observation=sqlite3_column_int64(st,5);
            j.input.status=R2_CI_RESOLVED;j.input.known=R2_CI_REV_PRESENT;
            j.state=(R2CIJobState)state;j.attempt=sqlite3_column_int64(st,8);
            j.episode=sqlite3_column_int64(st,9);
            ok=r2_ci_job_input_valid(&j.input) && sqlite3_column_int64(st,6)==R2_CI_TURN_BIND_FORMAT && j.state>=1 && j.state<=5 && j.attempt>=0 &&
                (j.state==R2_CI_JOB_ACKED?(sqlite3_column_type(st,9)==SQLITE_INTEGER && j.episode>0):sqlite3_column_type(st,9)==SQLITE_NULL);
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if (sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if (found) *out=j;
    return found;
}

static inline int r2_ci_job_read_tx(sqlite3 *db,int64_t id,R2CIJob *out)
{
    return r2_ci_job_read_using_tx(db,id,r2_ci_queue_legacy_identity,NULL,out);
}

static inline int r2_ci_job_read(sqlite3 *db,int64_t id,R2CIJob *out)
{
    if (!out) return -1;
    *out=(R2CIJob){0};
    if (!db || !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIJob j={0};int rc=r2_ci_job_read_tx(db,id,&j);
    if (r2_ci_finish(db,rc>=0)) return -1;
    if (rc==1) *out=j;
    return rc;
}

/* The caller owns the queue transaction. Admission and supersession
 * use the same identity, insertion and readback checks. */
static inline int r2_ci_job_enqueue_using_tx(sqlite3 *db,R2CIQueueIdentityReader identity,const void *context,
    const R2EvidenceGeneration *expected_queue,
    const R2EvidenceGeneration *expected_target,const R2CIRevision *input,int64_t *out)
{
    if (!out) return -1;
    *out=0;R2EvidenceGeneration token={0},target={0};
    if (!db || !identity || !r2_ci_job_input_valid(input) ||
        ((expected_queue || expected_target) &&
         (!r2_evidence_generation_valid(expected_queue) || !r2_evidence_generation_valid(expected_target))) ||
        sqlite3_get_autocommit(db)) return -1;
    sqlite3_stmt *st=NULL;
    int bound=!identity(db,context,&token,&target) &&
        (!expected_queue || (!memcmp(token.bytes,expected_queue->bytes,16) &&
                             !memcmp(target.bytes,expected_target->bytes,16)));
    int rc=bound?sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_job(generation,owner,native_id,revision,digest,observation,method) SELECT ?1,?2,?3,?4,?5,?6,1 WHERE NOT EXISTS(SELECT 1 FROM main.ci_job WHERE generation=?1 AND owner=?2 AND native_id=?3 AND revision=?4 AND digest=?5 AND method=1);",-1,&st,NULL):SQLITE_ERROR;
    if (rc==SQLITE_OK) rc=r2_ci_job_bind(st,input);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,input->observation);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    int inserted=ok?sqlite3_changes(db):0;st=NULL;
    ok=ok && (inserted==0 || inserted==1);
    rc=ok?sqlite3_prepare_v2(db,"SELECT id FROM main.ci_job WHERE generation=?1 AND owner=?2 AND native_id=?3 AND revision=?4 AND digest=?5 AND method=1;",-1,&st,NULL):SQLITE_ERROR;
    if (rc==SQLITE_OK) rc=r2_ci_job_bind(st,input);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t id=0;
    if (rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {id=sqlite3_column_int64(st,0);rc=sqlite3_step(st);}else rc=SQLITE_ERROR;
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    R2CIJob j={0};if (ok) ok=r2_ci_job_read_using_tx(db,id,identity,context,&j)==1 &&
        !memcmp(j.queue.bytes,token.bytes,16) && !memcmp(j.target.bytes,target.bytes,16) &&
        r2_ci_revision_matches(input,&j.input) &&
        /* Preserve the first admitted observation. A replay may be
           equal or later, but not precede the durable job's receipt. */
        j.input.observation<=input->observation &&
        (!inserted || (j.input.observation==input->observation && j.state==R2_CI_JOB_PENDING && !j.attempt && !j.episode));
    if (!ok) return -1;
    *out=id;return 0;
}

static inline int r2_ci_job_enqueue_tx(sqlite3 *db,const R2EvidenceGeneration *expected_queue,
    const R2EvidenceGeneration *expected_target,const R2CIRevision *input,int64_t *out)
{
    return r2_ci_job_enqueue_using_tx(db,r2_ci_queue_legacy_identity,NULL,expected_queue,expected_target,input,out);
}

/* Bind an admission to the queue and destination selected before the
 * native read. NULL/NULL preserves standalone queue-only admission. */
static inline int r2_ci_job_enqueue_bound(sqlite3 *db,const R2EvidenceGeneration *expected_queue,
    const R2EvidenceGeneration *expected_target,const R2CIRevision *input,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!db || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t id=0;
    int ok=!r2_ci_job_enqueue_tx(db,expected_queue,expected_target,input,&id);
    if(r2_ci_finish(db,ok)) return -1;
    *out=id;return 0;
}
static inline int r2_ci_job_enqueue(sqlite3 *db,const R2CIRevision *input,int64_t *out)
{
    return r2_ci_job_enqueue_bound(db,NULL,NULL,input,out);
}

/* Record only the most recent managed attempt. Old workers can still
 * claim the same row. Their higher attempt will not inherit this proof. */
static inline int r2_ci_job_owner_tx(sqlite3 *db,int64_t id,int64_t attempt,
    const R2EvidenceGeneration *owner,int save)
{
    sqlite3_stmt *st=NULL;
    const char *sql=save?
        "INSERT INTO main.ci_job_claim_owner(job,attempt,owner) VALUES(?1,?2,?3) "
        "ON CONFLICT(job) DO UPDATE SET attempt=excluded.attempt,owner=excluded.owner;":
        "SELECT 1 FROM main.ci_job_claim_owner WHERE job=?1 AND attempt=?2 AND owner=?3;";
    int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,attempt);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,owner->bytes,16,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=save?rc==SQLITE_DONE && sqlite3_changes(db)==1:rc==SQLITE_ROW;
    if(!save && found) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}

/* A production claim records the already-held native core lock's
 * identity inside the claim transaction. Standalone claims stay unmarked. */
static inline int r2_ci_job_claim_checked_using_tx(sqlite3 *db,R2CIQueueIdentityReader identity,const void *context,int64_t id,
    const R2EvidenceGeneration *queue,const R2EvidenceGeneration *target,
    R2CIJobState expected,const R2EvidenceGeneration *owner,R2CIJob *out,int *selection_changed)
{
    if(selection_changed) *selection_changed=0;
    if (!out) return -1;
    *out=(R2CIJob){0};
    if (!db || !identity || id<=0 || (owner && !r2_evidence_generation_valid(owner)) ||
        ((queue || target) && (!r2_evidence_generation_valid(queue) || !r2_evidence_generation_valid(target))) ||
        sqlite3_get_autocommit(db) || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    R2CIJob old={0};
    if(r2_ci_job_read_using_tx(db,id,identity,context,&old)!=1 || old.attempt==INT64_MAX ||
        (queue && (memcmp(old.queue.bytes,queue->bytes,16) || memcmp(old.target.bytes,target->bytes,16)))) return -1;
    if(expected && old.state!=expected) {
        /* The same bound queue supplied a valid row in a different
           state. No mutation has been attempted by this owner. */
        if(selection_changed) *selection_changed=1;
        return -1;
    }
    int ok=old.state==R2_CI_JOB_PENDING || old.state==R2_CI_JOB_DEFERRED;
    sqlite3_stmt *st=NULL;int rc=ok?sqlite3_prepare_v2(db,"UPDATE main.ci_job SET state=2,attempt=attempt+1 WHERE id=?1 AND state IN(1,3);",-1,&st,NULL):SQLITE_ERROR;
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if(ok && owner) ok=r2_ci_job_owner_tx(db,id,old.attempt+1,owner,1)==1 &&
        r2_ci_job_owner_tx(db,id,old.attempt+1,owner,0)==1;
    R2CIJob j={0};
    if (ok) ok=r2_ci_job_read_using_tx(db,id,identity,context,&j)==1 && j.state==R2_CI_JOB_CLAIMED &&
        j.attempt==old.attempt+1 && !memcmp(j.queue.bytes,old.queue.bytes,16) &&
        !memcmp(j.target.bytes,old.target.bytes,16) && r2_ci_revision_matches(&j.input,&old.input) &&
        j.input.observation==old.input.observation;
    if(!ok) return -1;
    *out=j;return 0;
}
static inline int r2_ci_job_claim_using_tx(sqlite3 *db,R2CIQueueIdentityReader identity,const void *context,int64_t id,
    const R2EvidenceGeneration *queue,const R2EvidenceGeneration *target,
    R2CIJobState expected,const R2EvidenceGeneration *owner,R2CIJob *out)
{
    return r2_ci_job_claim_checked_using_tx(db,identity,context,id,queue,target,expected,owner,out,NULL);
}

static inline int r2_ci_job_claim_owned(sqlite3 *db,int64_t id,
    const R2EvidenceGeneration *queue,const R2EvidenceGeneration *target,
    R2CIJobState expected,const R2EvidenceGeneration *owner,R2CIJob *out)
{
    if(!out) return -1;
    *out=(R2CIJob){0};
    if(!db || id<=0 || (owner && !r2_evidence_generation_valid(owner)) ||
        ((queue || target) && (!r2_evidence_generation_valid(queue) || !r2_evidence_generation_valid(target))) ||
        !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIJob j={0};
    int ok=!r2_ci_job_claim_using_tx(db,r2_ci_queue_legacy_identity,NULL,id,queue,target,expected,owner,&j);
    if(r2_ci_finish(db,ok)) return -1;
    *out=j;return 0;
}

static inline int r2_ci_job_claim_bound(sqlite3 *db,int64_t id,
    const R2EvidenceGeneration *queue,const R2EvidenceGeneration *target,
    R2CIJobState expected,R2CIJob *out)
{
    return r2_ci_job_claim_owned(db,id,queue,target,expected,NULL,out);
}

static inline int r2_ci_job_claim(sqlite3 *db,int64_t id,R2CIJob *out)
{
    return r2_ci_job_claim_bound(db,id,NULL,NULL,0,out);
}

static inline int r2_ci_job_same_claim(const R2CIJob *a,const R2CIJob *b)
{
    return a && b && a->state==R2_CI_JOB_CLAIMED && b->state==R2_CI_JOB_CLAIMED && a->id==b->id && a->attempt==b->attempt && a->attempt>0 &&
        r2_evidence_generation_valid(&a->queue) && !memcmp(a->queue.bytes,b->queue.bytes,16) && r2_evidence_generation_valid(&a->target) && !memcmp(a->target.bytes,b->target.bytes,16) && r2_ci_revision_matches(&a->input,&b->input) &&
        a->input.observation==b->input.observation;
}

/* Internal transition, with a verified receipt required by the public
 * acknowledgment path below. Recovery is explicit and exclusive. */
static inline int r2_ci_job_transition_using_tx(sqlite3 *db,R2CIQueueIdentityReader identity,const void *context,
    const R2CIJob *job,R2CIJobState state,
    int64_t episode,const R2CIRevision *replacement,const R2EvidenceGeneration *owner)
{
    if (!db || !identity || !job || (state!=R2_CI_JOB_DEFERRED && state!=R2_CI_JOB_SUPERSEDED && state!=R2_CI_JOB_ACKED) ||
        (state==R2_CI_JOB_ACKED?episode<=0:episode!=0) ||
        (replacement && (state!=R2_CI_JOB_SUPERSEDED || !r2_ci_job_input_valid(replacement) ||
            !r2_ci_revision_continues(&job->input,replacement) ||
            replacement->revision<=job->input.revision)) ||
        sqlite3_get_autocommit(db) || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    R2CIJob old={0};int ok=r2_ci_job_read_using_tx(db,job->id,identity,context,&old)==1 && r2_ci_job_same_claim(job,&old);
    if(ok && owner) {
        int found=r2_ci_job_owner_tx(db,job->id,job->attempt,owner,0);
        if(!found) return 1;
        ok=found==1;
    }
    sqlite3_stmt *st=NULL;int rc=ok?sqlite3_prepare_v2(db,"UPDATE main.ci_job SET state=?1,episode=?2 WHERE id=?3 AND attempt=?4 AND state=2;",-1,&st,NULL):SQLITE_ERROR;
    if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,state);
    if (rc==SQLITE_OK) rc=episode?sqlite3_bind_int64(st,2,episode):sqlite3_bind_null(st,2);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,job->id);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,job->attempt);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if(ok && replacement) {
        int64_t successor=0;
        ok=!r2_ci_job_enqueue_using_tx(db,identity,context,&job->queue,&job->target,replacement,&successor) &&
            successor>0 && successor!=job->id;
    }
    R2CIJob j={0};if (ok) ok=r2_ci_job_read_using_tx(db,job->id,identity,context,&j)==1 && j.state==state &&
        j.episode==episode && j.attempt==job->attempt &&
        !memcmp(j.queue.bytes,job->queue.bytes,16) && !memcmp(j.target.bytes,job->target.bytes,16) &&
        r2_ci_revision_matches(&j.input,&job->input) && j.input.observation==job->input.observation;
    if(ok && owner) ok=r2_ci_job_owner_tx(db,job->id,job->attempt,owner,0)==1;
    return ok?0:-1;
}

static inline int r2_ci_job_transition_owned(sqlite3 *db,const R2CIJob *job,R2CIJobState state,
    int64_t episode,const R2CIRevision *replacement,const R2EvidenceGeneration *owner)
{
    if(!db || !job || (state!=R2_CI_JOB_DEFERRED && state!=R2_CI_JOB_SUPERSEDED && state!=R2_CI_JOB_ACKED) ||
        (state==R2_CI_JOB_ACKED?episode<=0:episode!=0) ||
        (replacement && (state!=R2_CI_JOB_SUPERSEDED || !r2_ci_job_input_valid(replacement) ||
            !r2_ci_revision_continues(&job->input,replacement) ||
            replacement->revision<=job->input.revision)) ||
        !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int rc=r2_ci_job_transition_using_tx(db,r2_ci_queue_legacy_identity,NULL,job,state,episode,replacement,owner);
    return r2_ci_finish(db,rc>=0)?-1:rc;
}

static inline int r2_ci_job_transition_revised(sqlite3 *db,const R2CIJob *job,R2CIJobState state,
    int64_t episode,const R2CIRevision *replacement)
{
    return r2_ci_job_transition_owned(db,job,state,episode,replacement,NULL);
}

static inline int r2_ci_job_transition(sqlite3 *db,const R2CIJob *job,R2CIJobState state,int64_t episode)
{
    return r2_ci_job_transition_revised(db,job,state,episode,NULL);
}

/* Caller may defer a claimed job after a transient failure or recover a
 * stopped worker only after ensuring that worker cannot still execute. */
static inline int r2_ci_job_defer(sqlite3 *db,const R2CIJob *job)
{return r2_ci_job_transition(db,job,R2_CI_JOB_DEFERRED,0);}

/* Destination receipt lives beside the actual output in the long-term DB.
 * A receipt is historical completion, not permission to expose stale text. */
static inline int r2_ci_consolidation_init(sqlite3 *db)
{
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t exists=0;
    int ok=r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_consolidation_meta' COLLATE NOCASE;",&exists)==0;
    if (ok && !exists) ok=sqlite3_exec(db,
        "CREATE TABLE main.ci_consolidation_meta(id INTEGER PRIMARY KEY CHECK(id=1),token BLOB NOT NULL CHECK(typeof(token)='blob' AND length(token)=16 AND token<>zeroblob(16)));"
        "INSERT INTO main.ci_consolidation_meta VALUES(1,randomblob(16));",NULL,NULL,NULL)==SQLITE_OK;
    R2EvidenceGeneration token={0};
    if (ok) ok=r2_ci_consolidation_token(db,&token)==0;
    if (ok) ok=sqlite3_exec(db,"CREATE TABLE IF NOT EXISTS main.ci_turn_receipt("
        "generation BLOB NOT NULL,owner INTEGER NOT NULL CHECK(owner=2),native_id INTEGER NOT NULL CHECK(native_id>0),revision INTEGER NOT NULL CHECK(revision>0),"
        "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),method INTEGER NOT NULL CHECK(method=1),episode INTEGER NOT NULL REFERENCES ci_episode(id),"
        "PRIMARY KEY(generation,owner,native_id,revision,digest,method));",NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}

static inline int r2_ci_receipt_tx(sqlite3 *db,const R2CIRevision *input,int64_t *out)
{
    *out=0;sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT q.episode,e.id,r.id,m.ref_id,r.generation,r.owner,r.native_id FROM main.ci_turn_receipt q "
        "LEFT JOIN main.ci_episode e ON e.id=q.episode AND e.kind='conversation_turn' LEFT JOIN main.ci_ref r ON r.id=e.anchor_ref "
        "LEFT JOIN main.ci_member m ON m.episode_id=e.id AND m.ref_id=e.anchor_ref AND m.role=1 "
        "WHERE q.generation=?1 AND q.owner=?2 AND q.native_id=?3 AND q.revision=?4 AND q.digest=?5 AND q.method=1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=r2_ci_job_bind(st,input);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;int64_t episode=0;
    if (found) {
        const void *g=sqlite3_column_type(st,4)==SQLITE_BLOB && sqlite3_column_bytes(st,4)==16?sqlite3_column_blob(st,4):NULL;
        int ok=g && !memcmp(g,input->key.generation.bytes,16);
        for (int i=0;ok && i<7;i++) if (i!=4) ok=sqlite3_column_type(st,i)==SQLITE_INTEGER;
        episode=sqlite3_column_int64(st,0);
        ok=ok && episode>0 && episode==sqlite3_column_int64(st,1) && sqlite3_column_int64(st,2)>0 && sqlite3_column_int64(st,2)==sqlite3_column_int64(st,3) && sqlite3_column_int64(st,5)==input->key.owner && sqlite3_column_int64(st,6)==input->key.id;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if (sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if (found) *out=episode;
    return found;
}

static inline int r2_ci_receipt_read(sqlite3 *db,const R2CIRevision *input,int64_t *out)
{
    if (!out) return -1;
    *out=0;
    if (!db || !r2_ci_job_input_valid(input) || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db)) return -1;
    return r2_ci_receipt_tx(db,input,out);
}

static inline int r2_ci_target_bound(sqlite3 *db,const void *binding)
{
    const R2EvidenceGeneration *expected=binding;
    R2EvidenceGeneration actual={0};
    return !expected || (!r2_ci_consolidation_token(db,&actual) &&
                         !memcmp(actual.bytes,expected->bytes,16));
}

/* Compose the original destination identity with any additional index
 * lineage required by its owner. No workspace or queue read may occur
 * from this callback while the index transaction is held. */
typedef struct {
    const R2EvidenceGeneration *target;
    R2CIIndexBinding additional;
    const void *expected;
} R2CIConsolidationBinding;
static inline int r2_ci_consolidation_bound(sqlite3 *db,const void *context)
{
    const R2CIConsolidationBinding *b=context;
    return b && r2_ci_target_bound(db,b->target) &&
        (!b->additional || b->additional(db,b->expected));
}

/* Alternate layouts use an explicit physical and logical identity
 * predicate inside the same snapshot. The additional predicate is
 * still independent, e.g. exact current claim ownership. */
typedef struct {
    R2CIConsolidationBinding legacy;
    R2CIIndexBinding layout;
    const void *layout_expected;
} R2CIConsolidationLayoutBinding;

static inline int r2_ci_consolidation_layout_bound(sqlite3 *db,const void *context)
{
    const R2CIConsolidationLayoutBinding *b=context;
    if(!b) return 0;
    if(!b->layout) return r2_ci_consolidation_bound(db,&b->legacy);
    R2EvidenceGeneration actual={0};
    return !sqlite3_get_autocommit(db) && b->layout(db,b->layout_expected) &&
        (!b->legacy.target || (!r2_ci_consolidation_token_row(db,&actual) &&
            !memcmp(actual.bytes,b->legacy.target->bytes,16))) &&
        (!b->legacy.additional || b->legacy.additional(db,b->legacy.expected));
}

/* Read the receipt and all required index identities in one snapshot. */
static inline int r2_ci_receipt_read_using(sqlite3 *db,const R2EvidenceGeneration *target,
    const R2CIRevision *input,R2CIIndexBinding layout,const void *layout_expected,
    R2CIIndexBinding additional,const void *expected,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!layout && !target && !additional) return r2_ci_receipt_read(db,input,out);
    if(!db || !r2_ci_job_input_valid(input) || (!layout && !r2_ci_schema_ready(db)) ||
        !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIConsolidationLayoutBinding b={{target,additional,expected},layout,layout_expected};
    int64_t episode=0;
    int found=r2_ci_consolidation_layout_bound(db,&b)?r2_ci_receipt_tx(db,input,&episode):-1;
    if(r2_ci_finish(db,found>=0 && r2_ci_consolidation_layout_bound(db,&b))) return -1;
    *out=episode;return found;
}
static inline int r2_ci_receipt_read_checked(sqlite3 *db,const R2EvidenceGeneration *target,
    const R2CIRevision *input,R2CIIndexBinding additional,const void *expected,int64_t *out)
{
    return r2_ci_receipt_read_using(db,target,input,NULL,NULL,additional,expected,out);
}
static inline int r2_ci_receipt_read_bound(sqlite3 *db,const R2EvidenceGeneration *target,
    const R2CIRevision *input,int64_t *out)
{
    return r2_ci_receipt_read_checked(db,target,input,NULL,NULL,out);
}

typedef enum {R2_CI_BIND_ERROR=-1,R2_CI_BIND_COMMITTED=0,R2_CI_BIND_DEFER,
    R2_CI_BIND_SUPERSEDED} R2CIBindResult;

/* Existing receipt can be replayed without repeating source processing.
 * For new work, refresh exact input, then verify the observed revision
 * inside the episode+receipt transaction. No queue transaction held
 * while resolving a source. This is not a globally atomic source read. */
static inline R2CIBindResult r2_ci_bind_turn_result_using(sqlite3 *db,const R2EvidenceGeneration *target,
    const R2CIRevision *input,R2CISourceReader read,void *context,int64_t *out,
    R2CIRevision *replacement,R2CIIndexBinding layout,const void *layout_expected,
    R2CIIndexBinding additional,const void *expected)
{
    if(replacement) *replacement=(R2CIRevision){0};
    if (!out) return R2_CI_BIND_ERROR;
    *out=0;int64_t episode=0;
    R2CIConsolidationLayoutBinding b={{target,additional,expected},layout,layout_expected};
    int rc=r2_ci_receipt_read_using(db,target,input,layout,layout_expected,additional,expected,&episode);
    if (rc<0 || !read) return R2_CI_BIND_ERROR;
    if (rc==1) {*out=episode;return R2_CI_BIND_COMMITTED;}
    R2CIRevision current={0};R2EvidenceScopedPage p={0};
    rc=r2_ci_revision_refresh_using(db,&input->key,read,context,layout,layout_expected,
        (layout || target || additional)?r2_ci_consolidation_layout_bound:NULL,&b,&current,&p);
    if (rc) return rc==1?R2_CI_BIND_DEFER:R2_CI_BIND_ERROR;
    /* Refuse a regressed or conflicting content history before deciding
       whether the exact queued work can be superseded. Keep the claim. */
    if (!r2_ci_job_observation_compatible(input,&current)) {
        r2_evidence_scoped_release(&p);return R2_CI_BIND_ERROR;
    }
    int resolved=current.status==R2_CI_RESOLVED && p.page.count==1;
    int complete=resolved && r2_ci_turn_valid(p.page.records);
    if (!r2_ci_revision_matches(input,&current) || !complete) {
        /* A still-present native turn can regain a complete pair after
         * archive repair. Keep a retry in the revision-following lane. */
        if(replacement && resolved && !complete && r2_ci_turn_event(p.page.records)) {
            r2_evidence_scoped_release(&p);
            return R2_CI_BIND_DEFER;
        }
        if(replacement && complete && current.revision>input->revision) *replacement=current;
        r2_evidence_scoped_release(&p);
        return current.status==R2_CI_RESOLVED || current.status==R2_CI_MISSING || current.status==R2_CI_GENERATION_CHANGED?R2_CI_BIND_SUPERSEDED:R2_CI_BIND_DEFER;
    }
    if (sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) {r2_evidence_scoped_release(&p);return R2_CI_BIND_ERROR;}
    R2CIRevision latest={0};
    int ok=r2_ci_consolidation_layout_bound(db,&b) &&
        r2_ci_revision_read_tx(db,&input->key,&latest)==1 && r2_ci_revision_matches(&current,&latest) &&
        latest.observation>=current.observation;
    rc=ok?r2_ci_receipt_tx(db,input,&episode):-1;
    ok=rc>=0;
    if (ok && rc==0) {
        ok=r2_ci_ingest_turn_using_tx(db,&p,NULL,layout,layout_expected,&episode)==0 && episode>0;
        sqlite3_stmt *st=NULL;
        rc=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_turn_receipt VALUES(?1,?2,?3,?4,?5,1,?6);",-1,&st,NULL):SQLITE_ERROR;
        if (rc==SQLITE_OK) rc=r2_ci_job_bind(st,input);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,episode);
        if (rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    }
    int64_t verified=0;
    if (ok) ok=r2_ci_receipt_tx(db,input,&verified)==1 && verified==episode &&
        r2_ci_revision_read_tx(db,&input->key,&latest)==1 && r2_ci_revision_matches(&current,&latest) &&
        latest.observation>=current.observation && r2_ci_consolidation_layout_bound(db,&b);
    r2_evidence_scoped_release(&p);
    if (r2_ci_finish(db,ok)) return R2_CI_BIND_ERROR;
    *out=episode;return R2_CI_BIND_COMMITTED;
}

static inline R2CIBindResult r2_ci_bind_turn_result_checked(sqlite3 *db,const R2EvidenceGeneration *target,
    const R2CIRevision *input,R2CISourceReader read,void *context,int64_t *out,
    R2CIRevision *replacement,R2CIIndexBinding additional,const void *expected)
{
    return r2_ci_bind_turn_result_using(db,target,input,read,context,out,replacement,NULL,NULL,additional,expected);
}

static inline R2CIBindResult r2_ci_bind_turn_result(sqlite3 *db,const R2EvidenceGeneration *target,
    const R2CIRevision *input,R2CISourceReader read,void *context,int64_t *out,
    R2CIRevision *replacement)
{
    return r2_ci_bind_turn_result_checked(db,target,input,read,context,out,replacement,NULL,NULL);
}

static inline R2CIBindResult r2_ci_bind_turn_bound(sqlite3 *db,const R2EvidenceGeneration *target,
    const R2CIRevision *input,R2CISourceReader read,void *context,int64_t *out)
{
    return r2_ci_bind_turn_result(db,target,input,read,context,out,NULL);
}
static inline R2CIBindResult r2_ci_bind_turn(sqlite3 *db,const R2CIRevision *input,
    R2CISourceReader read,void *context,int64_t *out)
{
    return r2_ci_bind_turn_bound(db,NULL,input,read,context,out);
}

/* 1 acknowledged, 0 no committed receipt, -1 read or transition failure.
 * Check the destination identity and receipt in one committed snapshot.
 * Replay never resolves native input or claims an operation. A competing
 * acknowledgement is fenced by the queue's exact claim transition. */
static inline int r2_ci_job_replay_ack_checked(sqlite3 *queue,sqlite3 *index,const R2CIJob *job,
    R2CIIndexBinding additional,const void *expected)
{
    if(!job || job->state!=R2_CI_JOB_CLAIMED) return -1;
    int64_t episode=0;
    int found=r2_ci_receipt_read_checked(index,&job->target,&job->input,additional,expected,&episode);
    if(found<=0) return found;
    return r2_ci_job_transition(queue,job,R2_CI_JOB_ACKED,episode)?-1:1;
}
static inline int r2_ci_job_replay_ack(sqlite3 *queue,sqlite3 *index,const R2CIJob *job)
{
    return r2_ci_job_replay_ack_checked(queue,index,job,NULL,NULL);
}
static inline int r2_ci_job_ack(sqlite3 *queue,sqlite3 *index,const R2CIJob *job)
{
    return r2_ci_job_replay_ack(queue,index,job)==1?0:-1;
}

/* 0 acknowledged; 1 deferred; 2 superseded; -1 failure (claim retained).
 * Caller schedules work and decides when to retry. No autonomous action. */
static inline int r2_ci_job_process_revised_checked(sqlite3 *queue,sqlite3 *index,const R2CIJob *job,
    R2CISourceReader read,void *context,int follow_revision,
    R2CIIndexBinding additional,const void *expected)
{
    R2CIJob current={0};
    if (!job || r2_ci_job_read(queue,job->id,&current)!=1 || !r2_ci_job_same_claim(job,&current)) return -1;
    int64_t episode=0;
    R2CIRevision replacement={0};
    R2CIBindResult rc=r2_ci_bind_turn_result_checked(index,&current.target,&current.input,read,context,
        &episode,follow_revision?&replacement:NULL,additional,expected);
    if (rc==R2_CI_BIND_COMMITTED)
        return r2_ci_job_replay_ack_checked(queue,index,&current,additional,expected)==1?0:-1;
    /* A failed or replaced index cannot authorize even a deferred or
       superseded transition in the original queue. */
    if(additional && rc!=R2_CI_BIND_ERROR) {
        R2CIConsolidationBinding b={&current.target,additional,expected};
        if(!r2_ci_consolidation_bound(index,&b)) return -1;
    }
    if (rc==R2_CI_BIND_DEFER) return r2_ci_job_defer(queue,&current)==0?1:-1;
    if (rc==R2_CI_BIND_SUPERSEDED)
        return r2_ci_job_transition_revised(queue,&current,R2_CI_JOB_SUPERSEDED,0,
            replacement.revision?&replacement:NULL)==0?2:-1;
    return -1;
}

static inline int r2_ci_job_process_revised(sqlite3 *queue,sqlite3 *index,const R2CIJob *job,
    R2CISourceReader read,void *context,int follow_revision)
{
    return r2_ci_job_process_revised_checked(queue,index,job,read,context,follow_revision,NULL,NULL);
}

static inline int r2_ci_job_process(sqlite3 *queue,sqlite3 *index,const R2CIJob *job,
    R2CISourceReader read,void *context)
{
    return r2_ci_job_process_revised(queue,index,job,read,context,0);
}

#endif
