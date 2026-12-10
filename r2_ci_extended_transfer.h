#ifndef R2_CI_EXTENDED_TRANSFER_H
#define R2_CI_EXTENDED_TRANSFER_H
#include "r2_ci_extended_decision.h"
#include "r2_ci_knowledge_pending.h"

/* Reconstruct the original decision from its immutable checkpoint and the
 * exact ordered reasoning-source slots before copying pre-decision evidence.
 * This step confers no delivery-time freshness or learned-result status. */
typedef struct {
    int64_t receipt,thread,version;
    R2CIExtendedOffer offer;
    unsigned char operation[32];
    char note[R2_CI_THREAD_NOTE+1];
} R2CIExtendedPending;

static inline int r2_ci_extended_pending_sources_tx(sqlite3 *work,int64_t receipt,
    R2CIRevision sources[3],size_t *count)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT slot,generation,native_id,observation,revision,digest "
        "FROM main.ci_concept_reasoning_source WHERE receipt=?1 ORDER BY slot LIMIT 4;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,receipt);
    *count=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(*count==3 || sqlite3_column_int64(st,0)!=(int64_t)*count+1) {rc=SQLITE_ERROR;break;}
        R2CIRevision *r=&sources[(*count)++];
        r->key.owner=R2_EVIDENCE_LIFE_LOG;
        r->key.id=sqlite3_column_int64(st,2);r->observation=sqlite3_column_int64(st,3);
        r->revision=sqlite3_column_int64(st,4);r->status=R2_CI_RESOLVED;r->known=R2_CI_REV_PRESENT;
        if(r2_ci_extended_blob(st,1,r->key.generation.bytes,16) || r2_ci_extended_blob(st,5,r->digest,32) ||
            !r2_evidence_key_valid(&r->key) || r->revision<=0 || r->observation<r->revision) {rc=SQLITE_ERROR;break;}
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && *count>0?0:-1;
}

static inline int r2_ci_extended_pending_read_tx(sqlite3 *work,const R2CICoordinator *binding,int64_t after,
    R2CIExtendedPending *p,R2CIExtendedStage *s)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT d.receipt,d.manifest,d.seal,d.operation,d.note,r.thread,r.version,"
        "r.note=d.note AND r.polarity=0 AND r.status=0,c.candidate,c.target,c.journal,c.digest "
        "FROM main.ci_extended_decision_v1 d LEFT JOIN main.ci_concept_reasoning r ON r.id=d.receipt "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=r.thread AND c.version=r.version "
        "WHERE d.workspace=?1 AND d.state=1 AND d.receipt>?2 ORDER BY d.receipt LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,binding->workspace.bytes,16,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,after);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        p->receipt=sqlite3_column_int64(st,0);p->thread=sqlite3_column_int64(st,5);
        p->version=sqlite3_column_int64(st,6);
        const unsigned char *note=sqlite3_column_text(st,4);
        int n=sqlite3_column_bytes(st,4);
        unsigned char target[16],journal[16],review[32];
        int ok=note && n>0 && (size_t)n<sizeof(p->note) && !memchr(note,0,(size_t)n) &&
            sqlite3_column_int(st,7)==1 && !r2_ci_extended_blob(st,1,p->offer.manifest,32) &&
            !r2_ci_extended_blob(st,2,p->offer.seal,32) && !r2_ci_extended_blob(st,3,p->operation,32) &&
            !r2_ci_extended_blob(st,9,target,16) && !r2_ci_extended_blob(st,10,journal,16) &&
            !r2_ci_extended_blob(st,11,review,32) && !memcmp(target,binding->target.bytes,16) &&
            !memcmp(journal,binding->journal.bytes,16) && r2_ci_stage_load(work,p->offer.manifest,s)==1 && s->sealed;
        const R2CIExtendedSession *session=&s->header.assessment.session;
        ok=ok && !memcmp(s->header.workspace.bytes,binding->workspace.bytes,16) &&
            session->candidate==sqlite3_column_int64(st,8) && !memcmp(review,session->review,32) &&
            !memcmp(target,session->target.bytes,16) && !memcmp(journal,session->journal.bytes,16) &&
            session->thread==p->thread && p->version>s->header.synthesis_version &&
            p->receipt>s->header.synthesis_receipt && !memcmp(p->offer.seal,s->seal,32);
        if(ok) {memcpy(p->note,note,(size_t)n);p->note[n]=0;}
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    R2CIRevision sources[3]={0};size_t count=0;unsigned char digest[32];
    R2CIExtendedManifestCursor cursor={0};int64_t pos=0;int verified=0;
    if(r2_ci_stage_verified_cursor(work,s,&pos,&cursor,&verified) || !verified ||
        r2_ci_extended_pending_sources_tx(work,p->receipt,sources,&count) ||
        r2_ci_extended_operation_hash(&binding->workspace,p->receipt,p->version,s->seal,p->note,sources,count,digest) ||
        memcmp(digest,p->operation,32)) return -1;
    return 1;
}

typedef struct {
    int64_t receipt,position;
    int64_t candidate_epoch,identity_epoch;
    unsigned char operation[32];
} R2CIExtendedFreshness;

static inline int r2_ci_extended_pending_obsolete(sqlite3 *work,const R2CIExtendedPending *p)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"UPDATE main.ci_extended_decision_v1 SET state=3 "
        "WHERE receipt=?1 AND state=1 AND operation=?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->receipt);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->operation,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1?1:-1;
}

/* Read one native dependency after destination verification. A recoverable
 * outage leaves both the operation and the current source position pending.
 * Cached observations never substitute for these delivery-time reads. */
static inline int r2_ci_extended_fresh_step(sqlite3 *work,sqlite3 *index,
    const R2CIExtendedPending *p,const R2CIExtendedStage *dest,R2CIExtendedFreshness *fresh,
    R2CISourceReader read,void *source,R2CIKnowledgeIntentState *state)
{
    int64_t candidate=dest->header.assessment.session.candidate;
    int64_t epoch=0,identity=0;
    if(r2_ci_audit_epoch(index,candidate,&epoch) || r2_ci_audit_epoch(index,0,&identity)) return -1;
    if(fresh->receipt!=p->receipt || memcmp(fresh->operation,p->operation,32) ||
        fresh->candidate_epoch!=epoch || fresh->identity_epoch!=identity) {
        *fresh=(R2CIExtendedFreshness){.receipt=p->receipt,.candidate_epoch=epoch,.identity_epoch=identity};
        memcpy(fresh->operation,p->operation,32);
    }
    if(fresh->position>=dest->position) return 0;
    R2CIExtendedFrame frame={0};
    if(r2_ci_stage_read(index,dest->header.digest,fresh->position+1,&frame)!=1) return -1;
    if(frame.kind==R2_CI_MANIFEST_SOURCE) {
        int n=r2_ci_knowledge_manifest_source_current(index,&frame.data.source.observed,read,source);
        if(n<0 || n==2) return n<0?-1:0;
        if(!n) {
            *state=R2_CI_KINTENT_OBSOLETE;
            *fresh=(R2CIExtendedFreshness){0};
            return r2_ci_extended_pending_obsolete(work,p);
        }
    }
    fresh->position++;
    return 1;
}

/* Copy at most one frame, or verify one destination row. Separate store
 * transactions and the expected final source seal permit restart at every
 * boundary. A staged receipt remains pending until native publication. */
static inline int r2_ci_extended_transfer_step(const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,
    sqlite3 *index,int64_t *after,int64_t *receipt,R2CIExtendedFreshness *fresh,
    R2CISourceReader read,void *native,R2CIKnowledgeIntentState *state)
{
    R2CICoordinator actual={0};
    if(r2_ci_coordinator_binding(work,queue,index,&actual) || !r2_ci_coordinator_same(binding,&actual) ||
        sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIExtendedPending p={0};R2CIExtendedStage source={0},dest={0};
    int found=r2_ci_extended_pending_read_tx(work,binding,*after,&p,&source);
    if(r2_ci_finish(work,found>=0)) return -1;
    if(!found) {*after=0;return 0;}
    *after=p.receipt;
    int n=r2_ci_stage_load(index,p.offer.manifest,&dest);
    if(n<0) return -1;
    if(!n) n=r2_ci_stage_begin(index,&source.header)?-1:1;
    else if(dest.position<source.position) {
        R2CIExtendedFrame frame={0};
        int64_t pos=dest.position+1;
        if(r2_ci_stage_read(work,p.offer.manifest,pos,&frame)!=1) return -1;
        n=r2_ci_stage_append_expected(index,p.offer.manifest,pos,&frame,p.offer.seal);
    } else if(dest.position==source.position && dest.sealed && !memcmp(source.seal,dest.seal,32)) {
        n=r2_ci_stage_verify_durable(index,p.offer.manifest);
        if(!n) {
            n=r2_ci_extended_fresh_step(work,index,&p,&dest,fresh,read,native,state);
            if(n==1 && *state==R2_CI_KINTENT_PENDING && fresh->position<dest.position)
                *after=p.receipt-1;
        }
    } else return -1;
    if(n==1) *receipt=p.receipt;
    return n;
}
#endif
