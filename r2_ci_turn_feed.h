#ifndef R2_CI_TURN_FEED_H
#define R2_CI_TURN_FEED_H
#include "r2_ci_recurrent.h"

/* One persistent append-discovery selection per existing queue. The
 * selected ci_turn_scan remains the actual durable cursor. No duplicate
 * delivery cursor or new physical store. An explicit historical rescan
 * is independent and never advances this append-only watermark. */
typedef enum {
    R2_CI_FEED_ERROR=-1,R2_CI_FEED_IDLE=0,R2_CI_FEED_ATTACH,
    R2_CI_FEED_SOURCE_CHANGED,R2_CI_FEED_REWOUND
} R2CIFeedResult;
static inline int r2_ci_turn_feed_init(sqlite3 *index)
{
    if(!index || !sqlite3_get_autocommit(index) || !r2_ci_schema_ready(index) ||
        sqlite3_exec(index,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(index,"CREATE TABLE IF NOT EXISTS main.ci_turn_feed("
        "queue BLOB PRIMARY KEY NOT NULL CHECK(typeof(queue)='blob' AND length(queue)=16 AND queue<>zeroblob(16)),"
        "scan_id INTEGER NOT NULL REFERENCES ci_turn_scan_queue(scan_id));"
        "CREATE TABLE IF NOT EXISTS main.ci_turn_gap_progress("
        "queue BLOB PRIMARY KEY NOT NULL REFERENCES ci_turn_feed(queue) ON DELETE CASCADE,"
        "scan_id INTEGER NOT NULL CHECK(scan_id>0),"
        "native_id INTEGER NOT NULL CHECK(native_id>0),"
        "through_scan INTEGER NOT NULL CHECK(through_scan>=scan_id));",NULL,NULL,NULL)==SQLITE_OK;
    int64_t column=0;
    if(ok) ok=!r2_ci_scalar(index,
        "SELECT count(*) FROM pragma_table_info('ci_turn_gap_progress','main') WHERE name='through_native';",&column) &&
        (column==1 || (!column && sqlite3_exec(index,
            "ALTER TABLE main.ci_turn_gap_progress ADD COLUMN through_native INTEGER "
            "CHECK(through_native IS NULL OR (typeof(through_native)='integer' AND through_native>0));",
            NULL,NULL,NULL)==SQLITE_OK));
    return r2_ci_finish(index,ok);
}
/* Internal lookup also works inside the feed admission transaction. */
static inline int r2_ci_turn_feed_selected_tx(sqlite3 *index,const R2EvidenceGeneration *queue,int64_t *id)
{
    *id=0;sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,"SELECT scan_id FROM main.ci_turn_feed WHERE queue=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,queue->bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;int64_t value=0;
    if(found) {
        value=sqlite3_column_int64(st,0);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && value>0?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE ||
        (found && r2_ci_turn_scan_mode(index,value,queue))) return -1;
    if(found) *id=value;
    return found;
}
/* Read the existing cursor in a caller-owned transaction. Keep validation
 * identical to the public scanner reader, which requires autocommit. */
static inline int r2_ci_turn_feed_cursor_tx(sqlite3 *index,int64_t id,R2CITurnScan *out)
{
    return r2_ci_turn_scan_read_tx(index,id,out);
}

/* Bounds come from one native Life Log snapshot, outside the destination
 * transaction. A running scan never changes its high-water mark.
 * Completed ranges append from the examined watermark, not zero.
 * Changed generation or a lower observed maximum stops admission;
 * the owner must explicitly reconcile the lineage. This cannot detect
 * in-place edits or a divergent restore with the same high-water mark.
 * The pointer and new range commit atomically; restart reuses the ID.
 * ATTACH means discovery work, not successful consolidation. */
/* Feed selection operates in an already-open write transaction.
 * The queue token and full binding belong to the transaction owner. */
static inline R2CIFeedResult r2_ci_turn_feed_select_using_tx(sqlite3 *index,
    const R2EvidenceGeneration *queue,const R2EvidenceBounds *bounds,
    R2CIIndexBinding layout,const void *layout_expected,R2CIIndexBinding bound,const void *expected,int64_t *scan)
{
    if(!scan) return R2_CI_FEED_ERROR;
    *scan=0;
    if(!index || sqlite3_get_autocommit(index) || !bound || !r2_evidence_generation_valid(queue) ||
        !bounds || bounds->owner!=R2_EVIDENCE_LIFE_LOG || bounds->through<0 ||
        bounds->excluded_nonpositive<0 || !r2_evidence_generation_valid(&bounds->generation)) return R2_CI_FEED_ERROR;
    R2EvidenceGeneration token=*queue;
    int64_t old=0,id=0,start=0;
    R2CIFeedResult result=R2_CI_FEED_ERROR;
    if(!bound(index,expected)) goto finish;
    int found=r2_ci_turn_feed_selected_tx(index,&token,&old);
    if(found<0) goto finish;
    if(found) {
        R2CITurnScan s={0};
        if(r2_ci_turn_scan_read_using_tx(index,old,layout,layout_expected,&s)!=1) goto finish;
        if(memcmp(s.generation.bytes,bounds->generation.bytes,16)) {result=R2_CI_FEED_SOURCE_CHANGED;goto finish;}
        if(bounds->through<s.through) {result=R2_CI_FEED_REWOUND;goto finish;}
        if(!s.done) {id=old;result=R2_CI_FEED_ATTACH;goto finish;}
        start=s.through;
        if(bounds->through==start) {result=R2_CI_FEED_IDLE;goto finish;}
    }
    /* Even an empty first range establishes the observed source lineage. */
    if(r2_ci_turn_scan_begin_range_using_tx(index,&bounds->generation,start,bounds->through,&token,layout,layout_expected,&id)) goto finish;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,"INSERT INTO main.ci_turn_feed(queue,scan_id) VALUES(?1,?2) "
        "ON CONFLICT(queue) DO UPDATE SET scan_id=excluded.scan_id WHERE scan_id=?3;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,token.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,old);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(index)!=1) goto finish;
    int64_t check=0;
    if(r2_ci_turn_feed_selected_tx(index,&token,&check)!=1 || check!=id) goto finish;
    R2CITurnScan saved={0};
    if(r2_ci_turn_scan_read_using_tx(index,id,layout,layout_expected,&saved)!=1 || saved.after!=start ||
        saved.through!=bounds->through || saved.done!=(start==bounds->through) ||
        memcmp(saved.generation.bytes,bounds->generation.bytes,16)) goto finish;
    result=saved.done?R2_CI_FEED_IDLE:R2_CI_FEED_ATTACH;
finish:
    if(result==R2_CI_FEED_ERROR || !bound(index,expected)) return R2_CI_FEED_ERROR;
    if(result==R2_CI_FEED_ATTACH) *scan=id;
    return result;
}


static inline R2CIFeedResult r2_ci_turn_feed_select_bound(sqlite3 *queue,sqlite3 *index,
    const R2CICoordinator *owner,const R2EvidenceBounds *bounds,int64_t *scan)
{
    if(!scan) return R2_CI_FEED_ERROR;
    *scan=0;R2EvidenceGeneration token={0},target={0};
    if(!bounds || bounds->owner!=R2_EVIDENCE_LIFE_LOG || bounds->through<0 ||
        bounds->excluded_nonpositive<0 || !r2_evidence_generation_valid(&bounds->generation) ||
        !r2_ci_handoff_binding(queue,index,&token,&target) ||
        (owner && (memcmp(token.bytes,owner->queue.bytes,16) ||
                   memcmp(target.bytes,owner->target.bytes,16))) ||
        sqlite3_exec(index,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_FEED_ERROR;
    R2CITurnIndexBinding binding={.target=&target,.journal=owner?&owner->journal:NULL};
    int64_t id=0;
    R2CIFeedResult result=r2_ci_turn_feed_select_using_tx(index,&token,bounds,NULL,NULL,
        r2_ci_turn_index_bound,&binding,&id);
    if(r2_ci_finish(index,result!=R2_CI_FEED_ERROR)) return R2_CI_FEED_ERROR;
    if(result==R2_CI_FEED_ATTACH) *scan=id;
    return result;
}static inline R2CIFeedResult r2_ci_turn_feed_select(sqlite3 *queue,sqlite3 *index,
    const R2EvidenceBounds *bounds,int64_t *scan)
{return r2_ci_turn_feed_select_bound(queue,index,NULL,bounds,scan);}

/* Explicit scheduling boundary for the existing serialized owner.
 * Do not displace a manually attached scan. A retry after interrupted
 * attachment recovers the same durable selection. */
static inline R2CIFeedResult r2_ci_turn_feed_attach(R2CIRecurrent *r,sqlite3 *work,
    sqlite3 *queue,sqlite3 *index,const R2EvidenceBounds *bounds)
{
    R2CICoordinator actual={0};
    if(!r || r->turn_scan || r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(&r->maintenance,&actual)) return R2_CI_FEED_ERROR;
    int64_t scan=0;
    R2CIFeedResult rc=r2_ci_turn_feed_select_bound(queue,index,&r->maintenance,bounds,&scan);
    if(rc==R2_CI_FEED_ATTACH && r2_ci_recurrent_attach_turn_scan(r,work,queue,index,scan))
        return R2_CI_FEED_ERROR;
    return rc;
}
/* Original supplemental window reconciliation, shared across physical
 * layouts. A manual scan is independent of append-feed coverage.
 * No durable cursor or native watermark is updated here. */
static inline int r2_ci_turn_recent_anchor(const R2CITurnScan *prior,int prior_manual,
    const R2CITurnScan *durable,int manual,R2CITurnScan *out)
{
    if(!prior || !durable || !out || durable->id<=0 || durable->after<0 || durable->through<durable->after ||
        !r2_evidence_generation_valid(&durable->generation) || (manual!=0 && manual!=1) ||
        (prior_manual!=0 && prior_manual!=1)) return -1;
    R2CITurnScan current=*prior;
    if(current.id && (current.after<0 || current.through<current.after ||
        memcmp(current.generation.bytes,durable->generation.bytes,16))) return -1;
    if(!current.id || (current.id!=durable->id && (manual || prior_manual))) {
        current=*durable;
        current.after=current.through;
    } else {
        if(current.id>durable->id) return -1;
        current.id=durable->id;
        if(current.after<durable->after) current.after=durable->after;
        if(current.through<durable->through) current.through=durable->through;
    }
    current.done=0;*out=current;return 0;
}

/* Keep visit progress separately from both the original scan and
 * repair receipts. A durable visit still leaves unresolved gaps eligible
 * for the next bounded round. */
typedef struct { int64_t scan,native,through_scan,through_native; } R2CITurnGapCursor;

static inline int r2_ci_turn_gap_progress_tx(sqlite3 *index,const R2EvidenceGeneration *queue,
    R2CITurnGapCursor *cursor)
{
    *cursor=(R2CITurnGapCursor){0};
    sqlite3_stmt *st=NULL;
    /* Old executables can move this bookmark without writing the native
       bound. Only reuse a bound that still identifies a gap in that scan. */
    int rc=sqlite3_prepare_v2(index,"SELECT p.scan_id,p.native_id,p.through_scan,"
        "CASE WHEN EXISTS(SELECT 1 FROM main.ci_turn_scan_gap g WHERE g.scan_id=p.through_scan "
        "AND g.native_id=p.through_native) THEN p.through_native END "
        "FROM main.ci_turn_gap_progress p WHERE p.queue=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,queue->bytes,16,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        cursor->scan=sqlite3_column_int64(st,0);
        cursor->native=sqlite3_column_int64(st,1);
        cursor->through_scan=sqlite3_column_int64(st,2);
        cursor->through_native=sqlite3_column_int64(st,3);
        if(cursor->scan==cursor->through_scan && cursor->through_native<cursor->native)
            cursor->through_native=0;
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER &&
            sqlite3_column_type(st,2)==SQLITE_INTEGER && cursor->scan>0 && cursor->native>0 &&
            cursor->through_scan>=cursor->scan?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}
/* Freeze the actual pending tail. An active append scan can create more
 * gap rows with the same scan ID during this repair round. */
static inline int r2_ci_turn_gap_bound_tx(sqlite3 *index,R2CITurnGapCursor *cursor)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,"SELECT scan_id,native_id FROM main.ci_turn_scan_gap "
        "WHERE repaired_job IS NULL ORDER BY scan_id DESC,native_id DESC LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        cursor->through_scan=sqlite3_column_int64(st,0);
        cursor->through_native=sqlite3_column_int64(st,1);
        rc=cursor->through_scan>0 && cursor->through_native>0?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    return found;
}

static inline int r2_ci_turn_gap_find_tx(sqlite3 *index,const R2EvidenceGeneration *queue,
    R2CITurnGapCursor *cursor,int *owned)
{
    *owned=0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,"SELECT g.scan_id,g.native_id,coalesce(q.queue=?5,0) "
        "FROM main.ci_turn_scan_gap g LEFT JOIN main.ci_turn_scan_queue q ON q.scan_id=g.scan_id "
        "WHERE g.repaired_job IS NULL AND (g.scan_id,g.native_id)>(?1,?2) "
        "AND (g.scan_id,g.native_id)<=(?3,?4) "
        "ORDER BY g.scan_id,g.native_id LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,cursor->scan);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,cursor->native);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,cursor->through_scan);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,cursor->through_native);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,queue->bytes,16,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        cursor->scan=sqlite3_column_int64(st,0);
        cursor->native=sqlite3_column_int64(st,1);
        *owned=sqlite3_column_int(st,2);
        rc=cursor->scan>0 && cursor->native>0?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    return found;
}

static inline int r2_ci_turn_gap_checkpoint_tx(sqlite3 *index,const R2EvidenceGeneration *queue,
    const R2CITurnGapCursor *cursor)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,"INSERT INTO main.ci_turn_gap_progress(queue,scan_id,native_id,through_scan,through_native) "
        "VALUES(?1,?2,?3,?4,?5) ON CONFLICT(queue) DO UPDATE SET "
        "scan_id=excluded.scan_id,native_id=excluded.native_id,through_scan=excluded.through_scan,"
        "through_native=excluded.through_native "
        "WHERE (scan_id,native_id,through_scan,through_native) IS NOT "
        "(excluded.scan_id,excluded.native_id,excluded.through_scan,excluded.through_native);",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,queue->bytes,16,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,cursor->scan);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,cursor->native);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,cursor->through_scan);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,cursor->through_native);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    R2CITurnGapCursor saved={0};
    return !r2_ci_turn_gap_progress_tx(index,queue,&saved) && saved.scan==cursor->scan &&
        saved.native==cursor->native && saved.through_scan==cursor->through_scan &&
        saved.through_native==cursor->through_native?0:-1;
}

static inline int r2_ci_turn_gap_pending(sqlite3 *index)
{
    int64_t pending=0;
    if(r2_ci_scalar(index,"SELECT EXISTS(SELECT 1 FROM main.ci_turn_scan_gap "
        "WHERE repaired_job IS NULL);",&pending)) return -1;
    return (int)pending;
}

/* Bind the repair bookmark to the original target and change journal
 * in the same index transaction. */
static inline int r2_ci_turn_gap_index_bound(sqlite3 *index,const R2CICoordinator *owner)
{
    if(!index || !owner) return 0;
    R2CITurnIndexBinding binding={.target=&owner->target,.journal=&owner->journal};
    return r2_ci_turn_index_bound(index,&binding);
}
static inline int r2_ci_turn_gap_owner_bound(sqlite3 *queue,sqlite3 *index,
    const R2CICoordinator *owner)
{
    R2EvidenceGeneration token={0},target={0};
    return owner && r2_ci_handoff_binding(queue,index,&token,&target) &&
        !memcmp(token.bytes,owner->queue.bytes,16) &&
        !memcmp(target.bytes,owner->target.bytes,16) &&
        r2_ci_turn_gap_index_bound(index,owner);
}

/* The scheduler reads native bounds before opening this transaction.
 * Check them against the selected feed in the same transaction that
 * advances the visit. Exact source resolution and admission are later. */
static inline int r2_ci_turn_gap_visit_using_tx(sqlite3 *index,const R2CICoordinator *owner,
    const R2EvidenceBounds *bounds,R2CIFeedResult *feed_state,R2CITurnGapCursor *out,
    R2CIIndexBinding layout,const void *expected)
{
    if(!out || !feed_state) return -1;
    *out=(R2CITurnGapCursor){0};
    *feed_state=R2_CI_FEED_IDLE;
    int64_t feed=0;
    if(!index || !owner || sqlite3_get_autocommit(index))
        return -1;
    int selected=(layout?layout(index,expected):r2_ci_turn_gap_index_bound(index,owner))?
        r2_ci_turn_feed_selected_tx(index,&owner->queue,&feed):-1;
    if(selected<=0) return selected;
    if(bounds) {
        R2CITurnScan latest={0};
        if(bounds->owner!=R2_EVIDENCE_LIFE_LOG || bounds->through<0 ||
            bounds->excluded_nonpositive<0 || !r2_evidence_generation_valid(&bounds->generation) ||
            r2_ci_turn_scan_read_using_tx(index,feed,layout,expected,&latest)!=1)
            return -1;
        if(memcmp(bounds->generation.bytes,latest.generation.bytes,16))
            *feed_state=R2_CI_FEED_SOURCE_CHANGED;
        else if(bounds->through<latest.through)
            *feed_state=R2_CI_FEED_REWOUND;
        if(*feed_state!=R2_CI_FEED_IDLE) return 0;
    }
    R2CITurnGapCursor cursor={0};
    int owned=0,found=-1;
    if(!r2_ci_turn_gap_progress_tx(index,&owner->queue,&cursor)) {
        int bound=cursor.through_native?1:r2_ci_turn_gap_bound_tx(index,&cursor);
        found=bound==1?r2_ci_turn_gap_find_tx(index,&owner->queue,&cursor,&owned):bound;
        if(!found && bound==1 && cursor.scan) {
            cursor=(R2CITurnGapCursor){0};
            bound=r2_ci_turn_gap_bound_tx(index,&cursor);
            found=bound==1?r2_ci_turn_gap_find_tx(index,&owner->queue,&cursor,&owned):bound;
        }
    }
    int64_t current_feed=0;
    int ok=found>=0 && (!found || !r2_ci_turn_gap_checkpoint_tx(index,&owner->queue,&cursor)) &&
        (layout?layout(index,expected):r2_ci_turn_gap_index_bound(index,owner)) &&
        r2_ci_turn_feed_selected_tx(index,&owner->queue,&current_feed)==1 && current_feed==feed;
    if(!ok) return -1;
    if(owned) *out=cursor;
    return owned;
}

static inline int r2_ci_turn_gap_visit(sqlite3 *index,const R2CICoordinator *owner,
    const R2EvidenceBounds *bounds,R2CIFeedResult *feed_state,R2CITurnGapCursor *out)
{
    if(!out || !feed_state) return -1;
    *out=(R2CITurnGapCursor){0};*feed_state=R2_CI_FEED_IDLE;
    if(!index || !owner || !sqlite3_get_autocommit(index) ||
        sqlite3_exec(index,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CITurnGapCursor cursor={0};R2CIFeedResult state=R2_CI_FEED_IDLE;
    int n=r2_ci_turn_gap_visit_using_tx(index,owner,bounds,&state,&cursor,NULL,NULL);
    if(r2_ci_finish(index,n>=0)) return -1;
    *out=cursor;*feed_state=state;return n;
}

/* Explicit indexed traversal also serves callers that already own
 * the source validation and need to inspect a visit independently. */
static inline int r2_ci_turn_gap_next(sqlite3 *index,const R2CICoordinator *owner,
    R2CITurnGapCursor *out)
{
    if(!out) return -1;
    *out=(R2CITurnGapCursor){0};
    if(!index || !owner) return -1;
    int pending=r2_ci_turn_gap_pending(index);
    R2CIFeedResult feed_state;
    return pending<=0?pending:r2_ci_turn_gap_visit(index,owner,NULL,&feed_state,out);
}

/* A queue insertion can commit before this historical readback. Retry
 * safely by publishing the same native revision through normal admission. */
static inline int r2_ci_turn_gap_save_using_tx(sqlite3 *index,const R2CICoordinator *owner,
    const R2CITurnGapCursor *cursor,const R2EvidenceKey *key,int64_t job,
    R2CIIndexBinding layout,const void *expected)
{
    if(!index || !owner || !cursor || cursor->scan<=0 || cursor->native<=0 ||
        !r2_evidence_key_valid(key) || key->owner!=R2_EVIDENCE_LIFE_LOG ||
        key->id!=cursor->native || job<=0 || sqlite3_get_autocommit(index))
        return -1;
    R2CITurnScan scan={0};
    int bound=(layout?layout(index,expected):r2_ci_turn_gap_index_bound(index,owner)) &&
        !r2_ci_turn_scan_mode(index,cursor->scan,&owner->queue) &&
        r2_ci_turn_scan_read_using_tx(index,cursor->scan,layout,expected,&scan)==1 && scan.after>=key->id &&
        !memcmp(scan.generation.bytes,key->generation.bytes,16);
    sqlite3_stmt *st=NULL;
    int rc=bound?sqlite3_prepare_v2(index,"UPDATE main.ci_turn_scan_gap SET repaired_job=?3 "
        "WHERE scan_id=?1 AND native_id=?2 AND repaired_job IS NULL;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,cursor->scan);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,key->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,job);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(index)==1;
    st=NULL;
    rc=ok?sqlite3_prepare_v2(index,"SELECT repaired_job FROM main.ci_turn_scan_gap "
        "WHERE scan_id=?1 AND native_id=?2;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,cursor->scan);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,key->id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_int64(st,0)==job)
        rc=sqlite3_step(st);
    else rc=SQLITE_ERROR;
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE &&
        (layout?layout(index,expected):r2_ci_turn_gap_index_bound(index,owner)) && !r2_ci_turn_scan_mode(index,cursor->scan,&owner->queue) &&
        r2_ci_turn_scan_read_using_tx(index,cursor->scan,layout,expected,&scan)==1 && scan.after>=key->id &&
        !memcmp(scan.generation.bytes,key->generation.bytes,16);
    return ok?0:-1;
}

static inline int r2_ci_turn_gap_save(sqlite3 *index,const R2CICoordinator *owner,
    const R2CITurnGapCursor *cursor,const R2EvidenceKey *key,int64_t job)
{
    if(!index || !owner || !cursor || cursor->scan<=0 || cursor->native<=0 ||
        !r2_evidence_key_valid(key) || key->owner!=R2_EVIDENCE_LIFE_LOG ||
        key->id!=cursor->native || job<=0 || !sqlite3_get_autocommit(index) ||
        sqlite3_exec(index,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    return r2_ci_finish(index,!r2_ci_turn_gap_save_using_tx(index,owner,cursor,key,job,NULL,NULL));
}

/* Separate committed repair from an examined but unresolved gap. Preserve
 * the historical return convention for callers that do not request evidence. */
static inline int r2_ci_turn_gap_repair_observed(sqlite3 *queue,sqlite3 *index,const R2CICoordinator *owner,
    const R2CITurnGapCursor *cursor,const R2EvidenceBounds *bounds,R2CISourceReader read,void *source,int *repaired)
{
    if(repaired) *repaired=0;
    if(!queue || !index || !owner || !cursor || cursor->scan<=0 || cursor->native<=0 ||
        !bounds || !read || !r2_ci_turn_gap_owner_bound(queue,index,owner)) return -1;
    int64_t selected=0;
    int found=r2_ci_turn_feed_selected_tx(index,&owner->queue,&selected);
    if(found<=0) return found;
    R2CITurnScan latest={0},scan={0};
    if(r2_ci_turn_scan_mode(index,cursor->scan,&owner->queue) ||
        r2_ci_turn_scan_read(index,selected,&latest)!=1 || r2_ci_turn_scan_read(index,cursor->scan,&scan)!=1)
        return -1;
    if(bounds->owner!=R2_EVIDENCE_LIFE_LOG || bounds->through<latest.through ||
        scan.after<cursor->native || memcmp(latest.generation.bytes,bounds->generation.bytes,16) ||
        memcmp(scan.generation.bytes,bounds->generation.bytes,16)) return 0;
    R2EvidenceKey key={scan.generation,R2_EVIDENCE_LIFE_LOG,cursor->native};
    R2EvidenceScopedPage page={0};
    R2CIResolution resolution=r2_ci_resolve_key(read,source,&key,&page);
    int complete=resolution==R2_CI_RESOLVED && r2_ci_turn_valid(page.page.records);
    r2_evidence_scoped_release(&page);
    if(!r2_ci_turn_gap_owner_bound(queue,index,owner)) return -1;
    if(!complete) return 0;
    R2CITurnBridge admitted={0};
    R2CITurnResult result=r2_ci_turn_publish_checked(queue,index,&owner->queue,&owner->target,
        &owner->journal,&key,read,source,&admitted);
    if(!r2_ci_turn_gap_owner_bound(queue,index,owner)) return -1;
    if(result!=R2_CI_TURN_OK) return result==R2_CI_TURN_ERROR?-1:0;
    int rc=r2_ci_turn_gap_save(index,owner,cursor,&key,admitted.job);
    if(!rc && repaired) *repaired=1;
    return rc;
}
static inline int r2_ci_turn_gap_repair(sqlite3 *queue,sqlite3 *index,const R2CICoordinator *owner,
    const R2CITurnGapCursor *cursor,const R2EvidenceBounds *bounds,R2CISourceReader read,void *source)
{return r2_ci_turn_gap_repair_observed(queue,index,owner,cursor,bounds,read,source,NULL);}
#endif
