#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_consolidation.h"
#include <assert.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(r2_ci_scalar(db,s,&n)==0);return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
typedef struct {sqlite3 *source,*index;} TargetSwap;
static int swap_target_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    TargetSwap *views=ctx;
    assert(sqlite3_get_autocommit(views->index));
    sql(views->index,"UPDATE ci_consolidation_meta SET token=randomblob(16);");
    return reader(views->source,owner,after,through,limit,out);
}
static R2CIRevision refresh(sqlite3 *index,sqlite3 *source,const R2EvidenceKey *k)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};assert(r2_ci_revision_refresh(index,k,reader,source,&r,&p)==0 && r.status==R2_CI_RESOLVED);
    r2_evidence_scoped_release(&p);return r;
}
static sqlite3 *clone(sqlite3 *db)
{
    sqlite3 *copy=NULL;
    assert(sqlite3_open(":memory:",&copy)==SQLITE_OK);
    sqlite3_backup *backup=sqlite3_backup_init(copy,"main",db,"main");
    assert(backup && sqlite3_backup_step(backup,-1)==SQLITE_DONE && !sqlite3_backup_finish(backup));
    return copy;
}
static void restored_claim_fork(sqlite3 *source,sqlite3 *index,const R2EvidenceKey *key)
{
    sqlite3 *new_source=clone(source),*new_index=clone(index),*old_source=clone(source),*old_index=clone(index),*queue=NULL;
    assert(!r2_ci_init(new_index) && !r2_ci_init(old_index));
    assert(!r2_ci_revision_init(new_index) && !r2_ci_revision_init(old_index));
    sql(new_source,"UPDATE r2_log_pending_conversations SET assistant_text='committed correction' WHERE event_id=1;");
    R2CIRevision admitted=refresh(new_index,new_source,key),old={0};
    assert(admitted.revision==2);
    assert(sqlite3_open(":memory:",&queue)==SQLITE_OK && !r2_ci_queue_init(queue,new_index));
    int64_t id=0;R2CIJob job={0},actual={0};
    assert(!r2_ci_job_enqueue(queue,&admitted,&id) && !r2_ci_job_claim(queue,id,&job));
    do {old=refresh(old_index,old_source,key);} while(old.observation<=admitted.observation);
    assert(old.revision<admitted.revision);
    assert(r2_ci_job_process_revised(queue,old_index,&job,reader,old_source,1)==-1 &&
        r2_ci_job_read(queue,id,&actual)==1 && r2_ci_job_same_claim(&job,&actual) &&
        scalar(queue,"SELECT count(*) FROM ci_job;")==1);
    /* Missing at the same content revision cannot dispose of the saved
       present receipt either. Use another independent stopped copy. */
    sqlite3 *missing_source=clone(old_source),*missing_index=clone(old_index);
    assert(!r2_ci_init(missing_index) && !r2_ci_revision_init(missing_index));
    sql(missing_source,"DELETE FROM r2_log_pending_conversations WHERE event_id=1; DELETE FROM r2_log_events WHERE id=1;");
    assert(r2_ci_job_process_revised(queue,missing_index,&job,reader,missing_source,1)==-1 &&
        r2_ci_job_read(queue,id,&actual)==1 && r2_ci_job_same_claim(&job,&actual));
    assert(!sqlite3_close(missing_index) && !sqlite3_close(missing_source));
    sql(old_source,"UPDATE r2_log_pending_conversations SET assistant_text='divergent correction' WHERE event_id=1;");
    old=refresh(old_index,old_source,key);
    assert(old.revision==admitted.revision && old.observation>admitted.observation &&
        !r2_ci_revision_matches(&old,&admitted));
    assert(r2_ci_job_process_revised(queue,old_index,&job,reader,old_source,1)==-1 &&
        r2_ci_job_read(queue,id,&actual)==1 && r2_ci_job_same_claim(&job,&actual) &&
        scalar(queue,"SELECT count(*) FROM ci_job;")==1);
    /* A direct successor transition cannot assert revision progress
       unsupported by observations, even if the new revision is valid
       in isolation. The admitted claim stays intact. */
    R2CIRevision impossible={0};
    R2CIRevision later=refresh(new_index,new_source,key);
    assert(later.revision==admitted.revision && later.observation>admitted.observation);
    int64_t other_id=0;R2CIJob other_job={0};
    /* The original claim can still complete against its real history. */
    assert(!r2_ci_job_process_revised(queue,new_index,&job,reader,new_source,1) &&
        r2_ci_job_read(queue,id,&actual)==1 && actual.state==R2_CI_JOB_ACKED &&
        scalar(new_index,"SELECT count(*) FROM ci_turn_receipt;")==1);
    sql(new_source,"UPDATE r2_log_pending_conversations SET assistant_text='next correction' WHERE event_id=1;");
    later=refresh(new_index,new_source,key);
    for(int i=0;i<3;i++) later=refresh(new_index,new_source,key);
    assert(!r2_ci_job_enqueue(queue,&later,&other_id) && !r2_ci_job_claim(queue,other_id,&other_job));
    impossible=later;impossible.revision++;impossible.digest[0]^=1;
    assert(r2_ci_job_input_valid(&impossible) && !r2_ci_revision_continues(&later,&impossible));
    assert(r2_ci_job_transition_revised(queue,&other_job,R2_CI_JOB_SUPERSEDED,0,&impossible)==-1 &&
        r2_ci_job_read(queue,other_id,&actual)==1 && r2_ci_job_same_claim(&other_job,&actual) &&
        scalar(queue,"SELECT count(*) FROM ci_job;")==2);
    assert(!sqlite3_close(queue) && !sqlite3_close(old_index) && !sqlite3_close(old_source) &&
        !sqlite3_close(new_index) && !sqlite3_close(new_source));
}
static void exit_after_successor(sqlite3_context *ctx,int argc,sqlite3_value **argv)
{
    (void)ctx;(void)argc;(void)argv;
    _exit(37);
}

static void interrupt_successor(const char *qpath,const char *ipath,const char *spath,int64_t id)
{
    pid_t child=fork();
    assert(child>=0);
    if(!child) {
        sqlite3 *queue=NULL,*index=NULL,*source=NULL;
        assert(!sqlite3_open(qpath,&queue) && !sqlite3_open(ipath,&index) &&
            !sqlite3_open_v2(spath,&source,SQLITE_OPEN_READONLY,NULL));
        sql(index,"PRAGMA foreign_keys=ON;");
        sql(queue,"PRAGMA journal_mode=WAL;");
        assert(!sqlite3_create_function_v2(queue,"fixture_exit",0,SQLITE_UTF8,NULL,
            exit_after_successor,NULL,NULL,NULL));
        sql(queue,"CREATE TEMP TRIGGER crash_successor AFTER INSERT ON main.ci_job "
            "BEGIN SELECT fixture_exit(); END;");
        R2CIJob claimed={0};
        assert(!r2_ci_job_claim(queue,id,&claimed));
        (void)r2_ci_job_process_revised(queue,index,&claimed,reader,source,1);
        _exit(93);
    }
    int status=0;
    assert(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==37);
}

int main(void)
{
    sqlite3 *source=NULL,*index=NULL,*queue=NULL,*other=NULL;
    char qpath[]="/tmp/r2-ci-queue-XXXXXX",ipath[]="/tmp/r2-ci-destination-XXXXXX";
    int fd=mkstemp(qpath);assert(fd>=0 && close(fd)==0);fd=mkstemp(ipath);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK);
    sql(source,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),"
        "(2,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'hello','reply'),(2,'hello','reply');");
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    assert(sqlite3_open(ipath,&index)==SQLITE_OK && r2_ci_init(index)==0 && r2_ci_revision_init(index)==0 && r2_ci_consolidation_init(index)==0);
    assert(sqlite3_open(qpath,&queue)==SQLITE_OK && r2_ci_queue_init(queue,index)==0 && r2_ci_queue_init(queue,index)==0);
    assert(r2_ci_queue_init(source,index)==-1 && r2_ci_queue_init(index,index)==-1);
    R2EvidenceKey k={g,R2_EVIDENCE_LIFE_LOG,1},k2={g,R2_EVIDENCE_LIFE_LOG,2};
    R2CIRevision a=refresh(index,source,&k),b=refresh(index,source,&k2);
    restored_claim_fork(source,index,&k);
    int writes=sqlite3_total_changes(source);int64_t id=0,id2=0,again=0,episode=0;
    R2EvidenceGeneration qt={0},it={0};
    assert(!r2_ci_queue_token(queue,&qt,&it));
    R2EvidenceGeneration wrong=qt;wrong.bytes[0]^=0xff;
    assert(r2_ci_job_enqueue_bound(queue,&wrong,&it,&a,&id)==-1 && !id);
    wrong=it;wrong.bytes[0]^=0xff;
    assert(r2_ci_job_enqueue_bound(queue,&qt,&wrong,&a,&id)==-1 && !id);
    assert(r2_ci_job_enqueue_bound(queue,&qt,NULL,&a,&id)==-1 && !id);
    assert(!scalar(queue,"SELECT count(*) FROM ci_job;") && sqlite3_get_autocommit(queue));
    /* Revalidate the same binding after insertion, even for a trigger
       that replaces queue metadata inside the transaction itself. */
    sql(queue,"CREATE TRIGGER replace_binding AFTER INSERT ON ci_job BEGIN UPDATE ci_queue_meta SET token=randomblob(16); END;");
    assert(r2_ci_job_enqueue_bound(queue,&qt,&it,&a,&id)==-1 && !id);
    R2EvidenceGeneration actual_q={0},actual_t={0};
    assert(!scalar(queue,"SELECT count(*) FROM ci_job;") && sqlite3_get_autocommit(queue) &&
        !r2_ci_queue_token(queue,&actual_q,&actual_t) &&
        !memcmp(qt.bytes,actual_q.bytes,16) && !memcmp(it.bytes,actual_t.bytes,16));
    sql(queue,"DROP TRIGGER replace_binding;");
    /* New admission must retain its exact observation and initial state.
       Re-admission of an existing content revision is a different case. */
    const char *admission_faults[]={
        "UPDATE ci_job SET observation=observation+1 WHERE id=new.id;",
        "UPDATE ci_job SET state=3 WHERE id=new.id;",
        "UPDATE ci_job SET attempt=attempt+1 WHERE id=new.id;",
        "UPDATE ci_job SET state=5,episode=999 WHERE id=new.id;"
    };
    for(size_t i=0;i<sizeof(admission_faults)/sizeof(admission_faults[0]);i++) {
        char *trigger=sqlite3_mprintf("CREATE TEMP TRIGGER distort_admission AFTER INSERT ON main.ci_job BEGIN %s END;",admission_faults[i]);
        assert(trigger);sql(queue,trigger);sqlite3_free(trigger);
        assert(r2_ci_job_enqueue_bound(queue,&qt,&it,&a,&id)==-1 && !id &&
            sqlite3_get_autocommit(queue) && !scalar(queue,"SELECT count(*) FROM ci_job;"));
        sql(queue,"DROP TRIGGER temp.distort_admission;");
    }
    assert(r2_ci_job_enqueue_bound(queue,&qt,&it,&a,&id)==0 && id>0);
    int changes=sqlite3_total_changes(queue);
    assert(r2_ci_job_enqueue(queue,&a,&again)==0 && again==id && sqlite3_total_changes(queue)==changes);
    assert(r2_ci_job_enqueue(queue,&b,&id2)==0 && id2!=id);
    R2CIJob job={0},stale={0},current={0};
    R2CIRevision observed_again=refresh(index,source,&k2);
    changes=sqlite3_total_changes(queue);
    assert(observed_again.observation>b.observation && r2_ci_revision_matches(&b,&observed_again) &&
        !r2_ci_job_enqueue(queue,&observed_again,&again) && again==id2 && sqlite3_total_changes(queue)==changes &&
        r2_ci_job_read(queue,id2,&current)==1 && current.input.observation==b.observation &&
        current.state==R2_CI_JOB_PENDING && !current.attempt);
    /* An independently restored earlier observation of identical
       content must not claim an admission recorded after that read.
       Later observations still reuse the original immutable receipt. */
    sqlite3 *replay_queue=NULL;
    assert(sqlite3_open(":memory:",&replay_queue)==SQLITE_OK && !r2_ci_queue_init(replay_queue,index));
    int64_t replay_job=0,older_job=0;
    assert(!r2_ci_job_enqueue(replay_queue,&observed_again,&replay_job) && replay_job>0);
    int replay_changes=sqlite3_total_changes(replay_queue);
    assert(r2_ci_job_enqueue(replay_queue,&b,&older_job)==-1 && !older_job &&
        sqlite3_get_autocommit(replay_queue) && sqlite3_total_changes(replay_queue)==replay_changes);
    assert(r2_ci_job_read(replay_queue,replay_job,&current)==1 &&
        current.input.observation==observed_again.observation && current.state==R2_CI_JOB_PENDING);
    assert(!r2_ci_job_enqueue(replay_queue,&observed_again,&older_job) && older_job==replay_job &&
        sqlite3_total_changes(replay_queue)==replay_changes);
    assert(sqlite3_close(replay_queue)==SQLITE_OK);
    assert(r2_ci_job_claim_bound(queue,id,&qt,&wrong,R2_CI_JOB_PENDING,&job)==-1 && !job.id);
    assert(r2_ci_job_claim_bound(queue,id,&qt,&it,R2_CI_JOB_DEFERRED,&job)==-1 && !job.id);
    sql(queue,"CREATE TRIGGER replace_claim_target AFTER UPDATE OF state ON ci_job "
        "WHEN new.state=2 BEGIN UPDATE ci_queue_meta SET target=randomblob(16); END;");
    assert(r2_ci_job_claim_bound(queue,id,&qt,&it,R2_CI_JOB_PENDING,&job)==-1 && !job.id);
    assert(r2_ci_job_read(queue,id,&current)==1 && current.state==R2_CI_JOB_PENDING && !current.attempt &&
        !memcmp(current.target.bytes,it.bytes,16));
    sql(queue,"DROP TRIGGER replace_claim_target;");
    sql(queue,"CREATE TEMP TRIGGER alter_owner AFTER INSERT ON main.ci_job_claim_owner "
        "BEGIN UPDATE ci_job_claim_owner SET attempt=attempt+1 WHERE job=new.job; END;");
    assert(r2_ci_job_claim_owned(queue,id,&qt,&it,R2_CI_JOB_PENDING,&qt,&job)==-1 && !job.id &&
        r2_ci_job_read(queue,id,&current)==1 && current.state==R2_CI_JOB_PENDING && !current.attempt &&
        !scalar(queue,"SELECT count(*) FROM ci_job_claim_owner;"));
    sql(queue,"DROP TRIGGER temp.alter_owner;");
    sql(queue,"CREATE TEMP TRIGGER distort_claim_observation AFTER UPDATE OF state ON main.ci_job "
        "WHEN new.state=2 BEGIN UPDATE ci_job SET observation=observation+1 WHERE id=new.id; END;");
    assert(r2_ci_job_claim_bound(queue,id,&qt,&it,R2_CI_JOB_PENDING,&job)==-1 && !job.id &&
        sqlite3_get_autocommit(queue) && r2_ci_job_read(queue,id,&current)==1 &&
        current.state==R2_CI_JOB_PENDING && !current.attempt && current.input.observation==a.observation);
    sql(queue,"DROP TRIGGER temp.distort_claim_observation;");
    assert(r2_ci_job_claim_bound(queue,id,&qt,&it,R2_CI_JOB_PENDING,&job)==0 && job.attempt==1);
    R2CIJob substituted=job;
    ++substituted.input.observation;
    assert(!r2_ci_job_same_claim(&job,&substituted) && r2_ci_job_defer(queue,&substituted)==-1 &&
        r2_ci_job_read(queue,id,&current)==1 && r2_ci_job_same_claim(&job,&current));
    sql(queue,"CREATE TEMP TRIGGER distort_transition_observation AFTER UPDATE OF state ON main.ci_job "
        "WHEN new.state=3 BEGIN UPDATE ci_job SET observation=observation+1 WHERE id=new.id; END;");
    assert(r2_ci_job_defer(queue,&job)==-1 && sqlite3_get_autocommit(queue) &&
        r2_ci_job_read(queue,id,&current)==1 && r2_ci_job_same_claim(&job,&current) &&
        current.input.observation==job.input.observation);
    sql(queue,"DROP TRIGGER temp.distort_transition_observation;");
    assert(r2_ci_job_claim(queue,id,&stale)==-1 && r2_ci_job_ack(queue,index,&job)==-1);
    assert(sqlite3_open(":memory:",&other)==SQLITE_OK && r2_ci_init(other)==0 && r2_ci_revision_init(other)==0 && r2_ci_consolidation_init(other)==0);
    assert(r2_ci_queue_init(queue,other)==-1 && r2_ci_job_process(queue,other,&job,reader,source)==-1 && sqlite3_close(other)==SQLITE_OK);
    TargetSwap swap={source,index};R2CIRevision after={0};
    assert(r2_ci_job_process(queue,index,&job,swap_target_reader,&swap)==-1);
    assert(r2_ci_revision_read(index,&k,&after)==1 && after.observation==a.observation &&
        !scalar(index,"SELECT count(*) FROM ci_episode;") &&
        !scalar(index,"SELECT count(*) FROM ci_turn_receipt;"));
    sqlite3_stmt *restore=NULL;
    assert(sqlite3_prepare_v2(index,"UPDATE ci_consolidation_meta SET token=?1;",-1,&restore,NULL)==SQLITE_OK &&
        sqlite3_bind_blob(restore,1,it.bytes,16,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_step(restore)==SQLITE_DONE && !sqlite3_finalize(restore));
    sql(index,"CREATE TRIGGER replace_revision_target AFTER UPDATE ON ci_source_revision "
        "BEGIN UPDATE ci_consolidation_meta SET token=randomblob(16); END;");
    assert(r2_ci_job_process(queue,index,&job,reader,source)==-1);
    assert(r2_ci_revision_read(index,&k,&after)==1 && after.observation==a.observation &&
        !r2_ci_consolidation_token(index,&actual_t) && !memcmp(actual_t.bytes,it.bytes,16));
    sql(index,"DROP TRIGGER replace_revision_target;");
    sql(index,"CREATE TRIGGER replace_receipt_target AFTER INSERT ON ci_turn_receipt "
        "BEGIN UPDATE ci_consolidation_meta SET token=randomblob(16); END;");
    assert(r2_ci_job_process(queue,index,&job,reader,source)==-1);
    assert(!scalar(index,"SELECT count(*) FROM ci_episode;") && !scalar(index,"SELECT count(*) FROM ci_turn_receipt;") &&
        !r2_ci_consolidation_token(index,&actual_t) && !memcmp(actual_t.bytes,it.bytes,16));
    sql(index,"DROP TRIGGER replace_receipt_target;");
    /* A new receipt is not valid if the observed revision changes
       inside the publication transaction, even with a valid anchor. */
    const char *revision_faults[]={
        "UPDATE ci_source_revision SET observation=observation+1,revision=revision+1,digest=randomblob(32) WHERE owner=2 AND native_id=1;",
        "UPDATE ci_source_revision SET status=5 WHERE owner=2 AND native_id=1;",
        "UPDATE ci_source_revision SET digest=randomblob(32) WHERE owner=2 AND native_id=1;",
        "UPDATE ci_source_revision SET observation=observation-1 WHERE owner=2 AND native_id=1;",
        "DELETE FROM ci_source_revision WHERE owner=2 AND native_id=1;"
    };
    for(size_t i=0;i<sizeof(revision_faults)/sizeof(revision_faults[0]);i++) {
        char *trigger=sqlite3_mprintf("CREATE TEMP TRIGGER alter_receipt_revision AFTER INSERT ON main.ci_turn_receipt "
            "BEGIN %s END;",revision_faults[i]);
        assert(trigger);sql(index,trigger);sqlite3_free(trigger);
        R2CIRevision before_fault={0};
        assert(r2_ci_revision_read(index,&k,&before_fault)==1);
        assert(r2_ci_job_process(queue,index,&job,reader,source)==-1 &&
            sqlite3_get_autocommit(index) && sqlite3_get_autocommit(queue));
        assert(!scalar(index,"SELECT count(*) FROM ci_episode;") &&
            !scalar(index,"SELECT count(*) FROM ci_member;") &&
            !scalar(index,"SELECT count(*) FROM ci_ref;") &&
            !scalar(index,"SELECT count(*) FROM ci_turn_receipt;"));
        assert(r2_ci_job_read(queue,id,&current)==1 && r2_ci_job_same_claim(&job,&current) &&
            r2_ci_revision_read(index,&k,&after)==1 && after.observation==before_fault.observation+1 &&
            r2_ci_revision_matches(&a,&after) && sqlite3_total_changes(source)==writes);
        sql(index,"DROP TRIGGER temp.alter_receipt_revision;");
    }
    sql(index,"CREATE TRIGGER block_receipt BEFORE INSERT ON ci_turn_receipt BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_job_process(queue,index,&job,reader,source)==-1);
    assert(scalar(index,"SELECT count(*) FROM ci_episode;")==0 && scalar(index,"SELECT count(*) FROM ci_ref;")==0);
    assert(r2_ci_job_read(queue,id,&current)==1 && current.state==R2_CI_JOB_CLAIMED);
    sql(index,"DROP TRIGGER block_receipt;");
    sql(queue,"CREATE TRIGGER block_ack BEFORE UPDATE ON ci_job WHEN new.state=5 BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_job_process(queue,index,&job,reader,source)==-1);
    assert(scalar(index,"SELECT count(*) FROM ci_episode;")==1 && scalar(index,"SELECT count(*) FROM ci_turn_receipt;")==1);
    assert(r2_ci_receipt_read(index,&a,&episode)==1 && episode>0);
    assert(r2_ci_job_read(queue,id,&current)==1 && current.state==R2_CI_JOB_CLAIMED);
    sql(queue,"DROP TRIGGER block_ack;");
    sql(queue,"CREATE TEMP TRIGGER distort_ack_observation AFTER UPDATE OF state ON main.ci_job "
        "WHEN new.state=5 BEGIN UPDATE ci_job SET observation=observation+1 WHERE id=new.id; END;");
    changes=sqlite3_total_changes(index);
    assert(r2_ci_job_ack(queue,index,&job)==-1 && sqlite3_get_autocommit(queue) &&
        r2_ci_job_read(queue,id,&current)==1 && r2_ci_job_same_claim(&job,&current) &&
        current.input.observation==job.input.observation && sqlite3_total_changes(index)==changes);
    sql(queue,"DROP TRIGGER temp.distort_ack_observation;");stale=job;
    assert(sqlite3_close(queue)==SQLITE_OK && sqlite3_close(index)==SQLITE_OK);
    assert(sqlite3_open(qpath,&queue)==SQLITE_OK && sqlite3_open(ipath,&index)==SQLITE_OK && r2_ci_init(index)==0 && r2_ci_consolidation_init(index)==0 && r2_ci_queue_init(queue,index)==0);
    /* Explicit recovery after old worker stopped. Receipt survives both file reopens. */
    assert(r2_ci_job_read(queue,id,&job)==1 && r2_ci_job_defer(queue,&job)==0 && r2_ci_job_claim(queue,id,&job)==0 && job.attempt==2);
    assert(r2_ci_job_ack(queue,index,&stale)==-1 && r2_ci_job_process(queue,index,&stale,reader,source)==-1);
    changes=sqlite3_total_changes(index);
    assert(r2_ci_job_process(queue,index,&job,reader,NULL)==0 && sqlite3_total_changes(index)==changes);
    assert(r2_ci_job_read(queue,id,&current)==1 && current.state==R2_CI_JOB_ACKED && current.episode==episode);
    assert(r2_ci_job_claim(queue,id,&stale)==-1 && r2_ci_job_enqueue(queue,&a,&again)==0 && again==id);
    assert(r2_ci_job_claim(queue,id2,&job)==0 && r2_ci_job_process(queue,index,&job,reader,NULL)==1);
    assert(r2_ci_job_read(queue,id2,&current)==1 && current.state==R2_CI_JOB_DEFERRED);
    assert(sqlite3_total_changes(source)==writes);
    sql(source,"UPDATE r2_log_pending_conversations SET assistant_text='corrected' WHERE event_id=2;");
    assert(r2_ci_job_claim(queue,id2,&job)==0);
    sql(queue,"CREATE TRIGGER block_successor BEFORE INSERT ON ci_job "
        "WHEN new.native_id=2 AND new.revision=2 BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_job_process_revised(queue,index,&job,reader,source,1)==-1);
    assert(r2_ci_job_read(queue,id2,&current)==1 && r2_ci_job_same_claim(&job,&current) &&
        scalar(queue,"SELECT count(*) FROM ci_job WHERE native_id=2;")==1);
    sql(queue,"DROP TRIGGER block_successor;");
    assert(r2_ci_job_process_revised(queue,index,&job,reader,source,1)==2);
    assert(r2_ci_job_read(queue,id2,&current)==1 && current.state==R2_CI_JOB_SUPERSEDED && !current.episode);
    again=scalar(queue,"SELECT id FROM ci_job WHERE native_id=2 AND revision=2 AND state=1;");
    changes=sqlite3_total_changes(queue);
    int64_t replay=0;
    b=refresh(index,source,&k2);
    assert(again>0 && again!=id2 && b.revision==2 && r2_ci_job_enqueue(queue,&b,&replay)==0 &&
        again==replay && sqlite3_total_changes(queue)==changes);
    assert(r2_ci_job_claim(queue,again,&job)==0 && r2_ci_job_process(queue,index,&job,reader,source)==0);
    assert(r2_ci_job_read(queue,again,&current)==1 && current.episode!=episode && scalar(index,"SELECT count(*) FROM ci_episode;")==2);
    sql(source,"UPDATE r2_log_pending_conversations SET assistant_text='new reply' WHERE event_id=1;");
    a=refresh(index,source,&k);assert(a.revision==2 && r2_ci_job_enqueue(queue,&a,&again)==0 && again!=id);
    assert(r2_ci_job_claim(queue,again,&job)==0 && r2_ci_job_process(queue,index,&job,reader,source)==0);
    assert(r2_ci_job_read(queue,again,&current)==1 && current.episode==episode && scalar(index,"SELECT count(*) FROM ci_episode;")==2 && scalar(index,"SELECT count(*) FROM ci_turn_receipt;")==3);
    /* Kill the worker from inside the actual queue transaction after
       the provisional successor INSERT. The source revision was
       committed separately. Reopening must see neither queue mutation. */
    int64_t anchor_before=0,interrupted=0;
    assert(r2_ci_receipt_read(index,&b,&anchor_before)==1 && anchor_before>0);
    sql(source,"UPDATE r2_log_pending_conversations SET assistant_text='staged edit' WHERE event_id=2;");
    R2CIRevision staged=refresh(index,source,&k2);
    assert(staged.revision==3 && !r2_ci_job_enqueue(queue,&staged,&interrupted));
    sql(source,"UPDATE r2_log_pending_conversations SET assistant_text='edit during retry' WHERE event_id=2;");
    char spath[]="/tmp/r2-ci-native-XXXXXX";
    fd=mkstemp(spath);assert(fd>=0 && !close(fd));
    sqlite3 *source_copy=NULL;assert(!sqlite3_open(spath,&source_copy));
    sqlite3_backup *copy=sqlite3_backup_init(source_copy,"main",source,"main");
    assert(copy && sqlite3_backup_step(copy,-1)==SQLITE_DONE && !sqlite3_backup_finish(copy));
    assert(!sqlite3_close(source_copy) && !sqlite3_close(source) &&
        !sqlite3_close(queue) && !sqlite3_close(index));
    interrupt_successor(qpath,ipath,spath,interrupted);
    assert(!sqlite3_open(qpath,&queue) && !sqlite3_open(ipath,&index) &&
        !sqlite3_open_v2(spath,&source,SQLITE_OPEN_READONLY,NULL));
    sql(index,"PRAGMA foreign_keys=ON;");
    R2CIRevision latest={0};
    assert(r2_ci_job_read(queue,interrupted,&current)==1 && current.state==R2_CI_JOB_CLAIMED &&
        current.attempt==1 && scalar(queue,"SELECT count(*) FROM ci_job WHERE native_id=2 AND revision=4;")==0 &&
        r2_ci_revision_read(index,&k2,&latest)==1 && latest.revision==4 &&
        r2_ci_receipt_read(index,&latest,&episode)==0);
    /* waitpid established that the old worker released ownership. */
    assert(!r2_ci_job_defer(queue,&current) && !r2_ci_job_claim(queue,interrupted,&job) &&
        r2_ci_job_process_revised(queue,index,&job,reader,source,1)==2);
    int64_t recovered=scalar(queue,"SELECT id FROM ci_job WHERE native_id=2 AND revision=4 AND state=1;");
    assert(recovered>0 && !r2_ci_job_claim(queue,recovered,&job) &&
        !r2_ci_job_process_revised(queue,index,&job,reader,source,1) &&
        r2_ci_receipt_read(index,&latest,&episode)==1 && episode==anchor_before &&
        scalar(index,"SELECT count(*) FROM ci_episode;")==2);
    /* Both complete revisions may already be pending when a restoration
       exposes conflicting archive and staging rows. Neither can retire
       the only retry opportunity before the archive is consistent. */
    assert(!sqlite3_close(source) && !sqlite3_open(spath,&source));
    sql(source,"UPDATE r2_log_pending_conversations SET assistant_text='first queued edit' WHERE event_id=2;");
    R2CIRevision first=refresh(index,source,&k2);
    int64_t first_id=0,second_id=0,repaired_id=0;
    assert(first.revision==5 && !r2_ci_job_enqueue(queue,&first,&first_id));
    sql(source,"UPDATE r2_log_pending_conversations SET assistant_text='second queued edit' WHERE event_id=2;");
    R2CIRevision second=refresh(index,source,&k2);
    assert(second.revision==6 && !r2_ci_job_enqueue(queue,&second,&second_id));
    sql(source,"INSERT INTO r2_log_conversations VALUES(1,2,'hello','old archive');");
    assert(!r2_ci_job_claim(queue,first_id,&job) &&
        r2_ci_job_process_revised(queue,index,&job,reader,source,1)==1);
    assert(!r2_ci_job_claim(queue,second_id,&job) &&
        r2_ci_job_process_revised(queue,index,&job,reader,source,1)==1);
    assert(scalar(queue,"SELECT count(*) FROM ci_job WHERE native_id=2 AND state=3;")==2 &&
        !scalar(queue,"SELECT count(*) FROM ci_job WHERE native_id=2 AND revision>6;") &&
        !r2_ci_receipt_read(index,&first,&episode) && !r2_ci_receipt_read(index,&second,&episode));
    sql(source,"UPDATE r2_log_conversations SET assistant_text='second queued edit' WHERE event_id=2;");
    assert(!r2_ci_job_claim(queue,first_id,&job) &&
        r2_ci_job_process_revised(queue,index,&job,reader,source,1)==2);
    R2CIRevision repaired={0};
    assert(r2_ci_revision_read(index,&k2,&repaired)==1 && repaired.revision==8);
    repaired_id=scalar(queue,"SELECT id FROM ci_job WHERE native_id=2 AND revision=8 AND state=1;");
    assert(repaired_id>0 && !r2_ci_job_claim(queue,second_id,&job) &&
        r2_ci_job_process_revised(queue,index,&job,reader,source,1)==2);
    assert(scalar(queue,"SELECT id FROM ci_job WHERE native_id=2 AND revision=8 AND state=1;")==repaired_id);
    assert(!r2_ci_job_claim(queue,repaired_id,&job) && !r2_ci_job_process_revised(queue,index,&job,reader,source,1) &&
        r2_ci_receipt_read(index,&repaired,&episode)==1 && episode==anchor_before &&
        scalar(index,"SELECT count(*) FROM ci_episode;")==2);
    /* A later standalone or older binary claim increments the attempt.
       An old proof on the same job cannot authorize releasing it. */
    sql(source,"UPDATE r2_log_pending_conversations SET assistant_text='new complete repair' WHERE event_id=2;"
        "UPDATE r2_log_conversations SET assistant_text='new complete repair' WHERE event_id=2;");
    R2CIRevision newer=refresh(index,source,&k2);
    int64_t next_job=0;
    assert(!r2_ci_job_enqueue(queue,&newer,&next_job) &&
        !r2_ci_job_claim_owned(queue,next_job,&qt,&it,R2_CI_JOB_PENDING,&qt,&job) &&
        r2_ci_job_owner_tx(queue,next_job,1,&qt,0)==1 && !r2_ci_job_defer(queue,&job) &&
        !r2_ci_job_claim(queue,next_job,&stale) && stale.attempt==2 &&
        r2_ci_job_transition_owned(queue,&stale,R2_CI_JOB_DEFERRED,0,NULL,&qt)==1 &&
        r2_ci_job_read(queue,next_job,&current)==1 && r2_ci_job_same_claim(&stale,&current));
    assert(!sqlite3_close(queue) && !sqlite3_close(index) && !sqlite3_close(source) &&
        !unlink(qpath) && !unlink(ipath) && !unlink(spath));
    puts("Cognitive intermediate consolidation fixture passed.");return 0;
}
