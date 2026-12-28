#ifndef R2_CI_PREPARED_READ_H
#define R2_CI_PREPARED_READ_H
#include "r2_ci_prepared_open.h"

/* Current-cut readers own a source writer reservation and a knowledge
 * read snapshot. The trusted callback may read only that snapshot; no
 * native/model I/O or retained statements. Return 0 success, 1 semantic
 * retry/absence, -1 failure, -2 cleanup failure. */
typedef int (*R2CIPreparedKnowledgeRead)(sqlite3 *,void *);
typedef struct {
    sqlite3 *source,*knowledge;
    const R2CIPreparedManifest *manifest;
    sqlite3_int64 source_changes,knowledge_changes;
} R2CIPreparedKnowledgeReadCut;
typedef int (*R2CIPreparedKnowledgeScopedRead)(sqlite3 *,void *,const R2CIPreparedKnowledgeReadCut *);

/* The owner constructs this witness only after the complete current-cut
 * check and both read authorizers. It lives only for this callback.
 * No durable or cross-transaction identity cache is introduced. */
static inline int r2_ci_prepared_knowledge_read_bound(sqlite3 *db,const void *context)
{
    const R2CIPreparedKnowledgeReadCut *cut=context;
    return cut && db && db==cut->knowledge && cut->source && cut->manifest &&
        sqlite3_txn_state(cut->source,"main")==SQLITE_TXN_WRITE &&
        sqlite3_txn_state(db,"main")==SQLITE_TXN_READ &&
        !sqlite3_get_autocommit(cut->source) && !sqlite3_get_autocommit(db) &&
        sqlite3_total_changes64(cut->source)==cut->source_changes &&
        sqlite3_total_changes64(db)==cut->knowledge_changes;
}
enum { R2_CI_PREPARED_READ_PENDING=2 };

static inline int r2_ci_prepared_read_current_mode(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedKnowledgeRead read,R2CIPreparedKnowledgeScopedRead scoped,
    void *context,int classify_open)
{
    if(!m || (!read==!scoped) || !r2_ci_prepared_delivery_connections(source,knowledge)) {
        r2_ci_prepared_cut_proof_clear(proof);return -1;
    }
    int reserved=sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reserved!=SQLITE_OK) {
        if(!r2_ci_prepared_reservation_blocked(source,knowledge,reserved)) r2_ci_prepared_cut_proof_clear(proof);
        return -1;
    }
    R2CIPreparedCursor before={0};R2CIPreparedReadGuard guard={0};
    int source_guard=0,knowledge_guard=0,cleanup=0,status=-1;
    int authenticated_current=0;
    if(sqlite3_exec(knowledge,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
    if(classify_open) {
        R2CIPreparedOpenState open=r2_ci_prepared_open_state_owned_using_tx(source,knowledge,m,0,proof,&authenticated_current);
        if(open==R2_CI_PREPARED_OPEN_PENDING || open==R2_CI_PREPARED_OPEN_REPLAY) {
            status=R2_CI_PREPARED_READ_PENDING;
            goto done;
        }
        if(open!=R2_CI_PREPARED_OPEN_CURRENT) goto done;
    }
    /* A matching current proof was already checked within these same
     * snapshots during classification. A cold classification still
     * takes the original current-proof path before invoking the reader. */
#ifdef R2_TEST_PREPARED_LAYOUT
    if(r2_ci_foreground_cut_witness) authenticated_current=0;
#endif
    if((!authenticated_current && r2_ci_prepared_current_proof_tx(source,knowledge,m,proof,&before)) ||
        sqlite3_set_authorizer(source,r2_ci_prepared_read_authorize,&guard)!=SQLITE_OK) goto done;
    source_guard=1;
    if(sqlite3_set_authorizer(knowledge,r2_ci_prepared_read_authorize,&guard)!=SQLITE_OK) goto done;
    knowledge_guard=1;
    sqlite3_int64 source_changes=sqlite3_total_changes64(source);
    sqlite3_int64 knowledge_changes=sqlite3_total_changes64(knowledge);
    R2CIPreparedKnowledgeReadCut cut={source,knowledge,m,source_changes,knowledge_changes};
    int rc=scoped?scoped(knowledge,context,&cut):read(knowledge,context);
    /* The full proof belongs to these same owned snapshots. The guards
       prevent callbacks from replacing the transactions or writing either
       role; an unchanged cut needs no second history and row scan. */
    if(rc<0 || rc>1 || guard.denied || sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(knowledge,NULL) ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE ||
        sqlite3_txn_state(knowledge,"main")!=SQLITE_TXN_READ ||
        sqlite3_total_changes64(source)!=source_changes ||
        sqlite3_total_changes64(knowledge)!=knowledge_changes) goto done;
    status=rc;
done:
    if(knowledge_guard && sqlite3_set_authorizer(knowledge,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(source_guard && sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(knowledge)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(cleanup || status<0) r2_ci_prepared_cut_proof_clear(proof);
    return cleanup?-2:status;
}
static inline int r2_ci_prepared_read_current_proof(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedKnowledgeRead read,void *context)
{return r2_ci_prepared_read_current_mode(source,knowledge,m,proof,read,NULL,context,0);}
static inline int r2_ci_prepared_read_current_scoped(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedKnowledgeScopedRead read,void *context)
{return r2_ci_prepared_read_current_mode(source,knowledge,m,proof,NULL,read,context,0);}
/* Owners that need the restart state can classify and read under one
 * reservation. Pending/replay returns without invoking the callback. */
static inline int r2_ci_prepared_read_classified(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedKnowledgeScopedRead read,void *context)
{return r2_ci_prepared_read_current_mode(source,knowledge,m,proof,NULL,read,context,1);}

static inline int r2_ci_prepared_read_current(sqlite3 *source,sqlite3 *knowledge,
    const R2CIPreparedManifest *m,R2CIPreparedKnowledgeRead read,void *context)
{return r2_ci_prepared_read_current_proof(source,knowledge,m,NULL,read,context);}
#endif
