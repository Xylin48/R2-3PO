#define _GNU_SOURCE
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_reasoning_save.h"
#include <stdlib.h>

/* Original initial 53-root saved concept. No pre-seeded assessment,
 * synthesis, audit, stage, or decision. Fixture chooses explicit
 * responses; actual prepared input/JSON/parser and original append
 * own every semantic transition. This is not a model-quality test. */
typedef struct {
    R2CIPreparedConnections *p;
    sqlite3 *native;
    int reads,invalid;
} Fixture;
static sqlite3 *counted_index;
static unsigned *counted_prepares;
static int revision_query(const char *sql)
{
    return sql && strstr(sql,"SELECT observation,revision,status,known,format,digest FROM main.ci_source_revision WHERE");
}
int __real_sqlite3_prepare_v2(sqlite3 *,const char *,int,sqlite3_stmt **,const char **);
int __wrap_sqlite3_prepare_v2(sqlite3 *db,const char *sql,int bytes,sqlite3_stmt **stmt,const char **tail)
{
    if(counted_prepares && db==counted_index && revision_query(sql)) (*counted_prepares)++;
    return __real_sqlite3_prepare_v2(db,sql,bytes,stmt,tail);
}
static int count_owner_reads(unsigned event,void *context,void *statement,void *detail)
{
    (void)event;(void)detail;
    const char *sql=sqlite3_sql(statement);
    if(revision_query(sql))
        (*(unsigned *)context)++;
    return 0;
}
static inline int reference_candidate_review_tx(sqlite3 *db,int64_t candidate,int registry,R2CICandidateReview *out)
{
    if (!out) return -1;
    *out=(R2CICandidateReview){0};
    if (!db || candidate<=0 || sqlite3_get_autocommit(db)) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"SELECT subject,object FROM main.ci_candidate WHERE id=?1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;int64_t subject=0,object=0;
    if(found) {
        subject=sqlite3_column_int64(st,0);object=sqlite3_column_int64(st,1);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER &&
            subject>0 && object>0?sqlite3_step(st):SQLITE_ERROR;
    }
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if (!ok || !found) return ok?0:-1;
    R2CICandidateReview v={0};
    if(r2_ci_candidate_window_tx(db,candidate,&v.history_before,&v.history_through)) return -1;
    st=NULL;rc=sqlite3_prepare_v2(db,"SELECT e.root,e.polarity,e.basis,e.ev_rev,e.root_rev,e.ev_digest,e.root_digest,"
        "a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id "
        "FROM main.ci_candidate_evidence e LEFT JOIN main.ci_ref a ON a.id=e.evidence LEFT JOIN main.ci_ref b ON b.id=e.root "
        "WHERE e.candidate=?1 AND e.id>?2 AND e.id<=?3 ORDER BY e.id LIMIT 33;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,v.history_before);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,v.history_through);
   int64_t roots[R2_CI_CANDIDATE_LIMIT]={0};unsigned masks[R2_CI_CANDIDATE_LIMIT]={0};size_t n=0;
    R2CICandidateReviewedRow rows[R2_CI_CANDIDATE_LIMIT]={0};
    sqlite3_stmt *revision=NULL;
    const int read_snapshot=sqlite3_txn_state(db,"main")==SQLITE_TXN_READ;
    if (rc==SQLITE_OK) while ((rc=sqlite3_step(st))==SQLITE_ROW) {
        if (v.records>=R2_CI_CANDIDATE_LIMIT) {rc=SQLITE_ERROR;break;}
        R2CIRevision a={.status=R2_CI_RESOLVED,.known=R2_CI_REV_PRESENT},b=a;
        a.revision=sqlite3_column_int64(st,3);b.revision=sqlite3_column_int64(st,4);
        sqlite3_int64 polarity=sqlite3_column_int64(st,1),basis=sqlite3_column_int64(st,2);
        int64_t rootid=sqlite3_column_int64(st,0);
        const void *ad=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==32?sqlite3_column_blob(st,5):NULL;
        const void *bd=sqlite3_column_type(st,6)==SQLITE_BLOB && sqlite3_column_bytes(st,6)==32?sqlite3_column_blob(st,6):NULL;
        if (!ad || !bd || sqlite3_column_type(st,0)!=SQLITE_INTEGER ||
            sqlite3_column_type(st,1)!=SQLITE_INTEGER || sqlite3_column_type(st,2)!=SQLITE_INTEGER ||
            sqlite3_column_type(st,3)!=SQLITE_INTEGER || sqlite3_column_type(st,4)!=SQLITE_INTEGER ||
            a.revision<=0 || b.revision<=0 || rootid<=0 || (polarity!=1 && polarity!=-1) ||
            r2_ci_relation_key(st,7,&a.key) || r2_ci_relation_key(st,10,&b.key) || b.key.owner!=R2_EVIDENCE_LIFE_LOG ||
            a.key.id!=b.key.id || memcmp(a.key.generation.bytes,b.key.generation.bytes,16) ||
            !((basis==R2_CI_LINEAGE_DIRECT && a.key.owner==R2_EVIDENCE_LIFE_LOG) || (basis==R2_CI_LINEAGE_JOURNAL && a.key.owner==R2_EVIDENCE_SENSORY_INDEX))) {rc=SQLITE_ERROR;break;}
        memcpy(a.digest,ad,32);memcpy(b.digest,bd,32);
        R2CICandidateReviewedRow *row=&rows[v.records++];
        *row=(R2CICandidateReviewedRow){.evidence=a.key,.root=rootid,.ev_revision=a.revision,.root_revision=b.revision};
        if(read_snapshot && !revision && r2_ci_revision_read_prepare(db,&revision)!=SQLITE_OK) {
            rc=SQLITE_ERROR;break;
        }
        R2CIRevision nowa={0},nowb={0};
        const int x=revision?r2_ci_revision_read_again(revision,&a.key,&nowa):r2_ci_revision_read_tx(db,&a.key,&nowa);
        const int y=revision?r2_ci_revision_read_again(revision,&b.key,&nowb):r2_ci_revision_read_tx(db,&b.key,&nowb);
        if (x<0 || y<0) {rc=SQLITE_ERROR;break;}
        if (!x || !y || nowa.status!=R2_CI_RESOLVED || nowb.status!=R2_CI_RESOLVED) {row->status=3;continue;}
        if (!r2_ci_revision_matches(&a,&nowa) || !r2_ci_revision_matches(&b,&nowb)) {row->status=2;continue;}
        if (registry && (r2_ci_registry_dependency_tx(db,&nowa)!=R2_CI_RESOLVED || r2_ci_registry_dependency_tx(db,&nowb)!=R2_CI_RESOLVED)) {row->status=3;continue;}
        row->status=1;
        size_t i=0;while(i<n && roots[i]!=rootid)i++;
        if(i==n) roots[n++]=rootid;
        masks[i]|=polarity==1?1u:2u;
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(sqlite3_finalize(revision)!=SQLITE_OK || !ok) return -1;
    for(size_t i=0;i<v.records;i++) {
        /* Keep the legacy observed-only API's original stale counts. */
        if(registry && r2_ci_candidate_historical(&rows[i],rows,v.records)) v.historical++;
        else if(rows[i].status==2) v.stale++;
        else if(rows[i].status==3) v.unavailable++;
    }
    for(size_t i=0;i<n;i++) {
        if(masks[i]==1) {
            v.supporting++;
            if(roots[i]!=subject && roots[i]!=object) v.later_supporting++;
        } else if(masks[i]==2) v.contradicting++;
        else v.mixed++;
    }
    *out=v;return 1;
}

static inline int reference_meta_review_using_tx(sqlite3 *db,int64_t candidate,R2CIMetaReview *out,
    R2CIIndexBinding layout,const void *expected)
{
    if(!out) return -1;
    *out=(R2CIMetaReview){0};
    if(!db || candidate<=0 || sqlite3_get_autocommit(db) ||
        (layout?!layout(db,expected):!r2_ci_schema_ready(db))) return -1;
    R2CIMetaReview v={0};int found=reference_candidate_review_tx(db,candidate,1,&v.evidence);
    if(found<=0) return found;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"SELECT a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id FROM main.ci_candidate c LEFT JOIN main.ci_ref a ON a.id=c.subject LEFT JOIN main.ci_ref b ON b.id=c.object WHERE c.id=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    R2EvidenceKey a={0},b={0};
    if(rc==SQLITE_ROW && !r2_ci_relation_key(st,0,&a) && !r2_ci_relation_key(st,3,&b) && a.owner==R2_EVIDENCE_LIFE_LOG && b.owner==R2_EVIDENCE_LIFE_LOG) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(ok) {v.subject=r2_ci_meta_endpoint_tx(db,&a);v.object=r2_ci_meta_endpoint_tx(db,&b);}
    if(!ok || r2_ci_candidate_origin_tx(db,candidate,&a,&b,&v.origin) ||
        r2_ci_basis_read_tx(db,candidate,&a,&b,&v.basis)<0) return -1;
    R2CIOriginState effective=r2_ci_meta_basis_state(&v);
    v.incomplete=v.subject!=R2_CI_RESOLVED || v.object!=R2_CI_RESOLVED || v.evidence.stale || v.evidence.unavailable || v.evidence.history_before ||
        effective==R2_CI_ORIGIN_CHANGED || effective==R2_CI_ORIGIN_UNAVAILABLE;
    /* Never replace the active window's coverage with an observed
       reduction or treat the latter as freshly resolved source text.
       A whole-history observed dispute may nevertheless be visible
       even when its contradicting root is outside the active window. */
    if(v.evidence.history_before) {
        int n=r2_ci_history_reduce_observed_tx(db,candidate,&v.whole_history);
        if(n<0 || (n==1 && v.whole_history.through!=v.evidence.history_through)) return -1;
    }
    if(v.evidence.mixed || (v.evidence.supporting && v.evidence.contradicting) ||
        (v.whole_history.complete && (v.whole_history.mixed ||
         (v.whole_history.supporting && v.whole_history.contradicting)))) v.state=R2_CI_META_DISPUTED;
    else if(!v.incomplete && v.evidence.supporting) v.state=R2_CI_META_SUPPORT_ONLY;
    else if(!v.incomplete && v.evidence.contradicting) v.state=R2_CI_META_CONTRADICTION_ONLY;
    *out=v;return 1;
}
typedef struct {
    R2EvidenceOwner owner;
    R2CIRegistryOwner value;
    int result;
    sqlite3_stmt *revision_read;
} R2CIReferenceReviewOwner;

static inline int reference_hash_source_from_snapshot(sqlite3 *db,EVP_MD_CTX *ctx,
    const R2EvidenceKey *key,R2CIReferenceReviewOwner *previous)
{
    R2CIRevision r={0};R2CIRegistryOwner owner={0};
    int found,o;
    found=previous?r2_ci_revision_read_again(previous->revision_read,key,&r):
        r2_ci_revision_read_tx(db,key,&r);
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

static inline int reference_hash_source(sqlite3 *db,EVP_MD_CTX *ctx,const R2EvidenceKey *key)
{return reference_hash_source_from_snapshot(db,ctx,key,NULL);}

/* 1 found, 0 absent, -1 invalid. The bounded active classification
 * window participates, including stale and contradictory rows. Its latest
 * observed source and canonical root revisions are part of the receipt.
 * This does not assert that the original endpoints were pinned when the
 * candidate was first created. It pins the particular review being saved. */
static inline int reference_review(sqlite3 *db,int64_t candidate,R2CIConceptReview *out,
    R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{
    if(!out) return -1;
    *out=(R2CIConceptReview){0};
    if(!db || candidate<=0 || sqlite3_get_autocommit(db)) return -1;
    R2CIConceptReview v={.candidate=candidate};
    int found=reference_meta_review_using_tx(db,candidate,&v.review,layout,expected);
    if(found!=1) return found;
    R2CIIndexTokens tokens={0};
    if(r2_ci_index_tokens_tx(db,layout,expected,projected,&tokens)) return -1;
    v.target=tokens.target;v.journal=tokens.journal;
    /* Registry rows belong to this read snapshot. Revision rows and
     * the canonical digest input sequence are checked per source. */
    R2CIReferenceReviewOwner owner={.result=-1};
    R2CIReferenceReviewOwner *observed=projected && sqlite3_txn_state(db,"main")==SQLITE_TXN_READ?&owner:NULL;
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
        reference_hash_source_from_snapshot(db,ctx,&a,observed) && reference_hash_source_from_snapshot(db,ctx,&b,observed))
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
            !reference_hash_source_from_snapshot(db,ctx,&a,observed) || !reference_hash_source_from_snapshot(db,ctx,&b,observed)) {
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
            ok=r2_ci_digest_u64(ctx,(uint64_t)cues[i].id) && reference_hash_source_from_snapshot(db,ctx,&cues[i].key,observed);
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
                        reference_hash_source_from_snapshot(db,ctx,&a->key,observed) &&
                        reference_hash_source_from_snapshot(db,ctx,&b->key,observed);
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
typedef struct {
    R2CIPreparedConnections *p;
    int64_t candidate,version;
    unsigned reads[2],prepares[2];
} ReviewProbe;

static int match_review(sqlite3 *index,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    ReviewProbe *probe=context;
    R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(&probe->p->manifest);
    R2CIConceptReview a={0},b={0};
    int result[2]={0};
    counted_index=index;
    for(int offset=0;offset<2;offset++) {
        /* Reopen tests alternate by candidate thread version. The
         * snapshot stays open throughout both executions. */
        const int arm=offset^(int)(probe->version&1);
        counted_prepares=&probe->prepares[arm];
        if(sqlite3_trace_v2(index,SQLITE_TRACE_STMT,count_owner_reads,&probe->reads[arm])!=SQLITE_OK)
            return -1;
        result[arm]=arm==0?reference_review(index,probe->candidate,&a,r2_ci_prepared_knowledge_read_bound,cut,&tokens):
            r2_ci_concept_review_owned_tx(index,probe->candidate,&b,r2_ci_prepared_knowledge_read_bound,cut,&tokens);
    }
    counted_prepares=NULL;
    counted_index=NULL;
    if(sqlite3_trace_v2(index,0,NULL,NULL)!=SQLITE_OK) return -1;
    if(result[0]!=1 || result[1]!=1 || !r2_ci_concept_same(&a,&b) ||
        memcmp(a.digest,b.digest,sizeof(a.digest)) || probe->reads[0]<=probe->reads[1] ||
        probe->prepares[1]>=probe->prepares[0]) return -1;
    return 0;
}
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) ||
        sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
typedef struct {
    R2CIPreparedConnections *p;
    R2CIPreparedKnowledgeReadCut observed;
    unsigned calls;
} ReadCutTest;
static int exercise_read_cut(sqlite3 *index,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    ReadCutTest *test=context;
    if(index!=test->p->knowledge || cut->manifest!=&test->p->manifest ||
        !r2_ci_prepared_knowledge_read_bound(index,cut) ||
        r2_ci_prepared_knowledge_read_bound(test->p->episodic,cut) ||
        r2_ci_prepared_knowledge_read_bound(test->p->work,cut)) return -1;
    R2CIPreparedKnowledgeReadCut wrong=*cut;wrong.knowledge_changes++;
    if(r2_ci_prepared_knowledge_read_bound(index,&wrong)) return -1;
    test->observed=*cut;test->calls++;
    return 0;
}
static int deny(void *context) {(void)context;return 1;}
static int edit_native(sqlite3 *db,int64_t id)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"UPDATE r2_log_pending_conversations SET user_text='corrected fixture report' WHERE event_id=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1?0:-1;
}
int main(int argc,char **argv)
{
    if(argc!=15) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    const char *mode=argv[8];int64_t id=strtoll(argv[9],NULL,10);
    size_t quota[5]={0};
    for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[10+i],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding)) return 2;
    sqlite3 *native=NULL;
    if(sqlite3_open_v2(argv[7],&native,!strcmp(mode,"stale")?SQLITE_OPEN_READWRITE:SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    Fixture f={.p=&p,.native=native};
    ReadCutTest check={.p=&p};
    if(r2_ci_prepared_read_current_scoped(p.episodic,p.knowledge,&p.manifest,&p.cut_proof,
            exercise_read_cut,&check) || check.calls!=1 ||
        r2_ci_prepared_knowledge_read_bound(p.knowledge,&check.observed) ||
        !r2_ci_prepared_aux_connections(&p)) return 2;
    R2CIPreparedManifest wrong=p.manifest;wrong.catalog[R2_CI_PREPARED_KNOWLEDGE][0]^=1;
    if(r2_ci_prepared_read_current_scoped(p.episodic,p.knowledge,&wrong,NULL,
            exercise_read_cut,&check)!=-1 || check.calls!=1 ||
        !r2_ci_prepared_aux_connections(&p)) return 2;
    R2CIThread before={0},saved={0},after={0};
    if(r2_ci_thread_load(p.work,id,&before)!=1) return 2;
    R2CIConceptSelection sel={0};
    R2CIReasoningInput input={0};
    int status=0,phase=0,units=0;
    int64_t root=0;
    R2CIExtendedOffer offer={0};
    if(!strcmp(mode,"build")) {
        R2CIPreparedExtendedBuildStatus b=R2_CI_PREPARED_EXT_BUILD_ERROR;
        do {
            b=r2_ci_prepared_extended_build_step(&p,quota,id,before.version,NULL,NULL,&offer);
            if(++units>250) return 2;
        } while(b==R2_CI_PREPARED_EXT_BUILD_AUDIT || b==R2_CI_PREPARED_EXT_BUILD_STAGE);
        if(b!=R2_CI_PREPARED_EXT_BUILD_OFFER || f.reads) return 2;
        status=b;phase=4;
        goto done;
    }
    if(strcmp(mode,"normal") && strcmp(mode,"preview") && strcmp(mode,"deny") &&
        strcmp(mode,"yield") && strcmp(mode,"stale") && strcmp(mode,"bad-quote")) return 2;
    R2CIPreparedConceptStatus select=R2_CI_PREPARED_CONCEPT_ERROR;
    do {
        select=r2_ci_prepared_selection_begin(&p,quota,id,before.version,
            !strcmp(mode,"yield")?deny:NULL,NULL,&sel);
        if(++units>100 || f.reads) return 2;
    } while(select==R2_CI_PREPARED_CONCEPT_RETRY);
    if(!strcmp(mode,"yield")) {
        if(select!=R2_CI_PREPARED_CONCEPT_YIELDED) return 2;
        status=R2_CI_PREPARED_REASON_SAVE_YIELDED;goto done;
    }
    if(select!=R2_CI_PREPARED_CONCEPT_PROGRESS) return 2;
    sel.base.thread_digest[0]^=1;
    if(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)!=R2_CI_PREPARED_CONCEPT_RETRY || f.reads)
        return 2;
    sel.base.thread_digest[0]^=1;
    sel.base.checkpoint.digest[0]^=1;
    if(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)!=R2_CI_PREPARED_CONCEPT_RETRY || f.reads)
        return 2;
    sel.base.checkpoint.digest[0]^=1;
    do {
        int prior=f.reads;
        select=r2_ci_prepared_selection_step(&p,quota,&sel,reader,&f,0,NULL,NULL);
        if(f.reads-prior>2 || ++units>R2_CI_CONCEPT_SOURCE_MAX+100) return 2;
    } while(select==R2_CI_PREPARED_CONCEPT_PROGRESS);
    if(select!=R2_CI_PREPARED_CONCEPT_COMPLETE || sel.result!=R2_CI_CONCEPT_REFRESH_COMPLETE) return 2;
    ReviewProbe probe={.p=&p,.candidate=sel.refresh.sources.candidate,.version=before.version};
    if(r2_ci_prepared_read_current_scoped(p.episodic,p.knowledge,&p.manifest,&p.cut_proof,match_review,&probe)) return 2;
    FILE *review_trace=fopen(getenv("R2_REVIEW_PROBE_TRACE"),"a");
    if(!review_trace) return 2;
    int compared=fprintf(review_trace,"%u %u %u %u\n",probe.reads[0],probe.reads[1],
        probe.prepares[0],probe.prepares[1]);
    if(fclose(review_trace) || compared<0) return 2;
    unsigned owner_reads=0;
    if(sqlite3_trace_v2(p.knowledge,SQLITE_TRACE_STMT,count_owner_reads,&owner_reads)!=SQLITE_OK) return 2;
    int ready=r2_ci_prepared_reasoning_input(&p,quota,&sel,reader,&f,NULL,NULL,&input);
    if(sqlite3_trace_v2(p.knowledge,0,NULL,NULL)!=SQLITE_OK || ready!=R2_CI_PREPARED_REASON_INPUT_READY ||
        !input.count || !input.json || input.thread!=id || input.version!=before.version) return 2;
    const char *trace_path=getenv("R2_REFRESH_OWNER_TRACE");
    if(!trace_path) return 2;
    FILE *trace=fopen(trace_path,"a");
    if(!trace) return 2;
    int logged=fprintf(trace,"%lld %zu %u\n",(long long)before.version,input.count,owner_reads);
    if(fclose(trace) || logged<0) return 2;
    char response[512];
    if(input.extended_slot) {
        if(input.extended_slot!=1 || input.extended.next.ref<=0 ||
            !r2_evidence_key_equal(&input.extended.next.key,&input.items[0].receipt.key)) return 2;
        root=input.extended.next.key.id;phase=1;
        if(snprintf(response,sizeof(response),
            "{\"wait\":false,\"note\":\"Read this root.\",\"classification\":null,\"extended_review\":"
            "{\"slot\":1,\"kind\":\"support\",\"note\":\"The original reported preference supports this scope.\"}}")<=0) return 2;
    } else if(input.extended_synthesis_available) {
        if(!input.extended_synthesis.count || input.extended.next.ref) return 2;
        phase=2;
        if(snprintf(response,sizeof(response),
            "{\"wait\":false,\"note\":\"Integrate this page.\",\"classification\":null,\"extended_synthesis\":"
            "{\"note\":\"A revisable scoped pattern across the supplied preferences.\"}}")<=0) return 2;
    } else if(input.extended_adopt_allowed) {
        if(input.extended_synthesis.last.through!=53 || input.extended_synthesis.count) return 2;
        offer=input.extended_offer;phase=3;
        char seal[65];r2_ci_extended_seal_text(offer.seal,seal);
        if(!strstr(input.json,seal) || snprintf(response,sizeof(response),
            "{\"wait\":true,\"note\":\"Accept the scoped pattern as revisable.\",\"classification\":null,"
            "\"knowledge\":{\"kind\":\"adopt_extended\",\"seal\":\"%s\"}}",seal)<=0) return 2;
    } else return 2;
    if(!strcmp(mode,"preview")) {
        status=0;goto done;
    }
    if(!strcmp(mode,"bad-quote"))
        strcpy(response,"{\"wait\":false,\"note\":\"Wrong quote.\",\"classification\":{\"slot\":1,\"polarity\":1,\"quote\":\"absent fixture wording\"}}");
    if(!strcmp(mode,"stale") && edit_native(native,input.items[0].receipt.key.id)) return 2;
    if(!strcmp(mode,"deny")) sqlite3_commit_hook(p.work,deny,NULL);
    struct json_object *obj=json_tokener_parse(response);
    if(!obj) return 2;
    int prior_reads=f.reads;
    input.base.thread_digest[0]^=1;
    if(r2_ci_prepared_reasoning_accept(&p,quota,&sel,&input,obj,reader,&f,NULL,NULL,&saved)!=
        R2_CI_PREPARED_REASON_SAVE_RETRY || saved.id || f.reads!=prior_reads) return 2;
    input.base.thread_digest[0]^=1;
    status=r2_ci_prepared_reasoning_accept(&p,quota,&sel,&input,obj,reader,&f,NULL,NULL,&saved);
    json_object_put(obj);sqlite3_commit_hook(p.work,NULL,NULL);
    if(!strcmp(mode,"normal") && (status!=R2_CI_PREPARED_REASON_SAVE_COMMITTED || saved.version!=before.version+1))
        return 2;
    if((!strcmp(mode,"deny") || !strcmp(mode,"bad-quote")) &&
        (status!=R2_CI_PREPARED_REASON_SAVE_ERROR || saved.id)) return 2;
    if(!strcmp(mode,"stale") && (status!=R2_CI_PREPARED_REASON_SAVE_RETRY || saved.id)) return 2;
done:
    if(r2_ci_thread_load(p.work,id,&after)!=1 || f.invalid || !r2_ci_prepared_aux_connections(&p) ||
        !sqlite3_get_autocommit(native) || sqlite3_next_stmt(native,NULL)) return 2;
    if(!strcmp(mode,"normal")) {
        if(!r2_ci_thread_equal(&saved,&after)) return 2;
    } else if(!r2_ci_thread_equal(&before,&after)) return 2;
    char manifest[65],seal[65];
    r2_ci_extended_seal_text(offer.manifest,manifest);r2_ci_extended_seal_text(offer.seal,seal);
    printf("%d:%d:%" PRId64 ":%" PRId64 ":%d:%s:%s\n",status,phase,after.version,root,f.reads,manifest,seal);
    r2_ci_reasoning_input_release(&input);
    if(sqlite3_close(native)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
