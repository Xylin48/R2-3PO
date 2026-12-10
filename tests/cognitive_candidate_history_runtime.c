#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_runtime.h"
#include "r2_ci_candidate_history.h"
#include "r2_ci_reasoning_model.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static int yield_now(void *ctx){return *(int *)ctx;}

static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}

int main(void)
{
    sqlite3 *work=NULL,*queue=NULL,*index=NULL,*src=NULL;
    char workspace_path[]="/tmp/r2-ci-history-XXXXXX";int fd=mkstemp(workspace_path);assert(fd>=0 && !close(fd));
    assert(!sqlite3_open(workspace_path,&work) && !sqlite3_open(":memory:",&queue) &&
        !sqlite3_open(":memory:",&index) && !sqlite3_open(":memory:",&src));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(3,'a','a',3,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(4,'a','a',4,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'first','reply'),(2,'second','reply'),(3,'later','reply'),(4,'older exception','reply');");
    R2EvidenceGeneration generation={0};assert(!r2_evidence_generation_ensure(src,&generation));
    R2EvidenceKey a={generation,R2_EVIDENCE_LIFE_LOG,1},b={generation,R2_EVIDENCE_LIFE_LOG,2},c={generation,R2_EVIDENCE_LIFE_LOG,3};
    R2EvidenceKey older={generation,R2_EVIDENCE_LIFE_LOG,4};
    size_t quotas[5]={2,2,2,2,2};R2CIRecurrent r={0};
    assert(r2_ci_runtime_prepare(&r,work,queue,index,quotas)==R2_CI_PREPARE_OK);
    int64_t candidate=0,other=0;
    assert(!r2_ci_candidate_create(index,&a,&b,"pattern","fixture",reader,src,&candidate) && candidate>0);
    assert(!r2_ci_candidate_create(index,&a,&b,"other","fixture",reader,src,&other) && other!=candidate);
    R2CIRevision revision={0};
    assert(r2_ci_turn_refresh(index,&a,reader,src,&revision)==R2_CI_TURN_OK);
    assert(r2_ci_turn_refresh(index,&b,reader,src,&revision)==R2_CI_TURN_OK);
    assert(r2_ci_turn_refresh(index,&older,reader,src,&revision)==R2_CI_TURN_OK);
    assert(!r2_ci_candidate_add(index,candidate,&older,-1,reader,src));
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
    R2CIHistoryScan scan={0},saved={0},last={0};int stop=0;
#define SCAN(now,repeat,ctx) r2_ci_history_scan_step(&r.maintenance,work,queue,index,candidate,now,repeat,reader,ctx,yield_now,&stop,&scan)
    assert(SCAN(100,0,src)==R2_CI_HISTORY_PROGRESS && scan.pass==1 && scan.through==through && !scan.visited);
    stop=1;assert(SCAN(100,0,src)==R2_CI_HISTORY_YIELDED);stop=0;
    assert(SCAN(100,0,src)==R2_CI_HISTORY_PROGRESS && scan.visited==1 && scan.negative==1 && scan.first_negative>0);
    saved=scan;
    sql(work,"CREATE TRIGGER fail_history BEFORE UPDATE ON ci_history_scan BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(SCAN(100,0,src)==R2_CI_HISTORY_ERROR);
    assert(r2_ci_history_scan_read(work,&r.maintenance,candidate,&scan)==1 && r2_ci_history_scan_same(&saved,&scan));
    sql(work,"DROP TRIGGER fail_history;");
    assert(!sqlite3_close(work) && !sqlite3_open(workspace_path,&work));
    assert(r2_ci_runtime_prepare(&r,work,queue,index,quotas)==R2_CI_PREPARE_OK);
    assert(r2_ci_history_scan_read(work,&r.maintenance,candidate,&scan)==1 && r2_ci_history_scan_same(&saved,&scan));
    assert(SCAN(100,0,NULL)==R2_CI_HISTORY_PROGRESS && scan.visited==2 && scan.unavailable==1);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='new revision after boundary' WHERE event_id=3;");
    assert(r2_ci_turn_refresh(index,&c,reader,src,&revision)==R2_CI_TURN_OK);
    assert(!r2_ci_candidate_add(index,candidate,&c,1,reader,src));
    R2CIConceptReview next={0};assert(r2_ci_concept_review(index,candidate,&next)==1 &&
        !r2_ci_concept_same(&review,&next) && next.review.evidence.history_through>through);
    assert(r2_ci_candidate_history_page(index,candidate,through,through,7,&p)==1 && !p.count && !p.has_more);
    assert(r2_ci_candidate_history_page(index,candidate,through,next.review.evidence.history_through,7,&p)==1 && p.count==1);
    int source_changes=sqlite3_total_changes(src);
    for(int i=0;i<110 && !scan.complete;i++) {
        R2CIHistoryResult rc=SCAN(100,0,src);
        assert(rc==R2_CI_HISTORY_PROGRESS || rc==R2_CI_HISTORY_COMPLETE);
        assert(scan.through==through);
    }
    assert(scan.complete && scan.visited==101 && scan.current==1 && scan.changed==99 &&
        scan.unavailable==1 && scan.negative==1);
    assert(r2_ci_history_completed_read(work,&r.maintenance,candidate,&last)==1 && r2_ci_history_scan_same(&last,&scan));
    assert(SCAN(101,0,src)==R2_CI_HISTORY_PROGRESS && scan.pass==2 && !scan.visited &&
        scan.through==next.review.evidence.history_through);
    assert(r2_ci_history_completed_read(work,&r.maintenance,candidate,&saved)==1 && r2_ci_history_scan_same(&last,&saved));
    for(int i=0;i<110 && !scan.complete;i++) {
        R2CIHistoryResult rc=SCAN(101,0,src);
        assert(rc==R2_CI_HISTORY_PROGRESS || rc==R2_CI_HISTORY_COMPLETE);
    }
    assert(scan.complete && scan.visited==102 && scan.current==2 && scan.changed==100 &&
        !scan.unavailable && scan.negative==1 && scan.completed_at==101);
    assert(sqlite3_total_changes(src)==source_changes);
    assert(SCAN(102,0,src)==R2_CI_HISTORY_IDLE);
    assert(SCAN(1001,1,src)==R2_CI_HISTORY_PROGRESS && scan.pass==3 && !scan.visited);
    R2CIHistoryReduction reduced={0}, prior={0};
    assert(r2_ci_history_reduce_read(index,candidate,&reduced)==0);
    assert(r2_ci_history_reduce_step(index,candidate,&reduced)==R2_CI_REDUCE_PROGRESS && !reduced.visited);
    for(int i=0;i<110 && !reduced.complete;i++) {
        R2CIHistoryReduceResult rc=r2_ci_history_reduce_step(index,candidate,&reduced);
        assert(rc==R2_CI_REDUCE_PROGRESS || rc==R2_CI_REDUCE_COMPLETE);
    }
    assert(reduced.complete && reduced.visited==102 && reduced.current==2 &&
        reduced.historical==100 && reduced.supporting==1 && reduced.contradicting==1 &&
        reduced.later_supporting==1 && !reduced.stale && !reduced.unavailable && !reduced.mixed);
    R2CIConceptReview global={0};
    assert(r2_ci_concept_review(index,candidate,&global)==1 && global.review.whole_history.complete &&
        global.review.whole_history.contradicting==1 && !global.review.evidence.contradicting &&
        global.review.incomplete && !r2_ci_concept_same(&next,&global));
    assert(r2_ci_meta_learning_eligibility(&global.review)==R2_CI_LEARN_DISPUTED);
    assert(global.history_focus[R2_CI_HISTORY_FOCUS_NEGATIVE].id>0 &&
        global.history_focus[R2_CI_HISTORY_FOCUS_NEGATIVE].lineage.root.key.id==4);
    R2CIConceptSources full={0};R2CIConceptReview fresh={0};
    assert(r2_ci_concept_sources(index,candidate,&full,&fresh)==1 && full.count==4 && full.classifications==32);
    assert(full.sources[3].key.id==4 && (full.sources[3].roles&R2_CI_CONCEPT_OLDER_ROOT));
    R2CIThread thread={0};
    assert(r2_ci_concept_thread_begin(&r.maintenance,work,queue,index,&global,&thread)==R2_CI_CONCEPT_OK);
    R2CIConceptSelection selection={0};
    assert(r2_ci_concept_selection_begin(&r.maintenance,work,queue,index,thread.id,thread.version,&selection)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    for(size_t j=0;j<full.count;j++) {
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(&r.maintenance,work,queue,index,&selection,reader,src);
        assert(rc==(j+1==full.count?R2_CI_CONCEPT_REFRESH_COMPLETE:R2_CI_CONCEPT_REFRESH_PROGRESS));
    }
    R2CIReasoningInput input={0};
    assert(r2_ci_reasoning_input(&r.maintenance,work,queue,index,&selection,reader,src,NULL,NULL,&input)==1 &&
        input.count==3 && input.items[0].receipt.key.id==4 && !strcmp(input.items[0].text,"older exception") &&
        strstr(input.json,"\"older_classifications\"") && strstr(input.json,"\"root_revision_matches_input\":true"));
    r2_ci_reasoning_input_release(&input);
    prior=reduced;
    assert(r2_ci_turn_refresh(index,&c,reader,src,&revision)==R2_CI_TURN_OK);
    assert(r2_ci_history_reduce_read(index,candidate,&reduced)==1 && reduced.epoch==prior.epoch);
    assert(!r2_ci_candidate_add(index,other,&b,1,reader,src));
    assert(r2_ci_history_reduce_read(index,candidate,&reduced)==1 && reduced.epoch==prior.epoch);
    assert(sqlite3_total_changes(src)==source_changes);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='corrected exception' WHERE event_id=4;");
    assert(r2_ci_turn_refresh(index,&older,reader,src,&revision)==R2_CI_TURN_OK);
    assert(r2_ci_history_reduce_read(index,candidate,&reduced)==0);
    assert(r2_ci_concept_review(index,candidate,&global)==1 && !global.review.whole_history.complete);
    assert(r2_ci_history_reduce_step(index,candidate,&reduced)==R2_CI_REDUCE_PROGRESS && !reduced.visited);
    for(int i=0;i<110 && !reduced.complete;i++) {
        R2CIHistoryReduceResult rc=r2_ci_history_reduce_step(index,candidate,&reduced);
        assert(rc==R2_CI_REDUCE_PROGRESS || rc==R2_CI_REDUCE_COMPLETE);
    }
    assert(reduced.complete && reduced.visited==102 && reduced.stale==1 &&
        reduced.historical==100 && reduced.supporting==1 && !reduced.contradicting);
    assert(r2_ci_concept_review(index,candidate,&global)==1 &&
        !global.history_focus[R2_CI_HISTORY_FOCUS_NEGATIVE].id &&
        global.history_focus[R2_CI_HISTORY_FOCUS_STALE].lineage.root.key.id==4);
    assert(r2_ci_concept_selection_begin(&r.maintenance,work,queue,index,thread.id,thread.version,&selection)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    while(selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(&r.maintenance,work,queue,index,&selection,reader,src);
        assert(rc==R2_CI_CONCEPT_REFRESH_PROGRESS || rc==R2_CI_CONCEPT_REFRESH_COMPLETE);
    }
    assert(r2_ci_reasoning_input(&r.maintenance,work,queue,index,&selection,reader,src,NULL,NULL,&input)==1 &&
        input.items[0].receipt.key.id==4 && !strcmp(input.items[0].text,"corrected exception") &&
        strstr(input.json,"\"root_revision_matches_input\":false"));
    struct json_object *decision=json_tokener_parse("{\"wait\":true,\"note\":\"Reconsider the corrected evidence.\",\"classification\":{\"slot\":1,\"polarity\":1,\"quote\":\"corrected exception\"}}");
    R2CIReasoningDecision d={0};R2CIThread returned={0};
    assert(decision && !r2_ci_reasoning_parse(&input,decision,&d));
    json_object_put(decision);
    assert(r2_ci_reasoning_save(&r.maintenance,work,queue,index,&selection,&d,reader,src,&returned)==R2_CI_CONCEPT_OK);
    assert(returned.id==thread.id && returned.version==thread.version+1);
    r2_ci_reasoning_input_release(&input);
    R2CIReasoningReceipt pending={0};
    assert(r2_ci_reasoning_pending_step(&r.maintenance,work,queue,index,0,reader,src,&pending)==1 &&
        pending.state==R2_CI_REASON_APPLIED);
    assert(scalar(index,"SELECT count(*) FROM ci_candidate_evidence;")==114);
    assert(r2_ci_history_reduce_step(index,candidate,&reduced)==R2_CI_REDUCE_PROGRESS && !reduced.visited);
    for(int i=0;i<110 && !reduced.complete;i++) {
        R2CIHistoryReduceResult rc=r2_ci_history_reduce_step(index,candidate,&reduced);
        assert(rc==R2_CI_REDUCE_PROGRESS || rc==R2_CI_REDUCE_COMPLETE);
    }
    assert(reduced.complete && reduced.visited==103 && reduced.current==2 &&
        reduced.historical==101 && reduced.supporting==2 && reduced.later_supporting==2 && !reduced.stale && !reduced.contradicting);
    /* Distinct omitted roots must rotate despite a long recent-window history. A failed inventory commit cannot
       advance the reducer, and an old executable's missing marker replays. */
    int64_t rotating=0;
    assert(!r2_ci_candidate_create(index,&a,&b,"rotation","fixture",reader,src,&rotating));
    assert(!r2_ci_candidate_add(index,rotating,&a,-1,reader,src));
    assert(!r2_ci_candidate_add(index,rotating,&older,-1,reader,src));
    for(int n=1;n<=34;n++) {
        char statement[160];
        assert(snprintf(statement,sizeof(statement),"UPDATE r2_log_pending_conversations SET user_text='rotation %d' WHERE event_id=3;",n)>0);
        sql(src,statement);
        assert(r2_ci_turn_refresh(index,&c,reader,src,&revision)==R2_CI_TURN_OK);
        assert(!r2_ci_candidate_add(index,rotating,&c,1,reader,src));
    }
    int64_t first_root=0,second_root=0,wrap_root=0;
    R2CIHistoryRow first_row={0},second_row={0},wrap_row={0};
    assert(r2_ci_history_reduce_step(index,rotating,&reduced)==R2_CI_REDUCE_PROGRESS && !reduced.visited);
    sql(index,"BEGIN;");
    assert(r2_ci_history_reduce_rotation_tx(index,rotating,R2_CI_HISTORY_FOCUS_NEGATIVE,0,&first_root,&first_row)==0);
    sql(index,"COMMIT;");
    sql(index,"CREATE TRIGGER fail_rotation_mark BEFORE UPDATE ON ci_history_rotation_pass BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_history_reduce_step(index,rotating,&reduced)==R2_CI_REDUCE_ERROR);
    assert(scalar(index,"SELECT sum(visited) FROM ci_history_rotation_pass WHERE complete=0;")==0);
    sql(index,"DROP TRIGGER fail_rotation_mark;");
    for(int i=0;i<50 && !reduced.complete;i++) {
        R2CIHistoryReduceResult rc=r2_ci_history_reduce_step(index,rotating,&reduced);
        assert(rc==R2_CI_REDUCE_PROGRESS || rc==R2_CI_REDUCE_COMPLETE);
    }
    assert(reduced.complete && reduced.visited==36 && reduced.contradicting==2);
    assert(r2_ci_history_reduce_rotation_ready(index,rotating)==1);
    sql(index,"BEGIN;");
    assert(r2_ci_history_reduce_rotation_tx(index,rotating,R2_CI_HISTORY_FOCUS_NEGATIVE,0,&first_root,&first_row)==1);
    assert(r2_ci_history_reduce_rotation_tx(index,rotating,R2_CI_HISTORY_FOCUS_NEGATIVE,first_root,&second_root,&second_row)==1);
    assert(second_root>first_root && first_row.id!=second_row.id);
    assert(r2_ci_history_reduce_rotation_tx(index,rotating,R2_CI_HISTORY_FOCUS_NEGATIVE,second_root,&wrap_root,&wrap_row)==1);
    assert(wrap_root==first_root && wrap_row.id==first_row.id);
    assert(r2_ci_history_reduce_rotation_tx(index,rotating,R2_CI_HISTORY_FOCUS_STALE,0,&wrap_root,&wrap_row)==0);
    sql(index,"COMMIT;");
    sql(index,"DELETE FROM ci_history_rotation_pass;");
    assert(r2_ci_history_reduce_read(index,rotating,&reduced)==1 && reduced.complete);
    assert(r2_ci_history_reduce_rotation_ready(index,rotating)==0);
    sql(index,"BEGIN;");
    assert(r2_ci_history_reduce_rotation_tx(index,rotating,R2_CI_HISTORY_FOCUS_NEGATIVE,0,&wrap_root,&wrap_row)==0);
    sql(index,"COMMIT;");
    assert(r2_ci_history_reduce_step(index,rotating,&reduced)==R2_CI_REDUCE_PROGRESS && !reduced.visited);
    for(int i=0;i<50 && !reduced.complete;i++) {
        R2CIHistoryReduceResult rc=r2_ci_history_reduce_step(index,rotating,&reduced);
        assert(rc==R2_CI_REDUCE_PROGRESS || rc==R2_CI_REDUCE_COMPLETE);
    }
    assert(reduced.complete && reduced.visited==36);
    assert(r2_ci_history_reduce_rotation_ready(index,rotating)==1);
    sql(index,"BEGIN;");
    assert(r2_ci_history_reduce_rotation_tx(index,rotating,R2_CI_HISTORY_FOCUS_NEGATIVE,second_root,&wrap_root,&wrap_row)==1 &&
        wrap_root==first_root && wrap_row.id==first_row.id);
    sql(index,"COMMIT;");
    /* The complete production selection/refresh/input/receipt path must
       consume only successfully supplied historical roots. */
    R2CIConceptReview rotation_review={0};
    R2CIThread rotation_thread={0},rotation_return={0};
    assert(r2_ci_concept_review(index,rotating,&rotation_review)==1);
    assert(r2_ci_concept_thread_begin(&r.maintenance,work,queue,index,&rotation_review,&rotation_thread)==R2_CI_CONCEPT_OK);
    int64_t cursor[R2_CI_HISTORY_FOCUS_MAX]={0};
    assert(!r2_ci_concept_rotation_cursor_read(work,rotation_thread.id,rotation_thread.version,cursor) && !cursor[0]);
    for(int turn=0;turn<3;turn++) {
        int64_t expected_root=turn==1?second_root:first_root;
        const R2CIHistoryRow *expected_row=turn==1?&second_row:&first_row;
        assert(r2_ci_concept_selection_begin(&r.maintenance,work,queue,index,rotation_thread.id,rotation_thread.version,&selection)==R2_CI_CONCEPT_REFRESH_PROGRESS);
        assert(selection.refresh.sources.rotation_roots[0]==expected_root &&
            selection.refresh.sources.focus_ids[0]==expected_row->id);
        while(selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS) {
            R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(&r.maintenance,work,queue,index,&selection,reader,src);
            assert(rc==R2_CI_CONCEPT_REFRESH_PROGRESS || rc==R2_CI_CONCEPT_REFRESH_COMPLETE);
        }
        assert(r2_ci_concept_same(&rotation_review,&selection.review));
        assert(r2_ci_reasoning_input(&r.maintenance,work,queue,index,&selection,reader,src,NULL,NULL,&input)==1);
        assert(r2_evidence_key_equal(&input.items[0].receipt.key,&expected_row->lineage.root.key));
        assert(strstr(input.json,"\"older_classifications\""));
        struct json_object *answer=json_tokener_parse("{\"wait\":false,\"note\":\"Reconsidered a supplied older source.\",\"classification\":null}");
        assert(answer && !r2_ci_reasoning_parse(&input,answer,&d));
        json_object_put(answer);
        assert(r2_ci_reasoning_input_current(&r.maintenance,work,queue,index,&selection,&input,reader,src)==1);
        R2CIReasoningDecision wrong_scope=d;
        wrong_scope.scope.classifications[0]=0;
        assert(r2_ci_reasoning_save(&r.maintenance,work,queue,index,&selection,&wrong_scope,reader,src,&rotation_return)==R2_CI_CONCEPT_RETRY);
        R2CIReasoningScope original_scope=input.scope;
        input.scope.roots[0]=0;
        assert(r2_ci_reasoning_input_current(&r.maintenance,work,queue,index,&selection,&input,reader,src)==0);
        input.scope=original_scope;
        if(turn==0) {
            sql(work,"CREATE TRIGGER fail_rotation_receipt BEFORE INSERT ON ci_concept_rotation_receipt BEGIN SELECT RAISE(ABORT,'fixture'); END;");
            assert(r2_ci_reasoning_save(&r.maintenance,work,queue,index,&selection,&d,reader,src,&rotation_return)==R2_CI_CONCEPT_ERROR);
            assert(!r2_ci_concept_rotation_cursor_read(work,rotation_thread.id,rotation_thread.version,cursor) && !cursor[0]);
            R2CIThread unchanged={0};
            assert(r2_ci_thread_load(work,rotation_thread.id,&unchanged)==1 && unchanged.version==rotation_thread.version);
            sql(work,"DROP TRIGGER fail_rotation_receipt;");
        }
        assert(r2_ci_reasoning_save(&r.maintenance,work,queue,index,&selection,&d,reader,src,&rotation_return)==R2_CI_CONCEPT_OK);
        assert(rotation_return.version==rotation_thread.version+1 && rotation_return.id==rotation_thread.id);
        rotation_thread=rotation_return;
        assert(!r2_ci_concept_rotation_cursor_read(work,rotation_thread.id,rotation_thread.version,cursor) && cursor[0]==expected_root);
        r2_ci_reasoning_input_release(&input);
        assert(!sqlite3_close(work) && !sqlite3_open(workspace_path,&work));
        assert(r2_ci_runtime_prepare(&r,work,queue,index,quotas)==R2_CI_PREPARE_OK);
        assert(!r2_ci_concept_rotation_cursor_read(work,rotation_thread.id,rotation_thread.version,cursor) && cursor[0]==expected_root);
    }
    assert(r2_ci_concept_selection_begin(&r.maintenance,work,queue,index,rotation_thread.id,rotation_thread.version,&selection)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    assert(selection.refresh.sources.rotation_roots[0]==second_root);
    while(selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(&r.maintenance,work,queue,index,&selection,reader,src);
        assert(rc==R2_CI_CONCEPT_REFRESH_PROGRESS || rc==R2_CI_CONCEPT_REFRESH_COMPLETE);
    }
    assert(r2_ci_reasoning_input(&r.maintenance,work,queue,index,&selection,reader,src,NULL,NULL,&input)==1);
    struct json_object *correction_answer=json_tokener_parse("{\"wait\":false,\"note\":\"Old source reasoning.\",\"classification\":null}");
    assert(correction_answer && !r2_ci_reasoning_parse(&input,correction_answer,&d));
    json_object_put(correction_answer);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='second correction' WHERE event_id=4;");
    assert(r2_ci_reasoning_input_current(&r.maintenance,work,queue,index,&selection,&input,reader,src)==0);
    assert(r2_ci_reasoning_save(&r.maintenance,work,queue,index,&selection,&d,reader,src,&rotation_return)==R2_CI_CONCEPT_RETRY);
    assert(!r2_ci_concept_rotation_cursor_read(work,rotation_thread.id,rotation_thread.version,cursor) && cursor[0]==first_root);
    r2_ci_reasoning_input_release(&input);
    assert(r2_ci_turn_refresh(index,&older,reader,src,&revision)==R2_CI_TURN_OK);
    assert(r2_ci_history_reduce_rotation_ready(index,rotating)==0);
    sql(index,"BEGIN;");
    assert(r2_ci_history_reduce_rotation_tx(index,rotating,R2_CI_HISTORY_FOCUS_NEGATIVE,0,&wrap_root,&wrap_row)==0);
    sql(index,"COMMIT;");
    for(int i=0;i<50;i++) {
        R2CIHistoryReduceResult rc=r2_ci_history_reduce_step(index,rotating,&reduced);
        assert(rc==R2_CI_REDUCE_PROGRESS || rc==R2_CI_REDUCE_COMPLETE);
        if(reduced.complete) break;
    }
    assert(reduced.complete && reduced.stale==1 && reduced.contradicting==1);
    sql(index,"BEGIN;");
    assert(r2_ci_history_reduce_rotation_tx(index,rotating,R2_CI_HISTORY_FOCUS_NEGATIVE,0,&wrap_root,&wrap_row)==1 &&
        wrap_row.lineage.root.key.id==1);
    assert(r2_ci_history_reduce_rotation_tx(index,rotating,R2_CI_HISTORY_FOCUS_STALE,0,&wrap_root,&wrap_row)==1 &&
        wrap_row.lineage.root.key.id==4);
    sql(index,"COMMIT;");
    /* An oversized but current utterance is not fabricated, truncated,
       or recorded as a considered source. Traversal can nevertheless
       reach the next distinct root after a successful reasoning result. */
    char oversized[R2_CI_REASON_SOURCE_BYTES+65];
    memset(oversized,'x',sizeof(oversized)-1);oversized[sizeof(oversized)-1]=0;
    char *change=sqlite3_mprintf("UPDATE r2_log_pending_conversations SET user_text=%Q WHERE event_id=1;",oversized);
    assert(change);sql(src,change);sqlite3_free(change);
    assert(r2_ci_turn_refresh(index,&a,reader,src,&revision)==R2_CI_TURN_OK);
    int64_t gap_candidate=0;
    assert(!r2_ci_candidate_create(index,&a,&b,"gap rotation","fixture",reader,src,&gap_candidate));
    assert(!r2_ci_candidate_add(index,gap_candidate,&a,-1,reader,src));
    assert(!r2_ci_candidate_add(index,gap_candidate,&older,-1,reader,src));
    for(int n=1;n<=34;n++) {
        char statement[160];
        assert(snprintf(statement,sizeof(statement),"UPDATE r2_log_pending_conversations SET user_text='gap rotation %d' WHERE event_id=3;",n)>0);
        sql(src,statement);
        assert(r2_ci_turn_refresh(index,&c,reader,src,&revision)==R2_CI_TURN_OK);
        assert(!r2_ci_candidate_add(index,gap_candidate,&c,1,reader,src));
    }
    for(int i=0;i<50;i++) {
        R2CIHistoryReduceResult rc=r2_ci_history_reduce_step(index,gap_candidate,&reduced);
        assert(rc==R2_CI_REDUCE_PROGRESS || rc==R2_CI_REDUCE_COMPLETE);
        if(reduced.complete) break;
    }
    assert(reduced.complete && reduced.contradicting==2);
    R2CIConceptReview gap_review={0};R2CIThread gap_thread={0},gap_return={0};
    assert(r2_ci_concept_review(index,gap_candidate,&gap_review)==1);
    assert(r2_ci_concept_thread_begin(&r.maintenance,work,queue,index,&gap_review,&gap_thread)==R2_CI_CONCEPT_OK);
    for(int turn=0;turn<2;turn++) {
        assert(r2_ci_concept_selection_begin(&r.maintenance,work,queue,index,gap_thread.id,gap_thread.version,&selection)==R2_CI_CONCEPT_REFRESH_PROGRESS);
        int64_t expected=turn?second_root:first_root;
        assert(selection.refresh.sources.rotation_roots[0]==expected &&
            selection.refresh.sources.focus_rows[0].lineage.root.key.id==(turn?4:1));
        while(selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS) {
            R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(&r.maintenance,work,queue,index,&selection,reader,src);
            assert(rc==R2_CI_CONCEPT_REFRESH_PROGRESS || rc==R2_CI_CONCEPT_REFRESH_COMPLETE);
        }
        assert(r2_ci_reasoning_input(&r.maintenance,work,queue,index,&selection,reader,src,NULL,NULL,&input)==1);
        if(!turn) {
            assert(input.gaps[0]==R2_CI_ATTENTION_NO_TEXT && strstr(input.json,"no admissible utterance") && !strstr(input.json,oversized));
            for(size_t i=0;i<input.count;i++) assert(input.items[i].receipt.key.id!=1);
        } else assert(!input.gaps[0] && input.items[0].receipt.key.id==4);
        struct json_object *answer=json_tokener_parse("{\"wait\":false,\"note\":\"Bounded historical review.\",\"classification\":null}");
        assert(answer && !r2_ci_reasoning_parse(&input,answer,&d));json_object_put(answer);
        if(!turn) {
            sql(work,"CREATE TRIGGER fail_gap BEFORE INSERT ON ci_concept_rotation_gap BEGIN SELECT RAISE(ABORT,'fixture'); END;");
            assert(r2_ci_reasoning_save(&r.maintenance,work,queue,index,&selection,&d,reader,src,&gap_return)==R2_CI_CONCEPT_ERROR);
            assert(!r2_ci_concept_rotation_traversal_read(work,gap_thread.id,gap_thread.version,cursor) && !cursor[0]);
            sql(work,"DROP TRIGGER fail_gap;");
        }
        assert(r2_ci_reasoning_save(&r.maintenance,work,queue,index,&selection,&d,reader,src,&gap_return)==R2_CI_CONCEPT_OK);
        gap_thread=gap_return;
        assert(!r2_ci_concept_rotation_cursor_read(work,gap_thread.id,gap_thread.version,cursor) && cursor[0]==(turn?second_root:0));
        assert(!r2_ci_concept_rotation_traversal_read(work,gap_thread.id,gap_thread.version,cursor) && cursor[0]==expected);
        r2_ci_reasoning_input_release(&input);
        assert(!sqlite3_close(work) && !sqlite3_open(workspace_path,&work));
        assert(r2_ci_runtime_prepare(&r,work,queue,index,quotas)==R2_CI_PREPARE_OK);
    }
    assert(!sqlite3_close(src) && !sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(index) && !unlink(workspace_path));
    puts("Native accumulating classification history fixture passed.");return 0;
}
