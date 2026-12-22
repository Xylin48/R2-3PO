#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
#include "r2_ci_reasoning_model.h"
#include "r2_ci_formation_model.h"
#include "r2_ci_turn_context.h"
#include "r2_ci_stage_pair_experiment.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <unistd.h>
static int yield_on_receipt_check(void *ctx){return --*(int *)ctx==0;}
static int fixture_log_bounds(void *ctx,R2EvidenceBounds *out)
{return r2_evidence_read_bounds_sqlite(ctx,R2_EVIDENCE_LIFE_LOG,out);}
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
/* Replay a real, wire-validated manifest through both physical namespaces.
 * The production source is read-only to this experiment. It does not route
 * the scheduler or downstream knowledge tables into the experimental file. */
static void stage_pair_wire_roundtrip(sqlite3 *source,const R2CIExtendedStage *original,
    int frames,const R2CICoordinator *binding,const char *directory)
{
    R2CIStagePairIdentity id={.workspace=binding->workspace,.queue=binding->queue,
        .target=binding->target,.journal=binding->journal};
    char path[512];
    int length=snprintf(path,sizeof(path),"%s/stage-pair-experiment.db",directory);
    assert(length>0 && (size_t)length<sizeof(path));
    sqlite3 *w=NULL,*i=NULL;
    assert(sqlite3_open(path,&w)==SQLITE_OK && !r2_ci_stage_pair_create(w,&id));
    assert(sqlite3_open(path,&i)==SQLITE_OK && !r2_ci_stage_pair_validate(i,&id));
    sql(i,"PRAGMA foreign_keys=ON;");
    const unsigned char *digest=original->header.digest;
    R2CIExtendedStage current={0};
    assert(!r2_ci_stage_begin_named(w,R2_CI_STAGE_NAMES_WORKSPACE,&original->header));
    assert(!r2_ci_stage_load_named(i,R2_CI_STAGE_NAMES_INDEX,digest,&current));
    for(int pos=1;pos<=frames;pos++) {
        R2CIExtendedFrame frame={0};
        assert(r2_ci_stage_read(source,digest,pos,&frame)==1);
        assert(r2_ci_stage_append_expected_named(w,R2_CI_STAGE_NAMES_WORKSPACE,digest,pos,&frame,original->seal)==1);
        assert(!r2_ci_stage_append_named(w,R2_CI_STAGE_NAMES_WORKSPACE,digest,pos,&frame));
    }
    assert(r2_ci_stage_load_named(w,R2_CI_STAGE_NAMES_WORKSPACE,digest,&current)==1 &&
        current.sealed && !memcmp(current.seal,original->seal,32));
    for(int pos=1;pos<=frames;pos++)
        assert(r2_ci_stage_verify_durable_named(w,R2_CI_STAGE_NAMES_WORKSPACE,digest)==1);
    assert(!r2_ci_stage_verify_durable_named(w,R2_CI_STAGE_NAMES_WORKSPACE,digest));
    assert(!r2_ci_stage_load_named(i,R2_CI_STAGE_NAMES_INDEX,digest,&current));
    assert(!r2_ci_stage_begin_named(i,R2_CI_STAGE_NAMES_INDEX,&original->header));
    for(int pos=1;pos<=frames;pos++) {
        R2CIExtendedFrame frame={0};
        assert(r2_ci_stage_read_named(w,R2_CI_STAGE_NAMES_WORKSPACE,digest,pos,&frame)==1);
        if(pos==2) {
            sql(i,"CREATE TEMP TRIGGER fail_index_cursor BEFORE UPDATE ON r2i_ci_extended_manifest_v1 "
                  "BEGIN SELECT RAISE(ABORT,'injected index cursor failure'); END;");
            assert(r2_ci_stage_append_named(i,R2_CI_STAGE_NAMES_INDEX,digest,pos,&frame)<0);
            assert(scalar(i,"SELECT count(*) FROM r2i_ci_extended_frame_v1;")==1);
            assert(scalar(w,"SELECT verified FROM r2w_ci_extended_verify_v1;")==1);
            sql(i,"DROP TRIGGER temp.fail_index_cursor;");
        }
        assert(r2_ci_stage_append_expected_named(i,R2_CI_STAGE_NAMES_INDEX,digest,pos,&frame,original->seal)==1);
        if(pos==frames/2) {
            assert(sqlite3_close(i)==SQLITE_OK && sqlite3_open(path,&i)==SQLITE_OK);
            sql(i,"PRAGMA foreign_keys=ON;");
            assert(!r2_ci_stage_pair_validate(i,&id));
            assert(r2_ci_stage_load_named(i,R2_CI_STAGE_NAMES_INDEX,digest,&current)==1 &&
                current.position==pos && !current.sealed);
        }
    }
    for(int pos=1;pos<=frames;pos++)
        assert(r2_ci_stage_verify_durable_named(i,R2_CI_STAGE_NAMES_INDEX,digest)==1);
    assert(!r2_ci_stage_verify_durable_named(i,R2_CI_STAGE_NAMES_INDEX,digest));
    assert(r2_ci_stage_load_named(i,R2_CI_STAGE_NAMES_INDEX,digest,&current)==1 &&
        current.sealed && !memcmp(current.seal,original->seal,32));
    assert(scalar(w,"SELECT verified FROM r2w_ci_extended_verify_v1;")==1);
    assert(scalar(i,"SELECT verified FROM r2i_ci_extended_verify_v1;")==1);
    R2CIExtendedStageReader independent={0};
    assert(r2_ci_stage_verify_begin_named(i,R2_CI_STAGE_NAMES_INDEX,digest,&independent)==1);
    assert(r2_ci_stage_verify_next(i,&independent)==-1);
    for(int pos=1;pos<=frames;pos++) assert(r2_ci_stage_verify_next_named(i,&independent)==1);
    assert(!r2_ci_stage_verify_next_named(i,&independent));
    assert(!memcmp(independent.stage.seal,original->seal,32));
    assert(r2_ci_stage_verify_begin_named(i,R2_CI_STAGE_NAMES_INDEX,digest,&independent)==1);
    sql(w,"UPDATE r2w_ci_extended_frame_v1 SET payload=payload WHERE position=1;");
    /* Physical data_version is broader than role-local durable epochs. */
    assert(r2_ci_stage_verify_next_named(i,&independent)==-1);
    assert(!scalar(w,"SELECT count(*) FROM r2w_ci_extended_verify_v1;"));
    assert(scalar(i,"SELECT verified FROM r2i_ci_extended_verify_v1;")==1);
    assert(!r2_ci_stage_pair_validate(w,&id));
    assert(sqlite3_close(i)==SQLITE_OK && sqlite3_close(w)==SQLITE_OK && !unlink(path));
}

static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
typedef struct {
    sqlite3 *source;
    int fail_probe;
    int failures;
} DeliveryUnavailable;

static int delivery_unavailable_read(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    DeliveryUnavailable *fault=ctx;
    if(fault->fail_probe==(after==0 && through==0)) {
        fault->failures++;
        return -1;
    }
    return reader(fault->source,owner,after,through,limit,out);
}

/* A committed classification must be acknowledged without reopening
 * its native source, even if that owner is no longer available. */
static int feedback_unavailable_reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    (void)owner;(void)after;(void)through;(void)limit;(void)out;
    ++*(int *)ctx;return -1;
}
/* Mutate only the destination binding after a native source read. The
 * foreground connection is separate and must observe the new token in
 * its final read snapshot, even when every evidence row is unchanged. */
typedef struct {
    sqlite3 *source,*writer;
    const char *statement;
    R2EvidenceGeneration replacement;
    int fired;
} TurnBindingRace;
static void set_turn_binding(sqlite3 *db,const char *statement,const R2EvidenceGeneration *value)
{
    sqlite3_stmt *st=NULL;
    assert(sqlite3_get_autocommit(db) &&
        sqlite3_prepare_v2(db,statement,-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_blob(st,1,value->bytes,16,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(db)==1 &&
        sqlite3_finalize(st)==SQLITE_OK);
}
static int turn_binding_reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    TurnBindingRace *race=context;
    int rc=reader(race->source,owner,after,through,limit,out);
    if(!rc && !race->fired) {
        set_turn_binding(race->writer,race->statement,&race->replacement);
        race->fired=1;
    }
    return rc;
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

static R2CIInventoryState catalog(sqlite3 *db,int64_t id)
{
    R2CIInventoryState v={0};
    for(int i=0;i<300;i++) {
        assert(r2_ci_inventory_step(db,id,&v)>=0);
        if(v.complete) return v;
    }
    assert(0);return v;
}
static int parse(R2CIReasoningInput *in,const char *s,R2CIReasoningDecision *d)
{
    struct json_object *o=json_tokener_parse(s);assert(o);
    int rc=r2_ci_reasoning_parse(in,o,d);json_object_put(o);return rc;
}
static int prepare_result(R2CISchedulerRuntime *s,sqlite3 *src,const R2CIThread *t,
    R2CIConceptSelection *selection,R2CIReasoningInput *in)
{
    const R2CICoordinator *b=&s->recurrent.maintenance;
    R2CIConceptRefreshResult begun=R2_CI_CONCEPT_REFRESH_RETRY;
    for(int page=0;page<32 && begun==R2_CI_CONCEPT_REFRESH_RETRY;page++)
        begun=r2_ci_concept_selection_begin(b,s->work,s->queue,s->index,t->id,t->version,selection);
    assert(begun==R2_CI_CONCEPT_REFRESH_PROGRESS);
    while(selection->result==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(b,s->work,s->queue,s->index,selection,reader,src);
        assert(rc==R2_CI_CONCEPT_REFRESH_PROGRESS || rc==R2_CI_CONCEPT_REFRESH_COMPLETE);
    }
    return r2_ci_reasoning_input(b,s->work,s->queue,s->index,selection,reader,src,NULL,NULL,in);
}
/* Fail closed throughout a bounded rebuild, not merely on its final visit. */
static void expect_selection_error(R2CISchedulerRuntime *s,const R2CIThread *t,R2CIConceptSelection *sel)
{
    for(int page=0;page<32;page++) {
        R2CIConceptRefreshResult result=r2_ci_concept_selection_begin(&s->recurrent.maintenance,
            s->work,s->queue,s->index,t->id,t->version,sel);
        assert(!sel->thread);
        if(result==R2_CI_CONCEPT_REFRESH_ERROR) return;
        assert(result==R2_CI_CONCEPT_REFRESH_RETRY);
    }
    assert(0);
}
static void prepare(R2CISchedulerRuntime *s,sqlite3 *src,const R2CIThread *t,
    R2CIConceptSelection *selection,R2CIReasoningInput *in)
{
    int result=prepare_result(s,src,t,selection,in);
    if(result!=1) fprintf(stderr,"Reasoning input failed for thread %" PRId64 " version %" PRId64 " with status %d\n",
        t->id,t->version,result);
    assert(result==1);
}
/* Differential check: the exact aggregate cache must match a cold
 * read of both ledgers and the independent assessment tail. */
static void compare_cold_progress(R2CISchedulerRuntime *s,const R2CIThread *t,const R2CIConceptReview *review)
{
    R2CIExtendedProgress cold={0},warm={0};
    int64_t writes=sqlite3_total_changes64(s->work);
    sql(s->work,"BEGIN;");
    assert(r2_ci_extended_progress_base_tx(s->work,t->id,t->version,review,&cold)==1 &&
        !r2_ci_extended_gap_progress_tx(s->work,t->version,&cold) &&
        !r2_ci_extended_deferred_progress_tx(s->work,t->version,&cold) &&
        r2_ci_extended_progress_tx(s->work,t->id,t->version,review,&warm)==1 &&
        r2_ci_extended_progress_same(&cold,&warm));
    if(cold.gaps || cold.deferred) {
        R2CIExtendedProgress cached={0};
        assert(r2_ci_extended_progress_base_tx(s->work,t->id,t->version,review,&cached)==1 &&
            r2_ci_extended_progress_cache_read_tx(s->work,t->version,&cached)==1 &&
            r2_ci_extended_progress_same(&cold,&cached));
    }
    sql(s->work,"COMMIT;");
    assert(sqlite3_total_changes64(s->work)==writes);
}
static R2CIExtendedAuditResult audit_run(R2CISchedulerRuntime *s,R2CIExtendedAudit *audit)
{
    for(int unit=0;unit<100;unit++) {
        R2CIExtendedAuditResult result=r2_ci_extended_audit_step(s->work,s->index,audit);
        if(result!=R2_CI_EXT_AUDIT_PROGRESS) return result;
    }
    assert(0);return R2_CI_EXT_AUDIT_ERROR;
}
static void audit_begin(R2CISchedulerRuntime *s,const R2CIThread *t,R2CIExtendedAudit *audit)
{
    assert(r2_ci_extended_audit_begin(&s->recurrent.maintenance,s->work,s->queue,s->index,
        t->id,t->version,audit)==R2_CI_EXT_AUDIT_PROGRESS);
}

/* Independently recompute the published chain using the destination
 * frame identities and every persisted delivery-time observation. */
static void verify_delivery(sqlite3 *index,const R2CIExtendedPending *pending,int64_t sources)
{
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(index,"SELECT position,observation,revision,digest "
        "FROM ci_extended_delivery_source_v1 WHERE manifest=?1 ORDER BY position;",-1,&st,NULL)==SQLITE_OK);
    assert(sqlite3_bind_blob(st,1,pending->offer.manifest,32,SQLITE_STATIC)==SQLITE_OK);
    unsigned char chain[32];memcpy(chain,pending->operation,32);
    int rc=0;int64_t count=0;
    while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t pos=sqlite3_column_int64(st,0),observed=sqlite3_column_int64(st,1);
        R2CIExtendedFrame frame={0};unsigned char digest[32],next[32];
        assert(r2_ci_stage_read(index,pending->offer.manifest,pos,&frame)==1 &&
            frame.kind==R2_CI_MANIFEST_SOURCE &&
            observed>frame.data.source.observed.observation &&
            sqlite3_column_int64(st,2)==frame.data.source.observed.revision &&
            !r2_ci_extended_blob(st,3,digest,32) && !memcmp(digest,frame.data.source.observed.digest,32) &&
            !r2_ci_extended_delivery_hash("R2-CI-delivery-source-v1",chain,frame.digest,pos,observed,digest,next));
        memcpy(chain,next,32);count++;
    }
    assert(rc==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK && count==sources);
    assert(sqlite3_prepare_v2(index,"SELECT chain FROM ci_extended_delivery_proof_v1 WHERE manifest=?1;",-1,&st,NULL)==SQLITE_OK);
    assert(sqlite3_bind_blob(st,1,pending->offer.manifest,32,SQLITE_STATIC)==SQLITE_OK);
    unsigned char saved[32];
    assert(sqlite3_step(st)==SQLITE_ROW && !r2_ci_extended_blob(st,0,saved,32) && !memcmp(saved,chain,32) &&
        sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
}

/* Eligible extended history uses a model-fixture formation with quoted
 * endpoints and actual classified native roots, including a full reduction. */
static void explicit_choice(R2CISchedulerRuntime *s,sqlite3 *src,R2EvidenceGeneration g,int roots,int change_before_publish,const char *work_path,int seed_boundary,int64_t native_base)
{
    /* Installed pending-operation and initial-concept seeds may append
       after existing native IDs. Other scenarios retain fixed IDs. */
    assert(native_base>=0 && native_base<=INT64_MAX-roots &&
        (!native_base || (((seed_boundary>=1 && seed_boundary<=4) || seed_boundary==6) && !change_before_publish)));
    R2CICoordinator *b=&s->recurrent.maintenance;
    int64_t offer=0;
    assert(!r2_ci_formation_offer_add(s->queue,&b->queue,&b->target,&g,native_base+1,native_base+2,&offer));
    R2CIFormationInput f={0};R2CIFormationDecision proposal={0};R2CIFormationResult formed={0};
    assert(r2_ci_scheduler_formation_next(s,reader,src,&f)==R2_CI_FORM_NEXT_INPUT);
    struct json_object *p=json_tokener_parse("{\"proposal\":{\"predicate\":\"reported preference\",\"scope\":\"fixture\","
        "\"prior_quote\":\"preference 1\",\"current_quote\":\"preference 2\"}}");
    assert(p && !r2_ci_formation_parse(&f,p,&proposal));json_object_put(p);
    assert(!r2_ci_scheduler_formation_accept(s,&f,&proposal,reader,src,&formed) && formed.candidate>0);
    for(int i=3;i<=roots;i++) {
        R2EvidenceKey key={g,R2_EVIDENCE_LIFE_LOG,native_base+i};
        assert(!r2_ci_candidate_add(s->index,formed.candidate,&key,1,reader,src));
    }
    if(change_before_publish==3) {
        sql(src,"INSERT INTO r2_sensory_journal VALUES(4,'conversation','a');");
        for(int i=3;i<=4;i++) {
            R2EvidenceKey mirror={g,R2_EVIDENCE_SENSORY_INDEX,i};
            assert(!r2_ci_candidate_add(s->index,formed.candidate,&mirror,1,reader,src));
        }
    }
    /* Raw candidate boundary: original native formation and classified
       roots exist, but no history reduction, inventory or saved thread. */
    if(seed_boundary>=7) return;
    R2CIHistoryReduction reduced={0};
    for(int i=0;i<roots+5 && !reduced.complete;i++) {
        R2CIHistoryReduceResult rc=r2_ci_history_reduce_step(s->index,formed.candidate,&reduced);
        assert(rc==R2_CI_REDUCE_PROGRESS || rc==R2_CI_REDUCE_COMPLETE);
    }
    assert(reduced.complete && reduced.supporting>=2 && reduced.later_supporting);
    R2CIInventoryState inventory=catalog(s->index,formed.candidate);
    assert(inventory.roots==roots && inventory.sources==roots+(change_before_publish==3?2:0));
    R2CIConceptReview review={0};R2CIThread t={0},saved={0};
    assert(r2_ci_concept_review(s->index,formed.candidate,&review)==1);
    assert(r2_ci_concept_thread_begin(b,s->work,s->queue,s->index,&review,&t)==R2_CI_CONCEPT_OK);
    /* Initial saved concept only. The prepared fixture must obtain
       every assessment and synthesis through actual native input. */
    if(seed_boundary==6) return;
    R2CIReasoningDecision d={0};R2CIReasoningInput in={0};R2CIConceptSelection sel={0};
    for(int i=0;i<roots+(roots+1)/2;i++) {
        prepare(s,src,&t,&sel,&in);
        assert(!in.extended_adopt_allowed);
        const char *choice=i<roots?
            "{\"wait\":false,\"note\":\"Read this root.\",\"classification\":null,\"extended_review\":"
            "{\"slot\":1,\"kind\":\"support\",\"note\":\"The original reported preference supports this scope.\"}}":
            "{\"wait\":false,\"note\":\"Integrate this page.\",\"classification\":null,\"extended_synthesis\":"
            "{\"note\":\"A revisable scoped pattern across the supplied preferences.\"}}";
        if(change_before_publish==3 && i==2)
            choice="{\"wait\":false,\"note\":\"Read the contrary root.\",\"classification\":null,"
                "\"extended_review\":{\"slot\":1,\"kind\":\"contradict\",\"note\":\"This report conflicts with the proposed scope.\"}}";
        else if(change_before_publish==3 && i==3)
            choice="{\"wait\":false,\"note\":\"Read the unresolved root.\",\"classification\":null,"
                "\"extended_review\":{\"slot\":1,\"kind\":\"uncertain\",\"note\":\"This original report does not settle the interpretation.\"}}";
        assert(!parse(&in,choice,&d));
        assert(r2_ci_reasoning_save(b,s->work,s->queue,s->index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        t=saved;r2_ci_reasoning_input_release(&in);
    }
    /* Prepared pre-decision fixture: actual assessment and synthesis
       are saved, but neither audit nor stage nor adoption exists yet. */
    if(seed_boundary==5) return;
    int advanced=0;
    R2CIExtendedAuditResult audit=R2_CI_EXT_AUDIT_PROGRESS;
    for(int i=0;i<roots*2 && audit==R2_CI_EXT_AUDIT_PROGRESS;i++)
        audit=r2_ci_extended_audit_durable_step(b,s->work,s->queue,s->index,t.id,t.version,&advanced);
    assert(audit==R2_CI_EXT_AUDIT_COMPLETE);
    int units=0,rc;
    while((rc=r2_ci_extended_stage_step(b,s->work,s->queue,s->index,t.id,t.version))==1)
        assert(++units<=roots*4);
    assert(rc==0);
    prepare(s,src,&t,&sel,&in);
    if(change_before_publish==3) {
        R2CIExtendedManifestExport e={0};R2CIExtendedStage stage={0};
        R2CIExtendedManifestCursor cursor={0};int64_t position=0;int verified=0;
        assert(r2_ci_extended_manifest_export_begin(b,s->work,s->queue,s->index,t.id,t.version,&e)==1 &&
            r2_ci_stage_load(s->work,e.header.digest,&stage)==1 && stage.sealed &&
            !r2_ci_stage_verified_cursor(s->work,&stage,&position,&cursor,&verified) && verified &&
            cursor.roots==roots && cursor.visited==roots+2 && cursor.support==roots-2 && cursor.disputed);
        assert(r2_ci_extended_manifest_complete(&stage.header,&cursor));
        R2CIExtendedManifest malformed=stage.header;
        malformed.assessment.deferred=1;
        unsigned char digest[32];
        assert(!r2_ci_extended_manifest_complete(&malformed,&cursor) &&
            r2_ci_extended_synthesis_hash(&malformed.assessment,&cursor.page,digest)==-1);
        R2CIExtendedWire wire={.limit=sizeof(wire.bytes)};
        assert(r2_ci_wire_header(&wire,&malformed)==-1);
        malformed=stage.header;malformed.assessment.done--;
        wire=(R2CIExtendedWire){.limit=sizeof(wire.bytes)};
        assert(r2_ci_wire_header(&wire,&malformed)==-1);
        malformed=stage.header;malformed.assessment.gaps=1;
        wire=(R2CIExtendedWire){.limit=sizeof(wire.bytes)};
        assert(r2_ci_wire_header(&wire,&malformed)==-1);
        malformed=stage.header;
        wire=(R2CIExtendedWire){.limit=sizeof(wire.bytes)};
        assert(!r2_ci_wire_header(&wire,&malformed));
        R2CIExtendedManifest decoded={0};
        wire.limit=wire.at;wire.at=0;wire.reading=1;
        assert(!r2_ci_wire_header(&wire,&decoded) && wire.at==wire.limit &&
            !decoded.assessment.deferred && !decoded.assessment.gaps &&
            !r2_ci_extended_manifest_header_hash(&decoded,digest) &&
            !memcmp(digest,stage.header.digest,32));
        assert(!in.extended_adopt_allowed && !in.adopt_allowed && !in.cumulative_adopt_allowed &&
            !scalar(s->work,"SELECT count(*) FROM ci_extended_decision_v1;") &&
            !scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;"));
        r2_ci_reasoning_input_release(&in);
        return;
    }
    assert(in.extended_adopt_allowed && !in.adopt_allowed && !in.cumulative_adopt_allowed);
    char seal[65],response[300];
    r2_ci_extended_seal_text(in.extended_offer.seal,seal);
    assert(strstr(in.json,seal) && strstr(in.json,in.extended_synthesis.last.note));
    assert(snprintf(response,sizeof(response),"{\"wait\":true,\"note\":\"Accept the scoped pattern as revisable.\","
        "\"classification\":null,\"knowledge\":{\"kind\":\"adopt_extended\",\"seal\":\"%s\"}}",seal)>0);
    assert(!parse(&in,response,&d) && d.extended_adopt);
    if(change_before_publish==2) {
        /* A complete eligible offer is not an implicit adoption. */
        assert(!parse(&in,"{\"wait\":true,\"note\":\"Do not adopt this conclusion yet.\",\"classification\":null}",&d) &&
            !d.extended_adopt && !d.knowledge.kind);
        assert(r2_ci_reasoning_save(b,s->work,s->queue,s->index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK &&
            saved.version==t.version+1);
        int64_t after=0,receipt=0;
        R2CIExtendedFreshness fresh={0};R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
        assert(!r2_ci_extended_transfer_step(b,s->work,s->queue,s->index,&after,&receipt,&fresh,reader,src,&state) &&
            !receipt && !scalar(s->work,"SELECT count(*) FROM ci_extended_decision_v1;") &&
            !scalar(s->work,"SELECT count(*) FROM ci_concept_knowledge_intent;") &&
            !scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;") &&
            !scalar(s->index,"SELECT count(*) FROM ci_knowledge_result;"));
        r2_ci_reasoning_input_release(&in);
        return;
    }
    R2CIReasoningDecision wrong=d;wrong.extended_offer.seal[0]^=1;
    assert(r2_ci_reasoning_save(b,s->work,s->queue,s->index,&sel,&wrong,reader,src,&saved)==R2_CI_CONCEPT_RETRY);
    R2CIReasoningInput crowded=in;
    struct json_object *root=json_object_new_object(),*omitted=NULL;
    char padding[R2_CI_REASON_JSON_BYTES-90];memset(padding,'x',sizeof(padding)-1);padding[sizeof(padding)-1]=0;
    assert(root && !r2_ci_reasoning_json_add(root,"prior_context",json_object_new_string(padding)));
    assert(!r2_ci_reasoning_extended_json(root,&crowded) && !crowded.extended_adopt_allowed &&
        !json_object_object_get_ex(root,"extended_semantic_review",&omitted) && parse(&crowded,response,&wrong)<0);
    json_object_put(root);
    assert(!scalar(s->work,"SELECT count(*) FROM ci_extended_decision_v1;"));
    assert(r2_ci_reasoning_input_current(b,s->work,s->queue,s->index,&sel,&in,reader,src)==1);
    sql(s->work,"CREATE TEMP TRIGGER fail_decision BEFORE INSERT ON main.ci_extended_decision_v1 "
        "BEGIN SELECT RAISE(ABORT,'injected decision failure'); END;");
    int64_t before=scalar(s->work,"SELECT count(*) FROM ci_concept_reasoning;");
    assert(r2_ci_reasoning_save(b,s->work,s->queue,s->index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
        scalar(s->work,"SELECT count(*) FROM ci_concept_reasoning;")==before &&
        !scalar(s->work,"SELECT count(*) FROM ci_extended_decision_v1;"));
    sql(s->work,"DROP TRIGGER temp.fail_decision;");
    sql(s->work,"CREATE TEMP TRIGGER distort_decision AFTER INSERT ON main.ci_extended_decision_v1 "
        "BEGIN UPDATE ci_extended_decision_v1 SET workspace=randomblob(16) WHERE receipt=new.receipt; END;");
    assert(r2_ci_reasoning_save(b,s->work,s->queue,s->index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
        scalar(s->work,"SELECT count(*) FROM ci_concept_reasoning;")==before &&
        !scalar(s->work,"SELECT count(*) FROM ci_extended_decision_v1;"));
    sql(s->work,"DROP TRIGGER temp.distort_decision;");
    assert(r2_ci_scheduler_thread_pending(s,t.id)==0);
    assert(r2_ci_reasoning_save(b,s->work,s->queue,s->index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    assert(scalar(s->work,"SELECT count(*) FROM ci_extended_decision_v1 d JOIN ci_concept_reasoning r "
        "ON r.id=d.receipt AND r.note=d.note JOIN ci_extended_manifest_v1 m ON m.id=d.manifest AND m.seal=d.seal "
        "WHERE d.state=1 AND length(d.operation)=32;")==1);
    assert(!scalar(s->index,"SELECT count(*) FROM ci_knowledge_result;") &&
        !scalar(s->work,"SELECT count(*) FROM ci_concept_knowledge_intent;"));
    assert(r2_ci_scheduler_thread_pending(s,t.id)==1 && r2_ci_scheduler_thread_pending(s,t.id+1)==0);
    t=saved;r2_ci_reasoning_input_release(&in);
    prepare(s,src,&t,&sel,&in);
    assert(!in.extended_adopt_allowed && parse(&in,response,&d)<0);
    r2_ci_reasoning_input_release(&in);
    unsigned char manifest[32];
    /* Parse resets the output on rejection. Recover the published offer
     * from the durable operation, then drive the normal knowledge lane. */
    R2CIExtendedPending pending={0};R2CIExtendedStage staged={0};
    sql(s->work,"BEGIN;");
    assert(r2_ci_extended_pending_read_tx(s->work,b,0,&pending,&staged)==1);
    R2CIExtendedPending exact={0};R2CIExtendedStage bounded={0};
    assert(r2_ci_extended_pending_read_range_tx(s->work,b,0,pending.receipt-1,&exact,&bounded)==0);
    assert(r2_ci_extended_pending_read_range_tx(s->work,b,pending.receipt-1,pending.receipt,&exact,&bounded)==1 &&
        exact.receipt==pending.receipt && !memcmp(exact.operation,pending.operation,32));
    sql(s->work,"COMMIT;");
    memcpy(manifest,pending.offer.manifest,32);
    /* A dedicated cross-revision component fixture retains this real
       accepted operation at a chosen durable transaction boundary.
       Native inputs are the same synthetic owner records as above. */
    if(seed_boundary) {
        assert(seed_boundary>=1 && seed_boundary<=4);
        if(seed_boundary==1) return;
        R2CIExtendedFreshness flight={0};
        R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
        if(seed_boundary==4)
            sql(s->work,"CREATE TEMP TRIGGER compat_fail_ack BEFORE UPDATE ON main.ci_extended_decision_v1 "
                "BEGIN SELECT RAISE(ABORT,'compatibility fixture retains acknowledgment'); END;");
        int stopped=0;
        for(int64_t unit=0;unit<staged.position*4+16;unit++) {
            int64_t after=0,receipt=0;
            int n=r2_ci_extended_transfer_step(b,s->work,s->queue,s->index,&after,&receipt,&flight,reader,src,&state);
            if(seed_boundary==4 && n==-1) {
                assert(scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;")==1 &&
                    scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1);
                stopped=1;
                break;
            }
            assert(n>=0 && state==R2_CI_KINTENT_PENDING);
            R2CIExtendedStage destination={0};
            assert(r2_ci_stage_load(s->index,manifest,&destination)==1);
            if((seed_boundary==2 && destination.position==2 && !destination.sealed) ||
                (seed_boundary==3 && destination.sealed &&
                 scalar(s->index,"SELECT count(*) FROM ci_extended_verify_v1 WHERE verified=1;")==1)) {
                assert(!scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;"));
                stopped=1;
                break;
            }
        }
        assert(stopped && scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1);
        if(seed_boundary==4) sql(s->work,"DROP TRIGGER temp.compat_fail_ack;");
        return;
    }
    /* Fractional source identities must not be truncated into the
       original operation digest. Roll back only the injected damage. */
    const char *fractional_sources[]={
        "UPDATE ci_concept_reasoning_source SET slot=slot+0.25 WHERE slot=1 AND receipt=(SELECT receipt FROM ci_extended_decision_v1);",
        "UPDATE ci_concept_reasoning_source SET native_id=native_id+0.25 WHERE slot=1 AND receipt=(SELECT receipt FROM ci_extended_decision_v1);",
        "UPDATE ci_concept_reasoning_source SET observation=observation+0.25 WHERE slot=1 AND receipt=(SELECT receipt FROM ci_extended_decision_v1);",
        "UPDATE ci_concept_reasoning_source SET revision=revision+0.25,observation=observation+0.25 WHERE slot=1 AND receipt=(SELECT receipt FROM ci_extended_decision_v1);"
    };
    for(size_t i=0;i<sizeof(fractional_sources)/sizeof(fractional_sources[0]);i++) {
        sql(s->work,"BEGIN;");
        sql(s->work,fractional_sources[i]);
        assert(sqlite3_changes(s->work)==1);
        assert(r2_ci_extended_pending_read_tx(s->work,b,0,&exact,&bounded)==-1);
        sql(s->work,"ROLLBACK;");
    }
    sql(s->work,"BEGIN;");
    assert(r2_ci_extended_pending_read_tx(s->work,b,0,&exact,&bounded)==1 &&
        !memcmp(exact.operation,pending.operation,32));
    sql(s->work,"COMMIT;");
    /* Fault before the first destination stage. The scheduler reports
       the selected identity but advances its visit round; no result or
       source receipt is changed. */
    R2CISchedulerReport failed={0};
    int work_writes=sqlite3_total_changes(s->work),yield_index_writes=sqlite3_total_changes(s->index);
    for(int check=1;check<=2;check++) {
        int stop=check;
        assert(r2_ci_scheduler_extended_next_mode(s,reader,src,yield_on_receipt_check,&stop,&failed)==R2_CI_INTENT_YIELDED &&
            !failed.intent_id && !s->extended_after && !s->extended_through &&
            sqlite3_total_changes(s->work)==work_writes && sqlite3_total_changes(s->index)==yield_index_writes);
    }
    /* When an empty direct-delivery round falls through to extended
       delivery, a late yield restores both positions, including any
       disposable sweep cleared by the first empty lookup. */
    unsigned saved_lane=s->intent_lane;int saved_turn=s->extended_turn;
    int64_t saved_after=s->knowledge_after,saved_through=s->knowledge_through;
    R2CIKnowledgeSweep saved_sweep=s->knowledge_sweep;
    s->intent_lane=3;s->extended_turn=0;
    s->knowledge_after=s->knowledge_through=pending.receipt;
    s->knowledge_sweep=(R2CIKnowledgeSweep){.receipt=pending.receipt,.next=1};
    for(int check=1;check<=5;check++) {
        int stop=check;
        assert(r2_ci_scheduler_intent(s,reader,src,0,yield_on_receipt_check,&stop,&failed)==R2_CI_INTENT_YIELDED &&
            s->intent_lane==3 && !s->extended_turn &&
            s->knowledge_after==pending.receipt && s->knowledge_through==pending.receipt &&
            s->knowledge_sweep.receipt==pending.receipt && s->knowledge_sweep.next==1 &&
            !s->extended_after && !s->extended_through &&
            sqlite3_total_changes(s->work)==work_writes && sqlite3_total_changes(s->index)==yield_index_writes);
    }
    s->intent_lane=saved_lane;s->extended_turn=saved_turn;
    s->knowledge_after=saved_after;s->knowledge_through=saved_through;s->knowledge_sweep=saved_sweep;
    sql(s->index,"CREATE TEMP TRIGGER fail_stage BEFORE INSERT ON main.ci_extended_manifest_v1 "
        "BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_scheduler_extended_next(s,reader,src,&failed)==-1 &&
        failed.intent_id==pending.receipt && s->extended_after==pending.receipt &&
        !scalar(s->index,"SELECT count(*) FROM ci_extended_manifest_v1;") &&
        scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1);
    assert(r2_ci_scheduler_extended_next(s,reader,src,&failed)==0 && !s->extended_after && !s->extended_through);
    sql(s->index,"DROP TRIGGER temp.fail_stage;");
    for(int i=0;i<staged.position*4+8;i++) {
        R2CISchedulerReport report={0};
        s->intent_lane=3;
        int n=r2_ci_scheduler_intent(s,reader,src,0,NULL,NULL,&report);
        assert(n>=0);
        if(i==7) {
            char *work_path=strdup(sqlite3_db_filename(s->work,"main"));
            char *queue_path=strdup(sqlite3_db_filename(s->queue,"main"));
            char *index_path=strdup(sqlite3_db_filename(s->index,"main"));
            size_t quotas[5]={2,2,2,2,2};
            assert(work_path && queue_path && index_path);
            assert(scalar(s->index,"SELECT position FROM ci_extended_manifest_v1;")>0 &&
                !scalar(s->index,"SELECT count(*) FROM ci_extended_verify_v1;"));
            r2_ci_scheduler_close(s);
            assert(r2_ci_scheduler_open(s,work_path,queue_path,index_path,quotas)==R2_CI_PREPARE_OK &&
                !r2_ci_scheduler_enable_reasoning(s));
            assert(r2_ci_scheduler_thread_pending(s,t.id)==1);
            free(work_path);free(queue_path);free(index_path);
        }
        if(scalar(s->index,"SELECT count(*) FROM ci_extended_verify_v1 WHERE verified=1;")) break;
    }
    R2CIExtendedStage destination={0};
    assert(r2_ci_stage_load(s->index,manifest,&destination)==1 && destination.sealed &&
        !memcmp(destination.seal,pending.offer.seal,32) &&
        scalar(s->index,"SELECT count(*) FROM ci_extended_verify_v1 WHERE verified=1;")==1 &&
        !scalar(s->index,"SELECT count(*) FROM ci_knowledge_result;") &&
        scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1);
    assert(!scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;"));
    R2CIExtendedFreshness fresh={0};
    R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;
    if(change_before_publish) {
        assert(r2_ci_extended_fresh_step(s->work,s->index,&pending,&destination,&fresh,reader,src,&state)==1 &&
            fresh.position==1 && state==R2_CI_KINTENT_PENDING);
        sql(src,"UPDATE r2_log_pending_conversations SET user_text='a corrected report' WHERE event_id=2;");
        assert(r2_ci_extended_fresh_step(s->work,s->index,&pending,&destination,&fresh,reader,src,&state)==1 &&
            state==R2_CI_KINTENT_OBSOLETE && scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==3 &&
            !scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;"));
        assert(r2_ci_scheduler_thread_pending(s,t.id)==0);
        return;
    }

    /* Neither a failed empty owner probe nor a failed exact native read
       may change the history used by an already accepted review. */
    int64_t retained_history=scalar(s->index,"SELECT serial FROM ci_history_epoch WHERE id=1;");
    for(int fail_probe=0;fail_probe<=1;fail_probe++) {
        DeliveryUnavailable fault={.source=src,.fail_probe=fail_probe};
        assert(r2_ci_extended_fresh_step(s->work,s->index,&pending,&destination,&fresh,
            delivery_unavailable_read,&fault,&state)==0 && fault.failures==1 && !fresh.position &&
            state==R2_CI_KINTENT_PENDING &&
            scalar(s->index,"SELECT serial FROM ci_history_epoch WHERE id=1;")==retained_history &&
            !scalar(s->index,"SELECT count(*) FROM ci_extended_delivery_source_v1;"));
    }
    sql(s->index,"CREATE TEMP TRIGGER fail_observation BEFORE INSERT ON main.ci_extended_delivery_source_v1 "
        "BEGIN SELECT RAISE(ABORT,'injected observation failure'); END;");
    assert(r2_ci_extended_fresh_step(s->work,s->index,&pending,&destination,&fresh,reader,src,&state)==-1 &&
        !scalar(s->index,"SELECT count(*) FROM ci_extended_delivery_source_v1;"));
    sql(s->index,"DROP TRIGGER temp.fail_observation;");
    int64_t recursive=scalar(s->index,"PRAGMA recursive_triggers;");
    sql(s->index,"PRAGMA recursive_triggers=OFF;"
        "CREATE TEMP TRIGGER substitute_observation BEFORE INSERT ON main.ci_extended_delivery_source_v1 "
        "BEGIN INSERT INTO ci_extended_delivery_source_v1 VALUES(new.manifest,new.position,new.observation+1,new.revision,new.digest); "
        "SELECT RAISE(IGNORE); END;");
    assert(r2_ci_extended_fresh_step(s->work,s->index,&pending,&destination,&fresh,reader,src,&state)==-1 &&
        !scalar(s->index,"SELECT count(*) FROM ci_extended_delivery_source_v1;") &&
        !scalar(s->index,"SELECT count(*) FROM ci_extended_delivery_epoch_v1;") &&
        scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1);
    sql(s->index,"DROP TRIGGER temp.substitute_observation;");
    if(recursive) sql(s->index,"PRAGMA recursive_triggers=ON;");
    assert(r2_ci_extended_fresh_step(s->work,s->index,&pending,&destination,&fresh,reader,src,&state)==1 &&
        fresh.position==1 && scalar(s->index,"SELECT serial FROM ci_extended_delivery_epoch_v1;")==1);
    int64_t first_observation=scalar(s->index,"SELECT observation FROM ci_extended_delivery_source_v1;");
    char *queue_path=strdup(sqlite3_db_filename(s->queue,"main"));
    char *index_path=strdup(sqlite3_db_filename(s->index,"main"));
    assert(queue_path && index_path);
    size_t quotas[5]={2,2,2,2,2};
    r2_ci_scheduler_close(s);
    assert(r2_ci_scheduler_open(s,work_path,queue_path,index_path,quotas)==R2_CI_PREPARE_OK &&
        !r2_ci_scheduler_enable_reasoning(s));
    b=&s->recurrent.maintenance;fresh=(R2CIExtendedFreshness){0};
    assert(scalar(s->index,"SELECT observation FROM ci_extended_delivery_source_v1;")==first_observation);
    assert(r2_ci_extended_fresh_step(s->work,s->index,&pending,&destination,&fresh,reader,src,&state)==1 &&
        fresh.position==1 && scalar(s->index,"SELECT observation FROM ci_extended_delivery_source_v1;")>first_observation);
    /* A mutation makes the disposable prefix ineligible for reuse. */
    sql(s->index,"UPDATE ci_extended_delivery_source_v1 SET observation=observation+1;");
    assert(r2_ci_extended_fresh_step(s->work,s->index,&pending,&destination,&fresh,reader,src,&state)==1 &&
        fresh.position==1 && fresh.sources==1);

    /* New writes cannot attach a native observation to a synthesis
       frame. Simulate a legacy extra row by temporarily removing
       that additive guard, then re-open its schema and prove the
       actual freshness traversal rejects the damaged interval. */
    assert(sqlite3_exec(s->index,"INSERT INTO ci_extended_delivery_source_v1 "
        "SELECT manifest,position,1,1,zeroblob(32) FROM ci_extended_frame_v1 WHERE kind=2 LIMIT 1;",
        NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    sql(s->index,"DROP TRIGGER ci_ext_delivery_frame_i_v2;"
        "INSERT INTO ci_extended_delivery_source_v1 "
        "SELECT manifest,position,1,1,zeroblob(32) FROM ci_extended_frame_v1 WHERE kind=2 LIMIT 1;");
    assert(!r2_ci_extended_observation_init(s->index));
    fresh=(R2CIExtendedFreshness){0};
    int64_t damaged_after=0,damaged_receipt=0;int damaged_delivery=0;
    for(int i=0;i<staged.position+5 && damaged_delivery>=0;i++)
        damaged_delivery=r2_ci_extended_transfer_step(b,s->work,s->queue,s->index,&damaged_after,&damaged_receipt,&fresh,reader,src,&state);
    assert(damaged_delivery==-1 && !scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;") &&
        scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1 &&
        scalar(s->index,"SELECT count(*) FROM ci_extended_delivery_source_v1 o "
            "JOIN ci_extended_frame_v1 f USING(manifest,position) WHERE f.kind=2;")==1);
    /* Only the corruption injected by this fixture is removed. */
    sql(s->index,"DELETE FROM ci_extended_delivery_source_v1 WHERE position="
        "(SELECT min(position) FROM ci_extended_frame_v1 WHERE kind=2);");
    fresh=(R2CIExtendedFreshness){0};state=R2_CI_KINTENT_PENDING;

    /* A completed disposable sweep is not authority after a delivery
       observation changes. The final transaction must decline before
       any result row is inserted, leaving the accepted operation pending. */
    for(int64_t unit=0;unit<destination.position;unit++)
        assert(r2_ci_extended_fresh_step(s->work,s->index,&pending,&destination,&fresh,reader,src,&state)==1 &&
            state==R2_CI_KINTENT_PENDING);
    assert(fresh.position==destination.position && fresh.sources==destination.header.sources);
    sql(s->index,"UPDATE ci_extended_delivery_source_v1 SET observation=observation+1 "
        "WHERE position=(SELECT min(position) FROM ci_extended_delivery_source_v1); BEGIN IMMEDIATE;");
    int64_t publication_writes=sqlite3_total_changes64(s->index);
    assert(r2_ci_extended_publish_tx(s->index,&pending,&destination,&fresh)==0 &&
        sqlite3_total_changes64(s->index)==publication_writes &&
        !scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;"));
    sql(s->index,"ROLLBACK;");
    assert(scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1);
    /* Reverification of identical stage bytes does not authorize a
       stale delivery sweep. Even a new stage epoch with the same seal
       requires a fresh observed boundary. */
    fresh=(R2CIExtendedFreshness){0};
    for(int64_t unit=0;unit<destination.position;unit++)
        assert(r2_ci_extended_fresh_step(s->work,s->index,&pending,&destination,&fresh,reader,src,&state)==1 &&
            state==R2_CI_KINTENT_PENDING);
    sql(s->index,"UPDATE ci_extended_frame_v1 SET payload=payload WHERE position=1;");
    for(int64_t unit=0;unit<destination.position;unit++)
        assert(r2_ci_stage_verify_durable(s->index,manifest)==1);
    assert(!r2_ci_stage_verify_durable(s->index,manifest));
    sql(s->index,"BEGIN IMMEDIATE;");
    publication_writes=sqlite3_total_changes64(s->index);
    assert(r2_ci_extended_publish_tx(s->index,&pending,&destination,&fresh)==0 &&
        sqlite3_total_changes64(s->index)==publication_writes &&
        !scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;"));
    sql(s->index,"ROLLBACK;");
    fresh=(R2CIExtendedFreshness){0};state=R2_CI_KINTENT_PENDING;

    /* A native callback that changes the journal or queue must not
       authorize a different owner's delivery witness or terminal ACK. */
    const char *delivery_binding_updates[]={
        "UPDATE main.ci_change_meta SET token=?1 WHERE id=1;",
        "UPDATE main.ci_queue_meta SET token=?1 WHERE id=1;"
    };
    const R2EvidenceGeneration *delivery_tokens[]={&b->journal,&b->queue};
    for(size_t k=0;k<2;k++) {
        TurnBindingRace race={.source=src,.writer=k?s->queue:s->index,
            .statement=delivery_binding_updates[k],.replacement=*delivery_tokens[k]};
        race.replacement.bytes[0]^=0xff;
        if(!r2_evidence_generation_valid(&race.replacement)) race.replacement.bytes[1]=1;
        int64_t before_owner=scalar(s->index,"SELECT observation FROM ci_owner_probe WHERE owner=2;");
        int64_t before_revision=scalar(s->index,"SELECT coalesce(sum(observation),0) FROM ci_source_revision;");
        int64_t before_delivery=scalar(s->index,"SELECT coalesce(sum(serial),0) FROM ci_extended_delivery_epoch_v1;");
        int64_t race_after=0,race_receipt=0;int race_status=0;
        fresh=(R2CIExtendedFreshness){0};state=R2_CI_KINTENT_PENDING;
        for(int64_t unit=0;unit<destination.position+5 && race_status>=0;unit++)
            race_status=r2_ci_extended_transfer_step(b,s->work,s->queue,s->index,
                &race_after,&race_receipt,&fresh,turn_binding_reader,&race,&state);
        assert(race_status==-1 && race.fired && !race_receipt && state==R2_CI_KINTENT_PENDING &&
            scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1 &&
            !scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;") &&
            before_delivery==scalar(s->index,"SELECT coalesce(sum(serial),0) FROM ci_extended_delivery_epoch_v1;") &&
            sqlite3_get_autocommit(s->work) && sqlite3_get_autocommit(s->queue) && sqlite3_get_autocommit(s->index));
        if(!k) assert(before_owner==scalar(s->index,"SELECT observation FROM ci_owner_probe WHERE owner=2;") &&
            before_revision==scalar(s->index,"SELECT coalesce(sum(observation),0) FROM ci_source_revision;"));
        set_turn_binding(race.writer,race.statement,delivery_tokens[k]);
    }
    fresh=(R2CIExtendedFreshness){0};state=R2_CI_KINTENT_PENDING;

    /* Terminal proof substitution or a post-write epoch change must
       roll back the entire destination result publication. */
    sql(s->index,"CREATE TEMP TRIGGER distort_delivery_epoch AFTER INSERT ON main.ci_extended_delivery_proof_v1 "
        "BEGIN UPDATE ci_extended_delivery_epoch_v1 SET serial=serial+1 WHERE manifest=new.manifest; END;");
    int64_t failed_after=0,failed_receipt=0;int publication=0;
    for(int i=0;i<staged.position+5 && publication>=0;i++)
        publication=r2_ci_extended_transfer_step(b,s->work,s->queue,s->index,&failed_after,&failed_receipt,&fresh,reader,src,&state);
    assert(publication==-1 && !scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;") &&
        !scalar(s->index,"SELECT count(*) FROM ci_extended_delivery_proof_v1;") &&
        scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1);
    sql(s->index,"DROP TRIGGER temp.distort_delivery_epoch;");
    fresh=(R2CIExtendedFreshness){0};state=R2_CI_KINTENT_PENDING;
    sql(s->index,"CREATE TEMP TRIGGER distort_stage_epoch AFTER INSERT ON main.ci_extended_result_v1 "
        "BEGIN UPDATE ci_extended_stage_epoch_v1 SET serial=serial+1 WHERE manifest=new.manifest; END;");
    failed_after=0;failed_receipt=0;publication=0;
    for(int i=0;i<staged.position+5 && publication>=0;i++)
        publication=r2_ci_extended_transfer_step(b,s->work,s->queue,s->index,&failed_after,&failed_receipt,&fresh,reader,src,&state);
    assert(publication==-1 && !scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;") &&
        !scalar(s->index,"SELECT count(*) FROM ci_extended_delivery_proof_v1;") &&
        scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1);
    sql(s->index,"DROP TRIGGER temp.distort_stage_epoch;");
    fresh=(R2CIExtendedFreshness){0};state=R2_CI_KINTENT_PENDING;

    /* Source ack fails after a successful destination commit. The next
     * delivery must recognize that result before touching native owners. */
    sql(s->work,"CREATE TEMP TRIGGER fail_ack BEFORE UPDATE ON main.ci_extended_decision_v1 "
        "BEGIN SELECT RAISE(ABORT,'injected acknowledgment failure'); END;");
    int64_t after=0,receipt=0;int last=0;
    for(int i=0;i<staged.position+5 && last>=0;i++)
        last=r2_ci_extended_transfer_step(b,s->work,s->queue,s->index,&after,&receipt,&fresh,reader,src,&state);
    assert(last==-1 && !receipt && state==R2_CI_KINTENT_PENDING &&
        scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;")==1 &&
        scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1);
    assert(r2_ci_scheduler_thread_pending(s,t.id)==1);
    /* A corrupt destination version or text storage class cannot
       acknowledge the pending source even when its coercion hashes
       identically. Test within an index readback transaction. */
    const char *corrupt_results[]={
        "UPDATE ci_extended_result_v1 SET version=version+0.25;",
        "UPDATE ci_extended_result_v1 SET thread=thread+0.25;",
        "UPDATE ci_extended_result_v1 SET note=CAST(note AS BLOB);"
    };
    for(size_t i=0;i<sizeof(corrupt_results)/sizeof(corrupt_results[0]);i++) {
        sql(s->index,"BEGIN;");
        sql(s->index,corrupt_results[i]);
        assert(sqlite3_changes(s->index)==1 &&
            r2_ci_extended_result_replay_tx(s->index,&pending,&destination)==-1);
        sql(s->index,"ROLLBACK;");
    }
    /* Losing both ledger metadata records must not reinterpret a
       partially retained modern delivery as an untracked legacy one. */
    sql(s->index,"BEGIN;DROP TRIGGER main.ci_ext_delivery_proof_d;"
        "DELETE FROM ci_extended_delivery_proof_v1;"
        "DELETE FROM ci_extended_delivery_epoch_v1;");
    assert(scalar(s->index,"SELECT count(*) FROM ci_extended_delivery_source_v1;")>0 &&
        r2_ci_extended_result_replay_tx(s->index,&pending,&destination)==-1);
    sql(s->index,"ROLLBACK;");
    sql(s->index,"BEGIN;");
    assert(r2_ci_extended_result_replay_tx(s->index,&pending,&destination)==1);
    sql(s->index,"COMMIT;");
    assert(scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1);
    sql(s->work,"DROP TRIGGER temp.fail_ack;"
        "CREATE TEMP TRIGGER distort_ack AFTER UPDATE OF state ON main.ci_extended_decision_v1 "
        "BEGIN UPDATE ci_extended_decision_v1 SET note='substituted note' WHERE receipt=new.receipt; END;");
    after=0;fresh=(R2CIExtendedFreshness){0};state=R2_CI_KINTENT_PENDING;
    assert(r2_ci_extended_transfer_step(b,s->work,s->queue,s->index,&after,&receipt,&fresh,reader,NULL,&state)==-1 &&
        !receipt && state==R2_CI_KINTENT_PENDING &&
        scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1 &&
        !scalar(s->work,"SELECT count(*) FROM ci_extended_decision_v1 WHERE note='substituted note';") &&
        scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;")==1);
    sql(s->work,"DROP TRIGGER temp.distort_ack;"
        "CREATE TEMP TRIGGER distort_ack_slots AFTER UPDATE OF state ON main.ci_extended_decision_v1 "
        "BEGIN UPDATE ci_concept_reasoning_source SET observation=observation+1 "
        "WHERE receipt=new.receipt AND slot=1; END;");
    after=0;fresh=(R2CIExtendedFreshness){0};state=R2_CI_KINTENT_PENDING;
    assert(r2_ci_extended_transfer_step(b,s->work,s->queue,s->index,&after,&receipt,&fresh,reader,NULL,&state)==-1 &&
        scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1 &&
        scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;")==1);
    sql(s->work,"DROP TRIGGER temp.distort_ack_slots;BEGIN;");
    assert(r2_ci_extended_pending_read_tx(s->work,b,0,&exact,&bounded)==1 &&
        !memcmp(exact.operation,pending.operation,32));
    sql(s->work,"COMMIT;"
        "CREATE TEMP TRIGGER distort_ack_stage AFTER UPDATE OF state ON main.ci_extended_decision_v1 "
        "BEGIN UPDATE ci_extended_frame_v1 SET payload=payload WHERE manifest=new.manifest AND position=1; END;");
    after=0;fresh=(R2CIExtendedFreshness){0};state=R2_CI_KINTENT_PENDING;
    assert(r2_ci_extended_transfer_step(b,s->work,s->queue,s->index,&after,&receipt,&fresh,reader,NULL,&state)==-1 &&
        scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==1 &&
        scalar(s->work,"SELECT count(*) FROM ci_extended_verify_v1 WHERE verified=1;")==1);
    sql(s->work,"DROP TRIGGER temp.distort_ack_stage;BEGIN;");
    assert(r2_ci_extended_pending_read_tx(s->work,b,0,&exact,&bounded)==1 &&
        !memcmp(exact.operation,pending.operation,32));
    sql(s->work,"COMMIT;");
    verify_delivery(s->index,&pending,destination.header.sources);
    assert(sqlite3_exec(s->index,"UPDATE ci_extended_delivery_source_v1 SET observation=observation+1;",NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    assert(sqlite3_exec(s->index,"DELETE FROM ci_extended_delivery_proof_v1;",NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    sql(s->index,"PRAGMA recursive_triggers=OFF;");
    assert(sqlite3_exec(s->index,"INSERT OR REPLACE INTO ci_extended_delivery_proof_v1 "
        "SELECT manifest,serial,sources,zeroblob(32),proof FROM ci_extended_delivery_proof_v1;",NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    assert(sqlite3_exec(s->index,"REPLACE INTO ci_extended_delivery_proof_v1 "
        "SELECT manifest,serial,sources,chain,proof FROM ci_extended_delivery_proof_v1;",NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    if(recursive) sql(s->index,"PRAGMA recursive_triggers=ON;");
    verify_delivery(s->index,&pending,destination.header.sources);
    assert(!scalar(s->index,"SELECT count(*) FROM pragma_foreign_key_check;"));
    r2_ci_scheduler_close(s);
    assert(r2_ci_scheduler_open(s,work_path,queue_path,index_path,quotas)==R2_CI_PREPARE_OK &&
        !r2_ci_scheduler_enable_reasoning(s));
    free(queue_path);free(index_path);
    b=&s->recurrent.maintenance;
    after=0;fresh=(R2CIExtendedFreshness){0};state=R2_CI_KINTENT_PENDING;
    assert(r2_ci_extended_transfer_step(b,s->work,s->queue,s->index,&after,&receipt,&fresh,reader,NULL,&state)==1 &&
        state==R2_CI_KINTENT_APPLIED && receipt==pending.receipt &&
        scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;")==1 &&
        scalar(s->work,"SELECT state FROM ci_extended_decision_v1;")==2);
    assert(r2_ci_scheduler_thread_pending(s,t.id)==0);
    R2CITurnConceptContext context={0};int64_t cue=1;
    assert(r2_ci_turn_concept_context(s->index,&b->target,&b->journal,&cue,1,reader,src,&context)==1 &&
        context.adoption.extended && context.adoption.state==R2_CI_ADOPTION_CURRENT &&
        context.historical_roots==roots && context.verified==context.sources &&
        strstr(context.synthesis,"revisable scoped pattern") &&
        context.feedback_anchor.key.id==1);
    int64_t adopted=context.adoption.id;
    /* A directly recalled original object is preferred over the subject. */
    int64_t object_cue=2;
    assert(r2_ci_turn_concept_context(s->index,&b->target,&b->journal,&object_cue,1,reader,src,&context)==1 &&
        context.adoption.id==adopted && context.feedback_anchor.key.id==2);
    /* Select an actual historical root which the complete catalog knows
       but the recent/focus review does not enumerate. The learned result
       must return to ordinary recall from that exact native experience. */
    R2CIConceptSources current_sources={0};R2CIConceptReview current_review={0};
    assert(r2_ci_concept_sources(s->index,formed.candidate,&current_sources,&current_review)==1);
    int64_t historical=0;
    for(int i=3;i<=roots && !historical;i++) {
        R2EvidenceKey old={g,R2_EVIDENCE_LIFE_LOG,i};
        int visible=0;
        for(size_t j=0;j<current_sources.count;j++)
            if(r2_evidence_key_equal(&old,&current_sources.sources[j].key)) visible=1;
        if(!visible) historical=i;
    }
    assert(historical>2);
    int64_t source_rows=scalar(s->index,"SELECT count(*) FROM ci_source_revision;");
    int64_t journal_rows=scalar(s->index,"SELECT count(*) FROM ci_change;");
    int index_writes=sqlite3_total_changes(s->index),native_writes=sqlite3_total_changes(src);
    assert(r2_ci_turn_concept_context(s->index,&b->target,&b->journal,&historical,1,reader,src,&context)==1 &&
        context.cue.id==historical && context.adoption.id==adopted &&
        context.adoption.state==R2_CI_ADOPTION_CURRENT && context.historical_roots==roots &&
        context.sources==3 && context.verified==3 && strstr(context.synthesis,"revisable scoped pattern") &&
        context.feedback_anchor.key.id==1);
    R2EvidenceScopedPage feedback_native={0};unsigned char feedback_digest[R2_CI_DIGEST_BYTES]={0};
    assert(r2_ci_resolve_key(reader,src,&context.feedback_anchor.key,&feedback_native)==R2_CI_RESOLVED &&
        !r2_ci_digest_record(&context.feedback_anchor.key,feedback_native.page.records,feedback_digest) &&
        !memcmp(context.feedback_anchor.digest,feedback_digest,sizeof(feedback_digest)));
    r2_evidence_scoped_release(&feedback_native);
    assert(sqlite3_total_changes(s->index)==index_writes && sqlite3_total_changes(src)==native_writes);
    /* New topic matches ahead of the historical root must not crowd out
       an already selected, source-bound cue. Its receipt still specifies
       exact bytes and supplies only the usual fresh-check plan. */
    sql(src,"INSERT INTO r2_log_events VALUES(1001,'b','b',1001,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),"
        "(1002,'b','b',1002,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1001,'reminded of the topic','reply'),(1002,'another reminder','reply');");
    native_writes=sqlite3_total_changes(src);
    int64_t selected[3]={1002,1001,historical};
    R2CITurnCueReceipt observed[3]={0};
    for(size_t i=0;i<3;i++) {
        observed[i].key=(R2EvidenceKey){g,R2_EVIDENCE_LIFE_LOG,selected[i]};
        R2EvidenceScopedPage native={0};
        assert(!reader(src,R2_EVIDENCE_LIFE_LOG,selected[i]-1,selected[i],1,&native) && native.page.count==1 &&
            !r2_ci_digest_record(&observed[i].key,native.page.records,observed[i].digest));
        r2_evidence_scoped_release(&native);
    }
    assert(r2_ci_turn_concept_context_observed(s->index,&b->target,&b->journal,&g,selected,3,
        observed,reader,src,&context)==1 && context.cue.id==historical && context.adoption.id==adopted &&
        context.adoption.state==R2_CI_ADOPTION_CURRENT && context.sources==3 && context.verified==3);
    assert(sqlite3_total_changes(s->index)==index_writes && sqlite3_total_changes(src)==native_writes);
    /* Reproduce a full positional prefix of unrelated topic records.
       The next actually selected native search result must still be
       discoverable, without widening the fresh dependency budget. */
    int64_t late_ids[R2_CI_CONTEXT_CUES+1]={0};
    R2CITurnCueReceipt late_observed[R2_CI_CONTEXT_CUES+1]={0};
    for(size_t i=0;i<R2_CI_CONTEXT_CUES;i++) {
        int64_t id=1100+(int64_t)i;
        char *insert=sqlite3_mprintf(
            "INSERT INTO r2_log_events VALUES(%lld,'b','b',%lld,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
            "INSERT INTO r2_log_pending_conversations VALUES(%lld,'unrelated prior topic','reply');",
            (long long)id,(long long)id,(long long)id);
        assert(insert);sql(src,insert);sqlite3_free(insert);
        late_ids[i]=id;
    }
    late_ids[R2_CI_CONTEXT_CUES]=historical;
    for(size_t i=0;i<R2_CI_CONTEXT_CUES+1;i++) {
        R2EvidenceScopedPage page={0};
        late_observed[i].key=(R2EvidenceKey){g,R2_EVIDENCE_LIFE_LOG,late_ids[i]};
        assert(r2_ci_resolve_key(reader,src,&late_observed[i].key,&page)==R2_CI_RESOLVED &&
            !r2_ci_digest_record(&late_observed[i].key,page.page.records,late_observed[i].digest));
        r2_evidence_scoped_release(&page);
    }
    native_writes=sqlite3_total_changes(src);
    assert(r2_ci_turn_concept_context_observed(s->index,&b->target,&b->journal,&g,late_ids,
        R2_CI_CONTEXT_CUES,late_observed,reader,src,&context)==0 && !context.adoption.id);
    R2CITurnCueReceipt legacy_prefix[R2_CI_CONTEXT_CUES]={0};
    memcpy(legacy_prefix,late_observed,sizeof(legacy_prefix));
    /* The old observed interface always accepts a larger rendered
       history count with only a twelve-entry receipt buffer. */
    assert(r2_ci_turn_concept_context_observed(s->index,&b->target,&b->journal,&g,late_ids,
        R2_CI_CONTEXT_CUES+1,legacy_prefix,reader,src,&context)==0 && !context.adoption.id);
    assert(r2_ci_turn_concept_context_observed_counted(s->index,&b->target,&b->journal,&g,late_ids,
        R2_CI_CONTEXT_OBSERVED_CUES+1,legacy_prefix,reader,src,&context)==-1 && !context.adoption.id);
    assert(r2_ci_turn_concept_context_observed_counted(s->index,&b->target,&b->journal,&g,late_ids,
        R2_CI_CONTEXT_CUES+1,late_observed,reader,src,&context)==1 &&
        context.cue.id==historical && context.adoption.id==adopted &&
        context.adoption.state==R2_CI_ADOPTION_CURRENT && context.verified==context.sources &&
        context.sources<=R2_CI_CONTEXT_SOURCES && context.feedback_anchor.key.id==1);
    late_observed[R2_CI_CONTEXT_CUES].digest[0]^=1;
    assert(r2_ci_turn_concept_context_observed_counted(s->index,&b->target,&b->journal,&g,late_ids,
        R2_CI_CONTEXT_CUES+1,late_observed,reader,src,&context)==0 && !context.adoption.id);
    assert(sqlite3_total_changes(s->index)==index_writes && sqlite3_total_changes(src)==native_writes);
    sqlite3 *foreground=NULL;
    assert(sqlite3_open_v2(sqlite3_db_filename(s->index,"main"),&foreground,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);
    sql(foreground,"PRAGMA foreign_keys=ON;");
    assert(r2_ci_turn_concept_context(foreground,&b->target,&b->journal,&historical,1,reader,src,&context)==1 &&
        context.adoption.id==adopted && context.adoption.state==R2_CI_ADOPTION_CURRENT &&
        context.cue.id==historical && context.verified==context.sources);
    const char *binding_statements[]={
        "UPDATE main.ci_consolidation_meta SET token=?1 WHERE id=1;",
        "UPDATE main.ci_change_meta SET token=?1 WHERE id=1;"
    };
    const R2EvidenceGeneration *original_tokens[]={&b->target,&b->journal};
    for(size_t i=0;i<2;i++) {
        TurnBindingRace race={.source=src,.writer=s->index,.statement=binding_statements[i],
            .replacement=*original_tokens[i]};
        race.replacement.bytes[0]^=0x80;
        if(!r2_evidence_generation_valid(&race.replacement)) race.replacement.bytes[1]=1;
        /* The observed variant does not call the native reader before
           its initial index snapshot. The race occurs during freshness
           checking, not initial identity validation. */
        assert(r2_ci_turn_concept_context_observed(foreground,&b->target,&b->journal,&g,
            selected,3,observed,turn_binding_reader,&race,&context)==-1 &&
            race.fired && !context.adoption.id && !context.synthesis[0] &&
            sqlite3_get_autocommit(foreground));
        set_turn_binding(s->index,race.statement,original_tokens[i]);
        assert(r2_ci_turn_concept_context_observed(foreground,&b->target,&b->journal,&g,
            selected,3,observed,reader,src,&context)==1 &&
            context.adoption.id==adopted && context.adoption.state==R2_CI_ADOPTION_CURRENT &&
            context.verified==context.sources);
    }
    assert(sqlite3_total_changes(foreground)==0 && !sqlite3_close(foreground));
    assert(sqlite3_total_changes(src)==native_writes &&
        scalar(s->index,"SELECT count(*) FROM ci_source_revision;")==source_rows &&
        scalar(s->index,"SELECT count(*) FROM ci_change;")==journal_rows);
    index_writes=sqlite3_total_changes(s->index); /* only deliberate token mutations */
    /* An unobserved native correction invalidates the historical cue
       at the foreground boundary, even before the background sees it. */
    char *edit=sqlite3_mprintf("UPDATE r2_log_pending_conversations SET user_text='corrected historical report' WHERE event_id=%lld;",
        (long long)historical);
    assert(edit);sql(src,edit);sqlite3_free(edit);
    assert(r2_ci_turn_concept_context(s->index,&b->target,&b->journal,&historical,1,reader,src,&context)==0 &&
        !context.adoption.id && !context.synthesis[0]);
    int64_t cues[2]={historical,1};
    assert(r2_ci_turn_concept_context(s->index,&b->target,&b->journal,cues,2,reader,src,&context)==1 &&
        context.cue.id==1 && context.verified<context.sources && context.adoption.id==adopted &&
        context.adoption.state==R2_CI_ADOPTION_RECONSIDER && !context.historical_roots && !context.synthesis[0] &&
        !r2_evidence_key_valid(&context.feedback_anchor.key));
    assert(scalar(s->index,"SELECT count(*) FROM ci_source_revision;")==source_rows &&
        scalar(s->index,"SELECT count(*) FROM ci_change;")==journal_rows &&
        sqlite3_total_changes(s->index)==index_writes);
    /* Restore this test input before continuing the independent
       contradictory-new-experience case below. */
    edit=sqlite3_mprintf("UPDATE r2_log_pending_conversations SET user_text='reported preference %lld' WHERE event_id=%lld;",
        (long long)historical,(long long)historical);
    assert(edit);sql(src,edit);sqlite3_free(edit);
    assert(r2_ci_turn_concept_context(s->index,&b->target,&b->journal,&historical,1,reader,src,&context)==1 &&
        context.adoption.state==R2_CI_ADOPTION_CURRENT && context.feedback_anchor.key.id==1);
    R2CITurnCueReceipt feedback=context.feedback_anchor;
    char new_event[400];
    assert(snprintf(new_event,sizeof(new_event),
        "INSERT INTO r2_log_events VALUES(%d,'b','b',%d,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(%d,'I changed my preference','acknowledged');",
        roots+1,roots+1,roots+1)>0);
    sql(src,new_event);
    R2EvidenceKey contrary={g,R2_EVIDENCE_LIFE_LOG,roots+1};
    /* Exercise the actual existing formation queue with the verified
       endpoint from the older-root recall. Even a null proposal creates
       a comparison opportunity, not an automatic contradictory vote. */
    int64_t feedback_offer=0;
    int64_t classifications=scalar(s->index,"SELECT count(*) FROM ci_candidate_evidence;");
    assert(!r2_ci_formation_offer_add(s->queue,&b->queue,&b->target,&feedback.key.generation,
        feedback.key.id,contrary.id,&feedback_offer) && feedback_offer>0);
    R2CIFormationInput feedback_input={0};
    R2CIFormationNext next=R2_CI_FORM_NEXT_IDLE;
    for(int i=0;i<8 && next!=R2_CI_FORM_NEXT_INPUT;i++) {
        next=r2_ci_scheduler_formation_next(s,reader,src,&feedback_input);
        assert(next!=R2_CI_FORM_NEXT_ERROR);
    }
    assert(next==R2_CI_FORM_NEXT_INPUT && feedback_input.offer.id==feedback_offer &&
        feedback_input.offer.prior==1 && feedback_input.offer.turn==contrary.id &&
        !memcmp(feedback_input.receipts[0].digest,feedback.digest,R2_CI_DIGEST_BYTES) &&
        !strcmp(feedback_input.user[0],"reported preference 1") &&
        !strcmp(feedback_input.user[1],"I changed my preference"));
    R2CIFormationDecision no_proposal={0};R2CIFormationResult feedback_result={0};
    assert(!r2_ci_scheduler_formation_accept(s,&feedback_input,&no_proposal,reader,src,&feedback_result) &&
        !feedback_result.candidate);
    assert(scalar(s->index,"SELECT count(*) FROM ci_candidate_evidence;")==classifications);
    char *linked=sqlite3_mprintf(
        "SELECT count(*) FROM ci_candidate_cue q JOIN ci_ref a ON a.id=q.anchor JOIN ci_ref n ON n.id=q.source "
        "WHERE q.candidate=%lld AND q.offer=%lld AND a.native_id=1 AND n.native_id=%lld;",
        (long long)formed.candidate,(long long)feedback_offer,(long long)contrary.id);
    assert(linked && scalar(s->index,linked)==1);sqlite3_free(linked);
    assert(r2_ci_turn_concept_context(s->index,&b->target,&b->journal,&cue,1,reader,src,&context)==1 &&
        context.adoption.id==adopted && context.adoption.state==R2_CI_ADOPTION_RECONSIDER &&
        !context.synthesis[0] && !r2_evidence_key_valid(&context.feedback_anchor.key));
    /* Finish materializing comparison events before selecting reasoning.
       Neither recall nor the null formation decision is a classification.
       Use the existing reasoning input, parser and pending-delivery path,
       not a direct contradictory insert into the destination. */
    R2CICueReconcile feedback_reconcile={0};
    for(int i=0;i<32;i++) {
        assert(r2_ci_cue_reconcile_step(s->index,&feedback_reconcile)>=0);
        assert(r2_ci_concept_review(s->index,formed.candidate,&review)==1);
        if(!review.comparison_pending) break;
    }
    assert(!review.comparison_pending && review.comparisons==1 &&
        scalar(s->index,"SELECT count(*) FROM ci_candidate_evidence;")==classifications);
    assert(r2_ci_thread_load(s->work,t.id,&saved)==1);
    t=saved;
    prepare(s,src,&t,&sel,&in);
    assert(!in.comparison_gap &&
        r2_evidence_key_equal(&sel.refresh.sources.comparison_selected.key,&contrary));
    size_t feedback_slot=0;
    for(size_t i=0;i<in.count;i++) {
        if(r2_evidence_key_equal(&in.items[i].receipt.key,&contrary)) {
            assert(!feedback_slot && !strcmp(in.items[i].text,"I changed my preference"));
            feedback_slot=i+1;
        }
    }
    assert(feedback_slot && in.json && strstr(in.json,"I changed my preference"));
    char feedback_response[320];
    int feedback_length=snprintf(feedback_response,sizeof(feedback_response),
        "{\"wait\":true,\"note\":\"The new report contradicts the prior interpretation.\","
        "\"classification\":{\"slot\":%zu,\"polarity\":-1,\"quote\":\"I changed my preference\"}}",
        feedback_slot);
    assert(feedback_length>0 && (size_t)feedback_length<sizeof(feedback_response));
    assert(!parse(&in,feedback_response,&d) && d.polarity==-1 &&
        r2_evidence_key_equal(&d.source.key,&contrary));
    int64_t comparison_id=sel.refresh.sources.comparison_selected.id;
    assert(comparison_id>0 &&
        r2_ci_reasoning_save(b,s->work,s->queue,s->index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    r2_ci_reasoning_input_release(&in);
    assert(scalar(s->index,"SELECT count(*) FROM ci_candidate_evidence;")==classifications);
    R2CIReasoningReceipt feedback_receipt={0};
    assert(r2_ci_reasoning_pending_read(s->work,0,&feedback_receipt)==1 &&
        feedback_receipt.thread==saved.id && feedback_receipt.version==saved.version &&
        feedback_receipt.review.candidate==formed.candidate &&
        feedback_receipt.comparison.id==comparison_id &&
        r2_evidence_key_equal(&feedback_receipt.comparison.key,&contrary) &&
        r2_evidence_key_equal(&feedback_receipt.decision.source.key,&contrary) &&
        feedback_receipt.decision.polarity==-1);
    /* An accepted feedback decision must survive a restart before it
       reaches the destination. Reopen all three stores, not just the
       pending receipt reader, and verify the old adoption is still
       reconsidered but has not yet been classified. */
    assert(r2_ci_scheduler_thread_pending(s,saved.id)==1);
    queue_path=strdup(sqlite3_db_filename(s->queue,"main"));
    index_path=strdup(sqlite3_db_filename(s->index,"main"));
    assert(queue_path && index_path);
    r2_ci_scheduler_close(s);
    assert(r2_ci_scheduler_open(s,work_path,queue_path,index_path,quotas)==R2_CI_PREPARE_OK &&
        !r2_ci_scheduler_enable_reasoning(s));
    free(queue_path);free(index_path);
    b=&s->recurrent.maintenance;
    assert(r2_ci_scheduler_thread_pending(s,saved.id)==1 &&
        scalar(s->index,"SELECT count(*) FROM ci_candidate_evidence;")==classifications);
    R2CIReasoningReceipt restarted_feedback={0};
    assert(r2_ci_reasoning_pending_read(s->work,0,&restarted_feedback)==1 &&
        restarted_feedback.thread==feedback_receipt.thread &&
        restarted_feedback.version==feedback_receipt.version &&
        restarted_feedback.review.candidate==feedback_receipt.review.candidate &&
        restarted_feedback.comparison.id==feedback_receipt.comparison.id &&
        r2_evidence_key_equal(&restarted_feedback.comparison.key,&feedback_receipt.comparison.key) &&
        r2_evidence_key_equal(&restarted_feedback.decision.source.key,&feedback_receipt.decision.source.key) &&
        restarted_feedback.decision.polarity==feedback_receipt.decision.polarity);
    assert(r2_ci_turn_concept_context(s->index,&b->target,&b->journal,&cue,1,reader,src,&context)==1 &&
        context.adoption.id==adopted && context.adoption.state==R2_CI_ADOPTION_RECONSIDER &&
        !context.synthesis[0] && !r2_evidence_key_valid(&context.feedback_anchor.key));
    feedback_receipt=restarted_feedback;
    /* Commit the new classification but fail the separate workspace
       acknowledgment. Its pending ownership must survive the failure. */
    sql(s->work,"CREATE TEMP TRIGGER fail_feedback_ack BEFORE UPDATE OF status ON main.ci_concept_reasoning "
        "WHEN old.status=1 BEGIN SELECT RAISE(ABORT,'feedback acknowledgment failure'); END;");
    assert(r2_ci_reasoning_pending_step(b,s->work,s->queue,s->index,0,reader,src,&feedback_receipt)==-1 &&
        scalar(s->index,"SELECT count(*) FROM ci_candidate_evidence;")==classifications+1 &&
        r2_ci_scheduler_thread_pending(s,saved.id)==1);
    assert(r2_ci_reasoning_pending_read(s->work,0,&feedback_receipt)==1 &&
        feedback_receipt.id==restarted_feedback.id &&
        feedback_receipt.state==R2_CI_REASON_PENDING &&
        r2_ci_reasoning_classified_tx(s->index,&feedback_receipt)==1);
    assert(r2_ci_turn_concept_context(s->index,&b->target,&b->journal,&cue,1,reader,src,&context)==1 &&
        context.adoption.id==adopted && context.adoption.state==R2_CI_ADOPTION_DISPUTED);
    /* Scoped comparison identity is part of the accepted receipt.
       Even after destination commit an acknowledgement cannot rewrite
       or remove that exact comparison operation. */
    sql(s->work,"DROP TRIGGER temp.fail_feedback_ack;");
    const char *comparison_faults[]={
        "UPDATE ci_concept_comparison_receipt SET cue=cue+1 WHERE receipt=new.id;",
        "DELETE FROM ci_concept_comparison_receipt WHERE receipt=new.id;"
    };
    for(size_t i=0;i<sizeof(comparison_faults)/sizeof(comparison_faults[0]);i++) {
        char *trigger=sqlite3_mprintf("CREATE TEMP TRIGGER distort_feedback_ack AFTER UPDATE OF status ON main.ci_concept_reasoning "
            "BEGIN %s END;",comparison_faults[i]);
        assert(trigger);sql(s->work,trigger);sqlite3_free(trigger);
        int blocked_reads=0;
        int64_t blocked_writes=sqlite3_total_changes64(s->index);
        assert(r2_ci_reasoning_pending_step(b,s->work,s->queue,s->index,0,
            feedback_unavailable_reader,&blocked_reads,&feedback_receipt)==-1 &&
            !blocked_reads && sqlite3_get_autocommit(s->work) &&
            sqlite3_total_changes64(s->index)==blocked_writes);
        sql(s->work,"DROP TRIGGER temp.distort_feedback_ack;");
        assert(r2_ci_reasoning_pending_read(s->work,0,&feedback_receipt)==1 &&
            r2_ci_reasoning_receipt_same(&restarted_feedback,&feedback_receipt) &&
            r2_ci_scheduler_thread_pending(s,saved.id)==1);
    }
    /* Retry from durable state after an ordinary scheduler restart,
       with no native owner access available. */
    queue_path=strdup(sqlite3_db_filename(s->queue,"main"));
    index_path=strdup(sqlite3_db_filename(s->index,"main"));
    assert(queue_path && index_path);
    r2_ci_scheduler_close(s);
    assert(r2_ci_scheduler_open(s,work_path,queue_path,index_path,quotas)==R2_CI_PREPARE_OK &&
        !r2_ci_scheduler_enable_reasoning(s));
    free(queue_path);free(index_path);
    b=&s->recurrent.maintenance;
    int feedback_reads=0;
    int64_t replay_writes=sqlite3_total_changes64(s->index);
    assert(r2_ci_reasoning_pending_step(b,s->work,s->queue,s->index,0,
        feedback_unavailable_reader,&feedback_reads,&feedback_receipt)==1 &&
        feedback_receipt.id==restarted_feedback.id &&
        feedback_receipt.state==R2_CI_REASON_APPLIED && !feedback_reads &&
        sqlite3_total_changes64(s->index)==replay_writes &&
        scalar(s->index,"SELECT count(*) FROM ci_candidate_evidence;")==classifications+1);
    assert(r2_ci_reasoning_pending_step(b,s->work,s->queue,s->index,0,
        feedback_unavailable_reader,&feedback_reads,&feedback_receipt)==0 &&
        !feedback_reads && sqlite3_total_changes64(s->index)==replay_writes);
    assert(r2_ci_reasoning_pending_read(s->work,0,&feedback_receipt)==0 &&
        r2_ci_scheduler_thread_pending(s,saved.id)==0 &&
        scalar(s->index,"SELECT count(*) FROM ci_candidate_evidence;")==classifications+1);
    assert(r2_ci_turn_concept_context(s->index,&b->target,&b->journal,&cue,1,reader,src,&context)==1 &&
        context.adoption.extended && context.adoption.id==adopted && context.adoption.state==R2_CI_ADOPTION_DISPUTED &&
        !r2_evidence_key_valid(&context.feedback_anchor.key));
    assert(!sqlite3_close(s->work));s->work=NULL;assert(!unlink(work_path));
    sqlite3 *standalone=NULL;
    assert(sqlite3_open_v2(sqlite3_db_filename(s->index,"main"),&standalone,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);
    sql(standalone,"PRAGMA foreign_keys=ON;");
    R2CIExtendedResultReceipt saved_result={0};R2CIExtendedStage saved_stage={0};
    R2CIExtendedManifestCursor verified={0};int64_t result=0;
    sql(standalone,"BEGIN;");
    assert(r2_ci_extended_result_read_tx(standalone,&b->workspace,pending.receipt,formed.candidate,
        &saved_result,&saved_stage,&verified,&result)==1 && result==adopted &&
        !memcmp(saved_result.operation,pending.operation,32) && !strcmp(saved_result.note,pending.note));
    sql(standalone,"COMMIT;");
    /* Reopening the destination alone must preserve historical
       retrieval and its later dispute without any workspace receipt. */
    assert(r2_ci_turn_concept_context(standalone,&b->target,&b->journal,&historical,1,reader,src,&context)==1 &&
        context.cue.id==historical && context.adoption.id==adopted &&
        context.adoption.state==R2_CI_ADOPTION_DISPUTED && !context.synthesis[0] && !context.historical_roots);
    assert(!sqlite3_total_changes(standalone) && !sqlite3_close(standalone));

}

static int fixture_yield(void *unused)
{
    (void)unused;return 1;
}

/* Build a real pending extended decision through formation, classified
 * native evidence, assessment, synthesis, audit and explicit adoption.
 * Each flight has its own disjoint native roots and manifest. No
 * fabricated pending rows or bypass of the actual decision writer. */
static void pending_flight(R2CISchedulerRuntime *s,sqlite3 *src,R2EvidenceGeneration g,
    int first,int roots,R2CIExtendedPending *pending,R2CIExtendedStage *staged)
{
    R2CICoordinator *b=&s->recurrent.maintenance;
    int64_t offer=0;
    assert(!r2_ci_formation_offer_add(s->queue,&b->queue,&b->target,&g,first,first+1,&offer));
    R2CIFormationOffer o={0};R2CIFormationInput f={0};
    R2CIFormationDecision proposal={0};R2CIFormationResult formed={0};
    assert(r2_ci_formation_offer_read_tx(s->queue,offer,0,&o)==1 &&
        r2_ci_formation_prepare(s->index,&o,reader,src,&f)==R2_CI_FORMATION_READY);
    char response[384];
    assert(snprintf(response,sizeof(response),"{\"proposal\":{\"predicate\":\"reported preference\","
        "\"scope\":\"flight fixture %d\",\"prior_quote\":\"preference %d\","
        "\"current_quote\":\"preference %d\"}}",first,first,first+1)>0);
    struct json_object *p=json_tokener_parse(response);
    assert(p && !r2_ci_formation_parse(&f,p,&proposal));json_object_put(p);
    assert(!r2_ci_scheduler_formation_accept(s,&f,&proposal,reader,src,&formed) && formed.candidate>0);
    for(int i=first+2;i<first+roots;i++) {
        R2EvidenceKey key={g,R2_EVIDENCE_LIFE_LOG,i};
        assert(!r2_ci_candidate_add(s->index,formed.candidate,&key,1,reader,src));
    }
    R2CIHistoryReduction reduced={0};
    for(int i=0;i<roots+5 && !reduced.complete;i++) {
        R2CIHistoryReduceResult rc=r2_ci_history_reduce_step(s->index,formed.candidate,&reduced);
        assert(rc==R2_CI_REDUCE_PROGRESS || rc==R2_CI_REDUCE_COMPLETE);
    }
    assert(reduced.complete && reduced.supporting>=2 && reduced.later_supporting);
    R2CIInventoryState inventory=catalog(s->index,formed.candidate);
    assert(inventory.roots==roots && inventory.sources==roots);
    R2CIConceptReview review={0};R2CIThread t={0},saved={0};
    assert(r2_ci_concept_review(s->index,formed.candidate,&review)==1 &&
        r2_ci_concept_thread_begin(b,s->work,s->queue,s->index,&review,&t)==R2_CI_CONCEPT_OK);
    R2CIReasoningInput in={0};R2CIConceptSelection sel={0};R2CIReasoningDecision d={0};
    for(int i=0;i<roots+(roots+1)/2;i++) {
        prepare(s,src,&t,&sel,&in);
        const char *choice=i<roots?
            "{\"wait\":false,\"note\":\"Review the source.\",\"classification\":null,"
            "\"extended_review\":{\"slot\":1,\"kind\":\"support\",\"note\":\"Scoped report supports the pattern.\"}}":
            "{\"wait\":false,\"note\":\"Integrate the page.\",\"classification\":null,"
            "\"extended_synthesis\":{\"note\":\"Revisable scoped interpretation of the reports.\"}}";
        assert(!parse(&in,choice,&d) &&
            r2_ci_reasoning_save(b,s->work,s->queue,s->index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        t=saved;r2_ci_reasoning_input_release(&in);
    }
    R2CIExtendedAuditResult audit=R2_CI_EXT_AUDIT_PROGRESS;int advanced=0;
    for(int i=0;i<roots*2 && audit==R2_CI_EXT_AUDIT_PROGRESS;i++)
        audit=r2_ci_extended_audit_durable_step(b,s->work,s->queue,s->index,t.id,t.version,&advanced);
    assert(audit==R2_CI_EXT_AUDIT_COMPLETE);
    int units=0,rc=0;
    while((rc=r2_ci_extended_stage_step(b,s->work,s->queue,s->index,t.id,t.version))==1)
        assert(++units<=roots*4);
    assert(!rc);
    prepare(s,src,&t,&sel,&in);
    assert(in.extended_adopt_allowed && !in.adopt_allowed && !in.cumulative_adopt_allowed);
    char seal[65];r2_ci_extended_seal_text(in.extended_offer.seal,seal);
    assert(snprintf(response,sizeof(response),"{\"wait\":true,\"note\":\"Accept a revisable pattern.\","
        "\"classification\":null,\"knowledge\":{\"kind\":\"adopt_extended\",\"seal\":\"%s\"}}",seal)>0);
    assert(!parse(&in,response,&d) && d.extended_adopt &&
        r2_ci_reasoning_save(b,s->work,s->queue,s->index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    r2_ci_reasoning_input_release(&in);
    int64_t receipt=scalar(s->work,"SELECT max(receipt) FROM ci_extended_decision_v1;");
    sql(s->work,"BEGIN;");
    assert(r2_ci_extended_pending_read_range_tx(s->work,b,receipt-1,receipt,pending,staged)==1 &&
        pending->receipt==receipt && pending->thread==saved.id && staged->sealed);
    sql(s->work,"COMMIT;");
    assert(r2_ci_scheduler_thread_pending(s,saved.id)==1);
}

static int64_t flight_position(const R2CISchedulerRuntime *s,int64_t receipt)
{
    for(unsigned i=0;i<R2_CI_EXTENDED_FLIGHTS;i++)
        if(s->extended_flights.slot[i].receipt==receipt) return s->extended_flights.slot[i].position;
    return 0;
}

/* Shared original two-operation seed, with both destination stages
 * verified but neither semantic result published. */
static void prepare_concurrent_delivery(R2CISchedulerRuntime *s,sqlite3 *src,R2EvidenceGeneration g,
    R2CIExtendedPending p[2],R2CIExtendedStage staged[2])
{
    pending_flight(s,src,g,1,53,&p[0],&staged[0]);
    pending_flight(s,src,g,54,44,&p[1],&staged[1]);
    assert(p[0].receipt<p[1].receipt && p[0].thread!=p[1].thread &&
        memcmp(p[0].offer.manifest,p[1].offer.manifest,32));
    for(int k=0;k<2;k++) {
        int64_t receipt=0;R2CIExtendedFreshness fresh={0};
        R2CIKnowledgeIntentState state=R2_CI_KINTENT_PENDING;int verified=0;
        for(int64_t unit=0;unit<staged[k].position*2+2 && !verified;unit++) {
            int64_t after=p[k].receipt-1;
            assert(r2_ci_extended_transfer_step_range(&s->recurrent.maintenance,s->work,s->queue,s->index,
                &after,p[k].receipt,&receipt,&fresh,reader,src,&state)==1 &&
                receipt==p[k].receipt && state==R2_CI_KINTENT_PENDING && !fresh.receipt);
            R2CIExtendedStage dest={0};R2CIExtendedManifestCursor cursor={0};int64_t pos=0;
            assert(r2_ci_stage_load(s->index,p[k].offer.manifest,&dest)==1);
            if(dest.sealed) assert(!r2_ci_stage_verified_cursor(s->index,&dest,&pos,&cursor,&verified));
        }
        assert(verified);
    }
    assert(!scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;"));
}
/* Run the original concurrent delivery fixture from the same real seed. */
static void concurrent_delivery(R2CISchedulerRuntime *s,sqlite3 *src,R2EvidenceGeneration g,
    const char *work,const char *queue,const char *index,const size_t quotas[5])
{
    R2CIExtendedPending p[2]={0};R2CIExtendedStage staged[2]={0};
    prepare_concurrent_delivery(s,src,g,p,staged);
    for(int restart=0;restart<2;restart++) {
        R2CISchedulerReport report={0};
        for(int unit=0;unit<12 && (!flight_position(s,p[0].receipt) || !flight_position(s,p[1].receipt));unit++)
            assert(r2_ci_scheduler_extended_next(s,reader,src,&report)==1);
        int64_t before[2]={flight_position(s,p[0].receipt),flight_position(s,p[1].receipt)};
        assert(before[0]>0 && before[1]>0);
        if(!restart) {
            /* A supplemental visit advances one already admitted
               flight and leaves ordinary dispatch and discovery next. */
            int old_discovery=s->extended_flights.discover_first,stop=2;
            unsigned old_intent=s->intent_lane,old_feed=s->ticks_until_feed;
            int64_t old_after=s->extended_after,old_through=s->extended_through;
            s->ticks_until_feed=1;s->resume_extended_enabled=s->resume_extended_due=1;
            assert(r2_ci_scheduler_has_extended_delivery(s) &&
                r2_ci_scheduler_step(s,fixture_log_bounds,reader,src,100,8,2,
                    yield_on_receipt_check,&stop,&report)==R2_CI_SCHED_YIELDED &&
                s->resume_extended_due && flight_position(s,p[0].receipt)==before[0] &&
                flight_position(s,p[1].receipt)==before[1]);
            assert(r2_ci_scheduler_step(s,fixture_log_bounds,reader,src,100,8,2,
                    NULL,NULL,&report)==R2_CI_SCHED_UNIT && report.intent_lane==4 &&
                !s->resume_extended_due && s->intent_lane==old_intent && s->ticks_until_feed==1 &&
                s->extended_flights.discover_first==old_discovery && s->extended_after==old_after &&
                s->extended_through==old_through &&
                flight_position(s,p[0].receipt)+flight_position(s,p[1].receipt)==before[0]+before[1]+1);
            s->ticks_until_feed=old_feed;s->resume_extended_enabled=0;
        }
        for(int unit=0;unit<8;unit++) {
            int stop=1;
            unsigned char snapshot[sizeof(s->extended_flights)];
            memcpy(snapshot,&s->extended_flights,sizeof(snapshot));
            int64_t after=s->extended_after,through=s->extended_through;
            assert(r2_ci_scheduler_extended_next_mode(s,reader,src,yield_on_receipt_check,&stop,&report)==
                R2_CI_INTENT_YIELDED && !report.intent_id &&
                !memcmp(snapshot,&s->extended_flights,sizeof(snapshot)) &&
                s->extended_after==after && s->extended_through==through);
            assert(r2_ci_scheduler_extended_next(s,reader,src,&report)==1);
        }
        assert(flight_position(s,p[0].receipt)>before[0] && flight_position(s,p[1].receipt)>before[1] &&
            !scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;"));
        if(!restart) {
            r2_ci_scheduler_close(s);
            assert(r2_ci_scheduler_open(s,work,queue,index,quotas)==R2_CI_PREPARE_OK &&
                !r2_ci_scheduler_enable_reasoning(s) &&
                !flight_position(s,p[0].receipt) && !flight_position(s,p[1].receipt));
            assert(r2_ci_scheduler_thread_pending(s,p[0].thread)==1 &&
                r2_ci_scheduler_thread_pending(s,p[1].thread)==1);
        }
    }
    int shorter_completed_first=0;
    for(int64_t unit=0;unit<(staged[0].position+staged[1].position)*4;unit++) {
        R2CISchedulerReport report={0};
        assert(r2_ci_scheduler_extended_next(s,reader,src,&report)>=0);
        int first_pending=r2_ci_scheduler_thread_pending(s,p[0].thread);
        int second_pending=r2_ci_scheduler_thread_pending(s,p[1].thread);
        assert(first_pending>=0 && second_pending>=0);
        if(first_pending && !second_pending) shorter_completed_first=1;
        if(!first_pending && !second_pending) break;
    }
    assert(shorter_completed_first && !flight_position(s,p[0].receipt) && !flight_position(s,p[1].receipt) &&
        scalar(s->index,"SELECT count(*) FROM ci_extended_result_v1;")==2 &&
        scalar(s->work,"SELECT count(*) FROM ci_extended_decision_v1 WHERE state=2;")==2);
    verify_delivery(s->index,&p[0],staged[0].header.sources);
    verify_delivery(s->index,&p[1],staged[1].header.sources);
}

/* Shared native owner fixture, with no live R2 paths. */
static void fixture_native_inputs(sqlite3 *src,int roots)
{
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_sensory_journal(event_id INTEGER PRIMARY KEY,journal_kind TEXT,indexed_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_diary_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER,linked_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_reflection_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER);"
        "INSERT INTO r2_sensory_journal VALUES(3,'conversation','a');");
    for(int i=1;i<=roots;i++) {
        char statement[512];
        assert(snprintf(statement,sizeof(statement),
            "INSERT INTO r2_log_events VALUES(%d,'a','a',%d,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
            "INSERT INTO r2_log_pending_conversations VALUES(%d,'reported preference %d','assistant interpretation');",i,i,i,i)>0);
        sql(src,statement);
    }
}

/* Fill a schema-only database made by the real executable. Archived
 * rows already have their final native representation when R2 starts. */
static void fixture_archived_inputs(sqlite3 *src)
{
    assert(!scalar(src,"SELECT count(*) FROM r2_log_events;") &&
        !scalar(src,"SELECT count(*) FROM r2_log_conversations;") &&
        !scalar(src,"SELECT count(*) FROM r2_log_pending_conversations;"));
    sql(src,"PRAGMA foreign_keys=ON;BEGIN;"
        "WITH RECURSIVE ids(id) AS (VALUES(1) UNION ALL SELECT id+1 FROM ids WHERE id<53) "
        "INSERT INTO r2_log_events(id,utc_time,local_time,monotonic_ms,category,event_type,summary,source) "
        "SELECT id,'2026-12-12 00:00:00','2026-12-12 00:00:00',id,'conversation','conversation_turn','test turn','r2_talk' FROM ids;"
        "INSERT INTO r2_log_conversations(id,event_id,user_text,assistant_text) "
        "SELECT id,id,printf('reported preference %d',id),'assistant interpretation' FROM r2_log_events;"
        "INSERT INTO r2_sensory_journal(event_id,journal_kind,indexed_utc) "
        "VALUES(3,'conversation','2026-12-12 00:00:00');COMMIT;");
}

/* Append to an independently cloned, already initialized native memory
 * store. Preserve all earlier event IDs, archived turns, pending rows and
 * allocation high-water. The original empty-schema seed remains separate.
 * The enclosing driver never passes an actual installed/user database. */
static int64_t fixture_installed_inputs(sqlite3 *src)
{
    sql(src,"PRAGMA foreign_keys=ON;BEGIN IMMEDIATE;");
    int64_t base=scalar(src,
        "SELECT max(n) FROM (SELECT COALESCE(max(id),0) AS n FROM r2_log_events "
        "UNION ALL SELECT COALESCE(max(id),0) FROM r2_log_conversations "
        "UNION ALL SELECT COALESCE(max(seq),0) FROM sqlite_sequence "
        "WHERE name IN ('r2_log_events','r2_log_conversations'));");
    assert(base>=0 && base<=INT64_MAX-53);
    char *statement=sqlite3_mprintf(
        "WITH RECURSIVE ids(id,ordinal) AS (VALUES(%lld,1) UNION ALL "
        "SELECT id+1,ordinal+1 FROM ids WHERE ordinal<53) "
        "INSERT INTO r2_log_events(id,utc_time,local_time,monotonic_ms,category,event_type,summary,source) "
        "SELECT id,'2026-12-12 00:00:00','2026-12-12 00:00:00',ordinal,'conversation','conversation_turn','test turn','r2_talk' FROM ids;"
        "INSERT INTO r2_log_conversations(id,event_id,user_text,assistant_text) "
        "SELECT id,id,printf('reported preference %%d',id-%lld),'assistant interpretation' FROM r2_log_events "
        "WHERE id BETWEEN %lld AND %lld;"
        "INSERT INTO r2_sensory_journal(event_id,journal_kind,indexed_utc) "
        "VALUES(%lld,'conversation','2026-12-12 00:00:00');",
        (long long)(base+1),(long long)base,(long long)(base+1),(long long)(base+53),(long long)(base+3));
    assert(statement);
    sql(src,statement);
    sqlite3_free(statement);
    sql(src,"COMMIT;");
    return base;
}

static int seed_compatibility(const char *dir,int boundary,int executable)
{
    char work[4096],queue[4096],index[4096],native[4096];
    assert(dir && dir[0]=='/' && boundary>=1 && boundary<=9 &&
        (!executable || boundary<=4 || (executable==2 && boundary==6)));
    const char *names[]={"work","queue","index","native.db"};
    char *paths[]={work,queue,index,native};
    for(size_t i=0;i<sizeof(names)/sizeof(names[0]);i++) {
        int n=snprintf(paths[i],sizeof(work),"%s/%s",dir,names[i]);
        assert(n>0 && (size_t)n<sizeof(work));
        assert((access(paths[i],F_OK)==0)==(executable && i==3));
    }
    sqlite3 *src=NULL;
    int flags=SQLITE_OPEN_READWRITE;
    if(!executable) flags|=SQLITE_OPEN_CREATE;
    assert(sqlite3_open_v2(native,&src,flags,NULL)==SQLITE_OK);
    int64_t native_base=0;
    if(executable==2) native_base=fixture_installed_inputs(src);
    else if(executable) fixture_archived_inputs(src);
    else fixture_native_inputs(src,boundary==9?106:53);
    R2EvidenceGeneration g={0};
    assert(!r2_evidence_generation_ensure(src,&g));
    const size_t quotas[5]={2,2,2,2,2}, executable_quotas[5]={16,16,8,8,8};
    R2CISchedulerRuntime s={0};
    assert(r2_ci_scheduler_open(&s,work,queue,index,executable?executable_quotas:quotas)==R2_CI_PREPARE_OK &&
        !r2_ci_scheduler_enable_reasoning(&s));
    R2CIRegistryOwner owner={0};
    assert(!r2_ci_registry_probe(s.index,R2_EVIDENCE_LIFE_LOG,reader,src,&owner));
    assert(!r2_ci_registry_probe(s.index,R2_EVIDENCE_SENSORY_INDEX,reader,src,&owner));
    if(boundary==9) {
        R2CIExtendedPending pending[2]={0};R2CIExtendedStage staged[2]={0};
        prepare_concurrent_delivery(&s,src,g,pending,staged);
        assert(scalar(s.work,"SELECT count(*) FROM ci_extended_decision_v1 WHERE state=1;")==2);
        r2_ci_scheduler_close(&s);
        assert(sqlite3_close(src)==SQLITE_OK);
        puts("Seeded two original concurrent extended decisions");
        return 0;
    }
    explicit_choice(&s,src,g,53,boundary==8?3:0,work,boundary,native_base);
    assert(scalar(s.work,"SELECT count(*) FROM ci_extended_decision_v1 WHERE state=1;")==(boundary>=5?0:1));
    if(boundary==5) {
        assert(scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;")==53);
        assert(scalar(s.work,"SELECT count(*) FROM ci_extended_synthesis;")==27);
        assert(!scalar(s.work,"SELECT count(*) FROM ci_extended_audit_cursor;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_manifest_v1;"));
    }
    if(boundary==6) {
        assert(!scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_synthesis;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_audit_cursor;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_manifest_v1;"));
    }
    if(boundary>=7) {
        assert(!scalar(s.work,"SELECT count(*) FROM ci_thread;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_history_scan;") &&
            !scalar(s.index,"SELECT count(*) FROM ci_history_reduction;") &&
            !scalar(s.index,"SELECT count(*) FROM ci_inventory_pass;") &&
            !scalar(s.index,"SELECT count(*) FROM ci_inventory_native_pass;"));
    }
    r2_ci_scheduler_close(&s);
    assert(sqlite3_close(src)==SQLITE_OK);
    printf(boundary>=7?"Seeded original candidate boundary %d\n":boundary==6?"Seeded initial concept boundary %d\n":boundary==5?"Seeded pre-decision extended boundary %d\n":"Seeded pending extended compatibility boundary %d\n",boundary);
    return 0;
}

static int run(int eligible)
{
    enum {ROOTS=53,PAGES=(ROOTS+1)/2};
    sqlite3 *src=NULL;char dir[]="/tmp/r2-ci-semantic-XXXXXX";assert(mkdtemp(dir));
    char work[256],queue[256],index[256];
    assert(snprintf(work,sizeof(work),"%s/work",dir)>0 && snprintf(queue,sizeof(queue),"%s/queue",dir)>0 &&
        snprintf(index,sizeof(index),"%s/index",dir)>0);
    assert(!sqlite3_open(":memory:",&src));
    fixture_native_inputs(src,eligible==10?2*ROOTS:ROOTS);
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t quotas[5]={2,2,2,2,2};R2CISchedulerRuntime s={0};
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
    R2CIRegistryOwner owner={0};
    assert(!r2_ci_registry_probe(s.index,R2_EVIDENCE_LIFE_LOG,reader,src,&owner));
    assert(!r2_ci_registry_probe(s.index,R2_EVIDENCE_SENSORY_INDEX,reader,src,&owner));
    if(eligible==10) {
        concurrent_delivery(&s,src,g,work,queue,index,quotas);
        r2_ci_scheduler_close(&s);assert(!sqlite3_close(src));
        unlink(work);unlink(queue);unlink(index);rmdir(dir);
        return 0;
    }
    if(eligible>=1 && eligible<=5 && eligible!=3) {
        explicit_choice(&s,src,g,ROOTS,eligible==2?1:eligible==4?2:eligible==5?3:0,work,0,0);
        r2_ci_scheduler_close(&s);assert(!sqlite3_close(src));
        unlink(work);unlink(queue);unlink(index);rmdir(dir);
        return 0;
    }
    if(eligible==3 || eligible==8)
        sql(src,eligible==3?
            "UPDATE r2_log_pending_conversations SET user_text=printf('%.*c',4096,'x') WHERE event_id=3;":
            "UPDATE r2_log_pending_conversations SET user_text=printf('%.*c',4096,'x') WHERE event_id BETWEEN 3 AND 14;");
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1},z={g,R2_EVIDENCE_LIFE_LOG,2};
    int64_t candidate=0;
    assert(!r2_ci_candidate_create(s.index,&a,&z,"reported preference","fixture",reader,src,&candidate));
    for(int i=3;i<=37;i++) {
        R2EvidenceKey key={g,R2_EVIDENCE_LIFE_LOG,i};
        assert(!r2_ci_candidate_add(s.index,candidate,&key,1,reader,src));
    }
    R2EvidenceKey mirror={g,R2_EVIDENCE_SENSORY_INDEX,3};
    assert(!r2_ci_candidate_add(s.index,candidate,&mirror,1,reader,src));

    R2EvidenceGeneration q={0};memset(q.bytes,9,16);
    for(int i=30;i<=ROOTS;i++) formation(s.index,q,i,g,1,i,1);
    R2CICueReconcile reconcile={0};
    for(int i=0;i<100;i++) assert(r2_ci_cue_reconcile_step(s.index,&reconcile)>=0);
    /* Observe every catalog dependency before semantic selection so
       the first read of an old cue does not invalidate this test's epoch. */
    for(int i=1;i<=ROOTS;i++) {
        R2EvidenceKey k={g,R2_EVIDENCE_LIFE_LOG,i};R2CIRevision receipt={0};R2EvidenceScopedPage p={0};
        assert(!r2_ci_revision_refresh(s.index,&k,reader,src,&receipt,&p));r2_evidence_scoped_release(&p);
    }
    R2CIInventoryState v=catalog(s.index,candidate);
    assert(v.complete && v.sources==ROOTS+1 && v.roots==ROOTS && v.classified==36 && v.cues==24);

    R2CIConceptReview review={0};
    assert(r2_ci_concept_review(s.index,candidate,&review)==1 && review.inventory.complete);
    R2CICoordinator *b=&s.recurrent.maintenance;R2CIThread t={0},saved={0};
    assert(r2_ci_concept_thread_begin(b,s.work,s.queue,s.index,&review,&t)==R2_CI_CONCEPT_OK);
    R2CIConceptSelection sel={0};R2CIReasoningInput in={0};R2CIReasoningDecision d={0};
    const char *assessment="{\"wait\":false,\"note\":\"Assess historical root.\",\"classification\":null,\"extended_review\":{\"slot\":1,\"kind\":\"support\",\"note\":\"Scoped interpretation of the supplied preference.\"}}";
    const char *synthesis="{\"wait\":false,\"note\":\"Integrate historical page.\",\"classification\":null,\"extended_synthesis\":{\"note\":\"Integrate the supplied interpretations without asserting a fact.\"}}";
    prepare(&s,src,&t,&sel,&in);
    assert(in.extended_slot==1 && in.extended.progress.session.total==ROOTS &&
        !in.extended.progress.done && !in.extended_synthesis_available && !in.adopt_allowed && !in.cumulative_adopt_allowed);
    assert(parse(&in,synthesis,&d)<0);
    assert(parse(&in,"{\"wait\":false,\"note\":\"Wrong slot.\",\"classification\":null,\"extended_review\":{\"slot\":2,\"kind\":\"support\",\"note\":\"not the selected root\"}}",&d)<0);
    assert(!parse(&in,"{\"wait\":false,\"note\":\"Decline assessment.\",\"classification\":null}",&d));
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    assert(!scalar(s.work,"SELECT count(*) FROM ci_extended_session;"));
    if(eligible==6 || eligible==7) {
        const char *defer="{\"wait\":false,\"note\":\"Defer for now.\",\"classification\":null,"
            "\"extended_review\":{\"slot\":1,\"kind\":\"defer\",\"note\":\"First-pass deferral rationale.\"}}";
        const char *retry="{\"wait\":false,\"note\":\"Reconsider the deferred roots in context.\","
            "\"classification\":null,\"extended_retry\":true}";
        const int first_deferred=eligible==7?ROOTS:2;
        const int first_done=ROOTS-first_deferred;
        unsigned char review_digest[32]={0};
        int64_t old_start=0;
        R2CIReasoningDecision rejected={0};
        for(int native=1;native<=ROOTS;native++) {
            prepare(&s,src,&t,&sel,&in);
            assert(in.extended.next.key.id==native && in.extended_slot==1 &&
                !in.extended_retry_available && !in.extended.progress.retry.version &&
                !in.extended_prior.kind && parse(&in,retry,&rejected)<0);
            if(native==1) memcpy(review_digest,in.extended.progress.session.review,32);
            assert(!memcmp(review_digest,in.extended.progress.session.review,32));
            int deferred=eligible==7 || native==1 || native==3;
            if(!deferred && !old_start) old_start=in.extended.progress.session.start;
            assert(!parse(&in,deferred?defer:assessment,&d));
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
            t=saved;compare_cold_progress(&s,&t,&sel.review);
            r2_ci_reasoning_input_release(&in);
        }
        prepare(&s,src,&t,&sel,&in);
        assert(!in.extended.next.ref && in.extended.progress.done==first_done &&
            in.extended.progress.deferred==first_deferred && !in.extended.progress.gaps &&
            in.extended_retry_available && !in.extended_synthesis_available && !in.extended_adopt_allowed &&
            strstr(in.json,"\"retry_available\":true") && strstr(in.json,"\"review_pass\":1"));
        R2CIReasoningInput crowded=in;
        struct json_object *root=json_object_new_object(),*omitted=NULL;
        char padding[R2_CI_REASON_JSON_BYTES-90];
        memset(padding,'x',sizeof(padding)-1);padding[sizeof(padding)-1]=0;
        assert(root && !r2_ci_reasoning_json_add(root,"prior_context",json_object_new_string(padding)));
        assert(!r2_ci_reasoning_extended_json(root,&crowded) && !crowded.extended_retry_available &&
            !json_object_object_get_ex(root,"extended_semantic_review",&omitted) && parse(&crowded,retry,&rejected)<0);
        json_object_put(root);
        assert(parse(&in,"{\"wait\":true,\"note\":\"Wrong wait.\",\"classification\":null,\"extended_retry\":true}",&rejected)<0);
        assert(parse(&in,"{\"wait\":false,\"note\":\"Wrong type.\",\"classification\":null,\"extended_retry\":1}",&rejected)<0);
        assert(parse(&in,"{\"wait\":false,\"note\":\"Not a retry.\",\"classification\":null,\"extended_retry\":false}",&rejected)<0);
        assert(!parse(&in,"{\"wait\":false,\"note\":\"No new choice.\",\"classification\":null}",&d) && !d.extended_retry);
        int64_t idle_epoch=0,after_idle=0;
        assert(!r2_ci_audit_epoch(s.work,t.id,&idle_epoch));
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_retry_v1;"));
        t=saved;compare_cold_progress(&s,&t,&sel.review);
        assert(!r2_ci_audit_epoch(s.work,t.id,&after_idle) && idle_epoch==after_idle &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;")==first_deferred &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;")==first_done);
        r2_ci_reasoning_input_release(&in);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended_retry_available && !parse(&in,retry,&d) && d.extended_retry);
        int64_t reasoning=scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;");
        sql(s.work,"UPDATE ci_extended_deferred_v1 SET note='Changed before authorization.' WHERE ordinal=1;");
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_retry_v1;") &&
            scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;")==reasoning);
        sql(s.work,"UPDATE ci_extended_deferred_v1 SET note='First-pass deferral rationale.' WHERE ordinal=1;");
        /* A historical database may carry original receipts without
           seals. The same verification leaves them attributable. */
        sql(s.work,"BEGIN; DROP TABLE ci_extended_deferral_seal_v1;");
        assert(r2_ci_extended_retry_deferrals_tx(s.work,&d.extended.progress)<0);
        sql(s.work,"PRAGMA ignore_check_constraints=ON; "
            "UPDATE ci_extended_deferred_v1 SET seal_required=4294967296 WHERE ordinal=1; "
            "PRAGMA ignore_check_constraints=OFF;");
        assert(r2_ci_extended_retry_deferrals_tx(s.work,&d.extended.progress)<0);
        sql(s.work,"ALTER TABLE ci_extended_deferred_v1 DROP COLUMN seal_required;");
        assert(!r2_ci_extended_retry_deferrals_tx(s.work,&d.extended.progress));
        sql(s.work,"ROLLBACK;");
        sql(s.work,"CREATE TEMP TRIGGER fail_retry BEFORE INSERT ON ci_extended_retry_v1 BEGIN SELECT RAISE(ABORT,'fixture'); END;");
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_retry_v1;") &&
            scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;")==reasoning);
        sql(s.work,"DROP TRIGGER temp.fail_retry;");
        sql(s.work,"CREATE TEMP TRIGGER distort_retry AFTER INSERT ON ci_extended_retry_v1 BEGIN "
            "DELETE FROM ci_extended_deferred_v1 WHERE thread=new.thread AND review=new.review "
            "AND fence=new.basis_fence AND ordinal=1; END;");
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_retry_v1;") &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;")==first_deferred &&
            scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;")==reasoning);
        sql(s.work,"DROP TRIGGER temp.distort_retry;");
        int64_t prior_epoch=0;
        assert(!r2_ci_audit_epoch(s.work,t.id,&prior_epoch) && prior_epoch>0);
        const char *prior_mutations[]={
            "UPDATE ci_extended_deferred_v1 SET note='Distorted prior rationale.' WHERE thread=new.thread AND ordinal=1;",
            "INSERT OR REPLACE INTO ci_extended_deferred_v1 SELECT thread,fence,review,ref,ordinal,version,receipt,slot,"
            "generation,native_id,observation,revision,digest,'Replacement prior rationale.',seal_required "
            "FROM ci_extended_deferred_v1 WHERE thread=new.thread AND ordinal=1;",
            "UPDATE ci_concept_reasoning SET wait=1 WHERE id=(SELECT receipt FROM ci_extended_deferred_v1 "
            "WHERE thread=new.thread AND ordinal=1);"
        };
        for(size_t i=0;i<sizeof(prior_mutations)/sizeof(prior_mutations[0]);i++) {
            char trigger[640];
            int n=snprintf(trigger,sizeof(trigger),"CREATE TEMP TRIGGER distort_retry_prior AFTER INSERT ON ci_extended_retry_v1 "
                "BEGIN %s END;",prior_mutations[i]);
            assert(n>0 && (size_t)n<sizeof(trigger));
            sql(s.work,trigger);
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
                !scalar(s.work,"SELECT count(*) FROM ci_extended_retry_v1;") &&
                scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;")==reasoning &&
                scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1 WHERE note='First-pass deferral rationale.';")==first_deferred &&
                r2_ci_thread_load(s.work,t.id,&saved)==1 && saved.version==t.version);
            int64_t after_rollback=0;
            assert(!r2_ci_audit_epoch(s.work,t.id,&after_rollback) && after_rollback==prior_epoch);
            sql(s.work,"DROP TRIGGER temp.distort_retry_prior;");
        }
        for(size_t slot=1;slot<=d.considered_count;slot++) {
            char trigger[320];
            int n=snprintf(trigger,sizeof(trigger),"CREATE TEMP TRIGGER distort_retry_source AFTER INSERT ON ci_extended_retry_v1 "
                "BEGIN UPDATE ci_concept_reasoning_source SET observation=observation+1 "
                "WHERE receipt=new.receipt AND slot=%zu; END;",slot);
            assert(n>0 && (size_t)n<sizeof(trigger));
            sql(s.work,trigger);
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
                !scalar(s.work,"SELECT count(*) FROM ci_extended_retry_v1;") &&
                scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;")==reasoning &&
                r2_ci_thread_load(s.work,t.id,&saved)==1 && saved.version==t.version);
            sql(s.work,"DROP TRIGGER temp.distort_retry_source;");
        }
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        int64_t retry_version=saved.version;
        assert(scalar(s.work,"SELECT count(*) FROM ci_extended_retry_v1;")==1 &&
            scalar(s.work,"SELECT prior_start FROM ci_extended_retry_v1;")==old_start &&
            scalar(s.work,"SELECT prior_done FROM ci_extended_retry_v1;")==first_done &&
            scalar(s.work,"SELECT prior_deferred FROM ci_extended_retry_v1;")==first_deferred &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;")==first_done &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;")==first_deferred);
        assert((sqlite3_exec(s.work,"UPDATE ci_extended_retry_v1 SET prior_done=prior_done;",NULL,NULL,NULL)&255)==SQLITE_CONSTRAINT);
        assert((sqlite3_exec(s.work,"DELETE FROM ci_extended_retry_v1;",NULL,NULL,NULL)&255)==SQLITE_CONSTRAINT);
        assert((sqlite3_exec(s.work,"INSERT OR REPLACE INTO ci_extended_retry_v1 SELECT * FROM ci_extended_retry_v1;",NULL,NULL,NULL)&255)==SQLITE_CONSTRAINT);
        sql(s.work,"BEGIN; UPDATE ci_concept_reasoning SET wait=1 WHERE id=(SELECT receipt FROM ci_extended_retry_v1);");
        R2CIExtendedProgress damaged={0};
        assert(r2_ci_extended_progress_tx(s.work,t.id,retry_version,&sel.review,&damaged)==-1);
        sql(s.work,"ROLLBACK;");
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&t)==R2_CI_CONCEPT_RETRY);
        t=saved;r2_ci_reasoning_input_release(&in);
        r2_ci_scheduler_close(&s);
        assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
        b=&s.recurrent.maintenance;
        int second_deferred=eligible==7?1:0;
        int64_t original_epoch=0,changed_epoch=0;
        assert(!r2_ci_audit_epoch(s.work,t.id,&original_epoch) && original_epoch==prior_epoch);
        sql(s.work,"UPDATE ci_extended_deferred_v1 SET note='Changed before retrieval.' WHERE native_id=1;");
        r2_ci_scheduler_close(&s);
        assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
        b=&s.recurrent.maintenance;
        assert(!r2_ci_audit_epoch(s.work,t.id,&changed_epoch) && changed_epoch>original_epoch);
        assert(prepare_result(&s,src,&t,&sel,&in)==-1 && !in.json && !in.count &&
            r2_ci_thread_load(s.work,t.id,&saved)==1 && saved.version==t.version);
        sql(s.work,"UPDATE ci_extended_deferred_v1 SET note='First-pass deferral rationale.' WHERE native_id=1;");
        for(int native=1;native<=ROOTS;native++) {
            prepare(&s,src,&t,&sel,&in);
            int old_deferred=eligible==7 || native==1 || native==3;
            assert(in.extended.next.key.id==native && in.extended_slot==1 &&
                in.extended.progress.retry.version==retry_version && !in.extended_retry_available &&
                in.extended.progress.retry.prior_start==old_start &&
                !memcmp(review_digest,in.extended.progress.session.review,32) &&
                in.extended_prior.kind==(old_deferred?R2_CI_EXTENDED_PRIOR_DEFER:R2_CI_ASSESS_SUPPORT) &&
                in.extended_prior.sealed &&
                in.extended_prior.receipt<in.extended.progress.retry.receipt &&
                strstr(in.json,"\"review_pass\":2") && strstr(in.json,"\"prior_disposition\"") &&
                strstr(in.json,old_deferred?"First-pass deferral rationale.":"Scoped interpretation of the supplied preference.") &&
                parse(&in,retry,&rejected)<0);
            assert(!parse(&in,second_deferred && native==1?defer:assessment,&d));
            if(native==1) {
                assert(!in.extended.progress.done && !in.extended.progress.gaps && !in.extended.progress.deferred &&
                    in.extended.progress.session.start==retry_version+1);
                /* A pre-upgrade ledger still has the original receipt
                   and rationale, with no seal attributed retroactively. */
                R2CIExtendedPrior legacy={0};
                sql(s.work,"BEGIN; DROP TABLE ci_extended_deferral_seal_v1;");
                assert(r2_ci_extended_prior_read_tx(s.work,&in.extended.progress,&sel.review,&in.extended.next,
                    &in.items[0].receipt,&legacy)<0);
                sql(s.work,"ALTER TABLE ci_extended_deferred_v1 DROP COLUMN seal_required;");
                assert(r2_ci_extended_prior_read_tx(s.work,&in.extended.progress,&sel.review,&in.extended.next,
                    &in.items[0].receipt,&legacy)==1 && legacy.kind==R2_CI_EXTENDED_PRIOR_DEFER &&
                    !legacy.sealed && legacy.receipt==in.extended_prior.receipt &&
                    !strcmp(legacy.note,in.extended_prior.note));
                sql(s.work,"ROLLBACK;");
                sql(s.work,"UPDATE ci_extended_deferred_v1 SET note='Changed historical rationale.' WHERE native_id=1;");
                assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
                    r2_ci_thread_load(s.work,t.id,&saved)==1 && saved.version==t.version);
                sql(s.work,"UPDATE ci_extended_deferred_v1 SET note='First-pass deferral rationale.' WHERE native_id=1;");
            }
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
            t=saved;compare_cold_progress(&s,&t,&sel.review);
            r2_ci_reasoning_input_release(&in);
        }
        prepare(&s,src,&t,&sel,&in);
        assert(!in.extended.next.ref && in.extended.progress.done==ROOTS-second_deferred &&
            in.extended.progress.deferred==second_deferred && !in.extended.progress.gaps &&
            !in.extended_retry_available && !in.extended_adopt_allowed && parse(&in,retry,&rejected)<0 &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_retry_v1;")==1 &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;")==first_done+ROOTS-second_deferred &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;")==first_deferred+second_deferred);
        if(!second_deferred) {
            assert(in.extended_synthesis_available);
            for(int page=0;page<PAGES;page++) {
                if(page) prepare(&s,src,&t,&sel,&in);
                assert(in.extended_synthesis_available && !parse(&in,synthesis,&d));
                assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
                t=saved;r2_ci_reasoning_input_release(&in);
            }
            int advanced=0;
            R2CIExtendedAuditResult audit=R2_CI_EXT_AUDIT_PROGRESS;
            for(int i=0;i<ROOTS*2 && audit==R2_CI_EXT_AUDIT_PROGRESS;i++)
                audit=r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced);
            assert(audit==R2_CI_EXT_AUDIT_COMPLETE);
            R2CIExtendedManifestExport e={0};
            assert(r2_ci_extended_manifest_export_begin(b,s.work,s.queue,s.index,t.id,t.version,&e)==1 &&
                e.header.assessment.done==ROOTS && e.header.assessment.session.start>retry_version &&
                !e.header.assessment.deferred && !e.header.assessment.gaps &&
                !scalar(s.work,"SELECT count(*) FROM ci_extended_decision_v1;"));
        } else {
            assert(!in.extended_synthesis_available && parse(&in,synthesis,&rejected)<0);
            r2_ci_reasoning_input_release(&in);
        }
        /* A real new observation permits a fresh first pass, but does
           not remove the previous retry, assessments or deferrals. */
        sql(src,"UPDATE r2_log_pending_conversations SET user_text='corrected report' WHERE event_id=1;");
        R2EvidenceKey changed={g,R2_EVIDENCE_LIFE_LOG,1};
        R2CIRevision fresh={0};R2EvidenceScopedPage page={0};
        assert(!r2_ci_revision_refresh(s.index,&changed,reader,src,&fresh,&page));
        r2_evidence_scoped_release(&page);v=catalog(s.index,candidate);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==1 && !in.extended.progress.retry.version &&
            !in.extended.progress.done && !in.extended.progress.deferred && !in.extended_prior.kind &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_retry_v1;")==1);
        r2_ci_reasoning_input_release(&in);
        r2_ci_scheduler_close(&s);assert(!sqlite3_close(src));
        unlink(work);unlink(queue);unlink(index);rmdir(dir);
        puts("Native bounded same-basis reconsideration fixture passed.");
        return 0;
    }
    if(eligible==9) {
        const char *defer="{\"wait\":false,\"note\":\"Defer root.\",\"classification\":null,"
            "\"extended_review\":{\"slot\":1,\"kind\":\"defer\",\"note\":\"Preserve this open interpretation.\"}}";
        /* Interleave two disposition ledgers. Each append must extend
           only its own verified prefix, without rescanning the other. */
        for(int native=1;native<=24;native++) {
            prepare(&s,src,&t,&sel,&in);
            assert(in.extended.next.key.id==native &&
                sel.root_cursor[0].checked==native/2 &&
                sel.root_cursor[1].checked==(native-1)/2);
            assert(!parse(&in,native%2?defer:assessment,&d));
            int64_t before[2]={0};
            assert(!r2_ci_extended_root_epoch(s.work,t.id,R2_CI_ROOT_DEFERRED,&before[0]) &&
                !r2_ci_extended_root_epoch(s.work,t.id,R2_CI_ROOT_ASSESSED,&before[1]));
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
            int64_t after[2]={0};
            assert(!r2_ci_extended_root_epoch(s.work,t.id,R2_CI_ROOT_DEFERRED,&after[0]) &&
                !r2_ci_extended_root_epoch(s.work,t.id,R2_CI_ROOT_ASSESSED,&after[1]) &&
                after[0]-before[0]==(native%2!=0) && after[1]-before[1]==(native%2==0));
            t=saved;compare_cold_progress(&s,&t,&sel.review);
            r2_ci_reasoning_input_release(&in);
        }
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==25 && sel.root_cursor[0].checked==12 && sel.root_cursor[1].checked==12);
        r2_ci_reasoning_input_release(&in);
        sql(s.work,"DELETE FROM ci_extended_root_cursor_v1; DELETE FROM ci_extended_progress_cache_v1;");
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY &&
            !sel.thread && scalar(s.work,"SELECT phase FROM ci_extended_progress_rebuild_v1;")==2 &&
            scalar(s.work,"SELECT deferred FROM ci_extended_progress_rebuild_v1;")==8 &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_progress_cache_v1;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_root_cursor_v1;"));
        /* A damaged partial proof must fail closed rather than silently
           promoting a prefix into an aggregate. */
        R2CIConceptContinuation partial={0};
        assert(r2_ci_concept_continuation(b,s.work,s.queue,s.index,t.id,&partial)==R2_CI_CONCEPT_OK);
        sql(s.work,"BEGIN; UPDATE ci_extended_progress_rebuild_v1 SET proof=zeroblob(32);");
        R2CIExtendedProgress damaged={0};
        assert(r2_ci_extended_progress_prepare_tx(s.work,t.id,t.version,&partial.current,&damaged)==-1 &&
            !damaged.done && !damaged.deferred);
        sql(s.work,"ROLLBACK;");
        r2_ci_scheduler_close(&s);
        assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
        b=&s.recurrent.maintenance;
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY &&
            !sel.thread && !scalar(s.work,"SELECT count(*) FROM ci_extended_progress_rebuild_v1;") &&
            scalar(s.work,"SELECT checked FROM ci_extended_root_cursor_v1 WHERE lane=1;")==8 &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_root_cursor_v1 WHERE lane=2;") &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_progress_cache_v1;")==1 &&
            scalar(s.work,"SELECT version FROM ci_extended_progress_cache_v1;")==t.version);
        /* The aggregate is validated, not authorization to select.
           Its exact proof must already be available while the bounded
           canonical membership visits remain incomplete. */
        R2CIConceptContinuation continuation={0};
        assert(r2_ci_concept_continuation(b,s.work,s.queue,s.index,t.id,&continuation)==R2_CI_CONCEPT_OK);
        compare_cold_progress(&s,&t,&continuation.current);
        r2_ci_scheduler_close(&s);
        assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
        b=&s.recurrent.maintenance;
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY &&
            scalar(s.work,"SELECT checked FROM ci_extended_root_cursor_v1 WHERE lane=1;")==12 &&
            scalar(s.work,"SELECT checked FROM ci_extended_root_cursor_v1 WHERE lane=2;")==8);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==25 && sel.root_cursor[0].checked==12 && sel.root_cursor[1].checked==12);
        r2_ci_reasoning_input_release(&in);

        /* Warm aggregate reads retain the read-only contract and the
           exact cache is invalidated even by a receipt-only mutation. */
        R2CIExtendedProgress cached=sel.extended.progress;
        int64_t writes=sqlite3_total_changes64(s.work);
        sql(s.work,"BEGIN;");
        assert(r2_ci_extended_progress_cache_read_tx(s.work,t.version,&cached)==1 &&
            r2_ci_extended_progress_same(&cached,&sel.extended.progress));
        R2CIExtendedProgress readback={0};
        assert(r2_ci_extended_progress_tx(s.work,t.id,t.version,&sel.review,&readback)==1 &&
            r2_ci_extended_progress_same(&cached,&readback));
        sql(s.work,"COMMIT;");
        assert(sqlite3_total_changes64(s.work)==writes);
        sql(s.work,"BEGIN; UPDATE ci_concept_reasoning_source SET observation=observation+1 WHERE (receipt,slot)="
            "(SELECT receipt,slot FROM ci_extended_deferred_v1 WHERE ordinal=1);");
        assert(r2_ci_extended_progress_cache_read_tx(s.work,t.version,&cached)==0 &&
            r2_ci_extended_progress_tx(s.work,t.id,t.version,&sel.review,&readback)==-1);
        sql(s.work,"ROLLBACK;");
        sql(s.work,"BEGIN; UPDATE ci_extended_progress_cache_v1 SET proof=zeroblob(32);");
        assert(r2_ci_extended_progress_cache_read_tx(s.work,t.version,&cached)==-1 &&
            r2_ci_extended_progress_tx(s.work,t.id,t.version,&sel.review,&readback)==-1);
        sql(s.work,"ROLLBACK;");
        sql(s.work,"BEGIN;");
        assert(r2_ci_extended_progress_cache_read_tx(s.work,t.version,&cached)==1);
        sql(s.work,"ROLLBACK;");
        sql(s.work,"DELETE FROM ci_extended_progress_cache_v1;"
            "CREATE TEMP TRIGGER distort_progress_cache AFTER INSERT ON ci_extended_progress_cache_v1 "
            "BEGIN UPDATE ci_extended_assessment SET note='Unexpected cache edit.' WHERE ordinal=1; END;");
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY &&
            !sel.thread && scalar(s.work,"SELECT deferred FROM ci_extended_progress_rebuild_v1;")==8);
        expect_selection_error(&s,&t,&sel);
        assert(!scalar(s.work,"SELECT count(*) FROM ci_extended_progress_cache_v1;") &&
            scalar(s.work,"SELECT deferred FROM ci_extended_progress_rebuild_v1;")==8 &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_assessment WHERE note='Unexpected cache edit.';"));
        sql(s.work,"DROP TRIGGER temp.distort_progress_cache;");
        prepare(&s,src,&t,&sel,&in);
        r2_ci_reasoning_input_release(&in);
        /* Corrupt an early deferral and its receipt consistently. The
           existing aggregate still counts it; canonical membership must not. */
        sql(s.work,"UPDATE ci_extended_deferred_v1 SET native_id=3000 WHERE ordinal=1;"
            "UPDATE ci_concept_reasoning_source SET native_id=3000 WHERE (receipt,slot)="
            "(SELECT receipt,slot FROM ci_extended_deferred_v1 WHERE ordinal=1);");
        assert(r2_ci_concept_selection_current(b,s.work,s.queue,s.index,&sel)==R2_CI_CONCEPT_REFRESH_RETRY);
        expect_selection_error(&s,&t,&sel);
        sql(s.work,"UPDATE ci_extended_deferred_v1 SET native_id=1 WHERE ordinal=1;"
            "UPDATE ci_concept_reasoning_source SET native_id=1 WHERE (receipt,slot)="
            "(SELECT receipt,slot FROM ci_extended_deferred_v1 WHERE ordinal=1);");
        prepare(&s,src,&t,&sel,&in);
        r2_ci_reasoning_input_release(&in);

        /* A different valid catalog member can pass a membership-only
           check while skipping a real earlier root. Preserve the count
           and the independently recorded slot identity in this probe. */
        R2CIConceptReview clean=sel.review;
        /* Retain the last genuine progress snapshot for the independent
           membership/rank unit probe below. It is never used to authorize
           a selection or a reasoning write. */
        R2CIExtendedProgress rank_probe=sel.extended.progress;
        int64_t old_ref=scalar(s.work,"SELECT ref FROM ci_extended_deferred_v1 WHERE ordinal=12;");
        int native=25;
        char statement[640];
        for(;native<ROOTS;native++) {
            assert(snprintf(statement,sizeof(statement),"SELECT count(*) FROM ci_concept_reasoning_source "
                "WHERE receipt=(SELECT receipt FROM ci_extended_deferred_v1 WHERE ordinal=12) AND native_id=%d;",native)>0);
            if(!scalar(s.work,statement)) break;
        }
        assert(native<ROOTS);
        assert(snprintf(statement,sizeof(statement),"SELECT id FROM ci_ref WHERE owner=2 AND native_id=%d;",native)>0);
        int64_t new_ref=scalar(s.index,statement);
        assert(new_ref>old_ref);
        assert(snprintf(statement,sizeof(statement),"UPDATE ci_extended_deferred_v1 SET ref=%" PRId64 ",native_id=%d WHERE ordinal=12;"
            "UPDATE ci_concept_reasoning_source SET native_id=%d WHERE (receipt,slot)="
            "(SELECT receipt,slot FROM ci_extended_deferred_v1 WHERE ordinal=12);",new_ref,native,native)>0);
        sql(s.work,statement);
        /* A current-era deferral is sealed. Consistent row/receipt
           edits must now fail before the older membership/rank check.
           Do not remove or rewrite the original seal to reach that check. */
        R2CIExtendedAttention corrupted={0};
        assert(r2_ci_extended_attention(s.work,s.index,t.id,t.version,&clean,&corrupted)==-1);
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY);
        expect_selection_error(&s,&t,&sel);
        /* Test the independent canonical prefix checks directly with a
           deliberately invalid aggregate input. This is a fixture-only
           value, not a successful progress read or authenticated selection.
           Every individual root is real and ordered, but one was skipped.
           Membership alone accepts it; rank must reject the same count
           through the larger tail. The sealed owner state stays altered
           and the ordinary selection above must still refuse it. */
        assert(rank_probe.deferred==12 && rank_probe.done==12 &&
            rank_probe.deferred_after==old_ref && rank_probe.traversed_after<new_ref);
        rank_probe.deferred_after=new_ref;
        rank_probe.traversed_after=new_ref;
        for(int lane=R2_CI_ROOT_DEFERRED;lane<=R2_CI_ROOT_ASSESSED;lane++) {
            R2CIExtendedGapCursor checked={0};
            int result=0;
            for(int step=0;step<ROOTS && result==0;step++)
                result=r2_ci_extended_root_verify_step(s.work,s.index,&rank_probe,&clean.inventory,lane,&checked);
            assert(result==1 && checked.checked==12 && checked.observed==12);
        }
        int rank=0;
        for(int step=0;step<ROOTS && rank==0;step++)
            rank=r2_ci_extended_rank_verify_step(s.work,s.index,&rank_probe,&clean.inventory);
        assert(rank==-1);
        puts("Immutable deferral refused altered receipt; independent membership accepted real roots and rank refused skipped root.");
        assert(snprintf(statement,sizeof(statement),"UPDATE ci_extended_deferred_v1 SET ref=%" PRId64 ",native_id=23 WHERE ordinal=12;"
            "UPDATE ci_concept_reasoning_source SET native_id=23 WHERE (receipt,slot)="
            "(SELECT receipt,slot FROM ci_extended_deferred_v1 WHERE ordinal=12);",old_ref)>0);
        sql(s.work,statement);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==25);
        r2_ci_reasoning_input_release(&in);

        /* An older assessment lies outside the existing tail checks. */
        sql(s.work,"UPDATE ci_extended_assessment SET native_id=3000 WHERE ordinal=1;");
        assert(r2_ci_concept_selection_current(b,s.work,s.queue,s.index,&sel)==R2_CI_CONCEPT_REFRESH_RETRY);
        expect_selection_error(&s,&t,&sel);
        sql(s.work,"UPDATE ci_extended_assessment SET native_id=2 WHERE ordinal=1;");
        prepare(&s,src,&t,&sel,&in);
        r2_ci_reasoning_input_release(&in);

        /* Same-count replacement with recursive triggers disabled must
           invalidate the old cursor, not masquerade as an append. */
        sql(s.work,"PRAGMA recursive_triggers=OFF; INSERT OR REPLACE INTO ci_extended_assessment "
            "SELECT thread,start_version,ordinal,ref,receipt,slot,version,generation,3000,observation,revision,digest,kind,note,prior,chain "
            "FROM ci_extended_assessment WHERE ordinal=1;");
        expect_selection_error(&s,&t,&sel);
        sql(s.work,"UPDATE ci_extended_assessment SET native_id=2 WHERE ordinal=1;");
        prepare(&s,src,&t,&sel,&in);
        assert(!parse(&in,defer,&d));
        sql(s.work,"CREATE TEMP TRIGGER distort_old_assessment AFTER INSERT ON ci_extended_deferred_v1 "
            "BEGIN UPDATE ci_extended_assessment SET native_id=3000 WHERE ordinal=1; END;");
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_assessment WHERE ordinal=1 AND native_id=2;")==1 &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;")==12);
        sql(s.work,"DROP TRIGGER temp.distort_old_assessment;");
        sql(s.work,"CREATE TEMP TRIGGER distort_old_note AFTER INSERT ON ci_extended_deferred_v1 "
            "BEGIN UPDATE ci_extended_assessment SET note='Unexpected earlier rationale.' WHERE ordinal=1; END;");
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_assessment WHERE note='Unexpected earlier rationale.';") &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;")==12);
        sql(s.work,"DROP TRIGGER temp.distort_old_note;");
        for(size_t slot=1;slot<=d.considered_count;slot++) {
            char trigger[384];
            int n=snprintf(trigger,sizeof(trigger),"CREATE TEMP TRIGGER distort_input_slot AFTER INSERT ON ci_concept_reasoning_source "
                "WHEN new.slot=%zu BEGIN UPDATE ci_concept_reasoning_source SET observation=observation+1 "
                "WHERE receipt=new.receipt AND slot=new.slot; END;",slot);
            assert(n>0 && (size_t)n<sizeof(trigger));sql(s.work,trigger);
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
                scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;")==12 &&
                r2_ci_thread_load(s.work,t.id,&saved)==1 && saved.version==t.version);
            sql(s.work,"DROP TRIGGER temp.distort_input_slot;");
        }
        sql(s.work,"CREATE TEMP TRIGGER distort_reasoning_note AFTER INSERT ON ci_concept_reasoning "
            "BEGIN UPDATE ci_concept_reasoning SET note='Different inference note.' WHERE id=new.id; END;");
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
            !scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning WHERE note='Different inference note.';") &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;")==12);
        sql(s.work,"DROP TRIGGER temp.distort_reasoning_note;");
        r2_ci_reasoning_input_release(&in);

        sql(s.work,"DELETE FROM ci_extended_root_cursor_v1;"
            "CREATE TEMP TRIGGER distort_root_cursor AFTER INSERT ON ci_extended_root_cursor_v1 "
            "BEGIN UPDATE ci_extended_assessment SET note='Unexpected historical edit.' WHERE ordinal=1; END;");
        expect_selection_error(&s,&t,&sel);
        assert(!scalar(s.work,"SELECT count(*) FROM ci_extended_root_cursor_v1;") &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_assessment WHERE note='Unexpected historical edit.';")==0);
        sql(s.work,"DROP TRIGGER temp.distort_root_cursor;");
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==25 && sel.root_cursor[0].checked==12 && sel.root_cursor[1].checked==12);
        r2_ci_reasoning_input_release(&in);
        sql(s.work,"UPDATE ci_extended_root_cursor_v1 SET checked=1 WHERE lane=2;");
        expect_selection_error(&s,&t,&sel);
        sql(s.work,"UPDATE ci_extended_root_cursor_v1 SET checked=12 WHERE lane=2;");
        sql(s.work,"DELETE FROM ci_extended_rank_cursor_v1;"
            "CREATE TEMP TRIGGER distort_rank_cursor AFTER INSERT ON ci_extended_rank_cursor_v1 "
            "BEGIN UPDATE ci_extended_assessment SET note='Unexpected rank edit.' WHERE ordinal=1; END;");
        expect_selection_error(&s,&t,&sel);
        assert(!scalar(s.work,"SELECT count(*) FROM ci_extended_rank_cursor_v1;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_assessment WHERE note='Unexpected rank edit.';"));
        sql(s.work,"DROP TRIGGER temp.distort_rank_cursor;");
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY &&
            scalar(s.work,"SELECT roots FROM ci_extended_rank_cursor_v1;")<=R2_CI_INVENTORY_PAGE_MAX);
        r2_ci_scheduler_close(&s);
        assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
        b=&s.recurrent.maintenance;
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==25 &&
            scalar(s.work,"SELECT roots FROM ci_extended_rank_cursor_v1;")==24);
        r2_ci_reasoning_input_release(&in);
        sql(s.index,"INSERT INTO ci_extended_audit_epoch(scope,serial) VALUES(0,1) "
            "ON CONFLICT(scope) DO UPDATE SET serial=serial+1;");
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY &&
            scalar(s.work,"SELECT checked FROM ci_extended_root_cursor_v1 WHERE lane=1;")==8);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==25 && sel.root_cursor[0].checked==12 && sel.root_cursor[1].checked==12);
        r2_ci_reasoning_input_release(&in);
        /* Ordinary current-schema restart must not replace triggers.
           A missing or obsolete same-name revision trigger is different:
           migration must restore its actual body and invalidate old
           schema-scoped proofs once, then subsequent opens stay stable. */
        int64_t schema_before=scalar(s.index,"PRAGMA main.schema_version;");
        r2_ci_scheduler_close(&s);
        assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
        assert(scalar(s.index,"PRAGMA main.schema_version;")==schema_before);
        sql(s.index,"DROP TRIGGER main.ci_hist_epoch_v3_revision_update;"
            "CREATE TRIGGER main.ci_hist_epoch_v3_revision_update AFTER UPDATE ON ci_source_revision BEGIN SELECT 1; END;"
            "DROP TRIGGER main.ci_inventory_revision_update_v2;");
        int64_t incomplete_schema=scalar(s.index,"PRAGMA main.schema_version;");
        r2_ci_scheduler_close(&s);
        assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
        int64_t repaired_schema=scalar(s.index,"PRAGMA main.schema_version;");
        assert(repaired_schema>incomplete_schema &&
            scalar(s.index,"SELECT count(*) FROM main.sqlite_schema WHERE type='trigger' AND tbl_name='ci_source_revision' "
                "AND name IN('ci_hist_epoch_v2_revision_insert','ci_hist_epoch_v2_revision_delete','ci_hist_epoch_v3_revision_update',"
                "'ci_inventory_revision_insert','ci_inventory_revision_delete','ci_inventory_revision_update_v2') "
                "AND instr(sql,'ci_revision_epoch_pending')>0;")==6);
        int64_t serial=scalar(s.index,"SELECT serial FROM ci_history_epoch WHERE id=1;");
        sql(s.index,"BEGIN; UPDATE ci_source_revision SET observation=observation+1 WHERE owner=2 AND native_id=1;");
        assert(sqlite3_changes(s.index)==1 && scalar(s.index,"SELECT serial FROM ci_history_epoch WHERE id=1;")==serial);
        sql(s.index,"UPDATE ci_source_revision SET observation=observation+1,revision=revision+1 WHERE owner=2 AND native_id=1;");
        assert(sqlite3_changes(s.index)==1 && scalar(s.index,"SELECT serial FROM ci_history_epoch WHERE id=1;")==serial+2);
        sql(s.index,"ROLLBACK;");
        assert(scalar(s.index,"SELECT serial FROM ci_history_epoch WHERE id=1;")==serial);
        r2_ci_scheduler_close(&s);
        assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
        assert(scalar(s.index,"PRAGMA main.schema_version;")==repaired_schema);
        puts("Missing and obsolete revision triggers migrated; current restart kept schema identity and actual revision mutation advanced both epochs.");
        r2_ci_scheduler_close(&s);assert(!sqlite3_close(src));
        unlink(work);unlink(queue);unlink(index);rmdir(dir);
        puts("Canonical assessed and deferred prefixes survived restart and rejected historical identity changes.");
        return 0;
    }
    if(eligible==8) {
        for(int i=1;i<=2;i++) {
            prepare(&s,src,&t,&sel,&in);
            assert(in.extended.next.key.id==i && !parse(&in,assessment,&d));
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
            t=saved;r2_ci_reasoning_input_release(&in);
        }
        for(int i=0;i<12;i++) {
            if(i==1) {
                sql(s.work,"CREATE TEMP TRIGGER distort_old_gap AFTER INSERT ON ci_extended_gap "
                    "BEGIN UPDATE ci_extended_gap SET native_id=3000 WHERE ordinal=1; END;");
                assert(prepare_result(&s,src,&t,&sel,&in)==-1 &&
                    scalar(s.work,"SELECT count(*) FROM ci_extended_gap WHERE native_id=3;")==1 &&
                    scalar(s.work,"SELECT count(*) FROM ci_extended_gap;")==1);
                sql(s.work,"DROP TRIGGER temp.distort_old_gap;");
            }
            assert(prepare_result(&s,src,&t,&sel,&in)==R2_CI_REASON_GAP_COMMITTED);
            assert(scalar(s.work,"SELECT count(*) FROM ci_extended_gap;")==i+1);
            compare_cold_progress(&s,&t,&sel.review);
            if(i) assert(scalar(s.work,"SELECT checked FROM ci_extended_gap_cursor_v1;")==i);
        }
        /* Every checked append after the first page should finish on its
           first visit, even when there are more than eight total rows. */
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==15 && sel.gap_cursor.checked==12);
        r2_ci_reasoning_input_release(&in);

        sql(s.work,"DELETE FROM ci_extended_gap_cursor_v1;");
        sql(s.work,"CREATE TEMP TRIGGER distort_gap_cursor AFTER INSERT ON ci_extended_gap_cursor_v1 "
            "BEGIN UPDATE ci_extended_gap SET native_id=3000 WHERE ordinal=1; END;");
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_ERROR &&
            !sel.thread && !scalar(s.work,"SELECT count(*) FROM ci_extended_gap_cursor_v1;") &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_gap WHERE native_id=3;")==1);
        sql(s.work,"DROP TRIGGER temp.distort_gap_cursor;");
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY &&
            !sel.thread && scalar(s.work,"SELECT checked FROM ci_extended_gap_cursor_v1;")==8);
        r2_ci_scheduler_close(&s);
        assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
        b=&s.recurrent.maintenance;
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==15 && sel.gap_cursor.checked==12);
        r2_ci_reasoning_input_release(&in);

        sql(s.work,"UPDATE ci_extended_gap SET native_id=3000 WHERE ordinal=1;");
        assert(r2_ci_concept_selection_current(b,s.work,s.queue,s.index,&sel)==R2_CI_CONCEPT_REFRESH_RETRY);
        expect_selection_error(&s,&t,&sel);
        assert(scalar(s.work,"SELECT checked FROM ci_extended_gap_cursor_v1;")==12);
        sql(s.work,"UPDATE ci_extended_gap SET native_id=3 WHERE ordinal=1;");
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY &&
            !sel.thread && scalar(s.work,"SELECT gaps FROM ci_extended_progress_rebuild_v1;")==8);
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY &&
            !sel.thread && scalar(s.work,"SELECT checked FROM ci_extended_gap_cursor_v1;")==8);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==15 && sel.gap_cursor.checked==12);
        r2_ci_reasoning_input_release(&in);

        sql(s.work,"PRAGMA recursive_triggers=OFF; INSERT OR REPLACE INTO ci_extended_gap "
            "SELECT thread,fence,review,ref,ordinal,version,generation,3000,reason,owner_observation,"
            "owner_generation,observation,revision,digest FROM ci_extended_gap WHERE ordinal=1;");
        expect_selection_error(&s,&t,&sel);
        assert(scalar(s.work,"SELECT count(*) FROM ci_extended_gap;")==12);
        sql(s.work,"UPDATE ci_extended_gap SET native_id=3 WHERE ordinal=1;");
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY);
        prepare(&s,src,&t,&sel,&in);
        r2_ci_reasoning_input_release(&in);

        sql(s.work,"UPDATE ci_extended_gap_cursor_v1 SET checked=1;");
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_ERROR);
        sql(s.work,"UPDATE ci_extended_gap_cursor_v1 SET checked=12;");
        /* Isolate invalidation by the canonical identity epoch while
           leaving the catalog contents and review digest identical. */
        sql(s.index,"INSERT INTO ci_extended_audit_epoch(scope,serial) VALUES(0,1) "
            "ON CONFLICT(scope) DO UPDATE SET serial=serial+1;");
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY &&
            !sel.thread && scalar(s.work,"SELECT checked FROM ci_extended_gap_cursor_v1;")==8);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==15 && sel.gap_cursor.checked==12 &&
            !in.extended_retry_available && !in.extended_synthesis_available);
        int64_t gap_epoch=sel.gap_cursor.epoch;
        assert(!parse(&in,assessment,&d));
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        t=saved;compare_cold_progress(&s,&t,&sel.review);
        r2_ci_reasoning_input_release(&in);
        /* One visit, not a hidden multi-page loop. An unrelated
           assessment must preserve all twelve checked gap members. */
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_PROGRESS &&
            sel.gap_cursor.checked==12 && sel.gap_cursor.epoch==gap_epoch);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==16);
        const char *defer_after_gap="{\"wait\":false,\"note\":\"Consider later.\",\"classification\":null,"
            "\"extended_review\":{\"slot\":1,\"kind\":\"defer\",\"note\":\"Preserve uncertainty.\"}}";
        assert(!parse(&in,defer_after_gap,&d));
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        t=saved;compare_cold_progress(&s,&t,&sel.review);
        r2_ci_reasoning_input_release(&in);
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_PROGRESS &&
            sel.gap_cursor.checked==12 && sel.gap_cursor.epoch==gap_epoch);
        /* A gap observation change still invalidates selection even
           though it does not change the canonical identity. */
        sql(s.work,"UPDATE ci_extended_gap SET reason=CASE reason WHEN 7 THEN 8 ELSE 7 END WHERE ordinal=1;");
        assert(r2_ci_concept_selection_current(b,s.work,s.queue,s.index,&sel)==R2_CI_CONCEPT_REFRESH_RETRY);
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY &&
            !sel.thread && scalar(s.work,"SELECT gaps FROM ci_extended_progress_rebuild_v1;")==8);
        assert(r2_ci_concept_selection_begin(b,s.work,s.queue,s.index,t.id,t.version,&sel)==R2_CI_CONCEPT_REFRESH_RETRY &&
            scalar(s.work,"SELECT checked FROM ci_extended_gap_cursor_v1;")==8);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==17 && sel.gap_cursor.checked==12 && sel.gap_cursor.epoch>gap_epoch);
        r2_ci_reasoning_input_release(&in);
        r2_ci_scheduler_close(&s);assert(!sqlite3_close(src));
        unlink(work);unlink(queue);unlink(index);rmdir(dir);
        puts("Canonical historical gap prefix survived restart and rejected changed membership.");
        return 0;
    }
    if(eligible==3) {
        const char *defer="{\"wait\":false,\"note\":\"Leave this root open.\",\"classification\":null,"
            "\"extended_review\":{\"slot\":1,\"kind\":\"defer\",\"note\":\"I choose to consider later roots before interpreting this.\"}}";
        int native_writes=sqlite3_total_changes(src);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==1 && in.extended_slot==1 && !in.extended.progress.deferred);
        /* Foreground yield and invalid/omitted JSON do not advance either ledger. */
        R2CIReasoningInput yielded={0};
        assert(r2_ci_reasoning_input(b,s.work,s.queue,s.index,&sel,reader,src,fixture_yield,NULL,&yielded)==R2_CI_REASON_YIELDED &&
            !yielded.json && !yielded.count);
        R2CIReasoningDecision rejected={0};
        assert(parse(&in,"{\"wait\":false,\"note\":\"Invalid choice.\",\"classification\":null,"
            "\"extended_review\":{\"slot\":2,\"kind\":\"defer\",\"note\":\"Wrong root.\"}}",&rejected)<0);
        R2CIReasoningInput crowded=in;
        struct json_object *root=json_object_new_object(),*omitted=NULL;
        char padding[R2_CI_REASON_JSON_BYTES-90];
        memset(padding,'x',sizeof(padding)-1);padding[sizeof(padding)-1]=0;
        assert(root && !r2_ci_reasoning_json_add(root,"prior_context",json_object_new_string(padding)));
        assert(!r2_ci_reasoning_extended_json(root,&crowded) && !crowded.extended_slot &&
            !json_object_object_get_ex(root,"extended_semantic_review",&omitted) && parse(&crowded,defer,&rejected)<0);
        json_object_put(root);
        assert(!scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_gap;"));
        assert(!parse(&in,defer,&d) && d.extended_deferred_slot==1 && !d.extended_slot && !d.extended_assessment.kind);
        int64_t reasoning=scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;");
        sql(s.work,"CREATE TEMP TRIGGER fail_deferral BEFORE INSERT ON ci_extended_deferred_v1 BEGIN SELECT RAISE(ABORT,'fixture'); END;");
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR);
        assert(!scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;") &&
            scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;")==reasoning &&
            r2_ci_thread_load(s.work,t.id,&saved)==1 && saved.version==t.version);
        sql(s.work,"DROP TRIGGER temp.fail_deferral;");
        sql(s.work,"CREATE TEMP TRIGGER distort_deferral_seal AFTER INSERT ON ci_extended_deferral_seal_v1 "
            "BEGIN UPDATE ci_extended_deferred_v1 SET note='Changed at seal insertion.' WHERE receipt=new.receipt; END;");
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_deferral_seal_v1;") &&
            scalar(s.work,"SELECT count(*) FROM ci_concept_reasoning;")==reasoning &&
            r2_ci_thread_load(s.work,t.id,&saved)==1 && saved.version==t.version);
        sql(s.work,"DROP TRIGGER temp.distort_deferral_seal;");
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        assert(scalar(s.work,"SELECT count(*) FROM ci_extended_deferral_seal_v1;")==1);
        assert((sqlite3_exec(s.work,"UPDATE ci_extended_deferral_seal_v1 SET seal=seal;",NULL,NULL,NULL)&255)==SQLITE_CONSTRAINT);
        assert((sqlite3_exec(s.work,"DELETE FROM ci_extended_deferral_seal_v1;",NULL,NULL,NULL)&255)==SQLITE_CONSTRAINT);
        assert((sqlite3_exec(s.work,"INSERT OR REPLACE INTO ci_extended_deferral_seal_v1 "
            "SELECT * FROM ci_extended_deferral_seal_v1;",NULL,NULL,NULL)&255)==SQLITE_CONSTRAINT);
        assert(scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1 d JOIN ci_concept_reasoning_source x "
            "ON d.receipt=x.receipt AND d.slot=x.slot AND d.generation=x.generation AND d.native_id=x.native_id "
            "AND d.observation=x.observation AND d.revision=x.revision AND d.digest=x.digest WHERE d.native_id=1;")==1 &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_gap;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_session;"));
        t=saved;r2_ci_reasoning_input_release(&in);
        r2_ci_scheduler_close(&s);
        assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
        b=&s.recurrent.maintenance;
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==2 && in.extended.progress.deferred==1 &&
            !in.extended.progress.gaps && !in.extended.progress.done &&
            strstr(in.json,"\"deferred_roots\":1") && strstr(in.json,"\"explicitly_assessed\":0"));
        assert(!parse(&in,assessment,&d));
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        t=saved;r2_ci_reasoning_input_release(&in);
        const char *gap_changes[]={
            "native_id=native_id+1000", "reason=8", "owner_generation=zeroblob(16)", "digest=zeroblob(32)"
        };
        for(size_t i=0;i<sizeof(gap_changes)/sizeof(gap_changes[0]);i++) {
            char trigger[512];
            int n=snprintf(trigger,sizeof(trigger),"CREATE TEMP TRIGGER distort_gap_provenance AFTER INSERT ON ci_extended_gap "
                "BEGIN UPDATE ci_extended_gap SET %s WHERE thread=new.thread AND fence=new.fence "
                "AND review=new.review AND ref=new.ref; END;",gap_changes[i]);
            assert(n>0 && (size_t)n<sizeof(trigger));
            sql(s.work,trigger);
            assert(prepare_result(&s,src,&t,&sel,&in)==-1 &&
                !scalar(s.work,"SELECT count(*) FROM ci_extended_gap;") &&
                r2_ci_thread_load(s.work,t.id,&saved)==1 && saved.version==t.version);
            sql(s.work,"DROP TRIGGER temp.distort_gap_provenance;");
        }
        assert(prepare_result(&s,src,&t,&sel,&in)==R2_CI_REASON_GAP_COMMITTED &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_gap WHERE native_id=3 AND reason=7;")==1);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==4 && in.extended.progress.deferred==1 &&
            in.extended.progress.gaps==1 && in.extended.progress.done==1);
        assert(!parse(&in,defer,&d));
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        t=saved;r2_ci_reasoning_input_release(&in);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==5 && in.extended.progress.deferred==2);
        assert(!parse(&in,defer,&d));
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        t=saved;r2_ci_reasoning_input_release(&in);
        for(int native=6;native<=ROOTS;native++) {
            prepare(&s,src,&t,&sel,&in);
            assert(in.extended.next.key.id==native && in.extended_slot==1 &&
                in.extended.progress.deferred==3 && in.extended.progress.gaps==1 &&
                in.extended.progress.done==native-5);
            assert(!parse(&in,assessment,&d));
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
            t=saved;r2_ci_reasoning_input_release(&in);
        }
        prepare(&s,src,&t,&sel,&in);
        R2CIExtendedAudit incomplete={0};
        assert(!in.extended.next.ref && in.extended.progress.deferred==3 &&
            in.extended.progress.gaps==1 && in.extended.progress.done==ROOTS-4 &&
            !in.extended_synthesis_available && !in.extended_adopt_allowed && !in.extended_retry_available &&
            !in.adopt_allowed && !in.cumulative_adopt_allowed && parse(&in,synthesis,&d)<0 &&
            r2_ci_extended_audit_begin(b,s.work,s.queue,s.index,t.id,t.version,&incomplete)==R2_CI_EXT_AUDIT_INCOMPLETE);
        assert(scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;")==3 &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;")==ROOTS-4 &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_gap;")==1 &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_synthesis;") &&
            !scalar(s.work,"SELECT count(*) FROM ci_extended_decision_v1;") &&
            !scalar(s.index,"SELECT count(*) FROM ci_knowledge_result;") &&
            sqlite3_total_changes(src)==native_writes);
        r2_ci_reasoning_input_release(&in);
        /* A damaged older receipt must invalidate the deferred count even
           when the latest deferral and its source remain untouched. */
        sql(s.work,"BEGIN; UPDATE ci_concept_reasoning_source SET observation=observation+1 "
            "WHERE (receipt,slot)=(SELECT receipt,slot FROM ci_extended_deferred_v1 WHERE ordinal=1);");
        R2CIExtendedProgress damaged={0};
        assert(r2_ci_extended_progress_tx(s.work,t.id,t.version,&sel.review,&damaged)==-1);
        sql(s.work,"ROLLBACK;");
        /* Swap the first two ordinals, retaining the count, all receipts,
           and the exact final row. The predecessor order must still fail. */
        sql(s.work,"BEGIN; UPDATE ci_extended_deferred_v1 SET ordinal=4 WHERE ordinal=1;"
            "UPDATE ci_extended_deferred_v1 SET ordinal=1 WHERE ordinal=2;"
            "UPDATE ci_extended_deferred_v1 SET ordinal=2 WHERE ordinal=4;");
        assert(r2_ci_extended_progress_tx(s.work,t.id,t.version,&sel.review,&damaged)==-1);
        sql(s.work,"ROLLBACK;");
        sql(s.work,"BEGIN;");
        assert(r2_ci_extended_progress_tx(s.work,t.id,t.version,&sel.review,&damaged)==1 &&
            damaged.deferred==3);
        sql(s.work,"ROLLBACK;");
        /* A root cannot count twice across disposition ledgers, even
           when its corrupted ref remains in the correct ordinal range. */
        sql(s.work,"BEGIN; UPDATE ci_extended_deferred_v1 SET ref="
            "(SELECT ref FROM ci_extended_assessment WHERE native_id=2) WHERE ordinal=1;");
        assert(r2_ci_extended_progress_tx(s.work,t.id,t.version,&sel.review,&damaged)==-1);
        sql(s.work,"ROLLBACK;");
        sql(s.work,"BEGIN; UPDATE ci_extended_deferred_v1 SET ref="
            "(SELECT ref FROM ci_extended_gap WHERE native_id=3) WHERE ordinal=1;");
        assert(r2_ci_extended_progress_tx(s.work,t.id,t.version,&sel.review,&damaged)==-1);
        sql(s.work,"ROLLBACK;");
        /* The observational ledger has no reasoning receipt, and may
           contain consecutive gaps at the same checkpoint. It still
           must not reuse an assessed or deferred native identity. */
        sql(s.work,"BEGIN; UPDATE ci_extended_gap SET native_id=2 WHERE native_id=3;");
        assert(r2_ci_extended_progress_tx(s.work,t.id,t.version,&sel.review,&damaged)==-1);
        sql(s.work,"ROLLBACK;");
        sql(s.work,"BEGIN; UPDATE ci_extended_gap SET native_id=1 WHERE native_id=3;");
        assert(r2_ci_extended_progress_tx(s.work,t.id,t.version,&sel.review,&damaged)==-1);
        sql(s.work,"ROLLBACK;");
        sql(s.work,"BEGIN; UPDATE ci_extended_gap SET ordinal=2;");
        assert(r2_ci_extended_progress_tx(s.work,t.id,t.version,&sel.review,&damaged)==-1);
        sql(s.work,"ROLLBACK;");
        sql(s.work,"BEGIN;");
        assert(r2_ci_extended_progress_tx(s.work,t.id,t.version,&sel.review,&damaged)==1 &&
            damaged.gaps==1 && damaged.deferred==3);
        sql(s.work,"ROLLBACK;");
        /* A genuinely changed observation creates a new review basis.
           Historical deferrals are retained, not turned into assessments. */
        sql(src,"UPDATE r2_log_pending_conversations SET user_text='corrected report' WHERE event_id=1;");
        R2EvidenceKey changed={g,R2_EVIDENCE_LIFE_LOG,1};
        R2CIRevision fresh={0};R2EvidenceScopedPage page={0};
        assert(!r2_ci_revision_refresh(s.index,&changed,reader,src,&fresh,&page));
        r2_evidence_scoped_release(&page);
        v=catalog(s.index,candidate);
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==1 && !in.extended.progress.deferred &&
            !in.extended.progress.gaps && !in.extended.progress.done &&
            scalar(s.work,"SELECT count(*) FROM ci_extended_deferred_v1;")==3);
        r2_ci_reasoning_input_release(&in);
        r2_ci_scheduler_close(&s);assert(!sqlite3_close(src));
        unlink(work);unlink(queue);unlink(index);rmdir(dir);
        puts("Native explicit deferral, later-root fairness and revised-basis fixture passed.");
        return 0;
    }
    int64_t start=0,prior_ref=0;
    for(int i=0;i<ROOTS;i++) {
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended_slot==1 && in.extended.progress.done==i && in.extended.next.ref>prior_ref &&
            in.count<=R2_CI_REASON_INPUT_MAX && in.extended.progress.session.total==ROOTS &&
            !in.extended_synthesis_available && !in.adopt_allowed && !in.cumulative_adopt_allowed);
        if(!i) start=in.extended.progress.session.start;
        assert(in.extended.progress.session.start==start);
        prior_ref=in.extended.next.ref;
        assert(!parse(&in,assessment,&d));
        if(!i) {
            R2CIReasoningDecision wrong=d;wrong.extended.next.ref++;
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&wrong,reader,src,&saved)==R2_CI_CONCEPT_RETRY);
            sql(s.work,"CREATE TEMP TRIGGER fail_extended BEFORE INSERT ON ci_extended_assessment BEGIN SELECT RAISE(ABORT,'fixture'); END;");
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR);
            assert(!scalar(s.work,"SELECT count(*) FROM ci_extended_session;") &&
                !scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;"));
            sql(s.work,"DROP TRIGGER temp.fail_extended;");
        }
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        t=saved;r2_ci_reasoning_input_release(&in);
        if(i==24) {
            r2_ci_scheduler_close(&s);
            assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
            b=&s.recurrent.maintenance;
        }
    }
    assert(scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;")==ROOTS);
    assert(scalar(s.work,"SELECT count(DISTINCT native_id) FROM ci_extended_assessment;")==ROOTS);
    assert(scalar(s.index,"SELECT count(*) FROM ci_candidate_evidence;")==36);
    for(int i=0;i<PAGES;i++) {
        prepare(&s,src,&t,&sel,&in);
        assert(!in.extended_slot && in.extended.progress.done==ROOTS && in.extended_synthesis_available &&
            in.extended_synthesis.last.through==i*2 && in.extended_synthesis.count==(size_t)(i==PAGES-1?1:2) && in.count==1);
        assert(parse(&in,assessment,&d)<0);
        assert(!parse(&in,synthesis,&d));
        if(i==0) {
            /* An available page in a copied plan is not authorization
               after the final serializer omits it for budget reasons. */
            R2CIReasoningInput crowded=in;
            struct json_object *root=json_object_new_object(),*omitted=NULL;
            char padding[R2_CI_REASON_JSON_BYTES-90];
            memset(padding,'x',sizeof(padding)-1);padding[sizeof(padding)-1]=0;
            assert(root && !r2_ci_reasoning_json_add(root,"prior_context",json_object_new_string(padding)));
            R2CIReasoningDecision rejected={0};
            int64_t before=scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;");
            assert(!r2_ci_reasoning_extended_json(root,&crowded) &&
                !crowded.extended_synthesis_available && !crowded.extended_adopt_allowed &&
                !json_object_object_get_ex(root,"extended_semantic_review",&omitted) &&
                parse(&crowded,synthesis,&rejected)<0);
            assert(scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;")==before &&
                !scalar(s.work,"SELECT count(*) FROM ci_extended_synthesis;") &&
                !scalar(s.work,"SELECT count(*) FROM ci_extended_gap;"));
            json_object_put(root);
            sql(s.work,"UPDATE ci_extended_assessment SET note='changed rationale' WHERE ordinal=1;");
            assert(r2_ci_reasoning_input_current(b,s.work,s.queue,s.index,&sel,&in,reader,src)==-1);
            sql(s.work,"UPDATE ci_extended_assessment SET note='Scoped interpretation of the supplied preference.' WHERE ordinal=1;");
            R2CIReasoningDecision wrong=d;wrong.extended_synthesis.page[0].chain[0]^=1;
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&wrong,reader,src,&saved)==R2_CI_CONCEPT_RETRY);
            sql(s.work,"CREATE TEMP TRIGGER fail_extended_synth BEFORE INSERT ON ci_extended_synthesis BEGIN SELECT RAISE(ABORT,'fixture'); END;");
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR);
            assert(!scalar(s.work,"SELECT count(*) FROM ci_extended_synthesis;"));
            sql(s.work,"DROP TRIGGER temp.fail_extended_synth;");
        }
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        t=saved;r2_ci_reasoning_input_release(&in);
    }
    prepare(&s,src,&t,&sel,&in);
    assert(in.extended.progress.done==ROOTS && in.extended_synthesis.last.through==ROOTS &&
        !in.extended_synthesis_available && !in.cumulative_adopt_allowed && !in.adopt_allowed);
    assert(parse(&in,synthesis,&d)<0);
    r2_ci_reasoning_input_release(&in);
    assert(scalar(s.work,"SELECT count(*) FROM ci_extended_synthesis;")==PAGES &&
        !scalar(s.index,"SELECT count(*) FROM ci_knowledge_result;"));
    R2CIExtendedAudit audit={0};
    audit_begin(&s,&t,&audit);
    assert(r2_ci_extended_audit_step(s.work,s.index,&audit)==R2_CI_EXT_AUDIT_PROGRESS &&
        audit.assessed==1);
    sqlite3 *other=NULL;
    assert(sqlite3_open(work,&other)==SQLITE_OK);
    sql(other,"UPDATE ci_extended_assessment SET note='changed older assessment' WHERE ordinal=1;");
    assert(sqlite3_close(other)==SQLITE_OK);
    assert(r2_ci_extended_audit_step(s.work,s.index,&audit)==R2_CI_EXT_AUDIT_STALE);
    audit_begin(&s,&t,&audit);
    assert(audit_run(&s,&audit)==R2_CI_EXT_AUDIT_ERROR && !audit.assessed);
    sql(s.work,"UPDATE ci_extended_assessment SET note='Scoped interpretation of the supplied preference.' WHERE ordinal=1;");

    sql(s.work,"UPDATE ci_concept_reasoning_source SET observation=observation+1 WHERE "
        "(receipt,slot)=(SELECT receipt,slot FROM ci_extended_assessment WHERE ordinal=2);");
    audit_begin(&s,&t,&audit);
    assert(audit_run(&s,&audit)==R2_CI_EXT_AUDIT_ERROR && audit.assessed==1);
    sql(s.work,"UPDATE ci_concept_reasoning_source SET observation=observation-1 WHERE "
        "(receipt,slot)=(SELECT receipt,slot FROM ci_extended_assessment WHERE ordinal=2);");

    sql(s.work,"CREATE TEMP TABLE saved_assessment AS SELECT * FROM ci_extended_assessment WHERE ordinal=3;"
        "DELETE FROM ci_extended_assessment WHERE ordinal=3;");
    audit_begin(&s,&t,&audit);
    assert(audit_run(&s,&audit)==R2_CI_EXT_AUDIT_ERROR && audit.assessed==2);
    sql(s.work,"INSERT INTO ci_extended_assessment SELECT * FROM saved_assessment;DROP TABLE saved_assessment;");

    /* A separate ordinal permutation, with the final tail unchanged. */
    const char *swap_ordinals="BEGIN;UPDATE ci_extended_assessment SET ordinal=1000 WHERE ordinal=3;"
        "UPDATE ci_extended_assessment SET ordinal=3 WHERE ordinal=4;"
        "UPDATE ci_extended_assessment SET ordinal=4 WHERE ordinal=1000;COMMIT;";
    sql(s.work,swap_ordinals);
    audit_begin(&s,&t,&audit);
    assert(audit_run(&s,&audit)==R2_CI_EXT_AUDIT_ERROR && audit.assessed==2);
    sql(s.work,swap_ordinals);
    /* The schema must independently reject a duplicate catalog ref
       and a duplicate native root, even with different ordinals. */
    assert((sqlite3_exec(s.work,"UPDATE ci_extended_assessment SET ref=(SELECT ref FROM ci_extended_assessment WHERE ordinal=2) WHERE ordinal=3;",NULL,NULL,NULL)&255)==SQLITE_CONSTRAINT);
    assert((sqlite3_exec(s.work,"UPDATE ci_extended_assessment SET native_id=(SELECT native_id FROM ci_extended_assessment WHERE ordinal=2) WHERE ordinal=3;",NULL,NULL,NULL)&255)==SQLITE_CONSTRAINT);
    assert(sqlite3_get_autocommit(s.work));
    /* An independent native ID substitution is not the original input slot. */
    sql(s.work,"UPDATE ci_extended_assessment SET native_id=1000 WHERE ordinal=3;");
    audit_begin(&s,&t,&audit);
    assert(audit_run(&s,&audit)==R2_CI_EXT_AUDIT_ERROR && audit.assessed==2);
    sql(s.work,"UPDATE ci_extended_assessment SET native_id=(SELECT x.native_id FROM ci_concept_reasoning_source x "
        "WHERE x.receipt=ci_extended_assessment.receipt AND x.slot=ci_extended_assessment.slot) WHERE ordinal=3;");

    const char *flip_role="UPDATE ci_inventory_source SET roles=CASE WHEN roles&16 THEN roles-16 ELSE roles+16 END "
        "WHERE source=(SELECT subject FROM ci_candidate);";
    sql(s.index,flip_role);
    audit_begin(&s,&t,&audit);
    assert(audit_run(&s,&audit)==R2_CI_EXT_AUDIT_ERROR && !audit.assessed);
    sql(s.index,flip_role);

    sql(s.work,"UPDATE ci_extended_synthesis SET note='changed old synthesis' WHERE through_count=2;");
    audit_begin(&s,&t,&audit);
    assert(audit_run(&s,&audit)==R2_CI_EXT_AUDIT_ERROR && audit.assessed==ROOTS && !audit.page.through);
    sql(s.work,"UPDATE ci_extended_synthesis SET note='Integrate the supplied interpretations without asserting a fact.' WHERE through_count=2;");

    /* Independent predecessor and page-range corruption, not a change
       to the final synthesis or assessment tail. */
    sql(s.work,"UPDATE ci_extended_synthesis SET prior_receipt=(SELECT receipt FROM ci_extended_synthesis WHERE through_count=2) WHERE through_count=6;");
    audit_begin(&s,&t,&audit);
    assert(audit_run(&s,&audit)==R2_CI_EXT_AUDIT_ERROR && audit.assessed==ROOTS && audit.page.through==4);
    sql(s.work,"UPDATE ci_extended_synthesis SET prior_receipt=(SELECT receipt FROM ci_extended_synthesis WHERE through_count=4) WHERE through_count=6;");
    sql(s.work,"UPDATE ci_extended_synthesis SET from_count=3 WHERE through_count=4;");
    audit_begin(&s,&t,&audit);
    assert(audit_run(&s,&audit)==R2_CI_EXT_AUDIT_ERROR && audit.assessed==ROOTS && audit.page.through==2);
    sql(s.work,"UPDATE ci_extended_synthesis SET from_count=2 WHERE through_count=4;");

    audit_begin(&s,&t,&audit);
    assert(audit_run(&s,&audit)==R2_CI_EXT_AUDIT_COMPLETE &&
        audit.assessed==ROOTS && audit.mirrors==1 && audit.page.through==ROOTS);
    sql(s.work,"UPDATE ci_extended_synthesis SET note='changed after completion' WHERE through_count=2;");
    assert(r2_ci_extended_audit_current(s.work,s.index,&audit)==R2_CI_EXT_AUDIT_STALE);
    sql(s.work,"UPDATE ci_extended_synthesis SET note='Integrate the supplied interpretations without asserting a fact.' WHERE through_count=2;");
    audit_begin(&s,&t,&audit);
    assert(r2_ci_extended_audit_step(s.work,s.index,&audit)==R2_CI_EXT_AUDIT_PROGRESS);
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK &&
        !r2_ci_scheduler_enable_reasoning(&s));
    b=&s.recurrent.maintenance;
    audit_begin(&s,&t,&audit);
    assert(!audit.cursor.visited && audit_run(&s,&audit)==R2_CI_EXT_AUDIT_COMPLETE &&
        audit.page.through-audit.page.from==1);

    R2CIExtendedManifestExport export={0};
    assert(!r2_ci_extended_manifest_export_begin(b,s.work,s.queue,s.index,t.id,t.version,&export));
    int advanced=-1;
    assert(r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced)==
        R2_CI_EXT_AUDIT_PROGRESS && advanced);
    assert(scalar(s.work,"SELECT visited FROM ci_extended_audit_cursor;")==1);
    /* Exercise native-key REPLACE with delete triggers disabled. The
       catalog still points to the displaced ID until rollback. */
    int64_t original_identity=0,replaced_identity=0;
    assert(!r2_ci_audit_epoch(s.index,0,&original_identity));
    int64_t foreign_keys=scalar(s.index,"PRAGMA foreign_keys;");
    sql(s.index,"PRAGMA foreign_keys=OFF; PRAGMA recursive_triggers=OFF; BEGIN; "
        "INSERT OR REPLACE INTO ci_ref(generation,owner,native_id) "
        "SELECT generation,owner,native_id FROM ci_ref WHERE id=(SELECT min(source) FROM ci_inventory_source);");
    assert(!r2_ci_audit_epoch(s.index,0,&replaced_identity) && replaced_identity>original_identity);
    sql(s.index,"ROLLBACK;");
    if(foreign_keys) sql(s.index,"PRAGMA foreign_keys=ON;");
    assert(!r2_ci_audit_epoch(s.index,0,&replaced_identity) && replaced_identity==original_identity);
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK &&
        !r2_ci_scheduler_enable_reasoning(&s));
    b=&s.recurrent.maintenance;
    assert(r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced)==
        R2_CI_EXT_AUDIT_PROGRESS && advanced);
    assert(scalar(s.work,"SELECT visited FROM ci_extended_audit_cursor;")==2);
    sql(s.work,"CREATE TEMP TRIGGER fail_audit_cursor BEFORE UPDATE ON ci_extended_audit_cursor "
        "BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced)==
        R2_CI_EXT_AUDIT_ERROR && !advanced && scalar(s.work,"SELECT visited FROM ci_extended_audit_cursor;")==2);
    sql(s.work,"DROP TRIGGER temp.fail_audit_cursor;");
    sql(s.work,"UPDATE ci_extended_audit_cursor SET visited=visited+1;");
    assert(r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced)==
        R2_CI_EXT_AUDIT_ERROR && !advanced);
    sql(s.work,"UPDATE ci_extended_audit_cursor SET visited=visited-1;");
    R2CIRevision same_source={0};R2EvidenceScopedPage same_payload={0};
    assert(!r2_ci_revision_refresh(s.index,&a,reader,src,&same_source,&same_payload));
    r2_evidence_scoped_release(&same_payload);
    assert(r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced)==
        R2_CI_EXT_AUDIT_PROGRESS && advanced);
    assert(scalar(s.work,"SELECT visited FROM ci_extended_audit_cursor;")==3);
    R2CIExtendedAuditResult durable=R2_CI_EXT_AUDIT_PROGRESS;
    for(int unit=0;unit<ROOTS+PAGES+1 && durable==R2_CI_EXT_AUDIT_PROGRESS;unit++)
        durable=r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced);
    assert(durable==R2_CI_EXT_AUDIT_COMPLETE && advanced &&
        scalar(s.work,"SELECT through_count FROM ci_extended_audit_cursor;")==ROOTS);
    assert(r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced)==
        R2_CI_EXT_AUDIT_COMPLETE && !advanced);
    assert(r2_ci_extended_manifest_export_begin(b,s.work,s.queue,s.index,t.id,t.version,&export)==1);
    assert(!strcmp(export.header.predicate,"reported preference") && !strcmp(export.header.scope,"fixture") &&
        export.header.sources==ROOTS+1);
    R2CIExtendedManifestCursor imported={0};
    assert(!r2_ci_extended_manifest_cursor_init(&export.header,&imported));
    int pages=0,sources=0,mirrors=0,frames=0;
    int saw_original_observation=0;
    R2CIExtendedFrame frame={0};
    int next=0;
    unsigned char seal[32],imported_seal[32];
    assert(r2_ci_extended_manifest_seal(&export.header,&imported,seal)<0);
    while((next=r2_ci_extended_manifest_export_next(s.work,s.index,&export,&frame))==1) {
        if(frame.kind==R2_CI_MANIFEST_SOURCE) {
            sources++;
            if(frame.data.source.item.key.owner==R2_EVIDENCE_SENSORY_INDEX) mirrors++;
            if(frame.data.source.item.key.id==1 && frame.data.source.item.key.owner==R2_EVIDENCE_LIFE_LOG) {
                assert(frame.data.source.observed.observation>frame.data.source.assessment.source.observation);
                R2CIExtendedFrame altered=frame;
                altered.data.source.assessment.source.observation--;
                assert(r2_ci_extended_manifest_accept(&export.header,&altered,&imported)<0 && !imported.visited);
                saw_original_observation=1;
            }
        } else {
            pages++;
            if(pages==PAGES) assert(frame.data.synthesis.through-frame.data.synthesis.from==1);
        }
        assert(!r2_ci_extended_manifest_accept(&export.header,&frame,&imported));
        assert(r2_ci_extended_manifest_accept(&export.header,&frame,&imported)<0);
        assert(++frames<=ROOTS+PAGES+1);
    }
    assert(!next && sources==ROOTS+1 && mirrors==1 && pages==PAGES && saw_original_observation &&
        imported.support==ROOTS && imported.later_support==ROOTS-2 && !imported.disputed &&
        r2_ci_extended_manifest_complete(&export.header,&imported) &&
        !memcmp(imported.digest,export.cursor.digest,sizeof(imported.digest)));
    assert(!scalar(s.work,"SELECT count(*) FROM ci_concept_knowledge_intent;"));
    assert(!r2_ci_extended_manifest_seal(&export.header,&export.cursor,seal) &&
        !r2_ci_extended_manifest_seal(&export.header,&imported,imported_seal) &&
        !memcmp(seal,imported_seal,sizeof(seal)));
    /* Exercise the selected-thread entry point, including a reopened workspace
     * in the middle of a synthesis page. Persist no process-local exporter. */
    assert(r2_ci_extended_stage_step(b,s.work,s.queue,s.index,t.id,t.version)==1);
    for(int pos=1;pos<=frames;pos++) {
        if(pos==5) {
            r2_ci_scheduler_close(&s);
            assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK &&
                !r2_ci_scheduler_enable_reasoning(&s));
        }
        assert(r2_ci_extended_stage_step(b,s.work,s.queue,s.index,t.id,t.version)==1);
        assert(scalar(s.work,"SELECT position FROM ci_extended_manifest_v1;")==pos);
    }
    for(int pos=1;pos<=frames;pos++) {
        if(pos==frames/2) {
            r2_ci_scheduler_close(&s);
            assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK &&
                !r2_ci_scheduler_enable_reasoning(&s));
        }
        assert(r2_ci_extended_stage_step(b,s.work,s.queue,s.index,t.id,t.version)==1);
        assert(scalar(s.work,"SELECT position FROM ci_extended_verify_v1;")==pos);
    }
    assert(scalar(s.work,"SELECT verified FROM ci_extended_verify_v1;")==1);
    assert(!r2_ci_extended_stage_step(b,s.work,s.queue,s.index,t.id,t.version));
    R2CIExtendedStage staged={0};
    assert(r2_ci_stage_load(s.work,export.header.digest,&staged)==1 && staged.sealed &&
        !memcmp(staged.seal,seal,32));
    stage_pair_wire_roundtrip(s.work,&staged,frames,b,dir);
    char dest_path[256];
    assert(snprintf(dest_path,sizeof(dest_path),"%s/independent",dir)>0);
    sqlite3 *dest=NULL;
    assert(!sqlite3_open(dest_path,&dest));
    sql(dest,"PRAGMA foreign_keys=ON;");
    assert(!r2_ci_extended_stage_init(dest));
    sql(dest,"CREATE TEMP TRIGGER distort_header AFTER INSERT ON ci_extended_manifest_v1 "
        "BEGIN UPDATE ci_extended_manifest_v1 SET header=zeroblob(length(header)) WHERE id=new.id; END;");
    assert(r2_ci_stage_begin(dest,&staged.header)<0 &&
        !scalar(dest,"SELECT count(*) FROM ci_extended_manifest_v1;") &&
        !scalar(dest,"SELECT count(*) FROM ci_extended_stage_epoch_v1;"));
    sql(dest,"DROP TRIGGER temp.distort_header;");
    assert(!r2_ci_stage_begin(dest,&staged.header));
    int64_t manifest_epoch=0;
    assert(!r2_ci_stage_epoch(dest,staged.header.digest,&manifest_epoch) && manifest_epoch==1);
    assert(!r2_ci_stage_begin(dest,&staged.header) &&
        scalar(dest,"SELECT serial FROM ci_extended_stage_epoch_v1;")==manifest_epoch);
    R2CIExtendedStageReader verifier={0};
    assert(!r2_ci_stage_verify_begin(dest,staged.header.digest,&verifier));
    for(int pos=1;pos<=frames;pos++) {
        assert(r2_ci_stage_read(s.work,staged.header.digest,pos,&frame)==1);
        if(pos==2) {
            assert(r2_ci_stage_append(dest,staged.header.digest,pos+1,&frame)<0);
            sql(dest,"CREATE TRIGGER fail_cursor BEFORE UPDATE ON ci_extended_manifest_v1 "
                "BEGIN SELECT RAISE(ABORT,'injected cursor failure'); END;");
            assert(r2_ci_stage_append(dest,staged.header.digest,pos,&frame)<0 &&
                scalar(dest,"SELECT count(*) FROM ci_extended_frame_v1;")==1);
            sql(dest,"DROP TRIGGER fail_cursor;");
            sql(dest,"CREATE TEMP TRIGGER distort_prior_frame AFTER INSERT ON ci_extended_frame_v1 "
                "BEGIN UPDATE ci_extended_frame_v1 SET payload=zeroblob(length(payload)) WHERE position=1; END;");
            assert(r2_ci_stage_append(dest,staged.header.digest,pos,&frame)<0 &&
                scalar(dest,"SELECT count(*) FROM ci_extended_frame_v1;")==1 &&
                scalar(dest,"SELECT serial FROM ci_extended_stage_epoch_v1;")==4);
            sql(dest,"DROP TRIGGER temp.distort_prior_frame;");
            sql(dest,"CREATE TEMP TRIGGER distort_new_frame AFTER INSERT ON ci_extended_frame_v1 "
                "BEGIN UPDATE ci_extended_frame_v1 SET payload=zeroblob(length(payload)) WHERE position=new.position; END;");
            assert(r2_ci_stage_append(dest,staged.header.digest,pos,&frame)<0 &&
                scalar(dest,"SELECT count(*) FROM ci_extended_frame_v1;")==1 &&
                scalar(dest,"SELECT serial FROM ci_extended_stage_epoch_v1;")==4);
            sql(dest,"DROP TRIGGER temp.distort_new_frame;");
        }
        assert(r2_ci_stage_append(dest,staged.header.digest,pos,&frame)==1);
        assert(scalar(dest,"SELECT serial FROM ci_extended_stage_epoch_v1;")==1+3*(int64_t)pos);
        assert(!r2_ci_stage_append(dest,staged.header.digest,pos,&frame));
        frame.digest[0]^=1;
        assert(r2_ci_stage_append(dest,staged.header.digest,pos,&frame)<0);
    }
    r2_ci_scheduler_close(&s);
    assert(!sqlite3_close(dest) && !sqlite3_open(dest_path,&dest));
    assert(r2_ci_stage_verify_begin(dest,export.header.digest,&verifier)==1);
    for(int pos=1;pos<=frames;pos++) assert(r2_ci_stage_verify_next(dest,&verifier)==1);
    assert(!r2_ci_stage_verify_next(dest,&verifier) && !memcmp(verifier.stage.seal,seal,32));
    sql(dest,"CREATE TEMP TRIGGER distort_verified_frame BEFORE INSERT ON ci_extended_verify_v1 "
        "BEGIN UPDATE ci_extended_frame_v1 SET payload=payload WHERE position=1; END;");
    assert(r2_ci_stage_verify_durable(dest,export.header.digest)<0 &&
        !scalar(dest,"SELECT count(*) FROM ci_extended_verify_v1;") &&
        scalar(dest,"SELECT serial FROM ci_extended_stage_epoch_v1;")==1+3*(int64_t)frames);
    sql(dest,"DROP TRIGGER temp.distort_verified_frame;");
    assert(r2_ci_stage_verify_durable(dest,export.header.digest)==1);
    sql(dest,"CREATE TEMP TRIGGER distort_verify_cursor AFTER UPDATE ON ci_extended_verify_v1 "
        "BEGIN UPDATE ci_extended_verify_v1 SET checksum=zeroblob(32); END;");
    assert(r2_ci_stage_verify_durable(dest,export.header.digest)<0 &&
        scalar(dest,"SELECT position FROM ci_extended_verify_v1;")==1);
    sql(dest,"DROP TRIGGER temp.distort_verify_cursor;");
    for(int pos=2;pos<=frames;pos++) assert(r2_ci_stage_verify_durable(dest,export.header.digest)==1);
    assert(!r2_ci_stage_verify_durable(dest,export.header.digest));
    sql(dest,"PRAGMA recursive_triggers=OFF;"
        "INSERT OR REPLACE INTO ci_extended_manifest_v1 SELECT * FROM ci_extended_manifest_v1;");
    assert(!scalar(dest,"SELECT count(*) FROM ci_extended_verify_v1;"));
    for(int pos=1;pos<=frames;pos++) assert(r2_ci_stage_verify_durable(dest,export.header.digest)==1);
    assert(sqlite3_exec(dest,"UPDATE ci_extended_frame_v1 SET position=1.5 WHERE position=2;",
        NULL,NULL,NULL)==SQLITE_CONSTRAINT);
    /* Simulate a pre-upgrade fractional ordinal, then reinstall its
       additive guard without changing the damaged original frame. */
    sql(dest,"DROP TRIGGER ci_extended_frame_integer_u_v1;"
        "UPDATE ci_extended_frame_v1 SET position=1.5 WHERE position=2;");
    assert(!r2_ci_extended_stage_init(dest) &&
        r2_ci_stage_verify_durable(dest,export.header.digest)==1 &&
        r2_ci_stage_verify_durable(dest,export.header.digest)<0);
    sql(dest,"UPDATE ci_extended_frame_v1 SET position=2 WHERE position=1.5;");
    for(int pos=1;pos<=frames;pos++) assert(r2_ci_stage_verify_durable(dest,export.header.digest)==1);
    sql(dest,"UPDATE ci_extended_frame_v1 SET payload=substr(payload,1,length(payload)-1) WHERE position=2;");
    assert(!scalar(dest,"SELECT count(*) FROM ci_extended_verify_v1;"));
    assert(r2_ci_stage_verify_durable(dest,export.header.digest)==1 &&
        r2_ci_stage_verify_durable(dest,export.header.digest)<0);
    assert(r2_ci_stage_verify_next(dest,&verifier)<0);
    assert(r2_ci_stage_verify_begin(dest,export.header.digest,&verifier)==1 &&
        r2_ci_stage_verify_next(dest,&verifier)==1 && r2_ci_stage_verify_next(dest,&verifier)<0);
    assert(!sqlite3_close(dest) && !unlink(dest_path));
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK &&
        !r2_ci_scheduler_enable_reasoning(&s));
    assert(!scalar(s.work,"SELECT count(*) FROM ci_concept_knowledge_intent;"));
    R2CIConceptReview current={0};
    assert(r2_ci_concept_review(s.index,candidate,&current)==1 &&
        !r2_ci_extended_manifest_eligible(&export.header,&imported,&current));
    assert(r2_ci_extended_manifest_export_begin(b,s.work,s.queue,s.index,t.id,t.version,&export)==1);
    assert(r2_ci_extended_manifest_export_next(s.work,s.index,&export,&frame)==1);
    assert(!r2_ci_revision_refresh(s.index,&a,reader,src,&same_source,&same_payload));
    r2_evidence_scoped_release(&same_payload);
    assert(r2_ci_extended_manifest_export_next(s.work,s.index,&export,&frame)<0);

    prepare(&s,src,&t,&sel,&in);
    assert(!parse(&in,"{\"wait\":false,\"note\":\"Ordinary checkpoint.\",\"classification\":null}",&d));
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    assert(r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced)==
        R2_CI_EXT_AUDIT_COMPLETE && !advanced);
    sql(s.work,"UPDATE ci_concept_reasoning_source SET observation=observation+1 WHERE "
        "(receipt,slot)=(SELECT receipt,slot FROM ci_extended_assessment WHERE ordinal=1);");
    assert(r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced)==
        R2_CI_EXT_AUDIT_ERROR && !advanced);
    sql(s.work,"UPDATE ci_concept_reasoning_source SET observation=observation-1 WHERE "
        "(receipt,slot)=(SELECT receipt,slot FROM ci_extended_assessment WHERE ordinal=1);");
    assert(r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced)==
        R2_CI_EXT_AUDIT_PROGRESS && advanced);
    assert(scalar(s.work,"SELECT visited FROM ci_extended_audit_cursor;")==1);
    sql(s.index,flip_role);
    assert(r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced)==
        R2_CI_EXT_AUDIT_ERROR && !advanced);
    sql(s.index,flip_role);
    assert(r2_ci_extended_audit_durable_step(b,s.work,s.queue,s.index,t.id,t.version,&advanced)==
        R2_CI_EXT_AUDIT_PROGRESS && advanced);
    assert(scalar(s.work,"SELECT visited FROM ci_extended_audit_cursor;")==1);

    /* Model a durable A -> B -> A review transition without relying on
       a source generation change. The previous A session stays historical. */
    sql(s.work,"BEGIN IMMEDIATE;");
    R2CIExtendedSession planned={0};
    assert(r2_ci_extended_session_plan_tx(s.work,t.id,t.version,&review,&planned)==1 &&
        planned.start==start);
    R2CIThread checkpoint=t;
    R2CIConceptReview different=review;
    different.digest[0]^=1;
    assert(!r2_ci_thread_save_tx(s.work,&checkpoint));
    assert(!r2_ci_concept_checkpoint_insert_tx(s.work,&checkpoint,&different));
    assert(!r2_ci_thread_save_tx(s.work,&checkpoint));
    assert(!r2_ci_concept_checkpoint_insert_tx(s.work,&checkpoint,&review));
    assert(r2_ci_extended_session_plan_tx(s.work,t.id,checkpoint.version,&review,&planned)==1 &&
        planned.start==checkpoint.version+1 &&
        scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;")==ROOTS);
    sql(s.work,"ROLLBACK;");
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='corrected preference' WHERE event_id=38;");
    R2EvidenceKey changed={g,R2_EVIDENCE_LIFE_LOG,38};R2CIRevision receipt={0};R2EvidenceScopedPage payload={0};
    assert(!r2_ci_revision_refresh(s.index,&changed,reader,src,&receipt,&payload));r2_evidence_scoped_release(&payload);
    assert(r2_ci_extended_audit_current(s.work,s.index,&audit)==R2_CI_EXT_AUDIT_STALE);
    v=catalog(s.index,candidate);
    prepare(&s,src,&t,&sel,&in);
    assert(in.extended.progress.session.start>start && !in.extended.progress.done && in.extended_slot==1 &&
        scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;")==ROOTS);
    r2_ci_reasoning_input_release(&in);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text=printf('%.*c',4096,'x') WHERE event_id=1;");
    R2EvidenceKey oversized={g,R2_EVIDENCE_LIFE_LOG,1};
    assert(!r2_ci_revision_refresh(s.index,&oversized,reader,src,&receipt,&payload));
    r2_evidence_scoped_release(&payload);
    v=catalog(s.index,candidate);
    sql(s.work,"CREATE TEMP TRIGGER fail_gap BEFORE INSERT ON ci_extended_gap BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(prepare_result(&s,src,&t,&sel,&in)==-1 &&
        !scalar(s.work,"SELECT count(*) FROM ci_extended_gap;"));
    sql(s.work,"DROP TRIGGER temp.fail_gap;");
    sql(s.work,"CREATE TEMP TRIGGER distort_gap AFTER INSERT ON ci_extended_gap "
        "BEGIN UPDATE ci_extended_gap SET ordinal=ordinal+1 WHERE thread=new.thread "
        "AND fence=new.fence AND review=new.review AND ref=new.ref; END;");
    assert(prepare_result(&s,src,&t,&sel,&in)==-1 &&
        !scalar(s.work,"SELECT count(*) FROM ci_extended_gap;") &&
        r2_ci_thread_load(s.work,t.id,&saved)==1 && saved.version==t.version);
    sql(s.work,"DROP TRIGGER temp.distort_gap;");
    assert(prepare_result(&s,src,&t,&sel,&in)==R2_CI_REASON_GAP_COMMITTED && !in.count && !in.json &&
        scalar(s.work,"SELECT count(*) FROM ci_extended_gap WHERE native_id=1 AND reason=7 AND revision>0;")==1 &&
        scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;")==ROOTS);
    assert(r2_ci_thread_load(s.work,t.id,&saved)==1 && t.version==saved.version);
    r2_ci_scheduler_close(&s);
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK &&
        !r2_ci_scheduler_enable_reasoning(&s));
    b=&s.recurrent.maintenance;
    prepare(&s,src,&t,&sel,&in);
    assert(in.extended.next.key.id==2 && in.extended_slot==1 && in.extended.progress.gaps==1 &&
        !in.extended.progress.done && !in.extended_synthesis_available &&
        strstr(in.json,"\"unresolved_roots\":1"));
    assert(!parse(&in,assessment,&d));
    assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
    t=saved;r2_ci_reasoning_input_release(&in);
    for(int done=1;done<ROOTS-1;done++) {
        prepare(&s,src,&t,&sel,&in);
        assert(in.extended.next.key.id==done+2 && in.extended.progress.gaps==1 &&
            in.extended.progress.done==done && in.extended_slot==1);
        assert(!parse(&in,assessment,&d));
        assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_OK);
        t=saved;r2_ci_reasoning_input_release(&in);
    }
    prepare(&s,src,&t,&sel,&in);
    assert(r2_ci_extended_audit_begin(b,s.work,s.queue,s.index,t.id,t.version,&audit)==R2_CI_EXT_AUDIT_INCOMPLETE);
    assert(!in.extended.next.ref && in.extended.progress.gaps==1 && in.extended.progress.done==ROOTS-1 &&
        !in.extended_synthesis_available && !in.adopt_allowed && !in.cumulative_adopt_allowed &&
        parse(&in,synthesis,&d)<0 && scalar(s.work,"SELECT count(*) FROM ci_extended_synthesis;")==PAGES);
    r2_ci_reasoning_input_release(&in);

    sql(src,"UPDATE r2_log_pending_conversations SET user_text='' WHERE event_id=1;");
    assert(!r2_ci_revision_refresh(s.index,&oversized,reader,src,&receipt,&payload));
    r2_evidence_scoped_release(&payload);
    v=catalog(s.index,candidate);
    assert(prepare_result(&s,src,&t,&sel,&in)==R2_CI_REASON_GAP_COMMITTED &&
        scalar(s.work,"SELECT count(*) FROM ci_extended_gap WHERE native_id=1 AND reason=6;")==1);
    sql(src,"UPDATE r2_log_pending_conversations SET user_text='restored preference' WHERE event_id=1;");
    assert(!r2_ci_revision_refresh(s.index,&oversized,reader,src,&receipt,&payload));
    r2_evidence_scoped_release(&payload);
    v=catalog(s.index,candidate);
    prepare(&s,src,&t,&sel,&in);
    assert(in.extended.next.key.id==1 && in.extended_slot==1 && !in.extended.progress.gaps &&
        !in.extended.progress.done && scalar(s.work,"SELECT count(*) FROM ci_extended_gap;")==2 &&
        scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;")==2*ROOTS-1);
    r2_ci_reasoning_input_release(&in);
    sql(src,"DELETE FROM r2_log_pending_conversations WHERE event_id=1;"
        "DELETE FROM r2_log_events WHERE id=1;");
    assert(!r2_ci_revision_refresh(s.index,&oversized,reader,src,&receipt,&payload) &&
        receipt.status==R2_CI_MISSING);
    r2_evidence_scoped_release(&payload);
    v=catalog(s.index,candidate);
    assert(prepare_result(&s,src,&t,&sel,&in)==R2_CI_REASON_GAP_COMMITTED &&
        scalar(s.work,"SELECT count(*) FROM ci_extended_gap WHERE native_id=1 AND reason=1;")==1);
    prepare(&s,src,&t,&sel,&in);
    assert(in.extended.next.key.id==2 && in.extended.progress.gaps==1 && in.extended_slot==1);
    r2_ci_reasoning_input_release(&in);
    r2_ci_scheduler_close(&s);assert(!sqlite3_close(src));
    unlink(work);unlink(queue);unlink(index);rmdir(dir);
    puts("Native extended semantic review fixture passed.");return 0;
}

int main(int argc,char **argv)
{
    if(argc==4 && !strcmp(argv[1],"--seed-compatibility") &&
        strlen(argv[3])==1 && argv[3][0]>='1' && argv[3][0]<='9')
        return seed_compatibility(argv[2],argv[3][0]-'0',0);
    if(argc==4 && !strcmp(argv[1],"--seed-executable") &&
        strlen(argv[3])==1 && argv[3][0]>='3' && argv[3][0]<='4')
        return seed_compatibility(argv[2],argv[3][0]-'0',1);
    if(argc==4 && !strcmp(argv[1],"--seed-installed") &&
        strlen(argv[3])==1 && ((argv[3][0]>='1' && argv[3][0]<='4') || argv[3][0]=='6'))
        return seed_compatibility(argv[2],argv[3][0]-'0',2);
    if(argc!=1) return 2;
    assert(!run(1) && !run(2) && !run(0) && !run(3) && !run(4) && !run(5) && !run(6) && !run(7) && !run(8) && !run(9) && !run(10));
    puts("Verified extended choice, publication, restart and revision-aware recall.");
    return 0;
}
