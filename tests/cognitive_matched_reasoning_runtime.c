#define _GNU_SOURCE
#include "r2_ci_single_file_scheduler_experiment.h"
#include "r2_ci_single_file_manifest_experiment.h"
#include "r2_ci_single_file_foreground_experiment.h"
#include "r2_ci_prepared_turn_context.h"
#include "r2_ci_prepared_reasoning_save.h"
#include "r2_ci_prepared_extended_build.h"
#include "r2_ci_prepared_formation.h"
#include "r2_ci_formation_model.h"
#include "r2_ci_prepared_turn_admission.h"
#include "r2_ci_prepared_cue_reconcile.h"
#include "r2_ci_prepared_classification.h"
#include "r2_ci_single_file_formation_experiment.h"
#include "r2_evidence_identity_sqlite.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* CI-22 / V30–V37 matched model-boundary experiment. All layouts
 * start from the same original C-generated initial concept (seed 6).
 * Each process handles one accepted or rejected model response, or the
 * pre-decision audit/stage sequence. No fixture inserts a reasoning row,
 * assessment, synthesis, adoption decision or result. No live R2. */
typedef enum { ONE=1, THREE=3, FOUR=4 } Layout;
typedef struct {
    Layout layout;
    sqlite3 *native,*combined,*work;
    int native_dir,reads;
    size_t quota[5];
    R2CISingleFileExpected expected;
    R2CISchedulerRuntime legacy;
    R2CIPreparedConnections prepared;
} Fixture;

static void decode_hex(const char *text,unsigned char *out,size_t n)
{
    assert(strlen(text)==2*n);
    for(size_t i=0;i<n;i++) {
        const char *digits="0123456789abcdef";
        const char *a=strchr(digits,text[2*i]),*b=strchr(digits,text[2*i+1]);
        assert(a && b);
        out[i]=(unsigned char)(((a-digits)<<4)|(b-digits));
    }
}
static void encode_hex(const unsigned char *bytes,size_t n,char *out)
{
    const char *digits="0123456789abcdef";
    for(size_t i=0;i<n;i++) {out[2*i]=digits[bytes[i]>>4];out[2*i+1]=digits[bytes[i]&15];}
    out[2*n]=0;
}
static void read_quota(Fixture *f,char **argv)
{
    for(size_t i=0;i<5;i++) {
        char *end=NULL;unsigned long n=strtoul(argv[i],&end,10);
        assert(end && *argv[i] && !*end && n && n<=SIZE_MAX);
        f->quota[i]=(size_t)n;
    }
}
static int idle(sqlite3 *db)
{return db && sqlite3_get_autocommit(db) && !sqlite3_next_stmt(db,NULL);}
static int derived_idle(const Fixture *f)
{
    if(f->layout==ONE) return idle(f->combined);
    if(f->layout==FOUR) return r2_ci_prepared_aux_connections(&f->prepared);
    return idle(f->legacy.work) && idle(f->legacy.queue) && idle(f->legacy.index);
}
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;
    assert(derived_idle(f) && idle(f->native));
    f->reads++;
    return r2_evidence_read_scoped_sqlite(f->native,owner,after,through,limit,out);
}
static void open_fixture(Fixture *f,int argc,char **argv)
{
    f->native_dir=-1;
    assert(argc>=6 && argv[4][0]=='/');
    if(!strcmp(argv[1],"one")) {
        assert(argc==15);f->layout=ONE;
        decode_hex(argv[6],f->expected.source_manifest,32);
        decode_hex(argv[7],f->expected.catalog,32);
        for(size_t i=0;i<3;i++) decode_hex(argv[8+i],f->expected.source_schema[i],32);
        R2EvidenceGeneration *tokens[]={&f->expected.lineage.workspace,&f->expected.lineage.queue,
            &f->expected.lineage.target,&f->expected.lineage.journal};
        for(size_t i=0;i<4;i++) decode_hex(argv[11+i],tokens[i]->bytes,16);
        assert(sqlite3_open_v2(argv[5],&f->combined,SQLITE_OPEN_READWRITE|SQLITE_OPEN_NOFOLLOW|SQLITE_OPEN_FULLMUTEX,NULL)==SQLITE_OK);
        assert(sqlite3_exec(f->combined,"PRAGMA foreign_keys=ON; PRAGMA synchronous=FULL;",NULL,NULL,NULL)==SQLITE_OK);
        R2CICoordinator actual={0};R2CIWorkspace snapshot={0};
        assert(!r2_ci_single_file_binding_snapshot(f->combined,&f->expected,&actual,&snapshot));
        f->work=f->combined;
    } else if(!strcmp(argv[1],"three")) {
        assert(argc==13);f->layout=THREE;read_quota(f,argv+8);
        assert(r2_ci_scheduler_open(&f->legacy,argv[5],argv[6],argv[7],f->quota)==R2_CI_PREPARE_OK);
        assert(!r2_ci_scheduler_enable_reasoning(&f->legacy));
        f->work=f->legacy.work;
        sqlite3 *roles[]={f->legacy.work,f->legacy.queue,f->legacy.index};
        for(size_t i=0;i<3;i++)
            assert(sqlite3_exec(roles[i],"PRAGMA synchronous=FULL;",NULL,NULL,NULL)==SQLITE_OK);
    } else {
        assert(!strcmp(argv[1],"four") && argc==16);f->layout=FOUR;read_quota(f,argv+11);
        f->native_dir=open(argv[6],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        assert(f->native_dir>=0 && !flock(f->native_dir,LOCK_EX|LOCK_NB));
        const char *paths[]={argv[7],argv[8],argv[9],argv[10]};
        R2CIPreparedAuxBinding binding={0};
        assert(!r2_ci_prepared_connections_open_semantic_native(&f->prepared,paths,f->native_dir,argv[5],f->quota,&binding));
        f->work=f->prepared.work;
        sqlite3 *roles[]={f->prepared.work,f->prepared.queue,f->prepared.episodic,f->prepared.knowledge};
        for(size_t i=0;i<4;i++)
            assert(sqlite3_exec(roles[i],"PRAGMA synchronous=FULL;",NULL,NULL,NULL)==SQLITE_OK);
    }
    assert(sqlite3_open_v2(argv[4],&f->native,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW,NULL)==SQLITE_OK);
    assert(derived_idle(f) && idle(f->native));
}
static void close_fixture(Fixture *f)
{
    assert(derived_idle(f) && idle(f->native));
    assert(sqlite3_close(f->native)==SQLITE_OK);
    if(f->layout==ONE) assert(sqlite3_close(f->combined)==SQLITE_OK);
    else if(f->layout==THREE) r2_ci_scheduler_close(&f->legacy);
    else assert(!r2_ci_prepared_connections_close(&f->prepared) && !close(f->native_dir));
}
static void load_thread(Fixture *f,int64_t id,R2CIThread *t)
{
    if(f->layout!=ONE) {assert(r2_ci_thread_load(f->work,id,t)==1);return;}
    assert(sqlite3_exec(f->work,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK);
    assert(r2_ci_single_file_current_tx(f->work,&f->expected));
    assert(r2_ci_thread_load_tx(f->work,id,t)==1);
    assert(!r2_ci_finish(f->work,1));
}
static void prepare_input(Fixture *f,const R2CIThread *thread,
    R2CIConceptSelection *sel,R2CISingleSelection *single,R2CIReasoningInput *in)
{
    if(f->layout==FOUR) {
        R2CIPreparedConceptStatus n=R2_CI_PREPARED_CONCEPT_RETRY;
        for(int i=0;i<128 && n==R2_CI_PREPARED_CONCEPT_RETRY;i++)
            n=r2_ci_prepared_selection_begin(&f->prepared,f->quota,thread->id,thread->version,NULL,NULL,sel);
        assert(n==R2_CI_PREPARED_CONCEPT_PROGRESS);
        for(int i=0;i<R2_CI_CONCEPT_SOURCE_MAX+128 && n==R2_CI_PREPARED_CONCEPT_PROGRESS;i++)
            n=r2_ci_prepared_selection_step(&f->prepared,f->quota,sel,reader,f,0,NULL,NULL);
        assert(n==R2_CI_PREPARED_CONCEPT_COMPLETE);
        assert(r2_ci_prepared_reasoning_input(&f->prepared,f->quota,sel,reader,f,NULL,NULL,in)==R2_CI_PREPARED_REASON_INPUT_READY);
    } else {
        R2CIConceptRefreshResult n=R2_CI_CONCEPT_REFRESH_RETRY;
        R2CISchedulerRuntime *s=&f->legacy;const R2CICoordinator *b=&s->recurrent.maintenance;
        for(int i=0;i<128 && n==R2_CI_CONCEPT_REFRESH_RETRY;i++)
            n=f->layout==ONE?r2_ci_single_file_selection_begin(f->work,&f->expected,thread->id,thread->version,single):
                r2_ci_concept_selection_begin(b,s->work,s->queue,s->index,thread->id,thread->version,sel);
        assert(n==R2_CI_CONCEPT_REFRESH_PROGRESS);
        for(int i=0;i<R2_CI_CONCEPT_SOURCE_MAX+128 && n==R2_CI_CONCEPT_REFRESH_PROGRESS;i++)
            n=f->layout==ONE?r2_ci_single_file_selection_step(single,reader,f):
                r2_ci_concept_selection_step(b,s->work,s->queue,s->index,sel,reader,f);
        assert(n==R2_CI_CONCEPT_REFRESH_COMPLETE);
        if(f->layout==ONE)
            assert(r2_ci_single_file_reasoning_input(single,reader,f,NULL,NULL,in)==1);
        else
            assert(r2_ci_reasoning_input(b,s->work,s->queue,s->index,sel,reader,f,NULL,NULL,in)==1);
    }
    assert(in->json && in->count && in->thread==thread->id && in->version==thread->version);
    assert(derived_idle(f) && idle(f->native));
}
static void build_offer(Fixture *f,const R2CIThread *t)
{
    if(f->layout==FOUR) {
        R2CIExtendedOffer offer={0};R2CIPreparedExtendedBuildStatus n=R2_CI_PREPARED_EXT_BUILD_AUDIT;
        for(int i=0;i<512 && (n==R2_CI_PREPARED_EXT_BUILD_AUDIT || n==R2_CI_PREPARED_EXT_BUILD_STAGE);i++)
            n=r2_ci_prepared_extended_build_step(&f->prepared,f->quota,t->id,t->version,NULL,NULL,&offer);
        assert(n==R2_CI_PREPARED_EXT_BUILD_OFFER);
    } else {
        R2CISchedulerRuntime *s=&f->legacy;const R2CICoordinator *b=&s->recurrent.maintenance;
        R2CIExtendedAuditResult audit=R2_CI_EXT_AUDIT_PROGRESS;int advanced=0;
        for(int i=0;i<256 && audit==R2_CI_EXT_AUDIT_PROGRESS;i++)
            audit=f->layout==ONE?r2_ci_single_file_audit_step(f->work,&f->expected,t->id,t->version,&advanced):
                r2_ci_extended_audit_durable_step(b,s->work,s->queue,s->index,t->id,t->version,&advanced);
        assert(audit==R2_CI_EXT_AUDIT_COMPLETE);
        int n=1;unsigned char manifest[32];
        for(int i=0;i<512 && n==1;i++)
            n=f->layout==ONE?r2_ci_single_file_stage_build(f->work,&f->expected,t->id,t->version,manifest):
                r2_ci_extended_stage_step(b,s->work,s->queue,s->index,t->id,t->version);
        assert(!n);
    }
    assert(!f->reads && derived_idle(f));
}
static int accept(Fixture *f,const R2CIConceptSelection *sel,const R2CISingleSelection *single,
    const R2CIReasoningInput *in,struct json_object *response,R2CIThread *saved)
{
    if(f->layout==FOUR) {
        R2CIPreparedReasonSaveStatus n=r2_ci_prepared_reasoning_accept(&f->prepared,f->quota,sel,in,response,reader,f,NULL,NULL,saved);
        return n==R2_CI_PREPARED_REASON_SAVE_COMMITTED?1:n==R2_CI_PREPARED_REASON_SAVE_ERROR?-1:0;
    }
    if(f->layout==ONE) {
        R2CIConceptResult n=r2_ci_single_file_reasoning_parse_save(single,in,response,reader,f,saved);
        return n==R2_CI_CONCEPT_OK?1:n==R2_CI_CONCEPT_ERROR?-1:0;
    }
    R2CISchedulerRuntime *s=&f->legacy;const R2CICoordinator *b=&s->recurrent.maintenance;
    R2CIReasoningDecision d={0};
    if(r2_ci_reasoning_parse(in,response,&d)) return -1;
    int current=r2_ci_reasoning_input_current(b,s->work,s->queue,s->index,sel,in,reader,f);
    if(current!=1) return current;
    R2CIConceptResult n=r2_ci_reasoning_save(b,s->work,s->queue,s->index,sel,&d,reader,f,saved);
    return n==R2_CI_CONCEPT_OK?1:n==R2_CI_CONCEPT_ERROR?-1:0;
}
static void add(struct json_object *obj,const char *key,struct json_object *value)
{assert(!r2_ci_reasoning_json_add(obj,key,value));}
static struct json_object *source_receipts(const R2CIReasoningInput *in)
{
    struct json_object *array=json_object_new_array();assert(array);
    for(size_t i=0;i<in->count;i++) {
        const R2CIRevision *r=&in->items[i].receipt;
        char generation[33],digest[65];
        encode_hex(r->key.generation.bytes,16,generation);encode_hex(r->digest,32,digest);
        struct json_object *row=json_object_new_object();assert(row);
        add(row,"generation",json_object_new_string(generation));add(row,"owner",json_object_new_int(r->key.owner));
        add(row,"native_id",json_object_new_int64(r->key.id));add(row,"observation",json_object_new_int64(r->observation));
        add(row,"revision",json_object_new_int64(r->revision));add(row,"digest",json_object_new_string(digest));
        assert(!json_object_array_add(array,row));
    }
    return array;
}
/* Consume the accepted result through the original foreground formatter.
 * The caller selects a non-endpoint native cue. A later correction to a
 * private native endpoint must invalidate its present-tense synthesis. */
static R2CITurnConceptContext read_context(Fixture *f,int64_t id)
{
    R2EvidenceScopedPage p={0};
    assert(!reader(f,R2_EVIDENCE_LIFE_LOG,id-1,id,1,&p) && p.page.count==1);
    R2CITurnCueReceipt observed={.key={p.generation,R2_EVIDENCE_LIFE_LOG,id}};
    assert(r2_evidence_key_valid(&observed.key) &&
        !r2_ci_digest_record(&observed.key,p.page.records,observed.digest));
    r2_evidence_scoped_release(&p);
    R2CITurnConceptContext v={0};
    int n;
    if(f->layout==ONE)
        n=r2_ci_single_file_turn_context(f->combined,&f->expected,&observed.key.generation,&id,1,&observed,reader,f,&v);
    else if(f->layout==FOUR)
        n=r2_ci_prepared_turn_context(&f->prepared,&observed.key.generation,&id,1,&observed,reader,f,&v);
    else {
        const R2CICoordinator *b=&f->legacy.recurrent.maintenance;
        n=r2_ci_turn_concept_context_observed_counted(f->legacy.index,&b->target,&b->journal,
            &observed.key.generation,&id,1,&observed,reader,f,&v);
    }
    assert(n==1 && v.adoption.extended && v.adoption.id>0 && v.cue.id==id);
    return v;
}
static void recall(Fixture *f,int64_t id,const char *phase,struct json_object *report)
{
    R2CITurnConceptContext v=read_context(f,id);
    int current=!strcmp(phase,"recall");
    if(current)
        assert(v.adoption.state==R2_CI_ADOPTION_CURRENT && v.sources==v.verified &&
            v.historical_roots==53 && v.synthesis[0] && v.feedback_anchor.key.id>0);
    else {
        assert(!v.historical_roots && !v.synthesis[0] && !v.feedback_anchor.key.id);
        if(!strcmp(phase,"recall-disputed") || !strcmp(phase,"recall-committed"))
            assert(v.adoption.state==R2_CI_ADOPTION_DISPUTED);
        else {
            assert(v.adoption.state==R2_CI_ADOPTION_RECONSIDER);
            if(!strcmp(phase,"recall-revised")) assert(v.verified<v.sources);
        }
    }
    int64_t cue=0;R2CITurnCueReceipt feedback={0};
    char *context=r2_ci_turn_context_text(&v,&cue,&feedback);
    assert(context && cue==id);
    add(report,"context",json_object_new_string(context));
    add(report,"cue",json_object_new_int64(cue));
    add(report,"candidate",json_object_new_int64(v.review.candidate));
    add(report,"receipt",json_object_new_int64(v.adoption.id));
    add(report,"historical_roots",json_object_new_int64(v.historical_roots));
    add(report,"verified",json_object_new_int64((int64_t)v.verified));
    add(report,"sources",json_object_new_int64((int64_t)v.sources));
    add(report,"feedback_anchor",json_object_new_int64(feedback.key.id));
    add(report,"current",json_object_new_boolean(current));
    add(report,"state",json_object_new_int(v.adoption.state));
    free(context);
}

/* V37: carry an actual foreground feedback anchor into the existing
 * formation queue. A null proposal only creates a comparison opportunity;
 * the later explicit model response owns the contradictory classification. */
static void feedback_offer(Fixture *f,int64_t cue,struct json_object *report)
{
    R2CITurnConceptContext v=read_context(f,cue);
    R2CITurnCueReceipt anchor=v.feedback_anchor;
    assert(v.adoption.state==R2_CI_ADOPTION_CURRENT && r2_evidence_key_valid(&anchor.key));
    int64_t turn=0,offer=0;
    assert(!r2_ci_scalar(f->native,"SELECT max(id) FROM r2_log_events;",&turn) && turn>anchor.key.id);
    R2EvidenceScopedPage page={0};
    assert(!reader(f,R2_EVIDENCE_LIFE_LOG,turn-1,turn,1,&page) && page.page.count==1 &&
        !memcmp(page.generation.bytes,anchor.key.generation.bytes,16));
    r2_evidence_scoped_release(&page);
    R2CIFormationInput in={0};R2CIFormationResult result={0};
    if(f->layout==ONE) {
        R2CIFormationOffer o={0};
        assert(!r2_ci_single_file_formation_add(f->combined,&f->expected,&anchor.key.generation,anchor.key.id,turn,&offer));
        assert(r2_ci_single_file_formation_read(f->combined,&f->expected,offer,&o)==1);
        assert(r2_ci_single_file_formation_prepare(f->combined,&f->expected,&o,reader,f,NULL,NULL,&in)==R2_CI_FORMATION_READY);
    } else if(f->layout==FOUR) {
        R2CIPreparedConnections *p=&f->prepared;
        R2EvidenceGeneration q={0},t={0};
        memcpy(q.bytes,p->manifest.token[R2_CI_PREPARED_QUEUE_TOKEN],16);
        memcpy(t.bytes,p->manifest.token[R2_CI_PREPARED_TARGET_TOKEN],16);
        assert(r2_ci_prepared_turn_queue_check(p)==1 &&
            !r2_ci_formation_offer_add(p->queue,&q,&t,&anchor.key.generation,anchor.key.id,turn,&offer));
        assert(r2_ci_prepared_formation_visit(p,offer,reader,f,NULL,NULL,&in,&result)==R2_CI_PREPARED_FORM_INPUT);
    } else {
        R2CISchedulerRuntime *s=&f->legacy;const R2CICoordinator *b=&s->recurrent.maintenance;
        assert(!r2_ci_formation_offer_add(s->queue,&b->queue,&b->target,&anchor.key.generation,anchor.key.id,turn,&offer));
        R2CIFormationNext next=R2_CI_FORM_NEXT_IDLE;
        for(int i=0;i<8 && next!=R2_CI_FORM_NEXT_INPUT;i++) {
            next=r2_ci_scheduler_formation_next(s,reader,f,&in);
            assert(next!=R2_CI_FORM_NEXT_ERROR);
        }
        assert(next==R2_CI_FORM_NEXT_INPUT);
    }
    assert(offer>0 && in.offer.id==offer && in.offer.prior==anchor.key.id && in.offer.turn==turn &&
        !memcmp(in.receipts[0].digest,anchor.digest,R2_CI_DIGEST_BYTES) &&
        !strcmp(in.user[1],"I changed my preference"));
    struct json_object *reply=json_tokener_parse("{\"proposal\":null}");assert(reply);
    R2CIFormationDecision d={0};assert(!r2_ci_formation_parse(&in,reply,&d) && !d.propose);
    if(f->layout==ONE)
        assert(!r2_ci_single_file_formation_accept(f->combined,&f->expected,&in,&d,reader,f,&result));
    else if(f->layout==FOUR)
        assert(r2_ci_prepared_formation_accept(&f->prepared,&in,&d,reader,f,&result)==R2_CI_PREPARED_FORM_ACKED);
    else assert(!r2_ci_scheduler_formation_accept(&f->legacy,&in,&d,reader,f,&result));
    assert(!result.candidate);
    for(int i=0;i<32;i++) {
        R2CICueReconcile r={0};
        if(f->layout==ONE)
            assert(r2_ci_cue_reconcile_step_using(f->combined,r2_ci_single_file_index_layout,&f->expected,&r)>=0);
        else if(f->layout==FOUR) {
            R2CIPreparedCueReport p={0};
            R2CIPreparedCueStatus n=r2_ci_prepared_cue_reconcile(&f->prepared,NULL,NULL,&p);
            assert(n==R2_CI_PREPARED_CUE_PROGRESS || n==R2_CI_PREPARED_CUE_IDLE);
        } else assert(r2_ci_cue_reconcile_step(f->legacy.index,&r)>=0);
        v=read_context(f,cue);
        if(!v.review.comparison_pending) break;
    }
    assert(!v.review.comparison_pending && v.review.comparisons==1 &&
        v.adoption.state==R2_CI_ADOPTION_RECONSIDER && !v.synthesis[0]);
    add(report,"offer",json_object_new_int64(offer));add(report,"prior",json_object_new_int64(anchor.key.id));
    add(report,"turn",json_object_new_int64(turn));add(report,"prior_text",json_object_new_string(in.user[0]));
    add(report,"current_text",json_object_new_string(in.user[1]));add(report,"response",reply);
}
/* The real destination transaction must finish before the independent
 * workspace ACK. Do not add a TEMP trigger to a layout-bound catalog:
 * a commit hook scoped to the exact updated receipt denies only that ACK.
 * SQLite performs the rollback; the already committed evidence remains. */
typedef struct {int64_t receipt;int armed,updates,denied;} FeedbackFault;
static void feedback_ack_updated(void *ctx,int action,const char *db,const char *table,sqlite3_int64 row)
{
    FeedbackFault *f=ctx;
    if(action==SQLITE_UPDATE && db && table && !strcmp(db,"main") &&
        !strcmp(table,"ci_concept_reasoning") && row==f->receipt) {
        f->armed=1;f->updates++;
    }
}
static int feedback_ack_commit(void *ctx)
{
    FeedbackFault *f=ctx;
    if(!f->armed) return 0;
    f->armed=0;f->denied++;return 1;
}
static int feedback_unavailable(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=ctx;
    (void)owner;(void)after;(void)through;(void)limit;
    f->reads++;*out=(R2EvidenceScopedPage){0};return -1;
}
static void feedback_deliver(Fixture *f,int64_t receipt,const char *phase,struct json_object *report)
{
    int fail=!strcmp(phase,"feedback-deliver-fail");
    FeedbackFault fault={.receipt=receipt};
    if(fail) {
        sqlite3_update_hook(f->work,feedback_ack_updated,&fault);
        sqlite3_commit_hook(f->work,feedback_ack_commit,&fault);
    }
    R2CISourceReader read=fail?reader:feedback_unavailable;
    if(f->layout==FOUR) {
        R2CIPreparedClassificationReport r={0};
        R2CIPreparedClassificationStatus n=r2_ci_prepared_classification_process(&f->prepared,f->quota,receipt,read,f,NULL,NULL,&r);
        if(fail) assert(n==R2_CI_PREPARED_CLASS_RECOVERY_REQUIRED && r.receipt==receipt);
        else assert(n==R2_CI_PREPARED_CLASS_PROGRESS && r.receipt==receipt && r.state==R2_CI_REASON_APPLIED);
    } else {
        R2CIReasoningReceipt r={0};
        int n=f->layout==ONE?r2_ci_single_file_reasoning_step(f->combined,&f->expected,receipt-1,receipt,read,f,&r):
            r2_ci_reasoning_pending_step_range(&f->legacy.recurrent.maintenance,f->legacy.work,f->legacy.queue,f->legacy.index,
                receipt-1,receipt,read,f,&r);
        if(fail) assert(n==-1);
        else assert(n==1 && r.id==receipt && r.state==R2_CI_REASON_APPLIED && r.decision.polarity==-1);
    }
    if(fail) {
        sqlite3_update_hook(f->work,NULL,NULL);
        sqlite3_commit_hook(f->work,NULL,NULL);
        assert(fault.updates==1 && fault.denied==1 && !fault.armed && f->reads>0 && derived_idle(f));
    } else assert(!f->reads);
    add(report,"receipt",json_object_new_int64(receipt));
    add(report,"applied",json_object_new_boolean(!fail));
    add(report,"ack_commit_denied",json_object_new_boolean(fail));
}

int main(int argc,char **argv)
{
    assert(argc>=6);
    Fixture *f=calloc(1,sizeof(*f));assert(f);open_fixture(f,argc,argv);
    char *end=NULL;int64_t id=strtoll(argv[2],&end,10);assert(id>0 && end && !*end);
    const char *phase=argv[3];
    struct json_object *report=json_object_new_object();assert(report);
    add(report,"phase",json_object_new_string(phase));
    if(!strncmp(phase,"recall",6) || !strcmp(phase,"feedback-offer") || (!strcmp(phase,"feedback-deliver") || !strcmp(phase,"feedback-deliver-fail"))) {
        if(!strcmp(phase,"feedback-offer")) feedback_offer(f,id,report);
        else if(!strcmp(phase,"feedback-deliver") || !strcmp(phase,"feedback-deliver-fail")) feedback_deliver(f,id,phase,report);
        else recall(f,id,phase,report);
        add(report,"native_reads",json_object_new_int(f->reads));
        close_fixture(f);free(f);
        puts(json_object_to_json_string_ext(report,JSON_C_TO_STRING_PLAIN));json_object_put(report);
        return 0;
    }
    R2CIThread before={0},saved={0},after={0};load_thread(f,id,&before);
    add(report,"before",json_object_new_int64(before.version));
    if(!strcmp(phase,"build")) {
        build_offer(f,&before);load_thread(f,id,&after);
        assert(r2_ci_thread_equal(&before,&after));
    } else {
        R2CIConceptSelection *sel=calloc(1,sizeof(*sel));
        R2CISingleSelection *single=calloc(1,sizeof(*single));
        R2CIReasoningInput in={0};assert(sel && single);
        prepare_input(f,&before,sel,single,&in);
        const char *choice=NULL;char response[512],seal[65],manifest[65];
        int reject=!strcmp(phase,"reject");
        if(reject) {
            assert(in.extended_slot==1);
            choice="{\"wait\":false,\"note\":\"Wrong quote.\",\"classification\":{\"slot\":1,\"polarity\":1,\"quote\":\"absent fixture wording\"}}";
        } else if(!strcmp(phase,"assess")) {
            assert(in.extended_slot==1 && in.extended.next.ref>0 &&
                r2_evidence_key_equal(&in.extended.next.key,&in.items[0].receipt.key) && !in.extended_adopt_allowed);
            choice="{\"wait\":false,\"note\":\"Read this root.\",\"classification\":null,\"extended_review\":"
                "{\"slot\":1,\"kind\":\"support\",\"note\":\"The original reported preference supports this scope.\"}}";
            add(report,"root",json_object_new_int64(in.extended.next.key.id));
        } else if(!strcmp(phase,"synthesis")) {
            assert(in.extended_synthesis_available && in.extended_synthesis.count && !in.extended.next.ref && !in.extended_adopt_allowed);
            choice="{\"wait\":false,\"note\":\"Integrate this page.\",\"classification\":null,\"extended_synthesis\":"
                "{\"note\":\"A revisable scoped pattern across the supplied preferences.\"}}";
        } else if(!strcmp(phase,"feedback-save")) {
            int64_t turn=0;size_t slot=0;
            assert(!r2_ci_scalar(f->native,"SELECT max(id) FROM r2_log_events;",&turn) && !in.comparison_gap);
            const R2CIConceptSelection *chosen=f->layout==ONE?&single->selection:sel;
            assert(chosen->refresh.sources.comparison_selected.id>0 &&
                chosen->refresh.sources.comparison_selected.key.id==turn);
            for(size_t i=0;i<in.count;i++) {
                if(r2_evidence_key_equal(&in.items[i].receipt.key,&chosen->refresh.sources.comparison_selected.key)) {
                    assert(!slot && !strcmp(in.items[i].text,"I changed my preference"));slot=i+1;
                }
            }
            assert(slot);
            int n=snprintf(response,sizeof(response),"{\"wait\":true,\"note\":\"The new report contradicts the prior interpretation.\","
                "\"classification\":{\"slot\":%zu,\"polarity\":-1,\"quote\":\"I changed my preference\"}}",slot);
            assert(n>0 && (size_t)n<sizeof(response));choice=response;
            add(report,"root",json_object_new_int64(turn));
        } else {
            assert(!strcmp(phase,"adopt") && in.extended_adopt_allowed && !in.adopt_allowed &&
                !in.cumulative_adopt_allowed && in.extended_synthesis.last.through==53);
            encode_hex(in.extended_offer.seal,32,seal);encode_hex(in.extended_offer.manifest,32,manifest);
            assert(strstr(in.json,seal));
            int n=snprintf(response,sizeof(response),"{\"wait\":true,\"note\":\"Accept the scoped pattern as revisable.\","
                "\"classification\":null,\"knowledge\":{\"kind\":\"adopt_extended\",\"seal\":\"%s\"}}",seal);
            assert(n>0 && (size_t)n<sizeof(response));choice=response;
            add(report,"offer_manifest",json_object_new_string(manifest));add(report,"offer_seal",json_object_new_string(seal));
        }
        struct json_object *request=json_tokener_parse(in.json),*reply=json_tokener_parse(choice);
        assert(request && reply);
        add(report,"request",request);add(report,"response",json_object_get(reply));
        add(report,"sources",source_receipts(&in));
        int rc=accept(f,sel,single,&in,reply,&saved);
        json_object_put(reply);load_thread(f,id,&after);
        if(reject) assert(rc==-1 && !saved.id && r2_ci_thread_equal(&before,&after));
        else assert(rc==1 && before.version<INT64_MAX && saved.version==before.version+1 &&
            r2_ci_thread_equal(&saved,&after));
        add(report,"accepted",json_object_new_boolean(!reject));
        r2_ci_reasoning_input_release(&in);free(single);free(sel);
    }
    add(report,"after",json_object_new_int64(after.version));
    add(report,"native_reads",json_object_new_int(f->reads));
    close_fixture(f);free(f);
    puts(json_object_to_json_string_ext(report,JSON_C_TO_STRING_PLAIN));json_object_put(report);
    return 0;
}
