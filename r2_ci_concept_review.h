#ifndef R2_CI_CONCEPT_REVIEW_H
#define R2_CI_CONCEPT_REVIEW_H
#include "r2_ci_metacognition.h"
#include "r2_ci_cue_reconcile.h"
#include "r2_ci_delivery.h"
#include "r2_ci_inventory_native_state.h"

/* A snapshot receipt for ongoing concept work, not a learned assertion.
 * Includes proposal identity, classification history, original endpoint
 * identities and the latest OBSERVED native revisions/owner availability.
 * Identical rereads do not change this digest merely by increasing an
 * observation counter. A new classification or revision does. No source
 * read, raw payload copy, promotion, or independent belief ledger. */
typedef struct {
    R2EvidenceGeneration target,journal;
    int64_t candidate;
    unsigned char digest[R2_CI_DIGEST_BYTES];
    R2CIMetaReview review;
    size_t comparisons;
    int comparison_pending,comparison_older;
    R2CIHistoryRow history_focus[R2_CI_HISTORY_FOCUS_MAX];
    R2CIInventoryState inventory; /* optional complete observed dependency catalog */
    R2CIInventoryNativeState native_inventory; /* optional sequential native coverage */
} R2CIConceptReview;

static inline int r2_ci_concept_hash_bytes(EVP_MD_CTX *ctx,const void *p,size_t n)
{
    return r2_ci_digest_u64(ctx,n) && (!n || (p && EVP_DigestUpdate(ctx,p,n)==1));
}

/* Hash explicitly typed SQL values in the selected canonical column order.
 * Only integer/text/blob/null are allowed; no native struct representation. */
static inline int r2_ci_concept_hash_columns(EVP_MD_CTX *ctx,sqlite3_stmt *st,int first,int count)
{
    for(int i=first;i<first+count;i++) {
        int type=sqlite3_column_type(st,i);
        if(!r2_ci_digest_u64(ctx,(uint64_t)type)) return 0;
        if(type==SQLITE_INTEGER) {
            if(!r2_ci_digest_u64(ctx,(uint64_t)sqlite3_column_int64(st,i))) return 0;
        } else if(type==SQLITE_TEXT || type==SQLITE_BLOB) {
            const void *p=type==SQLITE_TEXT?(const void *)sqlite3_column_text(st,i):sqlite3_column_blob(st,i);
            int n=sqlite3_column_bytes(st,i);
            if(n<0 || !r2_ci_concept_hash_bytes(ctx,p,(size_t)n)) return 0;
        } else if(type!=SQLITE_NULL) return 0;
    }
    return 1;
}
typedef struct {
    R2EvidenceOwner owner;
    R2CIRegistryOwner value;
    int result;
    sqlite3_stmt *revision_read;
    R2CICandidateRevisionRead *classification;
    R2EvidenceKey last_key;
    R2CIRevision last_revision;
    int last_found,has_last;
} R2CIConceptReviewOwner;

static inline int r2_ci_concept_hash_source_from_snapshot(sqlite3 *db,EVP_MD_CTX *ctx,
    const R2EvidenceKey *key,R2CIConceptReviewOwner *previous)
{
    R2CIRevision r={0};R2CIRegistryOwner owner={0};
    int found,o;
    /* Direct lineage can hash the same canonical source more than once.
     * Hash every occurrence in its original order, but borrow the exact
     * observed row only inside this function's pinned read transaction. */
    if(previous && previous->has_last && r2_evidence_key_equal(&previous->last_key,key)) {
        r=previous->last_revision;found=previous->last_found;
    } else {
        found=previous?r2_ci_candidate_revision_read_tx(db,previous->revision_read,previous->classification,key,&r):
            r2_ci_revision_read_tx(db,key,&r);
        if(previous && found>=0) {
            previous->last_key=*key;previous->last_revision=r;
            previous->last_found=found;previous->has_last=1;
        }
    }
    if(previous && previous->result>=0 && previous->owner==key->owner) {
        owner=previous->value;
        o=previous->result;
    } else {
        o=r2_ci_registry_read_tx(db,key->owner,&owner);
        if(previous && o>=0) {
            previous->owner=key->owner;previous->value=owner;previous->result=o;
        }
    }
    if(found<0 || o<0) return 0;
    return r2_ci_concept_hash_bytes(ctx,key->generation.bytes,16) &&
        r2_ci_digest_u64(ctx,key->owner) && r2_ci_digest_u64(ctx,(uint64_t)key->id) &&
        r2_ci_digest_u64(ctx,(uint64_t)o) && r2_ci_digest_u64(ctx,owner.status) &&
        r2_ci_concept_hash_bytes(ctx,owner.last_generation.bytes,16) &&
        r2_ci_digest_u64(ctx,(uint64_t)found) && r2_ci_digest_u64(ctx,r.status) &&
        r2_ci_digest_u64(ctx,r.known) && r2_ci_digest_u64(ctx,(uint64_t)r.revision) &&
        r2_ci_concept_hash_bytes(ctx,r.digest,sizeof(r.digest));
}

static inline int r2_ci_concept_hash_source(sqlite3 *db,EVP_MD_CTX *ctx,const R2EvidenceKey *key)
{return r2_ci_concept_hash_source_from_snapshot(db,ctx,key,NULL);}

/* 1 found, 0 absent, -1 invalid. The bounded active classification
 * window participates, including stale and contradictory rows. Its latest
 * observed source and canonical root revisions are part of the receipt.
 * This does not assert that the original endpoints were pinned when the
 * candidate was first created. It pins the particular review being saved. */
static inline int r2_ci_concept_review_owned_mode_tx(sqlite3 *db,int64_t candidate,R2CIConceptReview *out,
    R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected,
    R2CICandidateRevisionRead *revisions)
{
    if(!out) return -1;
    *out=(R2CIConceptReview){0};
    if(!db || candidate<=0 || sqlite3_get_autocommit(db)) return -1;
    R2CIConceptReview v={.candidate=candidate};
    R2CIIndexTokens tokens={0};
    R2CICandidateRevisionRead *borrowed=revisions && sqlite3_txn_state(db,"main")==SQLITE_TXN_READ?revisions:NULL;
    /* The caller's read-only guard forbids releasing or replacing this
     * snapshot. Check its binding and tokens before collecting rows, so
     * no caller callback runs between collecting and borrowing them. */
    if(borrowed && r2_ci_index_tokens_tx(db,layout,expected,projected,&tokens)) return -1;
    int found=r2_ci_meta_review_observed_tx(db,candidate,&v.review,layout,expected,borrowed);
    if(found!=1) return found;
    if(!borrowed && r2_ci_index_tokens_tx(db,layout,expected,projected,&tokens)) return -1;
    v.target=tokens.target;v.journal=tokens.journal;
    /* Both projected and co-located/legacy readers can borrow rows
     * from their own stable main read snapshot. Role/token authentication
     * above is unchanged; write transactions keep fresh per-use reads. */
    R2CIConceptReviewOwner owner={.result=-1,.classification=borrowed};
    R2CIConceptReviewOwner *observed=sqlite3_txn_state(db,"main")==SQLITE_TXN_READ?&owner:NULL;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    const char domain[]="R2-CI-concept-review-v1";
    int ok=(!observed || r2_ci_revision_read_prepare(db,&owner.revision_read)==SQLITE_OK) &&
        EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,domain,sizeof(domain)-1) &&
        r2_ci_concept_hash_bytes(ctx,v.target.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,v.journal.bytes,16) &&
        r2_ci_digest_u64(ctx,(uint64_t)candidate);
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,"SELECT c.predicate,c.scope,a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id "
        "FROM main.ci_candidate c JOIN main.ci_ref a ON a.id=c.subject JOIN main.ci_ref b ON b.id=c.object WHERE c.id=?1;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    R2EvidenceKey a={0},b={0};
    if(rc==SQLITE_ROW && !r2_ci_relation_key(st,2,&a) && !r2_ci_relation_key(st,5,&b) &&
        sqlite3_column_type(st,0)==SQLITE_TEXT && sqlite3_column_type(st,1)==SQLITE_TEXT &&
        sqlite3_column_bytes(st,0)>0 && sqlite3_column_bytes(st,0)<=1024 &&
        sqlite3_column_bytes(st,1)>0 && sqlite3_column_bytes(st,1)<=2048 &&
        r2_ci_concept_hash_columns(ctx,st,0,2) &&
        r2_ci_concept_hash_source_from_snapshot(db,ctx,&a,observed) && r2_ci_concept_hash_source_from_snapshot(db,ctx,&b,observed))
        rc=sqlite3_step(st);
    else rc=SQLITE_ERROR;
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;st=NULL;
    rc=ok?sqlite3_prepare_v2(db,"SELECT e.id,e.polarity,e.basis,e.ev_rev,e.root_rev,e.ev_digest,e.root_digest,"
        "a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id "
        "FROM main.ci_candidate_evidence e JOIN main.ci_ref a ON a.id=e.evidence JOIN main.ci_ref b ON b.id=e.root "
        "WHERE e.candidate=?1 AND e.id>?2 AND e.id<=?3 ORDER BY e.id LIMIT 33;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,v.review.evidence.history_before);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,v.review.evidence.history_through);
    size_t n=0;int64_t prev=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t id=sqlite3_column_int64(st,0);
        if(++n>R2_CI_CANDIDATE_LIMIT || sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=prev ||
            r2_ci_relation_key(st,7,&a) || r2_ci_relation_key(st,10,&b) ||
            !r2_ci_concept_hash_columns(ctx,st,0,7) ||
            !r2_ci_concept_hash_source_from_snapshot(db,ctx,&a,observed) || !r2_ci_concept_hash_source_from_snapshot(db,ctx,&b,observed)) {
            rc=SQLITE_ERROR;break;
        }
        prev=id;
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && n==v.review.evidence.records;
    /* Preserve exact legacy review fingerprints when no formation origin
       exists. A recorded origin adds an explicitly tagged suffix. */
    if(ok) ok=r2_ci_digest_u64(ctx,n);
    if(ok && v.review.origin.state!=R2_CI_ORIGIN_NONE) {
        const R2CIOriginReview *o=&v.review.origin;
        const char tag[]="formation-origin-v1";
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
            r2_ci_concept_hash_bytes(ctx,o->queue.bytes,16) &&
            r2_ci_digest_u64(ctx,(uint64_t)o->offer) && r2_ci_digest_u64(ctx,o->state);
        for(size_t i=0;ok && i<2;i++) ok=r2_ci_digest_u64(ctx,(uint64_t)o->endpoints[i].revision) &&
            r2_ci_concept_hash_bytes(ctx,o->endpoints[i].digest,32) &&
            r2_ci_digest_u64(ctx,o->offset[i]) && r2_ci_digest_u64(ctx,o->length[i]);
    }
    /* The original formation stays in the fingerprint even after an
       explicit reaffirmation. The newest basis has a separate identity. */
    if(ok && v.review.basis.id) {
        const R2CIBasisReview *b=&v.review.basis;
        const char tag[]="proposal-basis-reaffirmation-v1";
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
            r2_ci_digest_u64(ctx,(uint64_t)b->id) &&
            r2_ci_concept_hash_bytes(ctx,b->workspace.bytes,16) &&
            r2_ci_digest_u64(ctx,(uint64_t)b->thread) &&
            r2_ci_digest_u64(ctx,(uint64_t)b->version) &&
            r2_ci_concept_hash_bytes(ctx,b->reviewed,32) &&
            r2_ci_digest_u64(ctx,b->state);
        for(size_t i=0;ok && i<2;i++) ok=r2_ci_digest_u64(ctx,(uint64_t)b->endpoints[i].revision) &&
            r2_ci_concept_hash_bytes(ctx,b->endpoints[i].digest,32) &&
            r2_ci_digest_u64(ctx,b->offset[i]) && r2_ci_digest_u64(ctx,b->length[i]);
    }
    R2CIComparisonCue cues[R2_CI_CUE_WINDOW]={0};
    if(ok) ok=!r2_ci_candidate_cues_tx(db,candidate,cues,&v.comparisons) &&
        !r2_ci_cue_coverage_tx(db,candidate,&v.comparison_pending,&v.comparison_older);
    if(ok && v.comparisons) {
        const char tag[]="comparison-window-v1";
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) && r2_ci_digest_u64(ctx,v.comparisons);
        for(size_t i=0;ok && i<v.comparisons;i++)
            ok=r2_ci_digest_u64(ctx,(uint64_t)cues[i].id) && r2_ci_concept_hash_source_from_snapshot(db,ctx,&cues[i].key,observed);
    }
    /* Coverage changes may wake a waiting thought even if the latest
       eight cue identities did not change. No suffix for the complete
       small inventory preserves its original digest encoding. */
    if(ok && (v.comparison_pending || v.comparison_older)) {
        const char tag[]="comparison-coverage-v1";
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
            r2_ci_digest_u64(ctx,(uint64_t)v.comparison_pending) &&
            r2_ci_digest_u64(ctx,(uint64_t)v.comparison_older);
    }
    if(ok && v.review.evidence.historical) {
        const char tag[]="classification-history-v1";
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
            r2_ci_digest_u64(ctx,v.review.evidence.historical);
    }
    if(ok && v.review.evidence.history_before) {
        const char tag[]="bounded-history-window-v1";
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
            r2_ci_digest_u64(ctx,(uint64_t)v.review.evidence.history_before) &&
            r2_ci_digest_u64(ctx,(uint64_t)v.review.evidence.history_through);
    }
    if(ok && v.review.whole_history.complete) {
        const R2CIHistoryReduction *w=&v.review.whole_history;
        const char tag[]="whole-observed-history-v1";
        const int64_t fields[]={w->epoch,w->through,w->visited,w->current,w->stale,w->unavailable,
            w->historical,w->supporting,w->contradicting,w->mixed,w->later_supporting};
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1);
        for(size_t i=0;ok && i<sizeof(fields)/sizeof(fields[0]);i++)
            ok=r2_ci_digest_u64(ctx,(uint64_t)fields[i]);
        R2CIHistoryFocus focus={0};
        if(ok) ok=r2_ci_history_focus_read_tx(db,candidate,&focus)==1 &&
            focus.epoch==w->epoch && focus.through==w->through;
        /* No suffix for an empty selection. Old small-history receipts
           and unaffected whole-history receipts retain their encoding. */
        int any=0;
        for(size_t i=0;ok && i<R2_CI_HISTORY_FOCUS_MAX;i++) {
            int n=r2_ci_history_focus_row_tx(db,&focus,i,v.review.evidence.history_before,&v.history_focus[i]);
            ok=n>=0;any|=n==1;
        }
        if(ok && any) {
            const char focus_tag[]="older-classification-focus-v1";
            ok=r2_ci_concept_hash_bytes(ctx,focus_tag,sizeof(focus_tag)-1);
            for(size_t i=0;ok && i<R2_CI_HISTORY_FOCUS_MAX;i++) {
                const R2CIHistoryRow *row=&v.history_focus[i];
                ok=r2_ci_digest_u64(ctx,(uint64_t)row->id);
                if(ok && row->id) {
                    const R2CIRevision *a=&row->lineage.evidence,*b=&row->lineage.root;
                    ok=r2_ci_digest_u64(ctx,(uint64_t)(row->polarity+1)) &&
                        r2_ci_digest_u64(ctx,(uint64_t)row->lineage.basis) &&
                        r2_ci_digest_u64(ctx,(uint64_t)a->revision) &&
                        r2_ci_concept_hash_bytes(ctx,a->digest,32) &&
                        r2_ci_digest_u64(ctx,(uint64_t)b->revision) &&
                        r2_ci_concept_hash_bytes(ctx,b->digest,32) &&
                        r2_ci_concept_hash_source_from_snapshot(db,ctx,&a->key,observed) &&
                        r2_ci_concept_hash_source_from_snapshot(db,ctx,&b->key,observed);
                }
            }
        }
    }
    /* This tagged suffix appears only for completed extended inventories.
       Old indexes and small review fingerprints remain unchanged.
       Invalidated passes vanish from the receipt; a new completed epoch
       cannot be mistaken for the old full dependency set. */
    if(ok && (v.review.evidence.history_before || v.comparison_older)) {
        int n=r2_ci_inventory_observed_tx(db,candidate,&v.inventory);
        ok=n>=0;
        if(ok && n==1) {
            int native=r2_ci_inventory_native_observed_owned_tx(db,&v.inventory,&v.native_inventory,layout,expected,projected);
            ok=native>=0;
            const char tag[]="full-observed-inventory-v1";
            const R2CIInventoryState *i=&v.inventory;
            ok=ok && r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->boundary.epoch) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->boundary.classification_through) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->boundary.cue_through) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->classified) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->cues) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->sources) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->roots) &&
                r2_ci_concept_hash_bytes(ctx,i->digest,32);
        }
    }
    unsigned int bytes=0;
    if(ok) ok=EVP_DigestFinal_ex(ctx,v.digest,&bytes)==1 && bytes==R2_CI_DIGEST_BYTES;
    EVP_MD_CTX_free(ctx);
    if(sqlite3_finalize(owner.revision_read)!=SQLITE_OK || !ok) return -1;
    *out=v;return 1;
}
static inline int r2_ci_concept_review_owned_tx(sqlite3 *db,int64_t candidate,R2CIConceptReview *out,
    R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{return r2_ci_concept_review_owned_mode_tx(db,candidate,out,layout,expected,projected,NULL);}

static inline int r2_ci_concept_review_using_tx(sqlite3 *db,int64_t candidate,R2CIConceptReview *out,
    R2CIIndexBinding layout,const void *expected)
{return r2_ci_concept_review_owned_tx(db,candidate,out,layout,expected,NULL);}

static inline int r2_ci_concept_review_tx(sqlite3 *db,int64_t candidate,R2CIConceptReview *out)
{return r2_ci_concept_review_using_tx(db,candidate,out,NULL,NULL);}

static inline int r2_ci_concept_review(sqlite3 *db,int64_t candidate,R2CIConceptReview *out)
{
    if(!out) return -1;
    *out=(R2CIConceptReview){0};
    if(!db || candidate<=0 || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIConceptReview v={0};int rc=r2_ci_concept_review_tx(db,candidate,&v);
    if(r2_ci_finish(db,rc>=0)) return -1;
    if(rc==1) *out=v;
    return rc;
}
static inline int r2_ci_concept_same(const R2CIConceptReview *a,const R2CIConceptReview *b)
{
    return a && b && a->candidate>0 && a->candidate==b->candidate &&
        !memcmp(a->target.bytes,b->target.bytes,16) && !memcmp(a->journal.bytes,b->journal.bytes,16) &&
        !memcmp(a->digest,b->digest,R2_CI_DIGEST_BYTES);
}
#endif
