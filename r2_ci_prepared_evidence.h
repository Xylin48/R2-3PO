#ifndef R2_CI_PREPARED_EVIDENCE_H
#define R2_CI_PREPARED_EVIDENCE_H
#include "r2_ci_prepared_open.h"
#include "r2_ci_registry.h"

/* Existing registry/revision semantics over the explicit split placement.
 * These predicates bind a role, not a current cut. The transaction owner
 * checks freshness independently. No native reader may hold either lock. */
static inline int r2_ci_prepared_episodic_bound_tx(sqlite3 *db,const void *expected)
{
    R2CIPreparedCursor cursor={0};
    return !r2_ci_prepared_role_identity_tx(db,expected,R2_CI_PREPARED_EPISODIC,&cursor);
}
static inline int r2_ci_prepared_knowledge_bound_tx(sqlite3 *db,const void *expected)
{
    R2CIPreparedCursor cursor={0};
    return !r2_ci_prepared_role_identity_tx(db,expected,R2_CI_PREPARED_KNOWLEDGE,&cursor);
}
typedef enum {
    R2_CI_PREPARED_EVIDENCE_ERROR=-1,
    R2_CI_PREPARED_EVIDENCE_RECORDED=0,
    R2_CI_PREPARED_EVIDENCE_RETRY=1,
    R2_CI_PREPARED_EVIDENCE_PENDING=2,
    R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED=3
} R2CIPreparedEvidenceStatus;
typedef struct {
    R2CIRegistryOwner owner;
    R2CIRevision revision;
    R2CIResolution resolution;
    int has_revision;
    int64_t ref;
} R2CIPreparedEvidence;
typedef struct {
    const R2CIPreparedManifest *manifest;
    R2CIRegistryPlan registry;
    R2CIRevisionPlan revision;
    int has_revision,allocate_ref,apply_status;
    R2CIPreparedEvidence result;
} R2CIPreparedEvidencePlan;

static inline int r2_ci_prepared_owner_equal(const R2CIRegistryOwner *a,const R2CIRegistryOwner *b)
{
    return a->owner==b->owner && a->observation==b->observation && a->status==b->status &&
        !memcmp(a->last_generation.bytes,b->last_generation.bytes,16);
}
static inline int r2_ci_prepared_revision_equal(const R2CIRevision *a,const R2CIRevision *b)
{
    return r2_evidence_key_equal(&a->key,&b->key) && a->observation==b->observation && a->revision==b->revision &&
        a->status==b->status && a->known==b->known && !memcmp(a->digest,b->digest,sizeof(a->digest));
}
/* Only already observed plans are applied here. A stale competing plan
 * aborts the entire group, including the preceding registry write. */
static inline int r2_ci_prepared_evidence_apply(R2CIPreparedSourceWriter *writer,void *context)
{
    R2CIPreparedEvidencePlan *p=context;sqlite3 *db=writer->db;
    R2CIPreparedEvidence v={0};p->apply_status=-1;
    if(!r2_ci_prepared_source_writer_matches(writer,p->manifest)) return -1;
    r2_ci_prepared_source_witness_begin(writer);
    R2CIPreparedRow key={.entity=1};
    key.cell[0]=(R2CIPreparedCell){.type=SQLITE_INTEGER,.number=p->registry.next.owner};
    R2CIPreparedSourceDelta delta={0};
    r2_ci_prepared_source_witness_before(writer,&key,0,&delta);
    int rc=r2_ci_registry_apply_tx(db,&p->registry,r2_ci_prepared_source_writer_bound_tx,writer,NULL,NULL,&v.owner);
    if(rc) {p->apply_status=rc;return rc==1?R2_CI_PREPARED_WRITE_CALLBACK_RETRY:rc;}
    r2_ci_prepared_source_witness_after(writer,&key,1,&delta);
    v.resolution=v.owner.status;
    if(p->has_revision) {
        key=(R2CIPreparedRow){.entity=2};
        key.cell[0]=(R2CIPreparedCell){.type=SQLITE_BLOB,.n=16};
        memcpy(key.cell[0].bytes,p->revision.next.key.generation.bytes,16);
        key.cell[1]=(R2CIPreparedCell){.type=SQLITE_INTEGER,.number=p->revision.next.key.owner};
        key.cell[2]=(R2CIPreparedCell){.type=SQLITE_INTEGER,.number=p->revision.next.key.id};
        r2_ci_prepared_source_witness_before(writer,&key,0,&delta);
        rc=r2_ci_revision_apply_tx(db,&p->revision,r2_ci_prepared_source_writer_bound_tx,writer,NULL,NULL,&v.revision);
        if(rc) {p->apply_status=rc;return rc==1?R2_CI_PREPARED_WRITE_CALLBACK_RETRY:rc;}
        r2_ci_prepared_source_witness_after(writer,&key,1,&delta);
        v.has_revision=1;v.resolution=v.revision.status;
        if(v.resolution==R2_CI_RESOLVED) {
            if(r2_ci_registry_dependency_tx(db,&v.revision)!=R2_CI_RESOLVED) return -1;
            if(p->allocate_ref) {
                int64_t prior=0;int found=-1;
                if(writer->bounded) found=r2_ci_ref_read_tx(db,&v.revision.key,&prior);
                if(found<0) writer->bounded=0;
                key=(R2CIPreparedRow){.entity=0};
                key.cell[0]=(R2CIPreparedCell){.type=SQLITE_INTEGER,.number=prior};
                r2_ci_prepared_source_witness_before(writer,&key,found==0,&delta);
                if(r2_ci_ref(db,&v.revision.key,&v.ref)) return -1;
                if(found==1 && prior!=v.ref) writer->bounded=0;
                key.cell[0].number=v.ref;
                r2_ci_prepared_source_witness_after(writer,&key,found==0,&delta);
            }
        }
    } else if(v.resolution==R2_CI_RESOLVED) v.resolution=R2_CI_GENERATION_CHANGED;
    p->result=v;p->apply_status=0;return 0;
}
static inline int r2_ci_prepared_group_equal(const R2CIPreparedGroup *a,const R2CIPreparedGroup *b)
{return a->first==b->first && a->last==b->last && !memcmp(a->digest,b->digest,32);}
/* One bounded recovery unit: publication OR independent source ACK.
 * An already current placement is idle; a stale in-memory open state is
 * never authority. Caller may yield between units. */
static inline R2CIPreparedDeliveryResult r2_ci_prepared_recover_one_proof(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedGroup *out)
{
    if(!out) return R2_CI_PREPARED_DELIVERY_FAILED;
    *out=(R2CIPreparedGroup){0};
    R2CIPreparedOpenState state=r2_ci_prepared_open_state_proof_checked(source,target,m,0,proof);
    if(state==R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_DELIVERY_IDLE;
    if(state==R2_CI_PREPARED_OPEN_PENDING) return r2_ci_prepared_project_next_proof(source,target,m,proof,out);
    if(state==R2_CI_PREPARED_OPEN_REPLAY) return r2_ci_prepared_ack_next_proof(source,target,m,proof,out);
    return R2_CI_PREPARED_DELIVERY_FAILED;
}
static inline R2CIPreparedDeliveryResult r2_ci_prepared_recover_one(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedGroup *out)
{return r2_ci_prepared_recover_one_proof(source,target,m,NULL,out);}
/* Verify the exact published receipt under the current-cut fence before
 * releasing any inference payload. Unavailability and generation change
 * are observations, not permission to erase a previous content revision. */
static inline int r2_ci_prepared_evidence_confirm_proof(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,const R2CIPreparedGroup *g,const R2CIPreparedEvidence *v)
{
    if(!m || !g || !v || !r2_ci_prepared_delivery_connections(source,target) ||
        sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIPreparedCursor cut={0};R2CIRegistryOwner owner={0};R2CIRevision revision={0};int64_t ref=0;
    int ok=sqlite3_exec(target,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK &&
        !r2_ci_prepared_current_proof_tx(source,target,m,proof,&cut) && r2_ci_prepared_cursor_group(&cut,g) &&
        r2_ci_registry_read_tx(target,v->owner.owner,&owner)==1 && r2_ci_prepared_owner_equal(&owner,&v->owner);
    if(ok && v->has_revision) ok=r2_ci_revision_read_tx(target,&v->revision.key,&revision)==1 &&
        r2_ci_prepared_revision_equal(&revision,&v->revision);
    if(ok && v->ref) ok=r2_ci_ref_read_tx(target,&v->revision.key,&ref)==1 && ref==v->ref;
    if(ok && v->resolution==R2_CI_RESOLVED) ok=v->has_revision &&
        r2_ci_registry_dependency_read_tx(target,&v->revision,&owner,&revision)==R2_CI_RESOLVED;
    int a=r2_ci_prepared_rollback_owned(target),b=r2_ci_prepared_rollback_owned(source);
    if(!ok || a || b) r2_ci_prepared_cut_proof_clear(proof);
    return ok && !a && !b?0:-1;
}
static inline int r2_ci_prepared_evidence_confirm(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,const R2CIPreparedGroup *g,const R2CIPreparedEvidence *v)
{return r2_ci_prepared_evidence_confirm_proof(source,target,m,NULL,g,v);}
/* A single exact record observation. Native probe and native exact read
 * finish before the source group writer. Projection and ACK are separate
 * durable commits. Failed/uncertain delivery never exposes staged payload
 * or a receipt. Reopen/recover_one before a new observation; do not replay
 * the native read as a substitute for acknowledging the committed group.
 * allocate_ref is explicit and only supported by canonical owners 1..6.
 * Activity observations still use the original independent revision path. */
static inline R2CIPreparedEvidenceStatus r2_ci_prepared_evidence_observe_proof_using(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,const R2EvidenceKey *key,R2CISourceReader read,void *context,
    int allocate_ref,int retry_unavailable,R2CIPreparedEvidence *out,R2EvidenceScopedPage *payload)
{
    if(!out || !payload) return R2_CI_PREPARED_EVIDENCE_ERROR;
    *out=(R2CIPreparedEvidence){0};*payload=(R2EvidenceScopedPage){0};
    if(!m || !r2_evidence_key_valid(key) || !read || (allocate_ref!=0 && allocate_ref!=1) ||
        (allocate_ref && key->owner>R2_EVIDENCE_LIFE_LINK)) return R2_CI_PREPARED_EVIDENCE_ERROR;
    R2CIPreparedOpenState state=r2_ci_prepared_open_state_proof_checked(source,target,m,0,proof);
    if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_delivery_connections(source,target)?
        R2_CI_PREPARED_EVIDENCE_ERROR:R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED;
    if(state!=R2_CI_PREPARED_OPEN_CURRENT) return R2_CI_PREPARED_EVIDENCE_PENDING;
    R2CIPreparedEvidencePlan plan={.manifest=m,.allocate_ref=allocate_ref,.apply_status=-1};R2EvidenceScopedPage page={0};
    if(r2_ci_registry_prepare_using(source,key->owner,read,context,r2_ci_prepared_episodic_bound_tx,m,&plan.registry))
        return R2_CI_PREPARED_EVIDENCE_ERROR;
    /* Delivery of an accepted decision needs a positive fresh observation.
       An unavailable transport can be retried without changing the review's
       catalog boundary. Generation change and missing content still follow
       the normal publication and validation path. */
    if(retry_unavailable && plan.registry.next.status==R2_CI_UNAVAILABLE)
        return R2_CI_PREPARED_EVIDENCE_RETRY;
    if(plan.registry.next.status==R2_CI_RESOLVED && !memcmp(plan.registry.next.last_generation.bytes,key->generation.bytes,16)) {
        if(r2_ci_revision_prepare_using(source,key,read,context,r2_ci_prepared_episodic_bound_tx,m,&plan.revision,&page))
            return R2_CI_PREPARED_EVIDENCE_ERROR;
        if(retry_unavailable && plan.revision.next.status==R2_CI_UNAVAILABLE) {
            r2_evidence_scoped_release(&page);return R2_CI_PREPARED_EVIDENCE_RETRY;
        }
        plan.has_revision=1;
    }
    R2CIPreparedGroup group={0},projected={0},acked={0};
    R2CIPreparedEvidenceStatus status=R2_CI_PREPARED_EVIDENCE_ERROR;
    R2CIPreparedSourceResult written=r2_ci_prepared_write_source_proof(source,target,m,proof,r2_ci_prepared_evidence_apply,&plan,&group);
    if(written==R2_CI_PREPARED_SOURCE_FAILED && plan.apply_status==1) status=R2_CI_PREPARED_EVIDENCE_RETRY;
    if(written==R2_CI_PREPARED_SOURCE_COMMITTED_RELEASE_FAILED || written==R2_CI_PREPARED_SOURCE_CLEANUP_FAILED)
        status=R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED;
    if(written!=R2_CI_PREPARED_SOURCE_COMMITTED) goto done;
    status=R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED;
    R2CIPreparedDeliveryResult publication=r2_ci_prepared_project_next_proof(source,target,m,proof,&projected);
    if((publication!=R2_CI_PREPARED_DELIVERY_APPLIED && publication!=R2_CI_PREPARED_DELIVERY_REPLAY) ||
        !r2_ci_prepared_group_equal(&group,&projected) ||
        r2_ci_prepared_ack_next_proof(source,target,m,proof,&acked)!=R2_CI_PREPARED_DELIVERY_ACKED ||
        !r2_ci_prepared_group_equal(&group,&acked) || r2_ci_prepared_evidence_confirm_proof(source,target,m,proof,&group,&plan.result)) goto done;
    if(plan.result.resolution==R2_CI_RESOLVED) {*payload=page;page=(R2EvidenceScopedPage){0};}
    *out=plan.result;status=R2_CI_PREPARED_EVIDENCE_RECORDED;
done:
    r2_evidence_scoped_release(&page);return status;
}
static inline R2CIPreparedEvidenceStatus r2_ci_prepared_evidence_observe_using(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,const R2EvidenceKey *key,R2CISourceReader read,void *context,
    int allocate_ref,int retry_unavailable,R2CIPreparedEvidence *out,R2EvidenceScopedPage *payload)
{return r2_ci_prepared_evidence_observe_proof_using(source,target,m,NULL,key,read,context,allocate_ref,retry_unavailable,out,payload);}
static inline R2CIPreparedEvidenceStatus r2_ci_prepared_evidence_observe_proof(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,const R2EvidenceKey *key,R2CISourceReader read,void *context,
    int allocate_ref,R2CIPreparedEvidence *out,R2EvidenceScopedPage *payload)
{return r2_ci_prepared_evidence_observe_proof_using(source,target,m,proof,key,read,context,allocate_ref,0,out,payload);}
static inline R2CIPreparedEvidenceStatus r2_ci_prepared_evidence_observe(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,const R2EvidenceKey *key,R2CISourceReader read,void *context,
    int allocate_ref,R2CIPreparedEvidence *out,R2EvidenceScopedPage *payload)
{
    return r2_ci_prepared_evidence_observe_using(source,target,m,key,read,context,allocate_ref,0,out,payload);
}
/* Read-only witness validation in a caller-owned current knowledge cut.
 * A positive receipt may have been observed again with identical
 * content; a negative receipt must still be the exact latest observation.
 * Reference allocation, when requested, is checked against the mirror. */
static inline int r2_ci_prepared_evidence_current_tx(sqlite3 *index,
    const R2EvidenceKey *key,const R2CIPreparedEvidence *v)
{
    if(!index || sqlite3_get_autocommit(index) || !r2_evidence_key_valid(key) || !v ||
        v->ref<0 || v->owner.owner!=key->owner) return -1;
    if(v->resolution==R2_CI_RESOLVED) {
        if(!v->has_revision || !r2_evidence_key_equal(key,&v->revision.key) ||
            v->revision.status!=R2_CI_RESOLVED || v->owner.status!=R2_CI_RESOLVED ||
            memcmp(v->owner.last_generation.bytes,key->generation.bytes,16)) return -1;
        if(v->ref) {
            int64_t ref=0;int n=r2_ci_ref_read_tx(index,key,&ref);
            if(n!=1) return n<0?-1:0;
            if(ref!=v->ref) return 0;
        }
        return r2_ci_registry_dependency_tx(index,&v->revision)==R2_CI_RESOLVED;
    }
    if(v->ref) return -1;
    R2CIRegistryOwner owner={0};
    int n=r2_ci_registry_read_tx(index,key->owner,&owner);
    if(n!=1) return n<0?-1:0;
    if(!r2_ci_prepared_owner_equal(&owner,&v->owner)) return 0;
    if(v->has_revision) {
        if(!r2_evidence_key_equal(key,&v->revision.key) || v->resolution!=v->revision.status) return -1;
        R2CIRevision current={0};n=r2_ci_revision_read_tx(index,key,&current);
        return n!=1?n<0?-1:0:r2_ci_prepared_revision_equal(&current,&v->revision);
    }
    if(v->owner.status==R2_CI_RESOLVED)
        return v->resolution==R2_CI_GENERATION_CHANGED &&
            memcmp(v->owner.last_generation.bytes,key->generation.bytes,16)!=0?1:-1;
    return v->owner.status==v->resolution?1:-1;
}
#endif
