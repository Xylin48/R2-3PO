#ifndef R2_CI_PREPARED_CUE_REPAIR_CORE_H
#define R2_CI_PREPARED_CUE_REPAIR_CORE_H
#include "r2_ci_prepared_aux_binding.h"
#include "r2_ci_prepared_evidence.h"
#include "r2_ci_prepared_write.h"
#include "r2_ci_prepared_read.h"
#include "r2_ci_cue_reconcile.h"
#include "r2_ci_formation_result.h"

/* Discover one missing historical source reference from the original
 * bounded event/receipt reader at a current cut. Do not advance either
 * cue cursor here, or infer a historical content revision from a key. */
typedef struct {
    const R2CIPreparedManifest *manifest;
    int64_t candidate;
    R2CICueEvent event;
} R2CIPreparedCueMissing;
static inline int r2_ci_prepared_cue_missing_tx(sqlite3 *knowledge,void *context)
{
    R2CIPreparedCueMissing *c=context;
    R2EvidenceKey endpoints[2]={0};int64_t after=0,through=0,next=0;
    R2CICueEvent events[R2_CI_CUE_RECONCILE_BATCH]={0};size_t n=0;
    if(!r2_ci_prepared_knowledge_bound_tx(knowledge,c->manifest) ||
        r2_ci_cue_candidate_tx(knowledge,c->candidate,endpoints,&after)!=1 ||
        r2_ci_scalar(knowledge,"SELECT COALESCE(max(id),0) FROM main.ci_cue_event;",&through) ||
        r2_ci_cue_events_page_tx(knowledge,endpoints,after,through,R2_CI_CUE_RECONCILE_BATCH,events,&n,&next)) return -1;
    for(size_t i=0;i<n;i++) {
        int64_t ref=0;
        /* Anchor must already be a valid candidate endpoint. */
        if(r2_ci_ref_read_tx(knowledge,&events[i].anchor,&ref)!=1) return -1;
        int found=r2_ci_ref_read_tx(knowledge,&events[i].source,&ref);
        if(found<0) return -1;
        if(!found) {c->event=events[i];return 0;}
    }
    return 1;
}
typedef enum {
    R2_CI_PREPARED_CUE_REPAIR_ERROR=-1,R2_CI_PREPARED_CUE_REPAIR_IDLE=0,
    R2_CI_PREPARED_CUE_REPAIR_RECORDED,R2_CI_PREPARED_CUE_REPAIR_UNRESOLVED,
    R2_CI_PREPARED_CUE_REPAIR_WAIT,R2_CI_PREPARED_CUE_REPAIR_YIELDED,
    R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED,R2_CI_PREPARED_CUE_REPAIR_RETAINED
} R2CIPreparedCueRepairStatus;
typedef struct {R2CICueEvent event;R2CIResolution resolution;int64_t ref;} R2CIPreparedCueRepair;
/* An old formation receipt authorizes discovery of its source key, not
 * a fabricated ref or a new fact. Resolve the exact generation and row
 * through the original native reader, capture the authoritative ref and
 * confirm its projection. Materialization is a later fair visit. */
static inline R2CIPreparedCueRepairStatus r2_ci_prepared_cue_repair_one(R2CIPreparedConnections *p,int64_t candidate,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,R2CIPreparedCueRepair *out)
{
    if(!out) return R2_CI_PREPARED_CUE_REPAIR_ERROR;
    *out=(R2CIPreparedCueRepair){0};
    if(candidate<=0 || !read || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_CUE_REPAIR_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_CUE_REPAIR_YIELDED;
    R2CIPreparedOpenState state=r2_ci_prepared_connections_state(p);
    if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_aux_connections(p)?
        R2_CI_PREPARED_CUE_REPAIR_ERROR:R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED;
    if(state!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_CUE_REPAIR_WAIT;
    R2CIPreparedCueMissing missing={.manifest=&p->manifest,.candidate=candidate};
    int found=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_cue_missing_tx,&missing);
    if(found==-2) return R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED;
    if(found<0) return R2_CI_PREPARED_CUE_REPAIR_ERROR;
    if(found) return R2_CI_PREPARED_CUE_REPAIR_IDLE;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_CUE_REPAIR_YIELDED;
    R2CIPreparedEvidence evidence={0};R2EvidenceScopedPage page={0};
    R2CIPreparedEvidenceStatus observed=r2_ci_prepared_evidence_observe_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        &missing.event.source,read,context,1,&evidence,&page);
    r2_evidence_scoped_release(&page);
    if(observed==R2_CI_PREPARED_EVIDENCE_ERROR) return R2_CI_PREPARED_CUE_REPAIR_ERROR;
    if(observed==R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED) return R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED;
    if(observed!=R2_CI_PREPARED_EVIDENCE_RECORDED) return R2_CI_PREPARED_CUE_REPAIR_WAIT;
    out->event=missing.event;out->resolution=evidence.resolution;out->ref=evidence.ref;
    return evidence.resolution==R2_CI_RESOLVED && evidence.ref>0?R2_CI_PREPARED_CUE_REPAIR_RECORDED:R2_CI_PREPARED_CUE_REPAIR_UNRESOLVED;
}

/* A canonical ref is only an identity. A verified historical formation
 * receipt establishes that identity even when its original native payload
 * is no longer available. Preserve the current unresolved observation;
 * never use the historical digest as a fresh revision or a supplied slot. */
typedef struct {
    const R2CIPreparedManifest *manifest;
    sqlite3 *knowledge;
    int64_t candidate,ref;
    R2CICueEvent event;
    int retry;
} R2CIPreparedCueRetain;
static inline int r2_ci_prepared_cue_event_same(const R2CICueEvent *a,const R2CICueEvent *b)
{
    return a->id==b->id && a->offer==b->offer && !memcmp(a->queue.bytes,b->queue.bytes,16) &&
        r2_evidence_key_equal(&a->anchor,&b->anchor) && r2_evidence_key_equal(&a->source,&b->source);
}
static inline int r2_ci_prepared_cue_historical_receipt_tx(sqlite3 *knowledge,const R2CIPreparedManifest *m,
    const R2CICueEvent *e)
{
    if(!r2_evidence_key_valid(&e->anchor) || !r2_evidence_key_valid(&e->source) ||
        e->anchor.owner!=R2_EVIDENCE_LIFE_LOG || e->source.owner!=R2_EVIDENCE_LIFE_LOG ||
        memcmp(e->anchor.generation.bytes,e->source.generation.bytes,16)) return -1;
    R2EvidenceGeneration target={0};
    memcpy(target.bytes,m->token[R2_CI_PREPARED_TARGET_TOKEN],16);
    R2CIFormationOffer offer={.queue=e->queue,.target=target,.generation=e->source.generation,
        .id=e->offer,.prior=e->anchor.id,.turn=e->source.id,.state=R2_CI_FORM_DECIDED};
    R2CIFormationResult receipt={0};
    /* This checks the original stored receipt by queue and offer, not
       the current queue's potentially unrelated numeric offer ID. */
    return r2_ci_formation_result_read_owned_tx(knowledge,&offer,r2_ci_prepared_knowledge_bound_tx,m,&target,&receipt)==1?0:-1;
}
/* The source writer owns both roles and has already authenticated the
 * current cut. Its target authorizer permits only reads during staging.
 * Recheck the same selected missing event before allocating its identity. */
static inline int r2_ci_prepared_cue_retain_write(R2CIPreparedSourceWriter *writer,void *context)
{
    R2CIPreparedCueRetain *c=context;
    R2CIPreparedCueMissing now={.manifest=c->manifest,.candidate=c->candidate};
    int n=r2_ci_prepared_cue_missing_tx(c->knowledge,&now);
    if(n<0) return -1;
    if(n || !r2_ci_prepared_cue_event_same(&now.event,&c->event)) {
        c->retry=1;return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;
    }
    if(r2_ci_prepared_cue_historical_receipt_tx(c->knowledge,c->manifest,&c->event)) return -1;
    int64_t prior=0;
    /* Current-cut equality implies the source key is absent as well. */
    if(r2_ci_ref_read_tx(writer->db,&c->event.source,&prior)!=0) return -1;
    r2_ci_prepared_source_witness_begin(writer);
    R2CIPreparedRow key={.entity=0};R2CIPreparedSourceDelta delta={0};
    key.cell[0]=(R2CIPreparedCell){.type=SQLITE_INTEGER,.number=0};
    r2_ci_prepared_source_witness_before(writer,&key,1,&delta);
    if(r2_ci_ref(writer->db,&c->event.source,&c->ref) || c->ref<=0) return -1;
    key.cell[0].number=c->ref;
    r2_ci_prepared_source_witness_after(writer,&key,1,&delta);
    return 0;
}
static inline int r2_ci_prepared_cue_retained_read(sqlite3 *knowledge,void *context)
{
    R2CIPreparedCueRetain *c=context;int64_t ref=0;
    return r2_ci_prepared_cue_historical_receipt_tx(knowledge,c->manifest,&c->event) ||
        r2_ci_ref_read_tx(knowledge,&c->event.source,&ref)!=1 || ref!=c->ref?-1:0;
}
/* Cooperative consumers must not let an old unavailable comparison
 * starve later events for this candidate. After the ordinary exact
 * observation, retain only the proven historical key. The later cue
 * inventory visit may materialize the retrieval identity, not evidence;
 * comparison reasoning still requires a fresh resolved native receipt.
 * Preserve the lower-level repair_one contract for standalone callers.
 * At most one additional single-ref group, with independent projection
 * and ACK; no extra native read, no cursor change and no new schema. */
static inline R2CIPreparedCueRepairStatus r2_ci_prepared_cue_repair_visit(R2CIPreparedConnections *p,int64_t candidate,
    R2CISourceReader read,void *context,int (*yield)(void *),void *yield_context,R2CIPreparedCueRepair *out)
{
    R2CIPreparedCueRepairStatus status=r2_ci_prepared_cue_repair_one(p,candidate,read,context,yield,yield_context,out);
    if(status!=R2_CI_PREPARED_CUE_REPAIR_UNRESOLVED) return status;
    /* Invalid observations are not a normal missing-source disposition. */
    if(out->resolution!=R2_CI_MISSING && out->resolution!=R2_CI_UNENROLLED &&
        out->resolution!=R2_CI_GENERATION_CHANGED && out->resolution!=R2_CI_UNAVAILABLE) return status;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_CUE_REPAIR_YIELDED;
    R2CIPreparedCueRetain c={.manifest=&p->manifest,.knowledge=p->knowledge,.candidate=candidate,.event=out->event};
    R2CIPreparedGroup group={0},projected={0},acked={0};
    R2CIPreparedSourceResult written=r2_ci_prepared_write_source_proof(p->episodic,p->knowledge,&p->manifest,
        &p->cut_proof,r2_ci_prepared_cue_retain_write,&c,&group);
    if(written==R2_CI_PREPARED_SOURCE_COMMITTED_RELEASE_FAILED || written==R2_CI_PREPARED_SOURCE_CLEANUP_FAILED)
        return R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED;
    if(written!=R2_CI_PREPARED_SOURCE_COMMITTED)
        return c.retry?R2_CI_PREPARED_CUE_REPAIR_WAIT:R2_CI_PREPARED_CUE_REPAIR_ERROR;
    R2CIPreparedDeliveryResult publication=r2_ci_prepared_project_next_proof(p->episodic,p->knowledge,
        &p->manifest,&p->cut_proof,&projected);
    if((publication!=R2_CI_PREPARED_DELIVERY_APPLIED && publication!=R2_CI_PREPARED_DELIVERY_REPLAY) ||
        !r2_ci_prepared_group_equal(&group,&projected) ||
        r2_ci_prepared_ack_next_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,&acked)!=R2_CI_PREPARED_DELIVERY_ACKED ||
        !r2_ci_prepared_group_equal(&group,&acked) ||
        r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_cue_retained_read,&c))
        return R2_CI_PREPARED_CUE_REPAIR_RECOVERY_REQUIRED;
    out->ref=c.ref;return R2_CI_PREPARED_CUE_REPAIR_RETAINED;
}
#endif
