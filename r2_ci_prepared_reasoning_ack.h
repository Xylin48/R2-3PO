#ifndef R2_CI_PREPARED_REASONING_ACK_H
#define R2_CI_PREPARED_REASONING_ACK_H
#include "r2_ci_prepared_aux_binding.h"
#include "r2_ci_prepared_queue_ack.h"

/* Shared ownership boundary for classification and knowledge-intent
 * acknowledgments. Semantic callbacks must validate the actual original
 * workspace receipt and committed knowledge result (or a justified
 * terminal non-result). This helper does not infer either outcome. */
typedef enum {R2_CI_PREPARED_REASON_ACK_CLASSIFICATION=1,R2_CI_PREPARED_REASON_ACK_KNOWLEDGE,R2_CI_PREPARED_REASON_ACK_EXTENDED} R2CIPreparedReasonAckKind;
typedef int (*R2CIPreparedReasonAck)(sqlite3 *work,sqlite3 *knowledge,void *context);
typedef struct {int denied;R2CIPreparedReasonAckKind kind;} R2CIPreparedReasonAckGuard;
static inline int r2_ci_prepared_reason_ack_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedReasonAckGuard *g=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE ||
        (action==SQLITE_PRAGMA && r2_ci_prepared_identity_pragma(first,second))) return SQLITE_OK;
    if(action==SQLITE_UPDATE && first && second && schema && !program && !strcmp(schema,"main") &&
        ((g->kind==R2_CI_PREPARED_REASON_ACK_CLASSIFICATION && !sqlite3_stricmp(first,"ci_concept_reasoning") && !sqlite3_stricmp(second,"status")) ||
         (g->kind==R2_CI_PREPARED_REASON_ACK_KNOWLEDGE && !sqlite3_stricmp(first,"ci_concept_knowledge_intent") && !sqlite3_stricmp(second,"state")) ||
         (g->kind==R2_CI_PREPARED_REASON_ACK_EXTENDED && !sqlite3_stricmp(first,"ci_extended_decision_v1") && !sqlite3_stricmp(second,"state")))) return SQLITE_OK;
    /* Original UPDATE triggers invalidate receipt attribution. Their
       SQL must be authorized even when the selected receipt has no
       assessment/synthesis/deferral membership. No direct epoch write
       or other trigger program is authorized. */
    if(program && first && schema && !strcmp(schema,"main") &&
        !sqlite3_stricmp(first,"ci_extended_audit_epoch") &&
        (action==SQLITE_INSERT || (action==SQLITE_UPDATE && second && !sqlite3_stricmp(second,"serial"))) &&
        ((g->kind==R2_CI_PREPARED_REASON_ACK_CLASSIFICATION &&
          (!sqlite3_stricmp(program,"ci_concept_reasoning_audit_u") || !sqlite3_stricmp(program,"ci_concept_reasoning_deferred_audit_u"))) ||
         (g->kind==R2_CI_PREPARED_REASON_ACK_KNOWLEDGE &&
          (!sqlite3_stricmp(program,"ci_concept_knowledge_intent_audit_u") || !sqlite3_stricmp(program,"ci_concept_knowledge_intent_deferred_audit_u"))))) return SQLITE_OK;
    g->denied=1;return SQLITE_DENY;
}
/* The existing audit triggers execute the receipt UNION twice (old and
 * new immutable receipt ID) and the deferral lookup twice. Each of the
 * three source tables has UNIQUE(receipt). Retain only the at most three
 * affected scope identities and exact prior serials. No full epoch scan,
 * schema change, trigger bypass or generic allowance for extra writes. */
typedef struct {
    size_t count;
    int64_t scope[3],serial[3],bumps[3];
} R2CIPreparedReasonAckAudit;
static inline int r2_ci_prepared_reason_ack_audit_tx(sqlite3 *work,R2CIPreparedReasonAckKind kind,
    int64_t receipt,R2CIPreparedReasonAckAudit *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedReasonAckAudit){0};
    if(!work || sqlite3_get_autocommit(work) || receipt<=0) return -1;
    if(kind==R2_CI_PREPARED_REASON_ACK_EXTENDED) return 0;
    if(kind!=R2_CI_PREPARED_REASON_ACK_CLASSIFICATION && kind!=R2_CI_PREPARED_REASON_ACK_KNOWLEDGE) return -1;
    static const char sql[]=
        "SELECT refs.scope,count(*),e.serial,e.scope FROM ("
        "SELECT thread AS scope FROM (SELECT thread FROM main.ci_extended_assessment WHERE receipt=?1 "
        "UNION SELECT thread FROM main.ci_extended_synthesis WHERE receipt=?1) "
        "UNION ALL SELECT thread FROM main.ci_extended_deferred_v1 WHERE receipt=?1"
        ") refs LEFT JOIN main.ci_extended_audit_epoch e ON e.scope=refs.scope "
        "GROUP BY refs.scope,e.serial,e.scope ORDER BY refs.scope;";
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,receipt);
    R2CIPreparedReasonAckAudit plan={0};size_t hits=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t scope=sqlite3_column_int64(st,0),count=sqlite3_column_int64(st,1),serial=sqlite3_column_int64(st,2);
        int missing=sqlite3_column_type(st,3)==SQLITE_NULL;
        /* An absent epoch starts at zero; a persisted zero, NULL, real
           or otherwise malformed serial is not an absent epoch. */
        int epoch_ok=missing?sqlite3_column_type(st,2)==SQLITE_NULL:
            sqlite3_column_type(st,3)==SQLITE_INTEGER && sqlite3_column_int64(st,3)==scope &&
            sqlite3_column_type(st,2)==SQLITE_INTEGER && serial>0;
        if(plan.count>=3 || sqlite3_column_type(st,0)!=SQLITE_INTEGER ||
            sqlite3_column_type(st,1)!=SQLITE_INTEGER || !epoch_ok ||
            scope<=0 || (plan.count && scope<=plan.scope[plan.count-1]) ||
            count<1 || count>2 || hits+(size_t)count>3) {rc=SQLITE_ERROR;break;}
        hits+=(size_t)count;
        size_t i=plan.count++;plan.scope[i]=scope;plan.serial[i]=serial;plan.bumps[i]=2*count;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *out=plan;return 0;
}
/* One direct disposition update plus exactly the original trigger effects.
 * An exact committed-result replay may legitimately make zero changes.
 * Verify each retained scope serial, including absent->created epoch,
 * and reconcile SQLite's direct and total change counts. */
static inline int r2_ci_prepared_reason_ack_audit_valid(const R2CIPreparedReasonAckAudit *before,
    const R2CIPreparedReasonAckAudit *after,sqlite3_int64 modified,sqlite3_int64 direct,int accepted)
{
    if(!before || !after || before->count>3 || before->count!=after->count || modified<0 ||
        (accepted!=0 && accepted!=1) || (modified && (!accepted || direct!=1))) return 0;
    sqlite3_int64 expected=modified?1:0;
    for(size_t i=0;i<before->count;i++) {
        int64_t bump=modified?before->bumps[i]:0;
        if(before->scope[i]!=after->scope[i] || before->bumps[i]!=after->bumps[i] ||
            (before->bumps[i]!=2 && before->bumps[i]!=4) || before->serial[i]<0 ||
            before->serial[i]>INT64_MAX-bump || after->serial[i]!=before->serial[i]+bump) return 0;
        expected+=bump;
    }
    return modified==expected;
}
/* All three original pending/applied/obsolete state machines use 1/2/3.
 * Prepared classification does not terminally acknowledge capacity (4).
 * Bind the audit plan to the direct row as well as the callback's
 * immutable semantic identity. A zero-change accepted replay must
 * already be applied, never merely an unchanged pending receipt. */
static inline int r2_ci_prepared_reason_ack_state_tx(sqlite3 *work,R2CIPreparedReasonAckKind kind,
    int64_t receipt,int *state)
{
    if(!state) return -1;
    *state=0;
    if(!work || sqlite3_get_autocommit(work) || receipt<=0) return -1;
    const char *sql=kind==R2_CI_PREPARED_REASON_ACK_CLASSIFICATION?
        "SELECT status FROM main.ci_concept_reasoning WHERE id=?1;":
        kind==R2_CI_PREPARED_REASON_ACK_KNOWLEDGE?
        "SELECT state FROM main.ci_concept_knowledge_intent WHERE receipt=?1;":
        kind==R2_CI_PREPARED_REASON_ACK_EXTENDED?
        "SELECT state FROM main.ci_extended_decision_v1 WHERE receipt=?1;":NULL;
    if(!sql) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(work,sql,-1,&st,NULL),value=0;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,receipt);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {
        /* Validate the full SQLite INTEGER before narrowing to the
           state enum; large malformed values must not alias 1/2/3. */
        sqlite3_int64 stored=sqlite3_column_int64(st,0);
        if(stored>=1 && stored<=3) {value=(int)stored;rc=sqlite3_step(st);}
        else rc=SQLITE_ERROR;
    } else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *state=value;return 0;
}
static inline int r2_ci_prepared_reason_ack_state_valid(int before,int after,sqlite3_int64 modified,int accepted)
{
    if(modified<0 || (accepted!=0 && accepted!=1)) return 0;
    if(modified) return accepted && before==1 && (after==2 || after==3);
    return accepted?before==2 && after==2:before==1 && after==1;
}
/* Source writer reservation -> knowledge read snapshot -> workspace
 * writer. The callback is trusted, synchronous, and performs no native
 * or model I/O. Return 1 verified disposition, 0 no result/no mutation,
 * -1 error. Only a single disposition row may be changed. An already
 * applied exact receipt may require no update. A zero callback result
 * never commits. The authorizer excludes ci_thread DML, and the ordinary
 * thread schema cannot change its target by FK action. The independent
 * workspace delivery cursor is immutable. */
static inline R2CIPreparedAckResult r2_ci_prepared_reasoning_ack_current(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedReasonAckKind kind,int64_t receipt,R2CIPreparedReasonAck ack,void *context)
{
    if(!quota || !ack || receipt<=0 || (kind!=R2_CI_PREPARED_REASON_ACK_CLASSIFICATION && kind!=R2_CI_PREPARED_REASON_ACK_KNOWLEDGE && kind!=R2_CI_PREPARED_REASON_ACK_EXTENDED) ||
        !r2_ci_prepared_aux_connections(p) || sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_ACK_FAILED;
    sqlite3 *source=p->episodic,*knowledge=p->knowledge,*work=p->work;const R2CIPreparedManifest *m=&p->manifest;
    R2CIPreparedCursor before={0},after={0};R2CIPreparedAuxBinding binding={0},verified={0};
    R2CIPreparedReasonAckAudit audit_before={0},audit_after={0};
    R2CIPreparedAuxIntegrityProof proof_next={0};
    R2CIPreparedAckGuard kg={0};R2CIPreparedReasonAckGuard wg={.kind=kind};
    R2CIPreparedReadGuard sg={0};int si=0,ki=0,wi=0,committed=0,cleanup=0,state_before=0,state_after=0;
    R2CIPreparedAckResult status=R2_CI_PREPARED_ACK_FAILED;
    int work_attempted=0,unchanged_cut=0;
    if(r2_ci_prepared_aux_source_tx(source,m) || sqlite3_exec(knowledge,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_current_proof_tx(source,knowledge,m,&p->cut_proof,&before) || r2_ci_prepared_workspace_reserve_current(p,&work_attempted,&unchanged_cut)!=SQLITE_OK ||
        r2_ci_prepared_workspace_write_begin_tx(p,quota,&binding) ||
        r2_ci_prepared_reason_ack_state_tx(work,kind,receipt,&state_before) ||
        (state_before!=1 && state_before!=2) ||
        r2_ci_prepared_reason_ack_audit_tx(work,kind,receipt,&audit_before)) goto done;
    if(sqlite3_set_authorizer(source,r2_ci_prepared_read_authorize,&sg)!=SQLITE_OK) goto done;
    si=1;
    if(sqlite3_set_authorizer(knowledge,r2_ci_prepared_ack_authorize,&kg)!=SQLITE_OK) goto done;
    ki=1;
    if(sqlite3_set_authorizer(work,r2_ci_prepared_reason_ack_authorize,&wg)!=SQLITE_OK) goto done;
    wi=1;
    sqlite3_int64 changes=sqlite3_total_changes64(work);
    int rc=ack(work,knowledge,context);
    sqlite3_int64 direct=sqlite3_changes64(work);
    if(sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    wi=0;
    if(sqlite3_set_authorizer(knowledge,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    ki=0;
    if(sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    si=0;
    sqlite3_int64 modified=sqlite3_total_changes64(work);
    if(rc<0 || rc>1 || sg.denied || kg.denied || wg.denied || modified<changes ||
        r2_ci_prepared_reason_ack_audit_tx(work,kind,receipt,&audit_after) ||
        !r2_ci_prepared_reason_ack_audit_valid(&audit_before,&audit_after,modified-changes,direct,rc) ||
        r2_ci_prepared_reason_ack_state_tx(work,kind,receipt,&state_after) ||
        !r2_ci_prepared_reason_ack_state_valid(state_before,state_after,modified-changes,rc) ||
        sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(knowledge,NULL) || sqlite3_next_stmt(work,NULL) ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE || sqlite3_txn_state(knowledge,"main")!=SQLITE_TXN_READ ||
        sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE || r2_ci_prepared_current_proof_tx(source,knowledge,m,&p->cut_proof,&after) ||
        !r2_ci_prepared_cursor_equal(&before,&after) ||
        r2_ci_prepared_workspace_write_end_tx(p,quota,1,&verified,&proof_next) ||
        !r2_ci_delivery_equal(&binding.delivery,&verified.delivery)) goto done;
    if(!rc) {if(modified==changes) status=R2_CI_PREPARED_ACK_NO_RECEIPT;goto done;}
    if(sqlite3_exec(work,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(work)) {
        committed=1;status=R2_CI_PREPARED_ACK_COMMITTED;
    }
done:
    if(wi && sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(ki && sqlite3_set_authorizer(knowledge,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(si && sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(work)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(knowledge)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(work_attempted || cleanup) r2_ci_prepared_workspace_write_finish(p,&proof_next,committed || status==R2_CI_PREPARED_ACK_NO_RECEIPT,cleanup);
    if(cleanup || (status<0 && (!unchanged_cut || r2_ci_prepared_cut_release_versions(&p->cut_proof))))
        r2_ci_prepared_cut_proof_clear(&p->cut_proof);
    if(cleanup) status=committed?R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_ACK_CLEANUP_FAILED;
    return status;
}
#endif
