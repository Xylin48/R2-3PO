#ifndef R2_CI_PREPARED_CONSOLIDATION_H
#define R2_CI_PREPARED_CONSOLIDATION_H
#include "r2_ci_prepared_consolidation_ack.h"
#include "r2_ci_prepared_evidence.h"

/* Selected claimed job processing, not admission or worker recovery.
 * The original serialized disposition owner supplies the exact claim.
 * Historical completion is checked before any native read. */
typedef enum {
    R2_CI_PREPARED_CONSOLIDATE_ERROR=-1,R2_CI_PREPARED_CONSOLIDATE_ACKED=0,
    R2_CI_PREPARED_CONSOLIDATE_DEFERRED,R2_CI_PREPARED_CONSOLIDATE_SUPERSEDED,
    R2_CI_PREPARED_CONSOLIDATE_WAIT,R2_CI_PREPARED_CONSOLIDATE_RECOVERY_REQUIRED
} R2CIPreparedConsolidationStatus;
typedef struct {
    const R2CIPreparedManifest *manifest;
    const R2CIRevision *input,*observed;
    const R2EvidenceScopedPage *payload;
    int64_t episode;
} R2CIPreparedTurnPublication;
/* 1 current, 0 independently verified newer content, -1 incompatible
 * receipt or failed read. The source reservation pins both registry
 * and revision while the caller decides whether any write is allowed. */
static inline int r2_ci_prepared_turn_observation_tx(sqlite3 *db,const R2CIRevision *input)
{
    if(!r2_ci_job_input_valid(input)) return -1;
    R2CIRevision latest={0};
    if(r2_ci_revision_read_tx(db,&input->key,&latest)!=1) return -1;
    if(r2_ci_revision_matches(input,&latest) && latest.observation>=input->observation)
        return r2_ci_registry_dependency_read_tx(db,input,NULL,&latest)==R2_CI_RESOLVED?1:-1;
    return latest.revision>input->revision && r2_ci_revision_continues(input,&latest) &&
        r2_ci_registry_dependency_read_tx(db,&latest,NULL,&latest)==R2_CI_RESOLVED?0:-1;
}
/* Preserve the exact original operation key and canonical episode/member
 * rules. The episode+receipt is one authoritative commit. If ingestion
 * allocates a new reference, its capture group commits with that receipt;
 * a preexisting reference permits a legitimate local-only NO_GROUP. */
static inline int r2_ci_prepared_turn_publish(R2CIPreparedSourceWriter *w,void *context)
{
    R2CIPreparedTurnPublication *c=context;
    if(!w || !c || !c->input || !c->observed || !r2_ci_prepared_source_writer_matches(w,c->manifest)) return -1;
    sqlite3 *db=w->db;
    c->episode=0;unsigned char digest[32];
    if(!c->payload || c->payload->page.count!=1 || !c->payload->page.records ||
        memcmp(c->payload->generation.bytes,c->input->key.generation.bytes,16) ||
        r2_ci_digest_record(&c->input->key,c->payload->page.records,digest) || memcmp(digest,c->observed->digest,32)) return -1;
    if(w->turn_write || w->denied || !r2_ci_prepared_source_writer_bound_tx(db,w) ||
        !r2_ci_job_input_valid(c->input) || !r2_ci_revision_matches(c->input,c->observed) ||
        c->observed->observation<c->input->observation) return -1;
    int current=r2_ci_prepared_turn_observation_tx(db,c->observed);
    if(current!=1) return current==0?R2_CI_PREPARED_WRITE_CALLBACK_RETRY:-1;
    int64_t episode=0;int rc=r2_ci_receipt_tx(db,c->input,&episode);
    if(rc<0) return -1;
    if(!rc) {
        /* The original ingestion call has no sensory page here and can
           allocate only the exact native turn's anchor reference.
           Independently observe its old/new row; ordinary episode/member
           writes and their readbacks remain inside the same transaction. */
        r2_ci_prepared_source_witness_begin(w);
        R2EvidenceKey anchor={c->payload->generation,c->payload->page.records->owner,c->payload->page.records->id};
        int64_t prior=0,ref=0;int found=-1;
        if(w->bounded && r2_evidence_key_equal(&anchor,&c->input->key)) found=r2_ci_ref_read_tx(db,&anchor,&prior);
        if(found<0) w->bounded=0;
        R2CIPreparedRow key={.entity=0};
        key.cell[0]=(R2CIPreparedCell){.type=SQLITE_INTEGER,.number=prior};
        R2CIPreparedSourceDelta delta={0};
        r2_ci_prepared_source_witness_before(w,&key,found==0,&delta);
        w->turn_write=1;
        int ok=!r2_ci_ingest_turn_using_tx(db,c->payload,NULL,r2_ci_prepared_source_writer_bound_tx,w,&episode) && episode>0;
        if(w->bounded && (!ok || r2_ci_ref_read_tx(db,&anchor,&ref)!=1 || (found==1 && prior!=ref))) w->bounded=0;
        key.cell[0].number=ref;
        r2_ci_prepared_source_witness_after(w,&key,found==0,&delta);
        sqlite3_stmt *st=NULL;
        rc=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_turn_receipt VALUES(?1,?2,?3,?4,?5,1,?6);",-1,&st,NULL):SQLITE_ERROR;
        if(rc==SQLITE_OK) rc=r2_ci_job_bind(st,c->input);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,episode);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
        w->turn_write=0;
        if(!ok) return -1;
    }
    int64_t verified=0;
    if(r2_ci_receipt_tx(db,c->input,&verified)!=1 || verified!=episode ||
        r2_ci_registry_dependency_tx(db,c->observed)!=R2_CI_RESOLVED ||
        !r2_ci_prepared_source_writer_bound_tx(db,w)) return -1;
    c->episode=episode;return 0;
}
/* The terminal transition can enqueue exactly one replacement via the
 * original transition API. The callback is trusted; triggers cannot
 * modify other rows or metadata. Claim attempts are never changed here. */
static inline int r2_ci_prepared_job_dispose_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedJobAckGuard *g=context;
    if(action==SQLITE_INSERT && first && schema && !program && !strcmp(schema,"main") && !sqlite3_stricmp(first,"ci_job")) return SQLITE_OK;
    return r2_ci_prepared_job_ack_authorize(g,action,first,second,schema,program);
}
/* Owner-only negative observations (unavailable/generation changed)
 * need no record revision. If a record revision was captured it must
 * be compatible with the admitted job before any disposition. */
static inline int r2_ci_prepared_job_observation_compatible(const R2CIJob *job,const R2CIPreparedEvidence *v)
{
    return job && v && (v->has_revision?
        v->resolution==v->revision.status && r2_ci_job_observation_compatible(&job->input,&v->revision):
        v->resolution!=R2_CI_RESOLVED && v->resolution!=R2_CI_MISSING);
}

/* An observation returned by the prepared evidence adapter is usable for
 * terminal disposition only while its exact registry/revision rows remain
 * unchanged. The source reservation also excludes newly committed receipts.
 * No-receipt defer/supersede cannot overwrite historical completion. */
static inline R2CIPreparedAckResult r2_ci_prepared_job_dispose(R2CIPreparedConnections *p,const R2CIJob *job,
    const R2CIPreparedEvidence *observed,R2CIJobState disposition,const R2CIRevision *replacement)
{
    if(!job || !r2_ci_job_input_valid(&job->input) || !observed || (disposition!=R2_CI_JOB_DEFERRED && disposition!=R2_CI_JOB_SUPERSEDED) ||
        observed->owner.owner!=job->input.key.owner || !r2_ci_prepared_job_observation_compatible(job,observed) ||
        !r2_ci_prepared_aux_connections(p) ||
        sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    sqlite3 *source=p->episodic,*queue=p->queue;R2CIRegistryOwner owner={0};R2CIRevision revision={0};
    R2CIJob actual={0};int64_t episode=0;R2CIPreparedJobAckGuard guard={0};int installed=0,committed=0,cleanup=0,queue_attempted=0;
    R2CIPreparedAuxIntegrityProof next={0};
    R2CIPreparedAckResult status=R2_CI_PREPARED_ACK_FAILED;
    if(r2_ci_prepared_aux_source_tx(source,&p->manifest) ||
        r2_ci_registry_read_tx(source,observed->owner.owner,&owner)!=1 || !r2_ci_prepared_owner_equal(&owner,&observed->owner) ||
        (observed->has_revision && (!r2_evidence_key_equal(&observed->revision.key,&job->input.key) ||
            r2_ci_revision_read_tx(source,&job->input.key,&revision)!=1 || !r2_ci_prepared_revision_equal(&revision,&observed->revision))) ||
        (replacement && (!observed->has_revision || !r2_ci_prepared_revision_equal(replacement,&observed->revision))) ||
        r2_ci_receipt_tx(source,&job->input,&episode)!=0) goto done;
    queue_attempted=1;
    int reservation=sqlite3_exec(queue,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reservation!=SQLITE_OK) {
        if(r2_ci_prepared_queue_reservation_blocked(queue,reservation)) queue_attempted=0;
        goto done;
    }
    if(r2_ci_prepared_queue_write_begin_tx(p) ||
        r2_ci_job_read_using_tx(queue,job->id,r2_ci_queue_legacy_identity,NULL,&actual)!=1 || !r2_ci_job_same_claim(job,&actual)) goto done;
    if(sqlite3_set_authorizer(queue,r2_ci_prepared_job_dispose_authorize,&guard)!=SQLITE_OK) goto done;
    installed=1;
    int rc=r2_ci_job_transition_using_tx(queue,r2_ci_queue_legacy_identity,NULL,job,disposition,0,replacement,NULL);
    if(sqlite3_set_authorizer(queue,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    installed=0;
    if(rc || guard.denied || sqlite3_next_stmt(queue,NULL) || r2_ci_prepared_queue_write_end_tx(p,&next) ||
        sqlite3_exec(queue,"COMMIT;",NULL,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(queue)) goto done;
    committed=1;status=R2_CI_PREPARED_ACK_COMMITTED;
done:
    if(installed && sqlite3_set_authorizer(queue,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(queue)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(cleanup) status=committed?R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_ACK_CLEANUP_FAILED;
    /* A source-only refusal never entered the independent queue owner.
       Retain its existing witness, not a newly inferred clean snapshot.
       The next queue transaction still checks its exact versions. */
    if(queue_attempted || cleanup) r2_ci_prepared_queue_write_finish(p,&next,committed,cleanup);
    return status;
}
/* Keep the original incomplete-turn revision-following rule. Pending
 * projection does not authorize another native read; historical receipt
 * replay, by contrast, is independent of projection completion. */
static inline R2CIPreparedConsolidationStatus r2_ci_prepared_consolidation_process(R2CIPreparedConnections *p,
    const R2CIJob *job,R2CISourceReader read,void *context,int follow_revision,int64_t *out)
{
    if(!out) return R2_CI_PREPARED_CONSOLIDATE_ERROR;
    *out=0;
    if(!read || (follow_revision!=0 && follow_revision!=1) || !job) return R2_CI_PREPARED_CONSOLIDATE_ERROR;
    R2CIPreparedAckResult ack=r2_ci_prepared_consolidation_ack(p,job,out);
    if(ack==R2_CI_PREPARED_ACK_COMMITTED) return R2_CI_PREPARED_CONSOLIDATE_ACKED;
    if(ack==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || ack==R2_CI_PREPARED_ACK_CLEANUP_FAILED)
        return R2_CI_PREPARED_CONSOLIDATE_RECOVERY_REQUIRED;
    if(ack!=R2_CI_PREPARED_ACK_NO_RECEIPT) return R2_CI_PREPARED_CONSOLIDATE_ERROR;
    R2CIPreparedEvidence v={0};R2EvidenceScopedPage page={0};
    R2CIPreparedEvidenceStatus observed=r2_ci_prepared_evidence_observe_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,&job->input.key,read,context,0,&v,&page);
    if(observed==R2_CI_PREPARED_EVIDENCE_ERROR) return R2_CI_PREPARED_CONSOLIDATE_ERROR;
    if(observed==R2_CI_PREPARED_EVIDENCE_RECOVERY_REQUIRED) return R2_CI_PREPARED_CONSOLIDATE_RECOVERY_REQUIRED;
    if(observed!=R2_CI_PREPARED_EVIDENCE_RECORDED) return R2_CI_PREPARED_CONSOLIDATE_WAIT;
    R2CIPreparedConsolidationStatus result=R2_CI_PREPARED_CONSOLIDATE_ERROR;
    if(!r2_ci_prepared_job_observation_compatible(job,&v)) goto done;
    int resolved=v.resolution==R2_CI_RESOLVED && v.has_revision && page.page.count==1;
    int complete=resolved && r2_ci_turn_valid(page.page.records);
    if(!complete || !r2_ci_revision_matches(&job->input,&v.revision)) {
        R2CIJobState disposition=R2_CI_JOB_DEFERRED;const R2CIRevision *replacement=NULL;
        if(!(follow_revision && resolved && !complete && r2_ci_turn_event(page.page.records)) &&
            (v.resolution==R2_CI_RESOLVED || v.resolution==R2_CI_MISSING || v.resolution==R2_CI_GENERATION_CHANGED)) {
            disposition=R2_CI_JOB_SUPERSEDED;
            if(follow_revision && complete && v.revision.revision>job->input.revision) replacement=&v.revision;
        }
        R2CIPreparedAckResult transition=r2_ci_prepared_job_dispose(p,job,&v,disposition,replacement);
        if(transition==R2_CI_PREPARED_ACK_COMMITTED) result=disposition==R2_CI_JOB_DEFERRED?
            R2_CI_PREPARED_CONSOLIDATE_DEFERRED:R2_CI_PREPARED_CONSOLIDATE_SUPERSEDED;
        else if(transition==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || transition==R2_CI_PREPARED_ACK_CLEANUP_FAILED) result=R2_CI_PREPARED_CONSOLIDATE_RECOVERY_REQUIRED;
        goto done;
    }
    R2CIJob actual={0};int64_t receipt=0;
    if(r2_ci_prepared_job_snapshot(p,job->id,&actual,&receipt)!=1 || !r2_ci_job_same_claim(job,&actual)) goto done;
    R2CIPreparedTurnPublication publication={.manifest=&p->manifest,.input=&job->input,.observed=&v.revision,.payload=&page};
    R2CIPreparedGroup group={0};
    R2CIPreparedSourceResult written=r2_ci_prepared_write_source_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_turn_publish,&publication,&group);
    if(written==R2_CI_PREPARED_SOURCE_COMMITTED_RELEASE_FAILED || written==R2_CI_PREPARED_SOURCE_CLEANUP_FAILED) {result=R2_CI_PREPARED_CONSOLIDATE_RECOVERY_REQUIRED;goto done;}
    if(written!=R2_CI_PREPARED_SOURCE_COMMITTED && written!=R2_CI_PREPARED_SOURCE_NO_GROUP) goto done;
    /* A committed reference group may still be pending; the exact episode
       receipt is authoritative independently of its projected reference. */
    ack=r2_ci_prepared_consolidation_ack(p,job,out);
    result=ack==R2_CI_PREPARED_ACK_COMMITTED?R2_CI_PREPARED_CONSOLIDATE_ACKED:R2_CI_PREPARED_CONSOLIDATE_RECOVERY_REQUIRED;
done:
    r2_evidence_scoped_release(&page);return result;
}
#endif
