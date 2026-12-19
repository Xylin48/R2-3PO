#ifndef R2_CI_PREPARED_DELIVERY_H
#define R2_CI_PREPARED_DELIVERY_H
#include "r2_ci_prepared_apply.h"

/* Independent projection publication and ACK. A unit is exactly one
 * authenticated group; a positive replay result is not a new commit.
 * The caller owns both connections exclusively and supplies the external
 * prepared witness. No native evidence or model I/O inside these locks. */
typedef enum {
    R2_CI_PREPARED_DELIVERY_CLEANUP_FAILED=-2,
    R2_CI_PREPARED_DELIVERY_FAILED=-1,
    R2_CI_PREPARED_DELIVERY_IDLE=0,
    R2_CI_PREPARED_DELIVERY_APPLIED=1,
    R2_CI_PREPARED_DELIVERY_REPLAY=2,
    R2_CI_PREPARED_DELIVERY_ACKED=3,
    R2_CI_PREPARED_DELIVERY_COMMITTED_RELEASE_FAILED=4
} R2CIPreparedDeliveryResult;
static inline int r2_ci_prepared_cursor_equal(const R2CIPreparedCursor *a,const R2CIPreparedCursor *b)
{return a->after==b->after && !memcmp(a->digest,b->digest,32);}
static inline int r2_ci_prepared_cursor_group(const R2CIPreparedCursor *a,const R2CIPreparedGroup *g)
{return a->after==g->last && !memcmp(a->digest,g->digest,32);}
static inline int r2_ci_prepared_delivery_connections(sqlite3 *source,sqlite3 *target)
{return source && target && source!=target && sqlite3_get_autocommit(source) && sqlite3_get_autocommit(target) &&
    !sqlite3_next_stmt(source,NULL) && !sqlite3_next_stmt(target,NULL);}
static inline int r2_ci_prepared_advance_tx(sqlite3 *db,int role,const R2CIPreparedCursor *before,const R2CIPreparedGroup *g)
{
    if(!db || !before || !g || (role!=R2_CI_PREPARED_EPISODIC && role!=R2_CI_PREPARED_KNOWLEDGE) ||
        before->after<0 || before->after==INT64_MAX || g->first!=before->after+1 || g->last<g->first ||
        sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    const char *sql=role==R2_CI_PREPARED_EPISODIC?
        "UPDATE main.r2_ci_projection_group_ack_v1 SET after_id=?,digest=? WHERE id=1 AND after_id=? AND digest=?;":
        "UPDATE main.r2_ci_projection_group_target_v1 SET after_id=?,digest=? WHERE id=1 AND after_id=? AND digest=?;";
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,g->last);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,g->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,before->after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,before->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_DONE && sqlite3_changes(db)==1;
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}
static inline int r2_ci_prepared_receipt_tx(sqlite3 *db,const R2CIPreparedCursor *before,const R2CIPreparedGroup *g)
{
    if(!db || !before || !g || before->after<0 || before->after==INT64_MAX ||
        g->first!=before->after+1 || g->last<g->first || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"INSERT INTO main.r2_ci_projection_group_receipt_v1(first,last,prior,digest) VALUES(?,?,?,?);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,g->first);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,g->last);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,before->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,g->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_DONE && sqlite3_changes(db)==1;
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}
static inline int r2_ci_prepared_same_rows_tx(sqlite3 *source,sqlite3 *target,const R2CIPreparedManifest *m)
{
    return r2_ci_prepared_rows_equal_tx(source,target,m);
}
/* Resolve exactly one pending group under the source write reservation.
 * Target receipt and cursor are checked in the same target transaction. */
static inline int r2_ci_prepared_delivery_state_tx(sqlite3 *source,sqlite3 *target,const R2CIPreparedManifest *m,
    R2CIPreparedCursor *a,R2CIPreparedCursor *b,int64_t *head,R2CIPreparedGroup *g)
{
    if(r2_ci_prepared_source_cursor_tx(source,m,a,head) || r2_ci_prepared_target_cursor_tx(source,target,m,b)) return -1;
    int next=r2_ci_prepared_group_next_tx(source,m,a->after,g);
    if(next<0 || (!next && (a->after!=*head || !r2_ci_prepared_cursor_equal(a,b)))) return -1;
    if(next && !r2_ci_prepared_cursor_equal(a,b) && !r2_ci_prepared_cursor_group(b,g)) return -1;
    return next;
}
static inline R2CIPreparedDeliveryResult r2_ci_prepared_delivery_finish(sqlite3 *source,sqlite3 *target,
    R2CIPreparedDeliveryResult status,const R2CIPreparedGroup *g,R2CIPreparedGroup *out)
{
    int a=r2_ci_prepared_rollback_owned(target),b=r2_ci_prepared_rollback_owned(source);
    if(a || b) status=(status==R2_CI_PREPARED_DELIVERY_APPLIED || status==R2_CI_PREPARED_DELIVERY_ACKED)?
        R2_CI_PREPARED_DELIVERY_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_DELIVERY_CLEANUP_FAILED;
    if(status>R2_CI_PREPARED_DELIVERY_IDLE) *out=*g;
    return status;
}
/* Commit only the knowledge group. On a previous successful destination
 * commit, verify the exact receipt and final images without writing again.
 * A failed/uncertain commit must be reopened and inspected, never ACKed. */
static inline R2CIPreparedDeliveryResult r2_ci_prepared_project_next(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedGroup *out)
{
    if(!out) return R2_CI_PREPARED_DELIVERY_FAILED;
    *out=(R2CIPreparedGroup){0};
    if(!m || !r2_ci_prepared_delivery_connections(source,target) ||
        sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_DELIVERY_FAILED;
    R2CIPreparedGroup g={0};R2CIPreparedCursor a={0},b={0},verify={0};int64_t head=0;
    R2CIPreparedDeliveryResult status=R2_CI_PREPARED_DELIVERY_FAILED;
    if(sqlite3_exec(target,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
    int next=r2_ci_prepared_delivery_state_tx(source,target,m,&a,&b,&head,&g);
    if(next<0) goto done;
    if(!next) {
        /* The idle state already authenticated the two cursors at head
           in these same transactions. No intervening writes occurred.
           Retain canonical row and sealed-base validation without a
           second complete receipt-chain walk. */
        if(r2_ci_prepared_current_rows_tx(source,target,m,a.after)) status=R2_CI_PREPARED_DELIVERY_IDLE;
        goto done;
    }
    if(r2_ci_prepared_cursor_group(&b,&g)) {
        if(!r2_ci_prepared_group_images_tx(source,target,m,&g,0) && r2_ci_prepared_fk_clean(target) &&
            (g.last!=head || r2_ci_prepared_same_rows_tx(source,target,m))) status=R2_CI_PREPARED_DELIVERY_REPLAY;
        goto done;
    }
    if(!b.after) {
        unsigned char base[32];
        if(r2_ci_prepared_rows_hash_tx(target,m,base) || memcmp(base,m->base,32)) goto done;
    }
    if(r2_ci_prepared_group_images_tx(source,target,m,&g,1) || !r2_ci_prepared_fk_clean(target) ||
        r2_ci_prepared_receipt_tx(target,&a,&g) || r2_ci_prepared_advance_tx(target,R2_CI_PREPARED_KNOWLEDGE,&a,&g) ||
        r2_ci_prepared_target_cursor_tx(source,target,m,&verify) || !r2_ci_prepared_cursor_group(&verify,&g) ||
        r2_ci_prepared_group_images_tx(source,target,m,&g,0) || (g.last==head && !r2_ci_prepared_same_rows_tx(source,target,m))) goto done;
    if(sqlite3_exec(target,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(target)) status=R2_CI_PREPARED_DELIVERY_APPLIED;
done:
    return r2_ci_prepared_delivery_finish(source,target,status,&g,out);
}
/* Observe an independently committed destination in a target snapshot,
 * then acknowledge the exact group in a separate source transaction.
 * This never advances the consolidation queue or workspace receipts. */
static inline R2CIPreparedDeliveryResult r2_ci_prepared_ack_next(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedGroup *out)
{
    if(!out) return R2_CI_PREPARED_DELIVERY_FAILED;
    *out=(R2CIPreparedGroup){0};
    if(!m || !r2_ci_prepared_delivery_connections(source,target) ||
        sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_DELIVERY_FAILED;
    R2CIPreparedGroup g={0};R2CIPreparedCursor a={0},b={0},verify={0};int64_t head=0,verify_head=0;
    R2CIPreparedDeliveryResult status=R2_CI_PREPARED_DELIVERY_FAILED;
    if(sqlite3_exec(target,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
    int next=r2_ci_prepared_delivery_state_tx(source,target,m,&a,&b,&head,&g);
    if(next<0) goto done;
    if(!next) {
        /* The idle state already authenticated the two cursors at head
           in these same transactions. No intervening writes occurred.
           Retain canonical row and sealed-base validation without a
           second complete receipt-chain walk. */
        if(r2_ci_prepared_current_rows_tx(source,target,m,a.after)) status=R2_CI_PREPARED_DELIVERY_IDLE;
        goto done;
    }
    if(!r2_ci_prepared_cursor_group(&b,&g) || r2_ci_prepared_group_images_tx(source,target,m,&g,0) ||
        !r2_ci_prepared_fk_clean(target) || (g.last==head && !r2_ci_prepared_same_rows_tx(source,target,m))) goto done;
    sqlite3_int64 source_changes=sqlite3_total_changes64(source);
    if(r2_ci_prepared_advance_tx(source,R2_CI_PREPARED_EPISODIC,&a,&g) ||
        r2_ci_prepared_source_cursor_tx(source,m,&verify,&verify_head) || verify_head!=head ||
        !r2_ci_prepared_cursor_equal(&verify,&b)) goto done;
    /* When only the ACK changed, the target read snapshot and source
       canonical rows still carry the proof above. Recheck both roles in
       full if the ACK caused additional writes. */
    if(g.last==head && (sqlite3_total_changes64(source)-source_changes!=1 ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE || sqlite3_txn_state(target,"main")!=SQLITE_TXN_READ) &&
        r2_ci_prepared_current_tx(source,target,m,&verify)) goto done;
    if(sqlite3_exec(source,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(source)) status=R2_CI_PREPARED_DELIVERY_ACKED;
done:
    return r2_ci_prepared_delivery_finish(source,target,status,&g,out);
}
#endif
