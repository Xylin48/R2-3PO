#ifndef R2_CI_TURN_SCAN_H
#define R2_CI_TURN_SCAN_H

#include "r2_ci_revision.h"

/* Shadow backfill of conversation anchors only. A scan is bounded by an
 * explicit source high-water ID and generation supplied by the caller.
 * It is not a complete coverage claim or a globally atomic source snapshot. */
typedef struct {
    int64_t id,through,after;
    R2EvidenceGeneration generation;
    int done;
} R2CITurnScan;

static inline int r2_ci_turn_scan_init(sqlite3 *db)
{
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_turn_scan("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "through_id INTEGER NOT NULL CHECK(through_id>=0),after_id INTEGER NOT NULL DEFAULT 0 CHECK(after_id>=0 AND after_id<=through_id),"
        "done INTEGER NOT NULL DEFAULT 0 CHECK(done IN(0,1) AND (done=0 OR after_id=through_id)));"
        "CREATE TABLE IF NOT EXISTS main.ci_turn_scan_gap(scan_id INTEGER NOT NULL REFERENCES ci_turn_scan(id),"
        "native_id INTEGER NOT NULL CHECK(native_id>0),reason INTEGER NOT NULL CHECK(reason=1),PRIMARY KEY(scan_id,native_id));"
        "CREATE TABLE IF NOT EXISTS main.ci_turn_scan_queue(scan_id INTEGER PRIMARY KEY REFERENCES ci_turn_scan(id),"
        "queue BLOB NOT NULL CHECK(typeof(queue)='blob' AND length(queue)=16 AND queue<>zeroblob(16)));",
        NULL,NULL,NULL)==SQLITE_OK;
    int64_t column=0;
    if(ok) ok=!r2_ci_scalar(db,
        "SELECT count(*) FROM pragma_table_info('ci_turn_scan_gap','main') WHERE name='repaired_job';",&column) &&
        (column==1 || (!column && sqlite3_exec(db,"ALTER TABLE main.ci_turn_scan_gap "
            "ADD COLUMN repaired_job INTEGER CHECK(repaired_job>0);",NULL,NULL,NULL)==SQLITE_OK)) &&
        sqlite3_exec(db,"CREATE INDEX IF NOT EXISTS main.ci_turn_scan_gap_pending "
            "ON ci_turn_scan_gap(scan_id,native_id) WHERE repaired_job IS NULL;",NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}

static inline int r2_ci_turn_scan_mode(sqlite3 *db,int64_t id,const R2EvidenceGeneration *queue);
static inline int r2_ci_turn_scan_read_tx(sqlite3 *db,int64_t id,R2CITurnScan *out);
static inline int r2_ci_turn_scan_read_using_tx(sqlite3 *db,int64_t id,R2CIIndexBinding layout,
    const void *expected,R2CITurnScan *out);

static inline int r2_ci_turn_scan_exact_using_tx(sqlite3 *db,int64_t id,const R2EvidenceGeneration *generation,
    int64_t after,int64_t through,int done,R2CIIndexBinding layout,const void *expected)
{
    R2CITurnScan actual={0};
    return r2_ci_turn_scan_read_using_tx(db,id,layout,expected,&actual)==1 && actual.after==after && actual.through==through &&
        actual.done==done && !memcmp(actual.generation.bytes,generation->bytes,16);
}

static inline int r2_ci_turn_scan_exact_tx(sqlite3 *db,int64_t id,const R2EvidenceGeneration *generation,
    int64_t after,int64_t through,int done)
{
    return r2_ci_turn_scan_exact_using_tx(db,id,generation,after,through,done,NULL,NULL);
}

/* Transaction-owned range admission: used by the existing explicit scan
 * and the incremental feed. Caller must roll back on error. */
static inline int r2_ci_turn_scan_begin_range_using_tx(sqlite3 *db,const R2EvidenceGeneration *generation,
    int64_t after,int64_t through,const R2EvidenceGeneration *queue,R2CIIndexBinding layout,
    const void *expected,int64_t *out)
{
    if (!out) return -1;
    *out=0;
    if (!db || !r2_evidence_generation_valid(generation) || after<0 || through<after ||
        (queue && !r2_evidence_generation_valid(queue)) ||
        sqlite3_get_autocommit(db) || (layout?!layout(db,expected):!r2_ci_schema_ready(db))) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_turn_scan(generation,through_id,after_id,done) VALUES(?1,?2,?3,?2=?3);",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,generation->bytes,R2_EVIDENCE_GENERATION_BYTES,SQLITE_TRANSIENT);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,through);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,after);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t id=sqlite3_last_insert_rowid(db);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1 && id>0;
    if(ok && queue) {
        st=NULL;rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_turn_scan_queue(scan_id,queue) VALUES(?1,?2);",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,queue->bytes,16,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    }
    if(ok) ok=!r2_ci_turn_scan_mode(db,id,queue) &&
        r2_ci_turn_scan_exact_using_tx(db,id,generation,after,through,after==through,layout,expected);
    if(!ok) return -1;
    *out=id;
    return 0;
}

static inline int r2_ci_turn_scan_begin_range_tx(sqlite3 *db,const R2EvidenceGeneration *generation,
    int64_t after,int64_t through,const R2EvidenceGeneration *queue,int64_t *out)
{
    return r2_ci_turn_scan_begin_range_using_tx(db,generation,after,through,queue,NULL,NULL,out);
}

/* A new explicit scan is deliberate: later rescans can examine corrected
 * source rows. Preserve the original zero-based scan admission. */
static inline int r2_ci_turn_scan_begin_bound(sqlite3 *db,const R2EvidenceGeneration *generation,
    int64_t through,const R2EvidenceGeneration *queue,R2CIIndexBinding bound,const void *expected,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!db || !r2_evidence_generation_valid(generation) || through<0 ||
        (queue && !r2_evidence_generation_valid(queue)) || !sqlite3_get_autocommit(db) ||
        !r2_ci_schema_ready(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t id=0;
    int ok=(!bound || bound(db,expected)) &&
        !r2_ci_turn_scan_begin_range_tx(db,generation,0,through,queue,&id) &&
        (!bound || bound(db,expected));
    if(r2_ci_finish(db,ok)) return -1;
    *out=id;return 0;
}
static inline int r2_ci_turn_scan_begin_mode(sqlite3 *db,const R2EvidenceGeneration *generation,
    int64_t through,const R2EvidenceGeneration *queue,int64_t *out)
{return r2_ci_turn_scan_begin_bound(db,generation,through,queue,NULL,NULL,out);}

/* Existing direct-index scan admission remains source-compatible. */
static inline int r2_ci_turn_scan_begin(sqlite3 *db,const R2EvidenceGeneration *generation,
    int64_t through,int64_t *out)
{return r2_ci_turn_scan_begin_mode(db,generation,through,NULL,out);}

/* Never mix direct-index and queue-bound processing on one durable cursor.
 * A pre-extension database without this table contains only direct scans. */
static inline int r2_ci_turn_scan_mode(sqlite3 *db,int64_t id,const R2EvidenceGeneration *queue)
{
    int64_t exists=0;
    if(!db || id<=0 || (queue && !r2_evidence_generation_valid(queue)) ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE name='ci_turn_scan_queue' COLLATE NOCASE;",&exists)) return -1;
    if(!exists) return queue?-1:0;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"SELECT queue FROM main.ci_turn_scan_queue WHERE scan_id=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=0;
    if(rc==SQLITE_ROW && queue) {
        const void *g=sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==16?sqlite3_column_blob(st,0):NULL;
        ok=g && !memcmp(g,queue->bytes,16) && sqlite3_step(st)==SQLITE_DONE;
    } else if(rc==SQLITE_DONE && !queue) ok=1;
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}

static inline int r2_ci_turn_scan_read_using_tx(sqlite3 *db,int64_t id,R2CIIndexBinding layout,
    const void *expected,R2CITurnScan *out)
{
    if (!out) return -1;
    *out=(R2CITurnScan){0};
    if (!db || id<=0 || (layout?(sqlite3_get_autocommit(db) || !layout(db,expected)):!r2_ci_schema_ready(db))) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT generation,through_id,after_id,done FROM main.ci_turn_scan WHERE id=?1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    R2CITurnScan s={.id=id};
    if (found) {
        const void *g=sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==R2_EVIDENCE_GENERATION_BYTES?sqlite3_column_blob(st,0):NULL;
        if (!g || sqlite3_column_type(st,1)!=SQLITE_INTEGER || sqlite3_column_type(st,2)!=SQLITE_INTEGER || sqlite3_column_type(st,3)!=SQLITE_INTEGER) rc=SQLITE_ERROR;
        else {
            memcpy(s.generation.bytes,g,R2_EVIDENCE_GENERATION_BYTES);
            s.through=sqlite3_column_int64(st,1);s.after=sqlite3_column_int64(st,2);
            int64_t done=sqlite3_column_int64(st,3);
            s.done=done==1;
            rc=r2_evidence_generation_valid(&s.generation) && s.after>=0 && s.after<=s.through &&
                (done==0 || (done==1 && s.after==s.through))?sqlite3_step(st):SQLITE_ERROR;
        }
    }
    if (sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if (found) *out=s;
    return found;
}

static inline int r2_ci_turn_scan_read_tx(sqlite3 *db,int64_t id,R2CITurnScan *out)
{
    return r2_ci_turn_scan_read_using_tx(db,id,NULL,NULL,out);
}

/* Preserve the original standalone reader's transaction contract. */
static inline int r2_ci_turn_scan_read(sqlite3 *db,int64_t id,R2CITurnScan *out)
{
    if(!out) return -1;
    *out=(R2CITurnScan){0};
    if(!db || !sqlite3_get_autocommit(db)) return -1;
    return r2_ci_turn_scan_read_tx(db,id,out);
}

/* 1 exact unresolved gap, 0 absent or already repaired, -1 failed read.
 * A legacy standalone direct-scan database may lack the repair column. */
static inline int r2_ci_turn_scan_gap_exact_tx(sqlite3 *db,int64_t scan,int64_t native)
{
    int64_t column=0;
    if(!db || scan<=0 || native<=0 ||
        r2_ci_scalar(db,"SELECT count(*) FROM pragma_table_info('ci_turn_scan_gap','main') WHERE name='repaired_job';",&column) ||
        (column!=0 && column!=1)) return -1;
    sqlite3_stmt *st=NULL;
    const char *query=column?"SELECT reason,repaired_job FROM main.ci_turn_scan_gap WHERE scan_id=?1 AND native_id=?2;":
        "SELECT reason,NULL FROM main.ci_turn_scan_gap WHERE scan_id=?1 AND native_id=?2;";
    int rc=sqlite3_prepare_v2(db,query,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,scan);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,native);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=0;
    if(rc==SQLITE_ROW) {
        int repaired=sqlite3_column_type(st,1);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_int64(st,0)!=1 ||
            (repaired!=SQLITE_NULL && (repaired!=SQLITE_INTEGER || sqlite3_column_int64(st,1)<=0))) {
            rc=SQLITE_ERROR;
        } else {
            found=repaired==SQLITE_NULL;
            rc=sqlite3_step(st);
        }
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}

/* Atomically record the examined position and any invalid-turn gap.
 * A stale scan reader cannot overwrite a newer checkpoint. */
static inline int r2_ci_turn_scan_checkpoint_using_tx(sqlite3 *db,const R2CITurnScan *s,
    int64_t next,int done,int64_t gap,const R2EvidenceGeneration *queue,int check_mode,
    R2CIIndexBinding layout,const void *layout_expected,R2CIIndexBinding bound,const void *expected)
{
    if (!db || !s || s->id<=0 || s->done || s->after<0 || s->through<s->after ||
        !r2_evidence_generation_valid(&s->generation) || (done!=0 && done!=1) ||
        next<s->after || next>s->through || (done && next!=s->through) ||
        (!done && next==s->after) || (gap && (gap<=s->after || gap>next)) ||
        sqlite3_get_autocommit(db) || (layout && !layout(db,layout_expected))) return -1;
    sqlite3_stmt *st=NULL;
    int rc=(!check_mode || !r2_ci_turn_scan_mode(db,s->id,queue)) && (!bound || bound(db,expected))?
        sqlite3_prepare_v2(db,"UPDATE main.ci_turn_scan SET after_id=?1,done=?2 WHERE id=?3 AND after_id=?4 AND done=0 AND generation=?5 AND through_id=?6;",-1,&st,NULL):SQLITE_ERROR;
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,next);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,2,done);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,s->id);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,s->after);
    if (rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,s->generation.bytes,R2_EVIDENCE_GENERATION_BYTES,SQLITE_TRANSIENT);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,s->through);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if (ok && gap) {
        st=NULL;rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_turn_scan_gap(scan_id,native_id,reason) VALUES(?1,?2,1);",-1,&st,NULL);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,s->id);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,gap);
        if (rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    }
    if(ok) ok=r2_ci_turn_scan_exact_using_tx(db,s->id,&s->generation,next,s->through,done,layout,layout_expected) &&
        (!gap || r2_ci_turn_scan_gap_exact_tx(db,s->id,gap)==1);
    if(ok && check_mode) ok=!r2_ci_turn_scan_mode(db,s->id,queue);
    if(ok && bound) ok=bound(db,expected);
    return ok?0:-1;
}

static inline int r2_ci_turn_scan_checkpoint_checked(sqlite3 *db,const R2CITurnScan *s,
    int64_t next,int done,int64_t gap,const R2EvidenceGeneration *queue,int check_mode,
    R2CIIndexBinding bound,const void *expected)
{
    if (!db || !s || s->id<=0 || s->done || s->after<0 || s->through<s->after ||
        !r2_evidence_generation_valid(&s->generation) || (done!=0 && done!=1) ||
        next<s->after || next>s->through || (done && next!=s->through) ||
        (!done && next==s->after) || (gap && (gap<=s->after || gap>next)) ||
        !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    return r2_ci_finish(db,!r2_ci_turn_scan_checkpoint_using_tx(db,s,next,done,gap,queue,check_mode,
        NULL,NULL,bound,expected));
}
/* Standalone checkpoint callers retain their original contract. The
 * actual scanner always checks its original direct/queue mode inside
 * the checkpoint transaction as well as before the native read. */
static inline int r2_ci_turn_scan_checkpoint(sqlite3 *db,const R2CITurnScan *s,
    int64_t next,int done,int64_t gap)
{
    return r2_ci_turn_scan_checkpoint_checked(db,s,next,done,gap,NULL,0,NULL,NULL);
}

/* 1 range examined, 0 one row examined with more work, -1 blocked/error.
 * Never advance on unavailable, unenrolled or mismatched generation reads.
 * Ingest precedes checkpoint: interruption between the transactions is
 * harmless because a repeated turn is idempotent. One owner row per step. */
typedef int (*R2CITurnScanVisitor)(sqlite3 *index,const R2EvidenceScopedPage *turn,void *context);
static inline int r2_ci_turn_scan_direct(sqlite3 *db,const R2EvidenceScopedPage *turn,void *context)
{
    (void)context;int64_t episode=0;
    return r2_ci_ingest_turn(db,turn,NULL,&episode)==0 && episode>0?0:-1;
}
typedef struct {
    int64_t next,gap;
    int done,visited_turn;
} R2CITurnObservation;

/* Interpret one exact native-owner observation. Admission can reuse
 * this reader without making a durable coverage claim. */
static inline int r2_ci_turn_scan_observe(sqlite3 *db,const R2CITurnScan *s,
    R2CISourceReader read,void *context,R2CITurnScanVisitor visit,void *visit_context,
    R2CITurnObservation *out)
{
    R2EvidenceScopedPage p={0};
    int rc=read(context,R2_EVIDENCE_LIFE_LOG,s->after,s->through,1,&p);
    int same_generation=!memcmp(p.generation.bytes,s->generation.bytes,R2_EVIDENCE_GENERATION_BYTES);
    int ok=0;
    int64_t next=s->after,gap=0;
    int done=0,visited_turn=0;
    if (same_generation && rc==R2_EVIDENCE_PAYLOAD_TOO_LARGE && !p.page.count && !p.page.records &&
        !p.page.has_more && !p.page.next_after_id && p.oversized.id>s->after &&
        p.oversized.id<=s->through && (p.oversized.conversation_turn==0 || p.oversized.conversation_turn==1)) {
        /* The owner observed exactly this ID without a complete payload.
           Retain conversation gaps for a later exact read. */
        next=p.oversized.id;done=next==s->through;ok=1;
        if (p.oversized.conversation_turn) gap=next;
    } else if (same_generation && rc==0 && !p.page.count) {
        ok=!p.page.has_more && p.page.next_after_id==s->after;
        next=s->through;done=1;
    } else if (same_generation && rc==0 && p.page.count==1 && p.page.records) {
        const R2EvidenceRecord *r=p.page.records;
        ok=r2_evidence_record_valid(r) && r->owner==R2_EVIDENCE_LIFE_LOG && r->id>s->after && r->id<=s->through && p.page.next_after_id==r->id && (!p.page.has_more || r->id<s->through);
        if (ok) {
            if (r2_ci_field_text(&r->fields[R2_EVIDENCE_LOG_TYPE],"conversation_turn")) {
                if (r2_ci_turn_valid(r)) {
                    ok=visit(db,&p,visit_context)==0;
                    visited_turn=ok;
                } else gap=r->id;
            }
            done=!p.page.has_more;next=done?s->through:r->id;
        }
    } else ok=0;
    r2_evidence_scoped_release(&p);
    if(!ok) return -1;
    *out=(R2CITurnObservation){.next=next,.gap=gap,.done=done,.visited_turn=visited_turn};
    return 0;
}

static inline int r2_ci_turn_scan_step_mode(sqlite3 *db,int64_t scan,const R2EvidenceGeneration *queue,
    R2CISourceReader read,void *context,R2CITurnScanVisitor visit,void *visit_context,
    R2CIIndexBinding bound,const void *expected)
{
    R2CITurnScan s={0};
    if (!read || !visit || r2_ci_turn_scan_read(db,scan,&s)!=1 || r2_ci_turn_scan_mode(db,scan,queue)) return -1;
    if (s.done) return 1;
    R2CITurnObservation observed={0};
    if(r2_ci_turn_scan_observe(db,&s,read,context,visit,visit_context,&observed) ||
        r2_ci_turn_scan_checkpoint_checked(db,&s,observed.next,observed.done,observed.gap,
            queue,1,bound,expected)) return -1;
    return observed.done;
}

/* Preserve the original direct ingestion contract and cursor semantics. */
static inline int r2_ci_turn_scan_step(sqlite3 *db,int64_t scan,R2CISourceReader read,void *context)
{return r2_ci_turn_scan_step_mode(db,scan,NULL,read,context,r2_ci_turn_scan_direct,NULL,NULL,NULL);}

#endif
