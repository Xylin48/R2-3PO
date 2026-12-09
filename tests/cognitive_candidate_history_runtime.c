#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_runtime.h"
#include "r2_ci_candidate_history.h"
#include "r2_ci_reasoning_model.h"
#include <assert.h>
#include <stdio.h>

static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}

int main(void)
{
    sqlite3 *work=NULL,*queue=NULL,*index=NULL,*src=NULL;
    assert(!sqlite3_open(":memory:",&work) && !sqlite3_open(":memory:",&queue) &&
        !sqlite3_open(":memory:",&index) && !sqlite3_open(":memory:",&src));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(3,'a','a',3,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'first','reply'),(2,'second','reply'),(3,'later','reply');");
    R2EvidenceGeneration generation={0};assert(!r2_evidence_generation_ensure(src,&generation));
    R2EvidenceKey a={generation,R2_EVIDENCE_LIFE_LOG,1},b={generation,R2_EVIDENCE_LIFE_LOG,2},c={generation,R2_EVIDENCE_LIFE_LOG,3};
    size_t quotas[5]={2,2,2,2,2};R2CIRecurrent r={0};
    assert(r2_ci_runtime_prepare(&r,work,queue,index,quotas)==R2_CI_PREPARE_OK);
    int64_t candidate=0,other=0;
    assert(!r2_ci_candidate_create(index,&a,&b,"pattern","fixture",reader,src,&candidate) && candidate>0);
    assert(!r2_ci_candidate_create(index,&a,&b,"other","fixture",reader,src,&other) && other!=candidate);
    R2CIRevision revision={0};
    assert(r2_ci_turn_refresh(index,&a,reader,src,&revision)==R2_CI_TURN_OK);
    assert(r2_ci_turn_refresh(index,&b,reader,src,&revision)==R2_CI_TURN_OK);
    assert(!r2_ci_candidate_add(index,candidate,&a,-1,reader,src));
    for(int n=1;n<=100;n++) {
        char statement[160];
        assert(snprintf(statement,sizeof(statement),"UPDATE r2_log_pending_conversations SET user_text='revision %d' WHERE event_id=3;",n)>0);
        sql(src,statement);
        assert(r2_ci_turn_refresh(index,&c,reader,src,&revision)==R2_CI_TURN_OK);
        assert(!r2_ci_candidate_add(index,candidate,&c,1,reader,src));
        if(n%10==0) assert(!r2_ci_candidate_add(index,other,&c,1,reader,src));
    }
    assert(!r2_ci_candidate_add(index,candidate,&c,1,reader,src));
    assert(scalar(index,"SELECT count(*) FROM ci_candidate_evidence;")==111);
    R2CIConceptReview review={0};R2CIConceptSources sources={0};
    assert(r2_ci_concept_sources(index,candidate,&sources,&review)==1);
    assert(review.review.evidence.records==32 && review.review.evidence.history_before>0 &&
        review.review.evidence.history_through==sources.history_through &&
        review.review.incomplete && review.review.evidence.supporting==1 &&
        review.review.evidence.historical==31 && sources.classifications==32);
    assert(r2_ci_meta_learning_eligibility(&review.review)!=R2_CI_LEARN_ELIGIBLE);
    R2CIHistoryPage p={0};int64_t after=0,through=review.review.evidence.history_through;
    size_t total=0;int first=1;
    do {
        assert(r2_ci_candidate_history_page(index,candidate,after,through,7,&p)==1);
        for(size_t n=0;n<p.count;n++) {
            assert(p.rows[n].id>after && p.rows[n].id<=through);
            if(first){assert(p.rows[n].polarity==-1);first=0;}
            after=p.rows[n].id;total++;
        }
        assert(p.next_after==after);
    }while(p.has_more);
    assert(total==101 && after==through);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='new revision after boundary' WHERE event_id=3;");
    assert(r2_ci_turn_refresh(index,&c,reader,src,&revision)==R2_CI_TURN_OK);
    assert(!r2_ci_candidate_add(index,candidate,&c,1,reader,src));
    R2CIConceptReview next={0};assert(r2_ci_concept_review(index,candidate,&next)==1 &&
        !r2_ci_concept_same(&review,&next) && next.review.evidence.history_through>through);
    assert(r2_ci_candidate_history_page(index,candidate,through,through,7,&p)==1 && !p.count && !p.has_more);
    assert(r2_ci_candidate_history_page(index,candidate,through,next.review.evidence.history_through,7,&p)==1 && p.count==1);
    assert(!sqlite3_close(src) && !sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(index));
    puts("Native accumulating classification history fixture passed.");return 0;
}
