#ifndef R2_CI_SINGLE_FILE_FEED_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_FEED_EXPERIMENT_H
#include "r2_ci_single_file_foreground_experiment.h"
#include "r2_ci_turn_feed.h"

/* A fixture owner supplies observed native bounds and readers. This
 * adapter never reads native paths directly or claims global coverage. */
static inline int r2_ci_single_file_scan_read(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t id,R2CITurnScan *out)
{
    if(!out) return -1;
    *out=(R2CITurnScan){0};
    if(!db || !expected || id<=0 || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CITurnScan s={0};
    int n=r2_ci_turn_scan_read_using_tx(db,id,r2_ci_single_file_index_layout,expected,&s);
    if(n==1 && r2_ci_turn_scan_mode(db,id,&expected->lineage.queue)) n=-1;
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n==1) *out=s;
    return n;
}

static inline R2CIFeedResult r2_ci_single_file_feed_select(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2EvidenceBounds *bounds,int64_t *out)
{
    if(!out) return R2_CI_FEED_ERROR;
    *out=0;
    R2CISingleOwnedPrefix cut={0};
    if(!bounds || r2_ci_single_file_begin_prefix(db,expected,&cut)) return R2_CI_FEED_ERROR;
    int64_t id=0;
    R2CIFeedResult n=r2_ci_turn_feed_select_using_tx(db,&expected->lineage.queue,bounds,
        r2_ci_single_file_owned_prefix_layout,&cut,r2_ci_single_file_owned_prefix_layout,&cut,&id);
    if(r2_ci_single_file_finish_write(db,expected,n!=R2_CI_FEED_ERROR)) return R2_CI_FEED_ERROR;
    if(n==R2_CI_FEED_ATTACH) *out=id;
    return n;
}

static inline int r2_ci_single_file_scan_begin(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2EvidenceBounds *bounds,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!bounds || bounds->owner!=R2_EVIDENCE_LIFE_LOG || bounds->through<0 ||
        bounds->excluded_nonpositive<0 || !r2_evidence_generation_valid(&bounds->generation) ||
        r2_ci_single_file_begin_write(db,expected)) return -1;
    int64_t id=0;
    int ok=!r2_ci_turn_scan_begin_range_using_tx(db,&bounds->generation,0,bounds->through,
        &expected->lineage.queue,r2_ci_single_file_index_layout,expected,&id);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;
    *out=id;return 0;
}

typedef struct {
    sqlite3 *db;
    const R2CISingleFileExpected *expected;
    R2CISourceReader read,discovery;
    void *source;
} R2CISingleScanVisit;

static inline int r2_ci_single_file_scan_read_bound(void *context,R2EvidenceOwner owner,
    int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    R2CISingleScanVisit *v=context;
    if(!v || !out || !v->read || !sqlite3_get_autocommit(v->db)) return -1;
    R2CICoordinator binding={0};
    if(r2_ci_single_file_binding_snapshot(v->db,v->expected,&binding,NULL)) return -1;
    R2CISourceReader reader=v->discovery?v->discovery:v->read;
    int n=reader(v->source,owner,after,through,limit,out);
    if((n==0 || n==R2_EVIDENCE_PAYLOAD_TOO_LARGE) &&
        r2_ci_single_file_binding_snapshot(v->db,v->expected,&binding,NULL)) {
        r2_evidence_scoped_release(out);return -1;
    }
    return n;
}

static inline int r2_ci_single_file_scan_visit(sqlite3 *db,const R2EvidenceScopedPage *page,void *context)
{
    R2CISingleScanVisit *v=context;
    if(!v || db!=v->db || !page || page->page.count!=1 || !page->page.records ||
        !r2_ci_turn_valid(page->page.records)) return -1;
    R2EvidenceKey key={page->generation,R2_EVIDENCE_LIFE_LOG,page->page.records[0].id};
    R2CITurnBridge admitted={0};
    return r2_ci_single_file_turn_publish(db,v->expected,&key,v->read,v->source,&admitted)==R2_CI_TURN_OK &&
        admitted.job>0?0:-1;
}

/* Admission commits before the exact scan checkpoint. An interruption
 * can replay the same operation without duplicating a queue job. */
static inline int r2_ci_single_file_scan_step(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t scan,R2CISourceReader read,R2CISourceReader discovery,void *source)
{
    R2CITurnScan s={0};
    if(!read || r2_ci_single_file_scan_read(db,expected,scan,&s)!=1) return -1;
    if(s.done) return 1;
    R2CISingleScanVisit visit={db,expected,read,discovery,source};
    R2CITurnObservation observed={0};
    R2CISingleOwnedPrefix cut={0};
    if(r2_ci_turn_scan_observe(db,&s,r2_ci_single_file_scan_read_bound,&visit,
        r2_ci_single_file_scan_visit,&visit,&observed) ||
        r2_ci_single_file_begin_prefix(db,expected,&cut)) return -1;
    int ok=!r2_ci_turn_scan_checkpoint_using_tx(db,&s,observed.next,observed.done,observed.gap,
        &expected->lineage.queue,1,r2_ci_single_file_owned_prefix_layout,&cut,
        r2_ci_single_file_owned_prefix_layout,&cut);
    return r2_ci_single_file_finish_write(db,expected,ok)?-1:observed.done;
}

/* Recent visits are supplemental only and never alter the durable scan
 * or certify coverage. The supplied window must be within the scan. */
static inline int r2_ci_single_file_recent_step(sqlite3 *db,const R2CISingleFileExpected *expected,
    R2CITurnScan *window,R2CISourceReader read,R2CISourceReader discovery,void *source)
{
    R2CITurnScan actual={0};
    if(!window || !read || window->after<0 || window->through<window->after ||
        r2_ci_single_file_scan_read(db,expected,window->id,&actual)!=1 ||
        window->through>actual.through || memcmp(window->generation.bytes,actual.generation.bytes,16)) return -1;
    R2CISingleScanVisit visit={db,expected,read,discovery,source};
    R2CITurnObservation observed={0};
    if(r2_ci_turn_scan_observe(db,window,r2_ci_single_file_scan_read_bound,&visit,
        r2_ci_single_file_scan_visit,&visit,&observed) ||
        r2_ci_single_file_scan_read(db,expected,window->id,&actual)!=1 ||
        window->through>actual.through || memcmp(window->generation.bytes,actual.generation.bytes,16)) return -1;
    window->after=observed.next;
    return observed.visited_turn;
}

/* The supplemental cursor is allowed beyond the durable historical
 * range only under an independently observed native high-water. Read
 * both the selected ID and its exact range in one bound snapshot. */
static inline int r2_ci_single_file_feed_snapshot(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t requested,R2CITurnScan *out,int *manual)
{
    if(!out || !manual) return -1;
    *out=(R2CITurnScan){0};*manual=0;
    if(!db || !expected || requested<0 || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t selected=0;
    int n=r2_ci_single_file_current_tx(db,expected)?
        r2_ci_turn_feed_selected_tx(db,&expected->lineage.queue,&selected):-1;
    int64_t id=requested?requested:selected;
    R2CITurnScan durable={0};
    int m=!n || id!=selected;
    if(n>=0 && id) {
        n=r2_ci_turn_scan_read_using_tx(db,id,r2_ci_single_file_index_layout,expected,&durable);
        if(n!=1 || r2_ci_turn_scan_mode(db,id,&expected->lineage.queue)) n=-1;
    }
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n==1) {*out=durable;*manual=m;}
    return n;
}

static inline int r2_ci_single_file_scan_same(const R2CITurnScan *a,const R2CITurnScan *b)
{
    return a->id==b->id && a->after==b->after && a->through==b->through && a->done==b->done &&
        !memcmp(a->generation.bytes,b->generation.bytes,16);
}

/* Unlike the detached bounded helper, the original host has an actual
 * native bounds reader. A supplemental visit never advances ci_turn_scan
 * or creates a gap checkpoint. Only queue admission may commit. */
static inline int r2_ci_single_file_recent_observed(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CITurnScan *durable,int manual,R2CITurnScan *window,
    R2CISourceReader read,R2CISourceReader discovery,void *source)
{
    R2CITurnScan actual={0};int mode=0;
    if(!durable || !window || !read || window->id!=durable->id || window->done ||
        window->after<durable->after || window->through<durable->through ||
        window->after<0 || window->through<window->after ||
        memcmp(window->generation.bytes,durable->generation.bytes,16) ||
        r2_ci_single_file_feed_snapshot(db,expected,window->id,&actual,&mode)!=1 ||
        mode!=manual || !r2_ci_single_file_scan_same(durable,&actual)) return -1;
    R2CISingleScanVisit visit={db,expected,read,discovery,source};
    R2CITurnObservation observed={0};
    if(r2_ci_turn_scan_observe(db,window,r2_ci_single_file_scan_read_bound,&visit,
        r2_ci_single_file_scan_visit,&visit,&observed) ||
        r2_ci_single_file_feed_snapshot(db,expected,window->id,&actual,&mode)!=1 ||
        mode!=manual || !r2_ci_single_file_scan_same(durable,&actual)) return -1;
    window->after=observed.next;
    return observed.visited_turn;
}

static inline int r2_ci_single_file_gap_visit(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2EvidenceBounds *bounds,R2CIFeedResult *feed_state,R2CITurnGapCursor *out)
{
    if(!out || !feed_state) return -1;
    *out=(R2CITurnGapCursor){0};*feed_state=R2_CI_FEED_IDLE;
    if(r2_ci_single_file_begin_write(db,expected)) return -1;
    R2CITurnGapCursor cursor={0};R2CIFeedResult state=R2_CI_FEED_IDLE;
    int n=r2_ci_turn_gap_visit_using_tx(db,&expected->lineage,bounds,&state,&cursor,
        r2_ci_single_file_index_layout,expected);
    if(r2_ci_single_file_finish_write(db,expected,n>=0)) return -1;
    *out=cursor;*feed_state=state;return n;
}

/* Exact selected feed, historical scan, and unresolved gap all belong
 * to the same logical queue. Refuse repaired or foreign gaps before
 * native access. Bounds are observed by the fixture caller. */
static inline int r2_ci_single_file_gap_boundary_tx(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CITurnGapCursor *cursor,const R2EvidenceBounds *bounds,int64_t *selected,R2EvidenceKey *key)
{
    if(!selected || !key) return -1;
    *selected=0;*key=(R2EvidenceKey){0};
    if(!db || !expected || !cursor || cursor->scan<=0 || cursor->native<=0 ||
        !bounds || bounds->owner!=R2_EVIDENCE_LIFE_LOG || bounds->through<0 ||
        bounds->excluded_nonpositive<0 || !r2_evidence_generation_valid(&bounds->generation) ||
        sqlite3_get_autocommit(db) || !r2_ci_single_file_current_tx(db,expected)) return -1;
    int64_t feed=0;
    int n=r2_ci_turn_feed_selected_tx(db,&expected->lineage.queue,&feed);
    if(n<=0) return n;
    R2CITurnScan latest={0},scan={0};
    if(r2_ci_turn_scan_read_using_tx(db,feed,r2_ci_single_file_index_layout,expected,&latest)!=1 ||
        r2_ci_turn_scan_read_using_tx(db,cursor->scan,r2_ci_single_file_index_layout,expected,&scan)!=1 ||
        r2_ci_turn_scan_mode(db,cursor->scan,&expected->lineage.queue)) return -1;
    if(bounds->through<latest.through || scan.after<cursor->native ||
        memcmp(latest.generation.bytes,bounds->generation.bytes,16) ||
        memcmp(scan.generation.bytes,bounds->generation.bytes,16)) return 0;
    n=r2_ci_turn_scan_gap_exact_tx(db,cursor->scan,cursor->native);
    if(n<=0) return n;
    *selected=feed;*key=(R2EvidenceKey){scan.generation,R2_EVIDENCE_LIFE_LOG,cursor->native};
    return 1;
}

/* Retain the existing two durable boundaries: queue admission and
 * repair bookmark. Read back the actual queue job and observed revision
 * in the second transaction; a repaired_job number alone is not proof. */
static inline int r2_ci_single_file_gap_repair(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CITurnGapCursor *cursor,const R2EvidenceBounds *bounds,R2CISourceReader read,void *source)
{
    if(!db || !expected || !read || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t selected=0;R2EvidenceKey key={0};
    int n=r2_ci_single_file_gap_boundary_tx(db,expected,cursor,bounds,&selected,&key);
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n!=1) return n;
    R2EvidenceScopedPage page={0};
    R2CIResolution resolution=r2_ci_resolve_key(read,source,&key,&page);
    int complete=resolution==R2_CI_RESOLVED && r2_ci_turn_valid(page.page.records);
    r2_evidence_scoped_release(&page);
    R2CICoordinator binding={0};
    if(r2_ci_single_file_binding_snapshot(db,expected,&binding,NULL)) return -1;
    if(!complete) return 0;
    R2CITurnBridge admitted={0};
    R2CITurnResult rc=r2_ci_single_file_turn_publish(db,expected,&key,read,source,&admitted);
    if(rc!=R2_CI_TURN_OK) return rc==R2_CI_TURN_ERROR?-1:0;
    if(r2_ci_single_file_begin_write(db,expected)) return -1;
    int64_t current_feed=0;
    R2EvidenceKey current_key={0};R2CIJob job={0};R2CIRevision current={0};
    int found=r2_ci_single_file_gap_boundary_tx(db,expected,cursor,bounds,&current_feed,&current_key);
    int ok=found==1 && current_feed==selected && r2_evidence_key_equal(&key,&current_key) &&
        r2_ci_job_read_using_tx(db,admitted.job,r2_ci_single_file_queue_identity,expected,&job)==1 &&
        r2_ci_revision_matches(&job.input,&admitted.receipt) &&
        job.input.observation<=admitted.receipt.observation &&
        r2_ci_single_file_current_revision_tx(db,&admitted.receipt,&current) &&
        r2_ci_registry_dependency_tx(db,&admitted.receipt)==R2_CI_RESOLVED &&
        !r2_ci_turn_gap_save_using_tx(db,&expected->lineage,cursor,&key,admitted.job,
            r2_ci_single_file_index_layout,expected);
    return r2_ci_single_file_finish_write(db,expected,ok)?-1:1;
}
#endif
