#ifndef R2_CI_CUMULATIVE_REVIEW_H
#define R2_CI_CUMULATIVE_REVIEW_H
#include "r2_ci_concept_selection.h"
#include "r2_input.h"

/* Explicit assessments, not inferred from retrieval, attention rotation,
 * or classification counts. A session is contiguous in the original
 * thread, bound to a canonical observed review and the complete bounded
 * inventory of exact native revisions. No native payload is duplicated.
 * This first layer does not authorize adoption across checkpoints. */
#define R2_CI_CUMULATIVE_NOTE 192
#define R2_CI_CUMULATIVE_SLOTS 3
#define R2_CI_CUMULATIVE_RECENT 2
typedef enum {
    R2_CI_ASSESS_NONE=0,R2_CI_ASSESS_SUPPORT,R2_CI_ASSESS_CONTRADICT,
    R2_CI_ASSESS_IRRELEVANT,R2_CI_ASSESS_UNCERTAIN
} R2CIAssessmentKind;
typedef struct {
    R2CIAssessmentKind kind;
    char note[R2_CI_CUMULATIVE_NOTE+1];
} R2CIAssessment;
typedef struct {
    int64_t receipt,version;
    size_t slot;
    unsigned char rationale_digest[32];
} R2CIAssessmentRef;
typedef struct {
    R2EvidenceKey key;
    R2CIAssessmentRef ref;
    R2CIAssessment assessment;
} R2CICumulativeRationale;
typedef struct {
    int64_t start;
    size_t total,done,recent_count;
    unsigned char inventory[32];
    R2CIAssessmentKind assessed[R2_CI_CONCEPT_SOURCE_MAX];
    R2CIAssessmentRef refs[R2_CI_CONCEPT_SOURCE_MAX];
    R2CICumulativeRationale recent[R2_CI_CUMULATIVE_RECENT];
} R2CICumulativePlan;

/* An assessment's meaning depends on both its explicit category and
 * rationale, even if the text is unchanged. The receipt and slot pin
 * its source identity separately. */
static inline int r2_ci_assessment_digest(R2CIAssessmentKind kind,const char *note,size_t length,unsigned char out[32])
{
    if(kind<R2_CI_ASSESS_SUPPORT || kind>R2_CI_ASSESS_UNCERTAIN || !note || !length ||
        length>R2_CI_CUMULATIVE_NOTE) return 0;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return 0;
    const char tag[]="R2-CI-assessment-v1";
    unsigned int bytes=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_digest_u64(ctx,(uint64_t)kind) &&
        r2_ci_concept_hash_bytes(ctx,note,length) &&
        EVP_DigestFinal_ex(ctx,out,&bytes)==1 && bytes==32;
    EVP_MD_CTX_free(ctx);return ok;
}
static inline int r2_ci_assessment_ref_same(const R2CIAssessmentRef *a,const R2CIAssessmentRef *b)
{
    return a->receipt==b->receipt && a->version==b->version && a->slot==b->slot &&
        !memcmp(a->rationale_digest,b->rationale_digest,32);
}

static inline int r2_ci_cumulative_init(sqlite3 *work)
{
    if(!r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,
        "CREATE TABLE IF NOT EXISTS main.ci_cumulative_session("
        "thread INTEGER NOT NULL,start_version INTEGER NOT NULL CHECK(start_version>0),"
        "candidate INTEGER NOT NULL CHECK(candidate>0),"
        "review BLOB NOT NULL CHECK(typeof(review)='blob' AND length(review)=32),"
        "inventory BLOB NOT NULL CHECK(typeof(inventory)='blob' AND length(inventory)=32),"
        "total INTEGER NOT NULL CHECK(total BETWEEN 4 AND 42),"
        "PRIMARY KEY(thread,start_version),"
        "FOREIGN KEY(thread,start_version) REFERENCES ci_concept_checkpoint(thread,version));"
        "CREATE TABLE IF NOT EXISTS main.ci_cumulative_step("
        "thread INTEGER NOT NULL,version INTEGER NOT NULL CHECK(version>0),"
        "start_version INTEGER NOT NULL CHECK(start_version<=version),"
        "PRIMARY KEY(thread,version),"
        "FOREIGN KEY(thread,version) REFERENCES ci_concept_checkpoint(thread,version),"
        "FOREIGN KEY(thread,start_version) REFERENCES ci_cumulative_session(thread,start_version));"
        "CREATE TABLE IF NOT EXISTS main.ci_cumulative_assessment("
        "receipt INTEGER NOT NULL,slot INTEGER NOT NULL CHECK(slot BETWEEN 1 AND 3),"
        "thread INTEGER NOT NULL,version INTEGER NOT NULL,start_version INTEGER NOT NULL,"
        "generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "native_id INTEGER NOT NULL CHECK(native_id>0),"
        "kind INTEGER NOT NULL CHECK(kind BETWEEN 1 AND 4),"
        "note TEXT NOT NULL CHECK(length(CAST(note AS BLOB)) BETWEEN 1 AND 192),"
        "PRIMARY KEY(receipt,slot),UNIQUE(thread,start_version,generation,native_id),"
        "FOREIGN KEY(receipt,slot) REFERENCES ci_concept_reasoning_source(receipt,slot),"
        "FOREIGN KEY(thread,version) REFERENCES ci_cumulative_step(thread,version),"
        "FOREIGN KEY(thread,start_version) REFERENCES ci_cumulative_session(thread,start_version));",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(work,ok);
}

/* Full active inventory only. A journal mirror is a dependency on the
 * same Life Log root, not a second semantic assessment. Include every
 * mirror revision in the fingerprint but count only distinct native
 * Life Log roots. Do not imply full history from a bounded recent window. */
static inline int r2_ci_cumulative_inventory(const R2CIConceptSelection *sel,R2CICumulativePlan *out)
{
    if(!out) return -1;
    *out=(R2CICumulativePlan){0};
    if(!sel || sel->result!=R2_CI_CONCEPT_REFRESH_COMPLETE) return -1;
    const R2CIConceptSources *s=&sel->refresh.sources;
    if(!s->count || s->count>R2_CI_CONCEPT_SOURCE_MAX || sel->refresh.next!=s->count ||
        s->candidate!=sel->review.candidate || s->classifications>R2_CI_CANDIDATE_LIMIT) return -1;
    if(s->history_before || s->comparison_pending || s->comparison_older) return 0;
    for(size_t i=0;i<s->count;i++) {
        const R2CIConceptObservation *o=&sel->refresh.observations[i];
        const R2CIRevision *r=&o->receipt;
        if(!o->exact_observation || o->status!=R2_CI_RESOLVED ||
            r->status!=R2_CI_RESOLVED || r->known!=R2_CI_REV_PRESENT) return 0;
        if(!r2_evidence_key_equal(&r->key,&s->sources[i].key) || r->revision<=0 ||
            r->observation<r->revision) return -1;
        for(size_t j=0;j<i;j++) if(r2_evidence_key_equal(&r->key,&s->sources[j].key)) return -1;
        if(r->key.owner==R2_EVIDENCE_LIFE_LOG) out->total++;
        else if(r->key.owner==R2_EVIDENCE_SENSORY_INDEX) {
            int linked=0;
            for(size_t j=0;j<s->classifications;j++) {
                const R2CIConceptClassification *c=&s->classification[j];
                if(c->evidence!=i) continue;
                if(c->root>=s->count || c->basis!=R2_CI_LINEAGE_JOURNAL) return -1;
                const R2EvidenceKey *root=&s->sources[c->root].key;
                if(root->owner!=R2_EVIDENCE_LIFE_LOG || root->id!=r->key.id ||
                    memcmp(root->generation.bytes,r->key.generation.bytes,16)) return -1;
                linked=1;
            }
            if(!linked) return 0;
        } else return 0;
    }
    if(out->total<=R2_CI_CUMULATIVE_SLOTS) {*out=(R2CICumulativePlan){0};return 0;}
    if(out->total>42) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    const char tag[]="R2-CI-cumulative-inventory-v1";
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_concept_hash_bytes(ctx,sel->review.target.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,sel->review.journal.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,sel->review.digest,32) &&
        r2_ci_digest_u64(ctx,(uint64_t)s->candidate) &&
        r2_ci_digest_u64(ctx,s->count);
    for(size_t i=0;ok && i<s->count;i++) {
        const R2CIRevision *r=&sel->refresh.observations[i].receipt;
        ok=r2_ci_concept_hash_bytes(ctx,r->key.generation.bytes,16) &&
            r2_ci_digest_u64(ctx,r->key.owner) && r2_ci_digest_u64(ctx,(uint64_t)r->key.id) &&
            r2_ci_digest_u64(ctx,s->sources[i].roles & ~R2_CI_CONCEPT_ROTATING_COMPARISON) &&
            r2_ci_digest_u64(ctx,(uint64_t)r->revision) &&
            r2_ci_concept_hash_bytes(ctx,r->digest,32);
    }
    unsigned int bytes=0;
    if(ok) ok=EVP_DigestFinal_ex(ctx,out->inventory,&bytes)==1 && bytes==32;
    EVP_MD_CTX_free(ctx);
    return ok?1:-1;
}

/* Read the immediately preceding checkpoint's session only. A skipped
 * checkpoint, changed inventory or review starts a new session; never
 * search older matching digests and silently resurrect old assessments. */
static inline int r2_ci_cumulative_plan_tx(sqlite3 *work,const R2CIConceptSelection *sel,
    R2CICumulativePlan *out)
{
    if(!work || sqlite3_get_autocommit(work) || !sel || sel->thread<=0 ||
        sel->version<=0 || sel->version==INT64_MAX) return -1;
    int n=r2_ci_cumulative_inventory(sel,out);
    if(n!=1) {*out=(R2CICumulativePlan){0};return n;}
    out->start=sel->version+1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT s.start_version,s.candidate,s.review,s.inventory,s.total,c.digest,c.target,c.journal "
        "FROM main.ci_cumulative_step p LEFT JOIN main.ci_cumulative_session s "
        "ON s.thread=p.thread AND s.start_version=p.start_version "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=p.thread AND c.version=p.version "
        "WHERE p.thread=?1 AND p.version=?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,sel->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,sel->version);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        int64_t start=sqlite3_column_int64(st,0),total=sqlite3_column_int64(st,4);
        int ok=sqlite3_column_type(st,0)==SQLITE_INTEGER && start>0 && start<=sel->version &&
            sqlite3_column_type(st,1)==SQLITE_INTEGER && sqlite3_column_int64(st,1)==sel->review.candidate &&
            sqlite3_column_type(st,4)==SQLITE_INTEGER && total>=4 && total<=42;
        const int sizes[]={32,32,32,16,16};const int cols[]={2,3,5,6,7};
        const void *v[5]={0};
        for(size_t i=0;ok && i<5;i++) {
            if(sqlite3_column_type(st,cols[i])!=SQLITE_BLOB ||
                sqlite3_column_bytes(st,cols[i])!=sizes[i]) ok=0;
            else v[i]=sqlite3_column_blob(st,cols[i]);
        }
        if(ok && (memcmp(v[0],v[2],32) || memcmp(v[3],sel->review.target.bytes,16) ||
            memcmp(v[4],sel->review.journal.bytes,16))) ok=0;
        if(ok && !memcmp(v[0],sel->review.digest,32) && !memcmp(v[1],out->inventory,32) &&
            (size_t)total==out->total) out->start=start;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(out->start==sel->version+1) return 1;
    st=NULL;
    rc=sqlite3_prepare_v2(work,
        "SELECT a.generation,a.native_id,a.kind,a.note,r.thread,r.version,s.generation,s.native_id,"
        "s.revision,s.digest,s.observation,c.candidate,c.digest,p.start_version,"
        "a.receipt,a.slot,r.polarity,c.target,c.journal,"
        "NOT EXISTS(SELECT 1 FROM main.ci_concept_knowledge_intent k WHERE k.receipt=a.receipt) "
        "FROM main.ci_cumulative_assessment a "
        "LEFT JOIN main.ci_concept_reasoning r ON r.id=a.receipt AND r.thread=a.thread AND r.version=a.version "
        "LEFT JOIN main.ci_concept_reasoning_source s ON s.receipt=a.receipt AND s.slot=a.slot "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=a.thread AND c.version=a.version "
        "LEFT JOIN main.ci_cumulative_step p ON p.thread=a.thread AND p.version=a.version "
        "WHERE a.thread=?1 AND a.start_version=?2 ORDER BY a.version DESC,a.slot LIMIT 43;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,sel->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,out->start);
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        const void *g=sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==16?sqlite3_column_blob(st,0):NULL;
        const void *sg=sqlite3_column_type(st,6)==SQLITE_BLOB && sqlite3_column_bytes(st,6)==16?sqlite3_column_blob(st,6):NULL;
        const void *digest=sqlite3_column_type(st,9)==SQLITE_BLOB && sqlite3_column_bytes(st,9)==32?sqlite3_column_blob(st,9):NULL;
        const void *review=sqlite3_column_type(st,12)==SQLITE_BLOB && sqlite3_column_bytes(st,12)==32?sqlite3_column_blob(st,12):NULL;
        const unsigned char *note=sqlite3_column_type(st,3)==SQLITE_TEXT?sqlite3_column_text(st,3):NULL;
        int length=sqlite3_column_bytes(st,3);
        sqlite3_int64 kind=sqlite3_column_int64(st,2);
        int64_t id=sqlite3_column_int64(st,1),version=sqlite3_column_int64(st,5);
        const void *target=sqlite3_column_type(st,17)==SQLITE_BLOB && sqlite3_column_bytes(st,17)==16?sqlite3_column_blob(st,17):NULL;
        const void *journal=sqlite3_column_type(st,18)==SQLITE_BLOB && sqlite3_column_bytes(st,18)==16?sqlite3_column_blob(st,18):NULL;
        int ok=g && sg && digest && review && target && journal && note && length>0 && length<=R2_CI_CUMULATIVE_NOTE &&
            !memchr(note,0,(size_t)length) && r2_input_is_utf8((const char *)note) && kind>=R2_CI_ASSESS_SUPPORT && kind<=R2_CI_ASSESS_UNCERTAIN && id>0 &&
            !memcmp(g,sg,16) && id==sqlite3_column_int64(st,7) &&
            sqlite3_column_int64(st,4)==sel->thread && version>=out->start && version<=sel->version &&
            sqlite3_column_int64(st,11)==sel->review.candidate && !memcmp(review,sel->review.digest,32) &&
            sqlite3_column_int64(st,13)==out->start && out->done<out->total &&
            sqlite3_column_int64(st,14)>0 && sqlite3_column_int64(st,15)>=1 &&
            sqlite3_column_int64(st,15)<=R2_CI_CUMULATIVE_SLOTS && sqlite3_column_int64(st,16)==0 &&
            !memcmp(target,sel->review.target.bytes,16) && !memcmp(journal,sel->review.journal.bytes,16) &&
            sqlite3_column_int(st,19)==1;
        const int ints[]={1,2,4,5,7,8,10,11,13,14,15,16,19};
        for(size_t k=0;ok && k<sizeof(ints)/sizeof(ints[0]);k++)
            if(sqlite3_column_type(st,ints[k])!=SQLITE_INTEGER) ok=0;
        size_t pos=0;
        for(;ok && pos<sel->refresh.sources.count;pos++) {
            const R2CIRevision *r=&sel->refresh.observations[pos].receipt;
            if(r->key.owner==R2_EVIDENCE_LIFE_LOG && r->key.id==id && !memcmp(r->key.generation.bytes,g,16)) {
                ok=sqlite3_column_int64(st,8)==r->revision && !memcmp(digest,r->digest,32) &&
                    sqlite3_column_int64(st,10)>=r->revision && sqlite3_column_int64(st,10)<=r->observation;
                break;
            }
        }
        if(!ok || pos==sel->refresh.sources.count || out->assessed[pos]) {rc=SQLITE_ERROR;break;}
        R2CIAssessmentRef ref={.receipt=sqlite3_column_int64(st,14),.version=version,
            .slot=(size_t)sqlite3_column_int64(st,15)};
        if(!r2_ci_assessment_digest((R2CIAssessmentKind)kind,(const char *)note,(size_t)length,ref.rationale_digest)) {
            rc=SQLITE_ERROR;break;
        }
        out->refs[pos]=ref;out->assessed[pos]=(R2CIAssessmentKind)kind;out->done++;
        if(out->recent_count<R2_CI_CUMULATIVE_RECENT) {
            R2CICumulativeRationale *recent=&out->recent[out->recent_count++];
            recent->key=sel->refresh.sources.sources[pos].key;recent->ref=ref;
            recent->assessment.kind=(R2CIAssessmentKind)kind;
            memcpy(recent->assessment.note,note,(size_t)length);
        }
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?1:-1;
}
static inline int r2_ci_cumulative_plan(sqlite3 *work,const R2CIConceptSelection *sel,R2CICumulativePlan *out)
{
    if(!work || !sqlite3_get_autocommit(work) || sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int rc=r2_ci_cumulative_plan_tx(work,sel,out);
    return r2_ci_finish(work,rc>=0)?-1:rc;
}
static inline int r2_ci_cumulative_same(const R2CICumulativePlan *a,const R2CICumulativePlan *b)
{
    if(!a || !b || a->start!=b->start || a->total!=b->total || a->done!=b->done ||
        a->recent_count!=b->recent_count || a->recent_count>R2_CI_CUMULATIVE_RECENT ||
        memcmp(a->inventory,b->inventory,32) || memcmp(a->assessed,b->assessed,sizeof(a->assessed))) return 0;
    for(size_t i=0;i<R2_CI_CONCEPT_SOURCE_MAX;i++)
        if(!r2_ci_assessment_ref_same(&a->refs[i],&b->refs[i])) return 0;
    for(size_t i=0;i<a->recent_count;i++) {
        const R2CICumulativeRationale *x=&a->recent[i],*y=&b->recent[i];
        if(!r2_evidence_key_equal(&x->key,&y->key) || !r2_ci_assessment_ref_same(&x->ref,&y->ref) ||
            x->assessment.kind!=y->assessment.kind ||
            memcmp(x->assessment.note,y->assessment.note,sizeof(x->assessment.note))) return 0;
    }
    return 1;
}

/* Validate explicit per-slot assessments against actual source identity,
 * not a model-provided native ID or a presumed meaning of a prior note. */
static inline int r2_ci_cumulative_assessments_valid(const R2CIConceptSelection *sel,
    const R2CICumulativePlan *plan,const R2CIRevision *sources,size_t count,
    const R2CIAssessment assessments[R2_CI_CUMULATIVE_SLOTS])
{
    if(!sel || !plan || !sources || !assessments || !count || count>R2_CI_CUMULATIVE_SLOTS) return 0;
    for(size_t i=0;i<R2_CI_CUMULATIVE_SLOTS;i++) {
        const R2CIAssessment *a=&assessments[i];
        if(!a->kind) {if(a->note[0]) return 0;continue;}
        if(!plan->start || i>=count || a->kind<R2_CI_ASSESS_SUPPORT || a->kind>R2_CI_ASSESS_UNCERTAIN ||
            !a->note[0] || !memchr(a->note,0,sizeof(a->note)) || !r2_input_is_utf8(a->note)) return 0;
        size_t pos=0;
        for(;pos<sel->refresh.sources.count;pos++)
            if(r2_evidence_key_equal(&sources[i].key,&sel->refresh.sources.sources[pos].key)) break;
        if(pos==sel->refresh.sources.count || plan->assessed[pos] || sources[i].key.owner!=R2_EVIDENCE_LIFE_LOG) return 0;
    }
    return 1;
}

/* A session is opened only by a real explicit assessment. Once opened,
 * subsequent successful checkpoints on the same basis keep continuity,
 * even when R2 chooses not to assess additional slots. */
static inline int r2_ci_cumulative_append_tx(sqlite3 *work,const R2CIThread *t,
    const R2CIConceptReview *review,const R2CIConceptSelection *sel,const R2CICumulativePlan *expected,
    const R2CIRevision *sources,size_t count,const R2CIAssessment assessments[R2_CI_CUMULATIVE_SLOTS])
{
    if(!work || sqlite3_get_autocommit(work) || !t || !review || !sel || !expected ||
        t->id!=sel->thread || t->version!=sel->version+1 ||
        !r2_ci_concept_same(review,&sel->review) ||
        !r2_ci_cumulative_assessments_valid(sel,expected,sources,count,assessments)) return -1;
    R2CICumulativePlan plan={0};
    int n=r2_ci_cumulative_plan_tx(work,sel,&plan);
    if(n<0 || !r2_ci_cumulative_same(&plan,expected)) return -1;
    size_t additions=0;
    for(size_t i=0;i<count;i++) if(assessments[i].kind) additions++;
    if(!plan.start || (plan.start==t->version && !additions)) return 0;
    if(plan.done+additions>plan.total) return -1;
    sqlite3_stmt *st=NULL;int rc=SQLITE_OK;
    if(plan.start==t->version) {
        rc=sqlite3_prepare_v2(work,
            "INSERT INTO main.ci_cumulative_session(thread,start_version,candidate,review,inventory,total) "
            "SELECT thread,version,candidate,digest,?5,?6 FROM main.ci_concept_checkpoint "
            "WHERE thread=?1 AND version=?2 AND candidate=?3 AND digest=?4;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t->version);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,review->candidate);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,review->digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,plan.inventory,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,(int64_t)plan.total);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(work)!=1) return -1;
    }
    st=NULL;
    rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_cumulative_step(thread,version,start_version) "
        "SELECT c.thread,c.version,s.start_version FROM main.ci_concept_checkpoint c "
        "JOIN main.ci_cumulative_session s ON s.thread=c.thread AND s.start_version=?3 "
        "WHERE c.thread=?1 AND c.version=?2 AND c.candidate=s.candidate AND c.digest=s.review "
        "AND s.inventory=?4 AND s.total=?5;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t->version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,plan.start);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,plan.inventory,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,(int64_t)plan.total);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(work)!=1) return -1;
    for(size_t i=0;i<count;i++) {
        const R2CIAssessment *a=&assessments[i];const R2CIRevision *v=&sources[i];
        if(!a->kind) continue;
        /* Insert by the exact persisted source receipt, then check the
           actual stored attribution and note. No second model or vote. */
        for(int pass=0;pass<2;pass++) {
            st=NULL;
            const char *insert=
                "INSERT INTO main.ci_cumulative_assessment(receipt,slot,thread,version,start_version,generation,native_id,kind,note) "
                "SELECT r.id,s.slot,r.thread,r.version,p.start_version,s.generation,s.native_id,?9,?10 "
                "FROM main.ci_concept_reasoning r JOIN main.ci_concept_reasoning_source s ON s.receipt=r.id "
                "JOIN main.ci_cumulative_step p ON p.thread=r.thread AND p.version=r.version "
                "WHERE r.thread=?1 AND r.version=?2 AND p.start_version=?3 AND s.slot=?4 "
                "AND s.generation=?5 AND s.native_id=?6 AND s.revision=?7 AND s.digest=?8 AND s.observation=?11 "
                "AND r.polarity=0 AND NOT EXISTS(SELECT 1 FROM main.ci_concept_knowledge_intent k WHERE k.receipt=r.id);";
            const char *verify=
                "SELECT 1 FROM main.ci_cumulative_assessment a JOIN main.ci_concept_reasoning r ON r.id=a.receipt "
                "JOIN main.ci_concept_reasoning_source s ON s.receipt=a.receipt AND s.slot=a.slot "
                "WHERE a.thread=?1 AND a.version=?2 AND a.start_version=?3 AND a.slot=?4 AND a.generation=?5 "
                "AND a.native_id=?6 AND s.revision=?7 AND s.digest=?8 AND a.kind=?9 AND a.note=?10 "
                "AND s.observation=?11 AND s.generation=a.generation AND s.native_id=a.native_id "
                "AND r.thread=a.thread AND r.version=a.version AND r.polarity=0;";
            rc=sqlite3_prepare_v2(work,pass?verify:insert,-1,&st,NULL);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->id);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t->version);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,plan.start);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,(int64_t)i+1);
            if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,v->key.generation.bytes,16,SQLITE_TRANSIENT);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,v->key.id);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,7,v->revision);
            if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,8,v->digest,32,SQLITE_TRANSIENT);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,9,a->kind);
            if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,10,a->note,-1,SQLITE_TRANSIENT);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,11,v->observation);
            if(rc==SQLITE_OK) rc=sqlite3_step(st);
            if(pass) rc=rc==SQLITE_ROW?sqlite3_step(st):SQLITE_ERROR;
            if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || (!pass && sqlite3_changes(work)!=1)) return -1;
        }
    }
    /* Reconstruct from the actual saved checkpoint. This also verifies
       the step and session identity and catches unexpected extra rows. */
    R2CIConceptSelection next=*sel;next.version=t->version;
    R2CICumulativePlan saved={0};
    if(r2_ci_cumulative_plan_tx(work,&next,&saved)!=1 || saved.start!=plan.start ||
        saved.done!=plan.done+additions || saved.total!=plan.total ||
        memcmp(saved.inventory,plan.inventory,32)) return -1;
    for(size_t i=0;i<R2_CI_CONCEPT_SOURCE_MAX;i++) if(plan.assessed[i] &&
        !r2_ci_assessment_ref_same(&plan.refs[i],&saved.refs[i])) return -1;
    for(size_t i=0;i<count;i++) if(assessments[i].kind) {
        size_t pos=0;
        for(;pos<sel->refresh.sources.count;pos++)
            if(r2_evidence_key_equal(&sources[i].key,&sel->refresh.sources.sources[pos].key)) break;
        if(pos==sel->refresh.sources.count || saved.assessed[pos]!=assessments[i].kind ||
            saved.refs[pos].version!=t->version || saved.refs[pos].slot!=i+1) return -1;
        unsigned char digest[32];
        if(!r2_ci_assessment_digest(assessments[i].kind,assessments[i].note,strlen(assessments[i].note),digest) ||
            memcmp(digest,saved.refs[pos].rationale_digest,32)) return -1;
        plan.assessed[pos]=assessments[i].kind;
    }
    return memcmp(saved.assessed,plan.assessed,sizeof(saved.assessed))?-1:0;
}
#endif
