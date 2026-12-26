#ifndef R2_CI_PREPARED_EXTENDED_BUILD_H
#define R2_CI_PREPARED_EXTENDED_BUILD_H
#include "r2_ci_prepared_extended_transfer.h"
#include "r2_ci_prepared_read.h"
#include <time.h>

/* Monotonic stage attribution for the disposable host fixture. */
static _Thread_local const char *r2_phase_g_stage_part;
static inline uint64_t r2_phase_g_stage_ns(void)
{
    struct timespec now;
    if(clock_gettime(CLOCK_MONOTONIC,&now)) return 0;
    return (uint64_t)now.tv_sec*UINT64_C(1000000000)+(uint64_t)now.tv_nsec;
}

/* Pre-decision audit, stage and offer owner. This is not model selection:
 * no native read, inference, decision receipt or result write occurs.
 * The complete assessment and synthesis must already belong to the
 * original saved thread. Each call advances at most one durable unit. */
typedef enum {
    R2_CI_PREPARED_EXT_BUILD_ERROR=-1,R2_CI_PREPARED_EXT_BUILD_WAIT=0,
    R2_CI_PREPARED_EXT_BUILD_AUDIT,R2_CI_PREPARED_EXT_BUILD_STAGE,
    R2_CI_PREPARED_EXT_BUILD_OFFER,R2_CI_PREPARED_EXT_BUILD_STALE,
    R2_CI_PREPARED_EXT_BUILD_YIELDED,R2_CI_PREPARED_EXT_BUILD_RECOVERY_REQUIRED
} R2CIPreparedExtendedBuildStatus;
typedef struct {int work,denied;} R2CIPreparedExtendedBuildGuard;

static inline int r2_ci_prepared_extended_build_read_action(int action,const char *first,const char *second)
{
    return action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE ||
        (action==SQLITE_PRAGMA && (r2_ci_prepared_identity_pragma(first,second) ||
          (first && !second && !sqlite3_stricmp(first,"schema_version"))));
}
/* Allow the original stage triggers only on their original auxiliary
 * tables. Do not admit reasoning, checkpoint, decision, result or
 * workspace cursor mutations through the pre-decision owner. */
static inline int r2_ci_prepared_extended_build_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedExtendedBuildGuard *g=context;
    if(r2_ci_prepared_extended_build_read_action(action,first,second)) return SQLITE_OK;
    if(g->work && first && schema && !strcmp(schema,"main")) {
        if(!program && (action==SQLITE_INSERT || action==SQLITE_UPDATE) &&
            (!sqlite3_stricmp(first,"ci_extended_audit_cursor") ||
             !sqlite3_stricmp(first,"ci_extended_manifest_v1") ||
             !sqlite3_stricmp(first,"ci_extended_verify_v1"))) return SQLITE_OK;
        if(!program && action==SQLITE_INSERT && !sqlite3_stricmp(first,"ci_extended_frame_v1")) return SQLITE_OK;
        if(program && (action==SQLITE_INSERT || action==SQLITE_UPDATE) &&
            !sqlite3_stricmp(first,"ci_extended_stage_epoch_v1") &&
            (!strcmp(program,"ci_extended_manifest_v1_stage_epoch_i_v1") ||
             !strcmp(program,"ci_extended_manifest_v1_stage_epoch_u_v1") ||
             !strcmp(program,"ci_extended_frame_v1_stage_epoch_i_v1"))) return SQLITE_OK;
        if(program && action==SQLITE_DELETE && !sqlite3_stricmp(first,"ci_extended_verify_v1") &&
            (!strcmp(program,"ci_extended_verify_header_i_v1") ||
             !strcmp(program,"ci_extended_verify_header_u") ||
             !strcmp(program,"ci_extended_verify_frame_i"))) return SQLITE_OK;
    }
    g->denied=1;return SQLITE_DENY;
}

/* Experiment: only the owner below can supply its protected current-cut witness. */
static inline R2CIPreparedExtendedBuildStatus r2_ci_prepared_extended_build_scoped_tx(R2CIPreparedConnections *p,
    int64_t thread,int64_t version,R2CIExtendedOffer *offer,const R2CIPreparedKnowledgeReadCut *cut)
{
    r2_phase_g_stage_part="current-thread";
    sqlite3 *work=p->work,*knowledge=p->knowledge;
    if(cut && (cut->manifest!=&p->manifest || cut->source!=p->episodic ||
        !r2_ci_prepared_knowledge_read_bound(knowledge,cut))) return R2_CI_PREPARED_EXT_BUILD_ERROR;
    R2CIIndexBinding layout=cut?r2_ci_prepared_knowledge_read_bound:r2_ci_prepared_knowledge_bound_tx;
    const void *expected=cut?(const void *)cut:(const void *)&p->manifest;
    R2CICoordinator binding=r2_ci_prepared_extended_binding(&p->manifest);
    R2CIIndexTokens tokens={.target=binding.target,.journal=binding.journal};
    unsigned char placement[32];memcpy(placement,p->manifest.placement,16);
    memcpy(placement+16,p->manifest.token[R2_CI_PREPARED_KNOWLEDGE_TOKEN],16);
    R2CIConceptContinuation continuation={0};
    int n=r2_ci_concept_continuation_work_tx(&binding,work,thread,&continuation);
    if(n!=1) return n<0?R2_CI_PREPARED_EXT_BUILD_ERROR:R2_CI_PREPARED_EXT_BUILD_WAIT;
    if(continuation.thread.version!=version || continuation.thread.state>=R2_CI_THREAD_COMPLETED)
        return R2_CI_PREPARED_EXT_BUILD_STALE;
    n=r2_ci_decision_thread_pending_query(work,thread);
    if(n) return n<0?R2_CI_PREPARED_EXT_BUILD_ERROR:R2_CI_PREPARED_EXT_BUILD_WAIT;
    n=r2_ci_concept_review_owned_tx(knowledge,continuation.saved.candidate,&continuation.current,
        layout,expected,&tokens);
    if(n!=1) return n<0?R2_CI_PREPARED_EXT_BUILD_ERROR:R2_CI_PREPARED_EXT_BUILD_WAIT;
    r2_phase_g_stage_part="audit";
    int advanced=0;
    R2CIExtendedAudit completed={0};R2CIExtendedAuditEpoch epoch={0};
    R2CIExtendedAuditResult audit=r2_ci_extended_audit_durable_owned_snapshot_tx(work,knowledge,&binding,thread,version,
        layout,expected,&tokens,placement,R2_CI_EXT_AUDIT_PREPARED,&advanced,&completed,&epoch);
    if(audit==R2_CI_EXT_AUDIT_STALE) return R2_CI_PREPARED_EXT_BUILD_STALE;
    if(audit==R2_CI_EXT_AUDIT_INCOMPLETE) return R2_CI_PREPARED_EXT_BUILD_WAIT;
    if(audit!=R2_CI_EXT_AUDIT_PROGRESS && audit!=R2_CI_EXT_AUDIT_COMPLETE) return R2_CI_PREPARED_EXT_BUILD_ERROR;
    if(advanced) return R2_CI_PREPARED_EXT_BUILD_AUDIT;
    if(audit!=R2_CI_EXT_AUDIT_COMPLETE) return R2_CI_PREPARED_EXT_BUILD_ERROR;
    r2_phase_g_stage_part="export";
    R2CIExtendedManifestExport e={0};
    n=r2_ci_extended_manifest_export_completed_owned_tx(work,knowledge,&binding,layout,expected,&completed,&epoch,&e);
    if(n!=1) return n<0?R2_CI_PREPARED_EXT_BUILD_ERROR:R2_CI_PREPARED_EXT_BUILD_WAIT;
    r2_phase_g_stage_part="synthesis-gate";
    n=r2_ci_extended_decision_after_synthesis_tx(work,&e.header);
    if(n) return n<0?R2_CI_PREPARED_EXT_BUILD_ERROR:R2_CI_PREPARED_EXT_BUILD_WAIT;
    r2_phase_g_stage_part="manifest-load";
    R2CIExtendedStage stage={0};
    n=r2_ci_stage_load_named(work,R2_CI_STAGE_NAMES_LEGACY,e.header.digest,&stage);
    if(n<0) return R2_CI_PREPARED_EXT_BUILD_ERROR;
    if(!n) {
        r2_phase_g_stage_part="manifest-begin";
        return r2_ci_stage_begin_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,&e.header)?
            R2_CI_PREPARED_EXT_BUILD_ERROR:R2_CI_PREPARED_EXT_BUILD_STAGE;
    }
    if(!stage.sealed) {
        r2_phase_g_stage_part="manifest-append";
        e.cursor=stage.cursor;
        e.scan.cursor=(R2CIInventoryCursor){.after=stage.cursor.ref,.visited=stage.cursor.visited};
        e.scan.assessed=stage.cursor.roots;e.scan.mirrors=stage.cursor.visited-stage.cursor.roots;
        e.scan.assessment=stage.cursor.assessment;e.scan.page=stage.cursor.page;
        R2CIExtendedFrame frame={0};
        if(stage.position==INT64_MAX || r2_ci_extended_manifest_export_next_owned_tx(work,knowledge,&e,&frame)!=1 ||
            r2_ci_stage_append_expected_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,e.header.digest,stage.position+1,&frame,NULL)!=1)
            return R2_CI_PREPARED_EXT_BUILD_ERROR;
        return R2_CI_PREPARED_EXT_BUILD_STAGE;
    }
    r2_phase_g_stage_part="manifest-verify";
    n=r2_ci_stage_verify_durable_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,e.header.digest);
    if(n<0) return R2_CI_PREPARED_EXT_BUILD_ERROR;
    if(n==1) return R2_CI_PREPARED_EXT_BUILD_STAGE;
    r2_phase_g_stage_part="offer";
    n=r2_ci_extended_offer_owned_tx(work,knowledge,&binding,thread,version,&continuation.current,
        layout,expected,&tokens,placement,R2_CI_EXT_AUDIT_PREPARED,offer);
    return n<0?R2_CI_PREPARED_EXT_BUILD_ERROR:n==1?R2_CI_PREPARED_EXT_BUILD_OFFER:R2_CI_PREPARED_EXT_BUILD_WAIT;
}

/* Preserve the original unscoped predicate for direct callers. */
static inline R2CIPreparedExtendedBuildStatus r2_ci_prepared_extended_build_tx(R2CIPreparedConnections *p,
    int64_t thread,int64_t version,R2CIExtendedOffer *offer)
{return r2_ci_prepared_extended_build_scoped_tx(p,thread,version,offer,NULL);}

/* Source writer reservation -> current knowledge read -> independent
 * workspace writer. No workspace cursor or thread version changes.
 * The audit/stage unit is not exposed until commit; a metadata offer
 * requires no write and is returned only after releasing all snapshots. */
static inline R2CIPreparedExtendedBuildStatus r2_ci_prepared_extended_build_step(R2CIPreparedConnections *p,
    const size_t quota[5],int64_t thread,int64_t version,int (*yield)(void *),void *yield_context,R2CIExtendedOffer *out)
{
    if(!out) return R2_CI_PREPARED_EXT_BUILD_ERROR;
    *out=(R2CIExtendedOffer){0};
    if(!quota || thread<=0 || version<=0 || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_EXT_BUILD_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_EXT_BUILD_YIELDED;
    R2CIPreparedOpenState open=r2_ci_prepared_connections_state(p);
    if(open==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_aux_connections(p)?R2_CI_PREPARED_EXT_BUILD_ERROR:R2_CI_PREPARED_EXT_BUILD_RECOVERY_REQUIRED;
    if(open!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_EXT_BUILD_WAIT;
    sqlite3 *source=p->episodic,*knowledge=p->knowledge,*work=p->work;
    if(sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_EXT_BUILD_ERROR;
    R2CIPreparedExtendedBuildStatus status=R2_CI_PREPARED_EXT_BUILD_ERROR;
    R2CIPreparedExtendedBuildGuard kg={0},wg={.work=1};
    R2CIPreparedCursor before={0},after={0};R2CIPreparedAuxBinding initial={0},checked={0};
    R2CIPreparedAuxIntegrityProof proof_next={0};
    R2CIExtendedOffer offer={0};R2CIPreparedReadGuard sg={0};int si=0,ki=0,wi=0,cleanup=0;
    int work_attempted=0,unchanged_cut=0;
    if(r2_ci_prepared_aux_source_tx(source,&p->manifest) ||
        sqlite3_exec(knowledge,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_current_proof_tx(source,knowledge,&p->manifest,&p->cut_proof,&before) ||
        r2_ci_prepared_workspace_reserve_current(p,&work_attempted,&unchanged_cut)!=SQLITE_OK ||
        r2_ci_prepared_workspace_write_begin_tx(p,quota,&initial)) goto done;
    if(sqlite3_set_authorizer(source,r2_ci_prepared_read_authorize,&sg)!=SQLITE_OK) goto done;
    si=1;
    if(sqlite3_set_authorizer(knowledge,r2_ci_prepared_extended_build_authorize,&kg)!=SQLITE_OK) goto done;
    ki=1;
    if(sqlite3_set_authorizer(work,r2_ci_prepared_extended_build_authorize,&wg)!=SQLITE_OK) goto done;
    wi=1;
    sqlite3_int64 changes=sqlite3_total_changes64(work);
    R2CIPreparedKnowledgeReadCut cut={source,knowledge,&p->manifest,
        sqlite3_total_changes64(source),sqlite3_total_changes64(knowledge)};
    R2CIPreparedExtendedBuildStatus n=r2_ci_prepared_extended_build_scoped_tx(p,thread,version,&offer,&cut);
    if(!r2_ci_prepared_knowledge_read_bound(knowledge,&cut)) goto done;
    if(sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    wi=0;
    if(sqlite3_set_authorizer(knowledge,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    ki=0;
    if(sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    si=0;
    sqlite3_int64 modified=sqlite3_total_changes64(work)-changes;
    if(n<0 || sg.denied || kg.denied || wg.denied || modified<0 || modified>8 ||
        (n==R2_CI_PREPARED_EXT_BUILD_AUDIT && modified!=1) ||
        (n==R2_CI_PREPARED_EXT_BUILD_STAGE && !modified) ||
        (n!=R2_CI_PREPARED_EXT_BUILD_AUDIT && n!=R2_CI_PREPARED_EXT_BUILD_STAGE && modified) ||
        sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(knowledge,NULL) || sqlite3_next_stmt(work,NULL) ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE || sqlite3_txn_state(knowledge,"main")!=SQLITE_TXN_READ ||
        sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE ||
        r2_ci_prepared_current_proof_tx(source,knowledge,&p->manifest,&p->cut_proof,&after) ||
        !r2_ci_prepared_cursor_equal(&before,&after) ||
        r2_ci_prepared_workspace_write_end_tx(p,quota,1,&checked,&proof_next) ||
        !r2_ci_delivery_equal(&initial.delivery,&checked.delivery)) goto done;
    if(modified) {
        if(sqlite3_exec(work,"COMMIT;",NULL,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(work)) goto done;
    }
    status=n;
done:
    if(wi && sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(ki && sqlite3_set_authorizer(knowledge,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(si && sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(work)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(knowledge)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(work_attempted || cleanup) r2_ci_prepared_workspace_write_finish(p,&proof_next,status>=0,cleanup);
    if(cleanup || (status<0 && (!unchanged_cut || r2_ci_prepared_cut_release_versions(&p->cut_proof))))
        r2_ci_prepared_cut_proof_clear(&p->cut_proof);
    /* Cleanup failure is independent of whether the workspace committed. */
    if(cleanup) return R2_CI_PREPARED_EXT_BUILD_RECOVERY_REQUIRED;
    if(status==R2_CI_PREPARED_EXT_BUILD_OFFER) *out=offer;
    return status;
}
#endif
