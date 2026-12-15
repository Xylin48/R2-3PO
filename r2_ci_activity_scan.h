#ifndef R2_CI_ACTIVITY_SCAN_H
#define R2_CI_ACTIVITY_SCAN_H

#include "r2_ci_activity_sqlite.h"

/* Historical activity backfill; each session and its boundaries come from
 * one owner snapshot. Examined range is not proof of complete coverage. */
typedef struct {
    int64_t id,through,after,excluded_nonpositive;
    R2EvidenceGeneration generation;
    int done;
} R2CIActivityScan;

static inline int r2_ci_activity_scan_init(sqlite3 *db)
{
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_activity_scan("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "through_id INTEGER NOT NULL CHECK(through_id>=0),after_id INTEGER NOT NULL DEFAULT 0 CHECK(after_id>=0 AND after_id<=through_id),"
        "done INTEGER NOT NULL DEFAULT 0 CHECK(done IN(0,1) AND (done=0 OR after_id=through_id)),"
        "excluded_nonpositive INTEGER NOT NULL CHECK(excluded_nonpositive>=0));"
        "CREATE TABLE IF NOT EXISTS main.ci_activity_scan_gap(scan_id INTEGER NOT NULL REFERENCES ci_activity_scan(id),"
        "native_id INTEGER NOT NULL CHECK(native_id>0),reason INTEGER NOT NULL CHECK(reason=1),PRIMARY KEY(scan_id,native_id));",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}

static inline int r2_ci_activity_scan_read_tx(sqlite3 *db,int64_t id,R2CIActivityScan *out);

static inline int r2_ci_activity_scan_same(const R2CIActivityScan *a,const R2CIActivityScan *b)
{
    return a->id==b->id && a->through==b->through && a->after==b->after &&
        a->excluded_nonpositive==b->excluded_nonpositive && a->done==b->done &&
        !memcmp(a->generation.bytes,b->generation.bytes,R2_EVIDENCE_GENERATION_BYTES);
}

/* A new scan is deliberate: later rescans can examine corrected source rows. */
static inline int r2_ci_activity_scan_begin(sqlite3 *db,const R2EvidenceBounds *bounds,
    int64_t *out)
{
    if (!out) return -1;
    *out=0;
    if (!db || !bounds || bounds->owner!=R2_EVIDENCE_ACTIVITY ||
        !r2_evidence_generation_valid(&bounds->generation) || bounds->through<0 || bounds->excluded_nonpositive<0 ||
        !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_activity_scan(generation,through_id,done,excluded_nonpositive) VALUES(?1,?2,?2=0,?3);",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,bounds->generation.bytes,R2_EVIDENCE_GENERATION_BYTES,SQLITE_TRANSIENT);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,bounds->through);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,bounds->excluded_nonpositive);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t id=sqlite3_last_insert_rowid(db);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1 && id>0;
    R2CIActivityScan expected={.id=id,.through=bounds->through,.excluded_nonpositive=bounds->excluded_nonpositive,
        .generation=bounds->generation,.done=bounds->through==0},actual={0};
    if(ok) ok=r2_ci_activity_scan_read_tx(db,id,&actual)==1 && r2_ci_activity_scan_same(&expected,&actual);
    if (r2_ci_finish(db,ok)) return -1;
    *out=id;
    return 0;
}

/* Read the actual stored state, including inside the owning write. */
static inline int r2_ci_activity_scan_read_tx(sqlite3 *db,int64_t id,R2CIActivityScan *out)
{
    if (!out) return -1;
    *out=(R2CIActivityScan){0};
    if (!db || id<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT generation,through_id,after_id,done,excluded_nonpositive FROM main.ci_activity_scan WHERE id=?1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    R2CIActivityScan s={.id=id};
    if (found) {
        const void *g=sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==R2_EVIDENCE_GENERATION_BYTES?sqlite3_column_blob(st,0):NULL;
        if (!g || sqlite3_column_type(st,1)!=SQLITE_INTEGER || sqlite3_column_type(st,2)!=SQLITE_INTEGER || sqlite3_column_type(st,3)!=SQLITE_INTEGER || sqlite3_column_type(st,4)!=SQLITE_INTEGER) rc=SQLITE_ERROR;
        else {
            memcpy(s.generation.bytes,g,R2_EVIDENCE_GENERATION_BYTES);
            s.through=sqlite3_column_int64(st,1);s.after=sqlite3_column_int64(st,2);s.excluded_nonpositive=sqlite3_column_int64(st,4);
            sqlite3_int64 done=sqlite3_column_int64(st,3);
            int ok=r2_evidence_generation_valid(&s.generation) && s.after>=0 && s.after<=s.through && s.excluded_nonpositive>=0 &&
                (done==0 || (done==1 && s.after==s.through));
            if(ok) s.done=(int)done;
            rc=ok?sqlite3_step(st):SQLITE_ERROR;
        }
    }
    if (sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if (found) *out=s;
    return found;
}

static inline int r2_ci_activity_scan_read(sqlite3 *db,int64_t id,R2CIActivityScan *out)
{
    if (!out) return -1;
    *out=(R2CIActivityScan){0};
    if (!db || id<=0 || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db)) return -1;
    return r2_ci_activity_scan_read_tx(db,id,out);
}

/* Atomically record the examined position and any invalid-activity gap.
 * A stale scan reader cannot overwrite a newer checkpoint. */
static inline int r2_ci_activity_scan_checkpoint(sqlite3 *db,const R2CIActivityScan *s,
    int64_t next,int done,int64_t gap)
{
    if (!db || !s || s->id<=0 || s->done || s->after<0 || s->after>s->through ||
        s->excluded_nonpositive<0 || !r2_evidence_generation_valid(&s->generation) || (done!=0 && done!=1) ||
        next<s->after || next>s->through || (done && next!=s->through) ||
        (!done && next==s->after) || (gap && (gap<=s->after || gap>next)) ||
        !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"UPDATE main.ci_activity_scan SET after_id=?1,done=?2 WHERE id=?3 AND after_id=?4 AND done=0 AND generation=?5 AND through_id=?6 AND excluded_nonpositive=?7;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,next);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,2,done);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,s->id);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,s->after);
    if (rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,s->generation.bytes,R2_EVIDENCE_GENERATION_BYTES,SQLITE_TRANSIENT);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,s->through);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,7,s->excluded_nonpositive);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if (ok && gap) {
        st=NULL;rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_activity_scan_gap(scan_id,native_id,reason) VALUES(?1,?2,1);",-1,&st,NULL);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,s->id);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,gap);
        if (rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    }
    /* The new gap and cursor are one receipt. A successful statement
     * count does not prove that either survived the transaction. */
    if(ok && gap) {
        st=NULL;rc=sqlite3_prepare_v2(db,"SELECT reason FROM main.ci_activity_scan_gap WHERE scan_id=?1 AND native_id=?2;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,s->id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,gap);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_int64(st,0)==1;
        if(ok) ok=sqlite3_step(st)==SQLITE_DONE;
        if(sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    }
    R2CIActivityScan expected=*s,actual={0};expected.after=next;expected.done=done;
    if(ok) ok=r2_ci_activity_scan_read_tx(db,s->id,&actual)==1 && r2_ci_activity_scan_same(&expected,&actual);
    return r2_ci_finish(db,ok);
}

typedef int (*R2CIActivityNext)(void *context,int64_t after,int64_t through,R2EvidenceActivityBundle *out);

static inline int r2_ci_owner_activity_next(void *context,int64_t after,int64_t through,R2EvidenceActivityBundle *out)
{
    (void)context;
    return r2_log_activity_evidence_next(after,through,out);
}

/* 1 range examined, 0 progress, -1 blocked/error. Invalid source structure
 * records a gap. Destination errors block instead of silently skipping.
 * A replay after a failed checkpoint is safe for an unchanged source. */
static inline int r2_ci_activity_scan_step(sqlite3 *db,int64_t scan,R2CIActivityNext read,void *context)
{
    R2CIActivityScan s={0};
    if (!read || r2_ci_activity_scan_read(db,scan,&s)!=1) return -1;
    if (s.done) return 1;
    R2EvidenceActivityBundle b={0};
    int rc=read(context,s.after,s.through,&b);
    int ok=rc==0 && !memcmp(b.session.generation.bytes,s.generation.bytes,R2_EVIDENCE_GENERATION_BYTES);
    int64_t next=s.after,gap=0;
    int done=0;
    const R2EvidencePage *p=&b.session.page;
    if (ok && !p->count) {
        ok=!p->has_more && p->next_after_id==s.after;
        next=s.through;done=1;
    } else if (ok && p->count==1 && p->records) {
        const R2EvidenceRecord *r=p->records;
        ok=r2_evidence_record_valid(r) && r->owner==R2_EVIDENCE_ACTIVITY && r->id>s.after && r->id<=s.through && p->next_after_id==r->id && (!p->has_more || r->id<s.through);
        if (ok) {
            /* The session page is a one-row range page, not an exact lookup.
             * Strip only its lookahead for the exact-bundle ingestion API. */
            R2EvidenceActivityBundle exact=b;
            exact.session.page.has_more=0;
            R2CIActivity expected={.id=1,.revision=1,.ended=b.has_end};
            if (!b.refs_valid || r2_ci_relation_snapshot_key(&exact.session,R2_EVIDENCE_ACTIVITY,&expected.session) ||
                r2_ci_relation_snapshot_key(&b.start,R2_EVIDENCE_LIFE_LOG,&expected.start) ||
                (b.has_end && r2_ci_relation_snapshot_key(&b.end,R2_EVIDENCE_LIFE_LOG,&expected.end)) ||
                !r2_ci_activity_matches(&expected,r,b.start.page.records,b.has_end?b.end.page.records:NULL)) gap=r->id;
            else {
                int64_t episode=0;
                ok=r2_ci_ingest_activity_bundle(db,&exact,&episode)==0 && episode>0;
            }
            done=!p->has_more;next=done?s.through:r->id;
        }
    } else ok=0;
    r2_evidence_activity_bundle_release(&b);
    if (!ok || r2_ci_activity_scan_checkpoint(db,&s,next,done,gap)) return -1;
    return done;
}

#endif
