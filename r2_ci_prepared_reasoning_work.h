#ifndef R2_CI_PREPARED_REASONING_WORK_H
#define R2_CI_PREPARED_REASONING_WORK_H
#include "r2_ci_prepared_concept_selection.h"
#include "r2_ci_reasoning_model.h"

/* Reasoning writes belong to the original workspace, never the
 * projected knowledge database. The callback must finish its semantic
 * checks before returning; the owner publishes nothing on retry. */
typedef int (*R2CIPreparedReasoningWork)(R2CIPreparedConnections *,void *);
typedef int (*R2CIPreparedReasoningScopedWork)(R2CIPreparedConnections *,void *,const R2CIPreparedKnowledgeReadCut *);
typedef enum {
    R2_CI_PREPARED_REASON_WORK_FAILED=-1,R2_CI_PREPARED_REASON_WORK_WAIT=0,
    R2_CI_PREPARED_REASON_WORK_COMMITTED,R2_CI_PREPARED_REASON_WORK_RECOVERY_REQUIRED
} R2CIPreparedReasonWorkStatus;
/* Only the original audited owners may request reuse. A writer that can
 * change ci_thread supplies its exact persisted and reread checkpoint;
 * the gap and historical scan guards do not authorize ci_thread DML. */
static inline R2CIPreparedReasonWorkStatus r2_ci_prepared_reasoning_work_bound_mode(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedReasoningWork write,R2CIPreparedReasoningScopedWork scoped,void *context,
    int (*authorize)(void *,int,const char *,const char *,const char *,const char *),
    int guarded,const R2CIThread *saved_thread)
{
    if(!quota || (!!write==!!scoped) || !authorize || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_REASON_WORK_FAILED;
    if(!scoped) {
        R2CIPreparedConceptStatus cut=r2_ci_prepared_concept_cut(p);
        if(cut!=R2_CI_PREPARED_CONCEPT_PROGRESS)
            return cut==R2_CI_PREPARED_CONCEPT_PENDING?R2_CI_PREPARED_REASON_WORK_WAIT:cut==R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED?
            R2_CI_PREPARED_REASON_WORK_RECOVERY_REQUIRED:R2_CI_PREPARED_REASON_WORK_FAILED;
    }
    sqlite3 *source=p->episodic,*index=p->knowledge,*work=p->work;
    int reserved=sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reserved!=SQLITE_OK) {
        if(scoped && !r2_ci_prepared_reservation_blocked(source,index,reserved))
            r2_ci_prepared_cut_proof_clear(&p->cut_proof);
        return scoped && !r2_ci_prepared_aux_connections(p)?R2_CI_PREPARED_REASON_WORK_RECOVERY_REQUIRED:
            R2_CI_PREPARED_REASON_WORK_FAILED;
    }
    R2CIPreparedReasonWorkStatus status=R2_CI_PREPARED_REASON_WORK_FAILED;
    R2CIPreparedCursor before={0},after={0};R2CIPreparedAuxBinding initial={0},checked={0};
    R2CIPreparedExtendedBuildGuard kg={0},wg={.work=1};
    R2CIPreparedAuxIntegrityProof proof_next={0};
    R2CIPreparedReadGuard sg={0};int si=0,ki=0,wi=0,cleanup=0,retained=0;
    int work_attempted=0,unchanged_cut=0;
    if((!scoped && r2_ci_prepared_aux_source_tx(source,&p->manifest)) ||
        sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
    if(scoped) {
        /* Classify the audited write under the reservation that will
         * protect the workspace write. Pending/replay owns no work DB. */
        R2CIPreparedOpenState open=r2_ci_prepared_open_state_owned_tx(source,index,&p->manifest,0,&p->cut_proof);
        if(open==R2_CI_PREPARED_OPEN_PENDING || open==R2_CI_PREPARED_OPEN_REPLAY) {
            status=R2_CI_PREPARED_REASON_WORK_WAIT;
            goto done;
        }
        if(open!=R2_CI_PREPARED_OPEN_CURRENT) goto done;
    }
    if((scoped && r2_ci_prepared_aux_source_tx(source,&p->manifest)) ||
        r2_ci_prepared_current_proof_tx(source,index,&p->manifest,&p->cut_proof,&before) ||
        r2_ci_prepared_workspace_reserve_current(p,&work_attempted,&unchanged_cut)!=SQLITE_OK ||
        (guarded?r2_ci_prepared_workspace_write_begin_tx(p,quota,&initial):
            r2_ci_prepared_workspace_binding_tx(work,source,&p->manifest,quota,&initial))) goto done;
    if(sqlite3_set_authorizer(source,r2_ci_prepared_read_authorize,&sg)!=SQLITE_OK) goto done;
    si=1;
    if(sqlite3_set_authorizer(index,r2_ci_prepared_selection_authorize,&kg)!=SQLITE_OK) goto done;
    ki=1;
    if(sqlite3_set_authorizer(work,authorize,&wg)!=SQLITE_OK) goto done;
    wi=1;
    sqlite3_int64 prior=sqlite3_total_changes64(work);
    /* This witness exists only within the already authenticated and guarded
     * source reservation and knowledge read transaction. Workspace writes do
     * not mutate either. All end-of-unit checks remain independent. */
    R2CIPreparedKnowledgeReadCut witness={source,index,&p->manifest,
        sqlite3_total_changes64(source),sqlite3_total_changes64(index)};
    int n=scoped?scoped(p,context,&witness):write(p,context);
    if(scoped && !r2_ci_prepared_knowledge_read_bound(index,&witness)) goto done;
    if(sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    wi=0;
    if(sqlite3_set_authorizer(index,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    ki=0;
    if(sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    si=0;
    sqlite3_int64 changes=sqlite3_total_changes64(work);
    int target_preserved=changes==prior || (n==1 && (!saved_thread ||
        (saved_thread->id>0 && !memcmp(saved_thread->target.bytes,p->manifest.token[R2_CI_PREPARED_TARGET_TOKEN],16))));
    if(n<0 || n>1 || sg.denied || kg.denied || wg.denied ||
        changes<prior || (n==1 && changes==prior) ||
        sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(index,NULL) || sqlite3_next_stmt(work,NULL) ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE || sqlite3_txn_state(index,"main")!=SQLITE_TXN_READ ||
        sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE ||
        r2_ci_prepared_current_proof_tx(source,index,&p->manifest,&p->cut_proof,&after) || !r2_ci_prepared_cursor_equal(&before,&after) ||
        (guarded?r2_ci_prepared_workspace_write_end_tx(p,quota,target_preserved,&checked,&proof_next):
            r2_ci_prepared_workspace_binding_tx(work,source,&p->manifest,quota,&checked)) ||
        !r2_ci_delivery_equal(&initial.delivery,&checked.delivery)) goto done;
    if(!n) {
        retained=changes==prior;
        status=R2_CI_PREPARED_REASON_WORK_WAIT;goto done;
    }
    if(sqlite3_exec(work,"COMMIT;",NULL,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(work)) goto done;
    retained=1;status=R2_CI_PREPARED_REASON_WORK_COMMITTED;
done:
    if(wi && sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(ki && sqlite3_set_authorizer(index,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(si && sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(work)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(index)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(work_attempted || cleanup) r2_ci_prepared_workspace_write_finish(p,&proof_next,retained,cleanup);
    if(cleanup || (status<0 && (!unchanged_cut || r2_ci_prepared_cut_release_versions(&p->cut_proof))))
        r2_ci_prepared_cut_proof_clear(&p->cut_proof);
    return cleanup?R2_CI_PREPARED_REASON_WORK_RECOVERY_REQUIRED:status;
}
static inline R2CIPreparedReasonWorkStatus r2_ci_prepared_reasoning_work_bound(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedReasoningWork write,void *context,
    int (*authorize)(void *,int,const char *,const char *,const char *,const char *),
    int guarded,const R2CIThread *saved_thread)
{return r2_ci_prepared_reasoning_work_bound_mode(p,quota,write,NULL,context,authorize,guarded,saved_thread);}
static inline R2CIPreparedReasonWorkStatus r2_ci_prepared_reasoning_work_scoped(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedReasoningScopedWork write,void *context,
    int (*authorize)(void *,int,const char *,const char *,const char *,const char *),
    const R2CIThread *saved_thread)
{return r2_ci_prepared_reasoning_work_bound_mode(p,quota,NULL,write,context,authorize,1,saved_thread);}
static inline R2CIPreparedReasonWorkStatus r2_ci_prepared_reasoning_work_current(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedReasoningWork write,void *context,
    int (*authorize)(void *,int,const char *,const char *,const char *,const char *))
{return r2_ci_prepared_reasoning_work_bound(p,quota,write,context,authorize,0,NULL);}
static inline int r2_ci_prepared_reasoning_gap_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedExtendedBuildGuard *g=context;
    if(r2_ci_prepared_extended_build_read_action(action,first,second)) return SQLITE_OK;
    if(g->work && first && schema && !strcmp(schema,"main")) {
        if(!program && action==SQLITE_INSERT && !sqlite3_stricmp(first,"ci_extended_gap")) return SQLITE_OK;
        if(!program && (action==SQLITE_INSERT || action==SQLITE_UPDATE) &&
            !sqlite3_stricmp(first,"ci_extended_progress_cache_v1")) return SQLITE_OK;
        if(program && (action==SQLITE_INSERT || action==SQLITE_UPDATE) &&
            ((!strcmp(program,"ci_extended_gap_audit_i") && !sqlite3_stricmp(first,"ci_extended_audit_epoch")) ||
             (!strcmp(program,"ci_extended_gap_epoch_i") && !sqlite3_stricmp(first,"ci_extended_gap_epoch_v1")))) return SQLITE_OK;
    }
    g->denied=1;return SQLITE_DENY;
}
typedef struct {
    const R2CIConceptSelection *s;
    size_t position;
    R2CIExtendedGapReason reason;
} R2CIPreparedReasoningGap;
static inline int r2_ci_prepared_reasoning_gap_scoped_tx(R2CIPreparedConnections *p,void *context,
    const R2CIPreparedKnowledgeReadCut *cut)
{
    if(cut && (cut->manifest!=&p->manifest || cut->source!=p->episodic ||
        !r2_ci_prepared_knowledge_read_bound(p->knowledge,cut))) return -1;
    R2CIIndexBinding layout=cut?r2_ci_prepared_knowledge_read_bound:r2_ci_prepared_knowledge_bound_tx;
    const void *expected=cut?(const void *)cut:(const void *)&p->manifest;
    R2CIPreparedReasoningGap *c=context;const R2CIConceptSelection *s=c->s;
    sqlite3 *work=p->work;
    if(!s || s->result!=R2_CI_CONCEPT_REFRESH_COMPLETE || c->position>=s->refresh.sources.count ||
        !s->extended.next.ref || c->reason<R2_CI_EXT_GAP_MISSING || c->reason>R2_CI_EXT_GAP_INVALID_TEXT ||
        !r2_evidence_key_equal(&s->extended.next.key,&s->refresh.sources.sources[c->position].key)) return -1;
    const R2CIConceptObservation *o=&s->refresh.observations[c->position];
    if(c->reason<R2_CI_EXT_GAP_NO_TEXT) {
        if(c->reason!=r2_ci_extended_resolution_gap(o->status)) return -1;
    } else if(!o->exact_observation || o->status!=R2_CI_RESOLVED) return -1;
    R2CIPreparedConceptStatus status=r2_ci_prepared_selection_current_using_tx(p,s,layout,expected);
    if(status!=R2_CI_PREPARED_CONCEPT_PROGRESS) return status<0?-1:0;
    R2CIConceptReview current={0};R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(&p->manifest);
    R2CIConceptRefreshResult result=r2_ci_concept_refresh_finish_owned_tx(p->knowledge,&s->refresh,
        layout,expected,&tokens,&current);
    if(result!=R2_CI_CONCEPT_REFRESH_COMPLETE) return result==R2_CI_CONCEPT_REFRESH_ERROR?-1:0;
    if(!r2_ci_concept_same(&current,&s->review)) return 0;
    const R2CIExtendedProgress *prior=&s->extended.progress;
    int64_t epoch=0,fence=prior->gap_fence;
    if(r2_ci_audit_epoch(work,s->thread,&epoch) ||
        (!prior->gaps && r2_ci_extended_pass_fence_tx(work,prior,s->version,&fence)) ||
        r2_ci_concept_gap_insert_tx(work,s,prior,o,fence,c->reason) ||
        r2_ci_extended_gap_advance_tx(work,s->version,&current,prior,&s->extended.next,fence,epoch)) return -1;
    return 1;
}
static inline int r2_ci_prepared_reasoning_gap_tx(R2CIPreparedConnections *p,void *context)
{return r2_ci_prepared_reasoning_gap_scoped_tx(p,context,NULL);}
#endif
