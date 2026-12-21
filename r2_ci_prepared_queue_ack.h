#ifndef R2_CI_PREPARED_QUEUE_ACK_H
#define R2_CI_PREPARED_QUEUE_ACK_H
#include "r2_ci_prepared_evidence.h"
#include "r2_ci_prepared_aux_binding.h"
#include "r2_ci_formation_queue.h"

/* Formation queue transaction ownership. The semantic callback must use
 * the actual formation receipt/offer identity contract; this helper does
 * not infer a decision from a projection receipt or fabricate an offer.
 * Source writer -> knowledge read -> queue writer, released in reverse.
 * Callback returns 1 verified disposition, 0 no receipt/no mutation,
 * -1 rejected. All connections exclusively owned, no native/model I/O. */
typedef int (*R2CIPreparedFormationAck)(sqlite3 *queue,sqlite3 *knowledge,void *context);
typedef enum {
    R2_CI_PREPARED_ACK_CLEANUP_FAILED=-2,
    R2_CI_PREPARED_ACK_FAILED=-1,
    R2_CI_PREPARED_ACK_NO_RECEIPT=0,
    R2_CI_PREPARED_ACK_COMMITTED=1,
    R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED=2
} R2CIPreparedAckResult;
typedef struct {int denied,queue;} R2CIPreparedAckGuard;
static inline int r2_ci_prepared_formation_insert_authorize(void *context,int action,
    const char *first,const char *second,const char *schema,const char *program)
{
    R2CIPreparedReadGuard *g=context;
    if(action==SQLITE_INSERT && first && schema && !program && !strcmp(schema,"main") &&
        !sqlite3_stricmp(first,"ci_formation_offer")) return SQLITE_OK;
    return r2_ci_prepared_read_authorize(g,action,first,second,schema,program);
}
/* Foreground admission owns only the original queue transaction. The
 * queue proof is refreshed after the guarded insert and committed
 * readback, so the next scheduler visit can validate its exact version. */
static inline int r2_ci_prepared_formation_offer_add(R2CIPreparedConnections *p,
    const R2EvidenceGeneration *expected_queue,const R2EvidenceGeneration *expected_target,
    const R2EvidenceGeneration *generation,int64_t prior,int64_t turn,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!r2_ci_prepared_aux_connections(p) ||
        !r2_evidence_generation_valid(expected_queue) || !r2_evidence_generation_valid(expected_target) ||
        !r2_evidence_generation_valid(generation) || prior<=0 || turn<=prior ||
        memcmp(expected_queue->bytes,p->manifest.token[R2_CI_PREPARED_QUEUE_TOKEN],16) ||
        memcmp(expected_target->bytes,p->manifest.token[R2_CI_PREPARED_TARGET_TOKEN],16)) return -1;
    sqlite3 *queue=p->queue;
    if(sqlite3_exec(queue,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIPreparedReadGuard guard={0};R2CIPreparedAuxIntegrityProof next={0};
    int committed=0,cleanup=0;int64_t id=0;
    if(r2_ci_prepared_queue_write_begin_tx(p) ||
        sqlite3_set_authorizer(queue,r2_ci_prepared_formation_insert_authorize,&guard)!=SQLITE_OK) goto done;
    sqlite3_int64 before=sqlite3_total_changes64(queue);
    int rc=r2_ci_formation_offer_add_using_tx(queue,r2_ci_queue_legacy_identity,NULL,
        expected_queue,expected_target,generation,prior,turn,&id);
    if(sqlite3_set_authorizer(queue,NULL,NULL)!=SQLITE_OK) {
        cleanup=1;
        (void)sqlite3_set_authorizer(queue,NULL,NULL);
        goto done;
    }
    sqlite3_int64 after=sqlite3_total_changes64(queue);
    if(rc || guard.denied || id<=0 || after<before || after-before>1 ||
        r2_ci_prepared_queue_write_end_tx(p,&next) ||
        sqlite3_exec(queue,"COMMIT;",NULL,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(queue)) goto done;
    committed=1;
done:
    if(r2_ci_prepared_rollback_owned(queue)) cleanup=1;
    r2_ci_prepared_queue_write_finish(p,&next,committed,cleanup);
    if(!committed || cleanup) return -1;
    *out=id;return 0;
}
static inline int r2_ci_prepared_ack_authorize(void *context,int action,
    const char *first,const char *second,const char *schema,const char *program)
{
    R2CIPreparedAckGuard *g=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE ||
        (action==SQLITE_PRAGMA && r2_ci_prepared_identity_pragma(first,second))) return SQLITE_OK;
    /* Only the direct formation disposition update may write. The
       knowledge receipt must be observed, never manufactured by ACK. */
    if(g->queue && action==SQLITE_UPDATE && first && second && schema && !program && !strcmp(schema,"main") &&
        !sqlite3_stricmp(first,"ci_formation_offer") &&
        (!sqlite3_stricmp(second,"state") || !sqlite3_stricmp(second,"candidate"))) return SQLITE_OK;
    g->denied=1;return SQLITE_DENY;
}
static inline int r2_ci_prepared_queue_bound_tx(sqlite3 *queue,const R2CIPreparedManifest *m)
{return !r2_ci_prepared_aux_tx(queue,m,NULL,1);}
/* Bind the write count and terminal transition to the exact selected
 * original offer. Terminal replay cannot alter candidate or state.
 * The callback still owns the semantic evidence for that disposition. */
static inline int r2_ci_prepared_formation_disposition_valid(const R2CIFormationOffer *before,
    const R2CIFormationOffer *after,sqlite3_int64 modified,sqlite3_int64 direct,int accepted)
{
    if(!r2_ci_formation_offer_same(before,after) || modified<0 || (accepted!=0 && accepted!=1)) return 0;
    if(modified) return accepted && modified==1 && direct==1 &&
        before->state==R2_CI_FORM_PENDING && after->state!=R2_CI_FORM_PENDING;
    if(before->state!=after->state || before->candidate!=after->candidate) return 0;
    return accepted?before->state!=R2_CI_FORM_PENDING:before->state==R2_CI_FORM_PENDING;
}
/* The callback may stage a disposition, but only the owner can commit.
 * Revalidate both cut and queue lineage before committing the queue.
 * A zero callback result must not leave any writes. An already verified
 * disposition is success even when the queue update is a no-op. Only the
 * semantic callback can authorize a terminal non-receipt disposition. */
static inline R2CIPreparedAckResult r2_ci_prepared_formation_disposition_tx_owner(sqlite3 *source,sqlite3 *knowledge,sqlite3 *queue,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedConnections *owner,int64_t offer,R2CIPreparedFormationAck ack,void *context)
{
    if(owner && (owner->episodic!=source || owner->knowledge!=knowledge || owner->queue!=queue ||
        m!=&owner->manifest || proof!=&owner->cut_proof)) return R2_CI_PREPARED_ACK_FAILED;
    if(!m || !ack || offer<=0 || !r2_ci_prepared_delivery_connections(source,knowledge) || !queue || queue==source || queue==knowledge ||
        !sqlite3_get_autocommit(queue) || sqlite3_next_stmt(queue,NULL)) {
        if(owner) owner->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};
        r2_ci_prepared_cut_proof_clear(proof);return R2_CI_PREPARED_ACK_FAILED;
    }
    int reservation=sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reservation!=SQLITE_OK) {
        if(owner && r2_ci_prepared_reservation_blocked(source,knowledge,reservation) &&
            sqlite3_txn_state(queue,"main")==SQLITE_TXN_NONE) return R2_CI_PREPARED_ACK_FAILED;
        if(owner) owner->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};
        r2_ci_prepared_cut_proof_clear(proof);return R2_CI_PREPARED_ACK_FAILED;
    }
    R2CIPreparedCursor before={0},after={0};R2CIPreparedAckGuard kg={0},qg={.queue=1};
    R2CIPreparedReadGuard sg={0};
    R2CIFormationOffer original={0},saved={0};
    int si=0,ki=0,qi=0,committed=0,cleanup=0,queue_attempted=0,unchanged_cut=0;
    R2CIPreparedAuxIntegrityProof next={0};
    R2CIPreparedAckResult status=R2_CI_PREPARED_ACK_FAILED;
    if(sqlite3_exec(knowledge,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_current_proof_tx(source,knowledge,m,proof,&before)) goto done;
    reservation=r2_ci_prepared_aux_reserve(queue,&queue_attempted);
    if(reservation!=SQLITE_OK) {
        if(owner && !queue_attempted)
            unchanged_cut=r2_ci_prepared_cut_proof_hit_tx(source,knowledge,m,proof,0,NULL);
        goto done;
    }
    if((owner?r2_ci_prepared_queue_write_begin_tx(owner):!r2_ci_prepared_queue_bound_tx(queue,m)) ||
        r2_ci_formation_offer_read_tx(queue,offer,0,&original)!=1) goto done;
    if(sqlite3_set_authorizer(source,r2_ci_prepared_read_authorize,&sg)!=SQLITE_OK) goto done;
    si=1;
    if(sqlite3_set_authorizer(knowledge,r2_ci_prepared_ack_authorize,&kg)!=SQLITE_OK) goto done;
    ki=1;
    if(sqlite3_set_authorizer(queue,r2_ci_prepared_ack_authorize,&qg)!=SQLITE_OK) goto done;
    qi=1;
    sqlite3_int64 source_changes=sqlite3_total_changes64(source),knowledge_changes=sqlite3_total_changes64(knowledge);
    sqlite3_int64 changes=sqlite3_total_changes64(queue);
    int rc=ack(queue,knowledge,context);
    sqlite3_int64 direct=sqlite3_changes64(queue);
    if(sqlite3_set_authorizer(queue,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    qi=0;
    if(sqlite3_set_authorizer(knowledge,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    ki=0;
    if(sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    si=0;
    sqlite3_int64 modified=sqlite3_total_changes64(queue);
    if(rc<0 || rc>1 || sg.denied || kg.denied || qg.denied || modified<changes ||
        sqlite3_total_changes64(source)!=source_changes || sqlite3_total_changes64(knowledge)!=knowledge_changes ||
        r2_ci_formation_offer_read_tx(queue,offer,0,&saved)!=1 ||
        !r2_ci_prepared_formation_disposition_valid(&original,&saved,modified-changes,direct,rc) ||
        sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(knowledge,NULL) ||
        sqlite3_next_stmt(queue,NULL) || sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE ||
        sqlite3_txn_state(knowledge,"main")!=SQLITE_TXN_READ ||
        sqlite3_txn_state(queue,"main")!=SQLITE_TXN_WRITE || r2_ci_prepared_current_proof_tx(source,knowledge,m,proof,&after) ||
        !r2_ci_prepared_cursor_equal(&before,&after) || !r2_ci_prepared_queue_bound_tx(queue,m) ||
        (owner?r2_ci_prepared_queue_write_end_tx(owner,&next):!r2_ci_prepared_fk_clean(queue))) goto done;
    if(!rc) {
        if(modified==changes) status=R2_CI_PREPARED_ACK_NO_RECEIPT;
        goto done;
    }
    if(sqlite3_exec(queue,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(queue)) {
        committed=1;status=R2_CI_PREPARED_ACK_COMMITTED;
    }
done:
    if(qi && sqlite3_set_authorizer(queue,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(ki && sqlite3_set_authorizer(knowledge,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(si && sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(queue)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(knowledge)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(cleanup) status=committed?R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_ACK_CLEANUP_FAILED;
    if(owner && (queue_attempted || cleanup)) r2_ci_prepared_queue_write_finish(owner,&next,committed || status==R2_CI_PREPARED_ACK_NO_RECEIPT,cleanup);
    if(cleanup || (status<0 && (!unchanged_cut || r2_ci_prepared_cut_release_versions(proof))))
        r2_ci_prepared_cut_proof_clear(proof);
    return status;
}
/* The owned scheduler reuses only its own queue integrity witness.
 * The borrowed proof entry point continues to check queue FKs independently. */
static inline R2CIPreparedAckResult r2_ci_prepared_formation_disposition_owned(R2CIPreparedConnections *p,
    int64_t offer,R2CIPreparedFormationAck ack,void *context)
{
    if(!p || !p->opened) return R2_CI_PREPARED_ACK_FAILED;
    return r2_ci_prepared_formation_disposition_tx_owner(p->episodic,p->knowledge,p->queue,
        &p->manifest,&p->cut_proof,p,offer,ack,context);
}
static inline R2CIPreparedAckResult r2_ci_prepared_formation_disposition_current_proof(sqlite3 *source,sqlite3 *knowledge,sqlite3 *queue,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,int64_t offer,R2CIPreparedFormationAck ack,void *context)
{return r2_ci_prepared_formation_disposition_tx_owner(source,knowledge,queue,m,proof,NULL,offer,ack,context);}
/* The borrowed entry points retain independent current-cut authentication. */
static inline R2CIPreparedAckResult r2_ci_prepared_formation_disposition_current(sqlite3 *source,sqlite3 *knowledge,sqlite3 *queue,
    const R2CIPreparedManifest *m,int64_t offer,R2CIPreparedFormationAck ack,void *context)
{return r2_ci_prepared_formation_disposition_current_proof(source,knowledge,queue,m,NULL,offer,ack,context);}
/* The existing receipt-only entry point retains its contract. */
static inline R2CIPreparedAckResult r2_ci_prepared_formation_ack_current(sqlite3 *source,sqlite3 *knowledge,sqlite3 *queue,
    const R2CIPreparedManifest *m,int64_t offer,R2CIPreparedFormationAck ack,void *context)
{return r2_ci_prepared_formation_disposition_current(source,knowledge,queue,m,offer,ack,context);}
#endif
