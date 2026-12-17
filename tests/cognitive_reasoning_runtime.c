#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
#include "r2_ci_reasoning_model.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
typedef struct {
    sqlite3 *source,*index;
    R2EvidenceGeneration replacement;
    int fired;
} ReasonBindingRace;

static void replace_journal(sqlite3 *index,const R2EvidenceGeneration *token)
{
    sqlite3_stmt *st=NULL;
    assert(sqlite3_get_autocommit(index) &&
        sqlite3_prepare_v2(index,"UPDATE main.ci_change_meta SET token=?1 WHERE id=1;",-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_blob(st,1,token->bytes,16,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(index)==1 &&
        sqlite3_finalize(st)==SQLITE_OK);
}

static int journal_race_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    ReasonBindingRace *race=ctx;
    int n=reader(race->source,owner,after,through,limit,out);
    if(!n && !race->fired) {
        replace_journal(race->index,&race->replacement);
        race->fired=1;
    }
    return n;
}

static int parse(R2CIReasoningInput *in,const char *s,R2CIReasoningDecision *d)
{
    struct json_object *o=json_tokener_parse(s);assert(o);
    int rc=r2_ci_reasoning_parse(in,o,d);json_object_put(o);return rc;
}
static int yield_after_first_source(void *ctx){return --*(int *)ctx==0;}
static void select_thread(R2CICoordinator *b,sqlite3 *w,sqlite3 *q,sqlite3 *idx,sqlite3 *src,
    const R2CIThread *t,R2CIConceptSelection *s,R2CIReasoningInput *in)
{
    assert(r2_ci_concept_selection_begin(b,w,q,idx,t->id,t->version,s)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    while(s->result==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(b,w,q,idx,s,reader,src);
        assert(rc==R2_CI_CONCEPT_REFRESH_PROGRESS || rc==R2_CI_CONCEPT_REFRESH_COMPLETE);
    }
    assert(s->result==R2_CI_CONCEPT_REFRESH_COMPLETE);
    int remaining=2;
    int work_writes=sqlite3_total_changes(w);
    int64_t evidence=scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;");
    assert(r2_ci_reasoning_input(b,w,q,idx,s,reader,src,yield_after_first_source,&remaining,in)==R2_CI_REASON_YIELDED);
    assert(!remaining && !in->thread && !in->count && !in->json &&
        sqlite3_total_changes(w)==work_writes &&
        scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;")==evidence &&
        r2_ci_concept_selection_current(b,w,q,idx,s)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    assert(r2_ci_reasoning_input(b,w,q,idx,s,reader,src,NULL,NULL,in)==1 && in->count==2);
}
/* Create a genuine pending classification through the native proposal,
 * concept selection and reasoning receipt path. No direct status insert. */
static int64_t pending_fixture(R2CIRecurrent *r,sqlite3 *work,sqlite3 *queue,sqlite3 *idx,
    sqlite3 *src,const R2EvidenceKey *a,const R2EvidenceKey *b,const char *predicate)
{
    int64_t candidate=0;
    assert(!r2_ci_candidate_create(idx,a,b,predicate,"round isolation",reader,src,&candidate));
    R2CIConceptReview v={0};R2CIThread t={0},saved={0};
    assert(r2_ci_concept_review(idx,candidate,&v)==1);
    assert(r2_ci_concept_thread_begin(&r->maintenance,work,queue,idx,&v,&t)==R2_CI_CONCEPT_OK);
    R2CIConceptSelection s={0};R2CIReasoningInput in={0};R2CIReasoningDecision d={0};
    select_thread(&r->maintenance,work,queue,idx,src,&t,&s,&in);
    size_t slot=0;
    for(size_t i=0;i<in.count;i++) if(strstr(in.json,"different apples")) {
        /* Selection normally offers the directed subject first. Use
           the actual parsed slot instead of assuming an ordering. */
        char response[256];
        assert(snprintf(response,sizeof(response),"{\"wait\":true,\"note\":\"round fixture\",\"classification\":{\"slot\":%zu,\"polarity\":1,\"quote\":\"different apples\"}}",i+1)>0);
        if(!parse(&in,response,&d)) {slot=i+1;break;}
    }
    assert(slot && d.source.key.id==a->id);
    assert(r2_ci_reasoning_save(&r->maintenance,work,queue,idx,&s,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    r2_ci_reasoning_input_release(&in);
    int64_t id=scalar(work,"SELECT max(id) FROM ci_concept_reasoning;");
    R2CIReasoningReceipt receipt={0};
    assert(r2_ci_reasoning_pending_read_range(work,id-1,id,&receipt)==1 && receipt.id==id);
    assert(r2_ci_reasoning_pending_read_range(work,id-1,id-1,&receipt)==0);
    return id;
}

static void pending_rounds(R2CIRecurrent *r,sqlite3 *work,sqlite3 *queue,sqlite3 *idx,
    sqlite3 *src,const R2EvidenceKey *a,const R2EvidenceKey *b)
{
    int64_t first=pending_fixture(r,work,queue,idx,src,a,b,"round first");
    int64_t second=pending_fixture(r,work,queue,idx,src,a,b,"round second");
    assert(second>first);
    R2CISchedulerRuntime s={.work=work,.queue=queue,.index=idx,.recurrent=*r};
    R2CISchedulerReport out={0};
    int work_writes=sqlite3_total_changes(work),index_writes=sqlite3_total_changes(idx);
    for(int check=1;check<=2;check++) {
        int stop=check;
        assert(r2_ci_scheduler_classification_next_mode(&s,reader,src,yield_after_first_source,&stop,&out)==R2_CI_INTENT_YIELDED &&
            !out.intent_id && !s.pending_after && !s.pending_through &&
            sqlite3_total_changes(work)==work_writes && sqlite3_total_changes(idx)==index_writes);
    }
    /* Malformed payload is still a real pending identity. It fails
       validation without starving the next intact operation. */
    sql(work,"UPDATE ci_concept_reasoning SET note=zeroblob(1) WHERE id=(SELECT min(id) FROM ci_concept_reasoning WHERE status=1);");
    assert(r2_ci_scheduler_classification_next(&s,reader,src,&out)==-1 &&
        out.intent_id==first && s.pending_after==first && s.pending_through==second);
    int64_t third=pending_fixture(r,work,queue,idx,src,a,b,"round third");
    assert(third>second);
    assert(r2_ci_scheduler_classification_next(&s,reader,src,&out)==1 &&
        out.intent_id==second && out.intent_state==R2_CI_REASON_APPLIED);
    assert(r2_ci_scheduler_classification_next(&s,reader,src,&out)==0 && !s.pending_after && !s.pending_through);
    assert(scalar(work,"SELECT count(*) FROM ci_concept_reasoning WHERE status=1;")==2);
    sql(work,"UPDATE ci_concept_reasoning SET note='round fixture' WHERE id=(SELECT min(id) FROM ci_concept_reasoning WHERE status=1);"
        "CREATE TRIGGER block_round_ack BEFORE UPDATE OF status ON ci_concept_reasoning WHEN OLD.id="
        "(SELECT min(id) FROM ci_concept_reasoning WHERE status=1) BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_scheduler_classification_next(&s,reader,src,&out)==-1 && out.intent_id==first);
    /* The destination commit exists; later work proceeds while the
       original acknowledgement remains pending. */
    assert(r2_ci_scheduler_classification_next(&s,reader,src,&out)==1 &&
        out.intent_id==third && out.intent_state==R2_CI_REASON_APPLIED);
    assert(r2_ci_scheduler_classification_next(&s,reader,src,&out)==0);
    sql(work,"DROP TRIGGER block_round_ack;");
    int64_t before=scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;");
    assert(r2_ci_scheduler_classification_next(&s,reader,NULL,&out)==1 &&
        out.intent_id==first && out.intent_state==R2_CI_REASON_APPLIED);
    assert(scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;")==before &&
        !scalar(work,"SELECT count(*) FROM ci_concept_reasoning WHERE status=1;"));
}

int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*queue=NULL,*work=NULL;
    char dir[]="/tmp/r2-ci-reasoning-XXXXXX";assert(mkdtemp(dir));
    char path[256],ip[256],qp[256];
    assert(snprintf(path,sizeof(path),"%s/work",dir)>0);
    assert(snprintf(ip,sizeof(ip),"%s/index",dir)>0);
    assert(snprintf(qp,sizeof(qp),"%s/queue",dir)>0);
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(ip,&idx) &&
        !sqlite3_open(qp,&queue) && !sqlite3_open(path,&work));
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
    in.base.thread_digest[0]^=1;
    assert(r2_ci_reasoning_input_current(&r.maintenance,work,queue,idx,&s,&in,reader,src)==0);
    in.base.thread_digest[0]^=1;
    d.base.checkpoint.digest[0]^=1;
    assert(r2_ci_reasoning_save(&r.maintenance,work,queue,idx,&s,&d,reader,src,&next)==R2_CI_CONCEPT_RETRY &&
        !next.id && !scalar(work,"SELECT count(*) FROM ci_concept_reasoning;"));
    d.base.checkpoint.digest[0]^=1;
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
    assert(!sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx));
    work=queue=idx=NULL;
    assert(!sqlite3_open(path,&work) && !sqlite3_open(qp,&queue) && !sqlite3_open(ip,&idx));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quota)==R2_CI_PREPARE_OK);
    sql(work,"CREATE TRIGGER block_ack BEFORE UPDATE ON ci_concept_reasoning BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_reasoning_pending_step(&r.maintenance,work,queue,idx,0,reader,src,&receipt)==-1);
    assert(scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;")==1 && scalar(work,"SELECT status FROM ci_concept_reasoning;")==R2_CI_REASON_PENDING);
    sql(work,"DROP TRIGGER block_ack;");
    /* Restart all three durable owners at the committed classification,
       before source acknowledgement. No destination row may be replayed. */
    assert(sqlite3_get_autocommit(work) && sqlite3_get_autocommit(queue) && sqlite3_get_autocommit(idx));
    assert(!sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx));
    work=queue=idx=NULL;
    assert(!sqlite3_open(path,&work) && !sqlite3_open(qp,&queue) && !sqlite3_open(ip,&idx));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quota)==R2_CI_PREPARE_OK);
    assert(scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;")==1 && scalar(work,"SELECT status FROM ci_concept_reasoning;")==R2_CI_REASON_PENDING);
    /* The destination already committed. An acknowledgement must not
       rewrite the exact historical decision or any supplied premise. */
    R2CIReasoningReceipt original={0},restored={0};
    assert(r2_ci_reasoning_pending_read(work,0,&original)==1);
    const char *ack_faults[]={
        "UPDATE ci_concept_reasoning SET status=3 WHERE id=new.id;",
        "UPDATE ci_concept_reasoning SET note='changed note' WHERE id=new.id;",
        "UPDATE ci_concept_reasoning SET quote_offset=quote_offset+1 WHERE id=new.id;",
        "UPDATE ci_concept_reasoning_source SET observation=observation+1 WHERE receipt=new.id AND slot=2;",
        "UPDATE ci_concept_reasoning_source SET digest=randomblob(32) WHERE receipt=new.id AND slot=2;"
    };
    for(size_t i=0;i<sizeof(ack_faults)/sizeof(ack_faults[0]);i++) {
        char *trigger=sqlite3_mprintf("CREATE TEMP TRIGGER distort_reason_ack AFTER UPDATE OF status ON main.ci_concept_reasoning BEGIN %s END;",ack_faults[i]);
        assert(trigger);sql(work,trigger);sqlite3_free(trigger);
        int64_t index_writes=sqlite3_total_changes64(idx);
        assert(r2_ci_reasoning_pending_step(&r.maintenance,work,queue,idx,0,reader,NULL,&receipt)==-1 &&
            sqlite3_get_autocommit(work) && sqlite3_total_changes64(idx)==index_writes);
        sql(work,"DROP TRIGGER temp.distort_reason_ack;");
        assert(r2_ci_reasoning_pending_read(work,0,&restored)==1 &&
            r2_ci_reasoning_receipt_same(&original,&restored) &&
            scalar(work,"SELECT status FROM ci_concept_reasoning;")==R2_CI_REASON_PENDING);
    }
    /* A changed valid receipt after the delivery read is not the
       original decision; the older caller cannot acknowledge it. */
    sql(work,"UPDATE ci_concept_reasoning SET note='changed between transactions';");
    assert(r2_ci_reasoning_ack(work,&original,R2_CI_REASON_APPLIED)==-1 &&
        sqlite3_get_autocommit(work) && scalar(work,"SELECT status FROM ci_concept_reasoning;")==R2_CI_REASON_PENDING);
    sql(work,"UPDATE ci_concept_reasoning SET note='tentative comparison';");
    assert(r2_ci_reasoning_pending_read(work,0,&restored)==1 && r2_ci_reasoning_receipt_same(&original,&restored));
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
    /* A classification may not commit if a destination write changes
       an unclassified premise or either destination binding token.
       The fresh native reads themselves may advance observations;
       the failed publication must preserve content revisions. */
    R2CIReasoningReceipt pinned={0};
    assert(r2_ci_reasoning_pending_read(work,0,&pinned)==1 &&
        pinned.decision.source.key.id==2 && pinned.decision.considered_count==2);
    ReasonBindingRace journal_race={.source=src,.index=idx,.replacement=r.maintenance.journal};
    journal_race.replacement.bytes[0]^=0xff;
    if(!r2_evidence_generation_valid(&journal_race.replacement)) journal_race.replacement.bytes[1]=1;
    int64_t before_owner=scalar(idx,"SELECT observation FROM ci_owner_probe WHERE owner=2;");
    int64_t before_revision=scalar(idx,"SELECT coalesce(sum(observation),0) FROM ci_source_revision;");
    assert(r2_ci_reasoning_pending_step(&r.maintenance,work,queue,idx,0,journal_race_reader,&journal_race,&receipt)==-1 &&
        journal_race.fired && !receipt.id && sqlite3_get_autocommit(idx) && sqlite3_get_autocommit(work));
    assert(before_owner==scalar(idx,"SELECT observation FROM ci_owner_probe WHERE owner=2;") &&
        before_revision==scalar(idx,"SELECT coalesce(sum(observation),0) FROM ci_source_revision;") &&
        scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;")==1);
    replace_journal(idx,&r.maintenance.journal);
    assert(r2_ci_reasoning_pending_read(work,0,&receipt)==1 &&
        r2_ci_reasoning_receipt_same(&pinned,&receipt));
    const char *destination_faults[]={
        "UPDATE ci_source_revision SET observation=observation+1,revision=revision+1,digest=randomblob(32) WHERE owner=2 AND native_id=1;",
        "UPDATE ci_owner_probe SET status=5 WHERE owner=2;",
        "UPDATE ci_consolidation_meta SET token=randomblob(16) WHERE id=1;",
        "UPDATE ci_change_meta SET token=randomblob(16) WHERE id=1;"
    };
    for(size_t i=0;i<sizeof(destination_faults)/sizeof(destination_faults[0]);i++) {
        char *trigger=sqlite3_mprintf("CREATE TEMP TRIGGER distort_reason_destination AFTER INSERT ON main.ci_candidate_evidence "
            "BEGIN %s END;",destination_faults[i]);
        assert(trigger);sql(idx,trigger);sqlite3_free(trigger);
        int64_t native_writes=sqlite3_total_changes64(src);
        assert(r2_ci_reasoning_pending_step(&r.maintenance,work,queue,idx,0,reader,src,&receipt)==-1 &&
            sqlite3_get_autocommit(idx) && sqlite3_get_autocommit(work) &&
            sqlite3_total_changes64(src)==native_writes &&
            scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;")==1);
        sql(idx,"DROP TRIGGER temp.distort_reason_destination;");
        assert(r2_ci_reasoning_pending_read(work,0,&receipt)==1 &&
            r2_ci_reasoning_receipt_same(&pinned,&receipt));
        R2CIRegistryOwner owner={0};
        assert(r2_ci_registry_read(idx,R2_EVIDENCE_LIFE_LOG,&owner)==1 && owner.status==R2_CI_RESOLVED);
        for(size_t j=0;j<pinned.decision.considered_count;j++) {
            R2CIRevision observed={0};
            assert(r2_ci_revision_read(idx,&pinned.decision.considered[j].key,&observed)==1 &&
                r2_ci_revision_matches(&pinned.decision.considered[j],&observed));
        }
        R2EvidenceGeneration target={0},journal={0};
        assert(!r2_ci_consolidation_token(idx,&target) && !r2_ci_delivery_token(idx,&journal) &&
            !memcmp(target.bytes,r.maintenance.target.bytes,16) &&
            !memcmp(journal.bytes,r.maintenance.journal.bytes,16));
    }
    assert(r2_ci_reasoning_pending_step(&r.maintenance,work,queue,idx,0,reader,src,&receipt)==1 && receipt.state==R2_CI_REASON_APPLIED);
    assert(scalar(idx,"SELECT count(*) FROM ci_candidate_evidence;")==2);
    select_thread(&r.maintenance,work,queue,idx,src,&t,&s,&in);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='new evidence' WHERE event_id=2;");
    assert(r2_ci_reasoning_input_current(&r.maintenance,work,queue,idx,&s,&in,reader,src)==0);
    r2_ci_reasoning_input_release(&in);
    pending_rounds(&r,work,queue,idx,src,&a,&b);
    assert(!sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !sqlite3_close(src) && !unlink(path) && !unlink(ip) && !unlink(qp) && !rmdir(dir));
    puts("Native selected concept reasoning return fixture passed.");return 0;
}
