#ifndef R2_CI_FORMATION_RESULT_H
#define R2_CI_FORMATION_RESULT_H
#include "r2_ci_formation_queue.h"
#include "r2_ci_reasoning_receipt.h"
#include "r2_ci_cue_reconcile.h"
#include "r2_input.h"

#define R2_CI_FORMATION_TEXT_BYTES 1536
typedef enum {
    R2_CI_FORMATION_ERROR=-1,R2_CI_FORMATION_READY=0,
    R2_CI_FORMATION_WAIT,R2_CI_FORMATION_STALE,R2_CI_FORMATION_TOO_LARGE,
    R2_CI_FORMATION_YIELDED
} R2CIFormationPreparation;
typedef struct {
    R2CIFormationOffer offer;
    R2CIRevision receipts[2];
    size_t lengths[2];
    char user[2][R2_CI_FORMATION_TEXT_BYTES+1];
} R2CIFormationInput;
typedef struct {
    int propose;
    char predicate[257],scope[513];
    size_t offset[2],length[2];
} R2CIFormationDecision;
typedef struct {
    int64_t candidate;
    R2CIRevision receipts[2];
    size_t offset[2],length[2];
} R2CIFormationResult;

/* A durable formation result pins the ORIGINAL proposal endpoints and
 * quotes, including a deliberate no-proposal outcome. It is committed
 * in the same index transaction as the provisional candidate. No native
 * payload is duplicated, no classification or learned truth is implied.
 * The original candidate table and older caller-created candidates work
 * unchanged; absence of origin metadata does not invent a receipt. */
static inline int r2_ci_formation_index_init(sqlite3 *index)
{
    if(!r2_ci_schema_ready(index) || !sqlite3_get_autocommit(index) ||
        sqlite3_exec(index,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(index,
        "CREATE TABLE IF NOT EXISTS main.ci_formation_result("
        "queue BLOB NOT NULL CHECK(typeof(queue)='blob' AND length(queue)=16 AND queue<>zeroblob(16)),"
        "offer INTEGER NOT NULL CHECK(offer>0),"
        "generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "prior_id INTEGER NOT NULL CHECK(prior_id>0),turn_id INTEGER NOT NULL CHECK(turn_id>prior_id),"
        "prior_observation INTEGER NOT NULL,prior_revision INTEGER NOT NULL CHECK(prior_revision>0 AND prior_observation>=prior_revision),"
        "prior_digest BLOB NOT NULL CHECK(typeof(prior_digest)='blob' AND length(prior_digest)=32),"
        "turn_observation INTEGER NOT NULL,turn_revision INTEGER NOT NULL CHECK(turn_revision>0 AND turn_observation>=turn_revision),"
        "turn_digest BLOB NOT NULL CHECK(typeof(turn_digest)='blob' AND length(turn_digest)=32),"
        "candidate INTEGER REFERENCES ci_candidate(id),"
        "prior_offset INTEGER NOT NULL,prior_length INTEGER NOT NULL,turn_offset INTEGER NOT NULL,turn_length INTEGER NOT NULL,"
        "CHECK((candidate IS NULL AND prior_offset=0 AND prior_length=0 AND turn_offset=0 AND turn_length=0) OR "
        "(candidate>0 AND prior_offset>=0 AND turn_offset>=0 AND prior_length BETWEEN 1 AND 512 AND turn_length BETWEEN 1 AND 512)),"
        "PRIMARY KEY(queue,offer));"
        "CREATE INDEX IF NOT EXISTS main.ci_formation_candidate ON ci_formation_result(candidate,queue,offer);",
        NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if(ok) ok=sqlite3_prepare_v2(index,"SELECT queue,offer,generation,prior_id,turn_id,prior_observation,prior_revision,prior_digest,turn_observation,turn_revision,turn_digest,candidate,prior_offset,prior_length,turn_offset,turn_length FROM main.ci_formation_result LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if(sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    if(r2_ci_finish(index,ok)) return -1;
    if(r2_ci_candidate_cues_init(index)) return -1;
    return r2_ci_cue_reconcile_init(index);
}
static inline R2CIFormationPreparation r2_ci_formation_source_using(sqlite3 *index,
    const R2CITurnIndexBinding *binding,R2CIIndexBinding layout,const void *expected,
    const R2EvidenceKey *key,R2CISourceReader read,void *source,R2CIRevision *out,
    char text[R2_CI_FORMATION_TEXT_BYTES+1],size_t *length)
{
    *out=(R2CIRevision){0};*length=0;text[0]=0;
    R2CIRevision v={0};R2CITurnResult rc=r2_ci_turn_refresh_using(index,binding,key,read,source,layout,expected,&v);
    if(rc==R2_CI_TURN_ERROR) return R2_CI_FORMATION_ERROR;
    if(rc==R2_CI_TURN_STALE || rc==R2_CI_TURN_INCOMPLETE) return R2_CI_FORMATION_STALE;
    if(rc!=R2_CI_TURN_OK) return R2_CI_FORMATION_WAIT;
    R2EvidenceScopedPage p={0};
    R2CIResolution status=r2_ci_resolve_key(read,source,key,&p);
    if(binding && !r2_ci_turn_index_bound(index,binding)) {
        r2_evidence_scoped_release(&p);
        return R2_CI_FORMATION_ERROR;
    }
    if(layout) {
        if(!sqlite3_get_autocommit(index) || sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) {
            r2_evidence_scoped_release(&p);return R2_CI_FORMATION_ERROR;
        }
        if(r2_ci_finish(index,layout(index,expected))) {
            r2_evidence_scoped_release(&p);return R2_CI_FORMATION_ERROR;
        }
    }
    unsigned char digest[32]={0};
    int same=status==R2_CI_RESOLVED && !r2_ci_digest_record(key,p.page.records,digest) && !memcmp(v.digest,digest,32);
    const R2EvidenceField *f=same?r2_ci_reasoning_user(p.page.records):NULL;
    R2CIFormationPreparation result=R2_CI_FORMATION_WAIT;
    if(f) {
        if(f->length>R2_CI_FORMATION_TEXT_BYTES) result=R2_CI_FORMATION_TOO_LARGE;
        else {
            memcpy(text,f->bytes,f->length);text[f->length]=0;
            if(r2_input_is_utf8(text)) {*out=v;*length=f->length;result=R2_CI_FORMATION_READY;}
            else {text[0]=0;result=R2_CI_FORMATION_STALE;}
        }
    } else if(same) result=R2_CI_FORMATION_STALE;
    r2_evidence_scoped_release(&p);return result;
}

static inline R2CIFormationPreparation r2_ci_formation_source_bound(sqlite3 *index,
    const R2CITurnIndexBinding *binding,
    const R2EvidenceKey *key,R2CISourceReader read,void *source,R2CIRevision *out,
    char text[R2_CI_FORMATION_TEXT_BYTES+1],size_t *length)
{return r2_ci_formation_source_using(index,binding,NULL,NULL,key,read,source,out,text,length);}
static inline R2CIFormationPreparation r2_ci_formation_source(sqlite3 *index,
    const R2EvidenceKey *key,R2CISourceReader read,void *source,R2CIRevision *out,
    char text[R2_CI_FORMATION_TEXT_BYTES+1],size_t *length)
{
    return r2_ci_formation_source_bound(index,NULL,key,read,source,out,text,length);
}
/* Keep partially retrieved native text request-local. A foreground
 * yield between the two sources discards the incomplete input, not
 * the original offer or any already committed source observation. */
static inline R2CIFormationPreparation r2_ci_formation_prepare_using(sqlite3 *index,
    const R2CIFormationOffer *offer,const R2EvidenceGeneration *journal,
    R2CIIndexBinding layout,const void *expected,R2CISourceReader read,void *source,
    R2CIYield yield,void *yield_ctx,R2CIFormationInput *out)
{
    if(!out) return R2_CI_FORMATION_ERROR;
    *out=(R2CIFormationInput){0};
    if(!r2_ci_formation_offer_valid(offer) || offer->state!=R2_CI_FORM_PENDING || !read ||
        !index || !sqlite3_get_autocommit(index))
        return R2_CI_FORMATION_ERROR;
    R2CITurnIndexBinding binding={.target=&offer->target,.journal=journal};
    if(layout) {
        if(journal || sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_FORMATION_ERROR;
        R2EvidenceGeneration target={0};
        if(r2_ci_finish(index,layout(index,expected) && !r2_ci_consolidation_token_row(index,&target) &&
                !memcmp(target.bytes,offer->target.bytes,16))) return R2_CI_FORMATION_ERROR;
    } else if(!r2_ci_turn_index_bound(index,&binding)) return R2_CI_FORMATION_ERROR;
    R2CIFormationInput v={.offer=*offer};
    for(size_t i=0;i<2;i++) {
        if(yield && yield(yield_ctx)) return R2_CI_FORMATION_YIELDED;
        R2EvidenceKey key={offer->generation,R2_EVIDENCE_LIFE_LOG,i?offer->turn:offer->prior};
        R2CIFormationPreparation rc=r2_ci_formation_source_using(index,layout?NULL:&binding,layout,expected,
            &key,read,source,&v.receipts[i],v.user[i],&v.lengths[i]);
        if(rc!=R2_CI_FORMATION_READY) return rc;
    }
    if(yield && yield(yield_ctx)) return R2_CI_FORMATION_YIELDED;
    *out=v;return R2_CI_FORMATION_READY;
}

static inline R2CIFormationPreparation r2_ci_formation_prepare_bound(sqlite3 *index,
    const R2CIFormationOffer *offer,const R2EvidenceGeneration *journal,R2CISourceReader read,void *source,
    R2CIYield yield,void *yield_ctx,R2CIFormationInput *out)
{return r2_ci_formation_prepare_using(index,offer,journal,NULL,NULL,read,source,yield,yield_ctx,out);}
static inline R2CIFormationPreparation r2_ci_formation_prepare_mode(sqlite3 *index,
    const R2CIFormationOffer *offer,R2CISourceReader read,void *source,
    R2CIYield yield,void *yield_ctx,R2CIFormationInput *out)
{
    return r2_ci_formation_prepare_bound(index,offer,NULL,read,source,yield,yield_ctx,out);
}
static inline R2CIFormationPreparation r2_ci_formation_prepare(sqlite3 *index,
    const R2CIFormationOffer *offer,R2CISourceReader read,void *source,R2CIFormationInput *out)
{
    return r2_ci_formation_prepare_mode(index,offer,read,source,NULL,NULL,out);
}
static inline int r2_ci_formation_input_valid(const R2CIFormationInput *in)
{
    if(!in || !r2_ci_formation_offer_valid(&in->offer) || in->offer.state!=R2_CI_FORM_PENDING) return 0;
    for(size_t i=0;i<2;i++) {
        const R2CIRevision *r=&in->receipts[i];
        if(!r2_evidence_key_valid(&r->key) || r->key.owner!=R2_EVIDENCE_LIFE_LOG ||
            r->key.id!=(i?in->offer.turn:in->offer.prior) ||
            memcmp(r->key.generation.bytes,in->offer.generation.bytes,16) ||
            r->revision<=0 || r->observation<r->revision || r->status!=R2_CI_RESOLVED ||
            r->known!=R2_CI_REV_PRESENT || !in->lengths[i] || in->lengths[i]>R2_CI_FORMATION_TEXT_BYTES ||
            in->user[i][in->lengths[i]] || memchr(in->user[i],0,in->lengths[i]) ||
            !r2_input_is_utf8(in->user[i])) return 0;
    }
    return 1;
}
static inline int r2_ci_formation_decision_valid(const R2CIFormationInput *in,const R2CIFormationDecision *d)
{
    if(!r2_ci_formation_input_valid(in) || !d || (d->propose!=0 && d->propose!=1) ||
        !memchr(d->predicate,0,sizeof(d->predicate)) || !memchr(d->scope,0,sizeof(d->scope))) return 0;
    if(!d->propose) return !d->predicate[0] && !d->scope[0] &&
        !d->offset[0] && !d->offset[1] && !d->length[0] && !d->length[1];
    if(!d->predicate[0] || !d->scope[0] || !r2_input_is_utf8(d->predicate) || !r2_input_is_utf8(d->scope)) return 0;
    for(size_t i=0;i<2;i++) if(!d->length[i] || d->length[i]>512 ||
        d->offset[i]>in->lengths[i] || d->length[i]>in->lengths[i]-d->offset[i]) return 0;
    return 1;
}
/* 1 existing committed result, 0 absent, -1 invalid. Exact queue token
 * and offer identity prevent cross-store ID coincidence. A candidate
 * must still refer to the original endpoints; no replay by numeric ID
 * alone. This is historical metadata even if native content later changes. */
static inline int r2_ci_formation_result_read_owned_tx(sqlite3 *index,const R2CIFormationOffer *offer,
    R2CIIndexBinding layout,const void *expected,const R2EvidenceGeneration *projected_target,R2CIFormationResult *out)
{
    if(!out) return -1;
    *out=(R2CIFormationResult){0};
    R2EvidenceGeneration target={0};
    if(!r2_ci_formation_offer_valid(offer) ||
        (layout && (sqlite3_get_autocommit(index) || !layout(index,expected)))) return -1;
    if(projected_target) {
        if(!layout) return -1;
        target=*projected_target;
    } else if(layout?r2_ci_consolidation_token_row(index,&target):r2_ci_consolidation_token(index,&target))
        return -1;
    if(memcmp(target.bytes,offer->target.bytes,16)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,
        "SELECT r.generation,r.prior_id,r.turn_id,r.prior_observation,r.prior_revision,r.prior_digest,"
        "r.turn_observation,r.turn_revision,r.turn_digest,r.candidate,r.prior_offset,r.prior_length,r.turn_offset,r.turn_length,"
        "EXISTS(SELECT 1 FROM main.ci_candidate c JOIN main.ci_ref a ON a.id=c.subject JOIN main.ci_ref b ON b.id=c.object "
        "WHERE c.id=r.candidate AND a.owner=2 AND b.owner=2 AND a.generation=r.generation AND b.generation=r.generation "
        "AND a.native_id=r.prior_id AND b.native_id=r.turn_id) FROM main.ci_formation_result r WHERE r.queue=?1 AND r.offer=?2;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,offer->queue.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,offer->id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIFormationResult v={0};
    if(found) {
        const void *g=sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==16?sqlite3_column_blob(st,0):NULL;
        int ok=g && !memcmp(g,offer->generation.bytes,16) &&
            sqlite3_column_type(st,1)==SQLITE_INTEGER && sqlite3_column_int64(st,1)==offer->prior &&
            sqlite3_column_type(st,2)==SQLITE_INTEGER && sqlite3_column_int64(st,2)==offer->turn &&
            (sqlite3_column_type(st,9)==SQLITE_NULL ||
             (sqlite3_column_type(st,9)==SQLITE_INTEGER && sqlite3_column_int64(st,9)>0 && sqlite3_column_int(st,14)==1));
        v.candidate=sqlite3_column_int64(st,9);
        for(size_t i=0;ok && i<2;i++) {
            int start=3+(int)i*3,span=10+(int)i*2;
            R2CIRevision *r=&v.receipts[i];
            const void *p=sqlite3_column_type(st,start+2)==SQLITE_BLOB && sqlite3_column_bytes(st,start+2)==32?sqlite3_column_blob(st,start+2):NULL;
            int64_t offset=sqlite3_column_int64(st,span),length=sqlite3_column_int64(st,span+1);
            r->key=(R2EvidenceKey){offer->generation,R2_EVIDENCE_LIFE_LOG,i?offer->turn:offer->prior};
            r->observation=sqlite3_column_int64(st,start);r->revision=sqlite3_column_int64(st,start+1);
            r->status=R2_CI_RESOLVED;r->known=R2_CI_REV_PRESENT;
            ok=p && sqlite3_column_type(st,start)==SQLITE_INTEGER && sqlite3_column_type(st,start+1)==SQLITE_INTEGER &&
                r->revision>0 && r->observation>=r->revision && sqlite3_column_type(st,span)==SQLITE_INTEGER &&
                sqlite3_column_type(st,span+1)==SQLITE_INTEGER && offset>=0 && length>=0 &&
                offset<=R2_CI_FORMATION_TEXT_BYTES && length<=512 &&
                length<=R2_CI_FORMATION_TEXT_BYTES-offset && (v.candidate?length>0:(!offset && !length));
            if(ok) {memcpy(r->digest,p,32);v.offset[i]=(size_t)offset;v.length[i]=(size_t)length;}
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=v;
    return found;
}

static inline int r2_ci_formation_result_read_using_tx(sqlite3 *index,const R2CIFormationOffer *offer,
    R2CIIndexBinding layout,const void *expected,R2CIFormationResult *out)
{return r2_ci_formation_result_read_owned_tx(index,offer,layout,expected,NULL,out);}

static inline int r2_ci_formation_result_read_tx(sqlite3 *index,const R2CIFormationOffer *offer,
    R2CIFormationResult *out)
{return r2_ci_formation_result_read_using_tx(index,offer,NULL,NULL,out);}

/* Re-read both native input records after inference, then commit the
 * candidate and original endpoint receipts in one index transaction.
 * Return 0 committed/replayed, 1 reconsideration needed, -1 error.
 * The scheduler acknowledges the separate queue only after this result.
 * No classification is inserted as a side effect of candidate creation. */
/* Caller-owned publication. Both payloads were independently read
 * before entering this transaction. Preserve original inference-time
 * receipts and use refreshed revisions only as currentness evidence.
 * A split caller supplies its externally bound consolidation token;
 * the knowledge file does not own a consolidation table. Nonzero
 * results require rollback by the owner. */
static inline int r2_ci_formation_publish_owned_tx(sqlite3 *index,const R2CIFormationInput *in,
    const R2CIFormationDecision *d,const R2CIFormationInput *current,
    R2CIIndexBinding layout,const void *expected,const R2EvidenceGeneration *projected_target,R2CIFormationResult *out)
{
    if(!out) return -1;
    *out=(R2CIFormationResult){0};
    if(!index || sqlite3_get_autocommit(index) || sqlite3_txn_state(index,"main")!=SQLITE_TXN_WRITE ||
        !r2_ci_formation_decision_valid(in,d) || !r2_ci_formation_input_valid(current) ||
        !r2_ci_formation_offer_same(&in->offer,&current->offer) ||
        (layout && !layout(index,expected))) return -1;
    R2CIFormationResult result={0};
    int found=r2_ci_formation_result_read_owned_tx(index,&in->offer,layout,expected,projected_target,&result);
    if(found<0) return -1;
    if(found) {*out=result;return 0;}
    for(size_t i=0;i<2;i++) if(!r2_ci_revision_matches(&in->receipts[i],&current->receipts[i]) ||
        current->receipts[i].observation<in->receipts[i].observation ||
        in->lengths[i]!=current->lengths[i] || memcmp(in->user[i],current->user[i],in->lengths[i])) return 1;
    int ok=1;
    for(size_t i=0;ok && i<2;i++) ok=r2_ci_candidate_receipt_current_tx(index,&current->receipts[i])==1 &&
        r2_ci_registry_dependency_tx(index,&current->receipts[i])==R2_CI_RESOLVED;
    if(!ok) return 1;
    if(projected_target) {
        for(size_t i=0;i<2;i++) {
            int64_t ref=0;
            int present=r2_ci_ref_read_tx(index,&in->receipts[i].key,&ref);
            if(present!=1) return present<0?-1:1;
        }
    }
    int64_t candidate=0;
    if(d->propose) ok=!r2_ci_candidate_create_owned_tx(index,layout,expected,&in->receipts[0].key,
        &in->receipts[1].key,d->predicate,d->scope,projected_target!=NULL,&candidate);
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(index,"INSERT INTO main.ci_formation_result(queue,offer,generation,prior_id,turn_id,prior_observation,prior_revision,prior_digest,turn_observation,turn_revision,turn_digest,candidate,prior_offset,prior_length,turn_offset,turn_length) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16);",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,in->offer.queue.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,in->offer.id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,in->offer.generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,in->offer.prior);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,in->offer.turn);
    for(size_t i=0;rc==SQLITE_OK && i<2;i++) {
        const R2CIRevision *r=&in->receipts[i];int start=6+(int)i*3,span=13+(int)i*2;
        rc=sqlite3_bind_int64(st,start,r->observation);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,start+1,r->revision);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,start+2,r->digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,span,(int64_t)d->offset[i]);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,span+1,(int64_t)d->length[i]);
    }
    if(rc==SQLITE_OK && candidate) rc=sqlite3_bind_int64(st,12,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(index)==1;
    if(ok) ok=!r2_ci_candidate_cues_add_owned_tx(index,&in->offer.queue,in->offer.id,
        &in->receipts[0].key,&in->receipts[1].key,projected_target!=NULL);
    /* Keep the original inference-time observation and quote spans.
       Validate the complete receipt after all writes in this transaction. */
    if(ok) ok=r2_ci_formation_result_read_owned_tx(index,&in->offer,layout,expected,projected_target,&result)==1 && result.candidate==candidate;
    for(size_t i=0;ok && i<2;i++) {
        ok=r2_ci_revision_matches(&in->receipts[i],&result.receipts[i]) &&
            result.receipts[i].observation==in->receipts[i].observation &&
            result.offset[i]==d->offset[i] && result.length[i]==d->length[i];
    }
    if(!ok || (layout && !layout(index,expected))) return -1;
    for(size_t i=0;i<2;i++) {
        int n=r2_ci_candidate_receipt_current_tx(index,&current->receipts[i]);
        if(n!=1 || r2_ci_registry_dependency_tx(index,&current->receipts[i])!=R2_CI_RESOLVED) return -1;
    }
    *out=result;return 0;
}

static inline int r2_ci_formation_publish_using_tx(sqlite3 *index,const R2CIFormationInput *in,
    const R2CIFormationDecision *d,const R2CIFormationInput *current,
    R2CIIndexBinding layout,const void *expected,R2CIFormationResult *out)
{return r2_ci_formation_publish_owned_tx(index,in,d,current,layout,expected,NULL,out);}

/* A scheduler owns an independent queue write and keeps the knowledge
 * snapshot fenced until the queue commits. Only an exact knowledge
 * receipt can acknowledge a projected offer, including a null proposal.
 * 1 acknowledged/replayed, 0 no receipt, -1 inconsistent or failed. */
static inline int r2_ci_formation_ack_projected_tx(sqlite3 *queue,sqlite3 *knowledge,
    const R2CIFormationOffer *offer,R2CIIndexBinding placement,const void *expected,
    const R2EvidenceGeneration *target,R2CIFormationResult *out)
{
    if(!out) return -1;
    *out=(R2CIFormationResult){0};
    if(!queue || !knowledge || queue==knowledge || !placement || !target ||
        !r2_ci_formation_offer_valid(offer) || offer->state!=R2_CI_FORM_PENDING ||
        sqlite3_txn_state(queue,"main")!=SQLITE_TXN_WRITE || sqlite3_get_autocommit(knowledge)) return -1;
    R2CIFormationResult result={0};
    int found=r2_ci_formation_result_read_owned_tx(knowledge,offer,placement,expected,target,&result);
    if(found!=1) return found;
    if(r2_ci_formation_offer_finish_using_tx(queue,r2_ci_queue_legacy_identity,NULL,offer,
        R2_CI_FORM_DECIDED,result.candidate) || !placement(knowledge,expected)) return -1;
    *out=result;return 1;
}

static inline int r2_ci_formation_commit_bound(sqlite3 *index,const R2CIFormationInput *in,
    const R2CIFormationDecision *d,const R2EvidenceGeneration *journal,
    R2CISourceReader read,void *source,R2CIFormationResult *out)
{
    if(!out) return -1;
    *out=(R2CIFormationResult){0};
    if(!index || !sqlite3_get_autocommit(index) || !read || !r2_ci_formation_decision_valid(in,d)) return -1;
    R2CITurnIndexBinding binding={.target=&in->offer.target,.journal=journal};
    if(!r2_ci_turn_index_bound(index,&binding)) return -1;
    R2CIFormationResult result={0};int found=r2_ci_formation_result_read_tx(index,&in->offer,&result);
    if(found<0) return -1;
    if(found) {*out=result;return 0;}
    R2CIFormationInput current={0};
    R2CIFormationPreparation prepared=r2_ci_formation_prepare_bound(index,&in->offer,journal,
        read,source,NULL,NULL,&current);
    if(prepared!=R2_CI_FORMATION_READY) return prepared==R2_CI_FORMATION_ERROR?-1:1;
    for(size_t i=0;i<2;i++) if(!r2_ci_revision_matches(&in->receipts[i],&current.receipts[i]) ||
        current.receipts[i].observation<in->receipts[i].observation ||
        in->lengths[i]!=current.lengths[i] || memcmp(in->user[i],current.user[i],in->lengths[i])) return 1;
    if(sqlite3_exec(index,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    if(!r2_ci_turn_index_bound(index,&binding)) return r2_ci_finish(index,0);
    found=r2_ci_formation_result_read_tx(index,&in->offer,&result);
    if(found) {
        if(r2_ci_finish(index,found==1)) return -1;
        *out=result;return 0;
    }
    int n=r2_ci_formation_publish_using_tx(index,in,d,&current,NULL,NULL,&result);
    if(n) {
        if(sqlite3_exec(index,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
        return n;
    }
    if(r2_ci_finish(index,r2_ci_turn_index_bound(index,&binding))) return -1;
    *out=result;return 0;
}
static inline int r2_ci_formation_commit(sqlite3 *index,const R2CIFormationInput *in,
    const R2CIFormationDecision *d,R2CISourceReader read,void *source,R2CIFormationResult *out)
{
    return r2_ci_formation_commit_bound(index,in,d,NULL,read,source,out);
}
#endif
