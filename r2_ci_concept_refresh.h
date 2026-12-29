#ifndef R2_CI_CONCEPT_REFRESH_H
#define R2_CI_CONCEPT_REFRESH_H
#include "r2_ci_concept_sources.h"
#include "r2_ci_extended_state.h"
#include "r2_ci_consolidation.h"

/* Disposable cursor for explicit selected-concept reasoning. The existing
 * durable thread stores the last considered review, not the in-flight
 * payload. One step probes one owner and reads at most one native record.
 * Complete means every key was attempted; unavailable remains unknown.
 * No transaction is held during an owner callback. */
typedef enum {
    R2_CI_CONCEPT_REFRESH_ERROR=-1,R2_CI_CONCEPT_REFRESH_PROGRESS=0,
    R2_CI_CONCEPT_REFRESH_COMPLETE,R2_CI_CONCEPT_REFRESH_RETRY,
    R2_CI_CONCEPT_REFRESH_ABSENT,R2_CI_CONCEPT_REFRESH_UNAVAILABLE
} R2CIConceptRefreshResult;
typedef struct {
    R2CIRegistryOwner owner;
    R2CIRevision receipt;
    R2CIResolution status;
    int exact_observation;
} R2CIConceptObservation;
typedef struct {
    R2CIConceptSources sources;
    size_t next;
    R2CIInventoryState extended_catalog;
    R2CIInventoryItem extended_root;
    int64_t extended_after;
    R2CIConceptObservation observations[R2_CI_CONCEPT_SOURCE_MAX];
} R2CIConceptRefresh;

static inline R2CIConceptRefreshResult r2_ci_concept_refresh_begin_attention(sqlite3 *index,
    int64_t candidate,const int64_t *after,int64_t comparison_after,R2CIConceptRefresh *out)
{
    if(!out) return R2_CI_CONCEPT_REFRESH_ERROR;
    *out=(R2CIConceptRefresh){0};
    R2CIConceptReview v={0};R2CIConceptSources s={0};
    int rc=r2_ci_concept_sources_attention(index,candidate,after,comparison_after,&s,&v);
    if(rc<0) return R2_CI_CONCEPT_REFRESH_ERROR;
    if(!rc) return R2_CI_CONCEPT_REFRESH_ABSENT;
    out->sources=s;return R2_CI_CONCEPT_REFRESH_PROGRESS;
}
static inline R2CIConceptRefreshResult r2_ci_concept_refresh_begin_scoped(sqlite3 *index,
    int64_t candidate,const int64_t *after,R2CIConceptRefresh *out)
{
    return r2_ci_concept_refresh_begin_attention(index,candidate,after,-1,out);
}
static inline R2CIConceptRefreshResult r2_ci_concept_refresh_begin(sqlite3 *index,
    int64_t candidate,R2CIConceptRefresh *out)
{
    return r2_ci_concept_refresh_begin_scoped(index,candidate,NULL,out);
}
/* Only the selected next historical root adds a scoped dependency.
 * The canonical review and existing attention rotations stay unchanged. */
static inline int r2_ci_concept_refresh_extend(R2CIConceptRefresh *r,const R2CIInventoryState *catalog,
    int64_t after,const R2CIInventoryItem *root)
{
    if(!r || !catalog || !root || r->next || r->extended_root.ref || !catalog->complete ||
        catalog->boundary.candidate!=r->sources.candidate || after<0 || root->ref<=after ||
        root->key.owner!=R2_EVIDENCE_LIFE_LOG || !root->roles || (root->roles&~31u)) return -1;
    size_t pos=0;
    if(r2_ci_concept_source_add(&r->sources,&root->key,root->roles|R2_CI_CONCEPT_EXTENDED_ROOT,&pos)) return -1;
    r->extended_catalog=*catalog;r->extended_root=*root;r->extended_after=after;
    return 0;
}
/* Called inside the same destination transaction as the exact owner
 * or revision receipt. A replacement during the native call must fail
 * before any observation belongs to the new target or journal. */
static inline int r2_ci_concept_index_bound(sqlite3 *index,const void *binding)
{
    const R2CIConceptSources *sources=binding;
    R2EvidenceGeneration target={0},journal={0};
    return !r2_ci_consolidation_token(index,&target) && !r2_ci_delivery_token(index,&journal) &&
        !memcmp(target.bytes,sources->target.bytes,16) && !memcmp(journal.bytes,sources->journal.bytes,16);
}
static inline int r2_ci_concept_refresh_binding(sqlite3 *index,const R2CIConceptRefresh *r)
{
    return index && r && r->sources.candidate>0 && r->sources.count>0 &&
        r->sources.count<=R2_CI_CONCEPT_SOURCE_MAX && r->next<=r->sources.count &&
        sqlite3_get_autocommit(index) && r2_ci_schema_ready(index) &&
        r2_ci_concept_index_bound(index,&r->sources);
}
/* The alternate layout predicate validates the externally bound
 * logical roles. Also bind the selected concept's own target/journal
 * in the same snapshot. Neither predicate may own a transaction. */
typedef struct {
    const R2CIConceptSources *sources;
    R2CIIndexBinding layout;
    const void *expected;
} R2CIConceptRefreshBinding;

static inline int r2_ci_concept_index_bound_using(sqlite3 *index,const void *context)
{
    const R2CIConceptRefreshBinding *b=context;
    if(!b || !b->sources || !index) return 0;
    if(!b->layout) return r2_ci_concept_index_bound(index,b->sources);
    R2EvidenceGeneration target={0},journal={0};
    return !sqlite3_get_autocommit(index) && b->layout(index,b->expected) &&
        !r2_ci_consolidation_token_row(index,&target) && !r2_ci_delivery_token(index,&journal) &&
        !memcmp(target.bytes,b->sources->target.bytes,16) &&
        !memcmp(journal.bytes,b->sources->journal.bytes,16);
}

static inline int r2_ci_concept_refresh_binding_using(sqlite3 *index,const R2CIConceptRefresh *r,
    R2CIIndexBinding layout,const void *expected)
{
    if(!layout) return r2_ci_concept_refresh_binding(index,r);
    if(!index || !r || r->sources.candidate<=0 || !r->sources.count ||
        r->sources.count>R2_CI_CONCEPT_SOURCE_MAX || r->next>r->sources.count ||
        !sqlite3_get_autocommit(index) || sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return 0;
    R2CIConceptRefreshBinding b={&r->sources,layout,expected};
    return r2_ci_finish(index,r2_ci_concept_index_bound_using(index,&b))==0;
}

/* Optional scheduler feedback. A historical concept source can be a
 * corrected conversation outside both the append feed and active cache.
 * Reuse the original exact revision and existing queue operation; never
 * create a second native experience or repeat a committed episode.
 * Keep the queue binding explicit and never hold its transaction across
 * a native callback. Standalone refresh remains registry-only. */
static inline int r2_ci_concept_refresh_queue_bound(sqlite3 *queue,sqlite3 *index,
    const R2CIConceptRefresh *r,const R2EvidenceGeneration *expected_queue)
{
    R2EvidenceGeneration token={0},target={0};
    return queue && queue!=index && expected_queue && r2_evidence_generation_valid(expected_queue) &&
        sqlite3_get_autocommit(queue) && !r2_ci_queue_token(queue,&token,&target) &&
        !memcmp(token.bytes,expected_queue->bytes,16) &&
        !memcmp(target.bytes,r->sources.target.bytes,16);
}

/* A co-located layout supplies its own bound feedback transaction.
 * Called only for the exact complete native conversation already read
 * by this visit, after its registry refresh, before advancing the cursor.
 * Existing separated and registry-only callers retain their contracts. */
typedef R2CIConceptRefreshResult (*R2CIConceptFeedback)(sqlite3 *,const void *,const R2CIRevision *);
static inline R2CIConceptRefreshResult r2_ci_concept_refresh_step_feedback_layout(sqlite3 *index,
    R2CIConceptRefresh *r,sqlite3 *queue,const R2EvidenceGeneration *expected_queue,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *expected,
    R2CIConceptFeedback feedback,const void *feedback_context,int combine_binding)
{
    if((combine_binding && !layout) || !read || (layout && (queue || expected_queue)) ||
        (feedback && (!layout || queue || expected_queue)) || (!feedback && feedback_context) ||
        !r2_ci_concept_refresh_binding_using(index,r,layout,expected) ||
        ((queue || expected_queue) && !r2_ci_concept_refresh_queue_bound(queue,index,r,expected_queue)))
        return R2_CI_CONCEPT_REFRESH_ERROR;
    if(r->next==r->sources.count) return R2_CI_CONCEPT_REFRESH_COMPLETE;
    const R2EvidenceKey *key=&r->sources.sources[r->next].key;
    if(!r2_evidence_key_valid(key)) return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptObservation v={0};
    R2CIConceptRefreshBinding b={&r->sources,layout,expected};
    /* The single-file selection's combined predicate already verifies
     * the layout. Run it once at each original check, including both
     * sides of authoritative writes. The native reader remains outside
     * the transaction and carries no binding proof into a new snapshot. */
    R2CIIndexBinding observation_layout=combine_binding?r2_ci_concept_index_bound_using:layout;
    const void *observation_expected=combine_binding?&b:expected;
    R2CIIndexBinding observation_bound=combine_binding?NULL:r2_ci_concept_index_bound_using;
    int rc=r2_ci_registry_probe_using(index,key->owner,read,source,observation_layout,
        observation_expected,observation_bound,&b,&v.owner);
    int complete_turn=0;
    if(!rc) {
        if(v.owner.status!=R2_CI_RESOLVED) v.status=v.owner.status;
        else if(memcmp(v.owner.last_generation.bytes,key->generation.bytes,16)) v.status=R2_CI_GENERATION_CHANGED;
        else {
            R2EvidenceScopedPage p={0};
            rc=r2_ci_revision_refresh_using(index,key,read,source,observation_layout,
                observation_expected,observation_bound,&b,&v.receipt,&p);
            complete_turn=(queue || feedback) && !rc && key->owner==R2_EVIDENCE_LIFE_LOG &&
                v.receipt.status==R2_CI_RESOLVED && p.page.count==1 &&
                r2_ci_turn_valid(p.page.records);
            r2_evidence_scoped_release(&p);
            if(!rc) {v.exact_observation=1;v.status=v.receipt.status;}
        }
    }
    /* The visit belongs to the original concept binding even when its
       source is unavailable or not a conversation. A native observation
       may have committed, but cannot complete this selected visit after
       a derived store replacement. */
    if(!r2_ci_concept_refresh_binding_using(index,r,layout,expected) ||
        ((queue || expected_queue) && !r2_ci_concept_refresh_queue_bound(queue,index,r,expected_queue)))
        return R2_CI_CONCEPT_REFRESH_ERROR;
    if(rc) return rc==1?R2_CI_CONCEPT_REFRESH_RETRY:R2_CI_CONCEPT_REFRESH_ERROR;
    if(complete_turn && feedback) {
        R2CIConceptRefreshResult n=feedback(index,feedback_context,&v.receipt);
        if(n!=R2_CI_CONCEPT_REFRESH_PROGRESS) return n;
    } else if(complete_turn) {
        /* Do not depend on whether this particular observation
           incremented the registry revision. Admission may have
           failed after an earlier successful registry commit. */
        R2CIResolution current=R2_CI_NOT_REQUESTED;
        if(r2_ci_registry_dependencies(index,&v.receipt,1,&current))
            return R2_CI_CONCEPT_REFRESH_ERROR;
        if(current!=R2_CI_RESOLVED) return R2_CI_CONCEPT_REFRESH_RETRY;
        int64_t episode=0,job=0;
        int found=r2_ci_receipt_read_bound(index,&r->sources.target,&v.receipt,&episode);
        if(found<0 || (found==1 && episode<=0) ||
            (!found && (r2_ci_job_enqueue_bound(queue,expected_queue,&r->sources.target,&v.receipt,&job) || job<=0)))
            return R2_CI_CONCEPT_REFRESH_ERROR;
    }
    r->observations[r->next++]=v;
    return r->next==r->sources.count?R2_CI_CONCEPT_REFRESH_COMPLETE:R2_CI_CONCEPT_REFRESH_PROGRESS;
}

static inline R2CIConceptRefreshResult r2_ci_concept_refresh_step_feedback_using(sqlite3 *index,
    R2CIConceptRefresh *r,sqlite3 *queue,const R2EvidenceGeneration *expected_queue,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *expected,
    R2CIConceptFeedback feedback,const void *feedback_context)
{
    return r2_ci_concept_refresh_step_feedback_layout(index,r,queue,expected_queue,read,
        source,layout,expected,feedback,feedback_context,0);
}

static inline R2CIConceptRefreshResult r2_ci_concept_refresh_step_using(sqlite3 *index,
    R2CIConceptRefresh *r,sqlite3 *queue,const R2EvidenceGeneration *expected_queue,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *expected)
{return r2_ci_concept_refresh_step_feedback_using(index,r,queue,expected_queue,read,source,
    layout,expected,NULL,NULL);}

static inline R2CIConceptRefreshResult r2_ci_concept_refresh_step_mode(sqlite3 *index,
    R2CIConceptRefresh *r,sqlite3 *queue,const R2EvidenceGeneration *expected_queue,
    R2CISourceReader read,void *source)
{return r2_ci_concept_refresh_step_using(index,r,queue,expected_queue,read,source,NULL,NULL);}
static inline R2CIConceptRefreshResult r2_ci_concept_refresh_step(sqlite3 *index,
    R2CIConceptRefresh *r,R2CISourceReader read,void *source)
{
    return r2_ci_concept_refresh_step_mode(index,r,NULL,NULL,read,source);
}

static inline int r2_ci_concept_observation_same(const R2CIRevision *a,const R2CIRevision *b)
{
    return r2_evidence_key_equal(&a->key,&b->key) && a->observation<=b->observation &&
        a->revision==b->revision && a->status==b->status && a->known==b->known &&
        !memcmp(a->digest,b->digest,32);
}

/* Verify that the source inventory and observed revisions still correspond
 * to the completed sweep. This is one registry snapshot, not a simultaneous
 * read of all native owners. A competing classification or observed change
 * requires a new sweep, rather than silently using a mixture of reviews. */
/* The prepared knowledge projection intentionally lacks the episodic
 * token rows. Its independently bound current-cut owner supplies the
 * original target and journal tokens instead. Legacy callers retain
 * their original index binding predicate. */
static inline int r2_ci_concept_refresh_owned_bound_tx(sqlite3 *index,
    const R2CIConceptRefreshBinding *b,const R2CIIndexTokens *projected)
{
    if(!projected) return r2_ci_concept_index_bound_using(index,b);
    if(!b || !b->sources || !b->layout || !index || sqlite3_get_autocommit(index)) return 0;
    R2CIIndexTokens tokens={0};
    return !r2_ci_index_tokens_tx(index,b->layout,b->expected,projected,&tokens) &&
        !memcmp(tokens.target.bytes,b->sources->target.bytes,16) &&
        !memcmp(tokens.journal.bytes,b->sources->journal.bytes,16);
}
static inline R2CIConceptRefreshResult r2_ci_concept_refresh_finish_with_review_tx(sqlite3 *index,
    const R2CIConceptRefresh *r,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected,
    const R2CIConceptReview *authenticated,R2CIConceptReview *out)
{
    if(!out) return R2_CI_CONCEPT_REFRESH_ERROR;
    *out=(R2CIConceptReview){0};
    if(!index || !r || r->sources.candidate<=0 || !r->sources.count ||
        r->sources.count>R2_CI_CONCEPT_SOURCE_MAX || r->next!=r->sources.count ||
        sqlite3_get_autocommit(index)) return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptRefreshBinding b={&r->sources,layout,expected};
    if(!r2_ci_concept_refresh_owned_bound_tx(index,&b,projected)) return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptSources s={0};R2CIConceptReview v={0};
    const int64_t *after=r->sources.rotation_requested?r->sources.rotation_after:NULL;
    int64_t comparison_after=r->sources.comparison_requested?r->sources.comparison_after:-1;
    int found;
    if(authenticated) {
        if(!projected || sqlite3_txn_state(index,"main")!=SQLITE_TXN_READ ||
            authenticated->candidate!=r->sources.candidate ||
            memcmp(authenticated->target.bytes,projected->target.bytes,16) ||
            memcmp(authenticated->journal.bytes,projected->journal.bytes,16))
            return R2_CI_CONCEPT_REFRESH_ERROR;
        v=*authenticated;
        found=r2_ci_concept_sources_from_review_tx(index,r->sources.candidate,after,comparison_after,&v,&s);
    } else {
        found=r2_ci_concept_sources_attention_owned_tx(index,r->sources.candidate,
            after,comparison_after,&s,&v,layout,expected,projected);
    }
    R2CIConceptRefreshResult result=R2_CI_CONCEPT_REFRESH_COMPLETE;
    if(found<0) result=R2_CI_CONCEPT_REFRESH_ERROR;
    else if(!found) result=R2_CI_CONCEPT_REFRESH_ABSENT;
    else if(r->extended_root.ref) {
        R2CIInventoryItem root={0};size_t pos=0;
        int n=r2_ci_inventory_state_same(&r->extended_catalog,&v.inventory)?
            r2_ci_extended_root_next_tx(index,&v.inventory,r->extended_after,&root):0;
        if(n<0) result=R2_CI_CONCEPT_REFRESH_ERROR;
        else if(!n || root.ref!=r->extended_root.ref || root.roles!=r->extended_root.roles ||
            !r2_evidence_key_equal(&root.key,&r->extended_root.key)) result=R2_CI_CONCEPT_REFRESH_RETRY;
        else if(r2_ci_concept_source_add(&s,&root.key,root.roles|R2_CI_CONCEPT_EXTENDED_ROOT,&pos))
            result=R2_CI_CONCEPT_REFRESH_ERROR;
    }
    if(result==R2_CI_CONCEPT_REFRESH_COMPLETE && !r2_ci_concept_sources_same(&r->sources,&s))
        result=R2_CI_CONCEPT_REFRESH_RETRY;
    R2CIRegistryOwner owner={0};
    int owner_found=0;
    sqlite3_stmt *revision=NULL;
    const int read_snapshot=sqlite3_txn_state(index,"main")==SQLITE_TXN_READ;
    for(size_t i=0;result==R2_CI_CONCEPT_REFRESH_COMPLETE && i<r->next;i++) {
        const R2EvidenceKey *key=&r->sources.sources[i].key;
        const R2CIConceptObservation *old=&r->observations[i];
        /* Consecutive sources can share an owner row within a stable
         * read snapshot, independent of physical layout. Preserve the
         * existing projected path. Check each selected revision separately. */
        if((!projected && !read_snapshot) || !owner_found || owner.owner!=key->owner) {
            owner_found=r2_ci_registry_read_tx(index,key->owner,&owner);
            if(owner_found<0) {result=R2_CI_CONCEPT_REFRESH_ERROR;break;}
        }
        if(!owner_found || owner.status!=old->owner.status || owner.observation<old->owner.observation ||
            memcmp(owner.last_generation.bytes,old->owner.last_generation.bytes,16)) {
            result=R2_CI_CONCEPT_REFRESH_RETRY;break;
        }
        if(old->exact_observation) {
            if(read_snapshot && !revision && r2_ci_revision_read_prepare(index,&revision)!=SQLITE_OK) {
                result=R2_CI_CONCEPT_REFRESH_ERROR;break;
            }
            R2CIRevision now={0};
            int n=revision?r2_ci_revision_read_again(revision,key,&now):r2_ci_revision_read_tx(index,key,&now);
            if(n<0) result=R2_CI_CONCEPT_REFRESH_ERROR;
            else if(!n || !r2_ci_concept_observation_same(&old->receipt,&now)) result=R2_CI_CONCEPT_REFRESH_RETRY;
        }
    }
    if(sqlite3_finalize(revision)!=SQLITE_OK) result=R2_CI_CONCEPT_REFRESH_ERROR;
    if(result!=R2_CI_CONCEPT_REFRESH_ERROR && !r2_ci_concept_refresh_owned_bound_tx(index,&b,projected))
        return R2_CI_CONCEPT_REFRESH_ERROR;
    if(result==R2_CI_CONCEPT_REFRESH_COMPLETE) *out=v;
    return result;
}

static inline R2CIConceptRefreshResult r2_ci_concept_refresh_finish_owned_tx(sqlite3 *index,
    const R2CIConceptRefresh *r,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected,R2CIConceptReview *out)
{return r2_ci_concept_refresh_finish_with_review_tx(index,r,layout,expected,projected,NULL,out);}

static inline R2CIConceptRefreshResult r2_ci_concept_refresh_finish_using_tx(sqlite3 *index,
    const R2CIConceptRefresh *r,R2CIIndexBinding layout,const void *expected,R2CIConceptReview *out)
{
    return r2_ci_concept_refresh_finish_owned_tx(index,r,layout,expected,NULL,out);
}

static inline R2CIConceptRefreshResult r2_ci_concept_refresh_finish_using(sqlite3 *index,
    const R2CIConceptRefresh *r,R2CIIndexBinding layout,const void *expected,R2CIConceptReview *out)
{
    if(!out) return R2_CI_CONCEPT_REFRESH_ERROR;
    *out=(R2CIConceptReview){0};
    if(!r2_ci_concept_refresh_binding_using(index,r,layout,expected) || r->next!=r->sources.count ||
        sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptReview current={0};
    R2CIConceptRefreshResult result=r2_ci_concept_refresh_finish_using_tx(index,r,layout,expected,&current);
    if(r2_ci_finish(index,result!=R2_CI_CONCEPT_REFRESH_ERROR)) return R2_CI_CONCEPT_REFRESH_ERROR;
    if(result==R2_CI_CONCEPT_REFRESH_COMPLETE) *out=current;
    return result;
}
static inline R2CIConceptRefreshResult r2_ci_concept_refresh_finish(sqlite3 *index,
    const R2CIConceptRefresh *r,R2CIConceptReview *out)
{return r2_ci_concept_refresh_finish_using(index,r,NULL,NULL,out);}

/* Explicitly resolve one source for a selected reasoning operation. Reuse
 * the real owner reader and revision registry. No old content is returned
 * when a revision changed or the owner is unavailable. The caller owns the
 * returned page and must release it. Fetching evidence is not a new
 * independent experience, and does not update its classification. */
/* The finish owner is called outside any transaction, on both sides of
 * the unchanged native revision refresh. The default retains the original
 * generic snapshot path. A placement-specific owner may consolidate
 * redundant checks inside its own freshly authenticated read snapshot. */
typedef R2CIConceptRefreshResult (*R2CIConceptFinishReader)(sqlite3 *,const R2CIConceptRefresh *,
    R2CIIndexBinding,const void *,R2CIConceptReview *);
static inline R2CIConceptRefreshResult r2_ci_concept_refresh_payload_using_finish(sqlite3 *index,
    const R2CIConceptRefresh *r,const R2CIConceptReview *review,size_t position,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *expected,
    R2CIConceptFinishReader finish,int combine_binding,R2EvidenceScopedPage *out)
{
    if(!out) return R2_CI_CONCEPT_REFRESH_ERROR;
    *out=(R2EvidenceScopedPage){0};
    if(!r || !review || !read || !finish || (combine_binding && !layout) ||
        position>=r->sources.count || position>=R2_CI_CONCEPT_SOURCE_MAX)
        return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptReview current={0};
    R2CIConceptRefreshResult rc=finish(index,r,layout,expected,&current);
    if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE) return rc;
    if(!r2_ci_concept_same(review,&current)) return R2_CI_CONCEPT_REFRESH_RETRY;
    const R2CIConceptObservation *old=&r->observations[position];
    if(!old->exact_observation || old->status!=R2_CI_RESOLVED) return R2_CI_CONCEPT_REFRESH_UNAVAILABLE;
    const R2EvidenceKey *key=&r->sources.sources[position].key;
    R2CIRevision now={0};
    R2CIConceptRefreshBinding b={&r->sources,layout,expected};
    R2CIIndexBinding observation_layout=combine_binding?r2_ci_concept_index_bound_using:layout;
    const void *observation_expected=combine_binding?&b:expected;
    R2CIIndexBinding observation_bound=combine_binding?NULL:r2_ci_concept_index_bound_using;
    int n=r2_ci_revision_refresh_using(index,key,read,source,observation_layout,
        observation_expected,observation_bound,&b,&now,out);
    if(n || !r2_ci_revision_matches(&old->receipt,&now)) {
        r2_evidence_scoped_release(out);
        return n<0?R2_CI_CONCEPT_REFRESH_ERROR:
            !n && now.status!=R2_CI_RESOLVED?R2_CI_CONCEPT_REFRESH_UNAVAILABLE:R2_CI_CONCEPT_REFRESH_RETRY;
    }
    rc=finish(index,r,layout,expected,&current);
    if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE || !r2_ci_concept_same(review,&current)) {
        r2_evidence_scoped_release(out);
        return rc==R2_CI_CONCEPT_REFRESH_COMPLETE?R2_CI_CONCEPT_REFRESH_RETRY:rc;
    }
    return R2_CI_CONCEPT_REFRESH_COMPLETE;
}

static inline R2CIConceptRefreshResult r2_ci_concept_refresh_payload_using(sqlite3 *index,
    const R2CIConceptRefresh *r,const R2CIConceptReview *review,size_t position,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *expected,R2EvidenceScopedPage *out)
{
    return r2_ci_concept_refresh_payload_using_finish(index,r,review,position,read,source,
        layout,expected,r2_ci_concept_refresh_finish_using,0,out);
}

static inline R2CIConceptRefreshResult r2_ci_concept_refresh_payload(sqlite3 *index,
    const R2CIConceptRefresh *r,const R2CIConceptReview *review,size_t position,
    R2CISourceReader read,void *source,R2EvidenceScopedPage *out)
{return r2_ci_concept_refresh_payload_using(index,r,review,position,read,source,NULL,NULL,out);}
#endif
