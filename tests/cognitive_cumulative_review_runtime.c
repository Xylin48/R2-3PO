#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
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
static void prepare(R2CISchedulerRuntime *s,sqlite3 *src,const R2CIThread *t,
    R2CIConceptSelection *selection,R2CIReasoningInput *in)
{
    const R2CICoordinator *b=&s->recurrent.maintenance;
    assert(r2_ci_concept_selection_begin(b,s->work,s->queue,s->index,t->id,t->version,selection)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    while(selection->result==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(b,s->work,s->queue,s->index,selection,reader,src);
        assert(rc==R2_CI_CONCEPT_REFRESH_PROGRESS || rc==R2_CI_CONCEPT_REFRESH_COMPLETE);
    }
    assert(r2_ci_reasoning_input(b,s->work,s->queue,s->index,selection,reader,src,NULL,NULL,in)==1);
}
int main(void)
{
    sqlite3 *src=NULL;char dir[]="/tmp/r2-ci-cumulative-XXXXXX";assert(mkdtemp(dir));
    char work[256],queue[256],index[256];
    assert(snprintf(work,sizeof(work),"%s/work",dir)>0 && snprintf(queue,sizeof(queue),"%s/queue",dir)>0 &&
        snprintf(index,sizeof(index),"%s/index",dir)>0);
    assert(!sqlite3_open(":memory:",&src));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_sensory_journal(event_id INTEGER PRIMARY KEY,journal_kind TEXT,indexed_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_diary_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER,linked_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_reflection_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER);"
        "INSERT INTO r2_sensory_journal VALUES(3,'conversation','a');");
    for(int i=1;i<=5;i++) {
        char statement[512];
        assert(snprintf(statement,sizeof(statement),
            "INSERT INTO r2_log_events VALUES(%d,'a','a',%d,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
            "INSERT INTO r2_log_pending_conversations VALUES(%d,'reported preference %d','assistant interpretation');",i,i,i,i)>0);
        sql(src,statement);
    }
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t quotas[5]={2,2,2,2,2};R2CISchedulerRuntime s={0};
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
    R2CICoordinator *b=&s.recurrent.maintenance;
    R2CIRegistryOwner owner={0};
    assert(!r2_ci_registry_probe(s.index,R2_EVIDENCE_LIFE_LOG,reader,src,&owner));
    assert(!r2_ci_registry_probe(s.index,R2_EVIDENCE_SENSORY_INDEX,reader,src,&owner));
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1},z={g,R2_EVIDENCE_LIFE_LOG,2};
    int64_t candidate=0;
    assert(!r2_ci_candidate_create(s.index,&a,&z,"reported preference","fixture",reader,src,&candidate));
    for(int i=3;i<=5;i++) {
        R2EvidenceKey key={g,R2_EVIDENCE_LIFE_LOG,i};
        assert(!r2_ci_candidate_add(s.index,candidate,&key,1,reader,src));
    }
    R2EvidenceKey mirror={g,R2_EVIDENCE_SENSORY_INDEX,3};
    assert(!r2_ci_candidate_add(s.index,candidate,&mirror,1,reader,src));
    R2CIConceptReview review={0};assert(r2_ci_concept_review(s.index,candidate,&review)==1);
    R2CIThread t={0},saved={0};
    assert(r2_ci_concept_thread_begin(b,s.work,s.queue,s.index,&review,&t)==R2_CI_CONCEPT_OK);
    R2CIConceptSelection sel={0};R2CIReasoningInput in={0};R2CIReasoningDecision d={0};
    prepare(&s,src,&t,&sel,&in);
    assert(in.total==6 && in.cumulative.total==5 && !in.cumulative.done && in.count==3 && !in.adopt_allowed && !in.synthesis_available);
    assert(parse(&in,"{\"wait\":false,\"note\":\"premature synthesis\",\"classification\":null,\"synthesis\":{\"note\":\"not yet reviewed\"}}",&d)<0);
    assert(!parse(&in,"{\"wait\":false,\"note\":\"No explicit assessment yet.\",\"classification\":null}",&d));
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    assert(!scalar(s.work,"SELECT count(*) FROM ci_cumulative_session;"));
    prepare(&s,src,&t,&sel,&in);
    assert(in.cumulative.start==t.version+1 && !in.cumulative.done);
    assert(parse(&in,"{\"wait\":false,\"note\":\"invalid slot\",\"classification\":null,\"review\":[{\"slot\":4,\"kind\":\"support\",\"note\":\"not supplied\"}]}",&d)<0);
    assert(parse(&in,"{\"wait\":false,\"note\":\"duplicate\",\"classification\":null,\"review\":[{\"slot\":1,\"kind\":\"support\",\"note\":\"one\"},{\"slot\":1,\"kind\":\"uncertain\",\"note\":\"two\"}]}",&d)<0);
    assert(parse(&in,"{\"wait\":false,\"note\":\"mixed operation\",\"classification\":{\"slot\":1,\"polarity\":1,\"quote\":\"reported\"},\"review\":[{\"slot\":1,\"kind\":\"support\",\"note\":\"one\"}]}",&d)<0);
    assert(!parse(&in,"{\"wait\":false,\"note\":\"First group.\",\"classification\":null,\"review\":[{\"slot\":1,\"kind\":\"support\",\"note\":\"first interpretation\"},{\"slot\":2,\"kind\":\"irrelevant\",\"note\":\"second interpretation\"},{\"slot\":3,\"kind\":\"uncertain\",\"note\":\"third interpretation\"}]}",&d));
    int64_t start=in.cumulative.start;
    sql(s.work,"CREATE TRIGGER fail_assessment BEFORE INSERT ON ci_cumulative_assessment WHEN NEW.slot=2 BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR);
    assert(!scalar(s.work,"SELECT count(*) FROM ci_cumulative_session;") && !scalar(s.work,"SELECT count(*) FROM ci_cumulative_assessment;") &&
        scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;")==1);
    sql(s.work,"DROP TRIGGER fail_assessment;");
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    assert(scalar(s.work,"SELECT count(*) FROM ci_cumulative_assessment;")==3);
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
    b=&s.recurrent.maintenance;
    prepare(&s,src,&t,&sel,&in);
    assert(in.cumulative.start==start && in.cumulative.done==3 && in.cumulative.total==5 &&
        !in.cumulative.assessed[in.items[0].position] && !in.cumulative.assessed[in.items[1].position] &&
        in.cumulative.assessed[in.items[2].position]);
    assert(in.cumulative.recent_count==2 && strstr(in.json,"recent_cumulative_rationales") && !in.synthesis_available);
    assert(parse(&in,"{\"wait\":false,\"note\":\"already assessed\",\"classification\":null,\"review\":[{\"slot\":3,\"kind\":\"support\",\"note\":\"duplicate\"}]}",&d)<0);
    assert(!parse(&in,"{\"wait\":true,\"note\":\"Completed bounded assessment, not adoption.\",\"classification\":null,\"review\":[{\"slot\":1,\"kind\":\"contradict\",\"note\":\"fourth interpretation\"},{\"slot\":2,\"kind\":\"support\",\"note\":\"fifth interpretation\"}]}",&d));
    sql(s.work,"UPDATE ci_cumulative_assessment SET note='rewritten' WHERE kind=1;");
    assert(r2_ci_reasoning_input_current(b,s.work,s.queue,s.index,&sel,&in,reader,src)==0);
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_RETRY);
    sql(s.work,"UPDATE ci_cumulative_assessment SET note='first interpretation' WHERE kind=1;");
    R2CIReasoningDecision wrong=d;wrong.cumulative.inventory[0]^=1;
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&wrong,reader,src,&saved)==R2_CI_CONCEPT_RETRY);
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    prepare(&s,src,&t,&sel,&in);
    assert(in.cumulative.start==start && in.cumulative.done==5 && !in.adopt_allowed &&
        scalar(s.index,"SELECT count(*) FROM ci_candidate_evidence;")==4 &&
        !scalar(s.index,"SELECT count(*) FROM ci_knowledge_result;"));
    assert(in.synthesis_available && in.synthesis.start==start && !in.synthesis.after &&
        in.synthesis.count==2 && !in.synthesis.prior_receipt &&
        in.synthesis.page[0].key.id==1 && in.synthesis.page[1].key.id==2 &&
        strstr(in.json,"next_rationales"));
    assert(!parse(&in,"{\"wait\":false,\"note\":\"First synthesis page.\",\"classification\":null,\"synthesis\":{\"note\":\"Integrate support and irrelevant material.\"}}",&d));
    sql(s.work,"CREATE TRIGGER fail_synthesis BEFORE INSERT ON ci_cumulative_synthesis_source WHEN NEW.slot=2 BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR);
    assert(!scalar(s.work,"SELECT count(*) FROM ci_cumulative_synthesis;") &&
        !scalar(s.work,"SELECT count(*) FROM ci_cumulative_synthesis_source;"));
    sql(s.work,"DROP TRIGGER fail_synthesis;");
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
    b=&s.recurrent.maintenance;
    prepare(&s,src,&t,&sel,&in);
    assert(in.synthesis_available && in.synthesis.after==2 && in.synthesis.count==2 &&
        !strcmp(in.synthesis.prior_note,"Integrate support and irrelevant material.") &&
        in.synthesis.page[0].key.id==3 && in.synthesis.page[1].key.id==4);
    assert(!parse(&in,"{\"wait\":false,\"note\":\"Second synthesis page.\",\"classification\":null,\"synthesis\":{\"note\":\"Retain uncertainty and contradiction.\"}}",&d));
    wrong=d;wrong.synthesis.chain[0]^=1;
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&wrong,reader,src,&saved)==R2_CI_CONCEPT_RETRY);
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    prepare(&s,src,&t,&sel,&in);
    assert(in.synthesis_available && in.synthesis.after==4 && in.synthesis.count==1 && in.synthesis.page[0].key.id==5);
    assert(!parse(&in,"{\"wait\":true,\"note\":\"Completed interpretation.\",\"classification\":null,\"synthesis\":{\"note\":\"The assessments disagree, so the scope remains uncertain.\"}}",&d));
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    prepare(&s,src,&t,&sel,&in);
    assert(in.synthesis.start==start && in.synthesis.after==5 && !in.synthesis.count && !in.synthesis_available &&
        !in.adopt_allowed && scalar(s.work,"SELECT count(*) FROM ci_cumulative_synthesis;")==3 &&
        scalar(s.work,"SELECT count(*) FROM ci_cumulative_synthesis_source;")==5 &&
        !scalar(s.index,"SELECT count(*) FROM ci_knowledge_result;"));
    assert(parse(&in,"{\"wait\":true,\"note\":\"duplicate synthesis\",\"classification\":null,\"synthesis\":{\"note\":\"unseen page\"}}",&d)<0);
    sql(s.work,"UPDATE ci_cumulative_synthesis SET note='rewritten' WHERE from_count=0;");
    R2CISynthesisPlan invalid={0};
    assert(r2_ci_synthesis_plan(s.work,&sel,&in.cumulative,&invalid)==-1);
    sql(s.work,"UPDATE ci_cumulative_synthesis SET note='Integrate support and irrelevant material.' WHERE from_count=0;");
    assert(r2_ci_synthesis_plan(s.work,&sel,&in.cumulative,&invalid)==1 && r2_ci_synthesis_same(&invalid,&in.synthesis));
    /* Damaged restored values cannot alias the category of the original rationale. */
    sql(s.work,"BEGIN; PRAGMA ignore_check_constraints=ON; "
        "UPDATE ci_cumulative_assessment SET kind=4294967297 WHERE native_id=1 AND kind=1; "
        "PRAGMA ignore_check_constraints=OFF;");
    R2CICumulativeRationale invalid_rationale={0};
    R2CICumulativePlan invalid_coverage={0};
    assert(r2_ci_cumulative_plan_tx(s.work,&sel,&invalid_coverage)==-1);
    assert(r2_ci_synthesis_rationale_tx(s.work,&sel,&in.cumulative,0,&invalid_rationale)==-1);
    sql(s.work,"ROLLBACK;");
    /* A changed category with identical rationale text also invalidates
       the synthesis basis; prior pages cannot silently acquire new meaning. */
    sql(s.work,"UPDATE ci_cumulative_assessment SET kind=2 WHERE start_version=(SELECT min(start_version) FROM ci_cumulative_session) AND native_id=1;");
    R2CICumulativePlan changed={0};
    assert(r2_ci_cumulative_plan(s.work,&sel,&changed)==1 && !r2_ci_cumulative_same(&changed,&in.cumulative));
    assert(r2_ci_synthesis_plan(s.work,&sel,&changed,&invalid)==-1);
    sql(s.work,"UPDATE ci_cumulative_assessment SET kind=1 WHERE start_version=(SELECT min(start_version) FROM ci_cumulative_session) AND native_id=1;");
    assert(r2_ci_cumulative_plan(s.work,&sel,&changed)==1 && r2_ci_cumulative_same(&changed,&in.cumulative));
    assert(r2_ci_synthesis_plan(s.work,&sel,&changed,&invalid)==1 && r2_ci_synthesis_same(&invalid,&in.synthesis));
    r2_ci_reasoning_input_release(&in);
    /* Correct a mirror dependency without inventing a second native root. */
    sql(src,"UPDATE r2_sensory_journal SET indexed_utc='corrected' WHERE event_id=3;");
    prepare(&s,src,&t,&sel,&in);
    assert(in.cumulative.start==t.version+1 && !in.cumulative.done && in.cumulative.total==5 && !in.synthesis.start);
    assert(scalar(s.work,"SELECT count(*) FROM ci_cumulative_synthesis;")==3);
    assert(!parse(&in,"{\"wait\":false,\"note\":\"New basis after correction.\",\"classification\":null,\"review\":[{\"slot\":1,\"kind\":\"uncertain\",\"note\":\"new session\"}]}",&d));
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    assert(scalar(s.work,"SELECT count(*) FROM ci_cumulative_session;")==2 &&
        scalar(s.work,"SELECT count(*) FROM ci_cumulative_assessment;")==6);
    prepare(&s,src,&t,&sel,&in);
    assert(in.cumulative.done==1 && in.cumulative.total==5 && in.cumulative.start!=start);
    r2_ci_reasoning_input_release(&in);
    r2_ci_scheduler_close(&s);
    assert(!sqlite3_close(src) && !unlink(work) && !unlink(queue) && !unlink(index) && !rmdir(dir));
    puts("Native cumulative explicit assessment fixture passed.");return 0;
}
