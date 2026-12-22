#define _POSIX_C_SOURCE 200809L
#include "r2_ci_single_file_scheduler_experiment.h"
#include "r2_ci_single_file_manifest_experiment.h"
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_formation_model.h"
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>

/* Read-only binding probe. All expected values come from the detached
 * assembly report; never read expectations from the file under test.
 * Exercise mode uses private SQLite fixtures and never launches R2. */
static int digit(int c)
{
    if(c>='0' && c<='9') return c-'0';
    if(c>='a' && c<='f') return c-'a'+10;
    if(c>='A' && c<='F') return c-'A'+10;
    return -1;
}
static int hex(const char *s,unsigned char *out,size_t n)
{
    if(strlen(s)!=2*n) return -1;
    for(size_t i=0;i<n;i++) {
        int hi=digit((unsigned char)s[2*i]),lo=digit((unsigned char)s[2*i+1]);
        if(hi<0 || lo<0) return -1;
        out[i]=(unsigned char)((hi<<4)|lo);
    }
    return 0;
}

/* Mutate only a private SQLite backup. The supplied assembled database
 * remains read-only. Synthetic revisions are fixture inputs, not claims
 * that a native owner has been read. */
static int deny_workspace_update(void *context,int action,const char *first,const char *second,
    const char *schema,const char *source)
{
    (void)second;(void)source;
    if(action==SQLITE_UPDATE && first && schema && !strcmp(schema,"main") &&
        !strcmp(first,"ci_workspace_meta")) {
        ++*(int *)context;
        return SQLITE_DENY;
    }
    return SQLITE_OK;
}

typedef struct {
    sqlite3 *db;
    R2EvidenceGeneration generation;
    int calls,invalid;
} R2CIExerciseReader;

static int exercise_reader(void *context,R2EvidenceOwner owner,
    int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    R2CIExerciseReader *r=context;
    r->calls++;
    if(!sqlite3_get_autocommit(r->db) || owner!=R2_EVIDENCE_LIFE_LOG ||
        after || through || limit!=1 || !out) {
        r->invalid=1;return -1;
    }
    *out=(R2EvidenceScopedPage){0};
    out->generation=r->generation;
    return 0;
}

static int exercise_yield(void *context)
{
    (void)context;return 1;
}

/* The detached step checks priority twice before its read-only concept
 * dispatch. Check interruption at both host-only selection boundaries. */
typedef struct {unsigned calls,stop;} R2CISelectionYield;
static int exercise_selection_yield(void *context)
{
    R2CISelectionYield *y=context;
    return ++y->calls>=y->stop;
}

static int exercise_concept_discovery(sqlite3 *db,const R2CISingleFileExpected *expected,
    R2CISingleScheduler *scheduler,R2CIExerciseReader *reader)
{
    if(r2_ci_single_file_begin_write(db,expected)) return -1;
    R2EvidenceKey subject={.owner=R2_EVIDENCE_LIFE_LOG,.id=9001},object={.owner=R2_EVIDENCE_LIFE_LOG,.id=9002};
    subject.generation.bytes[0]=9;object.generation=subject.generation;
    int64_t ref=0,candidate=0;
    int ok=!r2_ci_ref(db,&subject,&ref) && !r2_ci_ref(db,&object,&ref) &&
        sqlite3_exec(db,"INSERT INTO main.ci_candidate(subject,object,predicate,scope) "
            "SELECT a.id,b.id,'fixture','fixture' FROM ci_ref a JOIN ci_ref b ON a.generation=b.generation "
            "WHERE a.native_id=9001 AND b.native_id=9002 AND a.owner=b.owner AND a.owner=2;",
            NULL,NULL,NULL)==SQLITE_OK && sqlite3_changes(db)==1;
    if(ok) candidate=sqlite3_last_insert_rowid(db);
    R2CIConceptReview review={0};
    R2CIThread thread={.store=expected->lineage.workspace,.target=expected->lineage.target,
        .state=R2_CI_THREAD_WAITING};
    if(ok) ok=r2_ci_concept_review_using_tx(db,candidate,&review,r2_ci_single_file_index_layout,expected)==1 &&
        !r2_ci_thread_save_tx(db,&thread) && !r2_ci_concept_checkpoint_insert_tx(db,&thread,&review);
    R2CIWorkspace workspace={0};int64_t activation=0;
    R2CIRevision receipt={.key=subject,.observation=1,.revision=1,.status=R2_CI_RESOLVED,.known=R2_CI_REV_PRESENT};
    memset(receipt.digest,0x5a,sizeof(receipt.digest));
    if(ok) ok=!r2_ci_workspace_load_tx(db,&workspace) &&
        !r2_ci_workspace_activate_observed(&workspace,&receipt,&receipt,R2_CI_FOCUS_DIALOGUE,&activation) &&
        activation>0 && !r2_ci_workspace_checkpoint_tx(db,&workspace);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;

    R2CIKnowledgePage hypotheses={0};
    if(r2_ci_knowledge_page_observed_using(db,db,R2_CI_KNOWLEDGE_HYPOTHESIS,0,candidate,1,&hypotheses,NULL,
            r2_ci_single_file_index_layout,expected) || hypotheses.count!=1 ||
        hypotheses.items[0].id!=candidate || hypotheses.items[0].matched!=1 ||
        hypotheses.items[0].adoption.id || !sqlite3_get_autocommit(db)) return -1;

    R2CISingleSchedulerReport report={0};
    R2CISingleSelection selected={0};
    scheduler->next=R2_CI_SINGLE_LANE_CONCEPT;
    int reads=reader->calls,changes=sqlite3_total_changes(db);
    R2CIRecurrentCursor cursor=scheduler->recurrent.concepts;
    unsigned narrow=scheduler->recurrent.narrow_discovery,incomplete=scheduler->recurrent.incomplete_discovery;
    /* Runtime reasoning disabled is not a request to mutate pending
       semantic work. Keep read-only discovery; skip all intent lanes. */
    if(r2_ci_single_file_host_next(R2_CI_SINGLE_LANE_CONCEPT_SOURCE,0,1)!=R2_CI_SINGLE_LANE_MAINTENANCE ||
        r2_ci_single_file_host_next(R2_CI_SINGLE_LANE_EXTENDED,0,0)!=R2_CI_SINGLE_LANE_CONCEPT ||
        r2_ci_single_file_host_next(R2_CI_SINGLE_LANE_EXTENDED,1,0)!=R2_CI_SINGLE_LANE_EXTENDED) return -1;
    for(int lane=R2_CI_SINGLE_LANE_CLASSIFICATION;lane<=R2_CI_SINGLE_LANE_CUES;lane++)
        if(r2_ci_single_file_host_next((R2CISingleLane)lane,0,0)!=R2_CI_SINGLE_LANE_MAINTENANCE) return -1;
    scheduler->next=r2_ci_single_file_host_next(R2_CI_SINGLE_LANE_EXTENDED,0,0);
    if(r2_ci_single_file_scheduler_step_select(scheduler,&selected,0,exercise_reader,NULL,NULL,
            reader,0,1,NULL,NULL,&report) || report.status!=R2_CI_RECURRENT_PROGRESS ||
        report.lane!=R2_CI_SINGLE_LANE_CONCEPT || report.selection_thread || selected.db ||
        report.recurrent.page.concepts.count!=1 || reader->calls!=reads ||
        sqlite3_total_changes(db)!=changes || !sqlite3_get_autocommit(db)) return -1;
    scheduler->next=R2_CI_SINGLE_LANE_CONCEPT;scheduler->recurrent.concepts=cursor;
    scheduler->recurrent.narrow_discovery=narrow;scheduler->recurrent.incomplete_discovery=incomplete;
    for(unsigned stop=3;stop<=4;stop++) {
        R2CISelectionYield gate={.stop=stop};
        if(r2_ci_single_file_scheduler_step_select(scheduler,&selected,1,exercise_reader,NULL,NULL,
                reader,0,1,exercise_selection_yield,&gate,&report) ||
            gate.calls!=stop || report.lane!=R2_CI_SINGLE_LANE_CONCEPT ||
            report.status!=R2_CI_RECURRENT_YIELDED || report.selection_thread || selected.db ||
            scheduler->next!=R2_CI_SINGLE_LANE_CONCEPT ||
            scheduler->recurrent.concepts.after!=cursor.after || scheduler->recurrent.concepts.through!=cursor.through ||
            scheduler->recurrent.narrow_discovery!=narrow || scheduler->recurrent.incomplete_discovery!=incomplete ||
            reader->calls!=reads || sqlite3_total_changes(db)!=changes || !sqlite3_get_autocommit(db)) return -1;
    }
    R2CISingleFileExpected wrong=*expected;wrong.source_manifest[0]^=1;
    if(r2_ci_single_file_selection_begin(db,&wrong,thread.id,thread.version,&selected)!=R2_CI_CONCEPT_REFRESH_ERROR ||
        selected.db) return -1;
    if(r2_ci_single_file_scheduler_step_select(scheduler,&selected,1,exercise_reader,NULL,NULL,
            reader,0,1,NULL,NULL,&report) ||
        report.status!=R2_CI_RECURRENT_PROGRESS || report.recurrent.page.concepts.count!=1 ||
        report.selection_thread!=thread.id || report.selection_result!=R2_CI_CONCEPT_REFRESH_PROGRESS ||
        selected.selection.thread!=thread.id ||
        scheduler->next!=R2_CI_SINGLE_LANE_CLASSIFICATION || reader->calls!=reads) return -1;
    const R2CIConceptCue *cue=&report.recurrent.page.concepts.items[0];
    if(cue->thread!=thread.id || cue->version!=thread.version || cue->candidate!=candidate ||
        cue->state!=R2_CI_THREAD_WAITING || cue->checkpoint_changed || cue->candidate_missing ||
        cue->review_changed || !sqlite3_get_autocommit(db)) return -1;

    if(selected.selection.refresh.sources.count!=2 || reader->calls!=reads ||
        !sqlite3_get_autocommit(db)) return -1;
    /* A mismatched exact selected base must be refused before native I/O. */
    selected.selection.base.thread_digest[0]^=1;
    if(r2_ci_single_file_selection_current(&selected)!=R2_CI_CONCEPT_REFRESH_RETRY ||
        reader->calls!=reads) return -1;
    selected.selection.base.thread_digest[0]^=1;
    selected.selection.base.checkpoint.digest[0]^=1;
    if(r2_ci_single_file_selection_current(&selected)!=R2_CI_CONCEPT_REFRESH_RETRY ||
        reader->calls!=reads) return -1;
    selected.selection.base.checkpoint.digest[0]^=1;
    if(r2_ci_single_file_selection_current(&selected)!=R2_CI_CONCEPT_REFRESH_PROGRESS) return -1;
    /* Host refresh gets its own recurrent visit; occupied discovery
       cannot consume another cue or count as optional model preparation. */
    R2CIRecurrentCursor occupied=scheduler->recurrent.concepts;
    for(size_t i=0;i<selected.selection.refresh.sources.count;i++) {
        scheduler->next=r2_ci_single_file_host_next(R2_CI_SINGLE_LANE_CONCEPT,1,1);
        if(r2_ci_single_file_scheduler_step_select(scheduler,&selected,1,exercise_reader,NULL,NULL,
                reader,0,1,NULL,NULL,&report) || report.lane!=R2_CI_SINGLE_LANE_CONCEPT ||
            report.status!=R2_CI_RECURRENT_IDLE || scheduler->next!=R2_CI_SINGLE_LANE_CONCEPT_SOURCE ||
            scheduler->recurrent.concepts.after!=occupied.after || scheduler->recurrent.concepts.through!=occupied.through ||
            reader->calls!=reads+(int)i) return -1;
        for(unsigned stop=1;stop<=2;stop++) {
            R2CISelectionYield gate={.stop=stop};
            if(r2_ci_single_file_scheduler_step_select(scheduler,&selected,1,exercise_reader,NULL,NULL,
                    reader,0,1,exercise_selection_yield,&gate,&report) ||
                report.status!=R2_CI_RECURRENT_YIELDED || scheduler->next!=R2_CI_SINGLE_LANE_CONCEPT_SOURCE ||
                selected.selection.refresh.next!=i || reader->calls!=reads+(int)i || !sqlite3_get_autocommit(db)) return -1;
        }
        R2CIConceptRefreshResult status=i+1==selected.selection.refresh.sources.count?
            R2_CI_CONCEPT_REFRESH_COMPLETE:R2_CI_CONCEPT_REFRESH_PROGRESS;
        if(r2_ci_single_file_scheduler_step_select(scheduler,&selected,1,exercise_reader,NULL,NULL,
                reader,0,1,NULL,NULL,&report) || report.lane!=R2_CI_SINGLE_LANE_CONCEPT_SOURCE ||
            report.status!=R2_CI_RECURRENT_PROGRESS || report.recurrent.lane!=R2_CI_RECURRENT_CONCEPT_SOURCE ||
            report.recurrent.page.concept_source.result!=status || selected.selection.result!=status ||
            report.recurrent.page.concept_source.attempted!=i+1 || scheduler->next!=R2_CI_SINGLE_LANE_CLASSIFICATION ||
            selected.selection.refresh.observations[i].status!=R2_CI_GENERATION_CHANGED ||
            reader->calls!=reads+(int)i+1 || reader->invalid || !sqlite3_get_autocommit(db)) return -1;
    }
    reads=reader->calls;
    R2EvidenceScopedPage payload={0};
    if(r2_ci_single_file_selection_payload(&selected,0,exercise_reader,reader,&payload)!=R2_CI_CONCEPT_REFRESH_UNAVAILABLE ||
        payload.page.count || reader->calls!=reads) {
        r2_evidence_scoped_release(&payload);return -1;
    }
    R2CIExtendedOffer no_offer={0};unsigned char zero[32]={0};
    if(r2_ci_single_file_selection_offer(&selected,&no_offer)!=0 ||
        memcmp(no_offer.manifest,zero,32) || memcmp(no_offer.seal,zero,32) ||
        reader->calls!=reads || !sqlite3_get_autocommit(db)) return -1;
    if(r2_ci_single_file_begin_write(db,expected)) return -1;
    thread.state=R2_CI_THREAD_COMPLETED;
    if(r2_ci_single_file_finish_write(db,expected,!r2_ci_thread_save_tx(db,&thread))) return -1;
    if(r2_ci_single_file_selection_current(&selected)!=R2_CI_CONCEPT_REFRESH_RETRY ||
        r2_ci_single_file_selection_payload(&selected,0,exercise_reader,reader,&payload)!=R2_CI_CONCEPT_REFRESH_RETRY ||
        payload.page.count || reader->calls!=reads ||
        r2_ci_single_file_selection_begin(db,expected,thread.id,thread.version,&selected)!=R2_CI_CONCEPT_REFRESH_RETRY ||
        selected.db || !sqlite3_get_autocommit(db)) {
        r2_evidence_scoped_release(&payload);return -1;
    }
    scheduler->next=R2_CI_SINGLE_LANE_CONCEPT;
    if(r2_ci_single_file_scheduler_step(scheduler,exercise_reader,NULL,NULL,reader,0,1,NULL,NULL,&report) ||
        report.status!=R2_CI_RECURRENT_IDLE || report.recurrent.page.concepts.count ||
        reader->calls!=reads || !sqlite3_get_autocommit(db)) return -1;
    return 0;
}

static int exercise_scheduler(sqlite3 *db,const R2CISingleFileExpected *expected)
{
    R2CISingleScheduler scheduler={0};R2EvidenceGeneration owner={0};
    owner.bytes[0]=3;
    R2CIExerciseReader reader={.db=db};reader.generation.bytes[0]=4;
    R2CISingleFileExpected wrong=*expected;wrong.catalog[0]^=1;
    if(r2_ci_single_file_scheduler_init(&scheduler,db,&wrong,&owner)!=-1 || scheduler.db ||
        r2_ci_single_file_scheduler_init(&scheduler,db,expected,&owner)) return -1;
    R2CISingleSchedulerReport report={0};
    if(r2_ci_single_file_scheduler_step(&scheduler,exercise_reader,NULL,NULL,&reader,0,1,
            exercise_yield,NULL,&report) || report.status!=R2_CI_RECURRENT_YIELDED ||
        scheduler.next!=R2_CI_SINGLE_LANE_MAINTENANCE || reader.calls) return -1;
    R2CIAttentionPage attention={0};R2CITriggerPage prospective={0};R2CIKnowledgePage knowledge={0};
    if(r2_ci_attention_page_observed_using(db,db,INT64_MAX,INT64_MAX,1,&attention,NULL,
            r2_ci_single_file_index_layout,expected) || attention.count ||
        r2_ci_trigger_page_observed_using(db,db,0,NULL,0,INT64_MAX,INT64_MAX,1,&prospective,NULL,
            r2_ci_single_file_index_layout,expected) || prospective.count ||
        r2_ci_knowledge_page_observed_using(db,db,R2_CI_KNOWLEDGE_HYPOTHESIS,INT64_MAX,INT64_MAX,1,
            &knowledge,NULL,r2_ci_single_file_index_layout,expected) || knowledge.count ||
        r2_ci_knowledge_page_observed_using(db,db,R2_CI_KNOWLEDGE_ASSOCIATION,INT64_MAX,INT64_MAX,1,
            &knowledge,NULL,r2_ci_single_file_index_layout,expected) || knowledge.count) return -1;
    R2EvidenceBounds empty={.owner=R2_EVIDENCE_LIFE_LOG,.generation=reader.generation};
    int64_t scan=0;R2CITurnScan actual={0};
    if(r2_ci_single_file_scan_begin(db,expected,&empty,&scan) || scan<=0 ||
        r2_ci_single_file_scan_read(db,expected,scan,&actual)!=1 || !actual.done ||
        r2_ci_single_file_scheduler_attach(&scheduler,scan)) return -1;
    scheduler.next=R2_CI_SINGLE_LANE_FEED;
    if(r2_ci_single_file_scheduler_step(&scheduler,exercise_reader,NULL,NULL,&reader,0,1,NULL,NULL,&report) ||
        report.lane!=R2_CI_SINGLE_LANE_FEED || report.scan!=scan ||
        scheduler.recurrent.turn_scan || scheduler.next!=R2_CI_SINGLE_LANE_GAP ||
        reader.calls || !sqlite3_get_autocommit(db)) return -1;
    if(exercise_concept_discovery(db,expected,&scheduler,&reader)) return -1;
    scheduler.next=R2_CI_SINGLE_LANE_CUES;
    int reads=reader.calls;
    if(r2_ci_single_file_scheduler_step(&scheduler,exercise_reader,NULL,NULL,&reader,0,1,
            exercise_yield,NULL,&report) || report.status!=R2_CI_RECURRENT_YIELDED ||
        scheduler.next!=R2_CI_SINGLE_LANE_CUES || reader.calls!=reads ||
        r2_ci_single_file_scheduler_step(&scheduler,exercise_reader,NULL,NULL,&reader,0,1,NULL,NULL,&report) ||
        report.lane!=R2_CI_SINGLE_LANE_CUES || report.status==R2_CI_RECURRENT_BLOCKED ||
        scheduler.next!=R2_CI_SINGLE_LANE_MAINTENANCE || reader.calls!=reads ||
        !sqlite3_get_autocommit(db)) return -1;
    r2_ci_single_file_scheduler_reset(&scheduler);
    return scheduler.db?-1:0;
}

typedef struct {
    sqlite3 *derived,*source;
    int reads;
} R2CIGapReader;

/* The original in-memory exercise keeps its existing semantics. In the
 * durable variant the private candidate is a real on-disk clone. Discard
 * the connection and every SQLite transaction at the handoff cut, then
 * prove the reopened owner identity before continuing. */
static int reopen_exercise(sqlite3 **connection,const R2CISingleFileExpected *expected)
{
    sqlite3 *db=*connection;
    const char *name=sqlite3_db_filename(db,"main");
    if(!name || !*name) return 0;
    if(!sqlite3_get_autocommit(db)) return -1;
    char *path=sqlite3_mprintf("%s",name);
    if(!path) return -1;
    if(sqlite3_close(db)!=SQLITE_OK) {sqlite3_free(path);return -1;}
    *connection=NULL;
    int rc=sqlite3_open_v2(path,connection,SQLITE_OPEN_READWRITE|SQLITE_OPEN_NOFOLLOW|SQLITE_OPEN_FULLMUTEX,NULL);
    sqlite3_free(path);
    if(rc!=SQLITE_OK) return -1;
    R2CICoordinator binding={0};R2CIWorkspace snapshot={0};
    return sqlite3_exec(*connection,"PRAGMA foreign_keys=ON; PRAGMA synchronous=FULL;",NULL,NULL,NULL)==SQLITE_OK &&
        !r2_ci_single_file_binding_snapshot(*connection,expected,&binding,&snapshot) &&
        r2_ci_coordinator_same(&binding,&expected->lineage)?0:-1;
}

static int gap_reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    R2CIGapReader *r=context;
    r->reads++;
    if(!sqlite3_get_autocommit(r->derived)) return -1;
    return r2_evidence_read_scoped_sqlite(r->source,owner,after,through,limit,out);
}

static int deny_gap_read(void *context,int action,const char *table,const char *column,
    const char *schema,const char *source)
{
    (void)source;
    if(action==SQLITE_READ && table && column && schema && !strcmp(schema,"main") &&
        !strcmp(table,"ci_turn_scan_gap") && !strcmp(column,"reason")) {
        ++*(int *)context;
        return SQLITE_DENY;
    }
    return SQLITE_OK;
}

static int deny_job_ack(void *context,int action,const char *table,const char *column,
    const char *schema,const char *source)
{
    (void)source;
    if(action==SQLITE_UPDATE && table && column && schema && !strcmp(schema,"main") &&
        !strcmp(table,"ci_job") && !strcmp(column,"state")) {
        ++*(int *)context;
        return SQLITE_DENY;
    }
    return SQLITE_OK;
}

/* Prove the real publication boundary using a recovered native turn,
 * including a failed queue acknowledgment after the receipt commits. */
static int exercise_claim_publication(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t repaired,R2CIGapReader *reader)
{
    R2EvidenceGeneration owner={0},other={0};
    owner.bytes[0]=7;other.bytes[0]=8;
    R2CIJob claim={0},current={0};
    if(r2_ci_single_file_job_claim(db,expected,repaired,R2_CI_JOB_PENDING,&owner,&claim)) return -1;
    if(reopen_exercise(&reader->derived,expected)) return -1;
    db=reader->derived;
    if(r2_ci_single_file_job_read(db,expected,repaired,&current)!=1 ||
        !r2_ci_job_same_claim(&claim,&current)) return -1;
    int reads=reader->reads;
    if(r2_ci_single_file_process_claim(db,expected,&claim,&other,gap_reader,reader,1)!=-1 ||
        r2_ci_single_file_release_uncommitted(db,expected,&claim,&other)!=0 ||
        reader->reads!=reads || !sqlite3_get_autocommit(db)) return -1;
    int denied=0;
    if(sqlite3_set_authorizer(db,deny_job_ack,&denied)!=SQLITE_OK) return -1;
    int rc=r2_ci_single_file_process_claim(db,expected,&claim,&owner,gap_reader,reader,1);
    int cleared=sqlite3_set_authorizer(db,NULL,NULL);
    if(rc!=-1 || cleared!=SQLITE_OK || denied!=1 || reader->reads<=reads || !sqlite3_get_autocommit(db) ||
        r2_ci_single_file_job_read(db,expected,repaired,&current)!=1 ||
        !r2_ci_job_same_claim(&claim,&current)) return -1;
    int64_t episode=0;
    if(r2_ci_receipt_read_using(db,&expected->lineage.target,&claim.input,r2_ci_single_file_index_layout,
            expected,NULL,NULL,&episode)!=1 || episode<=0 ||
        r2_ci_single_file_release_uncommitted(db,expected,&claim,&owner)!=0) return -1;
    if(reopen_exercise(&reader->derived,expected)) return -1;
    db=reader->derived;
    int64_t retained=0;
    if(r2_ci_single_file_job_read(db,expected,repaired,&current)!=1 ||
        !r2_ci_job_same_claim(&claim,&current) ||
        r2_ci_receipt_read_using(db,&expected->lineage.target,&claim.input,r2_ci_single_file_index_layout,
            expected,NULL,NULL,&retained)!=1 || retained!=episode) return -1;
    reads=reader->reads;
    if(r2_ci_single_file_job_replay_ack(db,expected,&claim)!=1 ||
        r2_ci_single_file_job_replay_ack(db,expected,&claim)!=-1 ||
        r2_ci_single_file_job_read(db,expected,repaired,&current)!=1 ||
        current.state!=R2_CI_JOB_ACKED || current.episode!=episode ||
        reader->reads!=reads || !sqlite3_get_autocommit(db)) return -1;
    if(reopen_exercise(&reader->derived,expected)) return -1;
    db=reader->derived;
    if(r2_ci_single_file_job_read(db,expected,repaired,&current)!=1 ||
        current.state!=R2_CI_JOB_ACKED || current.episode!=episode) return -1;

    if(sqlite3_exec(reader->source,
        "INSERT INTO r2_log_events VALUES(4,'a','a',1,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(4,'first','reply');",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2EvidenceKey key=claim.input.key;key.id=4;
    R2CITurnBridge offered={0};
    if(r2_ci_single_file_turn_publish(db,expected,&key,gap_reader,reader,&offered)!=R2_CI_TURN_OK ||
        r2_ci_single_file_job_claim(db,expected,offered.job,R2_CI_JOB_PENDING,&owner,&claim) ||
        sqlite3_exec(reader->source,"UPDATE r2_log_pending_conversations SET assistant_text='changed' WHERE event_id=4;",
            NULL,NULL,NULL)!=SQLITE_OK ||
        r2_ci_single_file_process_claim(db,expected,&claim,&owner,gap_reader,reader,1)!=2 ||
        r2_ci_single_file_job_read(db,expected,offered.job,&current)!=1 || current.state!=R2_CI_JOB_SUPERSEDED ||
        r2_ci_receipt_read_using(db,&expected->lineage.target,&claim.input,r2_ci_single_file_index_layout,
            expected,NULL,NULL,&episode)!=0 || episode || !sqlite3_get_autocommit(db)) return -1;
    return 0;
}

/* Fault injection does not add temp schema objects. A failed receipt
 * insert rolls back its checkpoint, while failed acknowledgment leaves
 * an exact historical classification available for replay. */
static int deny_reasoning_operation(void *context,int action,const char *table,const char *column,
    const char *schema,const char *source)
{
    (void)column;(void)source;
    const int *denied=context;
    return action==*denied && table && schema && !strcmp(schema,"main") &&
        !strcmp(table,"ci_concept_reasoning")?SQLITE_DENY:SQLITE_OK;
}


/* Count the exact original sealed-catalog statement. The plan must
 * still authenticate the full selection, but cannot rescan that same
 * immutable catalog at every nested reader in a single read snapshot. */
static int trace_reasoning_catalog(unsigned mask,void *context,void *statement,void *unused)
{
    (void)unused;
    const char *sql=mask==SQLITE_TRACE_STMT?sqlite3_sql(statement):NULL;
    if(sql && !strcmp(sql,"SELECT type,name,tbl_name,sql FROM main.sqlite_schema "
            "WHERE name NOT GLOB 'sqlite_*' ORDER BY type,name;"))
        (*(unsigned *)context)++;
    return 0;
}

/* Independent original multi-snapshot selection oracle, no claim. */
static int original_job_select(sqlite3 *db,const R2CISingleFileExpected *expected,
    R2CICoordinator *c,int64_t *out,R2CIJobState *out_state)
{
    int64_t id=0;
    int selected=0,replay=c->replay_first;
    R2CIJobState state=R2_CI_JOB_PENDING;
    if(c->retry_deferred) {
        if(c->deferred_wait) c->deferred_wait--;
        else {
            c->deferred_wait=R2_CI_DEFERRED_INTERVAL-1;
            selected=r2_ci_single_file_job_next(db,expected,R2_CI_JOB_DEFERRED,
                &c->deferred_after,&c->deferred_through,&id);
            if(selected>0) {state=R2_CI_JOB_DEFERRED;replay=0;}
        }
    }
    if(!selected) c->replay_first=!replay;
    for(int visit=0;!selected && visit<2;visit++) {
        selected=replay?r2_ci_single_file_job_next(db,expected,R2_CI_JOB_CLAIMED,
            &c->claimed_after,&c->claimed_through,&id):
            r2_ci_single_file_job_next(db,expected,R2_CI_JOB_PENDING,
                &c->pending_after,&c->pending_through,&id);
        if(selected) break;
        replay=!replay;
    }

    *out=selected>0?id:0;
    *out_state=selected>0?(replay?R2_CI_JOB_CLAIMED:state):0;
    return selected;
}

static int same_visit_cursors(const R2CICoordinator *a,const R2CICoordinator *b)
{
    return a->replay_first==b->replay_first && a->deferred_wait==b->deferred_wait &&
        a->pending_after==b->pending_after && a->pending_through==b->pending_through &&
        a->claimed_after==b->claimed_after && a->claimed_through==b->claimed_through &&
        a->deferred_after==b->deferred_after && a->deferred_through==b->deferred_through;
}

static int exercise_grouped_job_selection(sqlite3 *db,const R2CISingleFileExpected *expected)
{
    sqlite3_int64 changes=sqlite3_total_changes64(db);
    for(int retry=0;retry<=1;retry++) for(int replay=0;replay<=1;replay++) {
        R2CICoordinator a=expected->lineage,b=a;
        a.retry_deferred=b.retry_deferred=retry;
        a.replay_first=b.replay_first=replay;
        for(unsigned i=0;i<2*R2_CI_DEFERRED_INTERVAL+2;i++) {
            int64_t id=0,old_id=0;R2CIJobState state=0,old_state=0;
            int n=original_job_select(db,expected,&a,&old_id,&old_state);
            unsigned scans=0;
            if(n<0 || sqlite3_trace_v2(db,SQLITE_TRACE_STMT,trace_reasoning_catalog,&scans)!=SQLITE_OK) return -1;
            int grouped=r2_ci_single_file_job_select(db,expected,&b,&id,&state);
            if(sqlite3_trace_v2(db,0,NULL,NULL)!=SQLITE_OK || grouped!=n || id!=old_id ||
                state!=old_state || scans!=1 || !same_visit_cursors(&a,&b) ||
                !sqlite3_get_autocommit(db) || sqlite3_total_changes64(db)!=changes) return -1;
        }
    }
    R2CICoordinator c=expected->lineage,prior=c;
    R2CISingleFileExpected wrong=*expected;wrong.catalog[0]^=1;
    int64_t id=17;R2CIJobState state=R2_CI_JOB_CLAIMED;
    if(r2_ci_single_file_job_select(db,&wrong,&c,&id,&state)!=-1 || id || state ||
        !same_visit_cursors(&c,&prior) || !sqlite3_get_autocommit(db) ||
        sqlite3_total_changes64(db)!=changes) return -1;
    return 0;
}

static int exercise_reasoning_read_plan(const R2CISingleSelection *v,const R2CIThread *original)
{
    sqlite3 *db=v->db;
    R2CIReasoningInput plan={0};R2CIThread thread={0};
    unsigned scans=0;
    sqlite3_int64 changes=sqlite3_total_changes64(db);
    if(sqlite3_trace_v2(db,SQLITE_TRACE_STMT,trace_reasoning_catalog,&scans)!=SQLITE_OK) return -1;
    R2CIConceptContinuation observed={0};
    int rc=r2_ci_single_file_reasoning_preflight(db,&v->expected,original->id,original->version,&observed);
    int ok=rc==1 && scans==1 && r2_ci_thread_equal(&observed.thread,original) &&
        sqlite3_get_autocommit(db) && sqlite3_total_changes64(db)==changes;
    scans=0;
    if(ok && sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK) {
        rc=r2_ci_single_file_reasoning_plan_tx(v,&thread,&plan);
        ok=rc==0 && scans==1 && r2_ci_thread_equal(&thread,original) &&
            plan.thread==original->id && plan.version==original->version &&
            sqlite3_txn_state(db,"main")==SQLITE_TXN_READ && sqlite3_total_changes64(db)==changes;
        if(r2_ci_finish(db,ok)) ok=0;
    } else ok=0;
    /* A second read transaction cannot reuse the earlier proof. A bad
       externally supplied catalog must fail before returning a plan. */
    R2CISingleSelection wrong=*v;wrong.expected.catalog[0]^=1;
    scans=0;
    if(ok && sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK) {
        rc=r2_ci_single_file_reasoning_plan_tx(&wrong,&thread,&plan);
        /* The stored source-manifest catalog differs from the supplied
           expectation, so the binding rejects it before the full scan. */
        ok=rc==-1 && scans==0 && !plan.thread && !thread.id;
        if(sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) ok=0;
    } else ok=0;
    if(sqlite3_trace_v2(db,0,NULL,NULL)!=SQLITE_OK) ok=0;
    return ok && sqlite3_get_autocommit(db) && sqlite3_total_changes64(db)==changes?0:-1;
}

/* Drive the actual input encoder and response parser, rather than
 * inventing a decision from the selected registry rows. */
static int exercise_selected_reasoning_publish(const R2CISingleSelection *v,const R2CIThread *original,
    R2CIGapReader *reader,R2CIThread *saved)
{
    sqlite3 *db=v->db;
    R2CIReasoningInput in={0};
    struct json_object *response=NULL,*request=NULL,*rows=NULL,*row=NULL,*text=NULL,*classification=NULL;
    int ok=0,action=SQLITE_INSERT,reads=reader->reads;
    int64_t before=0,after=0;
    R2CIThread current={0};R2CIConceptContinuation continuation={0};
    R2CISingleFileExpected wrong=v->expected;wrong.catalog[0]^=1;
    int changes=sqlite3_total_changes(db);
    if(exercise_reasoning_read_plan(v,original)) goto done;
    if(r2_ci_single_file_reasoning_preflight(db,&wrong,original->id,original->version,&continuation)!=-1 ||
        continuation.thread.id || !sqlite3_get_autocommit(db) ||
        r2_ci_single_file_reasoning_preflight(db,&v->expected,original->id,original->version+1,&continuation)!=0 ||
        continuation.thread.id ||
        r2_ci_single_file_reasoning_preflight(db,&v->expected,original->id,original->version,&continuation)!=1 ||
        !r2_ci_thread_equal(&continuation.thread,original) || reader->reads!=reads ||
        !sqlite3_get_autocommit(db) || sqlite3_total_changes(db)!=changes) goto done;
    if(r2_ci_single_file_reasoning_input(v,gap_reader,reader,exercise_yield,NULL,&in)!=R2_CI_REASON_YIELDED ||
        in.count || in.json || reader->reads!=reads ||
        r2_ci_single_file_reasoning_input(v,gap_reader,reader,NULL,NULL,&in)!=1 ||
        in.count!=2 || !in.json || !sqlite3_get_autocommit(db)) goto done;
    request=json_tokener_parse(in.json);
    if(!request || !json_object_object_get_ex(request,"utterances",&rows) ||
        !json_object_is_type(rows,json_type_array) || json_object_array_length(rows)!=in.count) goto done;
    for(size_t i=0;i<in.count;i++) {
        row=json_object_array_get_idx(rows,i);
        struct json_object *slot=NULL,*native=NULL;
        if(!row || !json_object_object_get_ex(row,"slot",&slot) ||
            json_object_get_int64(slot)!=(int64_t)i+1 ||
            !json_object_object_get_ex(row,"native_event",&native) ||
            json_object_get_int64(native)!=in.items[i].receipt.key.id ||
            !json_object_object_get_ex(row,"user_text",&text) ||
            json_object_get_string_len(text)!=(int)in.items[i].length ||
            memcmp(json_object_get_string(text),in.items[i].text,in.items[i].length)) goto done;
    }
    response=json_tokener_parse("{\"wait\":true,\"note\":\"Fixture explicit classification.\","
        "\"classification\":{\"slot\":4,\"polarity\":1,\"quote\":\"invalid\"}}");
    if(!response || !json_object_object_get_ex(response,"classification",&classification) ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_concept_reasoning;",&before)) goto done;
    reads=reader->reads;
    if(r2_ci_single_file_reasoning_parse_save(v,&in,response,gap_reader,reader,saved)!=R2_CI_CONCEPT_ERROR ||
        saved->id || reader->reads!=reads) goto done;
    if(r2_ci_reasoning_json_add(classification,"slot",json_object_new_int(1)) ||
        r2_ci_reasoning_json_add(classification,"quote",json_object_new_string_len(in.items[0].text,1)))
        goto done;
    in.base.checkpoint.digest[0]^=1;
    if(r2_ci_single_file_reasoning_parse_save(v,&in,response,gap_reader,reader,saved)!=R2_CI_CONCEPT_RETRY ||
        saved->id || reader->reads!=reads) goto done;
    in.base.checkpoint.digest[0]^=1;
    /* Two actual utterances, two native validation passes, and the
       final pre-write gate. Each interruption must preserve the original
       durable checkpoint and leave the connection available. */
    for(unsigned stop=1;stop<=8;stop++) {
        R2CISelectionYield gate={.stop=stop};
        reads=reader->reads;
        if(r2_ci_single_file_reasoning_parse_save_mode(v,&in,response,gap_reader,reader,
                exercise_selection_yield,&gate,saved)!=R2_CI_CONCEPT_RETRY ||
            gate.calls!=stop || saved->id || (stop<=2 && reader->reads!=reads) ||
            !sqlite3_get_autocommit(db) ||
            r2_ci_single_file_reasoning_preflight(db,&v->expected,original->id,original->version,&continuation)!=1 ||
            !r2_ci_thread_equal(&continuation.thread,original) ||
            r2_ci_scalar(db,"SELECT count(*) FROM main.ci_concept_reasoning;",&after) || before!=after)
            goto done;
    }
    if(sqlite3_set_authorizer(db,deny_reasoning_operation,&action)!=SQLITE_OK) goto done;
    R2CIConceptResult rc=r2_ci_single_file_reasoning_parse_save(v,&in,response,gap_reader,reader,saved);
    int cleared=sqlite3_set_authorizer(db,NULL,NULL);
    if(rc!=R2_CI_CONCEPT_ERROR || cleared!=SQLITE_OK || saved->id ||
        !sqlite3_get_autocommit(db) ||
        r2_ci_single_file_reasoning_preflight(db,&v->expected,original->id,original->version,&continuation)!=1 ||
        !r2_ci_thread_equal(&continuation.thread,original) ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_concept_reasoning;",&after) || before!=after)
        goto done;
    if(r2_ci_single_file_reasoning_parse_save(v,&in,response,gap_reader,reader,saved)!=R2_CI_CONCEPT_OK ||
        saved->id!=original->id || saved->version!=original->version+1 ||
        saved->state!=R2_CI_THREAD_WAITING || r2_ci_single_file_selection_current(v)!=R2_CI_CONCEPT_REFRESH_RETRY ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_concept_reasoning;",&after) || after!=before+1)
        goto done;
    if(r2_ci_single_file_reasoning_parse_save(v,&in,response,gap_reader,reader,&current)!=R2_CI_CONCEPT_RETRY ||
        current.id || !sqlite3_get_autocommit(db)) goto done;
    ok=1;
done:
    if(request) json_object_put(request);
    if(response) json_object_put(response);
    r2_ci_reasoning_input_release(&in);
    return ok?0:-1;
}

static int exercise_selected_classification(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIThread *original,R2CIGapReader *reader)
{
    R2CISingleSelection v={0};
    if(r2_ci_single_file_selection_begin(db,expected,original->id,original->version,&v)!=
        R2_CI_CONCEPT_REFRESH_PROGRESS) return -1;
    for(size_t i=0;i<v.selection.refresh.sources.count;i++) {
        R2CIConceptRefreshResult n=r2_ci_single_file_selection_step(&v,gap_reader,reader);
        if(n!=(i+1==v.selection.refresh.sources.count?R2_CI_CONCEPT_REFRESH_COMPLETE:R2_CI_CONCEPT_REFRESH_PROGRESS))
            return -1;
    }
    R2CIThread saved={0};
    if(exercise_selected_reasoning_publish(&v,original,reader,&saved)) return -1;
    int action=0,cleared=0;
    int64_t receipt=0;
    if(r2_ci_scalar(db,"SELECT max(id) FROM main.ci_concept_reasoning;",&receipt) || receipt<=0) return -1;
    R2CIReasoningReceipt pending={0},delivered={0};
    if(r2_ci_single_file_reasoning_pending_read(db,expected,receipt-1,receipt,&pending)!=1 ||
        pending.thread!=saved.id || pending.version!=saved.version) return -1;
    if(reopen_exercise(&reader->derived,expected)) return -1;
    db=reader->derived;
    if(r2_ci_single_file_reasoning_pending_read(db,expected,receipt-1,receipt,&delivered)!=1 ||
        !r2_ci_reasoning_receipt_same(&pending,&delivered)) return -1;
    R2CIConceptContinuation continuation={0};
    if(r2_ci_single_file_reasoning_preflight(db,expected,saved.id,saved.version,&continuation)!=0 ||
        continuation.thread.id || !sqlite3_get_autocommit(db)) return -1;
    action=SQLITE_UPDATE;
    if(sqlite3_set_authorizer(db,deny_reasoning_operation,&action)!=SQLITE_OK) return -1;
    int n=r2_ci_single_file_reasoning_step(db,expected,receipt-1,receipt,gap_reader,reader,&delivered);
    cleared=sqlite3_set_authorizer(db,NULL,NULL);
    if(n!=-1 || cleared!=SQLITE_OK || !sqlite3_get_autocommit(db) ||
        r2_ci_single_file_reasoning_pending_read(db,expected,receipt-1,receipt,&delivered)!=1 ||
        !r2_ci_reasoning_receipt_same(&pending,&delivered)) return -1;
    if(sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int exact=r2_ci_single_file_current_tx(db,expected) && r2_ci_reasoning_classified_tx(db,&pending)==1;
    if(r2_ci_finish(db,exact)) return -1;
    if(reopen_exercise(&reader->derived,expected)) return -1;
    db=reader->derived;
    if(r2_ci_single_file_reasoning_pending_read(db,expected,receipt-1,receipt,&delivered)!=1 ||
        !r2_ci_reasoning_receipt_same(&pending,&delivered)) return -1;
    int reads=reader->reads;
    if(r2_ci_single_file_reasoning_step(db,expected,receipt-1,receipt,gap_reader,reader,&delivered)!=1 ||
        delivered.state!=R2_CI_REASON_APPLIED || !r2_ci_reasoning_receipt_same(&pending,&delivered) ||
        r2_ci_single_file_reasoning_step(db,expected,receipt-1,receipt,gap_reader,reader,&delivered)!=0 ||
        reader->reads!=reads || !sqlite3_get_autocommit(db)) return -1;
    if(reopen_exercise(&reader->derived,expected)) return -1;
    db=reader->derived;
    return r2_ci_single_file_reasoning_step(db,expected,receipt-1,receipt,gap_reader,reader,&delivered)==0 &&
        reader->reads==reads?0:-1;
}

/* Use the actual scoped native reader and committed revisions for
 * selected-concept payload. A later native change cannot return the
 * old page, even when the workspace checkpoint itself is unchanged. */
/* The same foreground review and metadata renderer used by the live
 * caller, with actual native retrieval receipts and no derived writes. */
static int exercise_foreground_context(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CITurnCueReceipt *cue,int64_t candidate,R2CIGapReader *reader,int stale)
{
    int64_t id=cue->key.id,selected=0;
    R2CITurnConceptContext context={0};
    R2CITurnCueReceipt feedback={0};
    R2CISingleFileExpected wrong=*expected;
    wrong.catalog[0]^=1;
    int reads=reader->reads;
    if(r2_ci_single_file_turn_context(db,&wrong,&cue->key.generation,&id,1,cue,gap_reader,reader,&context)!=-1 ||
        context.review.candidate || reader->reads!=reads || !sqlite3_get_autocommit(db)) return -1;
    int n=r2_ci_single_file_turn_context(db,expected,&cue->key.generation,&id,1,cue,gap_reader,reader,&context);
    if(stale) return n==0 && !context.review.candidate && sqlite3_get_autocommit(db)?0:-1;
    if(n!=1 || context.review.candidate!=candidate || context.verified!=2 || context.sources!=2 ||
        context.adoption.state!=R2_CI_ADOPTION_NONE || !r2_evidence_key_equal(&context.cue,&cue->key) ||
        !sqlite3_get_autocommit(db)) return -1;
    char *metadata=r2_ci_turn_context_text(&context,&selected,&feedback);
    int ok=metadata && selected==id && strstr(metadata,"selection-fixture") &&
        strstr(metadata,"recorded interpretations, not established truth") &&
        !r2_evidence_key_valid(&feedback.key);
    free(metadata);return ok?0:-1;
}

/* A failed feedback admission must leave the selected visit unconsumed.
 * The exact native registry observation may already be durable. Retry
 * the original selection, not a second invented native experience. */
static int deny_concept_feedback_insert(void *context,int action,const char *table,const char *column,
    const char *schema,const char *source)
{
    (void)column;(void)source;
    if(action==SQLITE_INSERT && table && schema && !strcmp(table,"ci_job") && !strcmp(schema,"main")) {
        ++*(int *)context;return SQLITE_DENY;
    }
    return SQLITE_OK;
}

static int exercise_selected_feedback(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIThread *thread,const R2CIRevision *stale,R2CIGapReader *reader)
{
    int64_t before=0,after=0,job_id=0;
    int source_changes=sqlite3_total_changes(reader->source);
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.ci_job;",&before) ||
        r2_ci_single_file_concept_feedback(db,expected,stale)!=R2_CI_CONCEPT_REFRESH_RETRY ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_job;",&after) || after!=before ||
        !sqlite3_get_autocommit(db)) return -1;

    R2CISingleSelection v={0};
    if(r2_ci_single_file_selection_begin(db,expected,thread->id,thread->version,&v)!=
        R2_CI_CONCEPT_REFRESH_PROGRESS || v.selection.refresh.sources.count!=2) return -1;
    int denied=0;
    size_t position=0;
    for(;position<v.selection.refresh.sources.count;position++) {
        const R2EvidenceKey *key=&v.selection.refresh.sources.sources[position].key;
        if(r2_evidence_key_equal(key,&stale->key)) {
            if(sqlite3_set_authorizer(db,deny_concept_feedback_insert,&denied)!=SQLITE_OK) return -1;
            R2CIConceptRefreshResult n=r2_ci_single_file_selection_step_mode(&v,gap_reader,reader,1);
            int cleared=sqlite3_set_authorizer(db,NULL,NULL);
            if(n!=R2_CI_CONCEPT_REFRESH_ERROR || cleared!=SQLITE_OK || denied!=1 ||
                v.selection.refresh.next!=position || !sqlite3_get_autocommit(db) ||
                r2_ci_scalar(db,"SELECT count(*) FROM main.ci_job;",&after) || after!=before) return -1;
            break;
        }
        if(r2_ci_single_file_selection_step_mode(&v,gap_reader,reader,1)!=R2_CI_CONCEPT_REFRESH_PROGRESS ||
            r2_ci_scalar(db,"SELECT count(*) FROM main.ci_job;",&after) || after!=before)
            return -1; /* existing destination episode, no duplicate admission */
    }
    if(!denied || position==v.selection.refresh.sources.count) return -1;
    /* Retry after a failed admission; re-reading an already registered
       revision must still enqueue it. Replay must retain the first job. */
    R2CIRevision observed={0};
    R2CIJob admitted={0};
    for(int pass=0;pass<2;pass++) {
        if(r2_ci_single_file_selection_begin(db,expected,thread->id,thread->version,&v)!=
            R2_CI_CONCEPT_REFRESH_PROGRESS || v.selection.refresh.sources.count!=2) return -1;
        for(size_t i=0;i<v.selection.refresh.sources.count;i++) {
            R2CIConceptRefreshResult n=r2_ci_single_file_selection_step_mode(&v,gap_reader,reader,1);
            if(n!=(i+1==v.selection.refresh.sources.count?
                R2_CI_CONCEPT_REFRESH_COMPLETE:R2_CI_CONCEPT_REFRESH_PROGRESS) ||
                !v.selection.refresh.observations[i].exact_observation ||
                v.selection.refresh.observations[i].status!=R2_CI_RESOLVED ||
                !sqlite3_get_autocommit(db)) return -1;
            if(r2_evidence_key_equal(&v.selection.refresh.sources.sources[i].key,&stale->key))
                observed=v.selection.refresh.observations[i].receipt;
        }
        if(!r2_ci_job_input_valid(&observed) || observed.revision<=stale->revision ||
            r2_ci_revision_matches(&observed,stale) ||
            r2_ci_scalar(db,"SELECT count(*) FROM main.ci_job;",&after) || after!=before+1)
            return -1;
        /* The only new job is for the newly observed original turn.
           Check its full input, not only the number of inserted rows. */
        int64_t id=0;
        R2CIJob current={0};
        if(r2_ci_scalar(db,"SELECT max(id) FROM main.ci_job;",&id) || id<=0 ||
            r2_ci_single_file_job_read(db,expected,id,&current)!=1 ||
            current.state!=R2_CI_JOB_PENDING || !r2_ci_revision_matches(&current.input,&observed) ||
            current.input.observation>observed.observation || (pass && (id!=job_id ||
                current.input.observation!=admitted.input.observation))) return -1;
        if(!pass) {job_id=id;admitted=current;}
    }
    return sqlite3_total_changes(reader->source)==source_changes?0:-1;
}

static int exercise_selected_payload(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2EvidenceGeneration *generation,R2CIGapReader *reader)
{
    if(r2_ci_single_file_begin_write(db,expected)) return -1;
    R2EvidenceKey a={*generation,R2_EVIDENCE_LIFE_LOG,3},b={*generation,R2_EVIDENCE_LIFE_LOG,4};
    int64_t subject=0,object=0,candidate=0;
    int ok=!r2_ci_ref(db,&a,&subject) && !r2_ci_ref(db,&b,&object);
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_candidate(subject,object,predicate,scope) VALUES(?1,?2,'selection-fixture','fixture');",
        -1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,subject);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,object);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if(ok) candidate=sqlite3_last_insert_rowid(db);
    R2CIConceptReview review={0};
    R2CIThread thread={.store=expected->lineage.workspace,.target=expected->lineage.target,
        .state=R2_CI_THREAD_WAITING};
    if(ok) ok=r2_ci_concept_review_using_tx(db,candidate,&review,r2_ci_single_file_index_layout,expected)==1 &&
        !r2_ci_thread_save_tx(db,&thread) && !r2_ci_concept_checkpoint_insert_tx(db,&thread,&review);
    if(r2_ci_single_file_finish_write(db,expected,ok)) return -1;
    R2CISingleSelection v={0};
    int64_t jobs=0,after=0;
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.ci_job;",&jobs) ||
        r2_ci_single_file_selection_begin(db,expected,thread.id,thread.version,&v)!=R2_CI_CONCEPT_REFRESH_PROGRESS ||
        v.selection.refresh.sources.count!=2) return -1;
    for(size_t i=0;i<v.selection.refresh.sources.count;i++) {
        R2CIConceptRefreshResult n=r2_ci_single_file_selection_step(&v,gap_reader,reader);
        if(n!=(i+1==v.selection.refresh.sources.count?R2_CI_CONCEPT_REFRESH_COMPLETE:R2_CI_CONCEPT_REFRESH_PROGRESS) ||
            !v.selection.refresh.observations[i].exact_observation ||
            v.selection.refresh.observations[i].status!=R2_CI_RESOLVED ||
            !sqlite3_get_autocommit(db)) return -1;
    }
    size_t position=0;
    while(position<v.selection.refresh.sources.count &&
        !r2_evidence_key_equal(&v.selection.refresh.sources.sources[position].key,&b)) position++;
    if(position==v.selection.refresh.sources.count) return -1;
    R2CIRevision stale=v.selection.refresh.observations[position].receipt;
    R2EvidenceScopedPage page={0};
    R2CIConceptRefreshResult n=r2_ci_single_file_selection_payload(&v,position,gap_reader,reader,&page);
    R2CITurnCueReceipt cue={.key=b};
    ok=n==R2_CI_CONCEPT_REFRESH_COMPLETE && page.page.count==1 && page.page.records &&
        page.page.records[0].id==b.id && !r2_ci_digest_record(&b,page.page.records,cue.digest);
    r2_evidence_scoped_release(&page);
    if(!ok || exercise_foreground_context(db,expected,&cue,candidate,reader,0) ||
        sqlite3_exec(reader->source,
        "UPDATE r2_log_pending_conversations SET assistant_text='changed again' WHERE event_id=4;",
        NULL,NULL,NULL)!=SQLITE_OK) return -1;
    n=r2_ci_single_file_selection_payload(&v,position,gap_reader,reader,&page);
    ok=n==R2_CI_CONCEPT_REFRESH_RETRY && !page.page.count &&
        !r2_ci_scalar(db,"SELECT count(*) FROM main.ci_job;",&after) && jobs==after &&
        sqlite3_get_autocommit(db);
    r2_evidence_scoped_release(&page);
    return ok && !exercise_foreground_context(db,expected,&cue,candidate,reader,1) &&
        !exercise_selected_feedback(db,expected,&thread,&stale,reader)?
        exercise_selected_classification(db,expected,&thread,reader):-1;
}

/* A proposal is not a classification. Repeated admission is exact,
 * a denied result cannot create a candidate, and a denied queue
 * acknowledgment must replay the historical result without native I/O. */
static int deny_formation_write(void *context,int action,const char *table,const char *column,
    const char *schema,const char *source)
{
    (void)column;(void)source;
    const char *name=context;
    return table && schema && !strcmp(schema,"main") && !strcmp(table,name) &&
        (action==SQLITE_INSERT || action==SQLITE_UPDATE)?SQLITE_DENY:SQLITE_OK;
}
static int exercise_native_bounds(void *context,R2EvidenceBounds *out)
{
    R2CIGapReader *reader=context;
    if(!sqlite3_get_autocommit(reader->derived)) return -1;
    return r2_evidence_read_bounds_sqlite(reader->source,R2_EVIDENCE_LIFE_LOG,out);
}

static int exercise_formation_admission(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2EvidenceGeneration *generation,R2CIGapReader *reader,int64_t *out)
{
    *out=0;
    R2EvidenceKey key={*generation,R2_EVIDENCE_LIFE_LOG,3};
    R2EvidenceScopedPage page={0};
    R2CITurnCueReceipt cue={.key=key};
    int ok=r2_ci_resolve_key(gap_reader,reader,&key,&page)==R2_CI_RESOLVED &&
        !r2_ci_digest_record(&key,page.page.records,cue.digest);
    r2_evidence_scoped_release(&page);
    if(!ok) return -1;
    int64_t ids[2]={2,3};
    R2CITurnCueReceipt cues[2]={0},selected={0},stale=cue;
    cues[1]=cue;
    stale.digest[0]^=1;
    if(r2_ci_turn_formation_cue_select(generation,ids,2,cues,gap_reader,reader,&selected)!=1 ||
        !r2_evidence_key_equal(&selected.key,&cue.key) || memcmp(selected.digest,cue.digest,32)) return -1;
    /* A merely retrieved/formatted relation does not redirect the cue.
     * The first delivered anchor wins, even across later tool phases. */
    R2CITurnCueReceipt retained=selected,anchor=selected;
    anchor.digest[0]^=1;
    int feedback=0;
    if(r2_ci_turn_formation_feedback(&retained,&feedback,&anchor,0) || feedback ||
        memcmp(retained.digest,selected.digest,32) ||
        r2_ci_turn_formation_feedback(&retained,&feedback,&selected,1)!=1 || !feedback ||
        r2_ci_turn_formation_feedback(&retained,&feedback,&anchor,1) ||
        memcmp(retained.digest,selected.digest,32)) return -1;
    int64_t count=0,after=0,offer=0;
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.ci_formation_offer;",&count)) return -1;
    R2CISingleFileExpected wrong=*expected;wrong.catalog[0]^=1;
    int reads=reader->reads;
    if(r2_ci_single_file_formation_admit(db,&wrong,&cue,4,gap_reader,exercise_native_bounds,reader,&offer)!=-1 ||
        offer || reader->reads!=reads ||
        r2_ci_single_file_formation_admit(db,expected,&stale,4,gap_reader,exercise_native_bounds,reader,&offer)!=0 ||
        offer || r2_ci_single_file_formation_admit(db,expected,&cue,5,gap_reader,exercise_native_bounds,reader,&offer)!=0 ||
        offer || r2_ci_scalar(db,"SELECT count(*) FROM main.ci_formation_offer;",&after) || after!=count)
        return -1;
    if(r2_ci_single_file_formation_admit(db,expected,&selected,4,gap_reader,exercise_native_bounds,reader,&offer)!=1 ||
        offer<=0 || r2_ci_single_file_formation_admit(db,expected,&selected,4,gap_reader,exercise_native_bounds,reader,out)!=1 ||
        *out!=offer || r2_ci_scalar(db,"SELECT count(*) FROM main.ci_formation_offer;",&after) || after!=count+1 ||
        !sqlite3_get_autocommit(db)) return -1;
    return 0;
}

static R2CIFormationProbeResult exercise_formation_capacity(const R2CIFormationOffer *offer,
    R2CISourceReader read,void *source,int (*yield)(void *),void *yield_ctx,void *budget)
{return r2_ci_formation_probe_context(offer,read,source,yield,yield_ctx,*(size_t *)budget);}

static int exercise_formation(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2EvidenceGeneration *generation,R2CIGapReader *reader)
{
    int64_t id=0,again=0,candidates=0,classifications=0,count=0,bad=0;
    R2CIFormationOffer offer={0},after={0};
    R2CIFormationResult result={0};
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.ci_candidate;",&candidates) ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_candidate_evidence;",&classifications) ||
        r2_ci_single_file_formation_add(db,expected,generation,2,4,&bad) || bad<=0 ||
        exercise_formation_admission(db,expected,generation,reader,&id) || id<=bad ||
        r2_ci_single_file_formation_add(db,expected,generation,3,4,&again) || id!=again ||
        r2_ci_single_file_formation_read(db,expected,id,&offer)!=1 || offer.state!=R2_CI_FORM_PENDING ||
        r2_ci_single_file_formation_finish(db,expected,&offer,R2_CI_FORM_DECIDED,0)!=-1)
        return -1;
    /* SQLite permits fractional values in a non-STRICT INTEGER
     * column. Reject the malformed payload without starving the next
     * raw identity or performing native reads. */
    char *corrupt=sqlite3_mprintf("UPDATE main.ci_formation_offer SET prior_id=2.5 WHERE id=%lld;",(long long)bad);
    int mutated=corrupt && sqlite3_exec(db,corrupt,NULL,NULL,NULL)==SQLITE_OK && sqlite3_changes(db)==1;
    sqlite3_free(corrupt);
    if(!mutated) return -1;
    R2CISingleScheduler scheduler={0};
    if(r2_ci_single_file_scheduler_init(&scheduler,db,expected,generation)) return -1;
    scheduler.formation_after=bad-1;scheduler.formation_through=id;
    R2CIFormationInput input={0};
    int reads=reader->reads;
    if(r2_ci_single_file_formation_next(&scheduler,gap_reader,reader,exercise_yield,NULL,&input)!=
        R2_CI_FORM_NEXT_YIELDED || scheduler.formation_after!=bad-1 || reader->reads!=reads ||
        r2_ci_single_file_formation_next(&scheduler,gap_reader,reader,NULL,NULL,&input)!=
        R2_CI_FORM_NEXT_ERROR || scheduler.formation_after!=bad || scheduler.formation_through!=id ||
        input.offer.id || reader->reads!=reads || !sqlite3_get_autocommit(db)) return -1;
    size_t capacity=1;
    int changes=sqlite3_total_changes(db);
    if(r2_ci_single_file_formation_next_probed(&scheduler,gap_reader,reader,NULL,NULL,
        exercise_formation_capacity,&capacity,&input)!=R2_CI_FORM_NEXT_CONTEXT_DEFERRED ||
        scheduler.formation_after!=id || input.offer.id || reader->reads!=reads+2 ||
        sqlite3_total_changes(db)!=changes || !sqlite3_get_autocommit(db) ||
        r2_ci_single_file_formation_next_probed(&scheduler,gap_reader,reader,NULL,NULL,
        exercise_formation_capacity,&capacity,&input)!=R2_CI_FORM_NEXT_IDLE ||
        reader->reads!=reads+2 || sqlite3_total_changes(db)!=changes) return -1;
    r2_ci_single_file_scheduler_reset(&scheduler);
    /* Reopen at the real durable handoff, then recheck the exact pending
       offer with a larger model context. No persisted result was invented. */
    if(reopen_exercise(&reader->derived,expected)) return -1;
    db=reader->derived;
    if(r2_ci_single_file_formation_read(db,expected,id,&after)!=1 || after.state!=R2_CI_FORM_PENDING ||
        r2_ci_single_file_scheduler_init(&scheduler,db,expected,generation)) return -1;
    scheduler.formation_after=bad;scheduler.formation_through=id;
    capacity=R2_CI_FORMATION_JSON_UPPER;
    if(r2_ci_single_file_formation_next_probed(&scheduler,gap_reader,reader,NULL,NULL,
        exercise_formation_capacity,&capacity,&input)!=R2_CI_FORM_NEXT_INPUT ||
        input.offer.id!=id || scheduler.formation_after!=id ||
        !r2_ci_formation_input_valid(&input) || !sqlite3_get_autocommit(db)) return -1;
    r2_ci_single_file_scheduler_reset(&scheduler);
    if(reopen_exercise(&reader->derived,expected)) return -1;
    db=reader->derived;
    if(r2_ci_single_file_formation_read(db,expected,id,&after)!=1 || after.state!=R2_CI_FORM_PENDING) return -1;
    reads=reader->reads;
    if(r2_ci_single_file_formation_prepare(db,expected,&offer,gap_reader,reader,exercise_yield,NULL,&input)!=
        R2_CI_FORMATION_YIELDED || input.offer.id || reader->reads!=reads ||
        r2_ci_single_file_formation_prepare(db,expected,&offer,gap_reader,reader,NULL,NULL,&input)!=
        R2_CI_FORMATION_READY || !r2_ci_formation_input_valid(&input)) return -1;
    R2CIFormationDecision d={.propose=1,.length={1,1}};
    memcpy(d.predicate,"formation-fixture",sizeof("formation-fixture"));
    memcpy(d.scope,"fixture",sizeof("fixture"));
    if(sqlite3_set_authorizer(db,deny_formation_write,(void *)"ci_formation_result")!=SQLITE_OK) return -1;
    int rc=r2_ci_single_file_formation_accept(db,expected,&input,&d,gap_reader,reader,&result);
    int cleared=sqlite3_set_authorizer(db,NULL,NULL);
    if(rc!=-1 || cleared!=SQLITE_OK || result.candidate || !sqlite3_get_autocommit(db) ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_candidate;",&count) || count!=candidates ||
        r2_ci_single_file_formation_read(db,expected,id,&after)!=1 || after.state!=R2_CI_FORM_PENDING)
        return -1;
    if(sqlite3_set_authorizer(db,deny_formation_write,(void *)"ci_formation_offer")!=SQLITE_OK) return -1;
    rc=r2_ci_single_file_formation_accept(db,expected,&input,&d,gap_reader,reader,&result);
    cleared=sqlite3_set_authorizer(db,NULL,NULL);
    if(rc!=-1 || cleared!=SQLITE_OK || result.candidate || !sqlite3_get_autocommit(db) ||
        r2_ci_single_file_formation_read(db,expected,id,&after)!=1 || after.state!=R2_CI_FORM_PENDING ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_candidate;",&count) || count!=candidates+1)
        return -1;
    if(reopen_exercise(&reader->derived,expected)) return -1;
    db=reader->derived;
    if(r2_ci_single_file_formation_read(db,expected,id,&after)!=1 || after.state!=R2_CI_FORM_PENDING ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_candidate;",&count) || count!=candidates+1) return -1;
    reads=reader->reads;
    if(r2_ci_single_file_formation_replay(db,expected,&offer,&result)!=1 || result.candidate<=0 ||
        reader->reads!=reads || r2_ci_single_file_formation_read(db,expected,id,&after)!=1 ||
        after.state!=R2_CI_FORM_DECIDED || after.candidate!=result.candidate ||
        r2_ci_single_file_formation_add(db,expected,generation,3,4,&again) || again!=id ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_candidate_evidence;",&count) || count!=classifications ||
        !sqlite3_get_autocommit(db)) return -1;
    if(reopen_exercise(&reader->derived,expected)) return -1;
    db=reader->derived;
    return r2_ci_single_file_formation_read(db,expected,id,&after)==1 &&
        after.state==R2_CI_FORM_DECIDED && after.candidate==result.candidate?0:-1;
}

static int recent_bounds(void *context,R2EvidenceBounds *out)
{
    R2CIGapReader *r=context;
    if(!sqlite3_get_autocommit(r->derived)) return -1;
    return r2_evidence_read_bounds_sqlite(r->source,R2_EVIDENCE_LIFE_LOG,out);
}

/* Actual existing owner tables: pin history at 4, append 5, admit it
 * ahead of history, preserve the original cursor, and allow historical
 * replay to find the identical queue job. */
static int exercise_host_recent(sqlite3 *db,const R2CISingleFileExpected *expected,R2CIGapReader *reader)
{
    R2EvidenceBounds bounds={0};R2CISingleScheduler scheduler={0};
    R2EvidenceGeneration owner={0};owner.bytes[0]=8;
    int64_t scan=0,count=0;
    if(recent_bounds(reader,&bounds) || bounds.through!=4 ||
        r2_ci_single_file_scheduler_init(&scheduler,db,expected,&owner)) return -1;
    scheduler.host_recent=1;
    if(r2_ci_single_file_host_feed(&scheduler,&bounds,&scan)!=R2_CI_FEED_ATTACH ||
        scheduler.recent.after!=4 || scheduler.recent.through!=4 ||
        scheduler.recurrent.turn_scan!=scan) return -1;
    R2CITurnScan before={0},after={0};
    if(r2_ci_single_file_scan_read(db,expected,scan,&before)!=1 || before.after!=3 || before.through!=4 ||
        sqlite3_exec(reader->source,
            "INSERT INTO r2_log_events VALUES(5,'a','a',1,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0);"
            "INSERT INTO r2_log_pending_conversations VALUES(5,'recent original','reply');",NULL,NULL,NULL)!=SQLITE_OK)
        return -1;
    scheduler.recent_due=1;
    R2CISingleSchedulerReport report={0};int reads=reader->reads;
    if(r2_ci_single_file_scheduler_step(&scheduler,gap_reader,NULL,recent_bounds,reader,0,1,
            exercise_yield,NULL,&report) || report.status!=R2_CI_RECURRENT_YIELDED ||
        !scheduler.recent_due || scheduler.recent.after!=4 || reader->reads!=reads ||
        r2_ci_single_file_scheduler_step(&scheduler,gap_reader,NULL,recent_bounds,reader,0,1,NULL,NULL,&report) ||
        report.lane!=R2_CI_SINGLE_LANE_RECENT || report.status!=R2_CI_RECURRENT_PROGRESS ||
        !report.recent_visited || !report.recent_offered || !scheduler.recurrent.recent_queue_work ||
        scheduler.recent.after!=5 || scheduler.recent.through!=5 ||
        scheduler.next!=R2_CI_SINGLE_LANE_MAINTENANCE ||
        r2_ci_single_file_scan_read(db,expected,scan,&after)!=1 || !r2_ci_single_file_scan_same(&before,&after) ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_job WHERE native_id=5 AND owner=2;",&count) || count!=1)
        return -1;
    /* Rewind is not accepted as evidence, and cannot publish progress. */
    R2EvidenceBounds smaller=bounds;smaller.through=3;
    int64_t other=0;
    scheduler.recurrent.turn_scan=0;
    if(r2_ci_single_file_host_feed(&scheduler,&smaller,&other)!=R2_CI_FEED_REWOUND ||
        scheduler.recent.after!=5) return -1;
    scheduler.recurrent.turn_scan=scan;
    if(r2_ci_single_file_scan_step(db,expected,scan,gap_reader,NULL,reader)!=1) return -1;
    scheduler.recurrent.turn_scan=0;
    if(recent_bounds(reader,&bounds) || r2_ci_single_file_host_feed(&scheduler,&bounds,&other)!=R2_CI_FEED_ATTACH ||
        other<=scan || scheduler.recent.after!=5 ||
        r2_ci_single_file_scan_step(db,expected,other,gap_reader,NULL,reader)!=1 ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_job WHERE native_id=5 AND owner=2;",&count) || count!=1 ||
        !sqlite3_get_autocommit(db)) return -1;
    r2_ci_single_file_scheduler_reset(&scheduler);
    return 0;
}

/* Exercise the original journal delivery unit inside the actual bound
 * single-file transaction. Unlike separate owners, a refused cursor must
 * roll back the dependent checkpoint in that SAME transaction. */
static int delivery_unit(sqlite3 *db,const R2CISingleFileExpected *expected,R2CIDeliveryFault *fault)
{
    if(r2_ci_single_file_begin_write(db,expected)) return -1;
    int rc=r2_ci_delivery_step_using(db,db,fault,r2_ci_single_file_index_layout,expected);
    int finished=r2_ci_single_file_finish_write(db,expected,rc>=0);
    return finished?-1:rc;
}
static int drain_delivery(sqlite3 *db,const R2CISingleFileExpected *expected)
{
    for(int i=0;i<10000;i++) {
        R2CIDeliveryFault fault={0};
        int rc=delivery_unit(db,expected,&fault);
        if(rc<=0) return rc;
    }
    return -1;
}
static int deny_delivery_cursor(void *context,int action,const char *table,const char *column,
    const char *schema,const char *source)
{
    (void)column;(void)source;
    if(action==SQLITE_UPDATE && table && schema && !strcmp(schema,"main") && !strcmp(table,"ci_delivery")) {
        ++*(int *)context;return SQLITE_DENY;
    }
    return SQLITE_OK;
}
static int delivery_image(sqlite3 *db,const R2CISingleFileExpected *expected,int64_t id,
    R2CIDelivery *cursor,R2CIThread *thread)
{
    if(!sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=r2_ci_single_file_current_tx(db,expected) &&
        !r2_ci_delivery_cursor_tx(db,cursor) && r2_ci_thread_load_tx(db,id,thread)==1;
    return r2_ci_finish(db,ok);
}
static int exercise_workspace_delivery(const R2CISingleFileExpected *expected,
    const R2EvidenceGeneration *generation,R2CIGapReader *reader)
{
    sqlite3 *db=reader->derived;
    int64_t native=0;
    if(r2_ci_scalar(reader->source,"SELECT coalesce(max(id),0) FROM r2_log_events;",&native) || native>=INT64_MAX) return -1;
    ++native;
    char *sql=sqlite3_mprintf("INSERT INTO r2_log_events VALUES(%lld,'a','a',1,1,'conversation','conversation_turn','delivery',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(%lld,'delivery source','original');",(long long)native,(long long)native);
    int rc=sql?sqlite3_exec(reader->source,sql,NULL,NULL,NULL):SQLITE_NOMEM;
    sqlite3_free(sql);
    R2EvidenceKey key={*generation,R2_EVIDENCE_LIFE_LOG,native};
    R2CITurnBridge offered={0};
    if(rc!=SQLITE_OK || r2_ci_single_file_turn_publish(db,expected,&key,gap_reader,reader,&offered)!=R2_CI_TURN_OK ||
        drain_delivery(db,expected)) return -1;
    R2CIThread active={.store=expected->lineage.workspace,.target=expected->lineage.target,
        .state=R2_CI_THREAD_ACTIVE,.stage=4,.count=1};
    active.deps[0]=offered.receipt;
    memcpy(active.note,"delivery fixture",sizeof("delivery fixture"));
    if(r2_ci_single_file_begin_write(db,expected)) return -1;
    int saved=!r2_ci_thread_save_tx(db,&active);
    if(r2_ci_single_file_finish_write(db,expected,saved)) return -1;
    R2CIDelivery before={0},held={0},actual={0};
    R2CIThread loaded={0};
    if(delivery_image(db,expected,active.id,&before,&loaded) || before.active ||
        !r2_ci_thread_equal(&active,&loaded)) return -1;
    sql=sqlite3_mprintf("UPDATE r2_log_pending_conversations SET assistant_text='corrected' WHERE event_id=%lld;",(long long)native);
    rc=sql?sqlite3_exec(reader->source,sql,NULL,NULL,NULL):SQLITE_NOMEM;
    sqlite3_free(sql);
    if(rc!=SQLITE_OK || r2_ci_single_file_turn_publish(db,expected,&key,gap_reader,reader,&offered)!=R2_CI_TURN_OK) return -1;
    R2CIChange next={0};
    if(r2_ci_delivery_read(db,before.done,0,&next)!=1 || !next.exact ||
        !r2_evidence_key_equal(&next.key,&key)) return -1;
    R2CIDeliveryFault fault={0};
    if(delivery_unit(db,expected,&fault)!=1 || delivery_image(db,expected,active.id,&held,&loaded) ||
        held.active!=next.id || held.done!=before.done || held.after || !r2_ci_thread_equal(&active,&loaded)) return -1;
    int denied=0;
    if(sqlite3_set_authorizer(db,deny_delivery_cursor,&denied)!=SQLITE_OK) return -1;
    rc=delivery_unit(db,expected,&fault);
    int cleared=sqlite3_set_authorizer(db,NULL,NULL);
    if(rc!=-1 || cleared!=SQLITE_OK || !denied || fault.stage!=R2_CI_DELIVERY_FAULT_CHECKPOINT ||
        fault.thread!=active.id || !sqlite3_get_autocommit(db) ||
        delivery_image(db,expected,active.id,&actual,&loaded) ||
        !r2_ci_delivery_equal(&held,&actual) || !r2_ci_thread_equal(&active,&loaded)) return -1;
    if(reopen_exercise(&reader->derived,expected)) return -1;
    db=reader->derived;
    if(delivery_image(db,expected,active.id,&actual,&loaded) ||
        !r2_ci_delivery_equal(&held,&actual) || !r2_ci_thread_equal(&active,&loaded) ||
        delivery_unit(db,expected,&fault)!=1 ||
        delivery_image(db,expected,active.id,&actual,&loaded) ||
        loaded.state!=R2_CI_THREAD_WAITING || loaded.version!=active.version+1) return -1;
    R2CIThread committed=loaded;
    if(reopen_exercise(&reader->derived,expected)) return -1;
    db=reader->derived;
    if(drain_delivery(db,expected) || delivery_image(db,expected,active.id,&actual,&loaded) ||
        actual.active || actual.done<next.id || !r2_ci_thread_equal(&committed,&loaded)) return -1;
    return 0;
}

static int exercise_gap_repair(sqlite3 **connection,const R2CISingleFileExpected *expected)
{
    sqlite3 *db=*connection,*source=NULL;
    if(sqlite3_open(":memory:",&source)!=SQLITE_OK) {
        if(source) sqlite3_close(source);
        return -1;
    }
    int ok=sqlite3_exec(source,
        "CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,"
        "session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,"
        "related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "INSERT INTO r2_log_events VALUES(3,'a','a',1,1,'conversation','conversation_turn','preview',NULL,'r2_talk',NULL,0);",
        NULL,NULL,NULL)==SQLITE_OK;
    R2EvidenceBounds bounds={0};R2EvidenceGeneration generation={0};
    R2CIGapReader reader={db,source,0};
    int64_t scan=0;
    if(ok) ok=!r2_evidence_generation_ensure(source,&generation) &&
        !r2_evidence_read_bounds_sqlite(source,R2_EVIDENCE_LIFE_LOG,&bounds) && bounds.through==3 &&
        r2_ci_single_file_feed_select(db,expected,&bounds,&scan)==R2_CI_FEED_ATTACH &&
        r2_ci_single_file_scan_step(db,expected,scan,gap_reader,NULL,&reader)==1;
    R2CITurnGapCursor cursor={0};R2CIFeedResult state=R2_CI_FEED_ERROR;
    if(ok) ok=r2_ci_single_file_gap_visit(db,expected,&bounds,&state,&cursor)==1 &&
        state==R2_CI_FEED_IDLE && cursor.scan==scan && cursor.native==3;
    if(ok) {
        int denied=0,reads=reader.reads;
        R2CITurnGapCursor missing=cursor;missing.native=2;
        ok=r2_ci_single_file_gap_repair(db,expected,&missing,&bounds,gap_reader,&reader)==0 &&
            reader.reads==reads && sqlite3_get_autocommit(db) &&
            sqlite3_set_authorizer(db,deny_gap_read,&denied)==SQLITE_OK &&
            r2_ci_single_file_gap_repair(db,expected,&cursor,&bounds,gap_reader,&reader)==-1 &&
            denied==1 && reader.reads==reads && sqlite3_get_autocommit(db);
        if(sqlite3_set_authorizer(db,NULL,NULL)!=SQLITE_OK) ok=0;
    }
    int64_t repaired=0;
    R2CIJob job={0};
    if(ok) ok=sqlite3_exec(source,"INSERT INTO r2_log_pending_conversations VALUES(3,'repaired','reply');",
            NULL,NULL,NULL)==SQLITE_OK &&
        r2_ci_single_file_gap_repair(db,expected,&cursor,&bounds,gap_reader,&reader)==1 &&
        !r2_ci_scalar(db,"SELECT repaired_job FROM main.ci_turn_scan_gap;", &repaired) && repaired>0 &&
        r2_ci_single_file_job_read(db,expected,repaired,&job)==1 && job.state==R2_CI_JOB_PENDING &&
        job.input.key.id==cursor.native && r2_evidence_key_valid(&job.input.key) &&
        !memcmp(job.input.key.generation.bytes,bounds.generation.bytes,16);
    if(ok) {
        ok=!reopen_exercise(&reader.derived,expected);
        db=reader.derived;
        if(ok) ok=r2_ci_single_file_job_read(db,expected,repaired,&job)==1 &&
            job.state==R2_CI_JOB_PENDING && job.input.key.id==cursor.native;
    }
    if(ok) {
        int reads=reader.reads;
        ok=r2_ci_single_file_gap_repair(db,expected,&cursor,&bounds,gap_reader,&reader)==0 &&
            reader.reads==reads && sqlite3_get_autocommit(db);
    }
    if(ok) ok=!exercise_claim_publication(reader.derived,expected,repaired,&reader);
    if(ok) ok=!exercise_selected_payload(reader.derived,expected,&generation,&reader);
    if(ok) ok=!exercise_formation(reader.derived,expected,&generation,&reader);
    if(ok) ok=!exercise_host_recent(reader.derived,expected,&reader);
    if(ok) ok=!exercise_workspace_delivery(expected,&generation,&reader);
    *connection=reader.derived;
    if(sqlite3_close(source)!=SQLITE_OK) ok=0;
    return ok?0:-1;
}

/* All exercises use a private copy of the assembled candidate. */
static sqlite3 *exercise_private_copy(sqlite3 *source)
{
    sqlite3 *db=NULL;
    if(sqlite3_open(":memory:",&db)!=SQLITE_OK) {
        if(db) sqlite3_close(db);
        return NULL;
    }
    sqlite3_backup *backup=sqlite3_backup_init(db,"main",source,"main");
    int rc=backup?sqlite3_backup_step(backup,-1):SQLITE_ERROR;
    int done=backup?sqlite3_backup_finish(backup):SQLITE_ERROR;
    if(rc!=SQLITE_DONE || done!=SQLITE_OK ||
        sqlite3_exec(db,"PRAGMA foreign_keys=ON;",NULL,NULL,NULL)!=SQLITE_OK) {
        sqlite3_close(db);
        return NULL;
    }
    return db;
}

static int exercise_operations(sqlite3 **connection,const R2CISingleFileExpected *expected)
{
    sqlite3 *db=*connection;
    int ok=1;
    R2CICoordinator binding={0};R2CIWorkspace before={0};
    if(ok) ok=!r2_ci_single_file_binding_snapshot(db,expected,&binding,&before) &&
        before.generation<INT64_MAX;
    if(ok) {
        R2CIWorkspace next=before,readback={0};
        next.generation++;
        int denied=0;
        ok=sqlite3_set_authorizer(db,deny_workspace_update,&denied)==SQLITE_OK &&
            r2_ci_single_file_workspace_checkpoint(db,expected,&next)==-1 &&
            denied>0 && next.checkpoint==before.checkpoint && sqlite3_get_autocommit(db);
        if(sqlite3_set_authorizer(db,NULL,NULL)!=SQLITE_OK) ok=0;
        if(ok) ok=!r2_ci_single_file_binding_snapshot(db,expected,&binding,&readback) &&
            r2_ci_workspace_equal(&before,&readback) &&
            !r2_ci_single_file_workspace_checkpoint(db,expected,&next) &&
            next.checkpoint==next.generation &&
            !r2_ci_single_file_binding_snapshot(db,expected,&binding,&readback) &&
            r2_ci_workspace_equal(&next,&readback) &&
            r2_ci_single_file_workspace_checkpoint(db,expected,&before)==-1 &&
            sqlite3_get_autocommit(db);
        if(ok) ok=!reopen_exercise(&db,expected) &&
            !r2_ci_single_file_binding_snapshot(db,expected,&binding,&readback) &&
            r2_ci_workspace_equal(&next,&readback);
    }
    if(ok) {
        R2CIRevision input={.key={.owner=R2_EVIDENCE_LIFE_LOG,.id=1},
            .revision=1,.observation=1,.status=R2_CI_RESOLVED,.known=R2_CI_REV_PRESENT};
        sqlite3_randomness(16,input.key.generation.bytes);
        input.key.generation.bytes[0]=1;
        memset(input.digest,0x5a,sizeof(input.digest));
        R2EvidenceGeneration owner={0},other={0};
        owner.bytes[0]=1;other.bytes[0]=2;
        int64_t id=0,again=0,receipt=0;
        R2CIJob first={0},current={0},second={0};
        R2CISingleFileExpected wrong=*expected;wrong.lineage.queue.bytes[0]^=1;
        ok=!r2_ci_single_file_job_enqueue(db,expected,&input,&id) && id>0 &&
            !r2_ci_single_file_job_enqueue(db,expected,&input,&again) && again==id &&
            !exercise_grouped_job_selection(db,expected) &&
            r2_ci_single_file_job_claim(db,&wrong,id,R2_CI_JOB_PENDING,&owner,&first)==-1 &&
            !first.id && sqlite3_get_autocommit(db) &&
            r2_ci_single_file_job_read(db,expected,id,&current)==1 &&
            current.state==R2_CI_JOB_PENDING && !current.attempt &&
            !r2_ci_single_file_job_claim(db,expected,id,R2_CI_JOB_PENDING,&owner,&first) &&
            first.attempt==1 && r2_ci_single_file_job_replay_ack(db,expected,&first)==0 &&
            r2_ci_single_file_job_defer(db,expected,&first,&other)==1 &&
            r2_ci_single_file_job_read(db,expected,id,&current)==1 && r2_ci_job_same_claim(&first,&current) &&
            !r2_ci_single_file_job_defer(db,expected,&first,&owner) &&
            !exercise_grouped_job_selection(db,expected) &&
            !r2_ci_single_file_job_claim(db,expected,id,R2_CI_JOB_DEFERRED,&other,&second) &&
            second.attempt==2 && !exercise_grouped_job_selection(db,expected) && r2_ci_single_file_job_defer(db,expected,&first,&owner)==-1 &&
            r2_ci_single_file_job_read(db,expected,id,&current)==1 && r2_ci_job_same_claim(&second,&current) &&
            r2_ci_single_file_stage_transfer(db,expected,INT64_MAX,INT64_MAX,&receipt)==R2_CI_SINGLE_TRANSFER_IDLE &&
            !receipt && sqlite3_get_autocommit(db);
        /* Supply one synthetic historical receipt in the disposable copy.
         * Use the actual ref/member helpers and actual receipt schema. */
        if(ok) {
            int64_t ref=0,episode=0;
            ok=!r2_ci_single_file_begin_write(db,expected) && !r2_ci_ref(db,&input.key,&ref);
            sqlite3_stmt *st=NULL;
            int code=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_episode(anchor_ref,kind) VALUES(?1,'conversation_turn');",-1,&st,NULL):SQLITE_ERROR;
            if(code==SQLITE_OK) code=sqlite3_bind_int64(st,1,ref);
            if(code==SQLITE_OK) code=sqlite3_step(st);
            ok=sqlite3_finalize(st)==SQLITE_OK && code==SQLITE_DONE && sqlite3_changes(db)==1;
            if(ok) episode=sqlite3_last_insert_rowid(db);
            int added=0;
            if(ok) ok=episode>0 && !r2_ci_member(db,episode,ref,R2_CI_TURN_ANCHOR,&added) && added==1;
            st=NULL;
            code=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_turn_receipt VALUES(?1,?2,?3,?4,?5,1,?6);",-1,&st,NULL):SQLITE_ERROR;
            if(code==SQLITE_OK) code=r2_ci_job_bind(st,&input);
            if(code==SQLITE_OK) code=sqlite3_bind_int64(st,6,episode);
            if(code==SQLITE_OK) code=sqlite3_step(st);
            ok=sqlite3_finalize(st)==SQLITE_OK && code==SQLITE_DONE && sqlite3_changes(db)==1;
            if(!sqlite3_get_autocommit(db)) ok=!r2_ci_single_file_finish_write(db,expected,ok);
            if(ok) ok=r2_ci_single_file_job_replay_ack(db,expected,&second)==1 &&
                r2_ci_single_file_job_read(db,expected,id,&current)==1 &&
                current.state==R2_CI_JOB_ACKED && current.episode==episode &&
                r2_ci_single_file_job_replay_ack(db,expected,&second)==-1 && sqlite3_get_autocommit(db);
        }
    }
    if(ok) {
        /* A fresh owner-generation probe must happen outside the SQL
         * transaction; the layout must be rejected before any callback
         * when external lineage is wrong. No native data is fabricated. */
        R2CIExerciseReader reader={.db=db};
        reader.generation.bytes[0]=1;
        R2CIRevision prior={.key={.owner=R2_EVIDENCE_LIFE_LOG,.id=1},
            .revision=1,.observation=1,.status=R2_CI_RESOLVED,.known=R2_CI_REV_PRESENT};
        prior.key.generation.bytes[0]=2;
        R2CIRevision observed={0};
        R2CISingleFileExpected wrong=*expected;wrong.source_manifest[0]^=1;
        ok=r2_ci_knowledge_manifest_source_observe_using(db,&prior,exercise_reader,&reader,
            r2_ci_single_file_index_layout,&wrong,&observed)==-1 &&
            !reader.calls && sqlite3_get_autocommit(db) &&
            r2_ci_knowledge_manifest_source_observe_using(db,&prior,exercise_reader,&reader,
                r2_ci_single_file_index_layout,expected,&observed)==0 &&
            reader.calls==1 && !reader.invalid && sqlite3_get_autocommit(db);
        if(ok) {
            int64_t absent=0;
            R2CISingleDeliverySweep sweep={0};
            ok=!r2_ci_scalar(db,"SELECT coalesce(max(receipt),0) FROM main.ci_extended_decision_v1;",&absent) &&
                absent<INT64_MAX &&
                r2_ci_single_file_delivery_step(db,expected,absent+1,&sweep,exercise_reader,&reader)==
                    R2_CI_SINGLE_SWEEP_WAIT &&
                reader.calls==1 && !sweep.db && sqlite3_get_autocommit(db);
        }
    }
    if(ok) ok=!exercise_scheduler(db,expected) && !exercise_gap_repair(&db,expected);
    *connection=db;
    return ok?0:-1;
}

static int exercise_copy(sqlite3 *source,const R2CISingleFileExpected *expected)
{
    sqlite3 *db=exercise_private_copy(source);
    if(!db) return -1;
    int result=exercise_operations(&db,expected);
    return sqlite3_close(db)==SQLITE_OK?result:-1;
}

/* Inject failure without creating a temporary schema object (the
 * shared-file layout deliberately forbids temp schema substitutions). */
static int deny_proof_write(void *context,int action,const char *table,const char *column,
    const char *schema,const char *source)
{
    (void)column;(void)source;
    const char *name=context;
    return (action==SQLITE_INSERT || action==SQLITE_UPDATE) && table && schema &&
        !strcmp(schema,"main") && !strcmp(table,name)?SQLITE_DENY:SQLITE_OK;
}

/* The prepared compatibility fixture already contains a real completed
 * semantic chain and a legacy pending decision. Re-audit its actual
 * ledger, not a fabricated manifest. Preserve that original decision
 * and stage while building the distinct shared proof. */
static int exercise_shared_manifest(sqlite3 *db,const R2CISingleFileExpected *expected)
{
    int64_t receipt=0,thread=0,version=0,stages=0,index_stages=0,decisions=0;
    if(r2_ci_scalar(db,"SELECT receipt FROM main.ci_extended_decision_v1 WHERE state=1;",&receipt) || receipt<=0 ||
        r2_ci_scalar(db,"SELECT r.thread FROM main.ci_extended_decision_v1 d JOIN main.ci_concept_reasoning r "
            "ON r.id=d.receipt WHERE d.state=1;",&thread) || thread<=0 ||
        r2_ci_scalar(db,"SELECT t.version FROM main.ci_extended_decision_v1 d JOIN main.ci_concept_reasoning r "
            "ON r.id=d.receipt JOIN main.ci_thread t ON t.id=r.thread WHERE d.state=1;",&version) || version<=0 ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.r2w_ci_extended_manifest_v1;",&stages) ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.r2i_ci_extended_manifest_v1;",&index_stages) ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_extended_decision_v1;",&decisions) ||
        stages<1 || decisions!=1) return -1;
    if(sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIExtendedPending original={0};R2CIExtendedStage old={0};
    R2CIExtendedAudit a={0};R2CIExtendedAuditEpoch epoch={0};
    int ok=r2_ci_single_file_current_tx(db,expected) &&
        r2_ci_extended_decision_read_range_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,
            &expected->lineage,receipt-1,receipt,R2_CI_KINTENT_PENDING,&original,&old)==1 &&
        r2_ci_extended_audit_begin_shared_tx(db,&expected->lineage,thread,version,
            r2_ci_single_file_index_layout,expected,&a)==R2_CI_EXT_AUDIT_PROGRESS &&
        !r2_ci_extended_audit_epochs(db,db,&a,&epoch) &&
        r2_ci_extended_audit_resume_tx(db,&a,&epoch)==0;
    if(r2_ci_finish(db,ok)) return -1;
    int advanced=0;
    unsigned char id[32]={0},empty[32]={0};
    if(r2_ci_single_file_stage_build(db,expected,thread,version,id)!=0 ||
        memcmp(id,empty,32) || !sqlite3_get_autocommit(db)) return -1;
    R2CISingleFileExpected wrong=*expected;wrong.catalog[0]^=1;
    if(r2_ci_single_file_audit_step(db,&wrong,thread,version,&advanced)!=R2_CI_EXT_AUDIT_ERROR ||
        advanced || !sqlite3_get_autocommit(db)) return -1;
    if(sqlite3_set_authorizer(db,deny_proof_write,(void *)"ci_extended_audit_cursor")!=SQLITE_OK) return -1;
    R2CIExtendedAuditResult state=r2_ci_single_file_audit_step(db,expected,thread,version,&advanced);
    int cleared=sqlite3_set_authorizer(db,NULL,NULL);
    if(state!=R2_CI_EXT_AUDIT_ERROR || advanced || cleared!=SQLITE_OK || !sqlite3_get_autocommit(db)) return -1;
    /* Failed insert leaves the imported cursor unchanged and still a
       cache miss for the shared proof domain. */
    if(sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    ok=r2_ci_extended_audit_begin_shared_tx(db,&expected->lineage,thread,version,
            r2_ci_single_file_index_layout,expected,&a)==R2_CI_EXT_AUDIT_PROGRESS &&
        !r2_ci_extended_audit_epochs(db,db,&a,&epoch) &&
        r2_ci_extended_audit_resume_tx(db,&a,&epoch)==0;
    if(r2_ci_finish(db,ok)) return -1;
    int units=0;
    do {
        state=r2_ci_single_file_audit_step(db,expected,thread,version,&advanced);
        if((state!=R2_CI_EXT_AUDIT_PROGRESS && state!=R2_CI_EXT_AUDIT_COMPLETE) ||
            !advanced || !sqlite3_get_autocommit(db) || ++units>1024) return -1;
    } while(state!=R2_CI_EXT_AUDIT_COMPLETE);
    if(units<2 || r2_ci_single_file_audit_step(db,expected,thread,version,&advanced)!=R2_CI_EXT_AUDIT_COMPLETE ||
        advanced || r2_ci_single_file_stage_build(db,expected,thread,version,id)!=1 ||
        !memcmp(id,old.header.digest,32) || !memcmp(id,empty,32)) return -1;

    /* The stage now owns an empty extent. A failed first frame cannot
       move its cursor or write any index-role stage. */
    if(sqlite3_set_authorizer(db,deny_proof_write,(void *)"r2w_ci_extended_frame_v1")!=SQLITE_OK) return -1;
    unsigned char check[32];
    int n=r2_ci_single_file_stage_build(db,expected,thread,version,check);
    cleared=sqlite3_set_authorizer(db,NULL,NULL);
    R2CIExtendedStage staged={0};
    if(n!=-1 || cleared!=SQLITE_OK || memcmp(check,empty,32) ||
        !sqlite3_get_autocommit(db) ||
        r2_ci_stage_load_named(db,R2_CI_STAGE_NAMES_WORKSPACE,id,&staged)!=1 ||
        staged.position || staged.sealed || r2_ci_stage_extent_named(db,R2_CI_STAGE_NAMES_WORKSPACE,&staged))
        return -1;
    units=0;
    do {
        n=r2_ci_single_file_stage_build(db,expected,thread,version,check);
        if(n<0 || memcmp(check,id,32) || !sqlite3_get_autocommit(db) || ++units>1024) return -1;
    } while(n);
    if(sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIExtendedManifestCursor cursor={0};int64_t pos=0;int verified=0;
    R2CIExtendedStage preserved={0};R2CIExtendedPending pending={0};
    R2CIConceptReview review={0};R2CIExtendedOffer offer={0};
    int64_t now=0;
    ok=r2_ci_single_file_current_tx(db,expected) &&
        r2_ci_stage_load_named(db,R2_CI_STAGE_NAMES_WORKSPACE,id,&staged)==1 && staged.sealed &&
        !r2_ci_stage_extent_named(db,R2_CI_STAGE_NAMES_WORKSPACE,&staged) &&
        !r2_ci_stage_verified_cursor_named(db,R2_CI_STAGE_NAMES_WORKSPACE,&staged,&pos,&cursor,&verified) &&
        verified && pos==staged.position && pos==old.position &&
        cursor.roots==old.cursor.roots && cursor.visited==old.cursor.visited &&
        cursor.support==old.cursor.support && cursor.later_support==old.cursor.later_support &&
        cursor.disputed==old.cursor.disputed &&
        !memcmp(staged.header.assessment.session.seed,old.header.assessment.session.seed,32) &&
        !memcmp(staged.header.synthesis,old.header.synthesis,32) &&
        r2_ci_extended_decision_after_synthesis_tx(db,&staged.header)==1 &&
        r2_ci_decision_thread_pending_query(db,thread)==1 &&
        r2_ci_concept_review_using_tx(db,staged.header.assessment.session.candidate,
            &review,r2_ci_single_file_index_layout,expected)==1 &&
        r2_ci_extended_manifest_eligible(&staged.header,&cursor,&review) &&
        r2_ci_extended_offer_shared_tx(db,&expected->lineage,thread,version,&review,
            r2_ci_single_file_index_layout,expected,&offer)==0 &&
        !memcmp(offer.manifest,empty,32) && !memcmp(offer.seal,empty,32) &&
        r2_ci_extended_decision_read_range_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,
            &expected->lineage,receipt-1,receipt,R2_CI_KINTENT_PENDING,&pending,&preserved)==1 &&
        !memcmp(original.operation,pending.operation,32) && !memcmp(old.seal,preserved.seal,32) &&
        !r2_ci_scalar(db,"SELECT count(*) FROM main.r2w_ci_extended_manifest_v1;",&now) && now==stages+1 &&
        !r2_ci_scalar(db,"SELECT count(*) FROM main.r2i_ci_extended_manifest_v1;",&now) && now==index_stages &&
        !r2_ci_scalar(db,"SELECT count(*) FROM main.ci_extended_decision_v1;",&now) && now==decisions;
    return r2_ci_finish(db,ok);
}

static int exercise_extended_pending(sqlite3 *db,const R2CISingleFileExpected *expected,R2CIGapReader *reader)
{
    int64_t receipt=0;
    if(r2_ci_scalar(db,"SELECT receipt FROM main.ci_extended_decision_v1 WHERE state=1;",&receipt) || receipt<=0)
        return -1;
    R2CISingleDeliverySweep sweep={0};
    int progressed=0,restarted=0;
    /* The provided compatibility fixture has 53 roots plus its
       synthesis pages. Bound the regression in case work stalls. */
    for(int unit=0;unit<1024;unit++) {
        int64_t selected=0;
        R2CISingleTransferResult transfer=r2_ci_single_file_stage_transfer(db,expected,receipt-1,receipt,&selected);
        if(transfer<=R2_CI_SINGLE_TRANSFER_IDLE || selected!=receipt || !sqlite3_get_autocommit(db))
            return -1;
        if(transfer==R2_CI_SINGLE_TRANSFER_PROGRESS) continue;
        if(transfer!=R2_CI_SINGLE_TRANSFER_NEEDS_SOURCE) return -1;
        R2CISingleSweepResult delivery=r2_ci_single_file_delivery_step(db,expected,receipt,&sweep,gap_reader,reader);
        if(delivery==R2_CI_SINGLE_SWEEP_PROGRESS) {
            progressed++;
            if(!restarted && sweep.freshness.sources>=3) {
                /* Lose the disposable sweep while retaining the
                   durable stage and previously observed rows. */
                sweep=(R2CISingleDeliverySweep){0};
                restarted=1;
            }
            continue;
        }
        if(delivery!=R2_CI_SINGLE_SWEEP_PUBLISHED || !restarted || progressed<=3 || !reader->reads)
            return -1;
        int64_t state=0,results=0,proofs=0;
        if(r2_ci_scalar(db,"SELECT state FROM main.ci_extended_decision_v1;",&state) ||
            state!=R2_CI_KINTENT_PENDING ||
            r2_ci_scalar(db,"SELECT count(*) FROM main.ci_extended_result_v1;",&results) || results!=1 ||
            r2_ci_scalar(db,"SELECT count(*) FROM main.ci_extended_delivery_proof_v1;",&proofs) || proofs!=1)
            return -1;
        int reads=reader->reads;
        if(r2_ci_single_file_stage_transfer(db,expected,receipt-1,receipt,&selected)!=R2_CI_SINGLE_TRANSFER_ACKNOWLEDGED ||
            selected!=receipt || r2_ci_scalar(db,"SELECT state FROM main.ci_extended_decision_v1;",&state) ||
            state!=R2_CI_KINTENT_APPLIED ||
            r2_ci_single_file_stage_transfer(db,expected,receipt-1,receipt,&selected)!=R2_CI_SINGLE_TRANSFER_IDLE ||
            selected || reader->reads!=reads || !sqlite3_get_autocommit(db)) return -1;
        return 0;
    }
    return -1;
}

static int exercise_extended(sqlite3 *source,const R2CISingleFileExpected *expected,const char *path)
{
    sqlite3 *db=exercise_private_copy(source);
    if(!db) return -1;
    sqlite3 *native=NULL;
    int rc=sqlite3_open_v2(path,&native,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW|SQLITE_OPEN_FULLMUTEX,NULL);
    R2CIGapReader r={db,native,0};
    int result=rc==SQLITE_OK && !exercise_shared_manifest(db,expected)?exercise_extended_pending(db,expected,&r):-1;
    if(native && sqlite3_close(native)!=SQLITE_OK) result=-1;
    if(sqlite3_close(db)!=SQLITE_OK) result=-1;
    return result;
}

/* Disk-backed counterpart to the in-memory fault/restart regression.
 * The caller supplies a disposable assembly with the exact external seal.
 * Execute only the original pending operation, without injected writes,
 * artificial restarts, synthetic manifest data or extra inference. */
static int measure_delivery(sqlite3 *db,const R2CISingleFileExpected *expected,const char *path)
{
    sqlite3 *native=NULL;
    if(sqlite3_open_v2(path,&native,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW|SQLITE_OPEN_FULLMUTEX,NULL)!=SQLITE_OK) {
        if(native) sqlite3_close(native);
        return -1;
    }
    R2CIGapReader reader={db,native,0};
    R2CISingleDeliverySweep sweep={0};
    int64_t receipt=0,selected=0;
    int units=0,ok=0;
    int64_t sync=0;
    if(r2_ci_scalar(db,"PRAGMA synchronous;",&sync) || sync!=2 ||
        r2_ci_scalar(db,"SELECT receipt FROM main.ci_extended_decision_v1 WHERE state=1;",&receipt) || receipt<=0)
        goto done;
    for(units=1;units<=1024;units++) {
        R2CISingleTransferResult transfer=r2_ci_single_file_stage_transfer(db,expected,receipt-1,receipt,&selected);
        if(selected!=receipt || !sqlite3_get_autocommit(db)) break;
        if(transfer==R2_CI_SINGLE_TRANSFER_PROGRESS) continue;
        if(transfer==R2_CI_SINGLE_TRANSFER_ACKNOWLEDGED) {
            int64_t state=0,candidate=0,id=0;
            R2CIExtendedResultReceipt result={0};
            R2CIExtendedStage stage={0};
            R2CIExtendedManifestCursor cursor={0};
            if(r2_ci_scalar(db,"SELECT state FROM main.ci_extended_decision_v1;",&state) ||
                state!=R2_CI_KINTENT_APPLIED ||
                r2_ci_scalar(db,"SELECT candidate FROM main.ci_extended_result_v1;",&candidate) ||
                sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) break;
            ok=r2_ci_single_file_current_tx(db,expected) &&
                r2_ci_extended_result_read_named_tx(db,R2_CI_STAGE_NAMES_INDEX,&expected->lineage.workspace,
                    receipt,candidate,&result,&stage,&cursor,&id)==1 && id>0 && result.receipt==receipt;
            if(r2_ci_finish(db,ok)) ok=0;
            break;
        }
        if(transfer!=R2_CI_SINGLE_TRANSFER_NEEDS_SOURCE) break;
        R2CISingleSweepResult result=r2_ci_single_file_delivery_step(db,expected,receipt,&sweep,gap_reader,&reader);
        if(result!=R2_CI_SINGLE_SWEEP_PROGRESS && result!=R2_CI_SINGLE_SWEEP_PUBLISHED) break;
    }
done:
    if(sqlite3_close(native)!=SQLITE_OK || !sqlite3_get_autocommit(db)) ok=0;
    if(ok) printf("PASS disk single-file delivery: units=%d reader_calls=%d\n",units,reader.reads);
    return ok?0:-1;
}

/* Ordinary/cumulative knowledge uses separate destination and ACK
 * transactions even in one physical file. Use real original seed state,
 * disk reopen between cuts, and authorizer refusal without schema edits. */
typedef struct {
    const char *table;
    int action,denied;
} R2CISingleKnowledgeFault;

static int deny_knowledge_write(void *context,int action,const char *table,const char *column,
    const char *schema,const char *source)
{
    (void)source;
    R2CISingleKnowledgeFault *f=context;
    if(action==f->action && table && schema && !strcmp(schema,"main") &&
        !strcmp(table,f->table) && (action!=SQLITE_UPDATE || (column && !strcmp(column,"state")))) {
        f->denied++;
        return SQLITE_DENY;
    }
    return SQLITE_OK;
}

static int knowledge_result(sqlite3 *db,const R2CISingleFileExpected *expected,
    const R2CIKnowledgeOperation *o,R2CIKnowledgeResult *out)
{
    if(!sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_single_file_current_tx(db,expected)?
        r2_ci_knowledge_result_read_using_tx(db,o,r2_ci_single_file_index_layout,expected,out):-1;
    if(r2_ci_finish(db,n>=0)) return -1;
    return n;
}

static int exercise_knowledge_cut(sqlite3 *db,const R2CISingleFileExpected *expected,
    const char *path,int64_t receipt,const char *mode)
{
    int publish=!strcmp(mode,"publish-deny"),ack=!strcmp(mode,"ack-deny");
    int resume=!strcmp(mode,"resume"),idle=!strcmp(mode,"idle");
    if(receipt<=0 || (!publish && !ack && !resume && !idle)) return -1;
    sqlite3 *native=NULL;
    if(sqlite3_open_v2(path,&native,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW|SQLITE_OPEN_FULLMUTEX,NULL)!=SQLITE_OK) {
        if(native) sqlite3_close(native);
        return -1;
    }
    R2CIGapReader reader={db,native,0};
    R2CIKnowledgeOperation original={0},current={0};
    R2CIKnowledgeResult before={0},after={0};
    R2CIKnowledgeSweep sweep={0};
    R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    R2CISingleKnowledgeFault fault={publish?"ci_knowledge_result_source":"ci_concept_knowledge_intent",
        publish?SQLITE_INSERT:SQLITE_UPDATE,0};
    int64_t selected=0;
    int ok=0,n=r2_ci_single_file_knowledge_read(db,expected,receipt-1,receipt,&original);
    if(idle) {
        ok=n==0 && r2_ci_single_file_knowledge_step(db,expected,receipt-1,receipt,gap_reader,
            &reader,&sweep,&selected,&state)==0 && !selected && !reader.reads;
        goto done;
    }
    if(n!=1 || original.receipt!=receipt ||
        knowledge_result(db,expected,&original,&before)!=(resume?1:0)) goto done;
    if((publish || ack) && sqlite3_set_authorizer(db,deny_knowledge_write,&fault)!=SQLITE_OK) goto done;
    int stopped=0;
    for(int unit=0;unit<1024;unit++) {
        n=r2_ci_single_file_knowledge_step(db,expected,receipt-1,receipt,gap_reader,&reader,&sweep,&selected,&state);
        if(!sqlite3_get_autocommit(db)) break;
        if(n!=1 || state!=R2_CI_KINTENT_PENDING) {stopped=1;break;}
        if(selected!=receipt) break;
    }
    if(sqlite3_set_authorizer(db,NULL,NULL)!=SQLITE_OK || !stopped) goto done;
    if(publish || ack) {
        ok=n==-1 && fault.denied>0 && reader.reads>0 &&
            r2_ci_single_file_knowledge_read(db,expected,receipt-1,receipt,&current)==1 &&
            r2_ci_knowledge_operation_same(&original,&current) &&
            knowledge_result(db,expected,&original,&after)==(ack?1:0);
    } else {
        ok=n==1 && selected==receipt && state==R2_CI_KINTENT_APPLIED &&
            !reader.reads && before.id>0 &&
            knowledge_result(db,expected,&original,&after)==1 &&
            after.id==before.id && after.basis==before.basis &&
            r2_ci_single_file_knowledge_read(db,expected,receipt-1,receipt,&current)==0;
    }
done:
    if(sqlite3_set_authorizer(db,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(db)) ok=0;
    if(sqlite3_close(native)!=SQLITE_OK) ok=0;
    if(ok) printf("PASS disk single-file knowledge %s: receipt=%lld reader_calls=%d\n",
                  mode,(long long)receipt,reader.reads);
    return ok?0:-1;
}

/* Retain each real extended-adoption handoff on disk. The caller opens
 * a new process for every mode; none of the disposable sweep survives. */
typedef struct {
    R2CIGapReader *reader;
    int fail_probe;
    int failures;
} R2CISingleDeliveryUnavailable;

static int single_delivery_unavailable_read(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    R2CISingleDeliveryUnavailable *fault=context;
    if(fault->fail_probe==(after==0 && through==0)) {
        fault->failures++;
        return -1;
    }
    return gap_reader(fault->reader,owner,after,through,limit,out);
}

static int exercise_extended_cut(sqlite3 *db,const R2CISingleFileExpected *expected,
    const char *path,const char *mode)
{
    int prefix=!strcmp(mode,"prefix"),verified=!strcmp(mode,"verified");
    int deny_publish=!strcmp(mode,"publish-deny"),publish=!strcmp(mode,"publish");
    int deny_ack=!strcmp(mode,"ack-deny"),ack=!strcmp(mode,"ack"),idle=!strcmp(mode,"idle");
    if(!prefix && !verified && !deny_publish && !publish && !deny_ack && !ack && !idle) return -1;
    sqlite3 *native=NULL;
    if(sqlite3_open_v2(path,&native,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW|SQLITE_OPEN_FULLMUTEX,NULL)!=SQLITE_OK) {
        if(native) sqlite3_close(native);
        return -1;
    }
    R2CIGapReader reader={db,native,0};
    R2CISingleDeliverySweep sweep={0};
    R2CISingleKnowledgeFault fault={deny_publish?"ci_extended_result_v1":"ci_extended_decision_v1",
        deny_publish?SQLITE_INSERT:SQLITE_UPDATE,0};
    int64_t receipt=0,selected=0,state=0,results=0,proofs=0;
    int ok=0;
    if(r2_ci_scalar(db,"SELECT receipt FROM main.ci_extended_decision_v1;",&receipt) || receipt<=0 ||
        r2_ci_scalar(db,"SELECT state FROM main.ci_extended_decision_v1;",&state) ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_extended_result_v1;",&results) ||
        r2_ci_scalar(db,"SELECT count(*) FROM main.ci_extended_delivery_proof_v1;",&proofs) ||
        state!=(idle?R2_CI_KINTENT_APPLIED:R2_CI_KINTENT_PENDING) ||
        results!=(deny_ack || ack || idle) || proofs!=results) goto done;
    if(deny_ack && sqlite3_set_authorizer(db,deny_knowledge_write,&fault)!=SQLITE_OK) goto done;
    if(deny_ack || ack || idle) {
        R2CISingleTransferResult n=r2_ci_single_file_stage_transfer(db,expected,receipt-1,receipt,&selected);
        if(sqlite3_set_authorizer(db,NULL,NULL)!=SQLITE_OK) goto done;
        ok=!reader.reads && (idle?(n==R2_CI_SINGLE_TRANSFER_IDLE && !selected):
            (deny_ack?(n==R2_CI_SINGLE_TRANSFER_ERROR && !selected && fault.denied>0):
             (selected==receipt && n==R2_CI_SINGLE_TRANSFER_ACKNOWLEDGED)));
        goto done;
    }
    for(int unit=0;unit<1024;unit++) {
        R2CISingleTransferResult n=r2_ci_single_file_stage_transfer(db,expected,receipt-1,receipt,&selected);
        if(selected!=receipt || !sqlite3_get_autocommit(db)) break;
        if(n==R2_CI_SINGLE_TRANSFER_PROGRESS) {
            int64_t frames=0;
            if(prefix && !r2_ci_scalar(db,"SELECT count(*) FROM main.r2i_ci_extended_frame_v1;",&frames) && frames==2) {
                ok=!reader.reads;break;
            }
            continue;
        }
        if(n!=R2_CI_SINGLE_TRANSFER_NEEDS_SOURCE || prefix) break;
        if(verified) {ok=!reader.reads;break;}
        if(publish) {
            int64_t history=0;
            if(r2_ci_scalar(db,"SELECT serial FROM main.ci_history_epoch WHERE id=1;",&history)) break;
            for(int fail_probe=0;fail_probe<=1;fail_probe++) {
                R2CISingleDeliveryUnavailable outage={.reader=&reader,.fail_probe=fail_probe};
                int64_t after=0;
                if(r2_ci_single_file_delivery_step(db,expected,receipt,&sweep,
                       single_delivery_unavailable_read,&outage)!=R2_CI_SINGLE_SWEEP_WAIT ||
                    outage.failures!=1 ||
                    r2_ci_scalar(db,"SELECT serial FROM main.ci_history_epoch WHERE id=1;",&after) ||
                    after!=history) goto done;
            }
            puts("PASS single-file delivery preserved history across native probe and exact-read outages");
        }
        if(deny_publish && sqlite3_set_authorizer(db,deny_knowledge_write,&fault)!=SQLITE_OK) break;
        for(int visit=0;visit<1024;visit++) {
            R2CISingleSweepResult v=r2_ci_single_file_delivery_step(db,expected,receipt,&sweep,gap_reader,&reader);
            if(!sqlite3_get_autocommit(db)) break;
            if(v==R2_CI_SINGLE_SWEEP_PROGRESS) continue;
            ok=reader.reads>0 && (deny_publish?(v==R2_CI_SINGLE_SWEEP_ERROR && fault.denied>0):
                v==R2_CI_SINGLE_SWEEP_PUBLISHED);
            break;
        }
        break;
    }
done:
    if(sqlite3_set_authorizer(db,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(db)) ok=0;
    if(sqlite3_close(native)!=SQLITE_OK) ok=0;
    if(ok) printf("PASS disk single-file extended %s: receipt=%lld reader_calls=%d\n",
                  mode,(long long)receipt,reader.reads);
    return ok?0:-1;
}

int main(int argc,char **argv)
{
    int exercise=argc==12 && !strcmp(argv[11],"--exercise");
    int durable=argc==12 && !strcmp(argv[11],"--exercise-durable");
    int delivery=argc==13 && !strcmp(argv[11],"--exercise-delivery");
    int measure=argc==13 && !strcmp(argv[11],"--measure-delivery");
    int knowledge=argc==15 && !strcmp(argv[11],"--exercise-knowledge");
    int extended=argc==14 && !strcmp(argv[11],"--exercise-extended-cut");
    if(argc!=11 && !exercise && !durable && !delivery && !measure && !knowledge && !extended) {
        fprintf(stderr,"usage: %s FILE MANIFEST_SHA CATALOG_SHA WORK_SCHEMA QUEUE_SCHEMA INDEX_SCHEMA WORK QUEUE TARGET JOURNAL "
            "[--exercise | --exercise-durable | --exercise-delivery FIXTURE_NATIVE_DB | --measure-delivery FIXTURE_NATIVE_DB | --exercise-knowledge FIXTURE_NATIVE_DB RECEIPT MODE | --exercise-extended-cut FIXTURE_NATIVE_DB MODE]\n",argv[0]);
        return 2;
    }
    R2CISingleFileExpected expected={0};
    if(hex(argv[2],expected.source_manifest,32) || hex(argv[3],expected.catalog,32)) return 2;
    for(int i=0;i<3;i++) if(hex(argv[4+i],expected.source_schema[i],32)) return 2;
    R2EvidenceGeneration *tokens[]={&expected.lineage.workspace,&expected.lineage.queue,
        &expected.lineage.target,&expected.lineage.journal};
    for(int i=0;i<4;i++)
        if(hex(argv[7+i],tokens[i]->bytes,16) || !r2_evidence_generation_valid(tokens[i])) return 2;
    sqlite3 *db=NULL;
    if(sqlite3_open_v2(argv[1],&db,((measure || knowledge || extended || durable)?SQLITE_OPEN_READWRITE:SQLITE_OPEN_READONLY)|SQLITE_OPEN_NOFOLLOW|SQLITE_OPEN_FULLMUTEX,NULL)!=SQLITE_OK) {
        if(db) sqlite3_close(db);
        return 1;
    }
    R2CICoordinator actual={0};R2CIWorkspace snapshot={0};
    R2EvidenceGeneration q={0},target={0};
    int ok=sqlite3_exec(db,(measure || knowledge || extended || durable)?"PRAGMA foreign_keys=ON; PRAGMA synchronous=FULL;":"PRAGMA foreign_keys=ON; PRAGMA query_only=ON;",NULL,NULL,NULL)==SQLITE_OK &&
        !r2_ci_single_file_binding_snapshot(db,&expected,&actual,&snapshot) &&
        r2_ci_coordinator_same(&actual,&expected.lineage) &&
        !r2_ci_workspace_db_ready(db) && !r2_ci_schema_ready(db) &&
        r2_ci_queue_token(db,&q,&target)==-1;
    /* Negative-control rejection remains part of ordinary binding tests,
     * not the measured successful operation on a correctly bound file. */
    if(ok && !measure) {
        /* An externally supplied wrong catalog must fail closed without
         * leaving a read transaction or a partially returned binding. */
        R2CISingleFileExpected wrong=expected;
        wrong.catalog[0]^=1;
        R2CICoordinator rejected=actual;
        R2CIWorkspace rejected_workspace=snapshot;
        ok=r2_ci_single_file_binding_snapshot(db,&wrong,&rejected,&rejected_workspace)==-1 &&
            sqlite3_get_autocommit(db) &&
            !r2_evidence_generation_valid(&rejected.workspace) &&
            !r2_evidence_generation_valid(&rejected_workspace.store);
    }
    if(ok && exercise) ok=!exercise_copy(db,&expected);
    if(ok && durable) ok=!exercise_operations(&db,&expected);
    if(ok && delivery) ok=!exercise_extended(db,&expected,argv[12]);
    if(ok && measure) ok=!measure_delivery(db,&expected,argv[12]);
    if(ok && extended) ok=!exercise_extended_cut(db,&expected,argv[12],argv[13]);
    if(ok && knowledge) {
        char *end=NULL;errno=0;
        long long receipt=strtoll(argv[13],&end,10);
        ok=!errno && end && *argv[13] && !*end && receipt>0 && receipt<=INT64_MAX &&
            !exercise_knowledge_cut(db,&expected,argv[12],(int64_t)receipt,argv[14]);
    }
    if(sqlite3_close(db)!=SQLITE_OK) ok=0;
    if(ok && (measure || knowledge || extended)) { /* The disk fixture emitted its own result. */ }
    else if(ok && delivery) puts("Detached manifest transfer, sweep restart, publication and exact acknowledgment verified.");
    else if(ok && durable) puts("Detached disk owner admission, consolidation, reasoning and formation reopen cuts verified.");
    else if(ok) puts(exercise?"Detached binding and disposable operation exercise verified.":"Detached single-file role binding verified; legacy readiness rejected.");
    else fputs("Detached single-file role binding failed.\n",stderr);
    return ok?0:1;
}
