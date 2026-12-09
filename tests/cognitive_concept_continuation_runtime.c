#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_runtime.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static R2CIRevision refresh(sqlite3 *idx,sqlite3 *src,R2EvidenceKey key)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};
    assert(!r2_ci_revision_refresh(idx,&key,reader,src,&r,&p));
    r2_evidence_scoped_release(&p);return r;
}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*queue=NULL,*work=NULL;
    char path[]="/tmp/r2-ci-concept-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && !close(fd));
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(":memory:",&idx) && !sqlite3_open(":memory:",&queue) && !sqlite3_open(path,&work));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(3,'a','a',3,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'one','reply'),(2,'two','reply'),(3,'three','reply');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t q[5]={2,2,2,2,2};R2CIRecurrent r={0};
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,q)==R2_CI_PREPARE_OK);
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1},b={g,R2_EVIDENCE_LIFE_LOG,2},c={g,R2_EVIDENCE_LIFE_LOG,3};
    R2CIRegistryOwner o={0};assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_LIFE_LOG,reader,src,&o));
    R2CIRevision ar=refresh(idx,src,a),br=refresh(idx,src,b);(void)refresh(idx,src,c);
    int64_t candidate=0,other=0;
    assert(!r2_ci_candidate_create(idx,&a,&b,"proposed relation","initial scope",reader,src,&candidate));
    assert(!r2_ci_candidate_create(idx,&a,&b,"proposed relation","different scope",reader,src,&other));
    assert(!r2_ci_candidate_add(idx,candidate,&c,1,reader,src));
    R2CIConceptReview first={0},again={0},changed={0};
    assert(r2_ci_concept_review(idx,candidate,&first)==1 && first.review.state==R2_CI_META_SUPPORT_ONLY);
    assert(r2_ci_concept_review(idx,INT64_MAX,&again)==0 && !again.candidate);
    /* Routine reads and repeated admission do not produce new review revisions. */
    assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_LIFE_LOG,reader,src,&o));
    ar=refresh(idx,src,a);assert(!r2_ci_candidate_add(idx,candidate,&c,1,reader,src));
    assert(r2_ci_concept_review(idx,candidate,&again)==1 && r2_ci_concept_same(&first,&again));
    R2CIThread t={0};assert(!r2_ci_thread_prepare(work,idx,&t));
    t.deps[0]=ar;t.deps[1]=br;t.count=2;strcpy(t.note,"unfinished comparison");
    assert(!r2_ci_thread_save(work,idx,&t,NULL,NULL));
    R2CIConceptContinuation continuation={0};
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_ABSENT);
    R2CIThread old=t;
    sql(work,"CREATE TRIGGER block_concept BEFORE INSERT ON ci_concept_checkpoint BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&first,&t)==R2_CI_CONCEPT_ERROR);
    R2CIThread persisted={0};assert(r2_ci_thread_equal(&t,&old) && r2_ci_thread_load(work,t.id,&persisted)==1 && r2_ci_thread_equal(&persisted,&old));
    assert(!scalar(work,"SELECT count(*) FROM ci_concept_checkpoint;"));
    sql(work,"DROP TRIGGER block_concept;");
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&first,&t)==R2_CI_CONCEPT_OK && t.version==old.version+1);
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&first,&old)==R2_CI_CONCEPT_RETRY);
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        !continuation.review_changed && !continuation.checkpoint_changed);
    /* A corrected endpoint is not itself a classification root. Counts stay
       identical, but the review receipt must nevertheless change. */
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='corrected endpoint' WHERE event_id=1;");
    ar=refresh(idx,src,a);
    assert(r2_ci_concept_review(idx,candidate,&changed)==1 && changed.review.state==first.review.state &&
        !r2_ci_concept_same(&first,&changed));
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&first,&t)==R2_CI_CONCEPT_RETRY);
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        continuation.review_changed && !continuation.checkpoint_changed);
    /* Same evidence, competing classifications are explicit and preserved. */
    assert(!r2_ci_candidate_add(idx,candidate,&c,-1,reader,src));
    assert(r2_ci_concept_review(idx,candidate,&again)==1 && again.review.state==R2_CI_META_DISPUTED &&
        !r2_ci_concept_same(&changed,&again));
    R2CIConceptReview unrelated={0};assert(r2_ci_concept_review(idx,other,&unrelated)==1);
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&unrelated,&t)==R2_CI_CONCEPT_CONFLICT);
    t.deps[0]=ar;t.stage=1;t.state=R2_CI_THREAD_WAITING;strcpy(t.note,"compare conflicting classifications");
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&again,&t)==R2_CI_CONCEPT_OK);
    assert(scalar(work,"SELECT count(*) FROM ci_concept_checkpoint;")==2);
    assert(!sqlite3_close(work) && !sqlite3_open(path,&work));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,q)==R2_CI_PREPARE_OK);
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        !continuation.review_changed && !continuation.checkpoint_changed && !strcmp(continuation.thread.note,t.note));
    assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_LIFE_LOG,reader,NULL,&o));
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        continuation.review_changed && continuation.current.review.incomplete);
    assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_LIFE_LOG,reader,src,&o));
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        !continuation.review_changed);
    /* A normal checkpoint update is distinguishable from a new review. */
    t.stage++;assert(!r2_ci_thread_save(work,idx,&t,NULL,NULL));
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        continuation.checkpoint_changed && !continuation.review_changed);
    assert(!r2_ci_recurrent_enable_concepts(&r,work,queue,idx));
    int seen=0;
    for(int i=0;i<24 && !seen;i++) {
        R2CIRecurrentStep step={0};
        assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&step));
        assert(step.status!=R2_CI_RECURRENT_BLOCKED);
        if(step.lane==R2_CI_RECURRENT_CONCEPT) {
            assert(step.page.concepts.count==1 && step.page.concepts.items[0].thread==t.id &&
                step.page.concepts.items[0].checkpoint_changed && !step.page.concepts.items[0].review_changed);
            seen=1;
        }
    }
    assert(seen);
    t.state=R2_CI_THREAD_COMPLETED;assert(!r2_ci_thread_save(work,idx,&t,NULL,NULL));
    R2CIConceptPage page={0};assert(!r2_ci_concept_page(&r.maintenance,work,queue,idx,0,INT64_MAX,8,&page) && !page.count);
    assert(scalar(work,"SELECT count(*) FROM ci_concept_checkpoint;")==2);
    assert(!sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !sqlite3_close(src) && !unlink(path));
    puts("Cognitive persistent concept continuation fixture passed.");return 0;
}
