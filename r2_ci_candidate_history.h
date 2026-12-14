#ifndef R2_CI_CANDIDATE_HISTORY_H
#define R2_CI_CANDIDATE_HISTORY_H
#include "r2_ci_candidate.h"

/* Read-only cursor for the preserved classification ledger. Capture a
 * high-water mark once, then read ascending pages within that boundary.
 * Each page is an observed registry snapshot, not an atomic snapshot of
 * all native sources. Never turn a page-local count into global support.
 * No stored cursor, owner callback, or raw native payload is required. */
typedef struct {
    int64_t id;
    R2CILineage lineage;
    int polarity;
} R2CIHistoryRow;
typedef struct {
    int64_t candidate,after,through,next_after;
    size_t count;
    int has_more;
    R2CIHistoryRow rows[R2_CI_CANDIDATE_LIMIT];
} R2CIHistoryPage;

/* Shared decoder for ordered history traversal. Columns 0..12 are
 * canonical across the page and whole-history reduction paths. */
static inline int r2_ci_history_row_read(sqlite3_stmt *st,R2CIHistoryRow *out)
{
    if(!st || !out) return -1;
    sqlite3_int64 polarity=sqlite3_column_int64(st,1),basis=sqlite3_column_int64(st,2);
    if(sqlite3_column_type(st,1)!=SQLITE_INTEGER || sqlite3_column_type(st,2)!=SQLITE_INTEGER ||
        (polarity!=-1 && polarity!=1) || (basis!=R2_CI_LINEAGE_DIRECT && basis!=R2_CI_LINEAGE_JOURNAL)) return -1;
    R2CIHistoryRow row={.id=sqlite3_column_int64(st,0),.polarity=(int)polarity};
    R2CIRevision *a=&row.lineage.evidence,*b=&row.lineage.root;
    row.lineage.basis=(R2CILineageBasis)basis;
    a->revision=sqlite3_column_int64(st,3);b->revision=sqlite3_column_int64(st,4);
    /* These are original recorded classification receipts, not current
       native availability. The observation counter was not retained
       in the historical classification schema. Leave it unknown (0). */
    a->status=b->status=R2_CI_RESOLVED;
    a->known=b->known=R2_CI_REV_PRESENT;
    const void *ad=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==32?sqlite3_column_blob(st,5):NULL;
    const void *bd=sqlite3_column_type(st,6)==SQLITE_BLOB && sqlite3_column_bytes(st,6)==32?sqlite3_column_blob(st,6):NULL;
    if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || row.id<=0 ||
        sqlite3_column_type(st,1)!=SQLITE_INTEGER || sqlite3_column_type(st,2)!=SQLITE_INTEGER ||
        sqlite3_column_type(st,3)!=SQLITE_INTEGER || sqlite3_column_type(st,4)!=SQLITE_INTEGER ||
        (row.polarity!=1 && row.polarity!=-1) || a->revision<=0 || b->revision<=0 || !ad || !bd ||
        r2_ci_relation_key(st,7,&a->key) || r2_ci_relation_key(st,10,&b->key) ||
        b->key.owner!=R2_EVIDENCE_LIFE_LOG || a->key.id!=b->key.id ||
        memcmp(a->key.generation.bytes,b->key.generation.bytes,16) ||
        !((row.lineage.basis==R2_CI_LINEAGE_DIRECT && a->key.owner==R2_EVIDENCE_LIFE_LOG &&
           a->revision==b->revision && !memcmp(ad,bd,32)) ||
          (row.lineage.basis==R2_CI_LINEAGE_JOURNAL && a->key.owner==R2_EVIDENCE_SENSORY_INDEX))) return -1;
    memcpy(a->digest,ad,32);memcpy(b->digest,bd,32);
    *out=row;return 0;
}
static inline int r2_ci_candidate_history_page_using_tx(sqlite3 *db,int64_t candidate,
    int64_t after,int64_t through,size_t limit,R2CIIndexBinding layout,const void *expected,R2CIHistoryPage *out)
{
    if(!out) return -1;
    *out=(R2CIHistoryPage){0};
    if(!db || candidate<=0 || after<0 || through<after || !limit ||
        limit>R2_CI_CANDIDATE_LIMIT || sqlite3_get_autocommit(db) ||
        (layout?!layout(db,expected):!r2_ci_schema_ready(db))) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT 1 FROM main.ci_candidate WHERE id=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) rc=sqlite3_step(st);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(!ok || !found) return ok?0:-1;
    R2CIHistoryPage p={.candidate=candidate,.after=after,.through=through,.next_after=after};
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        "SELECT e.id,e.polarity,e.basis,e.ev_rev,e.root_rev,e.ev_digest,e.root_digest,"
        "a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id "
        "FROM main.ci_candidate_evidence e LEFT JOIN main.ci_ref a ON a.id=e.evidence "
        "LEFT JOIN main.ci_ref b ON b.id=e.root "
        "WHERE e.candidate=?1 AND e.id>?2 AND e.id<=?3 ORDER BY e.id LIMIT ?4;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,(int64_t)limit+1);
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        R2CIHistoryRow row={0};
        if(r2_ci_history_row_read(st,&row) || row.id<=p.next_after || row.id>through) {rc=SQLITE_ERROR;break;}
        if(p.count==limit) {
            p.has_more=1;rc=sqlite3_step(st);
            if(rc!=SQLITE_DONE) rc=SQLITE_ERROR;
            break;
        }
        p.rows[p.count++]=row;p.next_after=row.id;
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(!ok || (layout && !layout(db,expected))) return -1;
    *out=p;return 1;
}

static inline int r2_ci_candidate_history_page(sqlite3 *db,int64_t candidate,
    int64_t after,int64_t through,size_t limit,R2CIHistoryPage *out)
{
    if(!out) return -1;
    *out=(R2CIHistoryPage){0};
    if(!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIHistoryPage p={0};
    int n=r2_ci_candidate_history_page_using_tx(db,candidate,after,through,limit,NULL,NULL,&p);
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n==1) *out=p;
    return n;
}
#endif
