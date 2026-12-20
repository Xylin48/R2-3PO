#ifndef R2_CI_CUE_RECONCILE_H
#define R2_CI_CUE_RECONCILE_H
#include "r2_ci_candidate_cues.h"

/* Formation receipts are immutable, including null proposals. Index their
 * identities in a monotonic local stream so both older candidates and
 * candidates formed later can catch up without unbounded fanout. The
 * trigger also captures inserts made by the legacy formation writer.
 * This is derived metadata, not another evidence owner or support vote. */
#define R2_CI_CUE_RECONCILE_BATCH 4
#define R2_CI_CUE_EXAMINE_BATCH (R2_CI_CUE_RECONCILE_BATCH+2)
typedef struct {
    int64_t id,offer;
    R2EvidenceGeneration queue;
    R2EvidenceKey anchor,source;
} R2CICueEvent;
typedef struct {
    int64_t candidate,after,through;
    size_t visited;
    int bootstrap;
} R2CICueReconcile;

static inline int r2_ci_cue_reconcile_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_cue_event("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,queue BLOB NOT NULL CHECK(typeof(queue)='blob' AND length(queue)=16 AND queue<>zeroblob(16)),"
        "offer INTEGER NOT NULL CHECK(offer>0),generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "prior_id INTEGER NOT NULL CHECK(prior_id>0),turn_id INTEGER NOT NULL CHECK(turn_id>prior_id),"
        "UNIQUE(queue,offer),FOREIGN KEY(queue,offer) REFERENCES ci_formation_result(queue,offer));"
        "CREATE INDEX IF NOT EXISTS main.ci_cue_event_anchor ON ci_cue_event(generation,prior_id,id);"
        "CREATE TABLE IF NOT EXISTS main.ci_cue_reconcile_state("
        "singleton INTEGER PRIMARY KEY CHECK(singleton=1),"
        "boot_queue BLOB NOT NULL CHECK(typeof(boot_queue)='blob' AND length(boot_queue)=16),"
        "boot_offer INTEGER NOT NULL CHECK(boot_offer>=0),"
        "boot_done INTEGER NOT NULL CHECK(boot_done IN(0,1)),"
        "candidate_after INTEGER NOT NULL CHECK(candidate_after>=0));"
        "CREATE TABLE IF NOT EXISTS main.ci_cue_reconcile_candidate("
        "candidate INTEGER PRIMARY KEY REFERENCES ci_candidate(id),after_event INTEGER NOT NULL CHECK(after_event>=0));"
        "CREATE TRIGGER IF NOT EXISTS main.ci_cue_event_capture AFTER INSERT ON ci_formation_result BEGIN "
        "INSERT INTO ci_cue_event(queue,offer,generation,prior_id,turn_id) "
        "VALUES(NEW.queue,NEW.offer,NEW.generation,NEW.prior_id,NEW.turn_id) "
        "; END;"
        "INSERT INTO main.ci_cue_reconcile_state(singleton,boot_queue,boot_offer,boot_done,candidate_after) "
        "SELECT 1,zeroblob(16),0,NOT EXISTS(SELECT 1 FROM main.ci_formation_result),0 "
        "ON CONFLICT(singleton) DO NOTHING;",NULL,NULL,NULL)==SQLITE_OK;
    /* Add a visit-round boundary without changing the old state or event
       cursors. Old binaries use named columns and can ignore this field. */
    int64_t column=0;
    if(ok) ok=!r2_ci_scalar(db,"SELECT count(*) FROM pragma_table_info('ci_cue_reconcile_state','main') WHERE name='candidate_through';",&column) &&
        (column==1 || (column==0 && sqlite3_exec(db,
            "ALTER TABLE main.ci_cue_reconcile_state ADD COLUMN candidate_through INTEGER NOT NULL DEFAULT 0 CHECK(candidate_through>=0);",
            NULL,NULL,NULL)==SQLITE_OK));
    return r2_ci_finish(db,ok);
}

static inline int r2_ci_cue_state_tx(sqlite3 *db,R2EvidenceGeneration *queue,int64_t *offer,int *done,int64_t *candidate)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT boot_queue,boot_offer,boot_done,candidate_after FROM main.ci_cue_reconcile_state WHERE singleton=1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        const void *q=sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==16?sqlite3_column_blob(st,0):NULL;
        *offer=sqlite3_column_int64(st,1);*candidate=sqlite3_column_int64(st,3);
        sqlite3_int64 boot_done=sqlite3_column_int64(st,2);
        int ok=q && sqlite3_column_type(st,1)==SQLITE_INTEGER && *offer>=0 &&
            sqlite3_column_type(st,2)==SQLITE_INTEGER && (boot_done==0 || boot_done==1) &&
            sqlite3_column_type(st,3)==SQLITE_INTEGER && *candidate>=0;
        if(ok) {
            *done=(int)boot_done;
            memcpy(queue->bytes,q,16);
            ok=*offer?r2_evidence_generation_valid(queue):!r2_evidence_generation_valid(queue);
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    } else rc=SQLITE_ERROR;
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* Stable composite-key migration, not SQLite's mutable hidden rowid.
 * Inserts arriving behind the bootstrap cursor are captured by the
 * trigger. Duplicate receipts keep their first local sequence identity. */
static inline int r2_ci_cue_bootstrap_tx(sqlite3 *db,R2EvidenceGeneration queue,int64_t offer,R2CICueReconcile *out)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT queue,offer FROM main.ci_formation_result WHERE (queue,offer)>(?1,?2) "
        "ORDER BY queue,offer LIMIT ?3;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,queue.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,offer);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,R2_CI_CUE_RECONCILE_BATCH);
    R2EvidenceGeneration keys[R2_CI_CUE_RECONCILE_BATCH]={0};
    int64_t offers[R2_CI_CUE_RECONCILE_BATCH]={0};size_t n=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        const void *q=sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==16?sqlite3_column_blob(st,0):NULL;
        if(n>=R2_CI_CUE_RECONCILE_BATCH || !q || sqlite3_column_type(st,1)!=SQLITE_INTEGER ||
            (offers[n]=sqlite3_column_int64(st,1))<=0) {rc=SQLITE_ERROR;break;}
        memcpy(keys[n].bytes,q,16);
        if(!r2_evidence_generation_valid(&keys[n])) {rc=SQLITE_ERROR;break;}
        n++;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_cue_event(queue,offer,generation,prior_id,turn_id) "
        "SELECT queue,offer,generation,prior_id,turn_id FROM main.ci_formation_result WHERE queue=?1 AND offer=?2 "
        "ON CONFLICT(queue,offer) DO NOTHING;",-1,&st,NULL);
    for(size_t i=0;rc==SQLITE_OK && i<n;i++) {
        rc=sqlite3_bind_blob(st,1,keys[i].bytes,16,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,offers[i]);
        if(rc==SQLITE_OK) rc=sqlite3_step(st)==SQLITE_DONE?sqlite3_reset(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_OK) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        "SELECT 1 FROM main.ci_cue_event e JOIN main.ci_formation_result f ON f.queue=e.queue AND f.offer=e.offer "
        "WHERE e.queue=?1 AND e.offer=?2 AND e.generation=f.generation AND e.prior_id=f.prior_id AND e.turn_id=f.turn_id;",
        -1,&st,NULL);
    for(size_t i=0;rc==SQLITE_OK && i<n;i++) {
        rc=sqlite3_bind_blob(st,1,keys[i].bytes,16,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,offers[i]);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(rc==SQLITE_ROW && sqlite3_step(st)==SQLITE_DONE) rc=sqlite3_reset(st);else rc=SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_OK) return -1;
    if(n) {queue=keys[n-1];offer=offers[n-1];}
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        "UPDATE main.ci_cue_reconcile_state SET boot_queue=?1,boot_offer=?2,boot_done=?3 WHERE singleton=1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,queue.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,offer);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,n<R2_CI_CUE_RECONCILE_BATCH);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1) return -1;
    R2EvidenceGeneration saved={0};int64_t saved_offer=0,global=0;int done=0;
    if(r2_ci_cue_state_tx(db,&saved,&saved_offer,&done,&global) ||
        memcmp(saved.bytes,queue.bytes,16) || saved_offer!=offer ||
        done!=(n<R2_CI_CUE_RECONCILE_BATCH)) return -1;
    out->bootstrap=1;out->visited=n;return 0;
}

static inline int r2_ci_cue_candidate_tx(sqlite3 *db,int64_t candidate,R2EvidenceKey endpoints[2],int64_t *after)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id,COALESCE(p.after_event,0) "
        "FROM main.ci_candidate c LEFT JOIN main.ci_ref a ON a.id=c.subject LEFT JOIN main.ci_ref b ON b.id=c.object "
        "LEFT JOIN main.ci_cue_reconcile_candidate p ON p.candidate=c.id WHERE c.id=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        int ok=!r2_ci_relation_key(st,0,&endpoints[0]) && !r2_ci_relation_key(st,3,&endpoints[1]) &&
            endpoints[0].owner==R2_EVIDENCE_LIFE_LOG && endpoints[1].owner==R2_EVIDENCE_LIFE_LOG &&
            sqlite3_column_type(st,6)==SQLITE_INTEGER && (*after=sqlite3_column_int64(st,6))>=0;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}

/* Bound examined anchor events, not just the number surviving the
 * opposite-endpoint exclusion. Older queues can retain the same pair
 * more than once. The two indexed ranges each supply a fixed page and
 * one lookahead; merge them by event identity before examining at most
 * R2_CI_CUE_EXAMINE_BATCH rows. Keep the eligible batch limit separate.
 * next is the last examined identity, or through if this range is
 * exhausted; skipped endpoint pairs never become comparison cues. */
static inline int r2_ci_cue_events_page_tx(sqlite3 *db,const R2EvidenceKey endpoints[2],
    int64_t after,int64_t through,size_t limit,R2CICueEvent *out,size_t *count,int64_t *next)
{
    if(!count || !next) return -1;
    *count=0;*next=after;
    if(!db || !endpoints || !out || after<0 || through<after || !limit || limit>R2_CI_CUE_RECONCILE_BATCH) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "WITH selected AS ("
        "SELECT id FROM (SELECT id FROM main.ci_cue_event INDEXED BY ci_cue_event_anchor WHERE generation=?1 AND prior_id=?2 "
        "AND id>?5 AND id<=?6 ORDER BY id LIMIT ?7) "
        "UNION SELECT id FROM (SELECT id FROM main.ci_cue_event INDEXED BY ci_cue_event_anchor WHERE generation=?3 AND prior_id=?4 "
        "AND id>?5 AND id<=?6 ORDER BY id LIMIT ?7) "
        "ORDER BY id LIMIT ?7) "
        "SELECT e.id,e.queue,e.offer,e.generation,e.prior_id,e.turn_id,"
        "f.generation=e.generation AND f.prior_id=e.prior_id AND f.turn_id=e.turn_id "
        "FROM selected x CROSS JOIN main.ci_cue_event e ON e.id=x.id "
        "LEFT JOIN main.ci_formation_result f ON f.queue=e.queue AND f.offer=e.offer ORDER BY e.id;",-1,&st,NULL);
    for(size_t i=0;rc==SQLITE_OK && i<2;i++) {
        rc=sqlite3_bind_blob(st,1+(int)i*2,endpoints[i].generation.bytes,16,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2+(int)i*2,endpoints[i].id);
    }
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,7,R2_CI_CUE_EXAMINE_BATCH+1);
    size_t n=0,examined=0;int64_t prev=after;int stopped=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(n==limit || examined==R2_CI_CUE_EXAMINE_BATCH) {stopped=1;break;}
        R2CICueEvent v={.id=sqlite3_column_int64(st,0),.offer=sqlite3_column_int64(st,2)};
        const void *q=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
        const void *g=sqlite3_column_type(st,3)==SQLITE_BLOB && sqlite3_column_bytes(st,3)==16?sqlite3_column_blob(st,3):NULL;
        if(!q || !g || sqlite3_column_type(st,0)!=SQLITE_INTEGER || v.id<=prev || v.id>through ||
            sqlite3_column_type(st,2)!=SQLITE_INTEGER || v.offer<=0 ||
            sqlite3_column_type(st,4)!=SQLITE_INTEGER || sqlite3_column_type(st,5)!=SQLITE_INTEGER ||
            sqlite3_column_type(st,6)!=SQLITE_INTEGER || sqlite3_column_int(st,6)!=1) {rc=SQLITE_ERROR;break;}
        memcpy(v.queue.bytes,q,16);memcpy(v.anchor.generation.bytes,g,16);
        v.source.generation=v.anchor.generation;v.anchor.owner=v.source.owner=R2_EVIDENCE_LIFE_LOG;
        v.anchor.id=sqlite3_column_int64(st,4);v.source.id=sqlite3_column_int64(st,5);
        int a=r2_evidence_key_equal(&v.anchor,&endpoints[0]),b=r2_evidence_key_equal(&v.anchor,&endpoints[1]);
        if(!r2_evidence_generation_valid(&v.queue) || !r2_evidence_key_valid(&v.anchor) ||
            !r2_evidence_key_valid(&v.source) || v.source.id<=v.anchor.id || (!a && !b)) {rc=SQLITE_ERROR;break;}
        if((a && !r2_evidence_key_equal(&v.source,&endpoints[1])) ||
           (b && !r2_evidence_key_equal(&v.source,&endpoints[0]))) out[n++]=v;
        prev=v.id;examined++;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || (rc!=SQLITE_DONE && !(stopped && rc==SQLITE_ROW))) return -1;
    *count=n;*next=stopped || n==limit?prev:through;return 0;
}

static inline int r2_ci_cue_materialize_owned_tx(sqlite3 *db,int64_t candidate,const R2CICueEvent *event,int projected)
{
    int64_t a=0,b=0;
    if(projected) {
        int anchor=r2_ci_ref_read_tx(db,&event->anchor,&a),source=r2_ci_ref_read_tx(db,&event->source,&b);
        if(anchor!=1 || source!=1) return anchor<0 || source<0?-1:1;
    } else if(r2_ci_ref(db,&event->anchor,&a) || r2_ci_ref(db,&event->source,&b)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_candidate_cue(candidate,source,anchor,queue,offer) "
        "SELECT id,?2,?3,?4,?5 FROM main.ci_candidate WHERE id=?1 AND "
        "((subject=?3 AND object<>?2) OR (object=?3 AND subject<>?2)) "
        "ON CONFLICT(candidate,source) DO NOTHING;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,b);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,a);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,event->queue.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,event->offer);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    /* A duplicate may refer to an earlier legitimate formation receipt.
       Validate the actual stored provenance rather than replacing it. */
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        "SELECT 1 FROM main.ci_candidate_cue q JOIN main.ci_candidate c ON c.id=q.candidate "
        "JOIN main.ci_ref a ON a.id=q.anchor JOIN main.ci_ref b ON b.id=q.source "
        "JOIN main.ci_formation_result f ON f.queue=q.queue AND f.offer=q.offer "
        "WHERE q.candidate=?1 AND q.source=?2 AND "
        "((c.subject=q.anchor AND c.object<>q.source) OR (c.object=q.anchor AND c.subject<>q.source)) "
        "AND a.owner=2 AND b.owner=2 AND a.generation=f.generation AND b.generation=f.generation "
        "AND a.native_id=f.prior_id AND b.native_id=f.turn_id;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,b);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* Read bounded coverage, independent of the latest eight materialized
 * cues. An unprocessed matching event or unfinished migration is not
 * evidence of completeness. Other anchors do not change this state.
 * A full examined page of excluded pairs leaves coverage unconfirmed
 * until the durable background cursor finishes that anchor range. */
static inline int r2_ci_cue_coverage_tx(sqlite3 *db,int64_t candidate,int *pending,int *older)
{
    *pending=*older=0;
    if(!db || sqlite3_get_autocommit(db) || candidate<=0) return -1;
    int present=r2_ci_candidate_cues_present(db);
    if(present<0) return -1;
    sqlite3_stmt *st=NULL;
    if(present) {
        int rc=sqlite3_prepare_v2(db,
            "SELECT 1 FROM main.ci_candidate_cue WHERE candidate=?1 ORDER BY id DESC LIMIT 1 OFFSET ?2;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,2,R2_CI_CUE_WINDOW);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(rc==SQLITE_ROW) {*older=1;rc=sqlite3_step(st);}
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    }
    int64_t exists=0;
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_cue_reconcile_state';",&exists)) return -1;
    if(!exists) { /* Legacy read-only index: no proof of historical fanout. */
        *pending=present;return 0;
    }
    R2EvidenceGeneration q={0};int64_t offer=0,global=0,after=0;int done=0;
    if(r2_ci_cue_state_tx(db,&q,&offer,&done,&global)) return -1;
    if(!done) {*pending=1;return 0;}
    R2EvidenceKey endpoints[2]={0};
    if(r2_ci_cue_candidate_tx(db,candidate,endpoints,&after)!=1) return -1;
    R2CICueEvent event={0};size_t n=0;int64_t through=0,next=0;
    if(r2_ci_scalar(db,"SELECT COALESCE(max(id),0) FROM main.ci_cue_event;",&through) ||
        through<after || r2_ci_cue_events_page_tx(db,endpoints,after,through,1,&event,&n,&next)) return -1;
    *pending=n!=0 || next<through;return 0;
}

/* A visit is not completed reconciliation. Commit only the scheduling
 * position here; the candidate's evidence cursor and cue inserts remain
 * atomic in the subsequent transaction. A candidate-specific rollback,
 * including a crash between these transactions, cannot starve later IDs.
 * No new ID extends the captured round. A legacy writer may advance the
 * old cursor beyond the saved bound; capture a new bound in that case. */
static inline int r2_ci_cue_visit_tx(sqlite3 *db,int64_t global,int64_t *candidate)
{
    *candidate=0;
    int64_t through=0;
    if(r2_ci_scalar(db,"SELECT candidate_through FROM main.ci_cue_reconcile_state WHERE singleton=1;",&through) ||
        through<0 || ((!through || global>through) &&
        r2_ci_scalar(db,"SELECT COALESCE(max(id),0) FROM main.ci_candidate;",&through))) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT id FROM main.ci_candidate WHERE id>?1 AND id<=?2 ORDER BY id LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,global);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,through);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        *candidate=sqlite3_column_int64(st,0);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && *candidate>global && *candidate<=through?
            sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!*candidate) through=0;
    st=NULL;
    rc=sqlite3_prepare_v2(db,"UPDATE main.ci_cue_reconcile_state SET candidate_after=?1,candidate_through=?2 WHERE singleton=1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,*candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,through);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1) return -1;
    int64_t saved_after=0,saved_through=0;
    if(r2_ci_scalar(db,"SELECT candidate_after FROM main.ci_cue_reconcile_state WHERE singleton=1;",&saved_after) ||
        r2_ci_scalar(db,"SELECT candidate_through FROM main.ci_cue_reconcile_state WHERE singleton=1;",&saved_through) ||
        saved_after!=*candidate || saved_through!=through) return -1;
    return 0;
}

/* Move only the scheduler's visit position, or complete one bootstrap
 * chunk. Publication runs in a second transaction so a blocked candidate
 * cannot prevent a later one from receiving a visit. */
static inline int r2_ci_cue_reconcile_select_tx(sqlite3 *db,R2CICueReconcile *out)
{
    if(!db || !out || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    R2EvidenceGeneration q={0};int64_t offer=0,global=0;int done=0;
    R2CICueReconcile v={0};
    if(r2_ci_cue_state_tx(db,&q,&offer,&done,&global) ||
        (done?r2_ci_cue_visit_tx(db,global,&v.candidate):r2_ci_cue_bootstrap_tx(db,q,offer,&v))) return -1;
    *out=v;
    return v.bootstrap || v.candidate?1:0;
}

/* Materialization and the candidate's event cursor are one transaction.
 * Projected callers must already own a fenced knowledge write. A missing
 * projected reference returns 1 for retry, with rollback by the owner. */
static inline int r2_ci_cue_reconcile_apply_tx(sqlite3 *db,int64_t candidate,int projected,R2CICueReconcile *out)
{
    if(!db || !out || candidate<=0 || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    R2CICueReconcile v={.candidate=candidate};int64_t next=0;
    R2EvidenceKey endpoints[2]={0};R2CICueEvent events[R2_CI_CUE_RECONCILE_BATCH]={0};
    if(r2_ci_cue_candidate_tx(db,candidate,endpoints,&v.after)!=1 ||
        r2_ci_scalar(db,"SELECT COALESCE(max(id),0) FROM main.ci_cue_event;",&v.through) ||
        v.through<v.after ||
        r2_ci_cue_events_page_tx(db,endpoints,v.after,v.through,R2_CI_CUE_RECONCILE_BATCH,events,&v.visited,&next)) return -1;
    for(size_t i=0;i<v.visited;i++) {
        int rc=r2_ci_cue_materialize_owned_tx(db,candidate,&events[i],projected);
        if(rc) return rc;
    }
    int ok=1;
    if(next!=v.after) {
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(db,
            "INSERT INTO main.ci_cue_reconcile_candidate(candidate,after_event) VALUES(?1,?2) "
            "ON CONFLICT(candidate) DO UPDATE SET after_event=excluded.after_event;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v.candidate);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,next);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
        R2EvidenceKey saved[2]={0};int64_t cursor=0;
        if(ok) ok=r2_ci_cue_candidate_tx(db,v.candidate,saved,&cursor)==1 && cursor==next &&
            r2_evidence_key_equal(&saved[0],&endpoints[0]) && r2_evidence_key_equal(&saved[1],&endpoints[1]);
    }
    if(!ok) return -1;
    *out=v;return 0;
}

static inline int r2_ci_cue_reconcile_step_using(sqlite3 *db,R2CIIndexBinding layout,
    const void *expected,R2CICueReconcile *out)
{
    if(!out) return -1;
    *out=(R2CICueReconcile){0};
    if(!db || !sqlite3_get_autocommit(db) || (!layout && !r2_ci_schema_ready(db)) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CICueReconcile v={0};
    int selected=(!layout || layout(db,expected))?r2_ci_cue_reconcile_select_tx(db,&v):-1;
    if(r2_ci_finish(db,selected>=0 && (!layout || layout(db,expected)))) return -1;
    if(v.bootstrap) {*out=v;return 1;}
    if(!v.candidate) return 0;
    /* Expose the failed visit's identity without claiming event progress. */
    out->candidate=v.candidate;
    if(sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=(!layout || layout(db,expected)) && !r2_ci_cue_reconcile_apply_tx(db,v.candidate,0,&v);
    if(r2_ci_finish(db,ok && (!layout || layout(db,expected)))) return -1;
    *out=v;return 1;
}
static inline int r2_ci_cue_reconcile_step(sqlite3 *db,R2CICueReconcile *out)
{return r2_ci_cue_reconcile_step_using(db,NULL,NULL,out);}
#endif
