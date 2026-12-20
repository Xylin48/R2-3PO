#ifndef R2_CI_PREPARED_DISCOVERY_H
#define R2_CI_PREPARED_DISCOVERY_H
#include "r2_ci_prepared_concept_discovery.h"

/* Reuse the existing page types, finite round boundaries, and masks.
 * Discovery neither resumes a thread nor consumes a reminder.
 * Independent role snapshots are owned by the current-cut reader;
 * every result is metadata from one validated cut. */
typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    R2CIRecurrentLane lane;
    R2CIKnowledgeKind kind;
    R2CIRecurrentCursor scan;
    size_t limit;
    int64_t now;
    R2CIRecurrentStep step;
    R2CIPageFault fault;
    int cleanup;
} R2CIPreparedDiscovery;

static inline int r2_ci_prepared_discovery_read(sqlite3 *index,void *context)
{
    R2CIPreparedDiscovery *c=context;R2CIPreparedConnections *p=c->p;
    if(index!=p->knowledge || sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIPreparedAuxBinding aux={0};
    R2CICoordinator b=r2_ci_prepared_extended_binding(&p->manifest);
    int rc=-1;const char *sql=NULL;sqlite3 *owner=p->work;
    const R2EvidenceGeneration *workspace=NULL,*target=NULL;
    int64_t next=0;size_t count=0;int more=0;
    if(r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&aux)) goto done;
    switch(c->lane) {
    case R2_CI_RECURRENT_ATTENTION:sql="SELECT coalesce(max(id),0) FROM main.ci_thread;";break;
    case R2_CI_RECURRENT_PROSPECTIVE:sql="SELECT coalesce(max(id),0) FROM main.ci_trigger;";break;
    case R2_CI_RECURRENT_KNOWLEDGE:
        owner=index;
        sql=c->kind==R2_CI_KNOWLEDGE_HYPOTHESIS?
            "SELECT coalesce(max(id),0) FROM main.ci_candidate;":
            "SELECT coalesce(max(edge_ref),0) FROM main.ci_relation;";break;
    default:goto done;
    }
    if(!c->scan.through && (r2_ci_scalar(owner,sql,&c->scan.through) || c->scan.through<0)) goto done;
    int n=-1;
    if(c->lane==R2_CI_RECURRENT_ATTENTION) {
        R2CIAttentionPage *v=&c->step.page.attention;
        n=r2_ci_attention_page_owned_tx(p->work,index,c->scan.after,c->scan.through,c->limit,v,&c->fault,
            r2_ci_prepared_knowledge_bound_tx,&p->manifest,&b.target);
        workspace=&v->workspace;target=&v->target;next=v->next_after;count=v->count;more=v->has_more;
    } else if(c->lane==R2_CI_RECURRENT_PROSPECTIVE) {
        R2CITriggerPage *v=&c->step.page.prospective;
        n=r2_ci_trigger_page_owned_tx(p->work,index,0,NULL,c->now,c->scan.after,c->scan.through,c->limit,v,&c->fault,
            r2_ci_prepared_knowledge_bound_tx,&p->manifest,&b.target);
        workspace=&v->workspace;target=&v->target;next=v->next_after;count=v->count;more=v->has_more;
    } else {
        R2CIKnowledgePage *v=&c->step.page.knowledge;
        n=r2_ci_knowledge_page_owned_tx(p->work,index,c->kind,c->scan.after,c->scan.through,c->limit,v,&c->fault,
            r2_ci_prepared_knowledge_bound_tx,&p->manifest,&b.target,&b.journal);
        if(!n && v->kind!=c->kind) goto done;
        workspace=&v->workspace;target=&v->target;next=v->next_after;count=v->count;more=v->has_more;
    }
    if(n) {
        if(c->fault.id>c->scan.after && c->fault.id<=c->scan.through && c->fault.before<c->limit) rc=1;
        goto done;
    }
    if(!r2_ci_recurrent_page_valid(&b,workspace,target,c->scan,next,count,c->limit,more)) goto done;
    c->step.lane=c->lane;c->step.knowledge_kind=c->lane==R2_CI_RECURRENT_KNOWLEDGE?c->kind:0;
    c->step.status=count?R2_CI_RECURRENT_PROGRESS:R2_CI_RECURRENT_IDLE;
    rc=0;
done:
    if(r2_ci_prepared_rollback_owned(p->work)) {p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};c->cleanup=1;return -1;}
    return rc;
}

/* This adapter captures but does not advance the round. The original
 * recurrent discovery_advance/fault policy determines the next visit.
 * A global failure or foreground yield cannot silently skip a record. */
static inline R2CIPreparedCandidateStatus r2_ci_prepared_discover(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIRecurrentLane lane,R2CIKnowledgeKind kind,
    R2CIRecurrentCursor *scan,int64_t now,size_t limit,R2CIYield yield,void *yield_ctx,
    R2CIRecurrentStep *out,R2CIPageFault *fault)
{
    if(!out || !fault) return R2_CI_PREPARED_CANDIDATE_ERROR;
    *out=(R2CIRecurrentStep){0};*fault=(R2CIPageFault){0};
    if(!quota || !scan || !r2_ci_recurrent_cursor_valid(*scan) || now<0 || !limit ||
        limit>R2_CI_THREAD_PAGE_MAX || limit>R2_CI_TRIGGER_PAGE_MAX ||
        (lane!=R2_CI_RECURRENT_ATTENTION && lane!=R2_CI_RECURRENT_PROSPECTIVE && lane!=R2_CI_RECURRENT_KNOWLEDGE) ||
        (lane==R2_CI_RECURRENT_KNOWLEDGE?(kind<1 || kind>2):kind!=0) ||
        !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_CANDIDATE_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_CANDIDATE_YIELDED;
    R2CIPreparedConceptStatus cut=r2_ci_prepared_concept_cut(p);
    if(cut!=R2_CI_PREPARED_CONCEPT_PROGRESS) return cut==R2_CI_PREPARED_CONCEPT_PENDING?
        R2_CI_PREPARED_CANDIDATE_PENDING:cut==R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED?
        R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED:R2_CI_PREPARED_CANDIDATE_ERROR;
    R2CIPreparedDiscovery c={.p=p,.quota=quota,.lane=lane,.kind=kind,.scan=*scan,.limit=limit,.now=now};
    int rc=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_discovery_read,&c);
    if(rc==-2 || c.cleanup) return R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED;
    if(rc<0) return R2_CI_PREPARED_CANDIDATE_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_CANDIDATE_YIELDED;
    *scan=c.scan;
    if(rc==1) {*fault=c.fault;return R2_CI_PREPARED_CANDIDATE_RETRY;}
    *out=c.step;
    return c.step.status==R2_CI_RECURRENT_PROGRESS?R2_CI_PREPARED_CANDIDATE_SELECTED:R2_CI_PREPARED_CANDIDATE_IDLE;
}
#endif
