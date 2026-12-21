#ifndef R2_CI_PREPARED_TURN_FEED_H
#define R2_CI_PREPARED_TURN_FEED_H
#include "r2_ci_prepared_turn_admission.h"
#include "r2_ci_turn_feed.h"

/* Existing append feed and fair gap bookmark live in the episodic role.
 * Bounds come from a native owner snapshot outside derived transactions.
 * No duplicate watermark, implicit rewind or new source generation. */
typedef struct {
    R2CIPreparedConnections *p;
    const R2CICoordinator *owner;
    const R2EvidenceBounds *bounds;
    R2CITurnGapCursor cursor;
    R2CITurnBridge admission;
    R2CIFeedResult feed;
    int64_t scan,selected_feed;
    int mode,result,queue_owned;
} R2CIPreparedFeedWrite;
/* 1 exact repairable gap, 0 already repaired/lineage changed, -1 error.
 * Read only under the actual source role. Native bounds are observations,
 * not a guarantee against edits made after that native snapshot. */
static inline int r2_ci_prepared_gap_key_tx(sqlite3 *db,const R2CIPreparedManifest *m,
    const R2CICoordinator *owner,const R2EvidenceBounds *bounds,const R2CITurnGapCursor *cursor,
    int64_t *feed,R2EvidenceKey *key)
{
    *feed=0;*key=(R2EvidenceKey){0};
    if(!bounds || bounds->owner!=R2_EVIDENCE_LIFE_LOG || bounds->through<0 || bounds->excluded_nonpositive<0 ||
        !r2_evidence_generation_valid(&bounds->generation) || !cursor || cursor->scan<=0 || cursor->native<=0 ||
        !r2_ci_prepared_episodic_bound_tx(db,m)) return -1;
    int64_t selected=0;int found=r2_ci_turn_feed_selected_tx(db,&owner->queue,&selected);
    if(found<=0) return found;
    R2CITurnScan latest={0},scan={0};
    if(r2_ci_turn_scan_mode(db,cursor->scan,&owner->queue) ||
        r2_ci_turn_scan_read_using_tx(db,selected,r2_ci_prepared_episodic_bound_tx,m,&latest)!=1 ||
        r2_ci_turn_scan_read_using_tx(db,cursor->scan,r2_ci_prepared_episodic_bound_tx,m,&scan)!=1) return -1;
    if(bounds->through<latest.through || scan.after<cursor->native ||
        memcmp(latest.generation.bytes,bounds->generation.bytes,16) || memcmp(scan.generation.bytes,bounds->generation.bytes,16)) return 0;
    found=r2_ci_turn_scan_gap_exact_tx(db,cursor->scan,cursor->native);
    if(found!=1) return found;
    *feed=selected;*key=(R2EvidenceKey){scan.generation,R2_EVIDENCE_LIFE_LOG,cursor->native};return 1;
}
static inline int r2_ci_prepared_feed_write_tx(R2CIPreparedSourceWriter *w,void *context)
{
    R2CIPreparedFeedWrite *c=context;sqlite3 *db=w->db,*q=c->p->queue;
    const R2CIPreparedManifest *m=&c->p->manifest;
    if(w->scan_write || w->denied || !r2_ci_prepared_episodic_bound_tx(db,m) ||
        !sqlite3_get_autocommit(q) || sqlite3_exec(q,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    c->queue_owned=1;
    if(r2_ci_prepared_queue_binding_proof_tx(q,m,&c->p->queue_integrity)) return -1;
    if(c->mode==4) {
        R2EvidenceKey key={0};int64_t feed=0;
        /* Exact gap read uses the original read-only schema query. */
        w->scan_write=1;
        int found=r2_ci_prepared_gap_key_tx(db,m,c->owner,c->bounds,&c->cursor,&feed,&key);
        w->scan_write=0;
        /* Native read and admission occurred outside this snapshot. A
           valid changed selection cannot authorize the old repair. */
        if(!found || (found==1 && feed!=c->selected_feed)) return R2_CI_PREPARED_WRITE_CALLBACK_RETRY;
        if(found!=1 || !r2_evidence_key_equal(&key,&c->admission.receipt.key)) return -1;
        int current=r2_ci_prepared_turn_job_check_tx(db,q,&c->admission);
        if(current!=1) return current==0?R2_CI_PREPARED_WRITE_CALLBACK_RETRY:-1;
        w->scan_write=4;
        c->result=r2_ci_turn_gap_save_using_tx(db,c->owner,&c->cursor,&key,c->admission.job,r2_ci_prepared_episodic_bound_tx,m);
    } else if(c->mode==3) {
        w->scan_write=3;
        c->result=r2_ci_turn_gap_visit_using_tx(db,c->owner,c->bounds,&c->feed,&c->cursor,r2_ci_prepared_episodic_bound_tx,m);
    } else if(c->mode==2) {
        w->scan_write=2;
        c->feed=r2_ci_turn_feed_select_using_tx(db,&c->owner->queue,c->bounds,r2_ci_prepared_episodic_bound_tx,m,
            r2_ci_prepared_episodic_bound_tx,m,&c->scan);
        c->result=c->feed==R2_CI_FEED_ERROR?-1:0;
    } else return -1;
    w->scan_write=0;return c->result<0?-1:0;
}
static inline R2CIPreparedSourceResult r2_ci_prepared_feed_write(R2CIPreparedFeedWrite *c)
{
    if(!c || c->queue_owned || !r2_ci_prepared_aux_connections(c->p) || !r2_ci_prepared_job_coordinator(c->p,c->owner)) return R2_CI_PREPARED_SOURCE_FAILED;
    R2CIPreparedGroup group={0};
    R2CIPreparedSourceResult rc=r2_ci_prepared_write_source_proof(c->p->episodic,c->p->knowledge,&c->p->manifest,&c->p->cut_proof,r2_ci_prepared_feed_write_tx,c,&group);
    if(c->queue_owned && r2_ci_prepared_rollback_owned(c->p->queue)) {
        c->p->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};
        return rc>=R2_CI_PREPARED_SOURCE_NO_GROUP?
            R2_CI_PREPARED_SOURCE_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_SOURCE_CLEANUP_FAILED;
    }
    c->queue_owned=0;return rc;
}
/* Keep the original feed result separate from transaction ownership.
 * A committed feed selection with failed release is not a clean result;
 * the caller must re-read the durable feed before attaching it. */
static inline R2CIFeedResult r2_ci_prepared_feed_select_checked(R2CIPreparedConnections *p,const R2CICoordinator *owner,
    const R2EvidenceBounds *bounds,int64_t *scan,int *recovery)
{
    if(!scan || !recovery) return R2_CI_FEED_ERROR;
    *scan=0;*recovery=0;R2CIPreparedFeedWrite c={.p=p,.owner=owner,.bounds=bounds,.mode=2};
    R2CIPreparedSourceResult rc=r2_ci_prepared_feed_write(&c);
    if(rc!=R2_CI_PREPARED_SOURCE_NO_GROUP) {
        *recovery=rc==R2_CI_PREPARED_SOURCE_COMMITTED_RELEASE_FAILED || rc==R2_CI_PREPARED_SOURCE_CLEANUP_FAILED;
        return R2_CI_FEED_ERROR;
    }
    *scan=c.scan;return c.feed;
}
static inline R2CIFeedResult r2_ci_prepared_feed_select(R2CIPreparedConnections *p,const R2CICoordinator *owner,
    const R2EvidenceBounds *bounds,int64_t *scan)
{int recovery=0;return r2_ci_prepared_feed_select_checked(p,owner,bounds,scan,&recovery);}
static inline int r2_ci_prepared_gap_visit(R2CIPreparedConnections *p,const R2CICoordinator *owner,
    const R2EvidenceBounds *bounds,R2CIFeedResult *feed,R2CITurnGapCursor *cursor)
{
    if(!feed || !cursor) return -1;
    *feed=R2_CI_FEED_IDLE;*cursor=(R2CITurnGapCursor){0};
    R2CIPreparedFeedWrite c={.p=p,.owner=owner,.bounds=bounds,.mode=3};
    if(!bounds) return -1;
    R2CIPreparedSourceResult rc=r2_ci_prepared_feed_write(&c);
    if(rc!=R2_CI_PREPARED_SOURCE_NO_GROUP) return rc==R2_CI_PREPARED_SOURCE_COMMITTED_RELEASE_FAILED ||
        rc==R2_CI_PREPARED_SOURCE_CLEANUP_FAILED?-2:-1;
    *feed=c.feed;*cursor=c.cursor;return c.result;
}
/* Repair the selected historical gap only after a fresh native complete
 * turn and committed queue admission. Failure of the independent repaired
 * marker leaves the gap pending; another fair visit reuses the same job.
 * 1 repaired, 0 still incomplete/stale/already repaired, -1 error, 2 retry. */
static inline int r2_ci_prepared_gap_repair(R2CIPreparedConnections *p,const R2CICoordinator *owner,
    const R2CITurnGapCursor *cursor,const R2EvidenceBounds *bounds,R2CISourceReader read,void *context,R2CITurnBridge *out)
{
    if(!out) return -1;
    *out=(R2CITurnBridge){0};
    if(!read || !cursor || !r2_ci_prepared_job_coordinator(p,owner)) return -1;
    int ready=r2_ci_prepared_turn_queue_check(p);
    if(ready!=1) return ready==-2?2:-1;
    R2CIPreparedOpenState state=r2_ci_prepared_connections_state(p);
    if(state==R2_CI_PREPARED_OPEN_INVALID) return r2_ci_prepared_aux_connections(p)?-1:2;
    if(state!=R2_CI_PREPARED_OPEN_CURRENT) return 2;
    R2CIPreparedFeedWrite c={.p=p,.owner=owner,.bounds=bounds,.cursor=*cursor,.mode=4};R2EvidenceKey key={0};
    if(sqlite3_exec(p->episodic,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int found=r2_ci_prepared_gap_key_tx(p->episodic,&p->manifest,owner,bounds,cursor,&c.selected_feed,&key);
    if(r2_ci_prepared_rollback_owned(p->episodic)) return 2;
    if(found<0) return -1;
    if(!found) return 0;
    R2EvidenceScopedPage page={0};
    R2CIResolution resolution=r2_ci_resolve_key(read,context,&key,&page);
    int complete=resolution==R2_CI_RESOLVED && page.page.count==1 && r2_ci_turn_valid(page.page.records);
    r2_evidence_scoped_release(&page);
    if(!complete) return 0;
    R2CITurnResult admitted=r2_ci_prepared_turn_admit(p,&key,read,context,&c.admission);
    if(admitted!=R2_CI_TURN_OK) return admitted==R2_CI_TURN_ERROR?-1:admitted==R2_CI_TURN_RETRY?2:0;
    *out=c.admission;
    return r2_ci_prepared_feed_write(&c)==R2_CI_PREPARED_SOURCE_NO_GROUP?1:2;
}
#endif
