#ifndef R2_CI_RECURRENT_H
#define R2_CI_RECURRENT_H
#include "r2_ci_coordinator.h"
#include "r2_ci_attention.h"
#include "r2_ci_prospective_scan.h"
#include "r2_ci_turn_queue_scan.h"
#include "r2_ci_knowledge_attention.h"
#include "r2_ci_workspace_refresh.h"
#include "r2_ci_concept_selection.h"

/* Optional extension of the existing cooperative coordinator. One call
 * attempts one discovery page or an optionally paired maintenance visit. The caller
 * owns scheduling, foreground priority, all connections and the result.
 * No new worker, inference, action execution or reminder consumption.
 * Cursors are disposable; durable threads and triggers remain in work. */
typedef enum {
    R2_CI_RECURRENT_MAINTENANCE=1,
    R2_CI_RECURRENT_ATTENTION,
    R2_CI_RECURRENT_PROSPECTIVE,
    R2_CI_RECURRENT_SOURCE,
    R2_CI_RECURRENT_KNOWLEDGE,
    R2_CI_RECURRENT_REFRESH,
    R2_CI_RECURRENT_CONCEPT,
    R2_CI_RECURRENT_CONCEPT_SOURCE
} R2CIRecurrentLane;
typedef enum {
    R2_CI_RECURRENT_IDLE=0,
    R2_CI_RECURRENT_PROGRESS,
    R2_CI_RECURRENT_BLOCKED,
    R2_CI_RECURRENT_YIELDED
} R2CIRecurrentStatus;
typedef struct {int64_t after,through;} R2CIRecurrentCursor;
typedef struct {
    R2CICoordinator maintenance;
    R2CIRecurrentLane next;
    R2CIRecurrentCursor attention,prospective;
    int64_t turn_scan; /* optional durable scan ID; no new source owner */
    R2CISourceReader turn_discovery; /* optional owner-filtered range reader only */
    R2CIKnowledgeKind knowledge_next; /* zero: original coordinator contract */
    R2CIRecurrentCursor hypotheses,associations,refresh,concepts;
    int concept_enabled, pair_maintenance;
    int recent_queue_work; /* one extra paired visit for supplemental admission */
    unsigned narrow_discovery,incomplete_discovery;
    R2CIConceptSelection selection;
} R2CIRecurrent;
typedef struct {
    R2CIRecurrentLane lane;
    R2CIRecurrentStatus status;
    int sweep_complete;
    R2CIPageFault fault; /* failed record, not a successful page */
    R2CIKnowledgeKind knowledge_kind; /* discriminates discovery IDs */
    union {
        R2CITick maintenance;
        R2CIAttentionPage attention;
        R2CITriggerPage prospective;
        R2CITurnScan source;
        R2CIKnowledgePage knowledge;
        R2CICueRefresh refresh;
        R2CIConceptPage concepts;
        struct {
            int64_t thread,version,candidate;
            size_t attempted,total;
            R2CIConceptRefreshResult result;
        } concept_source;
    } page;
} R2CIRecurrentStep;

static inline int r2_ci_recurrent_init(R2CIRecurrent *r,sqlite3 *work,sqlite3 *queue,sqlite3 *index)
{
    if(!r) return -1;
    *r=(R2CIRecurrent){0};
    if(r2_ci_coordinator_init(&r->maintenance,work,queue,index)) return -1;
    r->next=R2_CI_RECURRENT_MAINTENANCE;
    return 0;
}
/* Explicitly attach one already admitted queue-bound scan. On restart
 * the owner may attach the durable ID again. Do not replace unfinished
 * discovery with a different scan or silently restart a full-history pass. */
static inline int r2_ci_recurrent_attach_turn_scan(R2CIRecurrent *r,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t scan)
{
    R2CICoordinator actual={0};R2CITurnScan s={0};
    if(!r || scan<=0 || (r->turn_scan && r->turn_scan!=scan) ||
        r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(&r->maintenance,&actual) ||
        r2_ci_turn_scan_read(index,scan,&s)!=1 ||
        r2_ci_turn_scan_mode(index,scan,&actual.queue)) return -1;
    r->turn_scan=scan;return 0;
}
/* Opt in only after additive associative schemas have been prepared.
 * Repeated activation retains the current scan position. */
static inline int r2_ci_recurrent_enable_knowledge(R2CIRecurrent *r,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index)
{
    R2CICoordinator actual={0};sqlite3_stmt *st=NULL;
    if(!r || r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(&r->maintenance,&actual)) return -1;
    int rc=sqlite3_prepare_v2(index,"SELECT c.id,e.candidate,r.edge_ref,a.revision FROM main.ci_candidate c JOIN main.ci_candidate_evidence e ON e.candidate=c.id CROSS JOIN main.ci_relation r LEFT JOIN main.ci_association a ON a.edge_ref=r.edge_ref LIMIT 0;",-1,&st,NULL);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_OK) return -1;
    if(!r->knowledge_next) r->knowledge_next=R2_CI_KNOWLEDGE_HYPOTHESIS;
    return 0;
}
/* Concept continuation uses the already prepared workspace and knowledge
 * lanes. Opt in explicitly, retaining all existing cursors. */
static inline int r2_ci_recurrent_enable_concepts(R2CIRecurrent *r,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index)
{
    R2CICoordinator actual={0};sqlite3_stmt *st=NULL;
    if(!r || r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(&r->maintenance,&actual)) return -1;
    int rc=sqlite3_prepare_v2(work,"SELECT thread,version,candidate,target,journal,format,digest FROM main.ci_concept_checkpoint LIMIT 0;",-1,&st,NULL);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_OK ||
        r2_ci_recurrent_enable_knowledge(r,work,queue,index)) return -1;
    r->concept_enabled=1;return 0;
}
/* Select one discovered thread explicitly. The selection remains owned
 * by the caller until released, even when a refresh fails or completes.
 * This is not a queue for a second inference worker. */
static inline R2CIConceptRefreshResult r2_ci_recurrent_select_concept(R2CIRecurrent *r,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t thread,int64_t version)
{
    if(!r || !r->concept_enabled || r->selection.thread) return R2_CI_CONCEPT_REFRESH_ERROR;
    return r2_ci_concept_selection_begin(&r->maintenance,work,queue,index,thread,version,&r->selection);
}
static inline void r2_ci_recurrent_release_concept(R2CIRecurrent *r)
{
    if(!r) return;
    r->selection=(R2CIConceptSelection){0};
    if(r->next==R2_CI_RECURRENT_CONCEPT_SOURCE) r->next=R2_CI_RECURRENT_MAINTENANCE;
}
static inline int r2_ci_recurrent_cursor_valid(R2CIRecurrentCursor c)
{return c.after>=0 && c.through>=c.after && (!c.through || c.after<c.through);}
static inline int r2_ci_recurrent_page_valid(const R2CICoordinator *c,
    const R2EvidenceGeneration *work,const R2EvidenceGeneration *target,
    R2CIRecurrentCursor cursor,int64_t next,size_t count,size_t limit,int more)
{
    return !memcmp(c->workspace.bytes,work->bytes,16) &&
        !memcmp(c->target.bytes,target->bytes,16) &&
        count<=limit && (more==0 || more==1) &&
        (count?next>cursor.after && next<=cursor.through:next==cursor.after) &&
        (!more || (count==limit && next<cursor.through));
}
static inline void r2_ci_recurrent_advance(R2CIRecurrentCursor *c,
    int64_t next,int more)
{
    if(more) c->after=next;
    else *c=(R2CIRecurrentCursor){0};
}

enum {
    R2_CI_DISCOVERY_ATTENTION=1u,
    R2_CI_DISCOVERY_PROSPECTIVE=2u,
    R2_CI_DISCOVERY_HYPOTHESIS=4u,
    R2_CI_DISCOVERY_ASSOCIATION=8u,
    R2_CI_DISCOVERY_REFRESH=16u,
    R2_CI_DISCOVERY_CONCEPT=32u
};

/* A failed page does not expose its prefix. When a later item failed,
 * revisit the same range one item at a time, preserving earlier healthy
 * results. When its first selected item failed, advance only that visit.
 * The failed item's durable state is unchanged and the next round retries
 * it. Unknown/global failures retain the cursor. A sweep containing a
 * failed visit is never reported as successfully complete. */
static inline void r2_ci_recurrent_discovery_fault(R2CIRecurrent *r,R2CIRecurrentCursor *saved,
    R2CIRecurrentCursor scan,unsigned mask,size_t limit,R2CIPageFault fault,R2CIRecurrentStep *out)
{
    out->status=R2_CI_RECURRENT_BLOCKED;
    if(!r2_ci_recurrent_cursor_valid(scan)) return;
    *saved=scan;
    if(fault.id<=scan.after || fault.id>scan.through || fault.before>=limit) return;
    out->fault=fault;
    if(fault.before) {
        r->narrow_discovery|=mask;
        return;
    }
    if(fault.id<scan.through) {
        saved->after=fault.id;
        r->incomplete_discovery|=mask;
        r->narrow_discovery&=~mask;
    } else {
        *saved=(R2CIRecurrentCursor){0};
        r->incomplete_discovery&=~mask;
        r->narrow_discovery&=~mask;
    }
}

static inline size_t r2_ci_recurrent_discovery_limit(const R2CIRecurrent *r,unsigned mask,size_t limit)
{
    return (r->narrow_discovery&mask)?1:limit;
}

static inline void r2_ci_recurrent_discovery_advance(R2CIRecurrent *r,R2CIRecurrentCursor *saved,
    R2CIRecurrentCursor scan,unsigned mask,int64_t next,int more,R2CIRecurrentStep *out)
{
    r2_ci_recurrent_advance(&scan,next,more);*saved=scan;
    out->sweep_complete=!more && !(r->incomplete_discovery&mask);
    if(!more) {
        r->incomplete_discovery&=~mask;
        r->narrow_discovery&=~mask;
    }
}

/* Fair across lanes and across finite high-water sweeps. Newly inserted
 * IDs above the captured maximum enter a later sweep, rather than
 * extending this one indefinitely. Pages may observe different workspace
 * generations; this is discovery, not a consistent global ranking.
 * Repeated results are intentional until the owner changes their state.
 * On a failed page rotate to the next lane; only a known first failed
 * record advances its visit position, not any durable evidence state.
 * A successful page is metadata only: recheck versions and resolve native
 * dependencies before reconsidering a thread. A unit is not a time limit.
 * Return -1 for invalid inputs/binding; otherwise inspect status. */
/* Maintenance budgets are cooperative opportunities, not wall-clock
 * guarantees. Supplemental recent admission gets one bounded boost. */
static inline size_t r2_ci_recurrent_maintenance_budget(const R2CIRecurrent *r)
{return r->pair_maintenance?(r->recent_queue_work?4u:2u):1u;}

static inline int r2_ci_recurrent_step(R2CIRecurrent *r,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    R2CISourceReader read,void *source,int64_t now,size_t limit,
    R2CIYield yield,void *yield_ctx,R2CIRecurrentStep *out)
{
    if(!out) return -1;
    *out=(R2CIRecurrentStep){0};
    if(!r || !read || now<0 || !limit || limit>R2_CI_THREAD_PAGE_MAX || limit>R2_CI_TRIGGER_PAGE_MAX ||
        r->turn_scan<0 || r->next<R2_CI_RECURRENT_MAINTENANCE || r->next>R2_CI_RECURRENT_CONCEPT_SOURCE ||
        (r->selection.thread && !r->concept_enabled) ||
        (r->next==R2_CI_RECURRENT_CONCEPT_SOURCE &&
            (!r->selection.thread || r->selection.result!=R2_CI_CONCEPT_REFRESH_PROGRESS)) ||
        (r->concept_enabled!=0 && r->concept_enabled!=1) ||
        (r->concept_enabled && !r->knowledge_next) ||
        (r->next==R2_CI_RECURRENT_CONCEPT && !r->concept_enabled) ||
        !r2_ci_recurrent_cursor_valid(r->concepts) ||
        ((r->next==R2_CI_RECURRENT_KNOWLEDGE || r->next==R2_CI_RECURRENT_REFRESH) && !r->knowledge_next) ||
        !r2_ci_recurrent_cursor_valid(r->refresh) ||
        (unsigned)r->knowledge_next>R2_CI_KNOWLEDGE_ASSOCIATION ||
        !r2_ci_recurrent_cursor_valid(r->hypotheses) || !r2_ci_recurrent_cursor_valid(r->associations) ||
        (r->next==R2_CI_RECURRENT_SOURCE && !r->turn_scan) ||
        !r2_ci_recurrent_cursor_valid(r->attention) || !r2_ci_recurrent_cursor_valid(r->prospective)) return -1;
    if(yield && yield(yield_ctx)) {out->status=R2_CI_RECURRENT_YIELDED;return 0;}
    R2CICoordinator actual={0};
    if(r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(&r->maintenance,&actual)) return -1;
    if(yield && yield(yield_ctx)) {out->status=R2_CI_RECURRENT_YIELDED;return 0;}
    R2CIRecurrentLane lane=r->next;
    out->lane=lane;
    if(lane==R2_CI_RECURRENT_CONCEPT_SOURCE) r->next=R2_CI_RECURRENT_MAINTENANCE;
    else if(lane==R2_CI_RECURRENT_CONCEPT) r->next=r->selection.thread &&
        r->selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS?R2_CI_RECURRENT_CONCEPT_SOURCE:R2_CI_RECURRENT_MAINTENANCE;
    else if(lane==R2_CI_RECURRENT_REFRESH) r->next=r->concept_enabled?R2_CI_RECURRENT_CONCEPT:R2_CI_RECURRENT_MAINTENANCE;
    else if(lane==R2_CI_RECURRENT_KNOWLEDGE) r->next=R2_CI_RECURRENT_REFRESH;
    else if(lane==R2_CI_RECURRENT_SOURCE || (lane==R2_CI_RECURRENT_PROSPECTIVE && !r->turn_scan))
        r->next=r->knowledge_next?R2_CI_RECURRENT_KNOWLEDGE:R2_CI_RECURRENT_MAINTENANCE;
    else r->next=(R2CIRecurrentLane)(lane+1);
    if(lane==R2_CI_RECURRENT_CONCEPT_SOURCE) {
        R2CIConceptSelection *s=&r->selection;
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_step_mode(&r->maintenance,work,queue,index,s,read,source,1);
        out->page.concept_source.thread=s->thread;
        out->page.concept_source.version=s->version;
        out->page.concept_source.candidate=s->refresh.sources.candidate;
        out->page.concept_source.attempted=s->refresh.next;
        out->page.concept_source.total=s->refresh.sources.count;
        out->page.concept_source.result=rc;
        out->status=rc==R2_CI_CONCEPT_REFRESH_PROGRESS || rc==R2_CI_CONCEPT_REFRESH_COMPLETE?
            R2_CI_RECURRENT_PROGRESS:R2_CI_RECURRENT_BLOCKED;
        out->sweep_complete=rc==R2_CI_CONCEPT_REFRESH_COMPLETE;
        return 0;
    }
    if(lane==R2_CI_RECURRENT_CONCEPT) {
        /* Discovery offers continuations to the one selected-thread
         * owner. While that owner is occupied, consuming a page would
         * silently discard other opportunities. Keep the high-water
         * mark and fault-narrowing state intact; the source lane and
         * every other maintenance lane still advance as usual. */
        if(r->selection.thread) {
            out->status=R2_CI_RECURRENT_IDLE;
            return 0;
        }
        R2CIRecurrentCursor scan=r->concepts;
        if(!scan.through && (r2_ci_scalar(work,"SELECT coalesce(max(thread),0) FROM main.ci_concept_checkpoint;",&scan.through) || scan.through<0)) {
            out->status=R2_CI_RECURRENT_BLOCKED;return 0;
        }
        unsigned mask=R2_CI_DISCOVERY_CONCEPT;
        size_t cap=r2_ci_recurrent_discovery_limit(r,mask,limit);
        R2CIConceptPage p={0};R2CIPageFault fault={0};
        int rc=r2_ci_concept_page_observed(&r->maintenance,work,queue,index,scan.after,scan.through,cap,&p,&fault);
        if(rc || !r2_ci_recurrent_page_valid(&r->maintenance,&p.workspace,&p.target,scan,p.next_after,p.count,cap,p.has_more)) {
            r2_ci_recurrent_discovery_fault(r,&r->concepts,scan,mask,cap,rc?fault:(R2CIPageFault){0},out);return 0;
        }
        r2_ci_recurrent_discovery_advance(r,&r->concepts,scan,mask,p.next_after,p.has_more,out);
        out->page.concepts=p;
        out->status=p.count?R2_CI_RECURRENT_PROGRESS:R2_CI_RECURRENT_IDLE;
        return 0;
    }
    if(lane==R2_CI_RECURRENT_REFRESH) {
        R2CIRecurrentCursor scan=r->refresh;
        if(!scan.through && (r2_ci_scalar(work,"SELECT next_id-1 FROM main.ci_workspace_meta WHERE id=1;",&scan.through) || scan.through<0)) {
            out->status=R2_CI_RECURRENT_BLOCKED;return 0;
        }
        R2CICueRefresh v={0};R2CIPageFault fault={0};
        int rc=r2_ci_workspace_refresh_next_observed(&r->maintenance,work,queue,index,scan.after,scan.through,read,source,&v,&fault);
        if(rc<0 || rc>1 || (rc==1 && (v.activation<=scan.after || v.activation>scan.through)) ||
            (rc==0 && v.activation) || memcmp(v.workspace.bytes,r->maintenance.workspace.bytes,16) ||
            memcmp(v.target.bytes,r->maintenance.target.bytes,16)) {
            if(rc>=0 || !sqlite3_get_autocommit(work) || !sqlite3_get_autocommit(queue) || !sqlite3_get_autocommit(index))
                fault=(R2CIPageFault){0};
            r2_ci_recurrent_discovery_fault(r,&r->refresh,scan,R2_CI_DISCOVERY_REFRESH,1,fault,out);return 0;
        }
        int more=rc==1 && v.activation<scan.through;
        r2_ci_recurrent_discovery_advance(r,&r->refresh,scan,R2_CI_DISCOVERY_REFRESH,v.activation,more,out);
        out->page.refresh=v;
        out->status=rc==1?R2_CI_RECURRENT_PROGRESS:R2_CI_RECURRENT_IDLE;
        return 0;
    }
    if(lane==R2_CI_RECURRENT_KNOWLEDGE) {
        R2CIKnowledgeKind kind=r->knowledge_next;
        out->knowledge_kind=kind;
        r->knowledge_next=kind==R2_CI_KNOWLEDGE_HYPOTHESIS?R2_CI_KNOWLEDGE_ASSOCIATION:R2_CI_KNOWLEDGE_HYPOTHESIS;
        R2CIRecurrentCursor *saved=kind==R2_CI_KNOWLEDGE_HYPOTHESIS?&r->hypotheses:&r->associations;
        R2CIRecurrentCursor scan=*saved;
        if(!scan.through && (r2_ci_scalar(index,kind==R2_CI_KNOWLEDGE_HYPOTHESIS?
            "SELECT coalesce(max(id),0) FROM main.ci_candidate;":
            "SELECT coalesce(max(edge_ref),0) FROM main.ci_relation;",&scan.through) || scan.through<0)) {
            out->status=R2_CI_RECURRENT_BLOCKED;return 0;
        }
        unsigned mask=kind==R2_CI_KNOWLEDGE_HYPOTHESIS?R2_CI_DISCOVERY_HYPOTHESIS:R2_CI_DISCOVERY_ASSOCIATION;
        size_t cap=r2_ci_recurrent_discovery_limit(r,mask,limit);
        R2CIKnowledgePage p={0};R2CIPageFault fault={0};
        int rc=r2_ci_knowledge_page_observed(work,index,kind,scan.after,scan.through,cap,&p,&fault);
        if(rc || p.kind!=kind || !r2_ci_recurrent_page_valid(&r->maintenance,&p.workspace,&p.target,scan,p.next_after,p.count,cap,p.has_more)) {
            r2_ci_recurrent_discovery_fault(r,saved,scan,mask,cap,rc?fault:(R2CIPageFault){0},out);return 0;
        }
        r2_ci_recurrent_discovery_advance(r,saved,scan,mask,p.next_after,p.has_more,out);
        out->page.knowledge=p;
        out->status=p.count?R2_CI_RECURRENT_PROGRESS:R2_CI_RECURRENT_IDLE;
        return 0;
    }
    if(lane==R2_CI_RECURRENT_SOURCE) {
        int rc=r2_ci_turn_queue_scan_step_readers(queue,index,&r->maintenance,r->turn_scan,
            read,r->turn_discovery,source);
        if(rc<0 || r2_ci_turn_scan_read(index,r->turn_scan,&out->page.source)!=1 ||
            out->page.source.done!=(rc==1)) {
            out->status=R2_CI_RECURRENT_BLOCKED;return 0;
        }
        out->status=R2_CI_RECURRENT_PROGRESS;
        out->sweep_complete=rc==1;
        if(rc==1) r->turn_scan=0;
        return 0;
    }
    if(lane==R2_CI_RECURRENT_MAINTENANCE) {
        R2CITick t={0};
        size_t budget=r2_ci_recurrent_maintenance_budget(r);
        if(r2_ci_coordinator_tick(&r->maintenance,work,queue,index,read,source,budget,yield,yield_ctx,&t)) {
            *out=(R2CIRecurrentStep){0};r->next=lane;return -1;
        }
        out->page.maintenance=t;
        if(!t.yielded || t.attempted>=2) r->recent_queue_work=0;
        if(t.yielded && !t.attempted) {r->next=lane;out->status=R2_CI_RECURRENT_YIELDED;return 0;}
        int progressed=t.delivery_steps || t.acknowledged || t.deferred || t.superseded;
        out->status=t.blocked?R2_CI_RECURRENT_BLOCKED:
            progressed?R2_CI_RECURRENT_PROGRESS:R2_CI_RECURRENT_IDLE;
        return 0;
    }
    R2CIRecurrentCursor *saved=lane==R2_CI_RECURRENT_ATTENTION?&r->attention:&r->prospective;
    R2CIRecurrentCursor scan=*saved;
    if(!scan.through && (r2_ci_scalar(work,lane==R2_CI_RECURRENT_ATTENTION?
        "SELECT coalesce(max(id),0) FROM main.ci_thread;":
        "SELECT coalesce(max(id),0) FROM main.ci_trigger;",&scan.through) || scan.through<0)) {
        out->status=R2_CI_RECURRENT_BLOCKED;return 0;
    }
    unsigned mask=lane==R2_CI_RECURRENT_ATTENTION?R2_CI_DISCOVERY_ATTENTION:R2_CI_DISCOVERY_PROSPECTIVE;
    size_t cap=r2_ci_recurrent_discovery_limit(r,mask,limit);
    R2CIPageFault fault={0};
    size_t count=0;int more=0;int64_t next=0;
    if(lane==R2_CI_RECURRENT_ATTENTION) {
        R2CIAttentionPage p={0};
        int rc=r2_ci_attention_page_observed(work,index,scan.after,scan.through,cap,&p,&fault);
        if(rc || !r2_ci_recurrent_page_valid(&r->maintenance,&p.workspace,&p.target,scan,p.next_after,p.count,cap,p.has_more)) {
            r2_ci_recurrent_discovery_fault(r,saved,scan,mask,cap,rc?fault:(R2CIPageFault){0},out);return 0;
        }
        out->page.attention=p;count=p.count;more=p.has_more;next=p.next_after;
    } else {
        R2CITriggerPage p={0};
        int rc=r2_ci_trigger_page_observed(work,index,0,NULL,now,scan.after,scan.through,cap,&p,&fault);
        if(rc || !r2_ci_recurrent_page_valid(&r->maintenance,&p.workspace,&p.target,scan,p.next_after,p.count,cap,p.has_more)) {
            r2_ci_recurrent_discovery_fault(r,saved,scan,mask,cap,rc?fault:(R2CIPageFault){0},out);return 0;
        }
        out->page.prospective=p;count=p.count;more=p.has_more;next=p.next_after;
    }
    r2_ci_recurrent_discovery_advance(r,saved,scan,mask,next,more,out);
    out->status=count?R2_CI_RECURRENT_PROGRESS:R2_CI_RECURRENT_IDLE;
    return 0;
}
#endif
