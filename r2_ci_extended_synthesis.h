#ifndef R2_CI_EXTENDED_SYNTHESIS_H
#define R2_CI_EXTENDED_SYNTHESIS_H
#include "r2_ci_extended_assessment.h"

/* Integrate two actual assessment rationales at a time. Unlike a
 * classification count, these are interpretations R2 explicitly made.
 * The chain records exactly which portion was integrated and the prior
 * synthesis. It is not a learned relation or an adoption authorization.
 * A later adoption must revalidate the whole durable chain and catalog. */
#define R2_CI_EXTENDED_SYNTH_PAGE 2
#define R2_CI_EXTENDED_SYNTH_NOTE 512
typedef struct {
    int64_t receipt,version,from,through,prior_receipt;
    unsigned char prior[32],assessment_before[32],assessment_after[32],chain[32];
    char note[R2_CI_EXTENDED_SYNTH_NOTE+1];
} R2CIExtendedSynthesis;
typedef struct {
    R2CIExtendedSynthesis last;
    size_t count;
    R2CIExtendedAssessment page[R2_CI_EXTENDED_SYNTH_PAGE];
} R2CIExtendedSynthesisPlan;

static inline int r2_ci_extended_synthesis_init(sqlite3 *work)
{
    if(!r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,
        "CREATE TABLE IF NOT EXISTS main.ci_extended_synthesis("
        "thread INTEGER NOT NULL,start_version INTEGER NOT NULL,receipt INTEGER NOT NULL UNIQUE REFERENCES ci_concept_reasoning(id),"
        "version INTEGER NOT NULL CHECK(version>=start_version),"
        "from_count INTEGER NOT NULL CHECK(from_count>=0),through_count INTEGER NOT NULL CHECK(through_count>from_count AND through_count-from_count<=2),"
        "prior_receipt INTEGER REFERENCES ci_extended_synthesis(receipt),"
        "prior BLOB NOT NULL CHECK(typeof(prior)='blob' AND length(prior)=32),"
        "assessment_before BLOB NOT NULL CHECK(typeof(assessment_before)='blob' AND length(assessment_before)=32),"
        "assessment_after BLOB NOT NULL CHECK(typeof(assessment_after)='blob' AND length(assessment_after)=32),"
        "chain BLOB NOT NULL CHECK(typeof(chain)='blob' AND length(chain)=32),"
        "note TEXT NOT NULL CHECK(length(CAST(note AS BLOB)) BETWEEN 1 AND 512),"
        "CHECK((from_count=0 AND prior_receipt IS NULL) OR (from_count>0 AND prior_receipt IS NOT NULL AND prior_receipt>0)),"
        "PRIMARY KEY(thread,start_version,through_count),UNIQUE(thread,version),"
        "FOREIGN KEY(thread,start_version) REFERENCES ci_extended_session(thread,start_version),"
        "FOREIGN KEY(thread,version) REFERENCES ci_concept_checkpoint(thread,version));",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(work,ok);
}
static inline int r2_ci_extended_synthesis_hash(const R2CIExtendedProgress *p,
    const R2CIExtendedSynthesis *v,unsigned char out[32])
{
    if(!p || !v || !out || p->gaps || p->deferred || p->done!=p->session.total || v->receipt<=p->last_receipt ||
        v->version<=p->last_version || v->from<0 || v->from>=p->done ||
        v->through<=v->from || v->through>p->done ||
        v->through-v->from!=(p->done-v->from<2?p->done-v->from:2) ||
        (v->from==0?v->prior_receipt!=0:v->prior_receipt<=p->last_receipt || v->prior_receipt>=v->receipt) ||
        !v->note[0] || !memchr(v->note,0,sizeof(v->note)) || !r2_input_is_utf8(v->note)) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();if(!ctx) return -1;
    const char tag[]="R2-CI-extended-synthesis-v1";unsigned int bytes=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_concept_hash_bytes(ctx,p->session.seed,32) && r2_ci_concept_hash_bytes(ctx,p->chain,32) &&
        r2_ci_digest_u64(ctx,(uint64_t)v->receipt) && r2_ci_digest_u64(ctx,(uint64_t)v->version) &&
        r2_ci_digest_u64(ctx,(uint64_t)v->from) && r2_ci_digest_u64(ctx,(uint64_t)v->through) &&
        r2_ci_digest_u64(ctx,(uint64_t)v->prior_receipt) &&
        r2_ci_concept_hash_bytes(ctx,v->prior,32) &&
        r2_ci_concept_hash_bytes(ctx,v->assessment_before,32) &&
        r2_ci_concept_hash_bytes(ctx,v->assessment_after,32) &&
        r2_ci_concept_hash_bytes(ctx,v->note,strlen(v->note)) &&
        EVP_DigestFinal_ex(ctx,out,&bytes)==1 && bytes==32;
    EVP_MD_CTX_free(ctx);return ok?0:-1;
}
static inline int r2_ci_extended_synthesis_read_tx(sqlite3 *work,const R2CIExtendedProgress *p,
    int64_t through,R2CIExtendedSynthesis *out)
{
    *out=(R2CIExtendedSynthesis){0};
    if(!work || sqlite3_get_autocommit(work) || !p || through<0 || through>p->done) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT s.receipt,s.version,s.from_count,s.through_count,s.prior_receipt,s.prior,s.assessment_before,s.assessment_after,s.chain,s.note,"
        "r.thread=s.thread AND r.version=s.version AND r.polarity=0 AND r.status=0 "
        "AND c.candidate=?4 AND c.target=?5 AND c.journal=?6 AND c.digest=?7 "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_concept_knowledge_intent k WHERE k.receipt=s.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_assessment a WHERE a.receipt=s.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_cumulative_assessment a WHERE a.receipt=s.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_cumulative_synthesis a WHERE a.receipt=s.receipt) "
        "FROM main.ci_extended_synthesis s LEFT JOIN main.ci_concept_reasoning r ON r.id=s.receipt "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=s.thread AND c.version=s.version "
        "WHERE s.thread=?1 AND s.start_version=?2 AND s.through_count<=?3 ORDER BY s.through_count DESC LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,p->session.start);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,through?through:INT64_MAX);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,p->session.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,p->session.target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,p->session.journal.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIExtendedSynthesis v={0};
    if(found) {
        int64_t *fields[]={&v.receipt,&v.version,&v.from,&v.through};
        int ok=1;
        for(int i=0;i<4;i++) {
            if(sqlite3_column_type(st,i)!=SQLITE_INTEGER) ok=0;
            *fields[i]=sqlite3_column_int64(st,i);
        }
        v.prior_receipt=sqlite3_column_int64(st,4);
        const char *note=sqlite3_column_type(st,9)==SQLITE_TEXT?(const char *)sqlite3_column_text(st,9):NULL;
        int length=sqlite3_column_bytes(st,9);unsigned char actual[32];
        ok=ok && (!through || v.through==through) &&
            sqlite3_column_type(st,4)==(v.from?SQLITE_INTEGER:SQLITE_NULL) &&
            !r2_ci_extended_blob(st,5,v.prior,32) && !r2_ci_extended_blob(st,6,v.assessment_before,32) &&
            !r2_ci_extended_blob(st,7,v.assessment_after,32) && !r2_ci_extended_blob(st,8,v.chain,32) &&
            note && length>0 && length<=R2_CI_EXTENDED_SYNTH_NOTE && !memchr(note,0,(size_t)length) &&
            sqlite3_column_type(st,10)==SQLITE_INTEGER && sqlite3_column_int(st,10)==1;
        if(ok) {
            memcpy(v.note,note,(size_t)length);
            ok=!r2_ci_extended_synthesis_hash(p,&v,actual) && !memcmp(actual,v.chain,32);
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=v;
    return found;
}
/* Read a bounded contiguous assessment page and verify each original
 * rationale's hash, sequence and source receipt. */
static inline int r2_ci_extended_synthesis_page_tx(sqlite3 *work,const R2CIExtendedProgress *p,
    int64_t after,const unsigned char prior[32],R2CIExtendedAssessment out[R2_CI_EXTENDED_SYNTH_PAGE],size_t *count)
{
    *count=0;
    if(after<0 || after>p->done) return -1;
    int64_t ref=0,receipt=0,version=0;
    if(after) {
        R2CIExtendedAssessment prev={0};
        if(r2_ci_extended_assessment_read_tx(work,&p->session,after,&prev)!=1 ||
            memcmp(prev.chain,prior,32)) return -1;
        ref=prev.ref;receipt=prev.receipt;version=prev.version;
    } else if(memcmp(prior,p->session.seed,32)) return -1;
    unsigned char chain[32];memcpy(chain,prior,32);
    for(size_t i=0;i<R2_CI_EXTENDED_SYNTH_PAGE && after<p->done;i++) {
        R2CIExtendedAssessment a={0};
        if(r2_ci_extended_assessment_read_tx(work,&p->session,++after,&a)!=1 ||
            a.ref<=ref || a.receipt<=receipt || a.version<=version || memcmp(a.prior,chain,32)) return -1;
        ref=a.ref;receipt=a.receipt;version=a.version;memcpy(chain,a.chain,32);
        out[(*count)++]=a;
    }
    if(after==p->done && (ref!=p->after || receipt!=p->last_receipt || version!=p->last_version ||
        memcmp(chain,p->chain,32))) return -1;
    return 0;
}
static inline int r2_ci_extended_synthesis_plan_tx(sqlite3 *work,const R2CIExtendedProgress *p,
    int64_t version,R2CIExtendedSynthesisPlan *out)
{
    *out=(R2CIExtendedSynthesisPlan){0};
    if(!work || sqlite3_get_autocommit(work) || !p || version<=0) return -1;
    if(!p->session.start || p->gaps || p->deferred || p->done!=p->session.total) return 0;
    R2CIExtendedSynthesisPlan v={0};
    int n=r2_ci_extended_synthesis_read_tx(work,p,0,&v.last);
    if(n<0) return -1;
    if(!n) {
        memcpy(v.last.chain,p->session.seed,32);memcpy(v.last.assessment_after,p->session.seed,32);
    } else {
        if(v.last.version>version) return -1;
        R2CIExtendedSynthesis prev={0};
        if(v.last.from) {
            if(r2_ci_extended_synthesis_read_tx(work,p,v.last.from,&prev)!=1 ||
                prev.version>=v.last.version || prev.receipt!=v.last.prior_receipt ||
                memcmp(prev.chain,v.last.prior,32) || memcmp(prev.assessment_after,v.last.assessment_before,32)) return -1;
        } else if(memcmp(v.last.prior,p->session.seed,32) || memcmp(v.last.assessment_before,p->session.seed,32)) return -1;
        R2CIExtendedAssessment page[R2_CI_EXTENDED_SYNTH_PAGE]={0};size_t count=0;
        if(r2_ci_extended_synthesis_page_tx(work,p,v.last.from,v.last.assessment_before,page,&count) ||
            count!=(size_t)(v.last.through-v.last.from) ||
            memcmp(page[count-1].chain,v.last.assessment_after,32)) return -1;
    }
    if(r2_ci_extended_synthesis_page_tx(work,p,v.last.through,v.last.assessment_after,v.page,&v.count)) return -1;
    *out=v;return 1;
}
static inline int r2_ci_extended_synthesis_plan(sqlite3 *work,const R2CIExtendedProgress *p,
    int64_t version,R2CIExtendedSynthesisPlan *out)
{
    if(!work || !sqlite3_get_autocommit(work) || sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_extended_synthesis_plan_tx(work,p,version,out);
    return r2_ci_finish(work,n>=0)?-1:n;
}
static inline int r2_ci_extended_synthesis_same(const R2CIExtendedSynthesisPlan *a,const R2CIExtendedSynthesisPlan *b)
{
    if(!a || !b || a->count!=b->count || a->count>R2_CI_EXTENDED_SYNTH_PAGE ||
        a->last.receipt!=b->last.receipt || a->last.version!=b->last.version ||
        a->last.through!=b->last.through || memcmp(a->last.chain,b->last.chain,32) ||
        memcmp(a->last.assessment_after,b->last.assessment_after,32) ||
        memcmp(a->last.note,b->last.note,sizeof(a->last.note))) return 0;
    for(size_t i=0;i<a->count;i++) if(memcmp(a->page[i].chain,b->page[i].chain,32) ||
        a->page[i].receipt!=b->page[i].receipt || a->page[i].slot!=b->page[i].slot) return 0;
    return 1;
}
static inline int r2_ci_extended_synthesis_append_named_tx(sqlite3 *work,R2CIStageNames names,const R2CIThread *t,
    const R2CIConceptReview *review,const R2CIExtendedProgress *expected,
    const R2CIExtendedSynthesisPlan *plan,const char *note)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    if(!note || !*note) return 0;
    if(!work || sqlite3_get_autocommit(work) || !t || !review || !expected || !plan ||
        t->version<=1 || strlen(note)>R2_CI_EXTENDED_SYNTH_NOTE) return -1;
    R2CIExtendedProgress p={0};R2CIExtendedSynthesisPlan current={0};
    if(r2_ci_extended_progress_named_tx(work,names,t->id,t->version-1,review,&p)!=1 ||
        !r2_ci_extended_progress_same(&p,expected) ||
        r2_ci_extended_synthesis_plan_tx(work,&p,t->version-1,&current)!=1 ||
        !current.count || !r2_ci_extended_synthesis_same(&current,plan)) return -1;
    R2CIExtendedSynthesis v={.version=t->version,.from=current.last.through,
        .through=current.last.through+(int64_t)current.count,.prior_receipt=current.last.receipt};
    memcpy(v.note,note,strlen(note)+1);memcpy(v.prior,current.last.chain,32);
    memcpy(v.assessment_before,current.last.assessment_after,32);
    memcpy(v.assessment_after,current.page[current.count-1].chain,32);
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT id FROM main.ci_concept_reasoning WHERE thread=?1 AND version=?2 AND polarity=0 AND status=0;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t->version);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER &&
        (v.receipt=sqlite3_column_int64(st,0))>0) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || r2_ci_extended_synthesis_hash(&p,&v,v.chain)) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_extended_synthesis(thread,start_version,receipt,version,from_count,through_count,prior_receipt,"
        "prior,assessment_before,assessment_after,chain,note) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12);",-1,&st,NULL);
    const int64_t ints[]={t->id,p.session.start,v.receipt,v.version,v.from,v.through};
    for(int i=0;rc==SQLITE_OK && i<6;i++) rc=sqlite3_bind_int64(st,i+1,ints[i]);
    if(rc==SQLITE_OK && v.prior_receipt) rc=sqlite3_bind_int64(st,7,v.prior_receipt);
    const void *blobs[]={v.prior,v.assessment_before,v.assessment_after,v.chain};
    for(int i=0;rc==SQLITE_OK && i<4;i++) rc=sqlite3_bind_blob(st,i+8,blobs[i],32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,12,v.note,-1,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(work)!=1) return -1;
    R2CIExtendedSynthesis saved={0};
    return r2_ci_extended_synthesis_read_tx(work,&p,v.through,&saved)==1 &&
        !memcmp(v.chain,saved.chain,32)?0:-1;
}

static inline int r2_ci_extended_synthesis_append_tx(sqlite3 *work,const R2CIThread *t,
    const R2CIConceptReview *review,const R2CIExtendedProgress *expected,
    const R2CIExtendedSynthesisPlan *plan,const char *note)
{return r2_ci_extended_synthesis_append_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,t,review,expected,plan,note);}
#endif
