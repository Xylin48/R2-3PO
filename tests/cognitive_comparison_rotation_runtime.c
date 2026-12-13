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
static void formation(sqlite3 *db,R2EvidenceGeneration queue,R2EvidenceGeneration g,int64_t source)
{
    sql(db,"BEGIN IMMEDIATE;");
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_formation_result(queue,offer,generation,prior_id,turn_id,"
        "prior_observation,prior_revision,prior_digest,turn_observation,turn_revision,turn_digest,"
        "candidate,prior_offset,prior_length,turn_offset,turn_length) "
        "VALUES(?1,?2,?3,1,?2,1,1,zeroblob(32),1,1,zeroblob(32),NULL,0,0,0,0);",
        -1,&st,NULL)==SQLITE_OK);
    assert(sqlite3_bind_blob(st,1,queue.bytes,16,SQLITE_TRANSIENT)==SQLITE_OK);
    assert(sqlite3_bind_int64(st,2,source)==SQLITE_OK);
    assert(sqlite3_bind_blob(st,3,g.bytes,16,SQLITE_TRANSIENT)==SQLITE_OK);
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
    R2EvidenceKey anchor={g,R2_EVIDENCE_LIFE_LOG,1},key={g,R2_EVIDENCE_LIFE_LOG,source};
    assert(!r2_ci_candidate_cues_add_tx(db,&queue,source,&anchor,&key));sql(db,"COMMIT;");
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
int main(void)
{
    sqlite3 *src=NULL;char dir[]="/tmp/r2-ci-comparison-XXXXXX";assert(mkdtemp(dir));
    char work[256],queue[256],index[256];
    assert(snprintf(work,sizeof(work),"%s/work",dir)>0 && snprintf(queue,sizeof(queue),"%s/queue",dir)>0 &&
        snprintf(index,sizeof(index),"%s/index",dir)>0);
    assert(!sqlite3_open(":memory:",&src));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);");
    for(int i=1;i<=13;i++) {
        char statement[512];
        assert(snprintf(statement,sizeof(statement),
            "INSERT INTO r2_log_events VALUES(%d,'a','a',%d,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
            "INSERT INTO r2_log_pending_conversations VALUES(%d,'comparison utterance %d','assistant interpretation');",i,i,i,i)>0);
        sql(src,statement);
    }
    char oversized[R2_CI_REASON_SOURCE_BYTES+65];memset(oversized,'x',sizeof(oversized)-1);oversized[sizeof(oversized)-1]=0;
    char *statement=sqlite3_mprintf("UPDATE r2_log_pending_conversations SET user_text=%Q WHERE event_id=3;",oversized);
    assert(statement);sql(src,statement);sqlite3_free(statement);
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t quotas[5]={2,2,2,2,2};R2CISchedulerRuntime s={0};
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
    R2CICoordinator *b=&s.recurrent.maintenance;
    for(int i=1;i<=13;i++) {
        R2EvidenceKey key={g,R2_EVIDENCE_LIFE_LOG,i};R2CIRevision rev={0};
        assert(r2_ci_turn_refresh(s.index,&key,reader,src,&rev)==R2_CI_TURN_OK);
    }
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1},z={g,R2_EVIDENCE_LIFE_LOG,2};
    int64_t candidate=0;
    assert(!r2_ci_candidate_create(s.index,&a,&z,"reported preference","fixture",reader,src,&candidate));
    for(int i=3;i<=13;i++) formation(s.index,b->queue,g,i);
    R2CICueReconcile progress={0};
    for(int i=0;i<16;i++) assert(r2_ci_cue_reconcile_step(s.index,&progress)>=0);
    assert(scalar(s.index,"SELECT count(*) FROM ci_candidate_cue;")==11);
    R2CIConceptSources canonical={0};R2CIConceptReview review={0};
    assert(r2_ci_concept_sources(s.index,candidate,&canonical,&review)==1 &&
        review.comparisons==8 && review.comparison_older && !review.comparison_pending && canonical.count==10);
    int64_t first=0;
    sql(s.index,"BEGIN;");
    R2CIComparisonCue cue={0};
    assert(r2_ci_candidate_cue_seek_tx(s.index,candidate,0,&cue)==1 && cue.key.id==3);
    first=cue.id;sql(s.index,"COMMIT;");
    for(size_t i=0;i<canonical.count;i++) assert(canonical.sources[i].key.id!=3);
    R2CIThread t={0},saved={0};
    assert(r2_ci_concept_thread_begin(b,s.work,s.queue,s.index,&review,&t)==R2_CI_CONCEPT_OK);
    int64_t after=0,semantic=0;
    for(int turn=0;turn<11;turn++) {
        R2CIConceptSelection sel={0};R2CIReasoningInput in={0};R2CIReasoningDecision d={0};
        select_input(&s,src,&t,&sel,&in);
        assert(sel.refresh.sources.comparison_selected.key.id==turn+3 && r2_ci_concept_same(&review,&sel.review));
        assert(!in.adopt_allowed && !in.reaffirm_allowed);
        int64_t current=sel.refresh.sources.comparison_selected.id;
        if(!turn) {
            assert(current==first && in.comparison_gap==R2_CI_ATTENTION_NO_TEXT &&
                strstr(in.json,"no admissible utterance") && !strstr(in.json,oversized));
            for(size_t i=0;i<in.count;i++) assert(in.items[i].receipt.key.id!=3);
        } else assert(!in.comparison_gap && in.items[0].receipt.key.id==turn+3 && strstr(in.json,"rotating_comparison"));
        assert(!parse(&in,"{\"wait\":false,\"note\":\"Reconsidered a comparison.\",\"classification\":null}",&d));
        if(!turn) {
            sql(s.work,"CREATE TRIGGER fail_comparison BEFORE INSERT ON ci_concept_comparison_receipt BEGIN SELECT RAISE(ABORT,'fixture'); END;");
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR);
            assert(!r2_ci_concept_comparison_cursor_read(s.work,t.id,t.version,candidate,0,&after) && !after);
            assert(!scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;"));
            sql(s.work,"DROP TRIGGER fail_comparison;");
        } else if(turn==1) {
            R2CIReasoningDecision wrong=d;wrong.scope.comparison_cue=first;
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&wrong,reader,src,&saved)==R2_CI_CONCEPT_RETRY);
        }
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        t=saved;r2_ci_reasoning_input_release(&in);
        assert(!r2_ci_concept_comparison_cursor_read(s.work,t.id,t.version,candidate,0,&after) && after==current);
        assert(!r2_ci_concept_comparison_cursor_read(s.work,t.id,t.version,candidate,1,&semantic) && semantic==(turn?current:0));
        if(turn==0 || turn==5) {
            r2_ci_scheduler_close(&s);
            assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
            b=&s.recurrent.maintenance;
            assert(!r2_ci_concept_comparison_cursor_read(s.work,t.id,t.version,candidate,0,&after) && after==current);
        }
    }
    assert(scalar(s.work,"SELECT count(*) FROM ci_concept_comparison_receipt WHERE reason=0;")==10 &&
        scalar(s.work,"SELECT count(*) FROM ci_concept_comparison_receipt WHERE reason=2;")==1);
    /* The older cue re-enters actual input after wrap; a changed utterance
       is used only after its real native revision is freshly observed. */
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='corrected comparison utterance' WHERE event_id=3;");
    R2CIConceptSelection sel={0};R2CIReasoningInput in={0};R2CIReasoningDecision d={0};
    select_input(&s,src,&t,&sel,&in);
    assert(sel.refresh.sources.comparison_selected.id==first && !in.comparison_gap && in.items[0].receipt.key.id==3);
    assert(!parse(&in,"{\"wait\":true,\"note\":\"Explicit classification of the older comparison.\",\"classification\":{\"slot\":1,\"polarity\":1,\"quote\":\"corrected comparison\"}}",&d));
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    r2_ci_reasoning_input_release(&in);
    R2CIReasoningReceipt receipt={0};
    assert(r2_ci_reasoning_pending_read(s.work,0,&receipt)==1 && receipt.comparison.id==first &&
        receipt.comparison.key.id==3 && receipt.decision.source.key.id==3);
    assert(r2_ci_reasoning_pending_step(b,s.work,s.queue,s.index,0,reader,src,&receipt)==1 &&
        receipt.state==R2_CI_REASON_APPLIED);
    assert(scalar(s.index,"SELECT count(*) FROM ci_candidate_evidence;")==1);
    r2_ci_scheduler_close(&s);
    assert(!sqlite3_close(src) && !unlink(work) && !unlink(queue) && !unlink(index) && !rmdir(dir));
    puts("Native durable comparison rotation fixture passed.");return 0;
}
