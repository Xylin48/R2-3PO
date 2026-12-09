#ifndef R2_CI_REASONING_RECEIPT_H
#define R2_CI_REASONING_RECEIPT_H
#include "r2_ci_concept_selection.h"
#include "r2_ci_turn_bridge.h"

/* A recorded interpretation and optional pending classification, owned by
 * the existing continuation cache. It is NOT another native observation.
 * Only the original source identity/revision and quote span are retained;
 * the user's original text stays in Life Log. Receipt and thread checkpoint
 * commit together. Cross-store classification is a later idempotent unit. */
typedef enum {
    R2_CI_REASON_NO_CLASS=0,R2_CI_REASON_PENDING,R2_CI_REASON_APPLIED,
    R2_CI_REASON_OBSOLETE,R2_CI_REASON_CAPACITY
} R2CIReasoningState;
typedef struct {
    int wait;
    char note[R2_CI_THREAD_NOTE+1];
    int polarity;
    R2CIRevision source;
    size_t offset,length;
} R2CIReasoningDecision;
typedef struct {
    int64_t id,thread,version;
    R2CIConceptReview review;
    R2CIReasoningDecision decision;
    R2CIReasoningState state;
} R2CIReasoningReceipt;

static inline int r2_ci_reasoning_init(sqlite3 *work)
{
    if(!r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,
        "CREATE TABLE IF NOT EXISTS main.ci_concept_reasoning("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,thread INTEGER NOT NULL,version INTEGER NOT NULL,"
        "wait INTEGER NOT NULL CHECK(wait IN(0,1)),note TEXT NOT NULL CHECK(length(CAST(note AS BLOB)) BETWEEN 1 AND 1024),"
        "polarity INTEGER NOT NULL CHECK(polarity IN(-1,0,1)),generation BLOB,native_id INTEGER,observation INTEGER,revision INTEGER,digest BLOB,"
        "quote_offset INTEGER,quote_length INTEGER,status INTEGER NOT NULL CHECK(status BETWEEN 0 AND 4),"
        "CHECK((polarity=0 AND status=0 AND generation IS NULL AND native_id IS NULL AND observation IS NULL AND revision IS NULL AND digest IS NULL AND quote_offset IS NULL AND quote_length IS NULL) OR "
        "(polarity IN(-1,1) AND status BETWEEN 1 AND 4 AND typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16) AND "
        "typeof(native_id)='integer' AND native_id>0 AND typeof(revision)='integer' AND revision>0 AND typeof(observation)='integer' AND observation>=revision AND "
        "typeof(digest)='blob' AND length(digest)=32 AND typeof(quote_offset)='integer' AND quote_offset>=0 AND typeof(quote_length)='integer' AND quote_length BETWEEN 1 AND 512)),"
        "UNIQUE(thread,version),FOREIGN KEY(thread,version) REFERENCES ci_concept_checkpoint(thread,version));"
        "CREATE INDEX IF NOT EXISTS main.ci_concept_reasoning_pending ON ci_concept_reasoning(status,id);",NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if(ok) ok=sqlite3_prepare_v2(work,"SELECT id,thread,version,wait,note,polarity,generation,native_id,observation,revision,digest,quote_offset,quote_length,status FROM main.ci_concept_reasoning LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if(sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(work,ok);
}
static inline int r2_ci_reasoning_decision_valid(const R2CIReasoningDecision *d)
{
    if(!d || (d->wait!=0 && d->wait!=1) || !d->note[0] || !memchr(d->note,0,sizeof(d->note)) ||
        d->polarity<-1 || d->polarity>1) return 0;
    if(!d->polarity) return !d->length && !d->offset;
    return r2_evidence_key_valid(&d->source.key) && d->source.key.owner==R2_EVIDENCE_LIFE_LOG &&
        d->source.status==R2_CI_RESOLVED && d->source.known==R2_CI_REV_PRESENT &&
        d->source.revision>0 && d->source.observation>=d->source.revision &&
        d->length>0 && d->length<=512 && d->offset<=INT64_MAX-d->length;
}
/* Exact user wording only. R2's generated reply may be historical context
 * but does not supply independent support for R2's own interpretation. */
static inline const R2EvidenceField *r2_ci_reasoning_user(const R2EvidenceRecord *r)
{
    if(!r2_ci_turn_valid(r)) return NULL;
    const R2EvidenceField *f=&r->fields[R2_EVIDENCE_LOG_ARCHIVE_USER];
    if(f->type==R2_EVIDENCE_NULL) f=&r->fields[R2_EVIDENCE_LOG_PENDING_USER];
    return f->type==R2_EVIDENCE_TEXT && f->bytes && f->length && !memchr(f->bytes,0,f->length)?f:NULL;
}
static inline int r2_ci_reasoning_span(const R2EvidenceField *f,const char *quote,size_t length,size_t *offset)
{
    if(!offset) return 0;
    *offset=0;
    if(!f || !quote || !length || length>512 || length>f->length || memchr(quote,0,length)) return 0;
    for(size_t i=0;i<=f->length-length;i++) if(!memcmp(f->bytes+i,quote,length)) {*offset=i;return 1;}
    return 0;
}
static inline int r2_ci_reasoning_append(sqlite3 *work,const R2CIThread *t,
    const R2CIConceptReview *review,void *context)
{
    const R2CIReasoningDecision *d=context;
    if(!work || sqlite3_get_autocommit(work) || !t || !review ||
        !r2_ci_reasoning_decision_valid(d) || strcmp(t->note,d->note) ||
        t->state!=(d->wait?R2_CI_THREAD_WAITING:R2_CI_THREAD_SUSPENDED)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"INSERT INTO main.ci_concept_reasoning(thread,version,wait,note,polarity,generation,native_id,observation,revision,digest,quote_offset,quote_length,status) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t->version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,d->wait);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,4,d->note,-1,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,5,d->polarity);
    if(d->polarity) {
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,d->source.key.generation.bytes,16,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,7,d->source.key.id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,8,d->source.observation);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,9,d->source.revision);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,10,d->source.digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,11,(int64_t)d->offset);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,12,(int64_t)d->length);
    }
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,13,d->polarity?R2_CI_REASON_PENDING:R2_CI_REASON_NO_CLASS);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1?0:-1;
}

/* Save the actual reasoning result and its proposed classification intent
 * in the original thread transaction. The caller has checked any quote
 * against its exact selected native payload. Do not claim an index write
 * until the separate pending classification unit acknowledges it. */
static inline R2CIConceptResult r2_ci_reasoning_save(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,const R2CIConceptSelection *selection,
    const R2CIReasoningDecision *d,R2CISourceReader read,void *source,R2CIThread *out)
{
    if(!out) return R2_CI_CONCEPT_ERROR;
    *out=(R2CIThread){0};
    if(!selection || selection->result!=R2_CI_CONCEPT_REFRESH_COMPLETE ||
        !r2_ci_reasoning_decision_valid(d) || !read) return R2_CI_CONCEPT_ERROR;
    R2CIConceptRefreshResult rc=r2_ci_concept_selection_current(binding,work,queue,index,selection);
    if(rc!=R2_CI_CONCEPT_REFRESH_PROGRESS) return rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
    if(d->polarity) {
        size_t pos=0;
        for(;pos<selection->refresh.sources.count;pos++)
            if(r2_evidence_key_equal(&selection->refresh.sources.sources[pos].key,&d->source.key)) break;
        if(pos==selection->refresh.sources.count ||
            !selection->refresh.observations[pos].exact_observation ||
            !r2_ci_revision_matches(&d->source,&selection->refresh.observations[pos].receipt)) return R2_CI_CONCEPT_ERROR;
        R2EvidenceScopedPage p={0};
        rc=r2_ci_concept_selection_payload(binding,work,queue,index,selection,pos,read,source,&p);
        if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE) return rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
        const R2EvidenceField *f=r2_ci_reasoning_user(p.page.records);
        int valid=f && d->offset<=f->length && d->length<=f->length-d->offset;
        r2_evidence_scoped_release(&p);
        if(!valid) return R2_CI_CONCEPT_ERROR;
    }
    R2CIConceptReview current={0};
    rc=r2_ci_concept_refresh_finish(index,&selection->refresh,&current);
    if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE || !r2_ci_concept_same(&current,&selection->review))
        return rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
    R2CIThread t={0};
    if(r2_ci_thread_load(work,selection->thread,&t)!=1) return R2_CI_CONCEPT_ERROR;
    if(t.version!=selection->version || t.state>=R2_CI_THREAD_COMPLETED || t.stage==INT64_MAX) return R2_CI_CONCEPT_RETRY;
    t.stage++;t.state=d->wait?R2_CI_THREAD_WAITING:R2_CI_THREAD_SUSPENDED;
    memcpy(t.note,d->note,strlen(d->note)+1);
    /* Keep existing dependencies and add the specific classified record
       if it fits. The concept review independently pins every source. */
    if(d->polarity) {
        size_t i=0;for(;i<t.count;i++) if(r2_evidence_key_equal(&t.deps[i].key,&d->source.key)) break;
        if(i<t.count) t.deps[i]=d->source;
        else if(t.count<R2_CI_THREAD_DEPS) t.deps[t.count++]=d->source;
    }
    R2CIConceptResult result=r2_ci_concept_checkpoint_save_with(binding,work,queue,index,&current,&t,r2_ci_reasoning_append,(void *)d);
    if(result==R2_CI_CONCEPT_OK) *out=t;
    return result;
}
#endif
