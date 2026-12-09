#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
#include "r2_ci_formation_model.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static int parse(const R2CIFormationInput *in,const char *s,R2CIFormationDecision *d)
{
    struct json_object *o=json_tokener_parse(s);assert(o);
    int rc=r2_ci_formation_parse(in,o,d);json_object_put(o);return rc;
}
int main(void)
{
    sqlite3 *src=NULL;
    char dir[]="/tmp/r2-ci-formation-XXXXXX";assert(mkdtemp(dir));
    char work[256],queue[256],index[256];
    assert(snprintf(work,sizeof(work),"%s/work",dir)>0);
    assert(snprintf(queue,sizeof(queue),"%s/queue",dir)>0);
    assert(snprintf(index,sizeof(index),"%s/index",dir)>0);
    assert(!sqlite3_open(":memory:",&src));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(3,'a','a',3,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'I like green apples','assistant speculation'),(2,'I prefer ripe fruit','assistant speculation'),(3,'I am reading a book','assistant speculation');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t q[5]={2,2,2,2,2};R2CISchedulerRuntime s={0};
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK);
    assert(!r2_ci_scheduler_enable_reasoning(&s));
    R2CICoordinator *b=&s.recurrent.maintenance;
    R2EvidenceGeneration wrong=b->queue;wrong.bytes[0]^=1;
    int64_t offer=0,replay=0;
    assert(r2_ci_formation_offer_add(s.queue,&wrong,&b->target,&g,1,2,&offer)==-1 && !offer);
    assert(!r2_ci_formation_offer_add(s.queue,&b->queue,&b->target,&g,1,2,&offer) && offer>0);
    assert(!r2_ci_formation_offer_add(s.queue,&b->queue,&b->target,&g,1,2,&replay) && replay==offer);
    R2CIFormationInput in={0};R2CIFormationDecision d={0};R2CIFormationResult result={0};
    assert(r2_ci_scheduler_formation_next(&s,reader,src,&in)==R2_CI_FORM_NEXT_INPUT && in.offer.id==offer);
    char *json=r2_ci_formation_json(&in);
    assert(json && strstr(json,"green apples") && strstr(json,"ripe fruit") && !strstr(json,"assistant speculation"));free(json);
    assert(parse(&in,"{\"proposal\":{\"predicate\":\"fruit preference\",\"scope\":\"two utterances\",\"prior_quote\":\"assistant speculation\",\"current_quote\":\"ripe fruit\"}}",&d)<0);
    const char *proposal="{\"proposal\":{\"predicate\":\"fruit preference\",\"scope\":\"two utterances\",\"prior_quote\":\"green apples\",\"current_quote\":\"ripe fruit\"}}";
    assert(!parse(&in,proposal,&d) && d.propose && d.offset[0]==7);
    /* A failed result transaction must not leave an unreceipted candidate. */
    sql(s.index,"CREATE TRIGGER fail_origin BEFORE INSERT ON ci_formation_result BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result)==-1);
    assert(!scalar(s.index,"SELECT count(*) FROM ci_candidate;") && !scalar(s.index,"SELECT count(*) FROM ci_formation_result;"));
    sql(s.index,"DROP TRIGGER fail_origin;");
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='I like different apples' WHERE event_id=1;");
    assert(r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result)==1);
    assert(!scalar(s.index,"SELECT count(*) FROM ci_candidate;"));
    /* Reload the durable offer after changed source input. */
    R2CIFormationOffer o={0};assert(r2_ci_formation_offer_read_tx(s.queue,offer,0,&o)==1);
    assert(r2_ci_formation_prepare(s.index,&o,reader,src,&in)==R2_CI_FORMATION_READY);
    assert(!parse(&in,"{\"proposal\":{\"predicate\":\"fruit preference\",\"scope\":\"two utterances\",\"prior_quote\":\"different apples\",\"current_quote\":\"ripe fruit\"}}",&d));
    sql(s.queue,"CREATE TRIGGER fail_ack BEFORE UPDATE ON ci_formation_offer BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result)==-1 && result.candidate>0);
    int64_t candidate=result.candidate;
    assert(scalar(s.index,"SELECT count(*) FROM ci_candidate;")==1 && !scalar(s.index,"SELECT count(*) FROM ci_candidate_evidence;"));
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
    sql(s.queue,"DROP TRIGGER fail_ack;");
    assert(r2_ci_scheduler_formation_next(&s,reader,NULL,&in)==R2_CI_FORM_NEXT_PROGRESS);
    assert(scalar(s.queue,"SELECT state FROM ci_formation_offer;")==R2_CI_FORM_DECIDED);
    assert(scalar(s.queue,"SELECT candidate FROM ci_formation_offer;")==candidate);
    R2CIConceptReview before={0},after={0};
    assert(r2_ci_concept_review(s.index,candidate,&before)==1 && before.review.origin.state==R2_CI_ORIGIN_CURRENT);
    b=&s.recurrent.maintenance;
    R2CIThread thread={0};assert(r2_ci_concept_thread_begin(b,s.work,s.queue,s.index,&before,&thread)==R2_CI_CONCEPT_OK);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='I prefer pears' WHERE event_id=2;");
    R2EvidenceKey key={g,R2_EVIDENCE_LIFE_LOG,2};R2CIRevision v={0};
    assert(r2_ci_turn_refresh(s.index,&key,reader,src,&v)==R2_CI_TURN_OK);
    assert(r2_ci_concept_review(s.index,candidate,&after)==1 && after.review.origin.state==R2_CI_ORIGIN_CHANGED &&
        after.review.incomplete && !r2_ci_concept_same(&before,&after));
    R2CIConceptContinuation continuation={0};
    assert(r2_ci_concept_continuation(b,s.work,s.queue,s.index,thread.id,&continuation)==R2_CI_CONCEPT_OK && continuation.review_changed);
    int64_t second=0;
    assert(!r2_ci_formation_offer_add(s.queue,&b->queue,&b->target,&g,2,3,&second));
    assert(r2_ci_scheduler_formation_next(&s,reader,NULL,&in)==R2_CI_FORM_NEXT_PROGRESS);
    assert(r2_ci_formation_offer_read_tx(s.queue,second,0,&o)==1 && o.state==R2_CI_FORM_PENDING);
    assert(r2_ci_scheduler_formation_next(&s,reader,src,&in)==R2_CI_FORM_NEXT_IDLE);
    assert(r2_ci_scheduler_formation_next(&s,reader,src,&in)==R2_CI_FORM_NEXT_INPUT);
    assert(!parse(&in,"{\"proposal\":null}",&d) && !d.propose);
    assert(!r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result) && !result.candidate);
    assert(scalar(s.index,"SELECT count(*) FROM ci_candidate;")==1 && scalar(s.index,"SELECT count(*) FROM ci_formation_result;")==2);
    r2_ci_scheduler_close(&s);
    assert(!sqlite3_close(src) && !unlink(work) && !unlink(queue) && !unlink(index) && !rmdir(dir));
    puts("Native formation and original proposal provenance fixture passed.");return 0;
}
