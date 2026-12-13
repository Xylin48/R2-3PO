#ifndef R2_CI_TURN_QUEUE_SCAN_H
#define R2_CI_TURN_QUEUE_SCAN_H
#include "r2_ci_turn_scan.h"
#include "r2_ci_turn_bridge.h"

/* Same durable scan/gap cursor as the legacy direct-index path, but each
 * complete source turn now enters the normal revision-bound queue.
 * Bounds must come from an actual native owner snapshot. Nonpositive
 * legacy IDs remain explicitly outside this scan contract. */
static inline int r2_ci_turn_queue_scan_begin(sqlite3 *queue,sqlite3 *index,
    const R2EvidenceBounds *bounds,int64_t *scan)
{
    if(!scan) return -1;
    *scan=0;
    R2EvidenceGeneration token={0},target={0};
    if(!bounds || bounds->owner!=R2_EVIDENCE_LIFE_LOG ||
        bounds->through<0 || bounds->excluded_nonpositive<0 ||
        !r2_evidence_generation_valid(&bounds->generation) ||
        !r2_ci_handoff_binding(queue,index,&token,&target))
        return -1;
    return r2_ci_turn_scan_begin_bound(index,&bounds->generation,bounds->through,&token,
        r2_ci_target_bound,&target,scan);
}
typedef struct {
    sqlite3 *queue;
    R2CISourceReader read;
    void *source;
    R2EvidenceGeneration token,target;
    const R2EvidenceGeneration *journal; /* optional for legacy standalone scans */
} R2CITurnQueueVisit;
/* Every native page, including an empty page or an invalid turn, must
 * belong to the original queue and target before it can advance a scan.
 * Check outside derived-store transactions; callers serialize stores. */
typedef struct {
    sqlite3 *index;
    R2CITurnQueueVisit *visit;
    R2CISourceReader discovery; /* only the range read; never exact refresh/probe */
} R2CITurnQueueRead;
static inline int r2_ci_turn_queue_binding_matches(sqlite3 *index,const R2CITurnQueueVisit *v)
{
    R2EvidenceGeneration token={0},target={0};
    if(!v || !r2_ci_handoff_binding(v->queue,index,&token,&target) ||
        memcmp(token.bytes,v->token.bytes,16) || memcmp(target.bytes,v->target.bytes,16)) return 0;
    R2CITurnIndexBinding binding={.target=&v->target,.journal=v->journal};
    return r2_ci_turn_index_bound(index,&binding);
}
static inline int r2_ci_turn_queue_read_bound(void *context,R2EvidenceOwner owner,
    int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    R2CITurnQueueRead *r=context;
    R2CISourceReader read=r->discovery?r->discovery:r->visit->read;
    int rc=read(r->visit->source,owner,after,through,limit,out);
    if((rc==0 || rc==R2_EVIDENCE_PAYLOAD_TOO_LARGE) &&
        !r2_ci_turn_queue_binding_matches(r->index,r->visit)) {
        r2_evidence_scoped_release(out);return -1;
    }
    return rc;
}
static inline int r2_ci_turn_queue_visit(sqlite3 *index,const R2EvidenceScopedPage *turn,void *context)
{
    R2CITurnQueueVisit *v=context;
    if(!v || !turn || turn->page.count!=1 || !r2_ci_turn_valid(turn->page.records)) return -1;
    R2EvidenceKey key={turn->generation,R2_EVIDENCE_LIFE_LOG,turn->page.records[0].id};
    R2CITurnBridge receipt={0};
    /* The queue-bound scanner must not silently recapture a new queue
       after its first native page read. Old explicit visitors without
       tokens retain the previous standalone publication contract. */
    R2CITurnResult rc=(r2_evidence_generation_valid(&v->token) || r2_evidence_generation_valid(&v->target))?
        r2_ci_turn_publish_checked(v->queue,index,&v->token,&v->target,v->journal,&key,v->read,v->source,&receipt):
        r2_ci_turn_publish(v->queue,index,&key,v->read,v->source,&receipt);
    return rc==R2_CI_TURN_OK && receipt.job>0?0:-1;
}

/* Queue insertion commits before cursor advancement. A crash or failed
 * checkpoint can replay the same observed operation without duplicating
 * a job. The original direct scanner cannot consume a bound cursor.
 * Result 1 means examined range, not completed consolidation or complete
 * mutable-record coverage. Caller explicitly chooses later rescans. */
static inline int r2_ci_turn_queue_scan_step_readers(sqlite3 *queue,sqlite3 *index,
    const R2CICoordinator *owner,int64_t scan,R2CISourceReader read,
    R2CISourceReader discovery,void *source)
{
    R2EvidenceGeneration token={0},target={0};
    if(!read || !r2_ci_handoff_binding(queue,index,&token,&target) ||
        (owner && (memcmp(token.bytes,owner->queue.bytes,16) ||
                   memcmp(target.bytes,owner->target.bytes,16)))) return -1;
    R2CITurnQueueVisit ctx={.queue=queue,.read=read,.source=source,.token=token,.target=target,
        .journal=owner && r2_evidence_generation_valid(&owner->journal)?&owner->journal:NULL};
    R2CITurnIndexBinding binding={.target=&target,.journal=ctx.journal};
    if(!r2_ci_turn_index_bound(index,&binding)) return -1;
    R2CITurnQueueRead observation={.index=index,.visit=&ctx,.discovery=discovery};
    return r2_ci_turn_scan_step_mode(index,scan,&token,r2_ci_turn_queue_read_bound,&observation,
        r2_ci_turn_queue_visit,&ctx,r2_ci_turn_index_bound,&binding);
}
static inline int r2_ci_turn_queue_scan_step_bound(sqlite3 *queue,sqlite3 *index,
    const R2CICoordinator *owner,int64_t scan,R2CISourceReader read,void *source)
{return r2_ci_turn_queue_scan_step_readers(queue,index,owner,scan,read,NULL,source);}

/* Visit a recent native row through the same revision-bound enqueue.
 * The cursor is disposable. Only the ordinary scan can record coverage
 * or durable gaps. Return 1 after a complete turn was offered to the
 * queue, 0 for other examined rows, or -1 on failure. */
static inline int r2_ci_turn_queue_recent_step_readers(sqlite3 *queue,sqlite3 *index,
    const R2CICoordinator *owner,R2CITurnScan *window,R2CISourceReader read,
    R2CISourceReader discovery,void *source)
{
    R2EvidenceGeneration token={0},target={0};
    if(!owner || !window || !read || window->after<0 || window->through<window->after ||
        !r2_evidence_generation_valid(&window->generation) ||
        !r2_ci_handoff_binding(queue,index,&token,&target) ||
        memcmp(token.bytes,owner->queue.bytes,16) || memcmp(target.bytes,owner->target.bytes,16) ||
        r2_ci_turn_scan_mode(index,window->id,&token)) return -1;
    R2CITurnQueueVisit visit={.queue=queue,.read=read,.source=source,.token=token,.target=target,
        .journal=r2_evidence_generation_valid(&owner->journal)?&owner->journal:NULL};
    if(!r2_ci_turn_queue_binding_matches(index,&visit)) return -1;
    R2CITurnObservation observed={0};
    R2CITurnQueueRead observation={.index=index,.visit=&visit,.discovery=discovery};
    if(r2_ci_turn_scan_observe(index,window,r2_ci_turn_queue_read_bound,&observation,
        r2_ci_turn_queue_visit,&visit,&observed) ||
        !r2_ci_turn_queue_binding_matches(index,&visit) ||
        r2_ci_turn_scan_mode(index,window->id,&token)) return -1;
    window->after=observed.next;
    return observed.visited_turn;
}

static inline int r2_ci_turn_queue_recent_step(sqlite3 *queue,sqlite3 *index,
    const R2CICoordinator *owner,R2CITurnScan *window,R2CISourceReader read,void *source)
{return r2_ci_turn_queue_recent_step_readers(queue,index,owner,window,read,NULL,source);}

static inline int r2_ci_turn_queue_scan_step(sqlite3 *queue,sqlite3 *index,
    int64_t scan,R2CISourceReader read,void *source)
{return r2_ci_turn_queue_scan_step_bound(queue,index,NULL,scan,read,source);}
#endif
