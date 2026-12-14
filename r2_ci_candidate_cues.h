#ifndef R2_CI_CANDIDATE_CUES_H
#define R2_CI_CANDIDATE_CUES_H
#include "r2_ci_candidate.h"

/* Retrieval-linked comparison material, NOT a classification. Keep
 * durable distinct keys and the formation operation that discovered
 * each. A bounded recent window is used for one review; older rows
 * remain available for later explicit comparison. */
#define R2_CI_CUE_WINDOW 8
#define R2_CI_CUE_FANOUT 4
typedef struct {
    int64_t id;
    R2EvidenceKey key;
} R2CIComparisonCue;
static inline int r2_ci_candidate_cues_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_candidate_cue("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,candidate INTEGER NOT NULL REFERENCES ci_candidate(id),"
        "source INTEGER NOT NULL REFERENCES ci_ref(id),anchor INTEGER NOT NULL REFERENCES ci_ref(id),"
        "queue BLOB NOT NULL CHECK(typeof(queue)='blob' AND length(queue)=16 AND queue<>zeroblob(16)),"
        "offer INTEGER NOT NULL CHECK(offer>0),CHECK(source<>anchor),UNIQUE(candidate,source),"
        "FOREIGN KEY(queue,offer) REFERENCES ci_formation_result(queue,offer));"
        "CREATE INDEX IF NOT EXISTS main.ci_candidate_cue_recent ON ci_candidate_cue(candidate,id DESC);"
        "CREATE INDEX IF NOT EXISTS main.ci_candidate_cue_source ON ci_candidate_cue(source,candidate);",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}
static inline int r2_ci_candidate_cues_present(sqlite3 *db)
{
    int64_t n=0;
    if(!db || r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_candidate_cue';",&n)) return -1;
    return n==1?1:n==0?0:-1;
}

/* The exact pair was already committed in this caller-owned transaction.
 * Match only existing candidate endpoints to the selected prior source.
 * Admit at most four candidates, newest IDs first; do not infer semantic
 * equivalence or classify the new source. Repeated offers cannot create
 * additional votes. */
static inline int r2_ci_candidate_cues_add_owned_tx(sqlite3 *db,const R2EvidenceGeneration *queue,
    int64_t offer,const R2EvidenceKey *anchor,const R2EvidenceKey *source,int projected)
{
    if(!db || sqlite3_get_autocommit(db) || !r2_evidence_generation_valid(queue) || offer<=0 ||
        !r2_evidence_key_valid(anchor) || !r2_evidence_key_valid(source) ||
        anchor->owner!=R2_EVIDENCE_LIFE_LOG || source->owner!=R2_EVIDENCE_LIFE_LOG ||
        anchor->id>=source->id || memcmp(anchor->generation.bytes,source->generation.bytes,16)) return -1;
    /* Validate the durable pair rather than trusting two caller IDs. */
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT 1 FROM main.ci_formation_result WHERE queue=?1 AND offer=?2 AND generation=?3 AND prior_id=?4 AND turn_id=?5;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,queue->bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,offer);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,anchor->generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,anchor->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,source->id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    int64_t a=0,b=0;
    if(projected) {
        if(r2_ci_ref_read_tx(db,anchor,&a)!=1 || r2_ci_ref_read_tx(db,source,&b)!=1) return -1;
    } else if(r2_ci_ref(db,anchor,&a) || r2_ci_ref(db,source,&b)) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_candidate_cue(candidate,source,anchor,queue,offer) "
        "SELECT id,?2,?1,?3,?4 FROM ("
        "SELECT id FROM (SELECT id FROM main.ci_candidate WHERE subject=?1 AND object<>?2 ORDER BY id DESC LIMIT ?5) "
        "UNION SELECT id FROM (SELECT id FROM main.ci_candidate WHERE object=?1 AND subject<>?2 ORDER BY id DESC LIMIT ?5)"
        ") ORDER BY id DESC LIMIT ?5 "
        "ON CONFLICT(candidate,source) DO NOTHING;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,a);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,b);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,queue->bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,offer);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,5,R2_CI_CUE_FANOUT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

static inline int r2_ci_candidate_cues_add_tx(sqlite3 *db,const R2EvidenceGeneration *queue,
    int64_t offer,const R2EvidenceKey *anchor,const R2EvidenceKey *source)
{return r2_ci_candidate_cues_add_owned_tx(db,queue,offer,anchor,source,0);}

/* Same snapshot as candidate review. Legacy databases may have no
 * comparison table. Read newest distinct sources, not all history.
 * Verify provenance and anchor membership, without fetching payloads. */
static inline int r2_ci_candidate_cues_tx(sqlite3 *db,int64_t candidate,
    R2CIComparisonCue out[R2_CI_CUE_WINDOW],size_t *count)
{
    if(!out || !count) return -1;
    *count=0;
    if(!db || sqlite3_get_autocommit(db) || candidate<=0) return -1;
    int present=r2_ci_candidate_cues_present(db);
    if(present<=0) return present;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT q.id,s.generation,s.owner,s.native_id,"
        "((q.anchor=c.subject AND q.source<>c.object) OR (q.anchor=c.object AND q.source<>c.subject)) "
        "AND s.owner=2 AND a.owner=2 AND s.generation=f.generation AND a.generation=f.generation "
        "AND s.native_id=f.turn_id AND a.native_id=f.prior_id "
        "FROM main.ci_candidate_cue q LEFT JOIN main.ci_candidate c ON c.id=q.candidate "
        "LEFT JOIN main.ci_ref s ON s.id=q.source LEFT JOIN main.ci_ref a ON a.id=q.anchor "
        "LEFT JOIN main.ci_formation_result f ON f.queue=q.queue AND f.offer=q.offer "
        "WHERE q.candidate=?1 ORDER BY q.id DESC LIMIT ?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,2,R2_CI_CUE_WINDOW);
    size_t n=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        R2CIComparisonCue v={.id=sqlite3_column_int64(st,0)};
        if(n>=R2_CI_CUE_WINDOW || sqlite3_column_type(st,0)!=SQLITE_INTEGER ||
            v.id<=0 || (n && v.id>=out[n-1].id) || r2_ci_relation_key(st,1,&v.key) ||
            v.key.owner!=R2_EVIDENCE_LIFE_LOG || sqlite3_column_type(st,4)!=SQLITE_INTEGER ||
            sqlite3_column_int(st,4)!=1) {rc=SQLITE_ERROR;break;}
        out[n++]=v;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *count=n;return 0;
}

/* Read one durable cue in ascending identity order, validating its
 * original pair. IDs are discovery order, not semantic rank or native
 * chronology. A bounded seek can revisit cues outside the recent window. */
static inline int r2_ci_candidate_cue_next_tx(sqlite3 *db,int64_t candidate,
    int64_t after,int64_t through,R2CIComparisonCue *out)
{
    if(!out) return -1;
    *out=(R2CIComparisonCue){0};
    if(!db || sqlite3_get_autocommit(db) || candidate<=0 || after<0 || through<after) return -1;
    int present=r2_ci_candidate_cues_present(db);
    if(present<=0) return present;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT q.id,s.generation,s.owner,s.native_id,"
        "((q.anchor=c.subject AND q.source<>c.object) OR (q.anchor=c.object AND q.source<>c.subject)) "
        "AND s.owner=2 AND a.owner=2 AND s.generation=f.generation AND a.generation=f.generation "
        "AND s.native_id=f.turn_id AND a.native_id=f.prior_id "
        "FROM main.ci_candidate_cue q LEFT JOIN main.ci_candidate c ON c.id=q.candidate "
        "LEFT JOIN main.ci_ref s ON s.id=q.source LEFT JOIN main.ci_ref a ON a.id=q.anchor "
        "LEFT JOIN main.ci_formation_result f ON f.queue=q.queue AND f.offer=q.offer "
        "WHERE q.candidate=?1 AND q.id>?2 AND q.id<=?3 ORDER BY q.id LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,through);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIComparisonCue v={0};
    if(found) {
        v.id=sqlite3_column_int64(st,0);
        int ok=sqlite3_column_type(st,0)==SQLITE_INTEGER && v.id>after && v.id<=through &&
            !r2_ci_relation_key(st,1,&v.key) && v.key.owner==R2_EVIDENCE_LIFE_LOG &&
            sqlite3_column_type(st,4)==SQLITE_INTEGER && sqlite3_column_int(st,4)==1;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=v;
    return found;
}
static inline int r2_ci_candidate_cue_seek_tx(sqlite3 *db,int64_t candidate,int64_t after,R2CIComparisonCue *out)
{
    int n=r2_ci_candidate_cue_next_tx(db,candidate,after,INT64_MAX,out);
    if(n || !after) return n;
    return r2_ci_candidate_cue_next_tx(db,candidate,0,after,out);
}
#endif
