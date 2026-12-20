#ifndef R2_CI_PREPARED_EXTENDED_FRESH_H
#define R2_CI_PREPARED_EXTENDED_FRESH_H
#include "r2_ci_prepared_extended_transfer.h"
#include "r2_ci_prepared_read.h"

/* Disposable flight state: only the original chain, epochs and position.
 * A native payload never survives an opportunity. The observed source
 * frame is selected again under the current cut before any disposition. */
typedef enum {
    R2_CI_PREPARED_EXT_FRESH_ERROR=-1,R2_CI_PREPARED_EXT_FRESH_WAIT=0,
    R2_CI_PREPARED_EXT_FRESH_ADVANCED,R2_CI_PREPARED_EXT_FRESH_READY,
    R2_CI_PREPARED_EXT_FRESH_OBSOLETE,R2_CI_PREPARED_EXT_FRESH_APPLIED,
    R2_CI_PREPARED_EXT_FRESH_YIELDED,R2_CI_PREPARED_EXT_FRESH_RECOVERY_REQUIRED
} R2CIPreparedExtendedFreshStatus;
typedef struct {
    R2CIExtendedFreshness fresh;
    R2CIExtendedStage stage;
    R2CIExtendedFrame frame;
    int64_t position;
} R2CIPreparedExtendedFrameSelection;
static inline int r2_ci_prepared_extended_epochs_tx(sqlite3 *knowledge,
    const R2CIExtendedPending *p,const R2CIExtendedStage *stage,R2CIExtendedFreshness *out)
{
    *out=(R2CIExtendedFreshness){.stage_names=R2_CI_STAGE_NAMES_LEGACY,.receipt=p->receipt};
    memcpy(out->operation,p->operation,32);memcpy(out->chain,p->operation,32);
    return r2_ci_audit_epoch_named(knowledge,R2_CI_STAGE_NAMES_LEGACY,
            stage->header.assessment.session.candidate,&out->candidate_epoch) ||
        r2_ci_audit_epoch_named(knowledge,R2_CI_STAGE_NAMES_LEGACY,0,&out->identity_epoch) ||
        r2_ci_extended_observation_epoch(knowledge,p->offer.manifest,&out->delivery_epoch) ||
        r2_ci_stage_epoch_named(knowledge,R2_CI_STAGE_NAMES_LEGACY,p->offer.manifest,&out->stage_epoch)?-1:0;
}
static inline int r2_ci_prepared_extended_epochs_same(const R2CIExtendedFreshness *a,const R2CIExtendedFreshness *b)
{
    return a->receipt==b->receipt && a->stage_names==b->stage_names &&
        !memcmp(a->operation,b->operation,32) && a->candidate_epoch==b->candidate_epoch &&
        a->identity_epoch==b->identity_epoch && a->delivery_epoch==b->delivery_epoch &&
        a->stage_epoch==b->stage_epoch;
}
/* 1 independently verified exact destination, 0 not ready, -1 error. */
static inline int r2_ci_prepared_extended_verified_tx(sqlite3 *knowledge,const R2CIExtendedPending *p,
    const R2CIExtendedStage *source,R2CIExtendedStage *dest)
{
    int n=r2_ci_stage_load_named(knowledge,R2_CI_STAGE_NAMES_LEGACY,p->offer.manifest,dest);
    if(n!=1) return n;
    if(dest->position<source->position && !dest->sealed) return 0;
    if(dest->position!=source->position || !dest->sealed || memcmp(dest->seal,p->offer.seal,32)) return -1;
    int64_t checked=0;int verified=0;R2CIExtendedManifestCursor cursor={0};
    if(r2_ci_stage_verified_cursor_named(knowledge,R2_CI_STAGE_NAMES_LEGACY,dest,&checked,&cursor,&verified) ||
        r2_ci_stage_extent_named(knowledge,R2_CI_STAGE_NAMES_LEGACY,dest)) return -1;
    return verified && checked==dest->position?1:0;
}
/* Revalidate the actual original work receipt, not only the supplied
 * operation hash. Caller already owns the source and knowledge cut. */
static inline int r2_ci_prepared_extended_select_tx(sqlite3 *work,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,const R2CIExtendedPending *pending,const R2CIExtendedFreshness *fresh,
    R2CIPreparedExtendedFrameSelection *out)
{
    *out=(R2CIPreparedExtendedFrameSelection){0};
    R2CIExtendedPending actual={0};R2CIExtendedStage source={0};
    R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    if(r2_ci_prepared_extended_read_tx(work,m,pending->receipt,&actual,&source,&state)!=1 ||
        state!=R2_CI_KINTENT_PENDING || !r2_ci_prepared_extended_same(pending,&actual)) return -1;
    int n=r2_ci_prepared_extended_verified_tx(knowledge,&actual,&source,&out->stage);
    if(n!=1) return n;
    if(r2_ci_prepared_extended_epochs_tx(knowledge,&actual,&out->stage,&out->fresh)) return -1;
    if(r2_ci_prepared_extended_epochs_same(&out->fresh,fresh)) {
        if(fresh->position<0 || fresh->position>out->stage.position ||
            fresh->sources<0 || fresh->sources>out->stage.header.sources ||
            fresh->sources>fresh->position) return -1;
        out->fresh=*fresh;
    }
    if(out->fresh.position==out->stage.position) return 1;
    out->position=out->fresh.position+1;
    if(r2_ci_stage_read_named(knowledge,R2_CI_STAGE_NAMES_LEGACY,pending->offer.manifest,
        out->position,&out->frame)!=1) return -1;
    return 1;
}
typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    const R2CIExtendedPending *pending;
    const R2CIExtendedFreshness *fresh;
    R2CIPreparedExtendedFrameSelection selection;
    int cleanup;
} R2CIPreparedExtendedSelect;
static inline int r2_ci_prepared_extended_select_callback(sqlite3 *knowledge,void *context)
{
    R2CIPreparedExtendedSelect *c=context;R2CIPreparedConnections *p=c->p;
    R2CIPreparedAuxBinding binding={0};
    if(sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=-1;
    if(!r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&binding))
        n=r2_ci_prepared_extended_select_tx(p->work,knowledge,&p->manifest,c->pending,c->fresh,&c->selection);
    if(r2_ci_prepared_rollback_owned(p->work)) {p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};c->cleanup=1;return -1;}
    return n==1?0:n==0?1:-1;
}
/* Bind an observation to an exact immutable source frame. An unavailable
 * native owner is not a negative observation. A sensory mirror never
 * supplies a user's utterance. */
typedef struct {
    R2CIPreparedEvidence evidence;
    int invalid_input;
} R2CIPreparedExtendedObservation;
static inline int r2_ci_prepared_extended_observation_tx(sqlite3 *knowledge,
    const R2CIRevision *retained,const R2CIPreparedExtendedObservation *observation)
{
    const R2CIPreparedEvidence *v=&observation->evidence;
    if(v->owner.owner!=retained->key.owner || v->owner.status!=R2_CI_RESOLVED || v->ref) return -1;
    if(v->resolution==R2_CI_GENERATION_CHANGED && !v->has_revision) {
        if(observation->invalid_input || !memcmp(v->owner.last_generation.bytes,retained->key.generation.bytes,16)) return -1;
    } else {
        if(!v->has_revision || !r2_evidence_key_equal(&v->revision.key,&retained->key) ||
            v->revision.observation<retained->observation || v->revision.revision<retained->revision ||
            v->revision.status!=v->resolution || memcmp(v->owner.last_generation.bytes,retained->key.generation.bytes,16)) return -1;
        if(v->resolution==R2_CI_RESOLVED && !observation->invalid_input &&
            r2_ci_revision_matches(retained,&v->revision))
            return r2_ci_registry_dependency_tx(knowledge,&v->revision)==R2_CI_RESOLVED?1:0;
        if(v->resolution!=R2_CI_RESOLVED && v->resolution!=R2_CI_MISSING && v->resolution!=R2_CI_GENERATION_CHANGED) return -1;
        if(observation->invalid_input && v->resolution!=R2_CI_RESOLVED) return -1;
    }
    R2CIRegistryOwner owner={0};int n=r2_ci_registry_read_tx(knowledge,retained->key.owner,&owner);
    if(n<0) return -1;
    if(n!=1 || !r2_ci_prepared_owner_equal(&owner,&v->owner)) return 0;
    if(v->has_revision) {
        R2CIRevision latest={0};n=r2_ci_revision_read_tx(knowledge,&retained->key,&latest);
        if(n<0) return -1;
        if(n!=1 || !r2_ci_prepared_revision_equal(&latest,&v->revision)) return 0;
    }
    return 2; /* exact still-current negative observation */
}
static inline R2CIPreparedExtendedFreshStatus r2_ci_prepared_extended_observe(R2CIPreparedConnections *p,
    const R2CIExtendedFrame *frame,R2CISourceReader read,void *native,R2CIPreparedExtendedObservation *out)
{
    *out=(R2CIPreparedExtendedObservation){0};
    if(frame->kind!=R2_CI_MANIFEST_SOURCE || !read || !r2_ci_prepared_aux_connections(p))
        return R2_CI_PREPARED_EXT_FRESH_ERROR;
    const R2CIRevision *r=&frame->data.source.observed;R2EvidenceScopedPage page={0};
    R2CIPreparedEvidenceStatus rc=r2_ci_prepared_evidence_observe_proof_using(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        &r->key,read,native,0,1,&out->evidence,&page);
    const R2CIPreparedEvidence *v=&out->evidence;int malformed=0;
    if(rc==R2_CI_PREPARED_EVIDENCE_RECORDED && v->resolution==R2_CI_RESOLVED &&
        v->has_revision && r2_ci_revision_matches(r,&v->revision)) {
        if(page.page.count!=1) malformed=1;
        else if(r->key.owner==R2_EVIDENCE_LIFE_LOG)
            out->invalid_input=!r2_ci_reasoning_admissible_user(r2_ci_reasoning_user(page.page.records));
    }
    r2_evidence_scoped_release(&page);
    if(rc==R2_CI_PREPARED_EVIDENCE_ERROR || malformed ||
        (rc==R2_CI_PREPARED_EVIDENCE_RECORDED && v->resolution==R2_CI_INVALID))
        return R2_CI_PREPARED_EXT_FRESH_ERROR;
    if(rc==R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED) return R2_CI_PREPARED_EXT_FRESH_RECOVERY_REQUIRED;
    if(rc!=R2_CI_PREPARED_EVIDENCE_RECORDED ||
        (v->resolution!=R2_CI_RESOLVED && v->resolution!=R2_CI_MISSING && v->resolution!=R2_CI_GENERATION_CHANGED) ||
        (v->has_revision && (v->revision.observation<r->observation || v->revision.revision<r->revision)))
        return R2_CI_PREPARED_EXT_FRESH_WAIT;
    return R2_CI_PREPARED_EXT_FRESH_ADVANCED;
}
#endif
