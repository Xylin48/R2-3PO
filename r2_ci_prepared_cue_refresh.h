#ifndef R2_CI_PREPARED_CUE_REFRESH_H
#define R2_CI_PREPARED_CUE_REFRESH_H
#include "r2_ci_prepared_discovery.h"
#include "r2_ci_prepared_maintenance.h"
#include "r2_ci_workspace_refresh.h"

/* A cue is an original activation receipt. Observe one exact native
 * owner outside every derived snapshot, then recheck the selected
 * activation and canonical observation. Never replace its checkpoint.
 * Corrected complete Life Log turns use the existing queue admission. */
typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    R2CIRecurrentCursor scan;
    R2CICueRefresh cue;
    R2CIPreparedEvidence witness;
    int check,found,cleanup,receipt;
} R2CIPreparedCueRefresh;
static inline int r2_ci_prepared_cue_refresh_read(sqlite3 *index,void *context)
{
    R2CIPreparedCueRefresh *c=context;R2CIPreparedConnections *p=c->p;
    if(index!=p->knowledge || sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIPreparedAuxBinding aux={0};int n=-1;
    if(r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&aux)) goto done;
    const R2CIWorkspace *w=&aux.workspace;
    if(!c->check) {
        if(!c->scan.through && (r2_ci_scalar(p->work,"SELECT next_id-1 FROM main.ci_workspace_meta WHERE id=1;",&c->scan.through) ||
            c->scan.through<0)) goto done;
        R2CICoordinator b=r2_ci_prepared_extended_binding(&p->manifest);
        c->cue=(R2CICueRefresh){.workspace=w->store,.target=b.target,.workspace_generation=w->generation};
        const R2CIActivation *a=NULL;
        for(size_t i=0;i<w->count;i++) {
            const R2CIActivation *v=&w->items[i];
            if(v->state==R2_CI_ACTIVE && v->id>c->scan.after && v->id<=c->scan.through &&
                (!a || v->id<a->id)) a=v;
        }
        if(a) {c->cue.activation=a->id;c->cue.expected=a->receipt;c->found=1;}
        n=0;goto done;
    }
    if(memcmp(w->store.bytes,c->cue.workspace.bytes,16) || w->generation!=c->cue.workspace_generation) {
        n=1;goto done;
    }
    const R2CIActivation *actual=NULL;
    for(size_t i=0;i<w->count;i++) if(w->items[i].id==c->cue.activation) actual=&w->items[i];
    if(!actual || actual->state!=R2_CI_ACTIVE || !r2_ci_prepared_revision_equal(&actual->receipt,&c->cue.expected)) {
        n=1;goto done;
    }
    int valid=r2_ci_prepared_maint_observed_tx(index,&c->cue.expected.key,&c->witness);
    if(valid!=1) {n=valid<0?-1:1;goto done;}
    c->cue.observed=r2_ci_registry_dependency_tx(index,&c->cue.expected);
    if(c->witness.has_revision) c->cue.latest=c->witness.revision;
    n=0;
done:
    if(r2_ci_prepared_rollback_owned(p->work)) {p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};c->cleanup=1;return -1;}
    return n;
}

static inline R2CIPreparedCandidateStatus r2_ci_prepared_cue_refresh(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIRecurrentCursor *scan,R2CISourceReader read,void *native,
    R2CIYield yield,void *yield_ctx,R2CICueRefresh *out,R2CIPageFault *fault)
{
    if(!out || !fault) return R2_CI_PREPARED_CANDIDATE_ERROR;
    *out=(R2CICueRefresh){0};*fault=(R2CIPageFault){0};
    if(!quota || !scan || !r2_ci_recurrent_cursor_valid(*scan) || !read ||
        !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_CANDIDATE_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_CANDIDATE_YIELDED;
    R2CIPreparedConceptStatus cut=r2_ci_prepared_concept_cut(p);
    if(cut!=R2_CI_PREPARED_CONCEPT_PROGRESS) return cut==R2_CI_PREPARED_CONCEPT_PENDING?
        R2_CI_PREPARED_CANDIDATE_PENDING:cut==R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED?
        R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED:R2_CI_PREPARED_CANDIDATE_ERROR;
    R2CIPreparedCueRefresh c={.p=p,.quota=quota,.scan=*scan};
    int n=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_cue_refresh_read,&c);
    if(n || c.cleanup) return n==-2 || c.cleanup?R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED:R2_CI_PREPARED_CANDIDATE_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_CANDIDATE_YIELDED;
    if(!c.found) {*scan=c.scan;*out=c.cue;return R2_CI_PREPARED_CANDIDATE_IDLE;}
    R2EvidenceScopedPage page={0};
    R2CIPreparedEvidenceStatus rc=r2_ci_prepared_evidence_observe_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        &c.cue.expected.key,read,native,0,&c.witness,&page);
    int revised_turn=rc==R2_CI_PREPARED_EVIDENCE_RECORDED && c.witness.has_revision &&
        c.witness.resolution==R2_CI_RESOLVED && c.witness.revision.key.owner==R2_EVIDENCE_LIFE_LOG &&
        r2_ci_revision_continues(&c.cue.expected,&c.witness.revision) &&
        c.witness.revision.revision>c.cue.expected.revision &&
        page.page.count==1 && page.page.records && r2_ci_turn_valid(page.page.records);
    r2_evidence_scoped_release(&page);
    if(rc!=R2_CI_PREPARED_EVIDENCE_RECORDED) {
        /* Recovery or a changing cut is not a bad cue. A known native
           failure is a local fault only with the original current binding. */
        if(rc==R2_CI_PREPARED_EVIDENCE_ERROR) {
            cut=r2_ci_prepared_concept_cut(p);
            if(cut==R2_CI_PREPARED_CONCEPT_RECOVERY_REQUIRED || !r2_ci_prepared_aux_connections(p))
                return R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED;
            if(cut==R2_CI_PREPARED_CONCEPT_PROGRESS) {
                *scan=c.scan;fault->id=c.cue.activation;
                return R2_CI_PREPARED_CANDIDATE_RETRY;
            }
        }
        return rc==R2_CI_PREPARED_EVIDENCE_PENDING?R2_CI_PREPARED_CANDIDATE_PENDING:
            rc==R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED?R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED:
            rc==R2_CI_PREPARED_EVIDENCE_RETRY?R2_CI_PREPARED_CANDIDATE_RETRY:R2_CI_PREPARED_CANDIDATE_ERROR;
    }
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_CANDIDATE_YIELDED;
    c.check=1;
    n=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_cue_refresh_read,&c);
    if(n || c.cleanup) return n==-2 || c.cleanup?R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED:
        n==1?R2_CI_PREPARED_CANDIDATE_RETRY:R2_CI_PREPARED_CANDIDATE_ERROR;
    if(revised_turn) {
        R2CIPreparedAckResult ack=r2_ci_prepared_turn_enqueue(p,&c.witness.revision,&c.cue.job);
        if(ack!=R2_CI_PREPARED_ACK_COMMITTED || c.cue.job<=0)
            return ack==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || ack==R2_CI_PREPARED_ACK_CLEANUP_FAILED?
                R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED:R2_CI_PREPARED_CANDIDATE_ERROR;
        /* Admission is durable independently of selection. A replacement
           activation must still not escape as a current result. */
        n=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_cue_refresh_read,&c);
        if(n || c.cleanup) return n==-2 || c.cleanup?R2_CI_PREPARED_CANDIDATE_RECOVERY_REQUIRED:
            n==1?R2_CI_PREPARED_CANDIDATE_RETRY:R2_CI_PREPARED_CANDIDATE_ERROR;
    }
    *scan=c.scan;*out=c.cue;return R2_CI_PREPARED_CANDIDATE_SELECTED;
}
#endif
