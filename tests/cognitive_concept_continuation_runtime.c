#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_runtime.h"
#include "r2_ci_turn_context.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
typedef struct {
    sqlite3 *source,*index;
    int replace_on_exact;
} ReboundReader;
static int rebound_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    ReboundReader *r=ctx;
    if((through>0)==r->replace_on_exact)
        sql(r->index,"UPDATE ci_change_meta SET token=randomblob(16) WHERE id=1;");
    return reader(r->source,owner,after,through,limit,out);
}
static void restore_journal(sqlite3 *index,const R2EvidenceGeneration *journal)
{
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(index,"UPDATE ci_change_meta SET token=?1 WHERE id=1;",-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_blob(st,1,journal->bytes,sizeof(journal->bytes),SQLITE_STATIC)==SQLITE_OK &&
        sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
}
typedef struct {
    sqlite3 *writer;
    int fired;
} SelectionRace;
static int advance_during_review(unsigned event,void *ctx,void *statement,void *detail)
{
    (void)detail;
    SelectionRace *race=ctx;
    if(event==SQLITE_TRACE_STMT && !race->fired &&
        strstr(sqlite3_sql(statement),"SELECT c.predicate,c.scope,a.generation")) {
        sql(race->writer,"UPDATE ci_thread SET version=version+1 WHERE state IN(1,2,3);");
        assert(sqlite3_changes(race->writer)==1);
        race->fired=1;
    }
    return 0;
}
static R2CIRevision refresh(sqlite3 *idx,sqlite3 *src,R2EvidenceKey key)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};
    assert(!r2_ci_revision_refresh(idx,&key,reader,src,&r,&p));
    r2_evidence_scoped_release(&p);return r;
}
static int distort_concept_append(sqlite3 *work,const R2CIThread *thread,
    const R2CIConceptReview *review,void *context)
{
    (void)thread;(void)review;sql(work,context);return 0;
}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*queue=NULL,*work=NULL;
    char path[]="/tmp/r2-ci-concept-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && !close(fd));
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(":memory:",&idx) && !sqlite3_open(":memory:",&queue) && !sqlite3_open(path,&work));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(3,'a','a',3,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'one','reply'),(2,'two','reply'),(3,'three','reply');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t q[5]={2,2,2,2,2};R2CIRecurrent r={0};
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,q)==R2_CI_PREPARE_OK);
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1},b={g,R2_EVIDENCE_LIFE_LOG,2},c={g,R2_EVIDENCE_LIFE_LOG,3};
    R2CIRegistryOwner o={0};assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_LIFE_LOG,reader,src,&o));
    R2CIRevision ar=refresh(idx,src,a),br=refresh(idx,src,b);(void)refresh(idx,src,c);
    int64_t candidate=0,other=0;
    assert(!r2_ci_candidate_create(idx,&a,&b,"proposed relation","initial scope",reader,src,&candidate));
    assert(!r2_ci_candidate_create(idx,&a,&b,"proposed relation","different scope",reader,src,&other));
    assert(!r2_ci_candidate_add(idx,candidate,&c,1,reader,src));
    R2CIConceptReview first={0},again={0},changed={0};
    assert(r2_ci_concept_review(idx,candidate,&first)==1 && first.review.state==R2_CI_META_SUPPORT_ONLY);
    /* Current inference can use a bounded review of its actually selected
       native topic record, without mutating the index or source. */
    R2CITurnConceptContext context={0};int64_t selected[]={1,1,3};
    int iw=sqlite3_total_changes(idx),sw_context=sqlite3_total_changes(src);
    assert(r2_ci_turn_concept_context(idx,&r.maintenance.target,&r.maintenance.journal,
        selected,3,reader,src,&context)==1 && context.cue.id==1 &&
        context.review.candidate==candidate && context.sources==3 && context.verified==3 &&
        context.review.review.state==R2_CI_META_SUPPORT_ONLY);
    assert(sqlite3_total_changes(idx)==iw && sqlite3_total_changes(src)==sw_context);
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='unobserved correction' WHERE event_id=3;");
    assert(r2_ci_turn_concept_context(idx,&r.maintenance.target,&r.maintenance.journal,
        selected,1,reader,src,&context)==1 && context.verified==2 &&
        context.review.review.incomplete && !context.review.review.evidence.records);
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='reply' WHERE event_id=3;");
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='unobserved cue change' WHERE event_id=1;");
    assert(r2_ci_turn_concept_context(idx,&r.maintenance.target,&r.maintenance.journal,
        selected,1,reader,src,&context)==0 && !context.sources);
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='reply' WHERE event_id=1;");
    assert(sqlite3_total_changes(idx)==iw);
    assert(r2_ci_concept_review(idx,INT64_MAX,&again)==0 && !again.candidate);
    /* Routine reads and repeated admission do not produce new review revisions. */
    assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_LIFE_LOG,reader,src,&o));
    ar=refresh(idx,src,a);assert(!r2_ci_candidate_add(idx,candidate,&c,1,reader,src));
    assert(r2_ci_concept_review(idx,candidate,&again)==1 && r2_ci_concept_same(&first,&again));
    R2CIThread t={0};assert(!r2_ci_thread_prepare(work,idx,&t));
    t.deps[0]=ar;t.deps[1]=br;t.count=2;strcpy(t.note,"unfinished comparison");
    assert(!r2_ci_thread_save(work,idx,&t,NULL,NULL));
    R2CIConceptContinuation continuation={0};
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_ABSENT);
    R2CIThread old=t;
    sql(work,"CREATE TRIGGER block_concept BEFORE INSERT ON ci_concept_checkpoint BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&first,&t)==R2_CI_CONCEPT_ERROR);
    R2CIThread persisted={0};assert(r2_ci_thread_equal(&t,&old) && r2_ci_thread_load(work,t.id,&persisted)==1 && r2_ci_thread_equal(&persisted,&old));
    assert(!scalar(work,"SELECT count(*) FROM ci_concept_checkpoint;"));
    sql(work,"DROP TRIGGER block_concept;");

    /* The review INSERT can leave its own row intact while distorting
       the continuation thread. Both initial and existing checkpoint
       publication must refuse and roll back the entire transaction. */
    sql(work,"CREATE TEMP TRIGGER distort_concept_thread AFTER INSERT ON main.ci_concept_checkpoint "
        "BEGIN UPDATE ci_thread SET stage=stage+1 WHERE id=new.thread; END;");
    R2CIThread rejected={0};
    int64_t threads=scalar(work,"SELECT count(*) FROM ci_thread;");
    assert(r2_ci_concept_thread_begin(&r.maintenance,work,queue,idx,&first,&rejected)==R2_CI_CONCEPT_ERROR &&
        !rejected.id && sqlite3_get_autocommit(work) &&
        scalar(work,"SELECT count(*) FROM ci_thread;")==threads &&
        !scalar(work,"SELECT count(*) FROM ci_concept_checkpoint;"));
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&first,&t)==R2_CI_CONCEPT_ERROR &&
        r2_ci_thread_equal(&t,&old) && r2_ci_thread_load(work,t.id,&persisted)==1 &&
        r2_ci_thread_equal(&persisted,&old) && !scalar(work,"SELECT count(*) FROM ci_concept_checkpoint;"));
    sql(work,"DROP TRIGGER temp.distort_concept_thread;");
    /* An optional metadata append follows initial exact readback.
       Its side effects must not invalidate the committed thread or review. */
    const char *append_faults[]={
        "UPDATE ci_concept_checkpoint SET candidate=candidate+1;",
        "UPDATE ci_thread SET stage=stage+1;"
    };
    for(size_t i=0;i<sizeof(append_faults)/sizeof(append_faults[0]);i++) {
        assert(r2_ci_concept_checkpoint_save_with(&r.maintenance,work,queue,idx,&first,&t,
            distort_concept_append,(void *)append_faults[i])==R2_CI_CONCEPT_ERROR &&
            sqlite3_get_autocommit(work) && r2_ci_thread_equal(&t,&old) &&
            r2_ci_thread_load(work,t.id,&persisted)==1 && r2_ci_thread_equal(&persisted,&old) &&
            !scalar(work,"SELECT count(*) FROM ci_concept_checkpoint;"));
    }
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&first,&t)==R2_CI_CONCEPT_OK && t.version==old.version+1);
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&first,&old)==R2_CI_CONCEPT_RETRY);
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        !continuation.review_changed && !continuation.checkpoint_changed);
    /* Same-version restored content is not the selected continuation.
       Restore the exact contents and the disposable selection is usable again. */
    R2CIConceptSelection selected_base={0};
    assert(r2_ci_concept_selection_begin(&r.maintenance,work,queue,idx,t.id,t.version,&selected_base)==
        R2_CI_CONCEPT_REFRESH_PROGRESS);
    sql(work,"UPDATE ci_thread SET note='different restored checkpoint';");
    assert(r2_ci_concept_selection_current(&r.maintenance,work,queue,idx,&selected_base)==R2_CI_CONCEPT_REFRESH_RETRY);
    sql(work,"UPDATE ci_thread SET note='unfinished comparison';"
        "CREATE TEMP TABLE saved_concept_digest AS SELECT digest FROM ci_concept_checkpoint;"
        "UPDATE ci_concept_checkpoint SET digest=randomblob(32);");
    assert(r2_ci_concept_selection_current(&r.maintenance,work,queue,idx,&selected_base)==R2_CI_CONCEPT_REFRESH_RETRY);
    sql(work,"UPDATE ci_concept_checkpoint SET digest=(SELECT digest FROM temp.saved_concept_digest);"
        "DROP TABLE temp.saved_concept_digest;");
    assert(r2_ci_concept_selection_current(&r.maintenance,work,queue,idx,&selected_base)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    /* A corrected endpoint is not itself a classification root. Counts stay
       identical, but the review receipt must nevertheless change. */
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='corrected endpoint' WHERE event_id=1;");
    ar=refresh(idx,src,a);
    assert(r2_ci_concept_review(idx,candidate,&changed)==1 && changed.review.state==first.review.state &&
        !r2_ci_concept_same(&first,&changed));
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&first,&t)==R2_CI_CONCEPT_RETRY);
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        continuation.review_changed && !continuation.checkpoint_changed);
    /* Same evidence, competing classifications are explicit and preserved. */
    assert(!r2_ci_candidate_add(idx,candidate,&c,-1,reader,src));
    assert(r2_ci_concept_review(idx,candidate,&again)==1 && again.review.state==R2_CI_META_DISPUTED &&
        !r2_ci_concept_same(&changed,&again));
    R2CIConceptReview unrelated={0};assert(r2_ci_concept_review(idx,other,&unrelated)==1);
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&unrelated,&t)==R2_CI_CONCEPT_CONFLICT);
    t.deps[0]=ar;t.stage=1;t.state=R2_CI_THREAD_WAITING;strcpy(t.note,"compare conflicting classifications");
    assert(r2_ci_concept_checkpoint_save(&r.maintenance,work,queue,idx,&again,&t)==R2_CI_CONCEPT_OK);
    assert(scalar(work,"SELECT count(*) FROM ci_concept_checkpoint;")==2);
    assert(!sqlite3_close(work) && !sqlite3_open(path,&work));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,q)==R2_CI_PREPARE_OK);
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        !continuation.review_changed && !continuation.checkpoint_changed && !strcmp(continuation.thread.note,t.note));
    assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_LIFE_LOG,reader,NULL,&o));
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        continuation.review_changed && continuation.current.review.incomplete);
    assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_LIFE_LOG,reader,src,&o));
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        !continuation.review_changed);
    /* A normal checkpoint update is distinguishable from a new review. */
    t.stage++;assert(!r2_ci_thread_save(work,idx,&t,NULL,NULL));
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        continuation.checkpoint_changed && !continuation.review_changed);
    assert(!r2_ci_recurrent_enable_concepts(&r,work,queue,idx));
    int seen=0;
    for(int i=0;i<24 && !seen;i++) {
        R2CIRecurrentStep step={0};
        assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&step));
        assert(step.status!=R2_CI_RECURRENT_BLOCKED);
        if(step.lane==R2_CI_RECURRENT_CONCEPT) {
            assert(step.page.concepts.count==1 && step.page.concepts.items[0].thread==t.id &&
                step.page.concepts.items[0].checkpoint_changed && !step.page.concepts.items[0].review_changed);
            seen=1;
        }
    }
    assert(seen);
    /* Selected work must refresh inactive historical evidence too, rather
       than trusting the last observed registry revision. */
    R2CIConceptSources inventory={0};R2CIConceptReview before={0};
    assert(r2_ci_concept_sources(idx,candidate,&inventory,&before)==1 && inventory.count==3 && inventory.classifications==2);
    assert(inventory.sources[0].roles==R2_CI_CONCEPT_SUBJECT &&
        inventory.sources[1].roles==R2_CI_CONCEPT_OBJECT &&
        inventory.sources[2].roles==(R2_CI_CONCEPT_EVIDENCE|R2_CI_CONCEPT_ROOT));
    assert(inventory.classification[0].evidence==2 && inventory.classification[0].root==2);
    int64_t original_revision=inventory.classification[0].root_revision;
    /* Start with an actual acknowledged episode for the historical root,
       which is not an active workspace cue. The append feed cannot see
       corrections to this old numeric ID. */
    R2CITurnBridge original={0};R2CIJob original_job={0};
    assert(r2_ci_turn_publish(queue,idx,&c,reader,src,&original)==R2_CI_TURN_OK &&
        original.receipt.revision==original_revision);
    assert(!r2_ci_job_claim(queue,original.job,&original_job) &&
        !r2_ci_job_process(queue,idx,&original_job,reader,src));
    assert(r2_ci_job_read(queue,original.job,&original_job)==1 &&
        original_job.state==R2_CI_JOB_ACKED && original_job.episode>0);
    assert(!scalar(work,"SELECT count(*) FROM ci_workspace_item;"));
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='corrected inactive source' WHERE event_id=3;");
    /* Replacing the journal during either native callback must not write
       the returned observation into a different binding. */
    R2CIConceptRefresh interrupted={.sources=inventory,.next=2};
    ReboundReader rebinding={.source=src,.index=idx};
    R2CIRegistryOwner prior_owner={0},after_owner={0};
    R2CIRevision prior_root={0},after_root={0};
    assert(r2_ci_registry_read(idx,c.owner,&prior_owner)==1 &&
        r2_ci_revision_read(idx,&c,&prior_root)==1);
    for(int exact=0;exact<2;exact++) {
        rebinding.replace_on_exact=exact;
        assert(r2_ci_concept_refresh_step_mode(idx,&interrupted,queue,&r.maintenance.queue,
            rebound_reader,&rebinding)==R2_CI_CONCEPT_REFRESH_ERROR);
        assert(interrupted.next==2 && !interrupted.observations[2].exact_observation &&
            r2_ci_registry_read(idx,c.owner,&after_owner)==1 &&
            after_owner.observation==prior_owner.observation+exact &&
            r2_ci_revision_read(idx,&c,&after_root)==1 && after_root.observation==prior_root.observation &&
            scalar(queue,"SELECT count(*) FROM ci_job WHERE native_id=3;")==1);
        restore_journal(idx,&inventory.journal);
    }
    /* Registry refresh and queue admission are separate commits. Inject
       a failed queue admission after the exact native revision commits.
       The next visit must retry the missing job even when its revision
       no longer changes during the second registry refresh. */
    sql(queue,"CREATE TRIGGER block_feedback BEFORE INSERT ON ci_job WHEN NEW.native_id=3 BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_recurrent_select_concept(&r,work,queue,idx,t.id,t.version)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    assert(r2_ci_concept_selection_step_mode(&r.maintenance,work,queue,idx,&r.selection,reader,src,1)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    assert(r2_ci_concept_selection_step_mode(&r.maintenance,work,queue,idx,&r.selection,reader,src,1)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    assert(r2_ci_concept_selection_step_mode(&r.maintenance,work,queue,idx,&r.selection,reader,src,1)==R2_CI_CONCEPT_REFRESH_ERROR &&
        r.selection.refresh.next==2 && !r.selection.review.candidate);
    R2CIRevision corrected={0};
    assert(r2_ci_revision_read(idx,&c,&corrected)==1 && corrected.revision>original_revision &&
        scalar(queue,"SELECT count(*) FROM ci_job WHERE native_id=3;")==1);
    assert(sqlite3_get_autocommit(queue) && sqlite3_get_autocommit(idx));
    sql(queue,"DROP TRIGGER block_feedback;");
    r2_ci_recurrent_release_concept(&r);
    assert(r2_ci_recurrent_select_concept(&r,work,queue,idx,t.id,t.version-1)==R2_CI_CONCEPT_REFRESH_RETRY);
    assert(r2_ci_recurrent_select_concept(&r,work,queue,idx,t.id,t.version)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    assert(r2_ci_recurrent_select_concept(&r,work,queue,idx,t.id,t.version)==R2_CI_CONCEPT_REFRESH_ERROR);
    int sw=sqlite3_total_changes(src),reads=0;
    for(int i=0;i<48 && r.selection.result==R2_CI_CONCEPT_REFRESH_PROGRESS;i++) {
        R2CIRecurrentStep step={0};
        assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&step));
        assert(step.status!=R2_CI_RECURRENT_BLOCKED);
        if(step.lane==R2_CI_RECURRENT_CONCEPT_SOURCE) {
            reads++;assert(step.page.concept_source.attempted==(size_t)reads && step.page.concept_source.total==3);
        }
    }
    assert(reads==3 && r.selection.result==R2_CI_CONCEPT_REFRESH_COMPLETE &&
        r.selection.review.review.incomplete && r.selection.review.review.evidence.stale==2 &&
        !r2_ci_concept_same(&before,&r.selection.review));
    assert(r.selection.refresh.sources.classification[0].root_revision==original_revision &&
        r2_ci_revision_matches(&r.selection.refresh.observations[2].receipt,&corrected));
    assert(scalar(queue,"SELECT count(*) FROM ci_job WHERE native_id=3;")==2);
    int64_t feedback_job=scalar(queue,"SELECT max(id) FROM ci_job WHERE native_id=3;");
    R2CIJob feedback={0};
    assert(feedback_job>original.job && r2_ci_job_read(queue,feedback_job,&feedback)==1 &&
        r2_ci_revision_matches(&feedback.input,&corrected));
    if(feedback.state==R2_CI_JOB_PENDING) {
        assert(!r2_ci_job_claim(queue,feedback_job,&feedback) &&
            !r2_ci_job_process(queue,idx,&feedback,reader,src));
    }
    assert(r2_ci_job_read(queue,feedback_job,&feedback)==1 && feedback.state==R2_CI_JOB_ACKED &&
        feedback.episode==original_job.episode);
    int64_t old_episode=0,new_episode=0;
    assert(r2_ci_receipt_read(idx,&original.receipt,&old_episode)==1 &&
        r2_ci_receipt_read(idx,&corrected,&new_episode)==1 &&
        old_episode==new_episode && new_episode==feedback.episode);
    /* The first failed admission left an older observation of the same
       content revision. Refuse it; replay the authenticated admitted cut. */
    int64_t replay=0,queue_changes=sqlite3_total_changes64(queue);
    assert(feedback.input.observation>corrected.observation &&
        r2_ci_job_enqueue(queue,&corrected,&replay)==-1 && !replay &&
        sqlite3_total_changes64(queue)==queue_changes &&
        scalar(queue,"SELECT count(*) FROM ci_job WHERE native_id=3;")==2);
    assert(!r2_ci_job_enqueue(queue,&feedback.input,&replay) && replay==feedback_job &&
        sqlite3_total_changes64(queue)==queue_changes &&
        scalar(queue,"SELECT count(*) FROM ci_job WHERE native_id=3;")==2);
    R2EvidenceScopedPage payload={0};
    assert(r2_ci_concept_selection_payload(&r.maintenance,work,queue,idx,&r.selection,2,reader,src,&payload)==R2_CI_CONCEPT_REFRESH_COMPLETE);
    assert(payload.page.count==1 && payload.page.records[0].id==3 &&
        r2_ci_field_text(&payload.page.records[0].fields[R2_EVIDENCE_LOG_PENDING_REPLY],"corrected inactive source"));
    r2_evidence_scoped_release(&payload);
    assert(sqlite3_total_changes(src)==sw);
    /* A further change between sweep and payload read is not silently
       substituted into the selected review. */
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='another correction' WHERE event_id=3;");
    assert(r2_ci_concept_selection_payload(&r.maintenance,work,queue,idx,&r.selection,2,reader,src,&payload)==R2_CI_CONCEPT_REFRESH_RETRY && !payload.page.records);
    /* The explicit legacy API remains registry-only. Its next source
       refresh cannot create another queue operation by itself. */
    assert(scalar(queue,"SELECT count(*) FROM ci_job WHERE native_id=3;")==2);
    r2_ci_recurrent_release_concept(&r);
    assert(r2_ci_recurrent_select_concept(&r,work,queue,idx,t.id,t.version)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    t.stage++;assert(!r2_ci_thread_save(work,idx,&t,NULL,NULL));
    assert(r2_ci_concept_selection_step(&r.maintenance,work,queue,idx,&r.selection,reader,src)==R2_CI_CONCEPT_REFRESH_RETRY);
    r2_ci_recurrent_release_concept(&r);
    assert(r2_ci_recurrent_select_concept(&r,work,queue,idx,t.id,t.version)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    for(size_t i=0;i<3;i++) {
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(&r.maintenance,work,queue,idx,&r.selection,reader,NULL);
        assert(rc==(i==2?R2_CI_CONCEPT_REFRESH_COMPLETE:R2_CI_CONCEPT_REFRESH_PROGRESS));
    }
    assert(r.selection.review.review.incomplete &&
        r2_ci_concept_selection_payload(&r.maintenance,work,queue,idx,&r.selection,0,reader,src,&payload)==R2_CI_CONCEPT_REFRESH_UNAVAILABLE && !payload.page.records);
    r2_ci_recurrent_release_concept(&r);
    assert(r2_ci_recurrent_select_concept(&r,work,queue,idx,t.id,t.version)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    assert(r2_ci_concept_selection_step(&r.maintenance,work,queue,idx,&r.selection,reader,src)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    assert(!r2_ci_candidate_add(idx,candidate,&c,-1,reader,src));
    assert(r2_ci_concept_selection_step(&r.maintenance,work,queue,idx,&r.selection,reader,src)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    assert(r2_ci_concept_selection_step(&r.maintenance,work,queue,idx,&r.selection,reader,src)==R2_CI_CONCEPT_REFRESH_RETRY);
    r2_ci_recurrent_release_concept(&r);
    assert(r2_ci_recurrent_select_concept(&r,work,queue,idx,t.id,t.version)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    for(size_t i=0;i<3;i++) {
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(&r.maintenance,work,queue,idx,&r.selection,reader,src);
        assert(rc==(i==2?R2_CI_CONCEPT_REFRESH_COMPLETE:R2_CI_CONCEPT_REFRESH_PROGRESS));
    }
    R2CIThread previous=t;
    t.stage++;strcpy(t.note,"reconsidered the changed evidence; comparison remains unfinished");
    assert(r2_ci_concept_selection_save(&r.maintenance,work,queue,idx,&r.selection,&t)==R2_CI_CONCEPT_OK && t.version==previous.version+1);
    assert(r2_ci_concept_selection_save(&r.maintenance,work,queue,idx,&r.selection,&previous)==R2_CI_CONCEPT_RETRY);
    assert(r2_ci_concept_continuation(&r.maintenance,work,queue,idx,t.id,&continuation)==R2_CI_CONCEPT_OK &&
        !continuation.checkpoint_changed && !continuation.review_changed && !strcmp(continuation.thread.note,t.note));
    r2_ci_recurrent_release_concept(&r);
    /* A writer can advance the workspace while selection reviews the index.
       A stale version must be rejected before any cursor results escape. */
    SelectionRace race={0};
    assert(sqlite3_open(path,&race.writer)==SQLITE_OK);
    assert(sqlite3_trace_v2(idx,SQLITE_TRACE_STMT,advance_during_review,&race)==SQLITE_OK);
    R2CIConceptSelection stale={0};
    R2CIConceptRefreshResult rc=r2_ci_concept_selection_begin(&r.maintenance,work,queue,idx,t.id,t.version,&stale);
    assert(sqlite3_trace_v2(idx,0,NULL,NULL)==SQLITE_OK && sqlite3_close(race.writer)==SQLITE_OK);
    assert(race.fired && rc==R2_CI_CONCEPT_REFRESH_RETRY && !stale.thread &&
        !stale.refresh.sources.count && sqlite3_get_autocommit(work));
    assert(r2_ci_thread_load(work,t.id,&persisted)==1 && persisted.version==t.version+1);
    t=persisted;
    assert(r2_ci_concept_selection_begin(&r.maintenance,work,queue,idx,t.id,t.version,&stale)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    t.state=R2_CI_THREAD_COMPLETED;assert(!r2_ci_thread_save(work,idx,&t,NULL,NULL));
    R2CIConceptPage page={0};assert(!r2_ci_concept_page(&r.maintenance,work,queue,idx,0,INT64_MAX,8,&page) && !page.count);
    assert(scalar(work,"SELECT count(*) FROM ci_concept_checkpoint;")==3);
    assert(!sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !sqlite3_close(src) && !unlink(path));
    puts("Cognitive persistent concept continuation fixture passed.");return 0;
}
