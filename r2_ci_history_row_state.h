#ifndef R2_CI_HISTORY_ROW_STATE_H
#define R2_CI_HISTORY_ROW_STATE_H
#include "r2_ci_candidate_history.h"

/* Global supersession lookup without scanning all revisions of a root.
 * The only supported canonical lineage is a Life Log turn and its
 * conversation journal mirror. Lookup the exact current revision of
 * either using the existing unique classification identity prefix.
 * A different polarity on the same current revision remains a dispute. */
typedef enum {
    R2_CI_HISTORY_ROW_ERROR=-1,R2_CI_HISTORY_ROW_CURRENT=1,
    R2_CI_HISTORY_ROW_STALE,R2_CI_HISTORY_ROW_UNAVAILABLE,R2_CI_HISTORY_ROW_HISTORICAL
} R2CIHistoryRowState;
static inline int r2_ci_history_current_class_tx(sqlite3 *db,int64_t candidate,int64_t root_ref,
    const R2EvidenceKey *key,const R2CIRevision *root,int basis)
{
    R2CIRevision ev={0};
    int found=r2_ci_revision_read_tx(db,key,&ev);
    if(found<0) return -1;
    if(!found || ev.status!=R2_CI_RESOLVED ||
        r2_ci_registry_dependency_tx(db,&ev)!=R2_CI_RESOLVED) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT 1 FROM main.ci_candidate_evidence WHERE candidate=?1 "
        "AND evidence=(SELECT id FROM main.ci_ref WHERE generation=?2 AND owner=?3 AND native_id=?4) "
        "AND root=?5 AND ev_rev=?6 AND root_rev=?7 AND ev_digest=?8 AND root_digest=?9 AND basis=?10 LIMIT 1;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,key->generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,key->owner);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,key->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,root_ref);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,ev.revision);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,7,root->revision);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,8,ev.digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,9,root->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,10,basis);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    found=rc==SQLITE_ROW;
    if(found) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}

/* Evaluate one historical row against the same observed registry epoch
 * as the caller's reduction. Match the small-window review semantics,
 * but permit a newer explicit classification anywhere in the ledger
 * to supersede an older revision. No inferred classification. */
static inline R2CIHistoryRowState r2_ci_history_row_state_tx(sqlite3 *db,int64_t candidate,
    int64_t root_ref,const R2CIHistoryRow *row)
{
    if(!db || sqlite3_get_autocommit(db) || !row || candidate<=0 || root_ref<=0)
        return R2_CI_HISTORY_ROW_ERROR;
    const R2CIRevision *a=&row->lineage.evidence,*b=&row->lineage.root;
    R2CIRevision na={0},nb={0};
    int x=r2_ci_revision_read_tx(db,&a->key,&na),y=r2_ci_revision_read_tx(db,&b->key,&nb);
    if(x<0 || y<0) return R2_CI_HISTORY_ROW_ERROR;
    R2CIHistoryRowState state=R2_CI_HISTORY_ROW_UNAVAILABLE;
    if(x && y && na.status==R2_CI_RESOLVED && nb.status==R2_CI_RESOLVED) {
        if(!r2_ci_revision_matches(a,&na) || !r2_ci_revision_matches(b,&nb))
            state=R2_CI_HISTORY_ROW_STALE;
        else if(r2_ci_registry_dependency_tx(db,&na)==R2_CI_RESOLVED &&
                r2_ci_registry_dependency_tx(db,&nb)==R2_CI_RESOLVED)
            return R2_CI_HISTORY_ROW_CURRENT;
    }
    if(!y || nb.status!=R2_CI_RESOLVED ||
        r2_ci_registry_dependency_tx(db,&nb)!=R2_CI_RESOLVED) return state;
    int superseded=0;
    if(nb.revision>b->revision) {
        superseded=r2_ci_history_current_class_tx(db,candidate,root_ref,&b->key,&nb,R2_CI_LINEAGE_DIRECT);
        if(!superseded) {
            R2EvidenceKey mirror={b->key.generation,R2_EVIDENCE_SENSORY_INDEX,b->key.id};
            superseded=r2_ci_history_current_class_tx(db,candidate,root_ref,&mirror,&nb,R2_CI_LINEAGE_JOURNAL);
        }
    } else if(nb.revision==b->revision && x && na.revision>a->revision)
        superseded=r2_ci_history_current_class_tx(db,candidate,root_ref,&a->key,&nb,row->lineage.basis);
    if(superseded<0) return R2_CI_HISTORY_ROW_ERROR;
    return superseded?R2_CI_HISTORY_ROW_HISTORICAL:state;
}
#endif
