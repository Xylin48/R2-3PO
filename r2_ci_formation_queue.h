#ifndef R2_CI_FORMATION_QUEUE_H
#define R2_CI_FORMATION_QUEUE_H
#include "r2_ci_consolidation.h"

/* A retrieval opportunity is not a relationship or a native experience.
 * The two IDs name actual historical conversation records in the same
 * source generation. The owner will freshly resolve them before forming
 * any concept. This additive metadata lives in the existing derived queue.
 * No text, model result or source payload is stored here. */
typedef enum {
    R2_CI_FORM_PENDING=1,R2_CI_FORM_DECIDED,R2_CI_FORM_OBSOLETE,
    R2_CI_FORM_DEFERRED
} R2CIFormationState;
typedef struct {
    R2EvidenceGeneration queue,target,generation;
    int64_t id,prior,turn,candidate;
    R2CIFormationState state;
} R2CIFormationOffer;
static inline int r2_ci_formation_offer_valid(const R2CIFormationOffer *v)
{
    return v && v->id>0 && v->prior>0 && v->turn>v->prior &&
        r2_evidence_generation_valid(&v->queue) &&
        r2_evidence_generation_valid(&v->target) &&
        r2_evidence_generation_valid(&v->generation) &&
        v->state>=R2_CI_FORM_PENDING && v->state<=R2_CI_FORM_DEFERRED &&
        v->candidate>=0 && (v->state==R2_CI_FORM_DECIDED || !v->candidate);
}
static inline int r2_ci_formation_queue_init(sqlite3 *queue)
{
    R2EvidenceGeneration q={0},t={0};
    if(!queue || !sqlite3_get_autocommit(queue) ||
        r2_ci_queue_token(queue,&q,&t) ||
        sqlite3_exec(queue,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(queue,
        "CREATE TABLE IF NOT EXISTS main.ci_formation_offer("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "prior_id INTEGER NOT NULL CHECK(prior_id>0),turn_id INTEGER NOT NULL CHECK(turn_id>prior_id),"
        "state INTEGER NOT NULL DEFAULT 1 CHECK(state BETWEEN 1 AND 4),"
        "candidate INTEGER CHECK(candidate>0),"
        "CHECK(state=2 OR candidate IS NULL),UNIQUE(generation,prior_id,turn_id));"
        "CREATE INDEX IF NOT EXISTS main.ci_formation_pending ON ci_formation_offer(state,id);",
        NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if(ok) ok=sqlite3_prepare_v2(queue,"SELECT id,generation,prior_id,turn_id,state,candidate FROM main.ci_formation_offer LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if(sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(queue,ok);
}
static inline int r2_ci_formation_offer_read_using_tx(sqlite3 *queue,int64_t id,int next,
    R2CIQueueIdentityReader identity,const void *context,R2CIFormationOffer *out)
{
    if(!out) return -1;
    *out=(R2CIFormationOffer){0};
    R2CIFormationOffer v={0};
    if(!queue || !identity || id<0 || (!next && !id) ||
        identity(queue,context,&v.queue,&v.target)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(queue,next?
        "SELECT id,generation,prior_id,turn_id,state,candidate FROM main.ci_formation_offer WHERE state=1 AND id>?1 ORDER BY id LIMIT 1;":
        "SELECT id,generation,prior_id,turn_id,state,candidate FROM main.ci_formation_offer WHERE id=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        const void *g=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
        int ok=g && sqlite3_column_type(st,0)==SQLITE_INTEGER &&
            sqlite3_column_type(st,2)==SQLITE_INTEGER && sqlite3_column_type(st,3)==SQLITE_INTEGER &&
            sqlite3_column_type(st,4)==SQLITE_INTEGER &&
            (sqlite3_column_type(st,5)==SQLITE_NULL ||
             (sqlite3_column_type(st,5)==SQLITE_INTEGER && sqlite3_column_int64(st,5)>0));
        if(ok) {
            memcpy(v.generation.bytes,g,16);
            v.id=sqlite3_column_int64(st,0);v.prior=sqlite3_column_int64(st,2);
            v.turn=sqlite3_column_int64(st,3);v.state=sqlite3_column_int(st,4);
            v.candidate=sqlite3_column_int64(st,5);
            ok=r2_ci_formation_offer_valid(&v) &&
                (next?(v.id>id && v.state==R2_CI_FORM_PENDING):v.id==id);
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=v;
    return found;
}

static inline int r2_ci_formation_offer_read_tx(sqlite3 *queue,int64_t id,int next,R2CIFormationOffer *out)
{return r2_ci_formation_offer_read_using_tx(queue,id,next,r2_ci_queue_legacy_identity,NULL,out);}
static inline int r2_ci_formation_offer_same(const R2CIFormationOffer *a,const R2CIFormationOffer *b)
{
    return r2_ci_formation_offer_valid(a) && r2_ci_formation_offer_valid(b) &&
        a->id==b->id && a->prior==b->prior && a->turn==b->turn &&
        !memcmp(a->queue.bytes,b->queue.bytes,16) && !memcmp(a->target.bytes,b->target.bytes,16) &&
        !memcmp(a->generation.bytes,b->generation.bytes,16);
}

/* Admission is a single short transaction after the original turn has
 * committed. A separately opened foreground queue connection may insert
 * this bounded metadata, but never run inference or write the index.
 * The scheduler remains the sole consumer. Repeating the offer returns
 * the same ID, including previously decided/deferred/obsolete offers.
 * No hidden retry or overwrite on lock contention. */
static inline int r2_ci_formation_offer_add_using_tx(sqlite3 *queue,R2CIQueueIdentityReader identity,const void *context,
    const R2EvidenceGeneration *expected_queue,const R2EvidenceGeneration *expected_target,
    const R2EvidenceGeneration *generation,int64_t prior,int64_t turn,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!queue || !identity || !r2_evidence_generation_valid(expected_queue) ||
        !r2_evidence_generation_valid(expected_target) || !r2_evidence_generation_valid(generation) ||
        prior<=0 || turn<=prior || sqlite3_get_autocommit(queue) ||
        sqlite3_txn_state(queue,"main")!=SQLITE_TXN_WRITE) return -1;
    R2EvidenceGeneration q={0},t={0};
    int ok=!identity(queue,context,&q,&t) &&
        !memcmp(q.bytes,expected_queue->bytes,16) && !memcmp(t.bytes,expected_target->bytes,16);
    sqlite3_stmt *st=NULL;int64_t id=0;
    for(int pass=0;ok && pass<2;pass++) {
        int rc=sqlite3_prepare_v2(queue,pass?
            "SELECT id FROM main.ci_formation_offer WHERE generation=?1 AND prior_id=?2 AND turn_id=?3;":
            "INSERT INTO main.ci_formation_offer(generation,prior_id,turn_id) VALUES(?1,?2,?3) ON CONFLICT(generation,prior_id,turn_id) DO NOTHING;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,generation->bytes,16,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,prior);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,turn);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(pass && rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {
            id=sqlite3_column_int64(st,0);rc=sqlite3_step(st);
        }
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;st=NULL;
    }
    R2CIFormationOffer v={0};
    if(ok) ok=id>0 && r2_ci_formation_offer_read_using_tx(queue,id,0,identity,context,&v)==1 &&
        v.prior==prior && v.turn==turn && !memcmp(v.generation.bytes,generation->bytes,16);
    if(!ok) return -1;
    *out=id;return 0;
}

static inline int r2_ci_formation_offer_add(sqlite3 *queue,
    const R2EvidenceGeneration *expected_queue,const R2EvidenceGeneration *expected_target,
    const R2EvidenceGeneration *generation,int64_t prior,int64_t turn,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!queue || !sqlite3_get_autocommit(queue) ||
        sqlite3_exec(queue,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t id=0;
    if(r2_ci_finish(queue,!r2_ci_formation_offer_add_using_tx(queue,r2_ci_queue_legacy_identity,NULL,
        expected_queue,expected_target,generation,prior,turn,&id))) return -1;
    *out=id;return 0;
}
/* The caller verifies an actual index receipt before DECIDED. Other
 * terminal states mean source identity disappeared or input was deferred,
 * not a model decision. A result may be acknowledged without a candidate. */
static inline int r2_ci_formation_offer_finish_using_tx(sqlite3 *queue,R2CIQueueIdentityReader identity,const void *context,const R2CIFormationOffer *expected,
    R2CIFormationState state,int64_t candidate)
{
    if(!queue || !identity || !r2_ci_formation_offer_valid(expected) || expected->state!=R2_CI_FORM_PENDING ||
        state<R2_CI_FORM_DECIDED || state>R2_CI_FORM_DEFERRED || candidate<0 ||
        (state!=R2_CI_FORM_DECIDED && candidate) || sqlite3_get_autocommit(queue) ||
        sqlite3_txn_state(queue,"main")!=SQLITE_TXN_WRITE) return -1;
    R2CIFormationOffer old={0};
    int ok=r2_ci_formation_offer_read_using_tx(queue,expected->id,0,identity,context,&old)==1 &&
        r2_ci_formation_offer_same(expected,&old);
    if(ok && old.state==state && old.candidate==candidate) return 0;
    ok=ok && old.state==R2_CI_FORM_PENDING;
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(queue,"UPDATE main.ci_formation_offer SET state=?1,candidate=?2 WHERE id=?3 AND state=1;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,state);
    if(rc==SQLITE_OK && candidate) rc=sqlite3_bind_int64(st,2,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,old.id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(queue)==1;
    R2CIFormationOffer saved={0};
    if(ok) ok=r2_ci_formation_offer_read_using_tx(queue,expected->id,0,identity,context,&saved)==1 &&
        r2_ci_formation_offer_same(expected,&saved) && saved.state==state && saved.candidate==candidate;
    return ok?0:-1;
}

static inline int r2_ci_formation_offer_finish(sqlite3 *queue,const R2CIFormationOffer *expected,
    R2CIFormationState state,int64_t candidate)
{
    if(!queue || !sqlite3_get_autocommit(queue) ||
        sqlite3_exec(queue,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    return r2_ci_finish(queue,!r2_ci_formation_offer_finish_using_tx(queue,r2_ci_queue_legacy_identity,
        NULL,expected,state,candidate));
}
#endif
