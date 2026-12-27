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
/* Observe, rather than authorize, a single owner's metadata statement.
 * Extra trigger programs, FK actions or unexpected SQL force the full
 * validation path even if SQLite's total change count cannot see an
 * implicit REPLACE deletion. The original statement is still executed. */
typedef struct {const char *table;int action,uncertain;} R2CIPreparedMetaTrace;
static inline int r2_ci_prepared_meta_trace(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    (void)second;
    R2CIPreparedMetaTrace *t=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE)
        return SQLITE_OK;
    if(action==t->action && first && schema && !program && !strcmp(schema,"main") &&
        !sqlite3_stricmp(first,t->table)) return SQLITE_OK;
    t->uncertain=1;return SQLITE_OK;
}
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
/* Return the original write result. A separate output records whether
 * the exact metadata operation had no possible trigger/FK side effects.
 * Callers may use this witness only inside the same owned transaction. */
static inline int r2_ci_prepared_delivery_meta_tx(sqlite3 *db,int operation,
    const R2CIPreparedCursor *before,const R2CIPreparedGroup *group,int *direct)
{
    if(!direct) return -1;
    *direct=0;
    if(operation<0 || operation>2 || !db) return -1;
    R2CIPreparedMetaTrace trace={
        .table=operation==0?"r2_ci_projection_group_receipt_v1":
            operation==1?"r2_ci_projection_group_target_v1":"r2_ci_projection_group_ack_v1",
        .action=operation==0?SQLITE_INSERT:SQLITE_UPDATE};
    sqlite3_int64 changes=sqlite3_total_changes64(db);
    if(sqlite3_set_authorizer(db,r2_ci_prepared_meta_trace,&trace)!=SQLITE_OK) return -1;
    int rc=operation==0?r2_ci_prepared_receipt_tx(db,before,group):
        r2_ci_prepared_advance_tx(db,operation==1?R2_CI_PREPARED_KNOWLEDGE:R2_CI_PREPARED_EPISODIC,before,group);
    if(sqlite3_set_authorizer(db,NULL,NULL)!=SQLITE_OK) return -2;
    if(!rc && !trace.uncertain && sqlite3_total_changes64(db)-changes==1) *direct=1;
    return rc;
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
/* Open's read-only owner just authenticated both role cursors in the
 * same snapshots. Recheck the source tail, target history and selected
 * group exactly as the original delivery predicate; do not rescan
 * the unchanged sealed physical catalogs. */
static inline int r2_ci_prepared_delivery_state_readonly_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,const R2CIPreparedCutProof *sampled,
    R2CIPreparedCursor *a,R2CIPreparedCursor *b,int64_t *head,R2CIPreparedGroup *g)
{
    if(!sampled || !sampled->valid || !m || sampled->source!=source || sampled->target!=target ||
        memcmp(&sampled->manifest,m,sizeof(*m)) ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE || sqlite3_get_autocommit(target)) return -1;
    *a=sampled->cursor;*b=sampled->target_cursor;
    if(r2_ci_prepared_source_tail_authenticated_tx(source,m,a,head,0) || *head!=sampled->head ||
        r2_ci_prepared_target_history_authenticated_tx(source,target,m,b)) return -1;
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
/* Observe the SQL compiled by the typed replay on exclusively owned
 * handles. It is not a new authorization policy. A protected metadata
 * write or any unrecognized operation makes the append optimization
 * unavailable; the original full receipt check remains the fallback. */
typedef struct {int uncertain,indirect,canonical_indirect;} R2CIPreparedProjectionTrace;
static inline int r2_ci_prepared_projection_trace(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedProjectionTrace *t=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE ||
        (action==SQLITE_PRAGMA && r2_ci_prepared_identity_pragma(first,second))) return SQLITE_OK;
    if((action==SQLITE_INSERT || action==SQLITE_UPDATE || action==SQLITE_DELETE) && first &&
        schema && !strcmp(schema,"main") && sqlite3_strnicmp(first,"sqlite_",7) &&
        sqlite3_strnicmp(first,"r2_ci_projection_",17) && sqlite3_stricmp(first,"r2_ci_split_role_v1")) {
        int canonical=0;
        for(size_t i=0;i<3;i++) if(!sqlite3_stricmp(first,r2_ci_prepared_tables[i])) canonical=1;
        /* Even an unexecuted extra trigger mutation makes direct-only
           replay uncertain. Counts alone cannot see implicit REPLACE
           conflict deletes. Local semantic side effects remain legal. */
        if(program || !canonical) t->indirect=1;
        if(canonical && program) t->canonical_indirect=1;
        return SQLITE_OK;
    }
    t->uncertain=1;return SQLITE_OK;
}
static inline int r2_ci_prepared_new_receipt_tx(sqlite3 *target,const R2CIPreparedManifest *m,
    const R2CIPreparedCursor *before,const R2CIPreparedGroup *g,R2CIPreparedCursor *out)
{
    R2CIPreparedCursor current={0};
    if(r2_ci_prepared_role_identity_tx(target,m,R2_CI_PREPARED_KNOWLEDGE,&current) ||
        !r2_ci_prepared_cursor_group(&current,g)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(target,"SELECT first,last,prior,digest FROM main.r2_ci_projection_group_receipt_v1 WHERE first=?;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,g->first);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW && r2_ci_prepared_int(st,0,g->first) && r2_ci_prepared_int(st,1,g->last) &&
        r2_ci_prepared_blob(st,2,before->digest,32) && r2_ci_prepared_blob(st,3,g->digest,32) &&
        sqlite3_step(st)==SQLITE_DONE;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    *out=current;return 0;
}
/* Commit only the knowledge group. On a previous successful destination
 * commit, verify the exact receipt and final images without writing again.
 * A failed/uncertain commit must be reopened and inspected, never ACKed. */
static inline R2CIPreparedDeliveryResult r2_ci_prepared_project_next_proof(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedGroup *out)
{
    if(!out) return R2_CI_PREPARED_DELIVERY_FAILED;
    *out=(R2CIPreparedGroup){0};
    if(!m || !r2_ci_prepared_delivery_connections(source,target)) return R2_CI_PREPARED_DELIVERY_FAILED;
    sqlite3_int64 source_start=sqlite3_total_changes64(source),target_start=sqlite3_total_changes64(target);
    if(sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_DELIVERY_FAILED;
    R2CIPreparedGroup g={0};R2CIPreparedCursor a={0},b={0},verify={0};int64_t head=0;
    R2CIPreparedDeliveryResult status=R2_CI_PREPARED_DELIVERY_FAILED;
    R2CIPreparedCutProof retained={0};int owned=0;
    int blocked=0,reserved=sqlite3_exec(target,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reserved!=SQLITE_OK) {
        blocked=r2_ci_prepared_second_reservation_blocked(source,target,reserved,source_start,target_start);
        goto done;
    }
    owned=r2_ci_prepared_cut_phase_hit_tx(source,target,m,proof,1);
    int next=1;
    if(owned) {a=proof->cursor;b=proof->target_cursor;head=proof->head;g=proof->pending;}
    else {r2_ci_prepared_cut_proof_clear(proof);next=r2_ci_prepared_delivery_state_tx(source,target,m,&a,&b,&head,&g);}
    int checked_width=owned && proof->checked_span_width;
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
        if(!r2_ci_prepared_group_images_span_tx(source,target,m,&g,0,NULL,checked_width) && r2_ci_prepared_fk_clean(target) &&
            (g.last!=head || r2_ci_prepared_same_rows_tx(source,target,m))) status=R2_CI_PREPARED_DELIVERY_REPLAY;
        goto done;
    }
    if(!b.after && !owned) {
        unsigned char base[32];
        if(r2_ci_prepared_rows_hash_tx(target,m,base) || memcmp(base,m->base,32)) goto done;
    }
    R2CIPreparedProjectionTrace trace={0};
    int tracing=owned && sqlite3_set_authorizer(target,r2_ci_prepared_projection_trace,&trace)==SQLITE_OK;
    int fk_enabled=tracing && r2_ci_prepared_scalar(target,"PRAGMA foreign_keys;",1);
    int direct=0;
    int applied=r2_ci_prepared_group_images_span_tx(source,target,m,&g,1,&direct,checked_width);
    if(tracing && sqlite3_set_authorizer(target,NULL,NULL)!=SQLITE_OK) {
        status=R2_CI_PREPARED_DELIVERY_CLEANUP_FAILED;goto done;
    }
    /* The pending proof authenticated source/preview equality
       and both FK sets before rolling back that preview. A hit pins the
       same unchanged target, schema, source group and receipt prefix.
       Independently require both replays to be exclusively the exact
       typed operations, with no additional SQL writes (including
       compiled trigger programs). Their final canonical/FK state is
       then the previously verified preview state. */
    int exact_preview=owned && proof->direct_preview && tracing &&
        !trace.uncertain && !trace.indirect && direct;
    int exact_canonical=owned && proof->canonical_preview && tracing &&
        !trace.uncertain && !trace.canonical_indirect;
    /* FK integrity is independent of canonical-image equivalence.
       An authenticated cold prefix starts FK-clean. Successful typed
       replay and local semantic trigger DML preserve that property when
       enforcement stays enabled and no deferred constraints remain.
       The trace excludes configuration/schema/protected writes and
       indirect canonical mutations from this inductive path. Keep full
       scans for uncertain operations or unsupported status witnesses;
       do not turn this into a preview/equality or receipt proof. */
    int fk_preserved=exact_preview || ((exact_canonical ||
        (fk_enabled && !trace.uncertain && !trace.canonical_indirect)) && r2_ci_prepared_fk_resolved_tx(target));
    if(applied || (!fk_preserved && !r2_ci_prepared_fk_clean(target))) goto done;
    sqlite3_int64 changes=sqlite3_total_changes64(target);
    int receipt_direct=0,cursor_direct=0;
    int metadata=r2_ci_prepared_delivery_meta_tx(target,0,&a,&g,&receipt_direct);
    if(!metadata) metadata=r2_ci_prepared_delivery_meta_tx(target,1,&a,&g,&cursor_direct);
    if(metadata) {
        if(metadata==-2) status=R2_CI_PREPARED_DELIVERY_CLEANUP_FAILED;
        goto done;
    }
    /* The authenticated old prefix was untouched during typed replay;
       the two direct append/cursor writes are the only later changes. */
    int append_only=tracing && !trace.uncertain && receipt_direct && cursor_direct &&
        sqlite3_txn_state(source,"main")==SQLITE_TXN_WRITE &&
        sqlite3_txn_state(target,"main")==SQLITE_TXN_WRITE &&
        sqlite3_total_changes64(target)-changes==2;
    if((append_only?r2_ci_prepared_new_receipt_tx(target,m,&a,&g,&verify):
        r2_ci_prepared_target_cursor_tx(source,target,m,&verify)) ||
        !r2_ci_prepared_cursor_group(&verify,&g) ||
        r2_ci_prepared_group_images_span_tx(source,target,m,&g,0,NULL,checked_width) ||
        (!append_only && !r2_ci_prepared_fk_clean(target)) ||
        (g.last==head && !((exact_preview || exact_canonical) && append_only) && !r2_ci_prepared_same_rows_tx(source,target,m))) goto done;
    if(owned && !r2_ci_prepared_cut_roles_snapshot_tx(source,target,m,&retained) &&
        retained.head==head && r2_ci_prepared_cursor_equal(&a,&retained.cursor) &&
        r2_ci_prepared_cursor_equal(&verify,&retained.target_cursor)) {
        retained.phase=2;retained.pending=g;retained.fk_checked=1;
        retained.checked_span_width=proof->checked_span_width;
    } else r2_ci_prepared_cut_proof_clear(&retained);
    if(sqlite3_exec(target,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(target)) status=R2_CI_PREPARED_DELIVERY_APPLIED;
done:
    status=r2_ci_prepared_delivery_finish(source,target,status,&g,out);
    if(proof && status==R2_CI_PREPARED_DELIVERY_APPLIED && retained.valid &&
        !r2_ci_prepared_cut_release_versions(&retained)) *proof=retained;
    else if(!blocked || status!=R2_CI_PREPARED_DELIVERY_FAILED) r2_ci_prepared_cut_proof_clear(proof);
    return status;
}
static inline R2CIPreparedDeliveryResult r2_ci_prepared_project_next(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedGroup *out)
{return r2_ci_prepared_project_next_proof(source,target,m,NULL,out);}
/* Observe an independently committed destination in a target snapshot,
 * then acknowledge the exact group in a separate source transaction.
 * This never advances the consolidation queue or workspace receipts. */
static inline R2CIPreparedDeliveryResult r2_ci_prepared_ack_next_proof(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedGroup *out)
{
    if(!out) return R2_CI_PREPARED_DELIVERY_FAILED;
    *out=(R2CIPreparedGroup){0};
    if(!m || !r2_ci_prepared_delivery_connections(source,target) ||
        sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_DELIVERY_FAILED;
    R2CIPreparedGroup g={0};R2CIPreparedCursor a={0},b={0},verify={0};int64_t head=0,verify_head=0;
    R2CIPreparedDeliveryResult status=R2_CI_PREPARED_DELIVERY_FAILED;
    R2CIPreparedCutProof retained={0};int owned=0;
    if(sqlite3_exec(target,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
    owned=r2_ci_prepared_cut_phase_hit_tx(source,target,m,proof,2);
    int next=1;
    if(owned) {a=proof->cursor;b=proof->target_cursor;head=proof->head;g=proof->pending;}
    else {r2_ci_prepared_cut_proof_clear(proof);next=r2_ci_prepared_delivery_state_tx(source,target,m,&a,&b,&head,&g);}
    if(next<0) goto done;
    if(!next) {
        /* The idle state already authenticated the two cursors at head
           in these same transactions. No intervening writes occurred.
           Retain canonical row and sealed-base validation without a
           second complete receipt-chain walk. */
        if(r2_ci_prepared_current_rows_tx(source,target,m,a.after)) status=R2_CI_PREPARED_DELIVERY_IDLE;
        goto done;
    }
    if(!r2_ci_prepared_cursor_group(&b,&g) || (!owned &&
        (r2_ci_prepared_group_images_tx(source,target,m,&g,0) ||
         !r2_ci_prepared_fk_clean(target) || (g.last==head && !r2_ci_prepared_same_rows_tx(source,target,m))))) goto done;
    sqlite3_int64 source_changes=sqlite3_total_changes64(source);
    int direct=0;
    int advanced=r2_ci_prepared_delivery_meta_tx(source,2,&a,&g,&direct);
    if(advanced) {
        if(advanced==-2) status=R2_CI_PREPARED_DELIVERY_CLEANUP_FAILED;
        goto done;
    }
    int exact_ack=direct && sqlite3_total_changes64(source)-source_changes==1 &&
        sqlite3_txn_state(source,"main")==SQLITE_TXN_WRITE && sqlite3_txn_state(target,"main")==SQLITE_TXN_READ;
    int owned_ack=owned && exact_ack;
    int checked_width=owned_ack && proof->checked_span_width;
    /* The applied-phase hit authenticated this exact group and both
       versions before the cursor update. A direct ACK leaves its events,
       spans and seal untouched. Read back the new cursor and head in the
       same reservation; recovery still authenticates the group in full. */
    if(owned_ack) {
        if(r2_ci_prepared_role_identity_tx(source,m,R2_CI_PREPARED_EPISODIC,&verify) ||
            r2_ci_prepared_group_head_tx(source,&verify_head)) goto done;
    } else if(r2_ci_prepared_source_cursor_tx(source,m,&verify,&verify_head)) goto done;
    if(verify_head!=head || !r2_ci_prepared_cursor_equal(&verify,&b)) goto done;
    /* When only the ACK changed, the target read snapshot and source
       canonical rows still carry the proof above. Recheck both roles in
       full if the ACK caused additional writes. */
    if(g.last==head && !exact_ack && r2_ci_prepared_current_tx(source,target,m,&verify)) goto done;
    if(owned_ack) {
        /* The applied-phase proof authenticated the target in this same
         * read transaction. The exact one-row ACK did not touch target;
         * the source role and new cursor were independently read above.
         * Refresh the SQLite version samples before carrying the proof
         * through the original commit and clean release. */
        R2CIPreparedCutVersion source_now={0},target_now={0};
        const R2CIPreparedCutVersion *source_before=&proof->version[0];
        if(!r2_ci_prepared_cut_version_tx(source,&source_now) &&
            !r2_ci_prepared_cut_version_tx(target,&target_now) &&
            source_now.external==source_before->external && source_now.schema==source_before->schema &&
            source_now.changes>=source_before->changes && source_now.changes-source_before->changes==1 &&
            r2_ci_prepared_cut_version_equal(&target_now,&proof->version[1])) {
            retained=(R2CIPreparedCutProof){.source=source,.target=target,.manifest=*m,
                .cursor=verify,.target_cursor=b,.head=head,.version={source_now,target_now},
                .valid=1,.fk_checked=1,.checked_span_width=checked_width};
            if(b.after<head) {
                if(r2_ci_prepared_group_next_span_tx(source,m,b.after,checked_width,&retained.pending)==1)
                    retained.phase=1;
                else r2_ci_prepared_cut_proof_clear(&retained);
            } else retained.tail_images_checked=1;
        }
    }
    if(sqlite3_exec(source,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(source)) status=R2_CI_PREPARED_DELIVERY_ACKED;
done:
    status=r2_ci_prepared_delivery_finish(source,target,status,&g,out);
    if(proof && status==R2_CI_PREPARED_DELIVERY_ACKED && retained.valid &&
        !r2_ci_prepared_cut_release_versions(&retained)) *proof=retained;
    else r2_ci_prepared_cut_proof_clear(proof);
    return status;
}
static inline R2CIPreparedDeliveryResult r2_ci_prepared_ack_next(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedGroup *out)
{return r2_ci_prepared_ack_next_proof(source,target,m,NULL,out);}
#endif
