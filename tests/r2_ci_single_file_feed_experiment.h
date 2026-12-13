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
    if(!bounds || r2_ci_single_file_begin_write(db,expected)) return R2_CI_FEED_ERROR;
    int64_t id=0;
    R2CIFeedResult n=r2_ci_turn_feed_select_using_tx(db,&expected->lineage.queue,bounds,
        r2_ci_single_file_index_layout,expected,r2_ci_single_file_index_layout,expected,&id);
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
    if(r2_ci_turn_scan_observe(db,&s,r2_ci_single_file_scan_read_bound,&visit,
        r2_ci_single_file_scan_visit,&visit,&observed) ||
        r2_ci_single_file_begin_write(db,expected)) return -1;
    int ok=!r2_ci_turn_scan_checkpoint_using_tx(db,&s,observed.next,observed.done,observed.gap,
        &expected->lineage.queue,1,r2_ci_single_file_index_layout,expected,
        r2_ci_single_file_index_layout,expected);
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
#endif
