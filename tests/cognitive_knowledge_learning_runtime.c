#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
#include "r2_ci_formation_model.h"
#include "r2_ci_reasoning_model.h"
#include "r2_ci_turn_context.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static int yield_on_receipt_check(void *ctx){return --*(int *)ctx==0;}
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
typedef struct {
    sqlite3 *source,*writer;
    const char *statement;
    R2EvidenceGeneration replacement;
    int fired;
} KnowledgeBindingRace;

static void replace_binding(sqlite3 *db,const char *statement,const R2EvidenceGeneration *token)
{
    sqlite3_stmt *st=NULL;
    assert(sqlite3_get_autocommit(db) &&
        sqlite3_prepare_v2(db,statement,-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_blob(st,1,token->bytes,16,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(db)==1 &&
        sqlite3_finalize(st)==SQLITE_OK);
}

static int binding_race_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    KnowledgeBindingRace *race=ctx;
    int n=reader(race->source,owner,after,through,limit,out);
    if(!n && !race->fired) {
        replace_binding(race->writer,race->statement,&race->replacement);
        race->fired=1;
    }
    return n;
}

static int parse(R2CIReasoningInput *in,const char *s,R2CIReasoningDecision *d)
{
    struct json_object *o=json_tokener_parse(s);assert(o);
    int rc=r2_ci_reasoning_parse(in,o,d);json_object_put(o);return rc;
}
static void select_input(R2CISchedulerRuntime *s,sqlite3 *src,const R2CIThread *t,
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
static R2CIAdoption adoption(sqlite3 *index,int64_t candidate)
{
    R2CIConceptReview review={0};R2CIAdoption result={0};
    sql(index,"BEGIN;");
    assert(r2_ci_concept_review_tx(index,candidate,&review)==1);
    assert(r2_ci_adoption_tx(index,&review,&result)>=0);
    sql(index,"COMMIT;");return result;
}

int main(int argc,char **argv)
{
    int seed=0;
    if(argc==3 && !strcmp(argv[1],"--seed-prepared-reaffirm")) seed=1;
    else if(argc==3 && !strcmp(argv[1],"--seed-prepared-adopt")) seed=2;
    else if(argc!=1) return 2;
    sqlite3 *src=NULL;char temporary[]="/tmp/r2-ci-knowledge-XXXXXX";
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
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(3,'a','a',3,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'I like apples','assistant speculation'),(2,'I prefer ripe fruit','assistant speculation'),(3,'I choose apples when shopping','assistant speculation');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t q[5]={2,2,2,2,2};R2CISchedulerRuntime s={0};
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK);
    assert(!r2_ci_scheduler_enable_reasoning(&s));
    R2CICoordinator *b=&s.recurrent.maintenance;
    int64_t offer=0;
    assert(!r2_ci_formation_offer_add(s.queue,&b->queue,&b->target,&g,1,2,&offer));
    R2CIFormationInput formation={0};R2CIFormationDecision proposal={0};R2CIFormationResult formed={0};
    assert(r2_ci_scheduler_formation_next(&s,reader,src,&formation)==R2_CI_FORM_NEXT_INPUT);
    struct json_object *p=json_tokener_parse("{\"proposal\":{\"predicate\":\"fruit preference\",\"scope\":\"reported preferences\",\"prior_quote\":\"like apples\",\"current_quote\":\"ripe fruit\"}}");
    assert(p && !r2_ci_formation_parse(&formation,p,&proposal));json_object_put(p);
    assert(!r2_ci_scheduler_formation_accept(&s,&formation,&proposal,reader,src,&formed));
    int64_t candidate=formed.candidate;assert(candidate>0);
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1},c={g,R2_EVIDENCE_LIFE_LOG,3},z={g,R2_EVIDENCE_LIFE_LOG,2};
    R2CIRevision rev={0};
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='I prefer fresh fruit' WHERE event_id=2;");
    assert(r2_ci_turn_refresh(s.index,&z,reader,src,&rev)==R2_CI_TURN_OK);
    assert(!r2_ci_candidate_add(s.index,candidate,&a,1,reader,src));
    assert(!r2_ci_candidate_add(s.index,candidate,&c,1,reader,src));
    R2CIConceptReview review={0};assert(r2_ci_concept_review(s.index,candidate,&review)==1);
    assert(review.review.origin.state==R2_CI_ORIGIN_CHANGED && !review.review.basis.id &&
        r2_ci_meta_learning_eligibility(&review.review)==R2_CI_LEARN_UNRESOLVED);
    R2CIThread thread={0},saved={0};
    assert(r2_ci_concept_thread_begin(b,s.work,s.queue,s.index,&review,&thread)==R2_CI_CONCEPT_OK);
    R2CIConceptSelection sel={0};R2CIReasoningInput in={0};R2CIReasoningDecision d={0};
    select_input(&s,src,&thread,&sel,&in);
    assert(in.count==3 && in.reaffirm_allowed && !in.adopt_allowed && !in.adoption.id);
    assert(parse(&in,"{\"wait\":false,\"note\":\"premature\",\"classification\":null,\"knowledge\":{\"kind\":\"adopt\"}}",&d)<0);
    char response[1024];
    assert(snprintf(response,sizeof(response),"{\"wait\":false,\"note\":\"Reaffirm the scoped proposal.\",\"classification\":null,\"knowledge\":{\"kind\":\"reaffirm\",\"subject\":{\"slot\":%zu,\"quote\":\"like apples\"},\"object\":{\"slot\":%zu,\"quote\":\"fresh fruit\"}}}",in.endpoint_slots[1],in.endpoint_slots[0])>0);
    assert(parse(&in,response,&d)<0);
    assert(snprintf(response,sizeof(response),"{\"wait\":false,\"note\":\"Reaffirm the scoped proposal.\",\"classification\":null,\"knowledge\":{\"kind\":\"reaffirm\",\"subject\":{\"slot\":%zu,\"quote\":\"like apples\"},\"object\":{\"slot\":%zu,\"quote\":\"fresh fruit\"}}}",in.endpoint_slots[0],in.endpoint_slots[1])>0);
    assert(!parse(&in,response,&d) && d.knowledge.kind==R2_CI_KNOWLEDGE_REAFFIRM && !d.polarity);
    sql(s.work,"CREATE TRIGGER fail_intent BEFORE INSERT ON ci_concept_knowledge_intent BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR);
    assert(!scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;"));
    sql(s.work,"DROP TRIGGER fail_intent;");
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    thread=saved;r2_ci_reasoning_input_release(&in);
    R2CIKnowledgeOperation pending={0};assert(r2_ci_knowledge_pending_read(s.work,&b->workspace,0,&pending)==1);
    if(seed==1) {
        int64_t receipt_id=pending.receipt;
        r2_ci_scheduler_close(&s);
        assert(sqlite3_close(src)==SQLITE_OK);
        printf("%" PRId64 "\n",receipt_id);return 0;
    }
    int64_t receipt=0;R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    R2CIKnowledgeOperation bounded={0};
    assert(r2_ci_knowledge_pending_read_range(s.work,&b->workspace,0,pending.receipt-1,&bounded)==0);
    assert(r2_ci_knowledge_pending_read_range(s.work,&b->workspace,pending.receipt-1,pending.receipt,&bounded)==1 &&
        bounded.receipt==pending.receipt);
    /* The native callback is outside the derived write transaction.
       Changing either destination token must block the observation itself;
       changing the queue token must block destination publication/ACK.
       Restore only the deliberately injected token, then use the same
       exact original pending operation in the existing failure/replay tests. */
    const char *binding_updates[]={
        "UPDATE main.ci_consolidation_meta SET token=?1 WHERE id=1;",
        "UPDATE main.ci_change_meta SET token=?1 WHERE id=1;",
        "UPDATE main.ci_queue_meta SET token=?1 WHERE id=1;"
    };
    const R2EvidenceGeneration *tokens[]={&b->target,&b->journal,&b->queue};
    for(size_t i=0;i<3;i++) {
        KnowledgeBindingRace race={.source=src,.writer=i==2?s.queue:s.index,
            .statement=binding_updates[i],.replacement=*tokens[i]};
        race.replacement.bytes[0]^=0xff;
        if(!r2_evidence_generation_valid(&race.replacement)) race.replacement.bytes[1]=1;
        int64_t before_owner=scalar(s.index,"SELECT observation FROM ci_owner_probe WHERE owner=2;");
        int64_t before_revision=scalar(s.index,"SELECT coalesce(sum(observation),0) FROM ci_source_revision;");
        int64_t native_writes=sqlite3_total_changes64(src);
        assert(r2_ci_knowledge_pending_step(b,s.work,s.queue,s.index,0,binding_race_reader,&race,&receipt,&state)==-1 &&
            race.fired && !receipt && state==R2_CI_KINTENT_PENDING &&
            sqlite3_get_autocommit(s.work) && sqlite3_get_autocommit(s.queue) && sqlite3_get_autocommit(s.index));
        assert(sqlite3_total_changes64(src)==native_writes &&
            !scalar(s.index,"SELECT count(*) FROM ci_knowledge_result;") &&
            !scalar(s.index,"SELECT count(*) FROM ci_basis_reaffirmation;"));
        if(i<2) assert(before_owner==scalar(s.index,"SELECT observation FROM ci_owner_probe WHERE owner=2;") &&
            before_revision==scalar(s.index,"SELECT coalesce(sum(observation),0) FROM ci_source_revision;"));
        replace_binding(race.writer,race.statement,tokens[i]);
        assert(r2_ci_knowledge_pending_read(s.work,&b->workspace,0,&bounded)==1 &&
            r2_ci_knowledge_operation_same(&pending,&bounded));
    }
    R2CISchedulerReport report={0};
    int knowledge_writes=sqlite3_total_changes(s.work),yield_index_writes=sqlite3_total_changes(s.index);
    for(int check=1;check<=2;check++) {
        int stop=check;
        assert(r2_ci_scheduler_knowledge_next_mode(&s,reader,src,yield_on_receipt_check,&stop,&report)==R2_CI_INTENT_YIELDED &&
            !report.intent_id && !s.knowledge_after && !s.knowledge_through &&
            sqlite3_total_changes(s.work)==knowledge_writes && sqlite3_total_changes(s.index)==yield_index_writes);
    }
    sql(s.index,"CREATE TRIGGER fail_result_source BEFORE INSERT ON ci_knowledge_result_source BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_scheduler_knowledge_next(&s,reader,src,&report)==-1 &&
        report.intent_id==pending.receipt && s.knowledge_after==pending.receipt);
    assert(!scalar(s.index,"SELECT count(*) FROM ci_basis_reaffirmation;") && !scalar(s.index,"SELECT count(*) FROM ci_knowledge_result;"));
    assert(r2_ci_scheduler_knowledge_next(&s,reader,src,&report)==0 && !s.knowledge_after && !s.knowledge_through);
    sql(s.index,"DROP TRIGGER fail_result_source;");
    sql(s.work,"CREATE TRIGGER fail_knowledge_ack BEFORE UPDATE ON ci_concept_knowledge_intent BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_scheduler_knowledge_next(&s,reader,src,&report)==-1 &&
        report.intent_id==pending.receipt && s.knowledge_after==pending.receipt);
    assert(scalar(s.index,"SELECT count(*) FROM ci_basis_reaffirmation;")==1 && scalar(s.index,"SELECT count(*) FROM ci_knowledge_result;")==1);
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
    b=&s.recurrent.maintenance;sql(s.work,"DROP TRIGGER fail_knowledge_ack;");
    assert(r2_ci_knowledge_pending_step(b,s.work,s.queue,s.index,0,reader,NULL,&receipt,&state)==1 && state==R2_CI_KINTENT_APPLIED);
    assert(scalar(s.index,"SELECT count(*) FROM ci_basis_reaffirmation;")==1 && scalar(s.index,"SELECT count(*) FROM ci_formation_result;")==1);
    assert(r2_ci_concept_review(s.index,candidate,&review)==1 && review.review.origin.state==R2_CI_ORIGIN_CHANGED &&
        review.review.basis.id>0 && r2_ci_meta_basis_state(&review.review)==R2_CI_ORIGIN_CURRENT &&
        r2_ci_meta_learning_eligibility(&review.review)==R2_CI_LEARN_ELIGIBLE);
    select_input(&s,src,&thread,&sel,&in);
    assert(in.adopt_allowed && !in.reaffirm_allowed && in.count==3);
    assert(!parse(&in,"{\"wait\":true,\"note\":\"Adopt a revisable reported preference relation.\",\"classification\":null,\"knowledge\":{\"kind\":\"adopt\"}}",&d));
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    thread=saved;r2_ci_reasoning_input_release(&in);
    assert(r2_ci_knowledge_pending_read(s.work,&b->workspace,0,&pending)==1 && pending.decision.kind==R2_CI_KNOWLEDGE_ADOPT);
    if(seed==2) {
        int64_t receipt_id=pending.receipt;
        r2_ci_scheduler_close(&s);
        assert(sqlite3_close(src)==SQLITE_OK);
        printf("%" PRId64 "\n",receipt_id);return 0;
    }
    assert(r2_ci_knowledge_pending_step(b,s.work,s.queue,s.index,0,reader,src,&receipt,&state)==1 && state==R2_CI_KINTENT_APPLIED);
    R2CIAdoption learned=adoption(s.index,candidate);
    assert(learned.id>0 && learned.state==R2_CI_ADOPTION_CURRENT);
    assert(scalar(s.index,"SELECT count(*) FROM ci_candidate_evidence;")==2 &&
        scalar(s.index,"SELECT count(*) FROM ci_knowledge_result_source;")==6);
    R2CITurnConceptContext context={0};
    int64_t cue=1;
    assert(r2_ci_turn_concept_context(s.index,&b->target,&b->journal,&cue,1,reader,src,&context)==1 &&
        context.verified==3 && context.adoption.state==R2_CI_ADOPTION_CURRENT);
    cue=2;
    assert(r2_ci_turn_concept_context(s.index,&b->target,&b->journal,&cue,1,reader,src,&context)==1 &&
        context.adoption.id==learned.id && !strcmp(context.predicate,"fruit preference"));
    /* The current owner has a valid adopted relation for this numeric
       ID. A cue selected in a different generation must not alias it. */
    R2EvidenceGeneration other=g,unknown={0};
    other.bytes[0]^=0xff;
    if(!r2_evidence_generation_valid(&other)) other.bytes[1]=1;
    assert(r2_ci_turn_concept_context_scoped(s.index,&b->target,&b->journal,&other,&cue,1,reader,src,&context)==0 &&
        !context.adoption.id && !context.cue.id);
    assert(r2_ci_turn_concept_context_scoped(s.index,&b->target,&b->journal,&unknown,&cue,1,reader,src,&context)==-1 &&
        !context.adoption.id);
    assert(r2_ci_turn_concept_context_scoped(s.index,&b->target,&b->journal,&g,&cue,1,reader,src,&context)==1 &&
        context.adoption.id==learned.id && context.verified==context.sources);
    select_input(&s,src,&thread,&sel,&in);
    assert(!in.adopt_allowed && in.adoption.state==R2_CI_ADOPTION_CURRENT);
    assert(parse(&in,"{\"wait\":true,\"note\":\"duplicate\",\"classification\":null,\"knowledge\":{\"kind\":\"adopt\"}}",&d)<0);
    r2_ci_reasoning_input_release(&in);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='I no longer choose apples' WHERE event_id=3;");
    assert(r2_ci_turn_concept_context(s.index,&b->target,&b->journal,&cue,1,reader,src,&context)==1 &&
        context.verified<context.sources && context.adoption.state==R2_CI_ADOPTION_RECONSIDER);
    assert(r2_ci_turn_refresh(s.index,&c,reader,src,&rev)==R2_CI_TURN_OK);
    assert(adoption(s.index,candidate).state==R2_CI_ADOPTION_RECONSIDER);
    assert(!r2_ci_candidate_add(s.index,candidate,&c,-1,reader,src));
    assert(adoption(s.index,candidate).state==R2_CI_ADOPTION_DISPUTED);
    R2CIKnowledgeResult replay={0};
    sql(s.index,"BEGIN;");
    assert(r2_ci_knowledge_result_read_tx(s.index,&pending,&replay)==1 && replay.id==learned.id);
    sql(s.index,"COMMIT;");
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='I changed my mind' WHERE event_id=2;");
    assert(r2_ci_turn_refresh(s.index,&z,reader,src,&rev)==R2_CI_TURN_OK);
    assert(r2_ci_concept_review(s.index,candidate,&review)==1 && review.review.basis.state==R2_CI_ORIGIN_CHANGED &&
        review.review.origin.state==R2_CI_ORIGIN_CHANGED && scalar(s.index,"SELECT count(*) FROM ci_basis_reaffirmation;")==1);
    assert(scalar(s.index,"SELECT count(*) FROM ci_knowledge_result;")==2 &&
        scalar(s.index,"SELECT count(*) FROM ci_candidate_evidence;")==3);
    /* A wide earlier relation must not hide a small later candidate
       which matches the same actual remembered conversation. Use the
       ordinary candidate and source-owner APIs rather than fake rows. */
    for(int i=4;i<=9;i++) {
        char *append=sqlite3_mprintf(
            "INSERT INTO r2_log_events VALUES(%d,'a','a',%d,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
            "INSERT INTO r2_log_pending_conversations VALUES(%d,'another report','assistant interpretation');",i,i,i);
        assert(append);sql(src,append);sqlite3_free(append);
        R2EvidenceKey key={g,R2_EVIDENCE_LIFE_LOG,i};
        assert(!r2_ci_candidate_add(s.index,candidate,&key,1,reader,src));
    }
    R2CIConceptSources wide={0};assert(r2_ci_concept_sources(s.index,candidate,&wide,&review)==1 &&
        wide.count>R2_CI_CONTEXT_SOURCES);
    R2EvidenceKey fourth={g,R2_EVIDENCE_LIFE_LOG,4};
    int64_t later=0;
    assert(!r2_ci_candidate_create(s.index,&a,&fourth,"another scoped relation","fixture",
        reader,src,&later) && later>candidate);
    int index_writes=sqlite3_total_changes(s.index),source_writes=sqlite3_total_changes(src);
    cue=1;
    assert(r2_ci_turn_concept_context(s.index,&b->target,&b->journal,&cue,1,reader,src,&context)==1 &&
        context.review.candidate==later && context.cue.id==1 && context.sources==2 && context.verified==2);
    assert(sqlite3_total_changes(s.index)==index_writes && sqlite3_total_changes(src)==source_writes);
    int64_t selected_cues[2]={1,4};
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='corrected first report' WHERE event_id=1;");
    assert(r2_ci_turn_concept_context(s.index,&b->target,&b->journal,selected_cues,2,reader,src,&context)==1 &&
        context.review.candidate==later && context.cue.id==4 && context.verified==1 && context.sources==2 &&
        context.review.review.incomplete);
    assert(sqlite3_total_changes(s.index)==index_writes);
    /* Pin the actual selected bytes, then let both the native record and
       observed registry advance in the same generation. Matching the
       latest revision is not enough to authenticate the earlier cue. */
    R2EvidenceScopedPage captured={0};
    R2CITurnCueReceipt original={.key=fourth};
    assert(reader(src,R2_EVIDENCE_LIFE_LOG,3,4,1,&captured)==0 && captured.page.count==1 &&
        !r2_ci_digest_record(&fourth,captured.page.records,original.digest));
    r2_evidence_scoped_release(&captured);
    cue=4;
    assert(r2_ci_turn_concept_context_observed(s.index,&b->target,&b->journal,&g,&cue,1,&original,reader,src,&context)==1 &&
        context.review.candidate==later && context.cue.id==4);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='corrected fourth report' WHERE event_id=4;");
    assert(r2_ci_turn_refresh(s.index,&fourth,reader,src,&rev)==R2_CI_TURN_OK &&
        memcmp(original.digest,rev.digest,sizeof(original.digest)));
    assert(r2_ci_turn_concept_context_scoped(s.index,&b->target,&b->journal,&g,&cue,1,reader,src,&context)==1 &&
        context.cue.id==4);
    index_writes=sqlite3_total_changes(s.index);
    source_writes=sqlite3_total_changes(src);
    assert(r2_ci_turn_concept_context_observed(s.index,&b->target,&b->journal,&g,&cue,1,&original,reader,src,&context)==0 &&
        !context.cue.id && !context.adoption.id);
    R2CITurnCueReceipt newer={.key=fourth};
    assert(reader(src,R2_EVIDENCE_LIFE_LOG,3,4,1,&captured)==0 && captured.page.count==1 &&
        !r2_ci_digest_record(&fourth,captured.page.records,newer.digest));
    r2_evidence_scoped_release(&captured);
    assert(r2_ci_turn_concept_context_observed(s.index,&b->target,&b->journal,&g,&cue,1,&newer,reader,src,&context)==1 &&
        context.cue.id==4 && context.review.candidate==later);
    assert(sqlite3_total_changes(s.index)==index_writes && sqlite3_total_changes(src)==source_writes);
    r2_ci_scheduler_close(&s);
    assert(!sqlite3_close(src) && !unlink(work) && !unlink(queue) && !unlink(index) && !rmdir(dir));
    puts("Native explicit knowledge adoption and reaffirmation fixture passed.");return 0;
}
