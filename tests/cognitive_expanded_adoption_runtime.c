#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
#include "r2_ci_reasoning_model.h"
#include "r2_ci_formation_model.h"
#include "r2_ci_turn_context.h"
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
static R2CIAdoption adopted(sqlite3 *index,int64_t candidate)
{
    R2CIConceptReview review={0};R2CIAdoption result={0};
    sql(index,"BEGIN;");
    assert(r2_ci_concept_review_tx(index,candidate,&review)==1);
    assert(r2_ci_adoption_tx(index,&review,&result)>=0);
    sql(index,"COMMIT;");return result;
}
static void sweep_prefix(R2CISchedulerRuntime *s,sqlite3 *src,R2CIKnowledgeSweep *cursor,
    size_t count,int64_t *receipt,R2CIKnowledgeIntentState *state)
{
    for(size_t i=0;i<count;i++) {
        assert(r2_ci_knowledge_pending_step_sweep(&s->recurrent.maintenance,s->work,s->queue,s->index,
            0,reader,src,cursor,receipt,state)==1);
        assert(*state==R2_CI_KINTENT_PENDING && cursor->receipt==*receipt && cursor->next==i+1);
        assert(!scalar(s->index,"SELECT count(*) FROM ci_knowledge_result;"));
    }
}
int main(int argc,char **argv)
{
    int seed=argc==3 && !strcmp(argv[1],"--seed-prepared-cumulative");
    if(argc!=1 && !seed) return 2;
    sqlite3 *src=NULL;char temporary[]="/tmp/r2-ci-expanded-adoption-XXXXXX";
    const char *dir=seed?argv[2]:mkdtemp(temporary);
    assert(dir && dir[0]=='/');
    char work[4096],queue[4096],index[4096],native[4096];
    const char *names[]={"work","queue","index","native.db"};
    char *paths[]={work,queue,index,native};
    for(size_t i=0;i<4;i++) {
        int n=snprintf(paths[i],sizeof(work),"%s/%s",dir,names[i]);
        assert(n>0 && (size_t)n<sizeof(work));
        if(seed) assert(access(paths[i],F_OK)!=0);
    }
    assert(!sqlite3_open(seed?native:":memory:",&src));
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
    int64_t offer=0;
    assert(!r2_ci_formation_offer_add(s.queue,&b->queue,&b->target,&g,1,2,&offer));
    R2CIFormationInput formation={0};R2CIFormationDecision proposal={0};R2CIFormationResult formed={0};
    assert(r2_ci_scheduler_formation_next(&s,reader,src,&formation)==R2_CI_FORM_NEXT_INPUT);
    struct json_object *p=json_tokener_parse("{\"proposal\":{\"predicate\":\"reported preference\",\"scope\":\"reported preferences\",\"prior_quote\":\"preference 1\",\"current_quote\":\"preference 2\"}}");
    assert(p && !r2_ci_formation_parse(&formation,p,&proposal));json_object_put(p);
    assert(!r2_ci_scheduler_formation_accept(&s,&formation,&proposal,reader,src,&formed));
    int64_t candidate=formed.candidate;assert(candidate>0);
    R2CIRegistryOwner owner={0};
    assert(!r2_ci_registry_probe(s.index,R2_EVIDENCE_SENSORY_INDEX,reader,src,&owner));
    for(int i=3;i<=5;i++) {
        R2EvidenceKey key={g,R2_EVIDENCE_LIFE_LOG,i};
        assert(!r2_ci_candidate_add(s.index,candidate,&key,1,reader,src));
    }
    R2EvidenceKey mirror={g,R2_EVIDENCE_SENSORY_INDEX,3};
    assert(!r2_ci_candidate_add(s.index,candidate,&mirror,1,reader,src));
    R2CIConceptReview review={0};
    assert(r2_ci_concept_review(s.index,candidate,&review)==1 &&
        r2_ci_meta_learning_eligibility(&review.review)==R2_CI_LEARN_ELIGIBLE &&
        !review.comparison_pending && !review.comparison_older);
    R2CIThread t={0},saved={0};
    assert(r2_ci_concept_thread_begin(b,s.work,s.queue,s.index,&review,&t)==R2_CI_CONCEPT_OK);
    R2CIConceptSelection sel={0};R2CIReasoningInput in={0};R2CIReasoningDecision d={0};
    const char *choose="{\"wait\":true,\"note\":\"Accept this revisable scoped relation.\",\"classification\":null,\"knowledge\":{\"kind\":\"adopt_cumulative\"}}";
    prepare(&s,src,&t,&sel,&in);
    assert(in.total==6 && in.cumulative.total==5 && !in.adopt_allowed && !in.cumulative_adopt_allowed);
    assert(parse(&in,choose,&d)<0);
    assert(!parse(&in,"{\"wait\":false,\"note\":\"Initial assessment.\",\"classification\":null,\"review\":[{\"slot\":1,\"kind\":\"support\",\"note\":\"first root\"},{\"slot\":2,\"kind\":\"support\",\"note\":\"second root\"},{\"slot\":3,\"kind\":\"support\",\"note\":\"later root\"}]}",&d));
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    prepare(&s,src,&t,&sel,&in);
    assert(in.cumulative.done==3 && !in.cumulative_adopt_allowed);
    assert(!parse(&in,"{\"wait\":false,\"note\":\"Finish review.\",\"classification\":null,\"review\":[{\"slot\":1,\"kind\":\"support\",\"note\":\"additional root\"},{\"slot\":2,\"kind\":\"irrelevant\",\"note\":\"unrelated detail\"}]}",&d));
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    for(size_t i=0;i<3;i++) {
        prepare(&s,src,&t,&sel,&in);
        assert(in.synthesis_available && in.synthesis.after==i*2 && !in.cumulative_adopt_allowed);
        assert(parse(&in,choose,&d)<0);
        assert(!parse(&in,"{\"wait\":false,\"note\":\"Integrate the supplied rationale page.\",\"classification\":null,\"synthesis\":{\"note\":\"The relation is scoped to reported preferences; one observation is irrelevant.\"}}",&d));
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        t=saved;r2_ci_reasoning_input_release(&in);
    }
    prepare(&s,src,&t,&sel,&in);
    assert(!in.adopt_allowed && in.cumulative_adopt_allowed && !in.synthesis_available &&
        in.synthesis.after==5 && !scalar(s.index,"SELECT count(*) FROM ci_knowledge_result;"));
    assert(!parse(&in,choose,&d) && d.cumulative_adopt && d.knowledge.kind==R2_CI_KNOWLEDGE_ADOPT);
    R2CIReasoningDecision wrong=d;wrong.manifest_digest[0]^=1;
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&wrong,reader,src,&saved)==R2_CI_CONCEPT_RETRY);
    sql(s.work,"CREATE TRIGGER fail_manifest BEFORE INSERT ON ci_cumulative_manifest_page WHEN NEW.ordinal=2 BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR);
    assert(!scalar(s.work,"SELECT count(*) FROM ci_cumulative_manifest;") &&
        !scalar(s.work,"SELECT count(*) FROM ci_concept_knowledge_intent;") &&
        !scalar(s.work,"SELECT count(*) FROM ci_cumulative_manifest_identity;"));
    sql(s.work,"DROP TRIGGER fail_manifest;");
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    R2CIKnowledgeOperation operation={0};
    assert(r2_ci_knowledge_pending_read(s.work,&b->workspace,0,&operation)==1 &&
        operation.expanded.receipt==operation.receipt && operation.expanded.manifest.count==6 &&
        operation.expanded.manifest.roots==5 && operation.expanded.manifest.pages==3 &&
        !strcmp(operation.expanded.decision_note,"Accept this revisable scoped relation."));
    assert(scalar(s.work,"SELECT count(*) FROM ci_cumulative_manifest_identity;")==1);
    if(seed) {
        int64_t receipt_id=operation.receipt;
        r2_ci_scheduler_close(&s);
        assert(sqlite3_close(src)==SQLITE_OK);
        printf("%" PRId64 "\n",receipt_id);return 0;
    }
    /* Simulate the pre-identity format without altering its native or
       derived source data. Additive upgrade must recover the exact marker. */
    sql(s.work,"DROP TRIGGER ci_cumulative_manifest_identity_capture;"
        "DROP TABLE ci_cumulative_manifest_identity;");
    R2CIKnowledgeOperation legacy={0};
    assert(r2_ci_knowledge_pending_read(s.work,&b->workspace,0,&legacy)==1 &&
        !memcmp(legacy.expanded.digest,operation.expanded.digest,32));
    assert(!r2_ci_manifest_store_init(s.work) && !r2_ci_manifest_store_init(s.work));
    assert(scalar(s.work,"SELECT count(*) FROM ci_cumulative_manifest_identity;")==1);
    R2CIManifestOperation marker={0};unsigned char digest[32];int installed=0;
    sql(s.work,"BEGIN;");
    assert(r2_ci_manifest_identity_tx(s.work,&b->workspace,operation.receipt,&installed,digest)==1 &&
        installed && !memcmp(digest,operation.expanded.digest,32));
    assert(sqlite3_exec(s.work,"DELETE FROM ci_cumulative_manifest_identity;",NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    sql(s.work,"DELETE FROM ci_cumulative_manifest_page;DELETE FROM ci_cumulative_manifest_source;"
        "DELETE FROM ci_cumulative_manifest;");
    assert(r2_ci_knowledge_manifest_tx(s.work,&b->workspace,operation.receipt,&marker)==-1 && !marker.receipt);
    sql(s.work,"ROLLBACK;");
    assert(r2_ci_knowledge_pending_read(s.work,&b->workspace,0,&legacy)==1 &&
        !memcmp(legacy.expanded.digest,operation.expanded.digest,32));
    R2CIKnowledgeSweep cursor={0};int64_t receipt=0;R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    sweep_prefix(&s,src,&cursor,2,&receipt,&state);
    /* In-flight native freshness is disposable; the intent is durable. */
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
    b=&s.recurrent.maintenance;cursor=(R2CIKnowledgeSweep){0};
    sweep_prefix(&s,src,&cursor,5,&receipt,&state);
    sql(s.index,"CREATE TRIGGER fail_destination BEFORE INSERT ON ci_cumulative_manifest_page WHEN NEW.ordinal=2 BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_knowledge_pending_step_sweep(b,s.work,s.queue,s.index,0,reader,src,&cursor,&receipt,&state)==-1);
    assert(!cursor.receipt && !scalar(s.index,"SELECT count(*) FROM ci_knowledge_result;") &&
        !scalar(s.index,"SELECT count(*) FROM ci_cumulative_manifest;") &&
        !scalar(s.index,"SELECT count(*) FROM ci_cumulative_manifest_identity;"));
    sql(s.index,"DROP TRIGGER fail_destination;");
    sweep_prefix(&s,src,&cursor,5,&receipt,&state);
    sql(s.work,"CREATE TRIGGER fail_ack BEFORE UPDATE ON ci_concept_knowledge_intent BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_knowledge_pending_step_sweep(b,s.work,s.queue,s.index,0,reader,src,&cursor,&receipt,&state)==-1);
    R2CIAdoption current=adopted(s.index,candidate);
    assert(current.id>0 && current.state==R2_CI_ADOPTION_CURRENT &&
        scalar(s.index,"SELECT count(*) FROM ci_knowledge_result;")==1 &&
        scalar(s.index,"SELECT count(*) FROM ci_cumulative_manifest_source;")==6 &&
        scalar(s.index,"SELECT count(*) FROM ci_cumulative_manifest_page;")==3 &&
        scalar(s.index,"SELECT count(*) FROM ci_candidate_evidence;")==4 &&
        scalar(s.index,"SELECT count(*) FROM ci_cumulative_manifest_identity;")==1);
    /* The destination identity must not disappear with the payload. A
       historical/current result cannot be reinterpreted as direct. */
    sql(s.index,"BEGIN;");
    assert(r2_ci_manifest_identity_tx(s.index,&b->workspace,operation.receipt,&installed,digest)==1 &&
        !memcmp(digest,operation.expanded.digest,32));
    sql(s.index,"DELETE FROM ci_cumulative_manifest_page;DELETE FROM ci_cumulative_manifest_source;"
        "DELETE FROM ci_cumulative_manifest;");
    R2CIKnowledgeResult lost={0};R2CIConceptReview pinned={0};R2CIAdoption unavailable={0};
    assert(r2_ci_knowledge_result_read_tx(s.index,&operation,&lost)==-1 && !lost.id);
    assert(r2_ci_concept_review_tx(s.index,candidate,&pinned)==1 &&
        r2_ci_adoption_tx(s.index,&pinned,&unavailable)==-1);
    sql(s.index,"ROLLBACK;");
    assert(adopted(s.index,candidate).id==current.id);
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
    b=&s.recurrent.maintenance;sql(s.work,"DROP TRIGGER fail_ack;");
    assert(r2_ci_knowledge_pending_step_sweep(b,s.work,s.queue,s.index,0,reader,NULL,&cursor,&receipt,&state)==1 &&
        state==R2_CI_KINTENT_APPLIED && !cursor.receipt);
    assert(adopted(s.index,candidate).id==current.id);
    prepare(&s,src,&t,&sel,&in);
    assert(!in.cumulative_adopt_allowed && in.adoption.state==R2_CI_ADOPTION_CURRENT);
    assert(parse(&in,choose,&d)<0);r2_ci_reasoning_input_release(&in);
    /* A later correction to an older root must be visible to recall;
       the historical result still exactly replays. */
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='corrected preference 5' WHERE event_id=5;");
    R2CITurnConceptContext context={0};int64_t cue=1;
    assert(r2_ci_turn_concept_context(s.index,&b->target,&b->journal,&cue,1,reader,src,&context)==1 &&
        context.adoption.state==R2_CI_ADOPTION_RECONSIDER);
    R2EvidenceKey changed={g,R2_EVIDENCE_LIFE_LOG,5};R2CIRevision revision={0};
    assert(r2_ci_turn_refresh(s.index,&changed,reader,src,&revision)==R2_CI_TURN_OK);
    assert(adopted(s.index,candidate).state==R2_CI_ADOPTION_RECONSIDER);
    R2CIKnowledgeResult replay={0};sql(s.index,"BEGIN;");
    assert(r2_ci_knowledge_result_read_tx(s.index,&operation,&replay)==1 && replay.id==current.id);
    sql(s.index,"COMMIT;");
    /* The index does not need the original workspace to preserve and
       validate the historical knowledge receipt. */
    assert(!sqlite3_close(s.work));s.work=NULL;assert(!unlink(work));
    sql(s.index,"BEGIN;");
    assert(r2_ci_knowledge_result_read_tx(s.index,&operation,&replay)==1 && replay.id==current.id);
    sql(s.index,"COMMIT;");
    r2_ci_scheduler_close(&s);
    assert(!sqlite3_close(src) && !unlink(queue) && !unlink(index) && !rmdir(dir));
    puts("Native expanded knowledge adoption fixture passed.");return 0;
}
