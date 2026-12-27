#ifndef R2_CI_PREPARED_EXTENDED_TRANSFER_H
#define R2_CI_PREPARED_EXTENDED_TRANSFER_H
#include "r2_ci_prepared_reasoning_ack.h"
#include "r2_ci_prepared_reasoning_visit.h"
#include "r2_ci_extended_transfer.h"

/* Original extended adoption is a distinct sealed operation. Prepared
 * roles retain original table names. Selection, copying and independent
 * verification confer neither delivery-time freshness nor adoption. */
static inline R2CICoordinator r2_ci_prepared_extended_binding(const R2CIPreparedManifest *m)
{
    R2CICoordinator b={0};
    memcpy(b.workspace.bytes,m->token[R2_CI_PREPARED_WORK_TOKEN],16);
    memcpy(b.queue.bytes,m->token[R2_CI_PREPARED_QUEUE_TOKEN],16);
    memcpy(b.target.bytes,m->token[R2_CI_PREPARED_TARGET_TOKEN],16);
    memcpy(b.journal.bytes,m->token[R2_CI_PREPARED_JOURNAL_TOKEN],16);
    return b;
}
static inline int r2_ci_prepared_extended_same(const R2CIExtendedPending *a,const R2CIExtendedPending *b)
{
    if(!a || !b || a->receipt<=0 || a->receipt!=b->receipt || a->thread!=b->thread ||
        a->version!=b->version || !a->count || a->count>3 || a->count!=b->count ||
        memcmp(a->workspace.bytes,b->workspace.bytes,16) || memcmp(a->target.bytes,b->target.bytes,16) ||
        memcmp(a->journal.bytes,b->journal.bytes,16) || memcmp(a->offer.manifest,b->offer.manifest,32) ||
        memcmp(a->offer.seal,b->offer.seal,32) || memcmp(a->operation,b->operation,32) ||
        !memchr(a->note,0,sizeof(a->note)) || !memchr(b->note,0,sizeof(b->note)) ||
        strcmp(a->note,b->note)) return 0;
    for(size_t i=0;i<a->count;i++)
        if(!r2_ci_prepared_revision_equal(&a->sources[i],&b->sources[i])) return 0;
    return 1;
}
/* A previously applied operation is readable for exact replay only.
 * An obsolete operation is not a new transfer opportunity. */
static inline int r2_ci_prepared_extended_read_tx(sqlite3 *work,const R2CIPreparedManifest *m,
    int64_t id,R2CIExtendedPending *out,R2CIExtendedStage *stage,R2CIKnowledgeIntentState *state)
{
    if(!out || !stage || !state) return -1;
    *out=(R2CIExtendedPending){0};*stage=(R2CIExtendedStage){0};*state=R2_CI_KINTENT_PENDING;
    if(!work || !m || id<=0 || sqlite3_get_autocommit(work)) return -1;
    R2CICoordinator binding=r2_ci_prepared_extended_binding(m);
    R2CIExtendedPending p={0};R2CIExtendedStage s={0};R2CIKnowledgeIntentState found=R2_CI_KINTENT_PENDING;
    int n=r2_ci_extended_decision_read_range_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,&binding,id-1,id,found,&p,&s);
    if(!n) {
        found=R2_CI_KINTENT_APPLIED;
        n=r2_ci_extended_decision_read_range_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,&binding,id-1,id,found,&p,&s);
    }
    if(n!=1) return n;
    if(p.receipt!=id || memcmp(p.offer.manifest,s.header.digest,32) ||
        !s.sealed || s.position<=0 || memcmp(p.offer.seal,s.seal,32)) return -1;
    *out=p;*stage=s;*state=found;return 1;
}
enum { R2_CI_PREPARED_EXT_READ_WAIT=2 };

/* The stage and freshness owner classify a noncurrent cut under the same
 * reservation used for their decision read. Other readers retain the
 * existing current-only return contract. */
static inline int r2_ci_prepared_extended_read_witness(R2CIPreparedConnections *p,const size_t quota[5],int64_t id,
    R2CIExtendedPending *out,R2CIExtendedStage *stage,R2CIKnowledgeIntentState *state,int check_open,
    int *result_absent)
{
    if(!out || !stage || !state) return -1;
    *out=(R2CIExtendedPending){0};*stage=(R2CIExtendedStage){0};*state=R2_CI_KINTENT_PENDING;
    if(result_absent) *result_absent=0;
    if(!quota || id<=0 || !r2_ci_prepared_aux_connections(p)) return -1;
    int reserved=sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reserved!=SQLITE_OK) {
        if(check_open && !r2_ci_prepared_reservation_blocked(p->episodic,p->knowledge,reserved))
            r2_ci_prepared_cut_proof_clear(&p->cut_proof);
        return -1;
    }
    R2CIExtendedPending v={0};R2CIExtendedStage s={0};R2CIKnowledgeIntentState found=R2_CI_KINTENT_PENDING;
    R2CIPreparedCursor cut={0};R2CIPreparedAuxBinding binding={0};int n=-1,a=0,b=0,c=0,work_attempted=0,absent=0;
    if(check_open) {
        if(sqlite3_exec(p->knowledge,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) {
            r2_ci_prepared_cut_proof_clear(&p->cut_proof);
            goto done;
        }
        R2CIPreparedOpenState open_state=r2_ci_prepared_open_state_owned_tx(p->episodic,p->knowledge,&p->manifest,0,&p->cut_proof);
        if(open_state==R2_CI_PREPARED_OPEN_PENDING || open_state==R2_CI_PREPARED_OPEN_REPLAY) {
            n=R2_CI_PREPARED_EXT_READ_WAIT;
            goto done;
        }
        if(open_state!=R2_CI_PREPARED_OPEN_CURRENT) goto done;
    }
    if(r2_ci_prepared_aux_source_tx(p->episodic,&p->manifest)) goto done;
    if(!check_open && (sqlite3_exec(p->knowledge,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_prepared_current_proof_tx(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,&cut))) goto done;
    work_attempted=1;
    if(sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK &&
        !r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,quota,&p->work_integrity,&binding))
        n=r2_ci_prepared_extended_read_tx(p->work,&p->manifest,id,&v,&s,&found);
    if(result_absent && n==1 && found==R2_CI_KINTENT_PENDING)
        absent=r2_ci_extended_result_replay_named_tx(p->knowledge,R2_CI_STAGE_NAMES_LEGACY,&v,&s)==0;
done:
    a=r2_ci_prepared_rollback_owned(p->work);
    b=r2_ci_prepared_rollback_owned(p->knowledge);
    c=r2_ci_prepared_rollback_owned(p->episodic);
    if(a || b || c) {
        if(work_attempted || !check_open) p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};
        if(check_open) r2_ci_prepared_cut_proof_clear(&p->cut_proof);
        return -2;
    }
    if(n<0) return -1;
    if(n==1) {
        *out=v;*stage=s;*state=found;
        if(result_absent) *result_absent=absent;
    }
    return n;
}
static inline int r2_ci_prepared_extended_read_mode(R2CIPreparedConnections *p,const size_t quota[5],int64_t id,
    R2CIExtendedPending *out,R2CIExtendedStage *stage,R2CIKnowledgeIntentState *state,int check_open)
{return r2_ci_prepared_extended_read_witness(p,quota,id,out,stage,state,check_open,NULL);}

static inline int r2_ci_prepared_extended_read(R2CIPreparedConnections *p,const size_t quota[5],int64_t id,
    R2CIExtendedPending *out,R2CIExtendedStage *stage,R2CIKnowledgeIntentState *state)
{return r2_ci_prepared_extended_read_mode(p,quota,id,out,stage,state,0);}

typedef struct {
    const R2CIPreparedManifest *manifest;
    const R2CIExtendedPending *pending;
} R2CIPreparedExtendedReplay;
static inline int r2_ci_prepared_extended_replay_callback(sqlite3 *work,sqlite3 *knowledge,void *context)
{
    R2CIPreparedExtendedReplay *c=context;
    R2CIExtendedPending p={0};R2CIExtendedStage stage={0};R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    if(r2_ci_prepared_extended_read_tx(work,c->manifest,c->pending->receipt,&p,&stage,&state)!=1 ||
        !r2_ci_prepared_extended_same(c->pending,&p)) return -1;
    int n=r2_ci_extended_result_replay_named_tx(knowledge,R2_CI_STAGE_NAMES_LEGACY,&p,&stage);
    if(n<0) return -1;
    if(!n) return state==R2_CI_KINTENT_PENDING?0:-1;
    if(state==R2_CI_KINTENT_APPLIED) return 1;
    return r2_ci_extended_pending_finish_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,&p,R2_CI_KINTENT_APPLIED);
}
static inline R2CIPreparedAckResult r2_ci_prepared_extended_replay(R2CIPreparedConnections *p,
    const size_t quota[5],const R2CIExtendedPending *pending)
{
    if(!p || !pending || pending->receipt<=0) return R2_CI_PREPARED_ACK_FAILED;
    R2CIPreparedExtendedReplay c={.manifest=&p->manifest,.pending=pending};
    return r2_ci_prepared_reasoning_ack_current(p,quota,R2_CI_PREPARED_REASON_ACK_EXTENDED,pending->receipt,
        r2_ci_prepared_extended_replay_callback,&c);
}

typedef enum {
    R2_CI_PREPARED_EXT_STAGE_ERROR=-1,R2_CI_PREPARED_EXT_STAGE_IDLE=0,
    R2_CI_PREPARED_EXT_STAGE_ADVANCED,R2_CI_PREPARED_EXT_STAGE_READY,
    R2_CI_PREPARED_EXT_STAGE_APPLIED,R2_CI_PREPARED_EXT_STAGE_WAIT,
    R2_CI_PREPARED_EXT_STAGE_YIELDED,R2_CI_PREPARED_EXT_STAGE_RECOVERY_REQUIRED
} R2CIPreparedExtendedStageStatus;
typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    const R2CIExtendedPending *pending;
    R2CIPreparedExtendedStageStatus status;
    int work_owned;
} R2CIPreparedExtendedCopy;
/* Called under source reservation and knowledge writer. Pin the original
 * workspace operation until the knowledge commit, and do at most one
 * begin, frame append or independent verification unit. */
static inline int r2_ci_prepared_extended_copy_callback(sqlite3 *knowledge,void *context)
{
    R2CIPreparedExtendedCopy *c=context;R2CIPreparedConnections *p=c->p;
    c->status=R2_CI_PREPARED_EXT_STAGE_ERROR;
    if(sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    c->work_owned=1;
    R2CIExtendedPending actual={0};R2CIExtendedStage source={0},dest={0};
    R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&binding) ||
        r2_ci_prepared_extended_read_tx(p->work,&p->manifest,c->pending->receipt,&actual,&source,&state)!=1 ||
        state!=R2_CI_KINTENT_PENDING || !r2_ci_prepared_extended_same(c->pending,&actual)) return -1;
    int n=r2_ci_extended_result_replay_named_tx(knowledge,R2_CI_STAGE_NAMES_LEGACY,&actual,&source);
    if(n<0) return -1;
    if(n==1) {c->status=R2_CI_PREPARED_EXT_STAGE_APPLIED;return 0;}
    n=r2_ci_stage_load_named(knowledge,R2_CI_STAGE_NAMES_LEGACY,actual.offer.manifest,&dest);
    if(n<0) return -1;
    if(!n) {
        if(r2_ci_stage_begin_named_tx(knowledge,R2_CI_STAGE_NAMES_LEGACY,&source.header)) return -1;
    } else if(dest.position<source.position && !dest.sealed) {
        R2CIExtendedFrame frame={0};
        int64_t pos=dest.position+1;
        if(r2_ci_stage_read_named(p->work,R2_CI_STAGE_NAMES_LEGACY,actual.offer.manifest,pos,&frame)!=1 ||
            r2_ci_stage_append_expected_named_tx(knowledge,R2_CI_STAGE_NAMES_LEGACY,actual.offer.manifest,pos,&frame,actual.offer.seal)!=1)
            return -1;
    } else if(dest.position==source.position && dest.sealed && !memcmp(dest.seal,source.seal,32)) {
        n=r2_ci_stage_verify_durable_named_tx(knowledge,R2_CI_STAGE_NAMES_LEGACY,actual.offer.manifest);
        if(n<0) return -1;
        if(!n) {c->status=R2_CI_PREPARED_EXT_STAGE_READY;return 0;}
    } else return -1;
    c->status=R2_CI_PREPARED_EXT_STAGE_ADVANCED;return 0;
}
/* A ready stage is only a verified copy. The later native sweep and
 * publication use their own current-cut transactions. An exact committed
 * result is acknowledged first, even after native evidence has changed. */
static inline R2CIPreparedExtendedStageStatus r2_ci_prepared_extended_stage_step(R2CIPreparedConnections *p,
    const size_t quota[5],int64_t id,int (*yield)(void *),void *yield_context)
{
    if(!quota || id<=0 || !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_EXT_STAGE_ERROR;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_EXT_STAGE_YIELDED;
    R2CIExtendedPending pending={0};R2CIExtendedStage source={0};R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    int result_absent=0;
    int n=r2_ci_prepared_extended_read_witness(p,quota,id,&pending,&source,&state,1,&result_absent);
    if(n==R2_CI_PREPARED_EXT_READ_WAIT) return R2_CI_PREPARED_EXT_STAGE_WAIT;
    if(n!=1) return n==-2?R2_CI_PREPARED_EXT_STAGE_RECOVERY_REQUIRED:
        n<0?R2_CI_PREPARED_EXT_STAGE_ERROR:R2_CI_PREPARED_EXT_STAGE_IDLE;
    /* A verified absence in the owned snapshot skips a no-op ACK. The
     * copy owner rechecks for a result under its own writer before writing
     * any frame, so a result committed in between still wins and is ACKed. */
    if(!result_absent) {
        R2CIPreparedAckResult ack=r2_ci_prepared_extended_replay(p,quota,&pending);
        if(ack==R2_CI_PREPARED_ACK_COMMITTED) return R2_CI_PREPARED_EXT_STAGE_APPLIED;
        if(ack==R2_CI_PREPARED_ACK_COMMITTED_RELEASE_FAILED || ack==R2_CI_PREPARED_ACK_CLEANUP_FAILED)
            return R2_CI_PREPARED_EXT_STAGE_RECOVERY_REQUIRED;
        if(ack!=R2_CI_PREPARED_ACK_NO_RECEIPT || state!=R2_CI_KINTENT_PENDING)
            return R2_CI_PREPARED_EXT_STAGE_ERROR;
    }
    if(yield && yield(yield_context)) return R2_CI_PREPARED_EXT_STAGE_YIELDED;
    R2CIPreparedExtendedCopy c={.p=p,.quota=quota,.pending=&pending,.status=R2_CI_PREPARED_EXT_STAGE_ERROR};
    R2CIPreparedWriteResult rc=r2_ci_prepared_write_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,
        r2_ci_prepared_extended_copy_callback,&c);
    int cleanup=c.work_owned && r2_ci_prepared_rollback_owned(p->work);
    if(cleanup || rc==R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED || rc==R2_CI_PREPARED_WRITE_CLEANUP_FAILED) {
        p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};
        return R2_CI_PREPARED_EXT_STAGE_RECOVERY_REQUIRED;
    }
    if(rc!=R2_CI_PREPARED_WRITE_COMMITTED) return R2_CI_PREPARED_EXT_STAGE_ERROR;
    if(c.status!=R2_CI_PREPARED_EXT_STAGE_APPLIED) return c.status;
    R2CIPreparedAckResult ack=r2_ci_prepared_extended_replay(p,quota,&pending);
    return ack==R2_CI_PREPARED_ACK_COMMITTED?R2_CI_PREPARED_EXT_STAGE_APPLIED:R2_CI_PREPARED_EXT_STAGE_RECOVERY_REQUIRED;
}
#endif
