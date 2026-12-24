#ifndef R2_CI_PREPARED_TURN_ADMISSION_H
#define R2_CI_PREPARED_TURN_ADMISSION_H
#include "r2_ci_prepared_consolidation_lane.h"
#include "r2_ci_turn_bridge.h"
#include "r2_ci_turn_scan.h"

/* The foreground/scan publisher admits a fresh native observation, not
 * model-supplied text or a guessed ID. Canonical observation commits are
 * authoritative; queue admission is a separate idempotent operation. */
static inline int r2_ci_prepared_admit_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedJobAckGuard *g=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE ||
        (action==SQLITE_PRAGMA && r2_ci_prepared_identity_pragma(first,second))) return SQLITE_OK;
    if(action==SQLITE_INSERT && first && schema && !program && !strcmp(schema,"main") && !sqlite3_stricmp(first,"ci_job")) return SQLITE_OK;
    g->denied=1;return SQLITE_DENY;
}
/* 1 bound and released, 0 invalid/unavailable, -2 owned release failed.
 * The bool wrapper remains compatible with existing non-recovery callers. */
static inline int r2_ci_prepared_turn_queue_check(R2CIPreparedConnections *p)
{
    if(!r2_ci_prepared_aux_connections(p) || sqlite3_exec(p->queue,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return 0;
    int ok=!r2_ci_prepared_queue_binding_proof_tx(p->queue,&p->manifest,&p->queue_integrity);
    if(r2_ci_prepared_rollback_owned(p->queue)) {p->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};return -2;}
    return ok;
}
static inline int r2_ci_prepared_turn_queue_ready(R2CIPreparedConnections *p)
{return r2_ci_prepared_turn_queue_check(p)==1;}
static inline R2CIPreparedAckResult r2_ci_prepared_turn_enqueue_observed(R2CIPreparedConnections *p,const R2CIRevision *input,int64_t *out,int *out_acked)
{
    if(out_acked) *out_acked=0;
    if(!out) return R2_CI_PREPARED_ACK_FAILED;
    *out=0;
    if(!r2_ci_job_input_valid(input) || !r2_ci_prepared_aux_connections(p) ||
        sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_ACK_FAILED;
    sqlite3 *s=p->episodic,*k=p->knowledge,*q=p->queue;R2CIPreparedCursor cut={0},again={0};
    R2EvidenceGeneration queue={0},target={0};memcpy(queue.bytes,p->manifest.token[R2_CI_PREPARED_QUEUE_TOKEN],16);
    memcpy(target.bytes,p->manifest.token[R2_CI_PREPARED_TARGET_TOKEN],16);
    R2CIPreparedJobAckGuard guard={0};int installed=0,committed=0,cleanup=0;int64_t job=0;R2CIJob verified={0};
    R2CIPreparedAuxIntegrityProof next={0};
    R2CIPreparedAckResult status=R2_CI_PREPARED_ACK_FAILED;
    int queue_attempted=0,unchanged_cut=0,confirmed_ack=0;
    if(sqlite3_exec(k,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK || r2_ci_prepared_current_proof_tx(s,k,&p->manifest,&p->cut_proof,&cut) ||
        r2_ci_prepared_aux_source_tx(s,&p->manifest)) goto done;
    int current=r2_ci_prepared_turn_observation_tx(s,input);
    if(current!=1) {
        unchanged_cut=current==0 && r2_ci_prepared_cut_proof_hit_tx(s,k,&p->manifest,&p->cut_proof,0,NULL);
        goto done;
    }
    queue_attempted=1;
    int reservation=sqlite3_exec(q,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reservation!=SQLITE_OK) {
        if(r2_ci_prepared_queue_reservation_blocked(q,reservation)) {
            queue_attempted=0;
            unchanged_cut=r2_ci_prepared_cut_proof_hit_tx(s,k,&p->manifest,&p->cut_proof,0,NULL);
        }
        goto done;
    }
    if(r2_ci_prepared_queue_write_begin_tx(p) ||
        sqlite3_set_authorizer(q,r2_ci_prepared_admit_authorize,&guard)!=SQLITE_OK) goto done;
    installed=1;
    sqlite3_int64 source_changes=sqlite3_total_changes64(s),knowledge_changes=sqlite3_total_changes64(k);
    int rc=r2_ci_job_enqueue_using_tx(q,r2_ci_queue_legacy_identity,NULL,&queue,&target,input,&job);
    if(sqlite3_set_authorizer(q,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    installed=0;
    if(rc || guard.denied || !job || sqlite3_next_stmt(q,NULL) || sqlite3_next_stmt(s,NULL) || sqlite3_next_stmt(k,NULL) ||
        sqlite3_txn_state(s,"main")!=SQLITE_TXN_WRITE || sqlite3_txn_state(k,"main")!=SQLITE_TXN_READ ||
        sqlite3_txn_state(q,"main")!=SQLITE_TXN_WRITE || sqlite3_total_changes64(s)!=source_changes ||
        sqlite3_total_changes64(k)!=knowledge_changes || r2_ci_prepared_queue_write_end_tx(p,&next) ||
        r2_ci_job_read_using_tx(q,job,r2_ci_queue_legacy_identity,NULL,&verified)!=1 || verified.input.observation>input->observation ||
        !r2_ci_revision_matches(input,&verified.input) ||
        r2_ci_prepared_current_proof_tx(s,k,&p->manifest,&p->cut_proof,&again) || !r2_ci_prepared_cursor_equal(&cut,&again)) goto done;
    /* A scheduling hint only, based on the exact current queue row and
     * independently retained episode receipt inside the same owned cut.
     * Unknown or inconsistent evidence keeps the original extra credit. */
    if(out_acked && verified.state==R2_CI_JOB_ACKED) {
        int64_t episode=0;
        confirmed_ack=r2_ci_receipt_tx(s,&verified.input,&episode)==1 && episode==verified.episode;
    }
    if(sqlite3_exec(q,"COMMIT;",NULL,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(q)) goto done;
    committed=1;status=R2_CI_PREPARED_ACK_COMMITTED;
done:
    if(installed && sqlite3_set_authorizer(q,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(q)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(k)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(s)) cleanup=1;
    if(cleanup) status=committed?R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_ACK_CLEANUP_FAILED;
    if(queue_attempted || cleanup) r2_ci_prepared_queue_write_finish(p,&next,committed,cleanup);
    if(cleanup || (!committed && (!unchanged_cut || r2_ci_prepared_cut_release_versions(&p->cut_proof))))
        r2_ci_prepared_cut_proof_clear(&p->cut_proof);
    if(status==R2_CI_PREPARED_ACK_COMMITTED) {*out=job;if(out_acked) *out_acked=confirmed_ack;}
    return status;
}
static inline R2CIPreparedAckResult r2_ci_prepared_turn_enqueue(R2CIPreparedConnections *p,const R2CIRevision *input,int64_t *out)
{return r2_ci_prepared_turn_enqueue_observed(p,input,out,NULL);}
static inline R2CITurnResult r2_ci_prepared_turn_admit_observed(R2CIPreparedConnections *p,const R2EvidenceKey *key,
    R2CISourceReader read,void *context,R2CITurnBridge *out,int *out_acked)
{
    if(out_acked) *out_acked=0;
    if(!out) return R2_CI_TURN_ERROR;
    *out=(R2CITurnBridge){0};
    if(!read || !r2_evidence_key_valid(key) || key->owner!=R2_EVIDENCE_LIFE_LOG) return R2_CI_TURN_ERROR;
    int ready=r2_ci_prepared_turn_queue_check(p);
    if(ready!=1) return ready==-2?R2_CI_TURN_RETRY:R2_CI_TURN_ERROR;
    R2CIPreparedEvidence v={0};R2EvidenceScopedPage page={0};
    R2CIPreparedEvidenceStatus rc=r2_ci_prepared_evidence_observe_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,key,read,context,0,&v,&page);
    if(rc!=R2_CI_PREPARED_EVIDENCE_RECORDED) return rc==R2_CI_PREPARED_EVIDENCE_ERROR?R2_CI_TURN_ERROR:R2_CI_TURN_RETRY;
    int complete=v.has_revision && page.page.count==1 && r2_ci_turn_valid(page.page.records);
    r2_evidence_scoped_release(&page);
    if(v.resolution==R2_CI_GENERATION_CHANGED || v.resolution==R2_CI_MISSING) return R2_CI_TURN_STALE;
    if(v.resolution!=R2_CI_RESOLVED) return R2_CI_TURN_UNAVAILABLE;
    if(!complete) return R2_CI_TURN_INCOMPLETE;
    R2CITurnBridge result={.receipt=v.revision};
    R2CIPreparedAckResult ack=r2_ci_prepared_turn_enqueue_observed(p,&v.revision,&result.job,out_acked);
    if(ack!=R2_CI_PREPARED_ACK_COMMITTED) return ack==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || ack==R2_CI_PREPARED_ACK_CLEANUP_FAILED?
        R2_CI_TURN_RETRY:R2_CI_TURN_ERROR;
    *out=result;return R2_CI_TURN_OK;
}
static inline R2CITurnResult r2_ci_prepared_turn_admit(R2CIPreparedConnections *p,const R2EvidenceKey *key,
    R2CISourceReader read,void *context,R2CITurnBridge *out)
{return r2_ci_prepared_turn_admit_observed(p,key,read,context,out,NULL);}
/* Same tri-state as the source observation check, after the exact
 * admitted queue identity and input have been read under both owners. */
static inline int r2_ci_prepared_turn_job_check_tx(sqlite3 *source,sqlite3 *queue,const R2CITurnBridge *admission)
{
    R2CIJob job={0};
    if(!admission || admission->job<=0 || r2_ci_job_read_using_tx(queue,admission->job,r2_ci_queue_legacy_identity,NULL,&job)!=1 ||
        !r2_ci_revision_matches(&admission->receipt,&job.input) || job.input.observation>admission->receipt.observation) return -1;
    return r2_ci_prepared_turn_observation_tx(source,&admission->receipt);
}
/* Retain the original queue-bound scan, rather than a second coverage
 * ledger. Queue identity and any admitted job are pinned in a read
 * snapshot through the independent episodic-local cursor commit. */
typedef struct {
    R2CIPreparedConnections *p;
    R2EvidenceGeneration queue;
    R2CITurnScan scan;
    R2CITurnObservation observation;
    R2CITurnBridge admission;
    int64_t created;
    int begin,queue_owned;
} R2CIPreparedScanWrite;
static inline int r2_ci_prepared_scan_write_tx(R2CIPreparedSourceWriter *w,void *context)
{
    R2CIPreparedScanWrite *c=context;sqlite3 *db=w->db,*q=c->p->queue;
    if(w->scan_write || w->denied || !r2_ci_prepared_episodic_bound_tx(db,&c->p->manifest) ||
        !sqlite3_get_autocommit(q) || sqlite3_exec(q,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    c->queue_owned=1;
    if(r2_ci_prepared_queue_binding_proof_tx(q,&c->p->manifest,&c->p->queue_integrity)) return -1;
    if(!c->begin && c->observation.visited_turn) {
        int current=r2_ci_prepared_turn_job_check_tx(db,q,&c->admission);
        if(current!=1) return current==0?R2_CI_PREPARED_WRITE_CALLBACK_RETRY:-1;
    }
    w->scan_write=1;
    int rc=c->begin?r2_ci_turn_scan_begin_range_using_tx(db,&c->scan.generation,c->scan.after,c->scan.through,
        &c->queue,r2_ci_prepared_episodic_bound_tx,&c->p->manifest,&c->created):
        r2_ci_turn_scan_checkpoint_using_tx(db,&c->scan,c->observation.next,c->observation.done,c->observation.gap,
            &c->queue,1,r2_ci_prepared_episodic_bound_tx,&c->p->manifest,NULL,NULL);
    w->scan_write=0;return rc;
}
static inline R2CIPreparedSourceResult r2_ci_prepared_scan_write(R2CIPreparedScanWrite *c)
{
    if(!c || !r2_ci_prepared_aux_connections(c->p) || c->queue_owned) return R2_CI_PREPARED_SOURCE_FAILED;
    R2CIPreparedGroup group={0};
    R2CIPreparedSourceResult rc=r2_ci_prepared_write_source_proof(c->p->episodic,c->p->knowledge,&c->p->manifest,&c->p->cut_proof,
        r2_ci_prepared_scan_write_tx,c,&group);
    if(c->queue_owned && r2_ci_prepared_rollback_owned(c->p->queue)) {
        c->p->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};
        return rc>=R2_CI_PREPARED_SOURCE_NO_GROUP?
            R2_CI_PREPARED_SOURCE_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_SOURCE_CLEANUP_FAILED;
    }
    c->queue_owned=0;return rc;
}
/* Bounds must be from the actual committed native owner, read outside
 * derived locks. This explicit scan is not the incremental feed selector. */
static inline int r2_ci_prepared_turn_scan_begin(R2CIPreparedConnections *p,const R2EvidenceBounds *bounds,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!bounds || bounds->owner!=R2_EVIDENCE_LIFE_LOG || bounds->through<0 || bounds->excluded_nonpositive<0 ||
        !r2_evidence_generation_valid(&bounds->generation) || !r2_ci_prepared_aux_connections(p)) return -1;
    R2CIPreparedScanWrite c={.p=p,.begin=1,.scan={.generation=bounds->generation,.through=bounds->through}};
    memcpy(c.queue.bytes,p->manifest.token[R2_CI_PREPARED_QUEUE_TOKEN],16);
    if(r2_ci_prepared_scan_write(&c)!=R2_CI_PREPARED_SOURCE_NO_GROUP) return -1;
    *out=c.created;return 0;
}
typedef struct {
    R2CIPreparedConnections *p;
    R2CISourceReader read;
    void *context;
    R2CITurnBridge admitted;
    R2CITurnResult result;
    int observe_ack,acknowledged;
} R2CIPreparedScanVisit;
static inline int r2_ci_prepared_scan_visit(sqlite3 *db,const R2EvidenceScopedPage *page,void *context)
{
    R2CIPreparedScanVisit *v=context;
    if(db!=v->p->episodic || !page || page->page.count!=1 || !page->page.records || !r2_ci_turn_valid(page->page.records)) return -1;
    R2EvidenceKey key={page->generation,R2_EVIDENCE_LIFE_LOG,page->page.records->id};
    v->result=r2_ci_prepared_turn_admit_observed(v->p,&key,v->read,v->context,&v->admitted,
        v->observe_ack?&v->acknowledged:NULL);
    return v->result==R2_CI_TURN_OK && v->admitted.job>0?0:-1;
}
typedef struct {R2CITurnObservation observation;R2CITurnBridge admission;int checkpoint_committed;} R2CIPreparedScanReport;
/* -1 blocked, 0 one row examined, 1 range examined, 2 retry/recovery.
 * A confirmed job remains reportable even if its subsequent checkpoint
 * fails. The old cursor retries the same operation idempotently. */
static inline int r2_ci_prepared_turn_scan_step(R2CIPreparedConnections *p,int64_t id,R2CISourceReader read,
    R2CISourceReader discovery,void *context,R2CIPreparedScanReport *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedScanReport){0};
    if(id<=0 || !read) return -1;
    int ready=r2_ci_prepared_turn_queue_check(p);
    if(ready!=1) return ready==-2?2:-1;
    R2CIPreparedOpenState state=r2_ci_prepared_connections_state(p);
    if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_aux_connections(p)?-1:2;
    if(state!=R2_CI_PREPARED_OPEN_CURRENT) return 2;
    R2CIPreparedScanWrite c={.p=p};memcpy(c.queue.bytes,p->manifest.token[R2_CI_PREPARED_QUEUE_TOKEN],16);
    if(sqlite3_exec(p->episodic,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=r2_ci_turn_scan_read_using_tx(p->episodic,id,r2_ci_prepared_episodic_bound_tx,&p->manifest,&c.scan)==1 &&
        !r2_ci_turn_scan_mode(p->episodic,id,&c.queue);
    if(r2_ci_prepared_rollback_owned(p->episodic)) return 2;
    if(!ok) return -1;
    if(c.scan.done) return 1;
    R2CIPreparedScanVisit visit={.p=p,.read=read,.context=context,.result=R2_CI_TURN_ERROR};
    if(r2_ci_turn_scan_observe(p->episodic,&c.scan,discovery?discovery:read,context,r2_ci_prepared_scan_visit,&visit,&c.observation))
        return visit.result==R2_CI_TURN_RETRY?2:-1;
    c.admission=visit.admitted;out->admission=visit.admitted;out->observation=c.observation;
    R2CIPreparedSourceResult written=r2_ci_prepared_scan_write(&c);
    if(written!=R2_CI_PREPARED_SOURCE_NO_GROUP) return written==R2_CI_PREPARED_SOURCE_COMMITTED_RELEASE_FAILED ||
        written==R2_CI_PREPARED_SOURCE_CLEANUP_FAILED || c.admission.job?2:-1;
    out->checkpoint_committed=1;return c.observation.done;
}
#endif
