#ifndef R2_CI_SINGLE_FILE_SELECTION_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_SELECTION_EXPERIMENT_H
#include "r2_ci_single_file_operations_experiment.h"
#include "r2_ci_concept_selection.h"

/* Explicit selection, not automatic thread resumption. The fixture owns
 * the connection and the external layout expectation. Discard selection
 * state before closing/reopening the connection. No reasoning write or
 * authorization to run inference is implicit in a completed refresh. */
typedef struct {
    sqlite3 *db;
    R2CISingleFileExpected expected;
    R2CIConceptSelection selection;
    R2CIConceptCheckpoint checkpoint;
    int64_t workspace_epoch;
} R2CISingleSelection;

static inline int r2_ci_single_file_checkpoint_same(const R2CIConceptCheckpoint *a,
    const R2CIConceptCheckpoint *b)
{
    return a->thread==b->thread && a->version==b->version && a->candidate==b->candidate &&
        !memcmp(a->target.bytes,b->target.bytes,16) && !memcmp(a->journal.bytes,b->journal.bytes,16) &&
        !memcmp(a->digest,b->digest,R2_CI_DIGEST_BYTES);
}

/* The whole initial plan belongs to one physical write snapshot. Cache
 * rebuilding and membership pages may commit partial verified prefixes
 * on RETRY, but an incomplete plan is never exposed. */
static inline R2CIConceptRefreshResult r2_ci_single_file_selection_begin(sqlite3 *db,
    const R2CISingleFileExpected *expected,int64_t thread,int64_t version,R2CISingleSelection *out)
{
    if(!out) return R2_CI_CONCEPT_REFRESH_ERROR;
    *out=(R2CISingleSelection){0};
    R2CISingleOwnedPrefix prefix={0};
    if(!expected || thread<=0 || version<=0 || r2_ci_single_file_begin_prefix(db,expected,&prefix))
        return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CISingleSelection v={.db=db,.expected=*expected};
    R2CIConceptSelection *s=&v.selection;
    R2CIConceptContinuation continuation={0};
    R2CIConceptRefreshResult result=R2_CI_CONCEPT_REFRESH_ERROR;
    int n=r2_ci_concept_continuation_work_tx(&expected->lineage,db,thread,&continuation);
    if(n<0) goto finish;
    if(!n) {result=R2_CI_CONCEPT_REFRESH_ABSENT;goto finish;}
    if(continuation.thread.version!=version || continuation.thread.state>=R2_CI_THREAD_COMPLETED) {
        result=R2_CI_CONCEPT_REFRESH_RETRY;goto finish;
    }
    v.checkpoint=continuation.saved;
    s->base=r2_ci_concept_selection_base(&continuation.thread,&continuation.saved);
    int64_t after[R2_CI_HISTORY_FOCUS_MAX]={0},comparison=0;
    if(r2_ci_concept_rotation_traversal_read_tx(db,thread,version,after) ||
        r2_ci_concept_comparison_cursor_read_tx(db,thread,version,v.checkpoint.candidate,0,&comparison) ||
        r2_ci_audit_epoch_named(db,R2_CI_STAGE_NAMES_WORKSPACE,thread,&v.workspace_epoch)) goto finish;
    n=r2_ci_concept_sources_attention_using_tx(db,v.checkpoint.candidate,after,comparison,
        &s->refresh.sources,&continuation.current,r2_ci_single_file_owned_prefix_layout,&prefix);
    if(n<0) goto finish;
    if(!n) {result=R2_CI_CONCEPT_REFRESH_ABSENT;goto finish;}
    n=r2_ci_extended_attention_shared_tx(db,thread,version,&continuation.current,1,
        r2_ci_single_file_owned_prefix_layout,&prefix,&s->extended);
    if(n<0) goto finish;
    if(n==R2_CI_EXT_PROGRESS_PENDING) {result=R2_CI_CONCEPT_REFRESH_RETRY;goto finish;}
    if(n==1) {
        const R2CIInventoryState *catalog=&continuation.current.inventory;
        const R2CIExtendedProgress *p=&s->extended.progress;
        int checked=r2_ci_extended_gap_verify_shared_tx(db,p,catalog,&s->gap_cursor);
        if(checked<0) goto finish;
        if(!checked) {result=R2_CI_CONCEPT_REFRESH_RETRY;goto finish;}
        for(int lane=R2_CI_ROOT_DEFERRED;lane<=R2_CI_ROOT_ASSESSED;lane++) {
            checked=r2_ci_extended_root_verify_shared_tx(db,p,catalog,lane,&s->root_cursor[lane-1]);
            if(checked<0) goto finish;
            if(!checked) {result=R2_CI_CONCEPT_REFRESH_RETRY;goto finish;}
        }
        checked=r2_ci_extended_rank_verify_shared_tx(db,p,catalog);
        if(checked<0) goto finish;
        if(!checked) {result=R2_CI_CONCEPT_REFRESH_RETRY;goto finish;}
        if(s->extended.next.ref && r2_ci_concept_refresh_extend(&s->refresh,catalog,
                p->traversed_after,&s->extended.next)) goto finish;
    } else if(n!=0) goto finish;
    s->workspace=continuation.thread.store;s->thread=thread;s->version=version;
    result=R2_CI_CONCEPT_REFRESH_PROGRESS;
finish:
    /* Even a partial proof must belong to the original checkpoint.
       The early stale-version branch did not acquire a plan. */
    if(result!=R2_CI_CONCEPT_REFRESH_ERROR && v.checkpoint.version) {
        R2CIConceptContinuation pinned={0};int64_t epoch=0;
        n=r2_ci_concept_continuation_work_tx(&expected->lineage,db,thread,&pinned);
        if(n!=1 || pinned.thread.version!=version || pinned.thread.state>=R2_CI_THREAD_COMPLETED ||
            !r2_ci_concept_selection_base_same(&s->base,&pinned.thread,&pinned.saved) ||
            !r2_ci_single_file_checkpoint_same(&v.checkpoint,&pinned.saved) ||
            r2_ci_audit_epoch_named(db,R2_CI_STAGE_NAMES_WORKSPACE,thread,&epoch) ||
            epoch!=v.workspace_epoch) result=R2_CI_CONCEPT_REFRESH_ERROR;
    }
    if(r2_ci_single_file_finish_write(db,expected,result!=R2_CI_CONCEPT_REFRESH_ERROR))
        return R2_CI_CONCEPT_REFRESH_ERROR;
    if(result==R2_CI_CONCEPT_REFRESH_PROGRESS) {s->result=result;*out=v;}
    return result;
}

/* All checkpoint, scope, rotation, and gap predicates below still run.
 * A scoped binding may only be supplied by an owner of an authenticated
 * snapshot, never by a native callback or a caller across transactions. */
static inline R2CIConceptRefreshResult r2_ci_single_file_selection_current_using_tx(sqlite3 *db,
    const R2CISingleSelection *v,R2CIIndexBinding layout,const void *context)
{
    if(!v || !db || v->db!=db || sqlite3_get_autocommit(db) || !layout ||
        !layout(db,context)) return R2_CI_CONCEPT_REFRESH_ERROR;
    const R2CIConceptSelection *s=&v->selection;
    const R2CICoordinator *binding=&v->expected.lineage;
    if(s->thread<=0 || s->version<=0 || !s->refresh.sources.count ||
        s->thread!=v->checkpoint.thread || s->refresh.sources.candidate!=v->checkpoint.candidate ||
        memcmp(binding->workspace.bytes,s->workspace.bytes,16) ||
        memcmp(binding->target.bytes,s->refresh.sources.target.bytes,16) ||
        memcmp(binding->journal.bytes,s->refresh.sources.journal.bytes,16))
        return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptContinuation c={0};
    int found=r2_ci_concept_continuation_work_tx(binding,db,s->thread,&c);
    if(found<0) return R2_CI_CONCEPT_REFRESH_ERROR;
    if(!found) return R2_CI_CONCEPT_REFRESH_ABSENT;
    if(c.thread.version!=s->version || c.thread.state>=R2_CI_THREAD_COMPLETED ||
        !r2_ci_concept_selection_base_same(&s->base,&c.thread,&c.saved) ||
        !r2_ci_single_file_checkpoint_same(&v->checkpoint,&c.saved)) return R2_CI_CONCEPT_REFRESH_RETRY;
    int64_t epoch=0,after[R2_CI_HISTORY_FOCUS_MAX]={0},comparison=0;
    if(r2_ci_audit_epoch_named(db,R2_CI_STAGE_NAMES_WORKSPACE,s->thread,&epoch) ||
        r2_ci_concept_rotation_traversal_read_tx(db,s->thread,s->version,after) ||
        r2_ci_concept_comparison_cursor_read_tx(db,s->thread,s->version,c.saved.candidate,0,&comparison))
        return R2_CI_CONCEPT_REFRESH_ERROR;
    if(epoch!=v->workspace_epoch || memcmp(after,s->refresh.sources.rotation_after,sizeof(after)) ||
        comparison!=s->refresh.sources.comparison_after) return R2_CI_CONCEPT_REFRESH_RETRY;
    if(s->extended.progress.session.start) {
        unsigned char scope[32];
        int n=r2_ci_extended_gap_work_current(db,s->thread,&s->gap_cursor);
        if(n<0 || r2_ci_extended_gap_scope_named(db,db,R2_CI_STAGE_NAMES_INDEX,&s->extended.progress,scope))
            return R2_CI_CONCEPT_REFRESH_ERROR;
        if(!n || memcmp(scope,s->gap_cursor.scope,32)) return R2_CI_CONCEPT_REFRESH_RETRY;
        for(int lane=R2_CI_ROOT_DEFERRED;lane<=R2_CI_ROOT_ASSESSED;lane++) {
            const R2CIExtendedGapCursor *cursor=&s->root_cursor[lane-1];
            n=r2_ci_extended_root_work_current(db,s->thread,lane,cursor,0);
            if(n<0 || r2_ci_extended_root_scope_named(db,db,R2_CI_STAGE_NAMES_INDEX,
                    &s->extended.progress,lane,scope)) return R2_CI_CONCEPT_REFRESH_ERROR;
            if(!n || memcmp(scope,cursor->scope,32)) return R2_CI_CONCEPT_REFRESH_RETRY;
        }
    }
    return R2_CI_CONCEPT_REFRESH_PROGRESS;
}

static inline R2CIConceptRefreshResult r2_ci_single_file_selection_current_tx(sqlite3 *db,
    const R2CISingleSelection *v)
{
    return v?r2_ci_single_file_selection_current_using_tx(db,v,r2_ci_single_file_index_layout,&v->expected):
        R2_CI_CONCEPT_REFRESH_ERROR;
}
typedef struct {
    const R2CISingleSelection *selection;
    const R2CISingleOwnedPrefix *prefix;
} R2CISingleSelectionPrefix;
static inline int r2_ci_single_file_selection_prefix_layout(sqlite3 *db,const void *context)
{
    const R2CISingleSelectionPrefix *p=context;
    return p && p->selection && p->prefix && p->prefix->expected==&p->selection->expected &&
        r2_ci_single_file_selection_current_using_tx(db,p->selection,
            r2_ci_single_file_owned_prefix_layout,p->prefix)==R2_CI_CONCEPT_REFRESH_PROGRESS;
}

static inline int r2_ci_single_file_selection_layout(sqlite3 *db,const void *context)
{
    return r2_ci_single_file_selection_current_tx(db,context)==R2_CI_CONCEPT_REFRESH_PROGRESS;
}

static inline R2CIConceptRefreshResult r2_ci_single_file_selection_current(const R2CISingleSelection *v)
{
    if(!v || !v->db || !sqlite3_get_autocommit(v->db) ||
        sqlite3_exec(v->db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptRefreshResult n=r2_ci_single_file_selection_current_tx(v->db,v);
    return r2_ci_finish(v->db,n!=R2_CI_CONCEPT_REFRESH_ERROR)?R2_CI_CONCEPT_REFRESH_ERROR:n;
}

/* Private read-only owner for the original completed refresh predicate.
 * The full selection (including role binding, checkpoint, rotation and
 * gap scope) is authenticated once in this actual snapshot. All review,
 * registry, source inventory and exact observed revision predicates run
 * unchanged. No native reader or external layout callback can enter
 * this prefix, and no witness leaves the transaction. */
typedef struct {
    sqlite3 *db;
    sqlite3_int64 changes;
    int64_t schema;
} R2CISingleSelectionRead;
static inline int r2_ci_single_file_selection_read_bound(sqlite3 *db,const void *context)
{
    const R2CISingleSelectionRead *cut=context;
    return cut && db && cut->db==db && !sqlite3_get_autocommit(db) &&
        sqlite3_txn_state(db,"main")==SQLITE_TXN_READ &&
        sqlite3_total_changes64(db)==cut->changes;
}
static inline R2CIConceptRefreshResult r2_ci_single_file_selection_finish_read(sqlite3 *db,
    const R2CIConceptRefresh *refresh,R2CIIndexBinding layout,const void *expected,R2CIConceptReview *out)
{
    if(!out) return R2_CI_CONCEPT_REFRESH_ERROR;
    *out=(R2CIConceptReview){0};
    const R2CISingleSelection *v=expected;
    if(!db || !v || v->db!=db || refresh!=&v->selection.refresh ||
        layout!=r2_ci_single_file_selection_layout ||
        refresh->sources.candidate<=0 || !refresh->sources.count ||
        refresh->sources.count>R2_CI_CONCEPT_SOURCE_MAX ||
        refresh->next!=refresh->sources.count ||
        !sqlite3_get_autocommit(db) || sqlite3_next_stmt(db,NULL) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK)
        return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptRefreshResult result=R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptReview review={0};
    if(r2_ci_single_file_selection_current_tx(db,v)==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        R2CISingleSelectionRead cut={db,sqlite3_total_changes64(db),0};
        if(r2_ci_single_file_selection_read_bound(db,&cut) &&
            !r2_ci_scalar(db,"PRAGMA main.schema_version;",&cut.schema)) {
            result=r2_ci_concept_refresh_finish_using_tx(db,refresh,
                r2_ci_single_file_selection_read_bound,&cut,&review);
            int64_t schema=0;
            if(!r2_ci_single_file_selection_read_bound(db,&cut) || sqlite3_next_stmt(db,NULL) ||
                r2_ci_scalar(db,"PRAGMA main.schema_version;",&schema) || schema!=cut.schema)
                result=R2_CI_CONCEPT_REFRESH_ERROR;
        }
    }
    if(r2_ci_finish(db,result!=R2_CI_CONCEPT_REFRESH_ERROR)) return R2_CI_CONCEPT_REFRESH_ERROR;
    if(result==R2_CI_CONCEPT_REFRESH_COMPLETE) *out=review;
    return result;
}

/* Co-located scheduler feedback: the registry, destination receipt and
 * exact queue admission are checked under the same bound write transaction.
 * An existing episode suppresses a new job; repeated admission uses the
 * original queue identity and first observed revision. Native callbacks
 * have already returned. No thread or native owner is written here. */
static inline R2CIConceptRefreshResult r2_ci_single_file_concept_feedback(sqlite3 *db,
    const void *context,const R2CIRevision *revision)
{
    const R2CISingleFileExpected *expected=context;
    R2CISingleOwnedPrefix prefix={0};
    if(!expected || !r2_ci_job_input_valid(revision) ||
        r2_ci_single_file_begin_prefix(db,expected,&prefix)) return R2_CI_CONCEPT_REFRESH_ERROR;
    if(r2_ci_registry_dependency_tx(db,revision)!=R2_CI_RESOLVED)
        return r2_ci_single_file_finish_write(db,expected,1)?
            R2_CI_CONCEPT_REFRESH_ERROR:R2_CI_CONCEPT_REFRESH_RETRY;
    int64_t episode=0,job=0;
    int found=r2_ci_receipt_tx(db,revision,&episode);
    int ok=(found==1 && episode>0) || (found==0 &&
        !r2_ci_job_enqueue_using_tx(db,r2_ci_single_file_owned_prefix_queue,&prefix,
            &expected->lineage.queue,&expected->lineage.target,revision,&job) && job>0);
    if(ok) ok=r2_ci_registry_dependency_tx(db,revision)==R2_CI_RESOLVED;
    return r2_ci_single_file_finish_write(db,expected,ok)?
        R2_CI_CONCEPT_REFRESH_ERROR:R2_CI_CONCEPT_REFRESH_PROGRESS;
}

/* Explicit selection stays registry-only. The original-host scheduler
 * opts in to the same corrected-turn admission as the other placements. */
static inline R2CIConceptRefreshResult r2_ci_single_file_selection_step_mode(R2CISingleSelection *v,
    R2CISourceReader read,void *source,int feedback)
{
    if(!v || !read || (feedback!=0 && feedback!=1) || v->selection.result!=R2_CI_CONCEPT_REFRESH_PROGRESS)
        return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptSelection *s=&v->selection;
    R2CIConceptRefreshResult n=r2_ci_single_file_selection_current(v);
    if(n==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        n=r2_ci_concept_refresh_step_feedback_layout(v->db,&s->refresh,NULL,NULL,read,source,
            r2_ci_single_file_selection_layout,v,feedback?r2_ci_single_file_concept_feedback:NULL,
            feedback?&v->expected:NULL,1);
        R2CIConceptRefreshResult current=r2_ci_single_file_selection_current(v);
        if(current!=R2_CI_CONCEPT_REFRESH_PROGRESS) n=current;
        else if(n==R2_CI_CONCEPT_REFRESH_COMPLETE) {
            n=r2_ci_single_file_selection_finish_read(v->db,&s->refresh,
                r2_ci_single_file_selection_layout,v,&s->review);
            current=r2_ci_single_file_selection_current(v);
            if(current!=R2_CI_CONCEPT_REFRESH_PROGRESS) n=current;
        }
    }
    if(n!=R2_CI_CONCEPT_REFRESH_COMPLETE) s->review=(R2CIConceptReview){0};
    s->result=n;return n;
}

static inline R2CIConceptRefreshResult r2_ci_single_file_selection_step(R2CISingleSelection *v,
    R2CISourceReader read,void *source)
{return r2_ci_single_file_selection_step_mode(v,read,source,0);}

static inline R2CIConceptRefreshResult r2_ci_single_file_selection_payload(const R2CISingleSelection *v,
    size_t position,R2CISourceReader read,void *source,R2EvidenceScopedPage *out)
{
    if(!out) return R2_CI_CONCEPT_REFRESH_ERROR;
    *out=(R2EvidenceScopedPage){0};
    if(!v || v->selection.result!=R2_CI_CONCEPT_REFRESH_COMPLETE || !read)
        return R2_CI_CONCEPT_REFRESH_ERROR;
    R2CIConceptRefreshResult n=r2_ci_single_file_selection_current(v);
    if(n!=R2_CI_CONCEPT_REFRESH_PROGRESS) return n;
    const R2CIConceptSelection *s=&v->selection;
    n=r2_ci_concept_refresh_payload_using_finish(v->db,&s->refresh,&s->review,position,read,source,
        r2_ci_single_file_selection_layout,v,r2_ci_single_file_selection_finish_read,1,out);
    R2CIConceptRefreshResult current=r2_ci_single_file_selection_current(v);
    if(current!=R2_CI_CONCEPT_REFRESH_PROGRESS) {r2_evidence_scoped_release(out);return current;}
    return n;
}

/* A deterministic observation gap is not a model decision. Keep the
 * original checkpoint and advance only the disposition ledger. */
static inline int r2_ci_single_file_selection_record_gap(const R2CISingleSelection *v,
    size_t position,R2CIExtendedGapReason reason)
{
    if(!v || !v->db) return -1;
    const R2CIConceptSelection *s=&v->selection;
    if(s->result!=R2_CI_CONCEPT_REFRESH_COMPLETE || position>=s->refresh.sources.count ||
        !s->extended.next.ref || reason<R2_CI_EXT_GAP_MISSING || reason>R2_CI_EXT_GAP_INVALID_TEXT ||
        !r2_evidence_key_equal(&s->extended.next.key,&s->refresh.sources.sources[position].key)) return -1;
    const R2CIConceptObservation *observed=&s->refresh.observations[position];
    if(reason<R2_CI_EXT_GAP_NO_TEXT) {
        if(reason!=r2_ci_extended_resolution_gap(observed->status)) return -1;
    } else if(!observed->exact_observation || observed->status!=R2_CI_RESOLVED) return -1;
    sqlite3 *db=v->db;
    R2CISingleOwnedPrefix prefix={0};
    if(r2_ci_single_file_begin_prefix(db,&v->expected,&prefix)) return -1;
    R2CISingleSelectionPrefix selected={v,&prefix};
    R2CIConceptReview current={0};
    R2CIExtendedProgress p={0};
    int64_t epoch=0;
    int ok=r2_ci_single_file_selection_prefix_layout(db,&selected) &&
        r2_ci_concept_refresh_finish_using_tx(db,&s->refresh,r2_ci_single_file_selection_prefix_layout,&selected,&current)==
            R2_CI_CONCEPT_REFRESH_COMPLETE &&
        r2_ci_concept_same(&s->review,&current) &&
        !r2_ci_audit_epoch_named(db,R2_CI_STAGE_NAMES_WORKSPACE,s->thread,&epoch) &&
        epoch==v->workspace_epoch &&
        r2_ci_extended_progress_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,s->thread,s->version,&current,&p)==1 &&
        r2_ci_extended_progress_same(&p,&s->extended.progress) &&
        s->extended.next.ref>p.traversed_after && p.gaps<p.session.total-p.done-p.deferred;
    int64_t fence=p.gap_fence;
    if(ok && !p.gaps) ok=!r2_ci_extended_pass_fence_tx(db,&p,s->version,&fence);
    if(ok) ok=!r2_ci_concept_gap_insert_tx(db,s,&p,observed,fence,reason) &&
        !r2_ci_extended_gap_advance_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,s->version,&current,&p,
            &s->extended.next,fence,epoch);
    if(ok) {
        R2CIConceptContinuation pinned={0};
        R2CIConceptReview saved={0};
        int64_t after=0;
        ok=r2_ci_concept_continuation_work_tx(&v->expected.lineage,db,s->thread,&pinned)==1 &&
            pinned.thread.version==s->version && pinned.thread.state<R2_CI_THREAD_COMPLETED &&
            r2_ci_concept_selection_base_same(&s->base,&pinned.thread,&pinned.saved) &&
            r2_ci_single_file_checkpoint_same(&v->checkpoint,&pinned.saved) &&
            r2_ci_concept_refresh_finish_using_tx(db,&s->refresh,r2_ci_single_file_index_layout,&v->expected,&saved)==
                R2_CI_CONCEPT_REFRESH_COMPLETE && r2_ci_concept_same(&current,&saved) &&
            !r2_ci_audit_epoch_named(db,R2_CI_STAGE_NAMES_WORKSPACE,s->thread,&after) &&
            after>epoch && after-epoch==1;
    }
    return r2_ci_single_file_finish_write(db,&v->expected,ok);
}
#endif
