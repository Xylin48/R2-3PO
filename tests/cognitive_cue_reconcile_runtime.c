#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_formation_result.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t v=-1;assert(!r2_ci_scalar(db,s,&v));return v;}
static int64_t candidate(sqlite3 *db,R2EvidenceGeneration g,int n)
{
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1},b={g,R2_EVIDENCE_LIFE_LOG,2};
    char scope[64];assert(snprintf(scope,sizeof(scope),"fixture scope %d",n)>0);
    int64_t id=0;
    sql(db,"BEGIN IMMEDIATE;");
    assert(!r2_ci_candidate_create_tx(db,&a,&b,"fixture relation",scope,&id) && id>0);
    sql(db,"COMMIT;");return id;
}
/* Simulate a durable legacy formation receipt, not a new observation or
 * inference. A null proposal still records the compared source pair. */
static void formation(sqlite3 *db,R2EvidenceGeneration queue,int64_t offer,
    R2EvidenceGeneration g,int64_t a,int64_t b,int eager)
{
    sql(db,"BEGIN IMMEDIATE;");
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_formation_result(queue,offer,generation,prior_id,turn_id,"
        "prior_observation,prior_revision,prior_digest,turn_observation,turn_revision,turn_digest,"
        "candidate,prior_offset,prior_length,turn_offset,turn_length) "
        "VALUES(?1,?2,?3,?4,?5,1,1,zeroblob(32),1,1,zeroblob(32),NULL,0,0,0,0);",
        -1,&st,NULL)==SQLITE_OK);
    assert(sqlite3_bind_blob(st,1,queue.bytes,16,SQLITE_TRANSIENT)==SQLITE_OK);
    assert(sqlite3_bind_int64(st,2,offer)==SQLITE_OK);
    assert(sqlite3_bind_blob(st,3,g.bytes,16,SQLITE_TRANSIENT)==SQLITE_OK);
    assert(sqlite3_bind_int64(st,4,a)==SQLITE_OK && sqlite3_bind_int64(st,5,b)==SQLITE_OK);
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
    if(eager) {
        R2EvidenceKey anchor={g,R2_EVIDENCE_LIFE_LOG,a},source={g,R2_EVIDENCE_LIFE_LOG,b};
        assert(!r2_ci_candidate_cues_add_tx(db,&queue,offer,&anchor,&source));
    }
    sql(db,"COMMIT;");
}
static void coverage(sqlite3 *db,int64_t id,int expected_pending,int expected_older)
{
    int pending=-1,older=-1;
    sql(db,"BEGIN;");
    assert(!r2_ci_cue_coverage_tx(db,id,&pending,&older));
    assert(pending==expected_pending && older==expected_older);
    sql(db,"COMMIT;");
}
int main(void)
{
    char path[]="/tmp/r2-ci-cue-reconcile-XXXXXX";
    int fd=mkstemp(path);assert(fd>=0 && !close(fd));sqlite3 *db=NULL;
    R2EvidenceGeneration g={0},q={0},behind={0},other={0};
    memset(g.bytes,7,16);memset(q.bytes,8,16);memset(behind.bytes,1,16);memset(other.bytes,9,16);
    assert(!sqlite3_open(path,&db) && !r2_ci_init(db) && !r2_ci_candidate_init(db) && !r2_ci_formation_index_init(db));
    /* Recreate the old additive-schema boundary before any event exists. */
    sql(db,"DROP TRIGGER ci_cue_event_capture;DROP TABLE ci_cue_reconcile_candidate;"
        "DROP TABLE ci_cue_reconcile_state;DROP TABLE ci_cue_event;");
    for(int i=1;i<=7;i++) assert(candidate(db,g,i)==i);
    for(int i=1;i<=10;i++) formation(db,q,i,g,1,i+2,1);
    assert(scalar(db,"SELECT count(*) FROM ci_candidate_cue;")==40 &&
        !scalar(db,"SELECT count(*) FROM ci_candidate_cue WHERE candidate=1;"));
    coverage(db,1,1,0);
    assert(!r2_ci_cue_reconcile_init(db));
    R2CICueReconcile step={0};
    assert(r2_ci_cue_reconcile_step(db,&step)==1 && step.bootstrap && step.visited==4);
    /* New receipt ordered behind the migration key must still be captured. */
    formation(db,behind,1,g,1,15,0);
    assert(scalar(db,"SELECT count(*) FROM ci_cue_event;")==5);
    assert(!sqlite3_close(db) && !sqlite3_open(path,&db) && !r2_ci_init(db) && !r2_ci_formation_index_init(db));
    assert(r2_ci_cue_reconcile_step(db,&step)==1 && step.bootstrap && step.visited==4);
    assert(r2_ci_cue_reconcile_step(db,&step)==1 && step.bootstrap && step.visited==2);
    assert(scalar(db,"SELECT count(*) FROM ci_cue_event;")==11 &&
        scalar(db,"SELECT boot_done FROM ci_cue_reconcile_state;")==1);
    formation(db,q,11,g,1,2,0); /* candidate's other endpoint, excluded */
    formation(db,q,12,g,2,16,0); /* reverse endpoint is a valid anchor */
    formation(db,q,13,g,1,3,0); /* already known cue identity */
    formation(db,q,14,other,1,3,0); /* same numeric IDs, different owner generation */
    coverage(db,1,1,0);
    assert(r2_ci_cue_reconcile_step(db,&step)==1 && step.candidate==1 && step.visited==4 && !step.bootstrap);
    assert(!sqlite3_close(db) && !sqlite3_open(path,&db) && !r2_ci_init(db) && !r2_ci_formation_index_init(db));
    assert(r2_ci_cue_reconcile_step(db,&step)==1 && step.candidate==2 && step.visited==4);
    /* A candidate-specific error cannot prevent later candidates from
       reconciling. Both its event cursor and cue inserts still roll back. */
    sql(db,"CREATE TRIGGER fail_cue BEFORE INSERT ON ci_candidate_cue WHEN NEW.candidate=3 "
        "BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_cue_reconcile_step(db,&step)==-1 && step.candidate==3 && !step.visited);
    assert(scalar(db,"SELECT candidate_after FROM ci_cue_reconcile_state;")==3 &&
        scalar(db,"SELECT candidate_through FROM ci_cue_reconcile_state;")==7 &&
        !scalar(db,"SELECT count(*) FROM ci_cue_reconcile_candidate WHERE candidate=3;") &&
        !scalar(db,"SELECT count(*) FROM ci_candidate_cue WHERE candidate=3;"));
    coverage(db,3,1,0);
    /* Restart after the failed visit, then append a candidate. Neither
       operation extends the current round or discards the failed work. */
    assert(!sqlite3_close(db) && !sqlite3_open(path,&db) && !r2_ci_init(db) && !r2_ci_formation_index_init(db));
    assert(candidate(db,g,8)==8);
    for(int i=4;i<=7;i++) assert(r2_ci_cue_reconcile_step(db,&step)==1 && step.candidate==i);
    assert(r2_ci_cue_reconcile_step(db,&step)==0 &&
        !scalar(db,"SELECT candidate_after FROM ci_cue_reconcile_state;") &&
        !scalar(db,"SELECT candidate_through FROM ci_cue_reconcile_state;"));
    assert(!scalar(db,"SELECT count(*) FROM ci_cue_reconcile_candidate WHERE candidate=8;"));
    sql(db,"DROP TRIGGER fail_cue;");
    sql(db,"CREATE TRIGGER rewind_cursor AFTER INSERT ON ci_cue_reconcile_candidate WHEN NEW.candidate=3 "
        "BEGIN UPDATE ci_cue_reconcile_candidate SET after_event=0 WHERE candidate=3; END;");
    for(int i=1;i<=2;i++) assert(r2_ci_cue_reconcile_step(db,&step)==1 && step.candidate==i);
    assert(r2_ci_cue_reconcile_step(db,&step)==-1 && step.candidate==3);
    assert(scalar(db,"SELECT candidate_after FROM ci_cue_reconcile_state;")==3 &&
        !scalar(db,"SELECT count(*) FROM ci_cue_reconcile_candidate WHERE candidate=3;") &&
        !scalar(db,"SELECT count(*) FROM ci_candidate_cue WHERE candidate=3;"));
    sql(db,"DROP TRIGGER rewind_cursor;");
    for(int i=4;i<=8;i++) assert(r2_ci_cue_reconcile_step(db,&step)==1 && step.candidate==i);
    assert(r2_ci_cue_reconcile_step(db,&step)==0);
    for(int i=1;i<=3;i++) assert(r2_ci_cue_reconcile_step(db,&step)==1 && step.candidate==i);
    assert(scalar(db,"SELECT after_event FROM ci_cue_reconcile_candidate WHERE candidate=3;")>0);
    for(int i=0;i<64;i++) assert(r2_ci_cue_reconcile_step(db,&step)>=0 && step.visited<=R2_CI_CUE_RECONCILE_BATCH);
    assert(scalar(db,"SELECT count(*) FROM ci_candidate_cue;")==96);
    for(int i=1;i<=8;i++) coverage(db,i,0,1);
    assert(!scalar(db,"SELECT count(*) FROM ci_candidate_evidence;"));
    assert(!scalar(db,"SELECT count(*) FROM ci_candidate_cue q JOIN ci_ref r ON q.source=r.id WHERE r.native_id=2;"));
    assert(scalar(db,"SELECT count(*) FROM ci_candidate_cue q JOIN ci_ref r ON q.source=r.id WHERE r.native_id=16;")==8);
    /* Reopening and cycling an unchanged inventory must not add votes,
       cues or sequence identities, even after the newest-eight overflow. */
    assert(!sqlite3_close(db) && !sqlite3_open(path,&db) && !r2_ci_init(db) && !r2_ci_formation_index_init(db));
    for(int i=0;i<20;i++) assert(r2_ci_cue_reconcile_step(db,&step)>=0 && !step.visited);
    assert(scalar(db,"SELECT count(*) FROM ci_candidate_cue;")==96 && scalar(db,"SELECT count(*) FROM ci_cue_event;")==15);
    /* Traversal is over every durable cue, not just the recent window. */
    sql(db,"BEGIN;");
    R2CIComparisonCue first={0},next={0};
    assert(r2_ci_candidate_cue_seek_tx(db,8,0,&first)==1);
    next=first;int64_t prior=first.id;
    for(int i=1;i<12;i++) {
        assert(r2_ci_candidate_cue_seek_tx(db,8,prior,&next)==1 && next.id>prior);
        prior=next.id;
    }
    assert(r2_ci_candidate_cue_seek_tx(db,8,prior,&next)==1 && next.id==first.id);
    sql(db,"COMMIT;");
    formation(db,q,15,other,2,17,0);coverage(db,1,0,1);
    formation(db,q,16,g,1,18,0);coverage(db,1,1,1);
    for(int i=0;i<24;i++) assert(r2_ci_cue_reconcile_step(db,&step)>=0);
    for(int i=1;i<=8;i++) coverage(db,i,0,1);
    assert(scalar(db,"SELECT count(*) FROM ci_candidate_cue;")==104);
    sql(db,"BEGIN;UPDATE ci_cue_reconcile_candidate SET after_event=9223372036854775807 WHERE candidate=1;");
    int pending=0,older=0;
    assert(r2_ci_cue_coverage_tx(db,1,&pending,&older)==-1);
    sql(db,"ROLLBACK;");
    /* Corrupted latest provenance is not silently hidden by an INNER JOIN. */
    sql(db,"BEGIN;UPDATE ci_candidate_cue SET offer=11 WHERE id=(SELECT max(id) FROM ci_candidate_cue WHERE candidate=8);");
    R2CIComparisonCue cues[R2_CI_CUE_WINDOW]={0};size_t n=0;
    assert(r2_ci_candidate_cues_tx(db,8,cues,&n)==-1);
    sql(db,"ROLLBACK;");
    /* Each earlier queue could retain the same excluded endpoint pair.
       Bound examined rows, not merely eligible results, and advance over
       those rows without creating cues or support votes. */
    int64_t start=scalar(db,"SELECT max(id) FROM ci_cue_event;");
    assert(scalar(db,"SELECT after_event FROM ci_cue_reconcile_candidate WHERE candidate=1;")==start);
    for(int i=0;i<2*R2_CI_CUE_EXAMINE_BATCH+1;i++) {
        R2EvidenceGeneration prior_queue={0};
        memset(prior_queue.bytes,32+i,16);
        formation(db,prior_queue,1,g,1,2,0);
    }
    coverage(db,1,1,1); /* bounded page cannot yet certify the tail */
    for(int i=1;i<=2;i++) {
        sql(db,"BEGIN IMMEDIATE;");
        assert(!r2_ci_cue_reconcile_apply_tx(db,1,0,&step) && !step.visited &&
            scalar(db,"SELECT after_event FROM ci_cue_reconcile_candidate WHERE candidate=1;")==start+i*R2_CI_CUE_EXAMINE_BATCH);
        sql(db,"COMMIT;");
        assert(scalar(db,"SELECT count(*) FROM ci_candidate_cue;")==104);
    }
    coverage(db,1,0,1); /* the remaining one excluded pair is fully known */
    formation(db,q,17,g,1,19,0);
    coverage(db,1,1,1);
    sql(db,"BEGIN IMMEDIATE;");
    assert(!r2_ci_cue_reconcile_apply_tx(db,1,0,&step) && step.visited==1 &&
        scalar(db,"SELECT after_event FROM ci_cue_reconcile_candidate WHERE candidate=1;")==
        scalar(db,"SELECT max(id) FROM ci_cue_event;"));
    sql(db,"COMMIT;");
    coverage(db,1,0,1);
    assert(scalar(db,"SELECT count(*) FROM ci_candidate_cue;")==105 &&
        !scalar(db,"SELECT count(*) FROM ci_candidate_evidence;") &&
        !scalar(db,"SELECT count(*) FROM ci_candidate_cue c JOIN ci_ref r ON c.source=r.id WHERE r.native_id=2;"));
    assert(!sqlite3_close(db) && !unlink(path));
    puts("Native durable comparison reconciliation fixture passed.");return 0;
}
