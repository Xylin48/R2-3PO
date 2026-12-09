#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_runtime.h"
#include "r2_ci_reasoning_model.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static int parse(R2CIReasoningInput *in,const char *s,R2CIReasoningDecision *d)
{
    struct json_object *o=json_tokener_parse(s);assert(o);
    int rc=r2_ci_reasoning_parse(in,o,d);json_object_put(o);return rc;
}
static void select_thread(R2CICoordinator *b,sqlite3 *w,sqlite3 *q,sqlite3 *idx,sqlite3 *src,
    const R2CIThread *t,R2CIConceptSelection *s,R2CIReasoningInput *in)
{
    assert(r2_ci_concept_selection_begin(b,w,q,idx,t->id,t->version,s)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    while(s->result==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(b,w,q,idx,s,reader,src);
        assert(rc==R2_CI_CONCEPT_REFRESH_PROGRESS || rc==R2_CI_CONCEPT_REFRESH_COMPLETE);
    }
    assert(s->result==R2_CI_CONCEPT_REFRESH_COMPLETE);
    assert(r2_ci_reasoning_input(b,w,q,idx,s,reader,src,NULL,NULL,in)==1 && in->count==2);
}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*queue=NULL,*work=NULL;
    char path[]="/tmp/r2-ci-reasoning-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && !close(fd));
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(":memory:",&idx) &&
        !sqlite3_open(":memory:",&queue) && !sqlite3_open(path,&work));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'I like green apples','assistant speculation'),(2,'I prefer ripe fruit','assistant speculation');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t quota[5]={2,2,2,2,2};R2CIRecurrent r={0};
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quota)==R2_CI_PREPARE_OK);
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1},b={g,R2_EVIDENCE_LIFE_LOG,2};
    int64_t candidate=0;
    assert(!r2_ci_candidate_create(idx,&a,&b,"fruit preference","two recorded utterances",reader,src,&candidate));
    R2CIConceptReview review={0};assert(r2_ci_concept_review(idx,candidate,&review)==1);
    R2CIThread t={0},next={0};
    assert(r2_ci_concept_thread_begin(&r.maintenance,work,queue,idx,&review,&t)==R2_CI_CONCEPT_OK && t.stage==0);
    assert(r2_ci_concept_thread_begin(&r.maintenance,work,queue,idx,&review,&next)==R2_CI_CONCEPT_OK &&
        next.id==t.id && next.version==t.version && scalar(work,"SELECT count(*) FROM ci_thread;")==1);
    R2CIConceptSelection s={0};R2CIReasoningInput in={0};R2CIReasoningDecision d={0};
    select_thread(&r.maintenance,work,queue,idx,src,&t,&s,&in);
    assert(strstr(in.json,"I like green apples") && strstr(in.json,"I prefer ripe fruit") && !strstr(in.json,"assistant speculation"));
    assert(!parse(&in,"{\"wait\":true,\"note\":\"uncertain\",\"classification\":null}",&d) && !d.polarity && d.considered_count==2);
    assert(parse(&in,"{\"wait\":true,\"note\":\"invalid\",\"classification\":{\"slot\":1,\"polarity\":1,\"quote\":\"assistant speculation\"}}",&d)<0);
    assert(parse(&in,"{\"wait\":true,\"note\":\"invalid\",\"classification\":{\"slot\":3,\"polarity\":1,\"quote\":\"fruit\"}}",&d)<0);
    assert(parse(&in,"{\"wait\":1,\"note\":\"invalid\",\"classification\":null}",&d)<0);
    assert(!parse(&in,"{\"wait\":true,\"note\":\"tentative comparison\",\"classification\":{\"slot\":1,\"polarity\":1,\"quote\":\"green apples\"}}",&d) &&
        d.offset==7 && d.considered_count==2 && d.source.key.id==1);
    assert(r2_ci_reasoning_input_current(&r.maintenance,work,queue,idx,&s,&in,reader,src)==1);
    sql(work,"CREATE TRIGGER block_sources BEFORE INSERT ON ci_concept_reasoning_source BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_reasoning_save(&r.maintenance,work,queue,idx,&s,&d,reader,src,&next)==R2_CI_CONCEPT_ERROR);
    assert(scalar(work,"SELECT version FROM ci_thread;")==t.version && !scalar(work,"SELECT count(*) FROM ci_concept_reasoning;") &&
        scalar(work,"SELECT count(*) FROM ci_concept_checkpoint;")==1);
    sql(work,"DROP TRIGGER block_sources;");
    assert(r2_ci_reasoning_save(&r.maintenance,work,queue,idx,&s,&d,reader,src,&next)==R2_CI_CONCEPT_OK &&
        next.version==t.version+1 && next.stage==1 && next.count==2 && next.state==R2_CI_THREAD_WAITING);
    t=next;r2_ci_reasoning_input_release(&in);
    assert(scalar(work,"SELECT count(*) FROM ci_concept_reasoning_source;")==2 && !scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;"));
    R2CIReasoningReceipt receipt={0};
    assert(r2_ci_reasoning_pending_read(work,0,&receipt)==1 && receipt.decision.considered_count==2);
    assert(!sqlite3_close(work) && !sqlite3_open(path,&work));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quota)==R2_CI_PREPARE_OK);
    sql(work,"CREATE TRIGGER block_ack BEFORE UPDATE ON ci_concept_reasoning BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_reasoning_pending_step(&r.maintenance,work,queue,idx,0,reader,src,&receipt)==-1);
    assert(scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;")==1 && scalar(work,"SELECT status FROM ci_concept_reasoning;")==R2_CI_REASON_PENDING);
    sql(work,"DROP TRIGGER block_ack;");
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='I like different apples' WHERE event_id=1;");
    assert(r2_ci_reasoning_pending_step(&r.maintenance,work,queue,idx,0,reader,src,&receipt)==1 && receipt.state==R2_CI_REASON_APPLIED);
    assert(scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;")==1);
    select_thread(&r.maintenance,work,queue,idx,src,&t,&s,&in);
    assert(!parse(&in,"{\"wait\":true,\"note\":\"reconsider\",\"classification\":{\"slot\":1,\"polarity\":-1,\"quote\":\"different apples\"}}",&d));
    assert(r2_ci_reasoning_save(&r.maintenance,work,queue,idx,&s,&d,reader,src,&next)==R2_CI_CONCEPT_OK);
    t=next;r2_ci_reasoning_input_release(&in);
    /* A changed premise that was not itself classified still invalidates
       the pending interpretation rather than silently substituting it. */
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='I changed my preference' WHERE event_id=2;");
    assert(r2_ci_reasoning_pending_step(&r.maintenance,work,queue,idx,0,reader,src,&receipt)==1 && receipt.state==R2_CI_REASON_OBSOLETE);
    assert(scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;")==1);
    select_thread(&r.maintenance,work,queue,idx,src,&t,&s,&in);
    assert(!parse(&in,"{\"wait\":false,\"note\":\"continue comparing\",\"classification\":{\"slot\":2,\"polarity\":-1,\"quote\":\"changed my preference\"}}",&d));
    assert(r2_ci_reasoning_save(&r.maintenance,work,queue,idx,&s,&d,reader,src,&next)==R2_CI_CONCEPT_OK);
    t=next;r2_ci_reasoning_input_release(&in);
    assert(r2_ci_reasoning_pending_step(&r.maintenance,work,queue,idx,0,reader,NULL,&receipt)==1 && receipt.state==R2_CI_REASON_PENDING);
    assert(r2_ci_reasoning_pending_step(&r.maintenance,work,queue,idx,0,reader,src,&receipt)==1 && receipt.state==R2_CI_REASON_APPLIED);
    assert(scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;")==2);
    select_thread(&r.maintenance,work,queue,idx,src,&t,&s,&in);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='new evidence' WHERE event_id=2;");
    assert(r2_ci_reasoning_input_current(&r.maintenance,work,queue,idx,&s,&in,reader,src)==0);
    r2_ci_reasoning_input_release(&in);
    assert(!sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !sqlite3_close(src) && !unlink(path));
    puts("Native selected concept reasoning return fixture passed.");return 0;
}
