#ifndef R2_CI_PREPARED_CONCEPT_SELECTION_H
#define R2_CI_PREPARED_CONCEPT_SELECTION_H
#include "r2_ci_prepared_concept_refresh.h"
#include "r2_ci_prepared_extended_build.h"
#include "r2_ci_concept_selection.h"

/* Only original disposable verification caches may be changed during
 * selection. No checkpoint, receipt, attention rotation or native I/O. */
static inline int r2_ci_prepared_selection_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedExtendedBuildGuard *g=context;
    if(r2_ci_prepared_extended_build_read_action(action,first,second)) return SQLITE_OK;
    if(g->work && !program && first && schema && !strcmp(schema,"main")) {
        if(action==SQLITE_INSERT || action==SQLITE_UPDATE) {
            const char *tables[]={"ci_extended_progress_cache_v1","ci_extended_progress_rebuild_v1",
                "ci_extended_gap_cursor_v1","ci_extended_root_cursor_v1","ci_extended_rank_cursor_v1"};
            for(size_t i=0;i<sizeof(tables)/sizeof(tables[0]);i++)
                if(!sqlite3_stricmp(first,tables[i])) return SQLITE_OK;
        }
        if(action==SQLITE_DELETE && !sqlite3_stricmp(first,"ci_extended_progress_rebuild_v1")) return SQLITE_OK;
    }
    g->denied=1;return SQLITE_DENY;
}
static inline void r2_ci_prepared_selection_placement(const R2CIPreparedManifest *m,unsigned char out[32])
{
    memcpy(out,m->placement,16);
    memcpy(out+16,m->token[R2_CI_PREPARED_KNOWLEDGE_TOKEN],16);
}
static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_begin_tx(R2CIPreparedConnections *p,
    int64_t thread,int64_t version,R2CIConceptSelection *out)
{
    R2CIConceptSelection s={0};R2CIConceptContinuation v={0};
    sqlite3 *work=p->work,*index=p->knowledge;
    R2CICoordinator b=r2_ci_prepared_extended_binding(&p->manifest);
    R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(&p->manifest);
    int n=r2_ci_concept_continuation_work_tx(&b,work,thread,&v);
    if(n!=1) return n<0?R2_CI_PREPARED_CONCEPT_ERROR:R2_CI_PREPARED_CONCEPT_ABSENT;
    if(v.thread.version!=version || v.thread.state>=R2_CI_THREAD_COMPLETED) return R2_CI_PREPARED_CONCEPT_RETRY;
    n=r2_ci_decision_thread_pending_query(work,thread);
    if(n) return n<0?R2_CI_PREPARED_CONCEPT_ERROR:R2_CI_PREPARED_CONCEPT_RETRY;
    int64_t after[R2_CI_HISTORY_FOCUS_MAX]={0},comparison_after=0;
    if(r2_ci_concept_rotation_traversal_read_tx(work,thread,version,after) ||
        r2_ci_concept_comparison_cursor_read_tx(work,thread,version,v.saved.candidate,0,&comparison_after))
        return R2_CI_PREPARED_CONCEPT_ERROR;
    n=r2_ci_concept_sources_attention_owned_tx(index,v.saved.candidate,after,comparison_after,
        &s.refresh.sources,&v.current,r2_ci_prepared_knowledge_bound_tx,&p->manifest,&tokens);
    if(n!=1) return n<0?R2_CI_PREPARED_CONCEPT_ERROR:R2_CI_PREPARED_CONCEPT_ABSENT;
    int64_t epoch=0,now=0;
    if(r2_ci_audit_epoch(work,thread,&epoch)) return R2_CI_PREPARED_CONCEPT_ERROR;
    int extended=r2_ci_extended_attention_owned_tx(work,index,thread,version,&v.current,1,
        r2_ci_prepared_knowledge_bound_tx,&p->manifest,&s.extended);
    if(extended==R2_CI_EXT_PROGRESS_PENDING) return R2_CI_PREPARED_CONCEPT_RETRY;
    if(extended<0) return R2_CI_PREPARED_CONCEPT_ERROR;
    if(extended==1) {
        unsigned char placement[32];r2_ci_prepared_selection_placement(&p->manifest,placement);
        n=r2_ci_extended_gap_verify_owned_tx(work,index,placement,&s.extended.progress,&v.current.inventory,&s.gap_cursor);
        if(n!=1) return n<0?R2_CI_PREPARED_CONCEPT_ERROR:R2_CI_PREPARED_CONCEPT_RETRY;
        for(int lane=R2_CI_ROOT_DEFERRED;lane<=R2_CI_ROOT_ASSESSED;lane++) {
            n=r2_ci_extended_root_verify_owned_tx(work,index,placement,&s.extended.progress,&v.current.inventory,lane,
                &s.root_cursor[lane-1]);
            if(n!=1) return n<0?R2_CI_PREPARED_CONCEPT_ERROR:R2_CI_PREPARED_CONCEPT_RETRY;
        }
        n=r2_ci_extended_rank_verify_owned_tx(work,index,placement,&s.extended.progress,&v.current.inventory);
        if(n!=1) return n<0?R2_CI_PREPARED_CONCEPT_ERROR:R2_CI_PREPARED_CONCEPT_RETRY;
        if(r2_ci_audit_epoch(work,thread,&now) || now!=epoch ||
            (s.extended.next.ref && r2_ci_concept_refresh_extend(&s.refresh,&v.current.inventory,
                s.extended.progress.traversed_after,&s.extended.next))) return R2_CI_PREPARED_CONCEPT_ERROR;
    }
    s.workspace=b.workspace;s.thread=thread;s.version=version;s.result=R2_CI_CONCEPT_REFRESH_PROGRESS;
    s.base=r2_ci_concept_selection_base(&v.thread,&v.saved);
    *out=s;return R2_CI_PREPARED_CONCEPT_PROGRESS;
}

/* The source reservation pins the projection, knowledge reads the
 * canonical catalog, and the independent workspace writer persists
 * only bounded proof progress. Incomplete proofs expose no selection. */
static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_begin(R2CIPreparedConnections *p,
    const size_t quota[5],int64_t thread,int64_t version,int (*yield)(void *),void *yield_context,R2CIConceptSelection *out)
{
    if(!out) return R2_CI_PREPARED_CONCEPT_ERROR;
    *out=(R2CIConceptSelection){0};
    if(!quota || thread<=0 || version<=0 || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_CONCEPT_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_CONCEPT_YIELDED;
    sqlite3 *source=p->episodic,*index=p->knowledge,*work=p->work;
    int reserved=sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reserved!=SQLITE_OK) {
        if(!r2_ci_prepared_reservation_blocked(source,index,reserved))
            r2_ci_prepared_cut_proof_clear(&p->cut_proof);
        return r2_ci_prepared_aux_connections(p)?R2_CI_PREPARED_CONCEPT_ERROR:R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED;
    }
    R2CIPreparedConceptStatus status=R2_CI_PREPARED_CONCEPT_ERROR;
    R2CIPreparedCursor before={0},after={0};R2CIPreparedAuxBinding initial={0},checked={0};
    R2CIPreparedAuxIntegrityProof proof_next={0};
    R2CIPreparedExtendedBuildGuard kg={0},wg={.work=1};
    R2CIConceptSelection selected={0};R2CIPreparedReadGuard sg={0};int si=0,ki=0,wi=0,cleanup=0;
    int work_attempted=0,unchanged_cut=0;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
    R2CIPreparedOpenState open=r2_ci_prepared_open_state_owned_tx(source,index,&p->manifest,0,&p->cut_proof);
    if(open==R2_CI_PREPARED_OPEN_PENDING || open==R2_CI_PREPARED_OPEN_REPLAY) {
        status=R2_CI_PREPARED_CONCEPT_PENDING;
        goto done;
    }
    if(open!=R2_CI_PREPARED_OPEN_CURRENT || r2_ci_prepared_aux_source_tx(source,&p->manifest) ||
        r2_ci_prepared_current_proof_tx(source,index,&p->manifest,&p->cut_proof,&before) ||
        r2_ci_prepared_workspace_reserve_current(p,&work_attempted,&unchanged_cut)!=SQLITE_OK ||
        r2_ci_prepared_workspace_write_begin_tx(p,quota,&initial)) goto done;
    if(sqlite3_set_authorizer(source,r2_ci_prepared_read_authorize,&sg)!=SQLITE_OK) goto done;
    si=1;
    if(sqlite3_set_authorizer(index,r2_ci_prepared_selection_authorize,&kg)!=SQLITE_OK) goto done;
    ki=1;
    if(sqlite3_set_authorizer(work,r2_ci_prepared_selection_authorize,&wg)!=SQLITE_OK) goto done;
    wi=1;
    sqlite3_int64 changes=sqlite3_total_changes64(work);
    R2CIPreparedConceptStatus n=r2_ci_prepared_selection_begin_tx(p,thread,version,&selected);
    if(sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    wi=0;
    if(sqlite3_set_authorizer(index,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    ki=0;
    if(sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    si=0;
    sqlite3_int64 modified=sqlite3_total_changes64(work)-changes;
    if((n!=R2_CI_PREPARED_CONCEPT_PROGRESS && n!=R2_CI_PREPARED_CONCEPT_RETRY && n!=R2_CI_PREPARED_CONCEPT_ABSENT) ||
        sg.denied || kg.denied || wg.denied || modified<0 || modified>6 || (n==R2_CI_PREPARED_CONCEPT_ABSENT && modified) ||
        sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(index,NULL) || sqlite3_next_stmt(work,NULL) ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE || sqlite3_txn_state(index,"main")!=SQLITE_TXN_READ ||
        sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE ||
        r2_ci_prepared_current_proof_tx(source,index,&p->manifest,&p->cut_proof,&after) || !r2_ci_prepared_cursor_equal(&before,&after) ||
        r2_ci_prepared_workspace_write_end_tx(p,quota,1,&checked,&proof_next) ||
        !r2_ci_delivery_equal(&initial.delivery,&checked.delivery)) goto done;
    if(modified && (sqlite3_exec(work,"COMMIT;",NULL,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(work))) goto done;
    status=n;
done:
    if(wi && sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(ki && sqlite3_set_authorizer(index,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(si && sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(work)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(index)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(work_attempted || cleanup) r2_ci_prepared_workspace_write_finish(p,&proof_next,status>=0,cleanup);
    if(cleanup || (status<0 && (!unchanged_cut || r2_ci_prepared_cut_release_versions(&p->cut_proof))))
        r2_ci_prepared_cut_proof_clear(&p->cut_proof);
    if(cleanup) return R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED;
    if(status==R2_CI_PREPARED_CONCEPT_PROGRESS) *out=selected;
    return status;
}

/* Revalidate the saved continuation and the exact selected proof in an
 * externally pinned current cut. Never call a legacy three-file owner
 * with a knowledge partition in place of its full index. */
typedef struct {
    R2CIThread thread;
    R2CIConceptReview review;
    R2CIExtendedAttention attention;
    int extended;
} R2CIPreparedSelectionSnapshot;
/* A successful witness belongs only to the caller's existing transactions.
 * It is not a cache and may not survive release of either snapshot. */
static inline int r2_ci_prepared_selection_review_tx(sqlite3 *index,int64_t candidate,
    R2CIConceptReview *out,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *tokens)
{
    if(layout!=r2_ci_prepared_knowledge_read_bound)
        return r2_ci_concept_review_owned_tx(index,candidate,out,layout,expected,tokens);
    R2CICandidateRevisionRead revisions={.db=index};
    return r2_ci_concept_review_owned_mode_tx(index,candidate,out,layout,expected,tokens,&revisions);
}
static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_snapshot_using_tx(R2CIPreparedConnections *p,
    const R2CIConceptSelection *s,R2CIIndexBinding layout,const void *expected,R2CIPreparedSelectionSnapshot *snapshot)
{
    if(snapshot) *snapshot=(R2CIPreparedSelectionSnapshot){0};
    sqlite3 *work=p->work,*index=p->knowledge;
    R2CICoordinator b=r2_ci_prepared_extended_binding(&p->manifest);
    if(!s || s->thread<=0 || s->version<=0 || memcmp(b.workspace.bytes,s->workspace.bytes,16) ||
        memcmp(b.target.bytes,s->refresh.sources.target.bytes,16) ||
        memcmp(b.journal.bytes,s->refresh.sources.journal.bytes,16)) return R2_CI_PREPARED_CONCEPT_ERROR;
    R2CIConceptContinuation v={0};
    int n=r2_ci_concept_continuation_work_tx(&b,work,s->thread,&v);
    if(n!=1) return n<0?R2_CI_PREPARED_CONCEPT_ERROR:R2_CI_PREPARED_CONCEPT_ABSENT;
    if(v.thread.version!=s->version || v.thread.state>=R2_CI_THREAD_COMPLETED ||
        v.saved.candidate!=s->refresh.sources.candidate ||
        !r2_ci_concept_selection_base_same(&s->base,&v.thread,&v.saved)) return R2_CI_PREPARED_CONCEPT_RETRY;
    n=r2_ci_decision_thread_pending_query(work,s->thread);
    if(n) return n<0?R2_CI_PREPARED_CONCEPT_ERROR:R2_CI_PREPARED_CONCEPT_RETRY;
    int64_t rotation[R2_CI_HISTORY_FOCUS_MAX]={0},comparison=0;
    if(r2_ci_concept_rotation_traversal_read_tx(work,s->thread,s->version,rotation) ||
        r2_ci_concept_comparison_cursor_read_tx(work,s->thread,s->version,v.saved.candidate,0,&comparison))
        return R2_CI_PREPARED_CONCEPT_ERROR;
    if(!s->refresh.sources.rotation_requested || !s->refresh.sources.comparison_requested ||
        memcmp(rotation,s->refresh.sources.rotation_after,sizeof(rotation)) ||
        comparison!=s->refresh.sources.comparison_after) return R2_CI_PREPARED_CONCEPT_RETRY;
    R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(&p->manifest);
    n=r2_ci_prepared_selection_review_tx(index,v.saved.candidate,&v.current,layout,expected,&tokens);
    if(n!=1) return n<0?R2_CI_PREPARED_CONCEPT_ERROR:R2_CI_PREPARED_CONCEPT_ABSENT;
    R2CIExtendedAttention attention={0};
    n=r2_ci_extended_attention_using_tx(work,index,s->thread,s->version,&v.current,0,1,
        layout,expected,&attention);
    if(n<0) return R2_CI_PREPARED_CONCEPT_ERROR;
    if(n==R2_CI_EXT_PROGRESS_PENDING || (n==1)!=(s->extended.progress.session.start>0))
        return R2_CI_PREPARED_CONCEPT_RETRY;
    const int extended=n;
    if(n==1) {
        if(!r2_ci_extended_attention_same(&attention,&s->extended)) return R2_CI_PREPARED_CONCEPT_RETRY;
        unsigned char placement[32],scope[32];
        r2_ci_prepared_selection_placement(&p->manifest,placement);
        R2CIExtendedScopeInputs scopes;
        if(work==index || r2_ci_extended_scope_inputs(work,index,R2_CI_STAGE_NAMES_LEGACY,
            attention.progress.session.candidate,&scopes)) return R2_CI_PREPARED_CONCEPT_ERROR;
        n=r2_ci_extended_gap_work_current(work,s->thread,&s->gap_cursor);
        if(n<0 || r2_ci_extended_gap_scope_using(&scopes,placement,&attention.progress,scope))
            return R2_CI_PREPARED_CONCEPT_ERROR;
        if(!n || s->gap_cursor.observed!=attention.progress.gaps ||
            s->gap_cursor.checked!=s->gap_cursor.observed || memcmp(scope,s->gap_cursor.scope,32))
            return R2_CI_PREPARED_CONCEPT_RETRY;
        if(s->gap_cursor.observed) {
            R2CIExtendedGapCursor proof=s->gap_cursor;proof.checked=0;
            if(r2_ci_extended_gap_resume_tx(work,s->thread,&proof)) return R2_CI_PREPARED_CONCEPT_ERROR;
            if(proof.checked!=proof.observed) return R2_CI_PREPARED_CONCEPT_RETRY;
        }
        for(int lane=R2_CI_ROOT_DEFERRED;lane<=R2_CI_ROOT_ASSESSED;lane++) {
            const R2CIExtendedGapCursor *c=&s->root_cursor[lane-1];
            int64_t expected=lane==R2_CI_ROOT_DEFERRED?attention.progress.deferred:attention.progress.done;
            n=r2_ci_extended_root_work_current(work,s->thread,lane,c,0);
            if(n<0 || r2_ci_extended_root_scope_using(&scopes,placement,&attention.progress,lane,scope))
                return R2_CI_PREPARED_CONCEPT_ERROR;
            if(!n || c->observed!=expected || c->checked!=expected || memcmp(scope,c->scope,32))
                return R2_CI_PREPARED_CONCEPT_RETRY;
            if(expected) {
                R2CIExtendedGapCursor proof=*c;proof.checked=0;
                if(r2_ci_extended_root_resume_tx(work,s->thread,lane,&proof)) return R2_CI_PREPARED_CONCEPT_ERROR;
                if(proof.checked!=expected) return R2_CI_PREPARED_CONCEPT_RETRY;
            }
        }
        int64_t expected=attention.progress.done+attention.progress.gaps+attention.progress.deferred;
        if(expected) {
            R2CIExtendedRankCursor rank={0};
            if(r2_ci_extended_rank_scope_using(&scopes,placement,&attention.progress.session,rank.scope) ||
                r2_ci_extended_rank_load_tx(work,s->thread,&rank)) return R2_CI_PREPARED_CONCEPT_ERROR;
            if(rank.after!=attention.progress.traversed_after || rank.roots!=expected)
                return R2_CI_PREPARED_CONCEPT_RETRY;
        }
    }
    if(snapshot) *snapshot=(R2CIPreparedSelectionSnapshot){.thread=v.thread,.review=v.current,
        .attention=attention,.extended=extended};
    return R2_CI_PREPARED_CONCEPT_PROGRESS;
}
static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_current_using_tx(R2CIPreparedConnections *p,
    const R2CIConceptSelection *s,R2CIIndexBinding layout,const void *expected)
{return r2_ci_prepared_selection_snapshot_using_tx(p,s,layout,expected,NULL);}

static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_current_tx(R2CIPreparedConnections *p,
    const R2CIConceptSelection *s)
{return r2_ci_prepared_selection_current_using_tx(p,s,r2_ci_prepared_knowledge_bound_tx,&p->manifest);}

typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    const R2CIConceptSelection *selection;
    R2CIPreparedConceptStatus status;
    R2CIConceptReview review;
    int finish,cleanup;
} R2CIPreparedSelectionCheck;
static inline int r2_ci_prepared_selection_check_read(sqlite3 *index,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    R2CIPreparedSelectionCheck *c=context;R2CIPreparedConnections *p=c->p;
    R2CIPreparedAuxBinding binding={0};
    if(sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    c->status=R2_CI_PREPARED_CONCEPT_ERROR;
    if(!r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&binding)) {
        R2CIPreparedSelectionSnapshot snapshot={0};
        c->status=r2_ci_prepared_selection_snapshot_using_tx(p,c->selection,
            r2_ci_prepared_knowledge_read_bound,cut,c->finish?&snapshot:NULL);
        if(c->finish && c->status==R2_CI_PREPARED_CONCEPT_PROGRESS) {
            R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(&p->manifest);
            /* The guarded selection just read this review under the
             * same knowledge snapshot. Refresh still checks its sources. */
            R2CIConceptRefreshResult r=r2_ci_concept_refresh_finish_with_review_tx(index,&c->selection->refresh,
                r2_ci_prepared_knowledge_read_bound,cut,&tokens,&snapshot.review,&c->review);
            c->status=r==R2_CI_CONCEPT_REFRESH_COMPLETE?R2_CI_PREPARED_CONCEPT_COMPLETE:
                r==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_PREPARED_CONCEPT_ERROR:
                r==R2_CI_CONCEPT_REFRESH_ABSENT?R2_CI_PREPARED_CONCEPT_ABSENT:R2_CI_PREPARED_CONCEPT_RETRY;
            if(c->status==R2_CI_PREPARED_CONCEPT_COMPLETE &&
                c->selection->result==R2_CI_CONCEPT_REFRESH_COMPLETE &&
                !r2_ci_concept_same(&c->review,&c->selection->review)) c->status=R2_CI_PREPARED_CONCEPT_RETRY;
        }
    }
    if(r2_ci_prepared_rollback_owned(p->work)) {p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};c->cleanup=1;return -1;}
    return c->status<0?-1:(c->status==R2_CI_PREPARED_CONCEPT_PROGRESS || c->status==R2_CI_PREPARED_CONCEPT_COMPLETE)?0:1;
}
static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_check(R2CIPreparedConnections *p,
    const size_t quota[5],const R2CIConceptSelection *s,int finish,R2CIConceptReview *out)
{
    if(out) *out=(R2CIConceptReview){0};
    if(!quota || !s || !r2_ci_prepared_concept_bound(p,&s->refresh) ||
        (finish && (!out || s->refresh.next!=s->refresh.sources.count))) return R2_CI_PREPARED_CONCEPT_ERROR;
    R2CIPreparedSelectionCheck c={.p=p,.quota=quota,.selection=s,.status=R2_CI_PREPARED_CONCEPT_ERROR,.finish=finish};
    int n=r2_ci_prepared_read_classified(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_selection_check_read,&c);
    if(n==-2 || c.cleanup) return R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED;
    if(n==R2_CI_PREPARED_READ_PENDING) return R2_CI_PREPARED_CONCEPT_PENDING;
    if(n<0) return R2_CI_PREPARED_CONCEPT_ERROR;
    if(!n && finish) *out=c.review;
    return c.status;
}
static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_step(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIConceptSelection *s,R2CISourceReader read,void *native,int feedback,
    int (*yield)(void *),void *yield_context)
{
    if(!s || s->result!=R2_CI_CONCEPT_REFRESH_PROGRESS || !read)
        return R2_CI_PREPARED_CONCEPT_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_CONCEPT_YIELDED;
    R2CIPreparedConceptStatus rc=r2_ci_prepared_selection_check(p,quota,s,0,NULL);
    if(rc!=R2_CI_PREPARED_CONCEPT_PROGRESS) return rc;
    rc=r2_ci_prepared_concept_step(p,&s->refresh,read,native,feedback,yield,yield_context);
    if(rc!=R2_CI_PREPARED_CONCEPT_PROGRESS && rc!=R2_CI_PREPARED_CONCEPT_COMPLETE) return rc;
    if(rc==R2_CI_PREPARED_CONCEPT_PROGRESS)
        return r2_ci_prepared_selection_check(p,quota,s,0,NULL);
    R2CIConceptReview review={0};
    rc=r2_ci_prepared_selection_check(p,quota,s,1,&review);
    if(rc==R2_CI_PREPARED_CONCEPT_COMPLETE) {s->review=review;s->result=R2_CI_CONCEPT_REFRESH_COMPLETE;}
    return rc;
}
static inline R2CIPreparedConceptStatus r2_ci_prepared_selection_payload(R2CIPreparedConnections *p,
    const size_t quota[5],const R2CIConceptSelection *s,size_t position,R2CISourceReader read,void *native,R2EvidenceScopedPage *out)
{
    if(!out) return R2_CI_PREPARED_CONCEPT_ERROR;
    *out=(R2EvidenceScopedPage){0};
    if(!s || s->result!=R2_CI_CONCEPT_REFRESH_COMPLETE) return R2_CI_PREPARED_CONCEPT_ERROR;
    R2CIConceptReview review={0};
    R2CIPreparedConceptStatus rc=r2_ci_prepared_selection_check(p,quota,s,1,&review);
    if(rc!=R2_CI_PREPARED_CONCEPT_COMPLETE) return rc;
    R2EvidenceScopedPage page={0};
    /* The complete selection check above and below already includes
     * the same refresh_finish_owned_tx inventory proof and review
     * equality, in addition to workspace/checkpoint/cursor validation.
     * Keep both checks around the native reread, but do not nest a
     * second pair of review-only snapshots inside them. */
    rc=r2_ci_prepared_concept_payload_observe(p,&s->refresh,position,read,native,&page);
    if(rc!=R2_CI_PREPARED_CONCEPT_COMPLETE) {r2_evidence_scoped_release(&page);return rc;}
    rc=r2_ci_prepared_selection_check(p,quota,s,1,&review);
    if(rc!=R2_CI_PREPARED_CONCEPT_COMPLETE) {r2_evidence_scoped_release(&page);return rc;}
    *out=page;return rc;
}
#endif
