#ifndef R2_CI_KNOWLEDGE_PENDING_H
#define R2_CI_KNOWLEDGE_PENDING_H
#include "r2_ci_reasoning_receipt.h"

/* One pending explicit knowledge decision from the existing continuation
 * owner. The index result is committed before workspace acknowledgment.
 * Replay never reruns inference or reinterprets a different revision. */
static inline int r2_ci_knowledge_pending_read(sqlite3 *work,const R2EvidenceGeneration *workspace,
    int64_t after,R2CIKnowledgeOperation *out)
{
    if(!out) return -1;
    *out=(R2CIKnowledgeOperation){0};
    if(after<0 || !r2_evidence_generation_valid(workspace) || !r2_ci_workspace_db_ready(work) ||
        !sqlite3_get_autocommit(work) || sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIKnowledgeOperation v={.workspace=*workspace};sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT k.receipt,r.thread,r.version,c.candidate,c.target,c.journal,c.digest,k.kind,"
        "k.subject_slot,k.subject_offset,k.subject_length,k.object_slot,k.object_offset,k.object_length,r.polarity,r.status "
        "FROM main.ci_concept_knowledge_intent k LEFT JOIN main.ci_concept_reasoning r ON r.id=k.receipt "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=r.thread AND c.version=r.version "
        "WHERE k.state=1 AND k.receipt>?1 ORDER BY k.receipt LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,after);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        const int ints[]={0,1,2,3,7,8,9,10,11,12,13,14,15};
        int ok=1;
        for(size_t i=0;i<sizeof(ints)/sizeof(ints[0]);i++)
            if(sqlite3_column_type(st,ints[i])!=SQLITE_INTEGER) ok=0;
        v.receipt=sqlite3_column_int64(st,0);v.thread=sqlite3_column_int64(st,1);
        v.version=sqlite3_column_int64(st,2);v.review.candidate=sqlite3_column_int64(st,3);
        v.decision.kind=sqlite3_column_int(st,7);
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
        if(v.receipt<=after || v.thread<=0 || v.version<=0 || v.review.candidate<=0 ||
            sqlite3_column_int(st,14)!=0 || sqlite3_column_int(st,15)!=0) ok=0;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(!ok || !found) {
        if(r2_ci_finish(work,ok)) return -1;
        return 0;
    }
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
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && r2_ci_knowledge_operation_valid(&v);
    if(r2_ci_finish(work,ok)) return -1;
    *out=v;return 1;
}
static inline int r2_ci_knowledge_pending_ack(sqlite3 *work,const R2CIKnowledgeOperation *o,
    R2CIKnowledgeIntentState state)
{
    if(!work || !sqlite3_get_autocommit(work) || !r2_ci_knowledge_operation_valid(o) ||
        (state!=R2_CI_KINTENT_APPLIED && state!=R2_CI_KINTENT_OBSOLETE) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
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
    return r2_ci_finish(work,sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE);
}

/* 1 unchanged admissible utterance, 0 changed, 2 temporarily unavailable,
 * -1 source/registry error. Source reads never span a write transaction. */
static inline int r2_ci_knowledge_source_current(sqlite3 *index,const R2CIKnowledgeOperation *o,
    size_t i,R2CISourceReader read,void *source)
{
    const R2CIRevision *expected=&o->sources[i];
    R2CIRevision current={0};R2CITurnResult rc=r2_ci_turn_refresh(index,&expected->key,read,source,&current);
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
    return !same?2:valid?1:0;
}

/* 1 examined a pending operation, 0 none, -1 error. A temporary owner
 * outage preserves pending state and advances only the caller's scan
 * cursor. A committed result can be acknowledged after restart without
 * checking whether its historical evidence remains current. */
static inline int r2_ci_knowledge_pending_step(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,int64_t after,R2CISourceReader read,void *source,
    int64_t *receipt,R2CIKnowledgeIntentState *state)
{
    if(!receipt || !state) return -1;
    *receipt=0;*state=R2_CI_KINTENT_PENDING;
    R2CICoordinator actual={0};
    if(!binding || !read || r2_ci_coordinator_binding(work,queue,index,&actual) ||
        !r2_ci_coordinator_same(binding,&actual)) return -1;
    R2CIKnowledgeOperation o={0};
    int found=r2_ci_knowledge_pending_read(work,&binding->workspace,after,&o);
    if(found!=1) return found;
    if(memcmp(o.review.target.bytes,binding->target.bytes,16) ||
        memcmp(o.review.journal.bytes,binding->journal.bytes,16)) return -1;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIKnowledgeResult result={0};
    found=r2_ci_knowledge_result_read_tx(index,&o,&result);
    if(r2_ci_finish(index,found>=0)) return -1;
    R2CIKnowledgeIntentState next=found?R2_CI_KINTENT_APPLIED:R2_CI_KINTENT_PENDING;
    if(!found) {
        int ready=1;
        for(size_t i=0;i<o.count;i++) {
            int n=r2_ci_knowledge_source_current(index,&o,i,read,source);
            if(n<0) return -1;
            if(!n) {next=R2_CI_KINTENT_OBSOLETE;ready=0;break;}
            if(n!=1) ready=0;
        }
        if(ready) {
            if(sqlite3_exec(index,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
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
    if(next!=R2_CI_KINTENT_PENDING && r2_ci_knowledge_pending_ack(work,&o,next)) return -1;
    *receipt=o.receipt;*state=next;return 1;
}
#endif
