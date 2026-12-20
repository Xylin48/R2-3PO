#ifndef R2_CI_CUMULATIVE_SYNTHESIS_H
#define R2_CI_CUMULATIVE_SYNTHESIS_H
#include "r2_ci_cumulative_review.h"

/* Explicit integration of the completed, revision-bound assessment set.
 * Each page contains actual prior rationales, not aggregate counts.
 * The model can integrate a page into its previous synthesis or decline.
 * No new belief, classification, native observation or adoption. */
#define R2_CI_SYNTHESIS_PAGE 2
#define R2_CI_SYNTHESIS_NOTE 512
typedef struct {
    int64_t start,prior_receipt,prior_version;
    size_t total,after,count;
    unsigned char chain[32],prior_digest[32];
    char prior_note[R2_CI_SYNTHESIS_NOTE+1];
    R2CICumulativeRationale page[R2_CI_SYNTHESIS_PAGE];
} R2CISynthesisPlan;

static inline int r2_ci_synthesis_init(sqlite3 *work)
{
    if(!r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,
        "CREATE TABLE IF NOT EXISTS main.ci_cumulative_synthesis("
        "receipt INTEGER PRIMARY KEY REFERENCES ci_concept_reasoning(id),"
        "thread INTEGER NOT NULL,version INTEGER NOT NULL CHECK(version>0),"
        "start_version INTEGER NOT NULL CHECK(start_version>0 AND start_version<=version),"
        "from_count INTEGER NOT NULL CHECK(from_count BETWEEN 0 AND 41),"
        "through_count INTEGER NOT NULL CHECK(through_count BETWEEN 1 AND 42 AND through_count>from_count AND through_count-from_count<=2),"
        "prior_receipt INTEGER REFERENCES ci_cumulative_synthesis(receipt),"
        "prior_digest BLOB, note TEXT NOT NULL CHECK(length(CAST(note AS BLOB)) BETWEEN 1 AND 512),"
        "note_digest BLOB NOT NULL CHECK(typeof(note_digest)='blob' AND length(note_digest)=32),"
        "CHECK((from_count=0 AND prior_receipt IS NULL AND prior_digest IS NULL) OR "
        "(from_count>0 AND prior_receipt IS NOT NULL AND prior_receipt>0 AND typeof(prior_digest)='blob' AND length(prior_digest)=32)),"
        "UNIQUE(thread,version),UNIQUE(thread,start_version,through_count),"
        "FOREIGN KEY(thread,version) REFERENCES ci_cumulative_step(thread,version),"
        "FOREIGN KEY(thread,start_version) REFERENCES ci_cumulative_session(thread,start_version));"
        "CREATE TABLE IF NOT EXISTS main.ci_cumulative_synthesis_source("
        "synthesis INTEGER NOT NULL REFERENCES ci_cumulative_synthesis(receipt),"
        "slot INTEGER NOT NULL CHECK(slot BETWEEN 1 AND 2),"
        "assessment_receipt INTEGER NOT NULL,assessment_slot INTEGER NOT NULL CHECK(assessment_slot BETWEEN 1 AND 3),"
        "rationale_digest BLOB NOT NULL CHECK(typeof(rationale_digest)='blob' AND length(rationale_digest)=32),"
        "PRIMARY KEY(synthesis,slot),UNIQUE(synthesis,assessment_receipt,assessment_slot),"
        "FOREIGN KEY(assessment_receipt,assessment_slot) REFERENCES ci_cumulative_assessment(receipt,slot));",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(work,ok);
}
static inline int r2_ci_synthesis_digest(const char *note,size_t length,unsigned char out[32])
{
    unsigned int bytes=0;
    return note && length && EVP_Digest(note,length,out,&bytes,EVP_sha256(),NULL)==1 && bytes==32;
}

/* Ordinals are over the stable complete inventory, excluding journal
 * mirrors. The assessment receipt is still the authoritative rationale. */
static inline int r2_ci_synthesis_position(const R2CIConceptSelection *sel,
    const R2CICumulativePlan *coverage,size_t ordinal,size_t *position)
{
    if(!sel || !coverage || !position || ordinal>=coverage->total ||
        coverage->done!=coverage->total) return -1;
    size_t n=0;
    for(size_t i=0;i<sel->refresh.sources.count;i++) {
        if(sel->refresh.sources.sources[i].key.owner!=R2_EVIDENCE_LIFE_LOG) continue;
        if(!coverage->assessed[i] || coverage->refs[i].receipt<=0 || coverage->refs[i].version<=0 ||
            coverage->refs[i].slot<1 || coverage->refs[i].slot>R2_CI_CUMULATIVE_SLOTS) return -1;
        if(n++==ordinal) {*position=i;return 0;}
    }
    return -1;
}
static inline int r2_ci_synthesis_rationale_tx(sqlite3 *work,const R2CIConceptSelection *sel,
    const R2CICumulativePlan *coverage,size_t ordinal,R2CICumulativeRationale *out)
{
    *out=(R2CICumulativeRationale){0};
    size_t pos=0;
    if(r2_ci_synthesis_position(sel,coverage,ordinal,&pos)) return -1;
    const R2CIAssessmentRef *ref=&coverage->refs[pos];
    const R2EvidenceKey *key=&sel->refresh.sources.sources[pos].key;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT kind,note,generation,native_id,thread,start_version,version "
        "FROM main.ci_cumulative_assessment WHERE receipt=?1 AND slot=?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,ref->receipt);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,(int64_t)ref->slot);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        const char *note=sqlite3_column_type(st,1)==SQLITE_TEXT?(const char *)sqlite3_column_text(st,1):NULL;
        const void *g=sqlite3_column_type(st,2)==SQLITE_BLOB && sqlite3_column_bytes(st,2)==16?sqlite3_column_blob(st,2):NULL;
        int length=sqlite3_column_bytes(st,1);
        unsigned char digest[32];
        sqlite3_int64 kind=sqlite3_column_int64(st,0);
        int ok=note && g && length>0 && length<=R2_CI_CUMULATIVE_NOTE &&
            !memchr(note,0,(size_t)length) && r2_input_is_utf8(note) &&
            sqlite3_column_type(st,0)==SQLITE_INTEGER &&
            kind>=R2_CI_ASSESS_SUPPORT && kind<=R2_CI_ASSESS_UNCERTAIN &&
            kind==(sqlite3_int64)coverage->assessed[pos] &&
            r2_ci_assessment_digest((R2CIAssessmentKind)kind,note,(size_t)length,digest) &&
            !memcmp(digest,ref->rationale_digest,32) &&
            sqlite3_column_type(st,3)==SQLITE_INTEGER && sqlite3_column_int64(st,3)==key->id &&
            sqlite3_column_type(st,4)==SQLITE_INTEGER && sqlite3_column_int64(st,4)==sel->thread &&
            sqlite3_column_type(st,5)==SQLITE_INTEGER && sqlite3_column_int64(st,5)==coverage->start &&
            sqlite3_column_type(st,6)==SQLITE_INTEGER && sqlite3_column_int64(st,6)==ref->version &&
            !memcmp(g,key->generation.bytes,16);
        if(ok) {
            out->key=*key;out->ref=*ref;out->assessment.kind=coverage->assessed[pos];
            memcpy(out->assessment.note,note,(size_t)length);
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    } else rc=SQLITE_ERROR;
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* Validate every page's actual source linkage. A missing or changed
 * rationale cannot be replaced by an earlier convenient assessment. */
static inline int r2_ci_synthesis_sources_tx(sqlite3 *work,const R2CIConceptSelection *sel,
    const R2CICumulativePlan *coverage,int64_t receipt,size_t from,size_t through)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT slot,assessment_receipt,assessment_slot,rationale_digest "
        "FROM main.ci_cumulative_synthesis_source WHERE synthesis=?1 ORDER BY slot LIMIT 3;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,receipt);
    size_t n=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        size_t pos=0;
        if(n>=through-from || r2_ci_synthesis_position(sel,coverage,from+n,&pos)) {rc=SQLITE_ERROR;break;}
        const R2CIAssessmentRef *ref=&coverage->refs[pos];
        const void *d=sqlite3_column_type(st,3)==SQLITE_BLOB && sqlite3_column_bytes(st,3)==32?sqlite3_column_blob(st,3):NULL;
        if(!d || sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_int64(st,0)!=(int64_t)n+1 ||
            sqlite3_column_type(st,1)!=SQLITE_INTEGER || sqlite3_column_int64(st,1)!=ref->receipt ||
            sqlite3_column_type(st,2)!=SQLITE_INTEGER || sqlite3_column_int64(st,2)!=(int64_t)ref->slot ||
            memcmp(d,ref->rationale_digest,32)) {rc=SQLITE_ERROR;break;}
        n++;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && n==through-from?0:-1;
}

/* One bounded session (at most 42 native roots). Revalidate the entire
 * previously committed chain; no cursor inferred from a mutable note. */
static inline int r2_ci_synthesis_plan_tx(sqlite3 *work,const R2CIConceptSelection *sel,
    const R2CICumulativePlan *expected,R2CISynthesisPlan *out)
{
    if(!out) return -1;
    *out=(R2CISynthesisPlan){0};
    if(!work || sqlite3_get_autocommit(work) || !sel || !expected) return -1;
    R2CICumulativePlan coverage={0};int n=r2_ci_cumulative_plan_tx(work,sel,&coverage);
    if(n<0 || !r2_ci_cumulative_same(&coverage,expected)) return -1;
    if(!coverage.start || coverage.start>sel->version || coverage.done!=coverage.total) return 0;
    R2CISynthesisPlan v={.start=coverage.start,.total=coverage.total};
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT s.receipt,s.version,s.from_count,s.through_count,s.prior_receipt,s.prior_digest,s.note,s.note_digest,"
        "r.id,r.thread,r.version,r.polarity,p.start_version,c.candidate,c.digest,c.target,c.journal,"
        "NOT EXISTS(SELECT 1 FROM main.ci_concept_knowledge_intent k WHERE k.receipt=s.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_cumulative_assessment a WHERE a.receipt=s.receipt) "
        "FROM main.ci_cumulative_synthesis s "
        "LEFT JOIN main.ci_concept_reasoning r ON r.id=s.receipt "
        "LEFT JOIN main.ci_cumulative_step p ON p.thread=s.thread AND p.version=s.version "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=s.thread AND c.version=s.version "
        "WHERE s.thread=?1 AND s.start_version=?2 ORDER BY s.through_count LIMIT 22;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,sel->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,coverage.start);
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    const char tag[]="R2-CI-cumulative-synthesis-chain-v1";
    int ok=ctx && EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_concept_hash_bytes(ctx,coverage.inventory,32) &&
        r2_ci_digest_u64(ctx,(uint64_t)sel->thread) &&
        r2_ci_digest_u64(ctx,(uint64_t)coverage.start);
    if(!ok) rc=SQLITE_ERROR;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t receipt=sqlite3_column_int64(st,0),version=sqlite3_column_int64(st,1),
            from=sqlite3_column_int64(st,2),through=sqlite3_column_int64(st,3);
        const void *previous=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==32?sqlite3_column_blob(st,5):NULL;
        const char *note=sqlite3_column_type(st,6)==SQLITE_TEXT?(const char *)sqlite3_column_text(st,6):NULL;
        const void *digest=sqlite3_column_type(st,7)==SQLITE_BLOB && sqlite3_column_bytes(st,7)==32?sqlite3_column_blob(st,7):NULL;
        const void *review=sqlite3_column_type(st,14)==SQLITE_BLOB && sqlite3_column_bytes(st,14)==32?sqlite3_column_blob(st,14):NULL;
        const void *target=sqlite3_column_type(st,15)==SQLITE_BLOB && sqlite3_column_bytes(st,15)==16?sqlite3_column_blob(st,15):NULL;
        const void *journal=sqlite3_column_type(st,16)==SQLITE_BLOB && sqlite3_column_bytes(st,16)==16?sqlite3_column_blob(st,16):NULL;
        int length=sqlite3_column_bytes(st,6);unsigned char actual[32];
        size_t width=v.total-v.after<R2_CI_SYNTHESIS_PAGE?v.total-v.after:R2_CI_SYNTHESIS_PAGE;
        ok=width && receipt>v.prior_receipt && version>v.prior_version && version>=coverage.start &&
            version<=sel->version && from==(int64_t)v.after && through==(int64_t)(v.after+width) &&
            note && digest && review && target && journal && length>0 && length<=R2_CI_SYNTHESIS_NOTE &&
            !memchr(note,0,(size_t)length) && r2_input_is_utf8(note) &&
            r2_ci_synthesis_digest(note,(size_t)length,actual) && !memcmp(actual,digest,32) &&
            !memcmp(review,sel->review.digest,32) && !memcmp(target,sel->review.target.bytes,16) &&
            !memcmp(journal,sel->review.journal.bytes,16) &&
            sqlite3_column_int64(st,8)==receipt && sqlite3_column_int64(st,9)==sel->thread &&
            sqlite3_column_int64(st,10)==version && sqlite3_column_int(st,11)==0 &&
            sqlite3_column_int64(st,12)==coverage.start && sqlite3_column_int64(st,13)==sel->review.candidate &&
            sqlite3_column_int(st,17)==1;
        const int ints[]={0,1,2,3,8,9,10,11,12,13,17};
        for(size_t i=0;ok && i<sizeof(ints)/sizeof(ints[0]);i++)
            if(sqlite3_column_type(st,ints[i])!=SQLITE_INTEGER) ok=0;
        if(ok) ok=v.after?(sqlite3_column_type(st,4)==SQLITE_INTEGER &&
            sqlite3_column_int64(st,4)==v.prior_receipt && previous && !memcmp(previous,v.prior_digest,32)):
            (sqlite3_column_type(st,4)==SQLITE_NULL && sqlite3_column_type(st,5)==SQLITE_NULL);
        if(ok) ok=!r2_ci_synthesis_sources_tx(work,sel,&coverage,receipt,v.after,(size_t)through);
        if(ok) ok=r2_ci_digest_u64(ctx,(uint64_t)receipt) && r2_ci_digest_u64(ctx,(uint64_t)version) &&
            r2_ci_digest_u64(ctx,(uint64_t)through) && r2_ci_concept_hash_bytes(ctx,digest,32);
        if(!ok) {rc=SQLITE_ERROR;break;}
        v.prior_receipt=receipt;v.prior_version=version;v.after=(size_t)through;
        memcpy(v.prior_digest,digest,32);memset(v.prior_note,0,sizeof(v.prior_note));
        memcpy(v.prior_note,note,(size_t)length);
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    unsigned int bytes=0;
    if(ok) ok=EVP_DigestFinal_ex(ctx,v.chain,&bytes)==1 && bytes==32;
    EVP_MD_CTX_free(ctx);
    if(!ok) return -1;
    v.count=v.total-v.after<R2_CI_SYNTHESIS_PAGE?v.total-v.after:R2_CI_SYNTHESIS_PAGE;
    for(size_t i=0;i<v.count;i++)
        if(r2_ci_synthesis_rationale_tx(work,sel,&coverage,v.after+i,&v.page[i])) return -1;
    *out=v;return 1;
}
static inline int r2_ci_synthesis_plan(sqlite3 *work,const R2CIConceptSelection *sel,
    const R2CICumulativePlan *coverage,R2CISynthesisPlan *out)
{
    if(!work || !sqlite3_get_autocommit(work) || sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_synthesis_plan_tx(work,sel,coverage,out);
    return r2_ci_finish(work,n>=0)?-1:n;
}
static inline int r2_ci_synthesis_same(const R2CISynthesisPlan *a,const R2CISynthesisPlan *b)
{
    if(!a || !b || a->start!=b->start || a->prior_receipt!=b->prior_receipt ||
        a->prior_version!=b->prior_version || a->total!=b->total || a->after!=b->after ||
        a->count!=b->count || a->count>R2_CI_SYNTHESIS_PAGE || memcmp(a->chain,b->chain,32) ||
        memcmp(a->prior_digest,b->prior_digest,32) || memcmp(a->prior_note,b->prior_note,sizeof(a->prior_note))) return 0;
    for(size_t i=0;i<a->count;i++) {
        const R2CICumulativeRationale *x=&a->page[i],*y=&b->page[i];
        if(!r2_evidence_key_equal(&x->key,&y->key) || !r2_ci_assessment_ref_same(&x->ref,&y->ref) ||
            x->assessment.kind!=y->assessment.kind ||
            memcmp(x->assessment.note,y->assessment.note,sizeof(x->assessment.note))) return 0;
    }
    return 1;
}

/* The synthesis is a separate explicit operation. Store the integrated
 * rationale and every input assessment identity in the same checkpoint
 * transaction, with a pointer to the exact preceding synthesis. */
static inline int r2_ci_synthesis_append_tx(sqlite3 *work,const R2CIThread *t,
    const R2CIConceptReview *review,const R2CIConceptSelection *sel,
    const R2CICumulativePlan *coverage,const R2CISynthesisPlan *expected,const char *note)
{
    if(!note || !*note) return 0;
    if(!work || sqlite3_get_autocommit(work) || !t || !review || !sel || !coverage ||
        !expected || !expected->count || t->id!=sel->thread || t->version!=sel->version+1 ||
        !r2_ci_concept_same(review,&sel->review) || strlen(note)>R2_CI_SYNTHESIS_NOTE ||
        !r2_input_is_utf8(note)) return -1;
    R2CISynthesisPlan plan={0};
    if(r2_ci_synthesis_plan_tx(work,sel,coverage,&plan)!=1 ||
        !r2_ci_synthesis_same(&plan,expected)) return -1;
    unsigned char digest[32];
    if(!r2_ci_synthesis_digest(note,strlen(note),digest)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_cumulative_synthesis(receipt,thread,version,start_version,from_count,through_count,prior_receipt,prior_digest,note,note_digest) "
        "SELECT r.id,r.thread,r.version,p.start_version,?4,?5,?6,?7,?8,?9 "
        "FROM main.ci_concept_reasoning r JOIN main.ci_cumulative_step p ON p.thread=r.thread AND p.version=r.version "
        "JOIN main.ci_concept_checkpoint c ON c.thread=r.thread AND c.version=r.version "
        "WHERE r.thread=?1 AND r.version=?2 AND p.start_version=?3 AND c.candidate=?10 AND c.digest=?11 AND r.polarity=0 "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_concept_knowledge_intent k WHERE k.receipt=r.id) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_cumulative_assessment a WHERE a.receipt=r.id);",-1,&st,NULL);
    const int64_t ids[]={t->id,t->version,plan.start,(int64_t)plan.after,(int64_t)(plan.after+plan.count)};
    for(int i=0;rc==SQLITE_OK && i<5;i++) rc=sqlite3_bind_int64(st,i+1,ids[i]);
    if(rc==SQLITE_OK && plan.prior_receipt) rc=sqlite3_bind_int64(st,6,plan.prior_receipt);
    if(rc==SQLITE_OK && plan.prior_receipt) rc=sqlite3_bind_blob(st,7,plan.prior_digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,8,note,-1,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,9,digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,10,review->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,11,review->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t receipt=sqlite3_last_insert_rowid(work);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(work)!=1 || receipt<=plan.prior_receipt) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_cumulative_synthesis_source(synthesis,slot,assessment_receipt,assessment_slot,rationale_digest) "
        "SELECT ?1,?2,a.receipt,a.slot,?5 FROM main.ci_cumulative_assessment a "
        "WHERE a.receipt=?3 AND a.slot=?4 AND a.thread=?6 AND a.start_version=?7;",-1,&st,NULL);
    for(size_t i=0;rc==SQLITE_OK && i<plan.count;i++) {
        const R2CIAssessmentRef *ref=&plan.page[i].ref;
        rc=sqlite3_bind_int64(st,1,receipt);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,(int64_t)i+1);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,ref->receipt);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,(int64_t)ref->slot);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,ref->rationale_digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,t->id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,7,plan.start);
        if(rc==SQLITE_OK) rc=sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(work)==1?sqlite3_reset(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_OK) return -1;
    R2CIConceptSelection next=*sel;next.version=t->version;
    R2CISynthesisPlan saved={0};
    if(r2_ci_synthesis_plan_tx(work,&next,coverage,&saved)!=1 || saved.start!=plan.start ||
        saved.total!=plan.total || saved.after!=plan.after+plan.count ||
        saved.prior_receipt!=receipt || saved.prior_version!=t->version ||
        memcmp(saved.prior_digest,digest,32) || strcmp(saved.prior_note,note)) return -1;
    return 0;
}
#endif
