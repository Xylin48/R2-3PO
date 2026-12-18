#ifndef R2_CI_KNOWLEDGE_PENDING_H
#define R2_CI_KNOWLEDGE_PENDING_H
#include "r2_ci_reasoning_receipt.h"

/* One pending explicit knowledge decision from the existing continuation
 * owner. The index result is committed before workspace acknowledgment.
 * Replay never reruns inference or reinterprets a different revision. */
static inline int r2_ci_knowledge_read_named_tx(sqlite3 *work,R2CIManifestStoreNames names,
    const R2EvidenceGeneration *workspace,int64_t after,int64_t through,R2CIKnowledgeIntentState state,
    R2CIKnowledgeOperation *out)
{
    if(!out) return -1;
    *out=(R2CIKnowledgeOperation){0};
    if(!work || (names!=R2_CI_MANIFEST_NAMES_LEGACY && names!=R2_CI_MANIFEST_NAMES_WORKSPACE) ||
        after<0 || through<after || state<R2_CI_KINTENT_PENDING || state>R2_CI_KINTENT_OBSOLETE ||
        !r2_evidence_generation_valid(workspace) || sqlite3_get_autocommit(work)) return -1;
    R2CIKnowledgeOperation v={.workspace=*workspace};sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT k.receipt,r.thread,r.version,c.candidate,c.target,c.journal,c.digest,k.kind,"
        "k.subject_slot,k.subject_offset,k.subject_length,k.object_slot,k.object_offset,k.object_length,r.polarity,r.status "
        "FROM main.ci_concept_knowledge_intent k LEFT JOIN main.ci_concept_reasoning r ON r.id=k.receipt "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=r.thread AND c.version=r.version "
        "WHERE k.state=?3 AND k.receipt>?1 AND k.receipt<=?2 ORDER BY k.receipt LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,state);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        const int ints[]={0,1,2,3,7,8,9,10,11,12,13,14,15};
        int ok=1;
        for(size_t i=0;i<sizeof(ints)/sizeof(ints[0]);i++)
            if(sqlite3_column_type(st,ints[i])!=SQLITE_INTEGER) ok=0;
        v.receipt=sqlite3_column_int64(st,0);v.thread=sqlite3_column_int64(st,1);
        v.version=sqlite3_column_int64(st,2);v.review.candidate=sqlite3_column_int64(st,3);
        sqlite3_int64 kind=sqlite3_column_int64(st,7);
        if(kind!=R2_CI_KNOWLEDGE_REAFFIRM && kind!=R2_CI_KNOWLEDGE_ADOPT) ok=0;
        else v.decision.kind=(R2CIKnowledgeIntentKind)kind;
        const int lengths[]={16,16,32};
        void *dest[]={v.review.target.bytes,v.review.journal.bytes,v.review.digest};
        for(size_t i=0;i<3;i++) {
            const void *p=sqlite3_column_type(st,4+(int)i)==SQLITE_BLOB &&
                sqlite3_column_bytes(st,4+(int)i)==lengths[i]?sqlite3_column_blob(st,4+(int)i):NULL;
            if(!p) ok=0;else memcpy(dest[i],p,(size_t)lengths[i]);
        }
        for(size_t i=0;i<2;i++) {
            int col=8+(int)i*3;
            int64_t slot=sqlite3_column_int64(st,col),off=sqlite3_column_int64(st,col+1),len=sqlite3_column_int64(st,col+2);
            if(slot<0 || slot>3 || off<0 || off>1536 || len<0 || len>512) ok=0;
            else {v.decision.slot[i]=(size_t)slot;v.decision.offset[i]=(size_t)off;v.decision.length[i]=(size_t)len;}
        }
        if(v.receipt<=after || v.receipt>through || v.thread<=0 || v.version<=0 || v.review.candidate<=0 ||
            sqlite3_column_int64(st,14)!=0 || sqlite3_column_int64(st,15)!=0) ok=0;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(!ok) return -1;
    if(!found) return 0;
    st=NULL;
    rc=sqlite3_prepare_v2(work,
        "SELECT slot,generation,native_id,observation,revision,digest "
        "FROM main.ci_concept_reasoning_source WHERE receipt=?1 ORDER BY slot LIMIT 4;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v.receipt);
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        const void *g=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
        const void *d=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==32?sqlite3_column_blob(st,5):NULL;
        if(v.count>=3 || !g || !d || sqlite3_column_type(st,0)!=SQLITE_INTEGER ||
            sqlite3_column_int64(st,0)!=(int64_t)v.count+1 || sqlite3_column_type(st,2)!=SQLITE_INTEGER ||
            sqlite3_column_type(st,3)!=SQLITE_INTEGER || sqlite3_column_type(st,4)!=SQLITE_INTEGER) {rc=SQLITE_ERROR;break;}
        R2CIRevision *r=&v.sources[v.count++];
        r->key.owner=R2_EVIDENCE_LIFE_LOG;r->key.id=sqlite3_column_int64(st,2);
        r->observation=sqlite3_column_int64(st,3);r->revision=sqlite3_column_int64(st,4);
        r->status=R2_CI_RESOLVED;r->known=R2_CI_REV_PRESENT;
        memcpy(r->key.generation.bytes,g,16);memcpy(r->digest,d,32);
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(ok) {
        int n=r2_ci_knowledge_manifest_named_tx(work,names,workspace,v.receipt,&v.expanded);
        ok=n>=0 && r2_ci_knowledge_operation_valid(&v);
        if(ok && n) {
            st=NULL;
            rc=sqlite3_prepare_v2(work,"SELECT 1 FROM main.ci_concept_reasoning WHERE id=?1 AND note=?2;",-1,&st,NULL);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v.receipt);
            if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,2,v.expanded.decision_note,-1,SQLITE_TRANSIENT);
            if(rc==SQLITE_OK) rc=sqlite3_step(st);
            if(rc==SQLITE_ROW) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
            ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
        }
    }
    if(!ok) return -1;
    *out=v;return 1;
}

static inline int r2_ci_knowledge_pending_read_range(sqlite3 *work,const R2EvidenceGeneration *workspace,
    int64_t after,int64_t through,R2CIKnowledgeOperation *out)
{
    if(!out) return -1;
    *out=(R2CIKnowledgeOperation){0};
    if(after<0 || through<after || !r2_evidence_generation_valid(workspace) || !r2_ci_workspace_db_ready(work) ||
        !sqlite3_get_autocommit(work) || sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIKnowledgeOperation v={0};
    int n=r2_ci_knowledge_read_named_tx(work,R2_CI_MANIFEST_NAMES_LEGACY,workspace,after,through,R2_CI_KINTENT_PENDING,&v);
    if(r2_ci_finish(work,n>=0)) return -1;
    if(n==1) *out=v;
    return n;
}

/* Compare persisted fields only. The original full review is not stored
 * in the pending receipt; its digest and target/journal identify it. */
static inline int r2_ci_knowledge_operation_same(const R2CIKnowledgeOperation *a,const R2CIKnowledgeOperation *b)
{
    if(!r2_ci_knowledge_operation_valid(a) || !r2_ci_knowledge_operation_valid(b) ||
        a->receipt!=b->receipt || a->thread!=b->thread || a->version!=b->version || a->count!=b->count ||
        a->review.candidate!=b->review.candidate || a->decision.kind!=b->decision.kind ||
        memcmp(a->workspace.bytes,b->workspace.bytes,16) ||
        memcmp(a->review.target.bytes,b->review.target.bytes,16) ||
        memcmp(a->review.journal.bytes,b->review.journal.bytes,16) || memcmp(a->review.digest,b->review.digest,32) ||
        !!a->expanded.receipt!=!!b->expanded.receipt ||
        (a->expanded.receipt && memcmp(a->expanded.digest,b->expanded.digest,32))) return 0;
    for(size_t i=0;i<2;i++) if(a->decision.slot[i]!=b->decision.slot[i] ||
        a->decision.offset[i]!=b->decision.offset[i] || a->decision.length[i]!=b->decision.length[i]) return 0;
    for(size_t i=0;i<a->count;i++) if(a->sources[i].observation!=b->sources[i].observation ||
        !r2_ci_revision_matches(&a->sources[i],&b->sources[i])) return 0;
    return 1;
}
static inline int r2_ci_knowledge_pending_read(sqlite3 *work,const R2EvidenceGeneration *workspace,
    int64_t after,R2CIKnowledgeOperation *out)
{
    return r2_ci_knowledge_pending_read_range(work,workspace,after,INT64_MAX,out);
}

static inline int r2_ci_knowledge_ack_named_tx(sqlite3 *work,R2CIManifestStoreNames names,const R2CIKnowledgeOperation *o,
    R2CIKnowledgeIntentState state)
{
    if(!work || sqlite3_get_autocommit(work) || sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE ||
        !r2_ci_knowledge_operation_valid(o) ||
        (state!=R2_CI_KINTENT_APPLIED && state!=R2_CI_KINTENT_OBSOLETE)) return -1;
    R2CIKnowledgeOperation exact={0};
    if(r2_ci_knowledge_read_named_tx(work,names,&o->workspace,o->receipt-1,o->receipt,
            R2_CI_KINTENT_PENDING,&exact)!=1 || !r2_ci_knowledge_operation_same(o,&exact)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "UPDATE main.ci_concept_knowledge_intent SET state=?1 WHERE receipt=?2 AND state=1 AND kind=?3 "
        "AND EXISTS(SELECT 1 FROM main.ci_concept_reasoning r WHERE r.id=?2 AND r.thread=?4 AND r.version=?5);",
        -1,&st,NULL);
    const int64_t values[]={state,o->receipt,o->decision.kind,o->thread,o->version};
    for(int i=0;rc==SQLITE_OK && i<5;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1;
    st=NULL;
    rc=ok?sqlite3_prepare_v2(work,"SELECT 1 FROM main.ci_concept_knowledge_intent WHERE receipt=?2 AND state=?1 AND kind=?3;",-1,&st,NULL):SQLITE_ERROR;
    for(int i=0;rc==SQLITE_OK && i<3;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(ok) ok=r2_ci_knowledge_read_named_tx(work,names,&o->workspace,o->receipt-1,o->receipt,
        state,&exact)==1 && r2_ci_knowledge_operation_same(o,&exact);
    return ok?0:-1;
}

static inline int r2_ci_knowledge_pending_ack(sqlite3 *work,const R2CIKnowledgeOperation *o,
    R2CIKnowledgeIntentState state)
{
    if(!work || !sqlite3_get_autocommit(work) || !r2_ci_knowledge_operation_valid(o) ||
        (state!=R2_CI_KINTENT_APPLIED && state!=R2_CI_KINTENT_OBSOLETE) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    return r2_ci_finish(work,!r2_ci_knowledge_ack_named_tx(work,R2_CI_MANIFEST_NAMES_LEGACY,o,state));
}

/* 1 unchanged admissible utterance, 0 changed, 2 temporarily unavailable,
 * -1 source/registry error. Source reads never span a write transaction. */
static inline int r2_ci_knowledge_source_current_checked_using(sqlite3 *index,const R2CIKnowledgeOperation *o,
    size_t i,R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *layout_expected,
    const R2CITurnIndexBinding *binding)
{
    if(!index || !o || i>=o->count || !read || (layout && !sqlite3_get_autocommit(index)) ||
        (layout && binding)) return -1;
    const R2CIRevision *expected=&o->sources[i];
    R2CIRevision current={0};R2CITurnResult rc=r2_ci_turn_refresh_using(index,binding,&expected->key,read,source,layout,layout_expected,&current);
    if(rc==R2_CI_TURN_ERROR) return -1;
    if(rc==R2_CI_TURN_STALE || rc==R2_CI_TURN_INCOMPLETE) return 0;
    if(rc!=R2_CI_TURN_OK) return 2;
    if(!r2_ci_revision_matches(expected,&current)) return 0;
    R2EvidenceScopedPage p={0};unsigned char digest[32]={0};
    R2CIResolution status=r2_ci_resolve_key(read,source,&expected->key,&p);
    int same=status==R2_CI_RESOLVED && !r2_ci_digest_record(&expected->key,p.page.records,digest) &&
        !memcmp(digest,expected->digest,32);
    const R2EvidenceField *f=same?r2_ci_reasoning_user(p.page.records):NULL;
    int valid=r2_ci_reasoning_admissible_user(f);
    if(valid && o->decision.kind==R2_CI_KNOWLEDGE_REAFFIRM)
        for(size_t j=0;j<2;j++) if(o->decision.slot[j]==i+1)
            valid=o->decision.offset[j]<=f->length && o->decision.length[j]<=f->length-o->decision.offset[j];
    r2_evidence_scoped_release(&p);
    if(layout || binding) {
        if(!sqlite3_get_autocommit(index) || sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
        int owned=layout?layout(index,layout_expected):r2_ci_turn_index_bound(index,binding);
        if(r2_ci_finish(index,owned)) return -1;
    }
    return !same?2:valid?1:0;
}

static inline int r2_ci_knowledge_source_current_using(sqlite3 *index,const R2CIKnowledgeOperation *o,
    size_t i,R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *layout_expected)
{return r2_ci_knowledge_source_current_checked_using(index,o,i,read,source,layout,layout_expected,NULL);}

static inline int r2_ci_knowledge_source_current(sqlite3 *index,const R2CIKnowledgeOperation *o,
    size_t i,R2CISourceReader read,void *source)
{return r2_ci_knowledge_source_current_using(index,o,i,read,source,NULL,NULL);}

/* A disposable sweep belongs to the existing delivery owner. Restart
 * reopens the durable intent but begins native verification from zero.
 * No source payload or transaction survives across scheduler units. */
typedef struct {
    int64_t receipt;
    unsigned char digest[32];
    size_t next;
} R2CIKnowledgeSweep;

/* Refresh a real native dependency, including the sensory-index mirror.
 * A resolved mirror is not read as a second user utterance. */
static inline int r2_ci_knowledge_manifest_source_observe_mode(sqlite3 *index,const R2CIRevision *expected,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *layout_expected,
    const R2CITurnIndexBinding *binding,int retry_unavailable,R2CIRevision *receipt)
{
    if(!expected || (binding && (layout || !r2_ci_turn_index_bound(index,binding)))) return -1;
    R2CIRegistryOwner owner={0};
    int n=r2_ci_registry_probe_using_mode(index,expected->key.owner,read,source,layout,layout_expected,
        binding?r2_ci_turn_index_bound:NULL,binding,retry_unavailable,&owner);
    if(n<0) return -1;
    if(n || owner.status!=R2_CI_RESOLVED) return 2;
    if(memcmp(owner.last_generation.bytes,expected->key.generation.bytes,16)) return 0;
    R2CIRevision now={0};R2EvidenceScopedPage p={0};
    n=r2_ci_revision_refresh_using_mode(index,&expected->key,read,source,layout,layout_expected,
        binding?r2_ci_turn_index_bound:NULL,binding,retry_unavailable,&now,&p);
    int result=2;
    if(n<0) result=-1;
    else if(!n) {
        if(now.status==R2_CI_MISSING || now.status==R2_CI_GENERATION_CHANGED) result=0;
        else if(now.status==R2_CI_RESOLVED) {
            if(!r2_ci_revision_matches(expected,&now)) result=0;
            else if(p.page.count!=1) result=-1;
            else if(expected->key.owner==R2_EVIDENCE_LIFE_LOG &&
                !r2_ci_reasoning_admissible_user(r2_ci_reasoning_user(p.page.records))) result=0;
            else result=1;
        }
    }
    r2_evidence_scoped_release(&p);
    if(result==1) {
        R2CIResolution observed=R2_CI_NOT_REQUESTED;
        if(r2_ci_registry_dependencies_using(index,&now,1,layout,layout_expected,&observed)) return -1;
        if(observed!=R2_CI_RESOLVED) return 2;
        if(receipt) *receipt=now;
    }
    if(binding && !r2_ci_turn_index_bound(index,binding)) return -1;
    return result;
}

static inline int r2_ci_knowledge_manifest_source_observe_checked_using(sqlite3 *index,const R2CIRevision *expected,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *layout_expected,
    const R2CITurnIndexBinding *binding,R2CIRevision *receipt)
{
    return r2_ci_knowledge_manifest_source_observe_mode(index,expected,read,source,layout,
        layout_expected,binding,0,receipt);
}

/* A transient read failure while delivering an already accepted extended
 * review is a retry, not a new catalog observation. Keep this policy
 * local to extended delivery; regular registry observation is unchanged. */
static inline int r2_ci_extended_delivery_source_observe(sqlite3 *index,const R2CIRevision *expected,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *layout_expected,
    const R2CITurnIndexBinding *binding,R2CIRevision *receipt)
{
    return r2_ci_knowledge_manifest_source_observe_mode(index,expected,read,source,layout,
        layout_expected,binding,1,receipt);
}

static inline int r2_ci_knowledge_manifest_source_observe_using(sqlite3 *index,const R2CIRevision *expected,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *layout_expected,R2CIRevision *receipt)
{return r2_ci_knowledge_manifest_source_observe_checked_using(index,expected,read,source,layout,layout_expected,NULL,receipt);}

static inline int r2_ci_knowledge_manifest_source_observe(sqlite3 *index,const R2CIRevision *expected,
    R2CISourceReader read,void *source,R2CIRevision *receipt)
{
    return r2_ci_knowledge_manifest_source_observe_using(index,expected,read,source,NULL,NULL,receipt);
}

static inline int r2_ci_knowledge_manifest_source_current(sqlite3 *index,const R2CIRevision *expected,
    R2CISourceReader read,void *source)
{
    return r2_ci_knowledge_manifest_source_observe(index,expected,read,source,NULL);
}

/* 1 examined a pending operation, 0 none, -1 error. A temporary owner
 * outage preserves pending state and advances only the caller's scan
 * cursor. A committed result can be acknowledged after restart without
 * checking whether its historical evidence remains current. */
static inline int r2_ci_knowledge_pending_step_sweep_range(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t after,int64_t through,R2CISourceReader read,void *source,
    R2CIKnowledgeSweep *sweep,int64_t *receipt,R2CIKnowledgeIntentState *state)
{
    if(!receipt || !state) return -1;
    *receipt=0;*state=R2_CI_KINTENT_PENDING;
    R2CICoordinator actual={0};
    if(!binding || !read || r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(binding,&actual)) return -1;
    R2CIKnowledgeOperation o={0};
    int found=r2_ci_knowledge_pending_read_range(work,&binding->workspace,after,through,&o);
    if(found!=1) {
        if(sweep) *sweep=(R2CIKnowledgeSweep){0};
        return found;
    }
    if(memcmp(o.review.target.bytes,binding->target.bytes,16) ||
        memcmp(o.review.journal.bytes,binding->journal.bytes,16)) return -1;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIKnowledgeResult result={0};
    found=r2_ci_knowledge_result_read_tx(index,&o,&result);
    if(r2_ci_finish(index,found>=0)) return -1;
    R2CIKnowledgeIntentState next=found?R2_CI_KINTENT_APPLIED:R2_CI_KINTENT_PENDING;
    /* Bind both the target and change journal inside each original
       native observation commit, not only the later result transaction.
       The layout callback has different namespace semantics; keep the
       original three-role path on its existing unprefixed names. */
    R2CITurnIndexBinding owner={.target=&binding->target,.journal=&binding->journal};
    if(!found) {
        int ready=1;
        if(o.expanded.receipt) {
            const R2CICumulativeManifest *m=&o.expanded.manifest;
            R2CIKnowledgeSweep local={0},*cursor=sweep?sweep:&local;
            if(cursor->receipt!=o.receipt || memcmp(cursor->digest,o.expanded.digest,32) || cursor->next>=m->count) {
                *cursor=(R2CIKnowledgeSweep){.receipt=o.receipt};
                memcpy(cursor->digest,o.expanded.digest,32);
            }
            /* Production passes a cursor and performs at most one native
               dependency refresh per opportunity. The original direct
               API may synchronously finish a bounded operation. */
            size_t limit=sweep?cursor->next+1:m->count;
            for(;cursor->next<limit;cursor->next++) {
                int n=r2_ci_knowledge_manifest_source_observe_checked_using(index,
                    &m->sources[cursor->next].source,read,source,NULL,NULL,&owner,NULL);
                if(n<0) {*cursor=(R2CIKnowledgeSweep){0};return -1;}
                if(n!=1) {
                    if(!n) next=R2_CI_KINTENT_OBSOLETE;
                    *cursor=(R2CIKnowledgeSweep){0};ready=0;break;
                }
            }
            if(ready && cursor->next<m->count) {
                *receipt=o.receipt;*state=R2_CI_KINTENT_PENDING;return 1;
            }
            *cursor=(R2CIKnowledgeSweep){0};
        } else {
            if(sweep) *sweep=(R2CIKnowledgeSweep){0};
            for(size_t i=0;i<o.count;i++) {
                int n=r2_ci_knowledge_source_current_checked_using(index,&o,i,read,source,NULL,NULL,&owner);
                if(n<0) return -1;
                if(!n) {next=R2_CI_KINTENT_OBSOLETE;ready=0;break;}
                if(n!=1) ready=0;
            }
        }
        if(ready) {
            if(r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(binding,&actual) ||
                sqlite3_exec(index,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
            int n=r2_ci_knowledge_result_commit_tx(index,&o,&result);
            if(n==0) {
                if(r2_ci_finish(index,1)) return -1;
                next=R2_CI_KINTENT_APPLIED;
            } else {
                if(sqlite3_exec(index,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK || n<0) return -1;
                next=R2_CI_KINTENT_OBSOLETE;
            }
        }
    }
    if(sweep) *sweep=(R2CIKnowledgeSweep){0};
    if(next!=R2_CI_KINTENT_PENDING &&
        (r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(binding,&actual) ||
         r2_ci_knowledge_pending_ack(work,&o,next))) return -1;
    *receipt=o.receipt;*state=next;return 1;
}
static inline int r2_ci_knowledge_pending_step_sweep(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t after,R2CISourceReader read,void *source,
    R2CIKnowledgeSweep *sweep,int64_t *receipt,R2CIKnowledgeIntentState *state)
{
    return r2_ci_knowledge_pending_step_sweep_range(binding,work,queue,index,after,INT64_MAX,read,source,sweep,receipt,state);
}

static inline int r2_ci_knowledge_pending_step(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t after,R2CISourceReader read,void *source,
    int64_t *receipt,R2CIKnowledgeIntentState *state)
{
    return r2_ci_knowledge_pending_step_sweep(binding,work,queue,index,after,read,source,NULL,receipt,state);
}
#endif
