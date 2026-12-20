#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
#include "r2_ci_formation_model.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static int yield_on_receipt_check(void *ctx){return --*(int *)ctx==0;}
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
typedef struct {sqlite3 *source,*index;int calls,replace_at;} JournalReplacement;
static int replacing_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    JournalReplacement *replacement=ctx;
    int rc=reader(replacement->source,owner,after,through,limit,out);
    if(++replacement->calls==replacement->replace_at) {
        assert(!rc && sqlite3_get_autocommit(replacement->index));
        sql(replacement->index,"UPDATE ci_change_meta SET token=randomblob(16) WHERE id=1;");
    }
    return rc;
}
static R2CIFormationProbeResult capacity_probe(const R2CIFormationOffer *offer,
    R2CISourceReader read,void *source,int (*yield)(void *),void *yield_ctx,void *budget)
{return r2_ci_formation_probe_context(offer,read,source,yield,yield_ctx,*(size_t *)budget);}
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
    int formation_writes=sqlite3_total_changes(s.queue),index_writes=sqlite3_total_changes(s.index);
    R2CIFormationOffer pending={0};
    assert(r2_ci_formation_offer_read_tx(s.queue,offer,0,&pending)==1);
    char *sized=r2_ci_formation_json_pair(&pending,"I like green apples",
        strlen("I like green apples"),"I prefer ripe fruit",strlen("I prefer ripe fruit"));
    assert(sized);size_t exact=strlen(sized),small=exact-1;free(sized);
    JournalReplacement probe_reads={src,s.index,0,0};
    /* An unchanged, context-deferred offer is visited fairly but never
       re-observed or made terminal, even in a fresh finite round. */
    for(int round=0;round<2;round++) {
        probe_reads.calls=0;
        assert(r2_ci_scheduler_formation_next_probed(&s,replacing_reader,&probe_reads,NULL,NULL,
            capacity_probe,&small,&in)==R2_CI_FORM_NEXT_CONTEXT_DEFERRED &&
            !in.offer.id && !in.receipts[0].observation && probe_reads.calls==2 &&
            s.formation_after==offer && s.formation_through==offer &&
            sqlite3_total_changes(s.queue)==formation_writes && sqlite3_total_changes(s.index)==index_writes &&
            scalar(s.queue,"SELECT state FROM ci_formation_offer;")==R2_CI_FORM_PENDING);
        assert(r2_ci_scheduler_formation_next_probed(&s,replacing_reader,&probe_reads,NULL,NULL,
            capacity_probe,&small,&in)==R2_CI_FORM_NEXT_IDLE && probe_reads.calls==2 &&
            !s.formation_after && !s.formation_through);
    }
    /* Same bytes become eligible when capacity grows; changed source
       bytes also become eligible at the earlier configuration. */
    assert(r2_ci_formation_probe_context(&pending,reader,src,NULL,NULL,exact)==R2_CI_FORM_PROBE_ALLOW);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='x' WHERE event_id=2;");
    assert(r2_ci_formation_probe_context(&pending,reader,src,NULL,NULL,small)==R2_CI_FORM_PROBE_ALLOW);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text=char(1)||char(2)||char(34)||char(92) WHERE event_id=2;");
    const char escaped_native[]={1,2,34,92,0};
    sized=r2_ci_formation_json_pair(&pending,"I like green apples",strlen("I like green apples"),
        escaped_native,sizeof(escaped_native)-1);
    assert(sized);size_t escaped_size=strlen(sized);free(sized);
    assert(r2_ci_formation_probe_context(&pending,reader,src,NULL,NULL,escaped_size-1)==R2_CI_FORM_PROBE_DEFER &&
        r2_ci_formation_probe_context(&pending,reader,src,NULL,NULL,escaped_size)==R2_CI_FORM_PROBE_ALLOW);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='I prefer ripe fruit' WHERE event_id=2;");
    probe_reads.calls=0;
    assert(r2_ci_formation_probe_context(&pending,replacing_reader,&probe_reads,NULL,NULL,
        R2_CI_FORMATION_JSON_UPPER)==R2_CI_FORM_PROBE_ALLOW && !probe_reads.calls);
    int probe_yield=5;
    assert(r2_ci_scheduler_formation_next_probed(&s,replacing_reader,&probe_reads,
        yield_on_receipt_check,&probe_yield,capacity_probe,&small,&in)==R2_CI_FORM_NEXT_YIELDED &&
        probe_reads.calls==1 && !s.formation_after && !s.formation_through && !in.offer.id &&
        sqlite3_total_changes(s.queue)==formation_writes && sqlite3_total_changes(s.index)==index_writes);
    for(int check=1;check<=2;check++) {
        int stop=check;
        assert(r2_ci_scheduler_formation_next_mode(&s,reader,src,yield_on_receipt_check,&stop,&in)==R2_CI_FORM_NEXT_YIELDED &&
            !in.offer.id && !s.formation_after && !s.formation_through &&
            sqlite3_total_changes(s.queue)==formation_writes && sqlite3_total_changes(s.index)==index_writes);
    }
    /* Native observations may already have committed when foreground
       work arrives between sources. They survive, but the incomplete
       request-local input and disposable receipt position do not. */
    for(int check=3;check<=5;check++) {
        int stop=check;
        assert(r2_ci_scheduler_formation_next_mode(&s,reader,src,yield_on_receipt_check,&stop,&in)==R2_CI_FORM_NEXT_YIELDED &&
            !in.offer.id && !in.lengths[0] && !in.lengths[1] && !s.formation_after && !s.formation_through &&
            sqlite3_total_changes(s.queue)==formation_writes &&
            scalar(s.queue,"SELECT state FROM ci_formation_offer;")==R2_CI_FORM_PENDING &&
            !scalar(s.index,"SELECT count(*) FROM ci_formation_result;"));
    }
    sql(s.index,"CREATE TEMP TABLE original_journal AS SELECT token FROM ci_change_meta;");
    for(int at=1;at<=3;at++) {
        int64_t observation=scalar(s.index,"SELECT observation FROM ci_source_revision WHERE owner=2 AND native_id=1;");
        JournalReplacement replacement={src,s.index,0,at};
        assert(r2_ci_scheduler_formation_next(&s,replacing_reader,&replacement,&in)==R2_CI_FORM_NEXT_ERROR &&
            replacement.calls==at && !in.offer.id && !in.lengths[0] &&
            scalar(s.index,"SELECT observation FROM ci_source_revision WHERE owner=2 AND native_id=1;")==
                observation+(at==3) &&
            scalar(s.queue,"SELECT state FROM ci_formation_offer;")==R2_CI_FORM_PENDING);
        sql(s.index,"UPDATE ci_change_meta SET token=(SELECT token FROM temp.original_journal);");
        assert(r2_ci_scheduler_formation_next(&s,reader,src,&in)==R2_CI_FORM_NEXT_IDLE);
    }
    assert(r2_ci_scheduler_formation_next(&s,reader,src,&in)==R2_CI_FORM_NEXT_INPUT && in.offer.id==offer);
    char *json=r2_ci_formation_json(&in);
    assert(json && strstr(json,"green apples") && strstr(json,"ripe fruit") && !strstr(json,"assistant speculation"));free(json);
    R2CIFormationInput escaped=in;
    for(size_t i=0;i<2;i++) {
        memset(escaped.user[i],1+i,R2_CI_FORMATION_TEXT_BYTES);
        escaped.user[i][R2_CI_FORMATION_TEXT_BYTES]=0;
        escaped.lengths[i]=R2_CI_FORMATION_TEXT_BYTES;
    }
    json=r2_ci_formation_json(&escaped);
    assert(json && strlen(json)>R2_CI_REASON_JSON_BYTES);
    struct json_object *encoded=json_tokener_parse(json);
    free(json);
    assert(encoded);
    const char *text_keys[]={"prior_user_text","current_user_text"};
    for(size_t i=0;i<2;i++) {
        struct json_object *value=NULL;
        assert(json_object_object_get_ex(encoded,text_keys[i],&value) &&
            json_object_is_type(value,json_type_string) &&
            (size_t)json_object_get_string_len(value)==escaped.lengths[i] &&
            !memcmp(json_object_get_string(value),escaped.user[i],escaped.lengths[i]));
    }
    json_object_put(encoded);
    assert(parse(&in,"{\"proposal\":{\"predicate\":\"fruit preference\",\"scope\":\"two utterances\",\"prior_quote\":\"assistant speculation\",\"current_quote\":\"ripe fruit\"}}",&d)<0);
    const char *proposal="{\"proposal\":{\"predicate\":\"fruit preference\",\"scope\":\"two utterances\",\"prior_quote\":\"green apples\",\"current_quote\":\"ripe fruit\"}}";
    assert(!parse(&in,proposal,&d) && d.propose && d.offset[0]==7);
    JournalReplacement return_read={src,s.index,0,6};
    assert(r2_ci_scheduler_formation_accept(&s,&in,&d,replacing_reader,&return_read,&result)==-1 &&
        return_read.calls==6 && !result.candidate && !scalar(s.index,"SELECT count(*) FROM ci_formation_result;") &&
        scalar(s.queue,"SELECT state FROM ci_formation_offer;")==R2_CI_FORM_PENDING);
    sql(s.index,"UPDATE ci_change_meta SET token=(SELECT token FROM temp.original_journal);");
    sql(s.index,"CREATE TEMP TRIGGER replace_result_journal AFTER INSERT ON main.ci_formation_result "
        "BEGIN UPDATE ci_change_meta SET token=randomblob(16) WHERE id=1; END;");
    assert(r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result)==-1 &&
        !result.candidate && !scalar(s.index,"SELECT count(*) FROM ci_formation_result;") &&
        !scalar(s.index,"SELECT count(*) FROM ci_candidate;") &&
        r2_ci_turn_gap_index_bound(s.index,b) &&
        scalar(s.queue,"SELECT state FROM ci_formation_offer;")==R2_CI_FORM_PENDING);
    sql(s.index,"DROP TRIGGER temp.replace_result_journal;");
    /* Equal native text cannot make a restored observation current. */
    sql(s.index,"CREATE TEMP TABLE saved_observation AS SELECT observation FROM ci_source_revision WHERE owner=2 AND native_id=1;"
        "UPDATE ci_source_revision SET observation=revision WHERE owner=2 AND native_id=1;");
    assert(in.receipts[0].observation>in.receipts[0].revision+1);
    assert(r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result)==1 &&
        !result.candidate && !scalar(s.index,"SELECT count(*) FROM ci_formation_result;") &&
        scalar(s.queue,"SELECT state FROM ci_formation_offer;")==R2_CI_FORM_PENDING);
    sql(s.index,"UPDATE ci_source_revision SET observation=(SELECT observation FROM temp.saved_observation) "
        "WHERE owner=2 AND native_id=1;");
    /* A candidate ID alone cannot certify the original receipt. */
    sql(s.index,"CREATE TEMP TRIGGER rewrite_origin AFTER INSERT ON main.ci_formation_result "
        "BEGIN UPDATE ci_formation_result SET prior_observation=prior_observation+1; END;");
    assert(r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result)==-1 &&
        !result.candidate && !scalar(s.index,"SELECT count(*) FROM ci_formation_result;") &&
        !scalar(s.index,"SELECT count(*) FROM ci_candidate;") &&
        scalar(s.queue,"SELECT state FROM ci_formation_offer;")==R2_CI_FORM_PENDING);
    sql(s.index,"DROP TRIGGER temp.rewrite_origin;");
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
    sql(s.queue,"CREATE TEMP TRIGGER replace_ack_queue AFTER UPDATE ON main.ci_formation_offer "
        "BEGIN UPDATE ci_queue_meta SET token=randomblob(16) WHERE id=1; END;");
    assert(r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result)==-1 && result.candidate>0);
    int64_t committed_candidate=result.candidate;
    assert(r2_ci_scheduler_binding_matches(&s) &&
        scalar(s.queue,"SELECT state FROM ci_formation_offer;")==R2_CI_FORM_PENDING &&
        scalar(s.index,"SELECT count(*) FROM ci_formation_result;")==1);
    sql(s.queue,"DROP TRIGGER temp.replace_ack_queue;");
    sql(s.queue,"CREATE TRIGGER fail_ack BEFORE UPDATE ON ci_formation_offer BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result)==-1 && result.candidate==committed_candidate);
    int64_t candidate=result.candidate;
    assert(scalar(s.index,"SELECT count(*) FROM ci_candidate;")==1 && !scalar(s.index,"SELECT count(*) FROM ci_candidate_evidence;"));
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open(&s,work,queue,index,q)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
    sql(s.queue,"DROP TRIGGER fail_ack;");
    size_t no_capacity=0;
    JournalReplacement replay_reads={src,s.index,0,0};
    assert(r2_ci_scheduler_formation_next_probed(&s,replacing_reader,&replay_reads,NULL,NULL,
        capacity_probe,&no_capacity,&in)==R2_CI_FORM_NEXT_PROGRESS && !replay_reads.calls);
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
    /* The new offer is beyond the captured round. */
    assert(r2_ci_scheduler_formation_next(&s,reader,NULL,&in)==R2_CI_FORM_NEXT_IDLE);
    assert(r2_ci_scheduler_formation_next(&s,reader,NULL,&in)==R2_CI_FORM_NEXT_PROGRESS);
    assert(r2_ci_formation_offer_read_tx(s.queue,second,0,&o)==1 && o.state==R2_CI_FORM_PENDING);
    assert(r2_ci_scheduler_formation_next(&s,reader,src,&in)==R2_CI_FORM_NEXT_IDLE);
    assert(r2_ci_scheduler_formation_next(&s,reader,src,&in)==R2_CI_FORM_NEXT_INPUT);
    assert(!parse(&in,"{\"proposal\":null}",&d) && !d.propose);
    assert(!r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result) && !result.candidate);
    assert(scalar(s.index,"SELECT count(*) FROM ci_candidate;")==1 && scalar(s.index,"SELECT count(*) FROM ci_formation_result;")==2);
    /* The null new proposal still supplies comparison material for the
       pre-existing concept, without classifying the utterance. */
    assert(scalar(s.index,"SELECT count(*) FROM ci_candidate_cue;")==1);
    assert(!scalar(s.index,"SELECT count(*) FROM ci_candidate_evidence;"));
    R2CIConceptReview linked={0};R2CIConceptSources inventory={0};
    assert(r2_ci_concept_sources(s.index,candidate,&inventory,&linked)==1 &&
        linked.comparisons==1 && inventory.count==3 && !inventory.classifications &&
        inventory.sources[2].key.id==3 && inventory.sources[2].roles==R2_CI_CONCEPT_COMPARISON);
    assert(!r2_ci_concept_same(&after,&linked));
    assert(r2_ci_recurrent_select_concept(&s.recurrent,s.work,s.queue,s.index,thread.id,thread.version)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    for(size_t i=0;i<inventory.count;i++) {
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(b,s.work,s.queue,s.index,&s.recurrent.selection,reader,src);
        assert(rc==(i+1==inventory.count?R2_CI_CONCEPT_REFRESH_COMPLETE:R2_CI_CONCEPT_REFRESH_PROGRESS));
    }
    R2CIReasoningInput reasoning={0};
    assert(r2_ci_reasoning_input(b,s.work,s.queue,s.index,&s.recurrent.selection,
        reader,src,NULL,NULL,&reasoning)==1 && reasoning.count==3 &&
        reasoning.items[0].receipt.key.id==3 && !strcmp(reasoning.items[0].text,"I am reading a book"));
    /* The supplied result is a fixture decision, not a real model run.
       Irrelevant comparison material need not become a classification. */
    struct json_object *decision=json_tokener_parse("{\"wait\":true,\"note\":\"The additional utterance does not establish a fruit preference.\",\"classification\":null}");
    R2CIReasoningDecision considered={0};assert(decision && !r2_ci_reasoning_parse(&reasoning,decision,&considered));
    json_object_put(decision);
    R2CIThread saved={0};
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&s.recurrent.selection,&considered,reader,src,&saved)==R2_CI_CONCEPT_OK);
    assert(saved.id==thread.id && saved.version==thread.version+1 && saved.state==R2_CI_THREAD_WAITING);
    assert(!scalar(s.index,"SELECT count(*) FROM ci_candidate_evidence;"));
    assert(scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning_source;")==3);
    r2_ci_reasoning_input_release(&reasoning);
    r2_ci_recurrent_release_concept(&s.recurrent);
    /* Fixture classifications test the revision policy, not whether a
       model's conclusion about these utterances is semantically true. */
    R2EvidenceKey extra={g,R2_EVIDENCE_LIFE_LOG,3};
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='I dislike green apples' WHERE event_id=3;");
    assert(r2_ci_turn_refresh(s.index,&extra,reader,src,&v)==R2_CI_TURN_OK);
    assert(!r2_ci_candidate_add(s.index,candidate,&extra,-1,reader,src));
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='I like green apples' WHERE event_id=3;");
    assert(r2_ci_turn_refresh(s.index,&extra,reader,src,&v)==R2_CI_TURN_OK);
    R2CIMetaReview meta={0};
    assert(r2_ci_meta_review(s.index,candidate,&meta)==1 && meta.evidence.stale==1 &&
        !meta.evidence.historical && !meta.evidence.supporting);
    assert(!r2_ci_candidate_add(s.index,candidate,&extra,1,reader,src));
    assert(r2_ci_meta_review(s.index,candidate,&meta)==1 && meta.evidence.records==2 &&
        meta.evidence.historical==1 && !meta.evidence.stale && meta.evidence.supporting==1 &&
        meta.evidence.later_supporting==1 && meta.origin.state==R2_CI_ORIGIN_CHANGED);
    assert(r2_ci_meta_learning_eligibility(&meta)==R2_CI_LEARN_UNRESOLVED);
    R2CICandidateReview legacy={0};
    assert(r2_ci_candidate_review(s.index,candidate,&legacy)==1 && legacy.stale==1 && !legacy.historical);
    assert(!r2_ci_candidate_add(s.index,candidate,&extra,-1,reader,src));
    assert(r2_ci_meta_review(s.index,candidate,&meta)==1 && meta.evidence.records==3 &&
        meta.evidence.historical==1 && meta.evidence.mixed==1 &&
        meta.state==R2_CI_META_DISPUTED && r2_ci_meta_learning_eligibility(&meta)==R2_CI_LEARN_DISPUTED);
    /* A synthetic policy boundary checks eligibility only, not adoption. */
    R2CIMetaReview policy={.subject=R2_CI_RESOLVED,.object=R2_CI_RESOLVED,
        .state=R2_CI_META_SUPPORT_ONLY,.origin={.state=R2_CI_ORIGIN_CURRENT},
        .evidence={.supporting=2}};
    assert(r2_ci_meta_learning_eligibility(&policy)==R2_CI_LEARN_INSUFFICIENT);
    policy.evidence.later_supporting=1;
    assert(r2_ci_meta_learning_eligibility(&policy)==R2_CI_LEARN_ELIGIBLE);
    policy.incomplete=1;
    assert(r2_ci_meta_learning_eligibility(&policy)==R2_CI_LEARN_UNRESOLVED);
    /* A malformed offer must not prevent a later valid offer, and an
       append during a round must wait for the next captured high-water. */
    int64_t bad=0,good=0,later=0;
    sql(src,"INSERT INTO r2_log_events VALUES(4,'a','a',4,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(4,'I read a second book','assistant speculation');");
    assert(!r2_ci_formation_offer_add(s.queue,&b->queue,&b->target,&g,1,3,&bad));
    assert(!r2_ci_formation_offer_add(s.queue,&b->queue,&b->target,&g,3,4,&good));
    assert(r2_ci_scheduler_formation_next(&s,reader,src,&in)==R2_CI_FORM_NEXT_IDLE);
    /* SQLite permits a REAL in this INTEGER affinity column; the native
       reader rejects it. The offer identity still remains selectable. */
    sql(s.queue,"UPDATE ci_formation_offer SET prior_id=1.5 WHERE id=(SELECT min(id) FROM ci_formation_offer WHERE state=1);");
    assert(r2_ci_scheduler_formation_next(&s,reader,src,&in)==R2_CI_FORM_NEXT_ERROR &&
        s.formation_after==bad && s.formation_through==good);
    assert(!r2_ci_formation_offer_add(s.queue,&b->queue,&b->target,&g,2,4,&later));
    assert(r2_ci_scheduler_formation_next(&s,reader,src,&in)==R2_CI_FORM_NEXT_INPUT && in.offer.id==good);
    assert(!parse(&in,"{\"proposal\":null}",&d));
    assert(!r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result));
    assert(r2_ci_scheduler_formation_next(&s,reader,src,&in)==R2_CI_FORM_NEXT_IDLE);
    sql(s.queue,"UPDATE ci_formation_offer SET prior_id=1 WHERE id=(SELECT min(id) FROM ci_formation_offer WHERE state=1);");
    R2CIFormationOffer later_offer={0};
    assert(r2_ci_formation_offer_read_tx(s.queue,later,0,&later_offer)==1);
    sized=r2_ci_formation_json_pair(&later_offer,"I prefer pears",strlen("I prefer pears"),
        "I read a second book",strlen("I read a second book"));
    assert(sized);size_t later_budget=strlen(sized);free(sized);
    /* A larger earlier offer cannot starve a later fitting pair. */
    int before_index=sqlite3_total_changes(s.index);
    assert(r2_ci_scheduler_formation_next_probed(&s,reader,src,NULL,NULL,
        capacity_probe,&later_budget,&in)==R2_CI_FORM_NEXT_CONTEXT_DEFERRED &&
        s.formation_after==bad && !in.offer.id && sqlite3_total_changes(s.index)==before_index);
    assert(r2_ci_scheduler_formation_next_probed(&s,reader,src,NULL,NULL,
        capacity_probe,&later_budget,&in)==R2_CI_FORM_NEXT_INPUT && in.offer.id==later);
    assert(!parse(&in,"{\"proposal\":null}",&d));
    assert(!r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result));
    assert(r2_ci_scheduler_formation_next_probed(&s,reader,src,NULL,NULL,
        capacity_probe,&later_budget,&in)==R2_CI_FORM_NEXT_IDLE);
    later_budget=R2_CI_FORMATION_JSON_UPPER;
    assert(r2_ci_scheduler_formation_next_probed(&s,reader,src,NULL,NULL,
        capacity_probe,&later_budget,&in)==R2_CI_FORM_NEXT_INPUT && in.offer.id==bad);
    assert(!parse(&in,"{\"proposal\":null}",&d));
    assert(!r2_ci_scheduler_formation_accept(&s,&in,&d,reader,src,&result));
    assert(scalar(s.queue,"SELECT count(*) FROM ci_formation_offer WHERE state=1;")==0);
    r2_ci_scheduler_close(&s);
    assert(!sqlite3_close(src) && !unlink(work) && !unlink(queue) && !unlink(index) && !rmdir(dir));
    puts("Native formation and original proposal provenance fixture passed.");return 0;
}
