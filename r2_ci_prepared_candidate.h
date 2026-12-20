#ifndef R2_CI_PREPARED_CANDIDATE_H
#define R2_CI_PREPARED_CANDIDATE_H
#include "r2_ci_prepared_reasoning_work.h"
#include "r2_ci_scheduler_runtime.h"

/* The same finite round selector as the original scheduler. Each
 * maintenance lane owns its own disposable cursor. A blocked candidate
 * does not pin other candidates. No cursor is a durable semantic result. */
typedef enum {
    R2_CI_PREPARED_CANDIDATE_ERROR=-1,R2_CI_PREPARED_CANDIDATE_IDLE=0,
    R2_CI_PREPARED_CANDIDATE_SELECTED,R2_CI_PREPARED_CANDIDATE_CREATED,
    R2_CI_PREPARED_CANDIDATE_EXISTING,R2_CI_PREPARED_CANDIDATE_RETRY,
    R2_CI_PREPARED_CANDIDATE_PENDING,R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED,
    R2_CI_PREPARED_CANDIDATE_YIELDED
} R2CIPreparedCandidateStatus;
typedef struct {
    const R2CIPreparedManifest *m;
    R2CIRecurrentCursor cursor;
    int64_t id;
    int found;
} R2CIPreparedCandidateVisit;
static inline int r2_ci_prepared_candidate_visit_read(sqlite3 *index,void *context)
{
    R2CIPreparedCandidateVisit *c=context;
    if(!r2_ci_prepared_knowledge_bound_tx(index,c->m)) return -1;
    c->found=r2_ci_scheduler_candidate_visit(index,&c->cursor,&c->id);
    return c->found<0?-1:0;
}
static inline R2CIPreparedCandidateStatus r2_ci_prepared_candidate_visit(R2CIPreparedConnections *p,
    R2CIRecurrentCursor *cursor,R2CIYield yield,void *yield_ctx,int64_t *out)
{
    if(!out) return R2_CI_PREPARED_CANDIDATE_ERROR;
    *out=0;
    if(!cursor || !r2_ci_recurrent_cursor_valid(*cursor) || !r2_ci_prepared_aux_connections(p))
        return R2_CI_PREPARED_CANDIDATE_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_CANDIDATE_YIELDED;
    R2CIPreparedConceptStatus cut=r2_ci_prepared_concept_cut(p);
    if(cut!=R2_CI_PREPARED_CONCEPT_PROGRESS) return cut==R2_CI_PREPARED_CONCEPT_PENDING?
        R2_CI_PREPARED_CANDIDATE_PENDING:cut==R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED?
        R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED:R2_CI_PREPARED_CANDIDATE_ERROR;
    R2CIPreparedCandidateVisit c={.m=&p->manifest,.cursor=*cursor};
    int n=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_candidate_visit_read,&c);
    if(n) return n==-2?R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED:R2_CI_PREPARED_CANDIDATE_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_CANDIDATE_YIELDED;
    *cursor=c.cursor;*out=c.id;
    return c.found?R2_CI_PREPARED_CANDIDATE_SELECTED:R2_CI_PREPARED_CANDIDATE_IDLE;
}
static inline int r2_ci_prepared_candidate_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedExtendedBuildGuard *g=context;
    if(r2_ci_prepared_extended_build_read_action(action,first,second)) return SQLITE_OK;
    if(g->work && first && schema && !strcmp(schema,"main")) {
        if(program && !strcmp(first,"ci_extended_review_edge_v1") &&
            ((action==SQLITE_INSERT && !strcmp(program,"ci_extended_review_edge_append")) ||
             (action==SQLITE_DELETE && (!strcmp(program,"ci_extended_review_edge_order") ||
                                        !strcmp(program,"ci_extended_review_edge_delete"))))) return SQLITE_OK;
        if(!program && action==SQLITE_INSERT &&
            (!strcmp(first,"ci_thread") || !strcmp(first,"ci_thread_dep") || !strcmp(first,"ci_concept_checkpoint"))) return SQLITE_OK;
        if(!program && action==SQLITE_DELETE && !strcmp(first,"ci_thread_dep")) return SQLITE_OK;
        if(program && (action==SQLITE_INSERT || action==SQLITE_UPDATE) &&
            !strcmp(program,"ci_concept_checkpoint_audit_i") && !strcmp(first,"ci_extended_audit_epoch")) return SQLITE_OK;
    }
    g->denied=1;return SQLITE_DENY;
}
typedef struct {
    int64_t candidate;
    R2CIThread thread;
    R2CIPreparedCandidateStatus status;
} R2CIPreparedCandidateCreate;
static inline int r2_ci_prepared_candidate_create_tx(R2CIPreparedConnections *p,void *context)
{
    R2CIPreparedCandidateCreate *c=context;
    R2CICoordinator binding=r2_ci_prepared_extended_binding(&p->manifest);
    R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(&p->manifest);
    R2CIConceptReview review={0},check={0};
    int n=r2_ci_concept_review_owned_tx(p->knowledge,c->candidate,&review,
        r2_ci_prepared_knowledge_bound_tx,&p->manifest,&tokens);
    if(n!=1) {c->status=R2_CI_PREPARED_CANDIDATE_RETRY;return n<0?-1:0;}
    sqlite3_int64 changes=sqlite3_total_changes64(p->work);
    R2CIThread thread={0};
    R2CIConceptResult rc=r2_ci_concept_thread_begin_tx(&binding,p->work,&review,&thread);
    if(rc!=R2_CI_CONCEPT_OK) return -1;
    if(r2_ci_concept_review_owned_tx(p->knowledge,c->candidate,&check,
        r2_ci_prepared_knowledge_bound_tx,&p->manifest,&tokens)!=1 || !r2_ci_concept_same(&review,&check)) return -1;
    R2CIConceptContinuation v={0};
    if(r2_ci_concept_continuation_work_tx(&binding,p->work,thread.id,&v)!=1 ||
        !r2_ci_thread_equal(&thread,&v.thread) || v.saved.candidate!=c->candidate) return -1;
    sqlite3_int64 delta=sqlite3_total_changes64(p->work)-changes;
    if(delta!=0 && (delta!=2 || thread.version!=1 || thread.stage || thread.count ||
        thread.state!=R2_CI_THREAD_SUSPENDED || !r2_ci_concept_checkpoint_matches(&v.saved,&review))) return -1;
    c->thread=thread;
    c->status=delta?R2_CI_PREPARED_CANDIDATE_CREATED:R2_CI_PREPARED_CANDIDATE_EXISTING;
    return delta?1:0;
}
static inline R2CIPreparedCandidateStatus r2_ci_prepared_candidate_create(R2CIPreparedConnections *p,
    const size_t quota[5],int64_t candidate,R2CIYield yield,void *yield_ctx,R2CIThread *out)
{
    if(!out) return R2_CI_PREPARED_CANDIDATE_ERROR;
    *out=(R2CIThread){0};
    if(!quota || candidate<=0 || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_CANDIDATE_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_CANDIDATE_YIELDED;
    R2CIPreparedCandidateCreate c={.candidate=candidate,.status=R2_CI_PREPARED_CANDIDATE_RETRY};
    R2CIPreparedReasonWorkStatus n=r2_ci_prepared_reasoning_work_bound(p,quota,r2_ci_prepared_candidate_create_tx,&c,
        r2_ci_prepared_candidate_authorize,1,&c.thread);
    if(n==R2_CI_PREPARED_REASON_WORK_COMMITTED && c.status==R2_CI_PREPARED_CANDIDATE_CREATED) {
        *out=c.thread;return c.status;
    }
    if(n==R2_CI_PREPARED_REASON_WORK_WAIT) {
        if(c.status==R2_CI_PREPARED_CANDIDATE_EXISTING) {*out=c.thread;return c.status;}
        R2CIPreparedConceptStatus cut=r2_ci_prepared_concept_cut(p);
        return cut==R2_CI_PREPARED_CONCEPT_PENDING?R2_CI_PREPARED_CANDIDATE_PENDING:cut==R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED?
        R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED:R2_CI_PREPARED_CANDIDATE_RETRY;
    }
    return n==R2_CI_PREPARED_REASON_WORK_RECOVERY_REQUIRED?R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED:
        R2_CI_PREPARED_CANDIDATE_ERROR;
}
#endif
