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
    R2CIPreparedConceptStatus status=r2_ci_prepared_concept_cut(p);
    if(status!=R2_CI_PREPARED_CONCEPT_PROGRESS) return status;
    sqlite3 *source=p->episodic,*index=p->knowledge,*work=p->work;
    if(sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_CONCEPT_ERROR;
    status=R2_CI_PREPARED_CONCEPT_ERROR;
    R2CIPreparedCursor before={0},after={0};R2CIPreparedAuxBinding initial={0},checked={0};
    R2CIPreparedExtendedBuildGuard kg={0},wg={.work=1};
    R2CIConceptSelection selected={0};int ki=0,wi=0,cleanup=0;
    if(r2_ci_prepared_aux_source_tx(source,&p->manifest) ||
        sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_current_tx(source,index,&p->manifest,&before) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_workspace_binding_tx(work,source,&p->manifest,quota,&initial)) goto done;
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
    sqlite3_int64 modified=sqlite3_total_changes64(work)-changes;
    if((n!=R2_CI_PREPARED_CONCEPT_PROGRESS && n!=R2_CI_PREPARED_CONCEPT_RETRY && n!=R2_CI_PREPARED_CONCEPT_ABSENT) ||
        kg.denied || wg.denied || modified<0 || modified>6 || (n==R2_CI_PREPARED_CONCEPT_ABSENT && modified) ||
        sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(index,NULL) || sqlite3_next_stmt(work,NULL) ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE || sqlite3_txn_state(index,"main")!=SQLITE_TXN_READ ||
        sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE ||
        r2_ci_prepared_current_tx(source,index,&p->manifest,&after) || !r2_ci_prepared_cursor_equal(&before,&after) ||
        r2_ci_prepared_workspace_binding_tx(work,source,&p->manifest,quota,&checked) ||
        !r2_ci_delivery_equal(&initial.delivery,&checked.delivery)) goto done;
    if(modified && (sqlite3_exec(work,"COMMIT;",NULL,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(work))) goto done;
    status=n;
done:
    if(wi && sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(ki && sqlite3_set_authorizer(index,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(work)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(index)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(cleanup) return R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED;
    if(status==R2_CI_PREPARED_CONCEPT_PROGRESS) *out=selected;
    return status;
}
#endif
