#ifndef R2_CI_PREPARED_KNOWLEDGE_DELIVERY_H
#define R2_CI_PREPARED_KNOWLEDGE_DELIVERY_H
#include "r2_ci_prepared_reasoning_ack.h"
#include "r2_ci_prepared_reasoning_visit.h"
#include "r2_ci_knowledge_pending.h"

/* Original explicit knowledge intent, including its optional cumulative
 * manifest. The split assembler preserves each role's original table
 * names; the single-file experiment alone uses prefixed names. Keep
 * namespace selection separate from role-bound transaction ownership. */
static inline R2CIIndexTokens r2_ci_prepared_knowledge_tokens(const R2CIPreparedManifest *m)
{
    R2CIIndexTokens tokens={0};
    memcpy(tokens.target.bytes,m->token[R2_CI_PREPARED_TARGET_TOKEN],16);
    memcpy(tokens.journal.bytes,m->token[R2_CI_PREPARED_JOURNAL_TOKEN],16);
    return tokens;
}
static inline int r2_ci_prepared_knowledge_operation_bound(const R2CIPreparedManifest *m,
    const R2CIKnowledgeOperation *o)
{
    return m && r2_ci_knowledge_operation_valid(o) &&
        !memcmp(o->workspace.bytes,m->token[R2_CI_PREPARED_WORK_TOKEN],16) &&
        !memcmp(o->review.target.bytes,m->token[R2_CI_PREPARED_TARGET_TOKEN],16) &&
        !memcmp(o->review.journal.bytes,m->token[R2_CI_PREPARED_JOURNAL_TOKEN],16);
}
/* Read exactly the selected pending or applied operation. An applied
 * operation is accepted only for verification of a previously committed
 * result, never for new publication. Caller owns the work snapshot. */
static inline int r2_ci_prepared_knowledge_operation_read_tx(sqlite3 *work,
    const R2CIPreparedManifest *m,int64_t id,R2CIKnowledgeOperation *out,R2CIKnowledgeIntentState *state)
{
    if(!out || !state) return -1;
    *out=(R2CIKnowledgeOperation){0};*state=R2_CI_KINTENT_PENDING;
    if(!work || !m || id<=0 || sqlite3_get_autocommit(work)) return -1;
    int64_t manifest_tables=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name IN('ci_cumulative_manifest','ci_cumulative_manifest_identity');",&manifest_tables) || manifest_tables!=2) return -1;
    R2EvidenceGeneration workspace={0};
    memcpy(workspace.bytes,m->token[R2_CI_PREPARED_WORK_TOKEN],16);
    R2CIKnowledgeOperation o={0};R2CIKnowledgeIntentState found=R2_CI_KINTENT_PENDING;
    int n=r2_ci_knowledge_read_named_tx(work,R2_CI_MANIFEST_NAMES_LEGACY,&workspace,id-1,id,found,&o);
    if(!n) {
        found=R2_CI_KINTENT_APPLIED;
        n=r2_ci_knowledge_read_named_tx(work,R2_CI_MANIFEST_NAMES_LEGACY,&workspace,id-1,id,found,&o);
    }
    if(n!=1) return n;
    if(o.receipt!=id || !r2_ci_prepared_knowledge_operation_bound(m,&o)) return -1;
    *out=o;*state=found;return 1;
}
static inline int r2_ci_prepared_knowledge_operation_read(R2CIPreparedConnections *p,const size_t quota[5],
    int64_t id,R2CIKnowledgeOperation *out,R2CIKnowledgeIntentState *state)
{
    if(!out || !state) return -1;
    *out=(R2CIKnowledgeOperation){0};*state=R2_CI_KINTENT_PENDING;
    if(id<=0 || !quota || !r2_ci_prepared_aux_connections(p) ||
        sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIKnowledgeOperation o={0};R2CIKnowledgeIntentState found=R2_CI_KINTENT_PENDING;
    R2CIPreparedCursor cut={0};R2CIPreparedAuxBinding binding={0};int n=-1;
    if(!r2_ci_prepared_aux_source_tx(p->episodic,&p->manifest) &&
        sqlite3_exec(p->knowledge,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK &&
        !r2_ci_prepared_current_proof_tx(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,&cut) &&
        sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK &&
        !r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,quota,&p->work_integrity,&binding))
        n=r2_ci_prepared_knowledge_operation_read_tx(p->work,&p->manifest,id,&o,&found);
    int a=r2_ci_prepared_rollback_owned(p->work),b=r2_ci_prepared_rollback_owned(p->knowledge),
        c=r2_ci_prepared_rollback_owned(p->episodic);
    if(a || b || c) {p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};return -2;}
    if(n<0) return -1;
    if(n==1) {*out=o;*state=found;}
    return n;
}
typedef struct {
    const R2CIPreparedManifest *manifest;
    const R2CIKnowledgeOperation *operation;
    R2CIKnowledgeResult result;
} R2CIPreparedKnowledgeReplay;

/* Committed result wins even if its historical evidence has since
 * changed. The original exact result reader verifies all retained
 * sources, reaffirmation spans and optional expanded manifest digest.
 * An already-applied receipt without that result is an inconsistency. */
static inline int r2_ci_prepared_knowledge_replay_callback(sqlite3 *work,sqlite3 *knowledge,void *context)
{
    R2CIPreparedKnowledgeReplay *c=context;
    R2CIKnowledgeOperation actual={0};R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    if(r2_ci_prepared_knowledge_operation_read_tx(work,c->manifest,c->operation->receipt,&actual,&state)!=1 ||
        !r2_ci_knowledge_operation_same(c->operation,&actual)) return -1;
    R2CIIndexTokens tokens=r2_ci_prepared_knowledge_tokens(c->manifest);
    R2CIKnowledgeResult result={0};
    int n=r2_ci_knowledge_result_read_named_using_tx(knowledge,&actual,R2_CI_MANIFEST_NAMES_LEGACY,r2_ci_prepared_knowledge_bound_tx,c->manifest,&tokens,&result);
    if(n<0) return -1;
    if(!n) return state==R2_CI_KINTENT_PENDING?0:-1;
    if(state==R2_CI_KINTENT_PENDING &&
        r2_ci_knowledge_ack_named_tx(work,R2_CI_MANIFEST_NAMES_LEGACY,&actual,R2_CI_KINTENT_APPLIED)) return -1;
    c->result=result;return 1;
}
/* An independent, restricted workspace ACK, or verified no-op replay.
 * NO_RECEIPT means no committed result for this exact pending intent,
 * not permission to infer, mark obsolete, or skip dependency refresh.
 * A failed ACK never publishes a success report. */
static inline R2CIPreparedAckResult r2_ci_prepared_knowledge_replay(R2CIPreparedConnections *p,
    const size_t quota[5],const R2CIKnowledgeOperation *operation,R2CIKnowledgeResult *out)
{
    if(!out) return R2_CI_PREPARED_ACK_FAILED;
    *out=(R2CIKnowledgeResult){0};
    if(!p || !r2_ci_prepared_knowledge_operation_bound(&p->manifest,operation))
        return R2_CI_PREPARED_ACK_FAILED;
    R2CIPreparedKnowledgeReplay c={.manifest=&p->manifest,.operation=operation};
    R2CIPreparedAckResult rc=r2_ci_prepared_reasoning_ack_current(p,quota,R2_CI_PREPARED_REASON_ACK_KNOWLEDGE,operation->receipt,
        r2_ci_prepared_knowledge_replay_callback,&c);
    if(rc==R2_CI_PREPARED_ACK_COMMITTED) *out=c.result;
    return rc;
}
#endif
