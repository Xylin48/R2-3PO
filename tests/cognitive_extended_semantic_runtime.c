#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_scheduler_runtime.h"
#include "r2_ci_reasoning_model.h"
#include "r2_ci_extended_manifest.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(!r2_ci_scalar(db,s,&n));return n;}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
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
    assert(r2_ci_concept_selection_begin(b,s->work,s->queue,s->index,t->id,t->version,selection)==R2_CI_CONCEPT_REFRESH_PROGRESS);
    while(selection->result==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_step(b,s->work,s->queue,s->index,selection,reader,src);
        assert(rc==R2_CI_CONCEPT_REFRESH_PROGRESS || rc==R2_CI_CONCEPT_REFRESH_COMPLETE);
    }
    return r2_ci_reasoning_input(b,s->work,s->queue,s->index,selection,reader,src,NULL,NULL,in);
}
static void prepare(R2CISchedulerRuntime *s,sqlite3 *src,const R2CIThread *t,
    R2CIConceptSelection *selection,R2CIReasoningInput *in)
{
    assert(prepare_result(s,src,t,selection,in)==1);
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

int main(void)
{
    enum {ROOTS=53,PAGES=(ROOTS+1)/2};
    sqlite3 *src=NULL;char dir[]="/tmp/r2-ci-semantic-XXXXXX";assert(mkdtemp(dir));
    char work[256],queue[256],index[256];
    assert(snprintf(work,sizeof(work),"%s/work",dir)>0 && snprintf(queue,sizeof(queue),"%s/queue",dir)>0 &&
        snprintf(index,sizeof(index),"%s/index",dir)>0);
    assert(!sqlite3_open(":memory:",&src));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_sensory_journal(event_id INTEGER PRIMARY KEY,journal_kind TEXT,indexed_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_diary_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER,linked_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_reflection_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER);"
        "INSERT INTO r2_sensory_journal VALUES(3,'conversation','a');");
    for(int i=1;i<=ROOTS;i++) {
        char statement[512];
        assert(snprintf(statement,sizeof(statement),
            "INSERT INTO r2_log_events VALUES(%d,'a','a',%d,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
            "INSERT INTO r2_log_pending_conversations VALUES(%d,'reported preference %d','assistant interpretation');",i,i,i,i)>0);
        sql(src,statement);
    }
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t quotas[5]={2,2,2,2,2};R2CISchedulerRuntime s={0};
    assert(r2_ci_scheduler_open(&s,work,queue,index,quotas)==R2_CI_PREPARE_OK && !r2_ci_scheduler_enable_reasoning(&s));
    R2CIRegistryOwner owner={0};
    assert(!r2_ci_registry_probe(s.index,R2_EVIDENCE_LIFE_LOG,reader,src,&owner));
    assert(!r2_ci_registry_probe(s.index,R2_EVIDENCE_SENSORY_INDEX,reader,src,&owner));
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
            sql(s.work,"CREATE TRIGGER fail_extended BEFORE INSERT ON ci_extended_assessment BEGIN SELECT RAISE(ABORT,'fixture'); END;");
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR);
            assert(!scalar(s.work,"SELECT count(*) FROM ci_extended_session;") &&
                !scalar(s.work,"SELECT count(*) FROM ci_extended_assessment;"));
            sql(s.work,"DROP TRIGGER fail_extended;");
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
            sql(s.work,"UPDATE ci_extended_assessment SET note='changed rationale' WHERE ordinal=1;");
            assert(r2_ci_reasoning_input_current(b,s.work,s.queue,s.index,&sel,&in,reader,src)==-1);
            sql(s.work,"UPDATE ci_extended_assessment SET note='Scoped interpretation of the supplied preference.' WHERE ordinal=1;");
            R2CIReasoningDecision wrong=d;wrong.extended_synthesis.page[0].chain[0]^=1;
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&wrong,reader,src,&saved)==R2_CI_CONCEPT_RETRY);
            sql(s.work,"CREATE TRIGGER fail_extended_synth BEFORE INSERT ON ci_extended_synthesis BEGIN SELECT RAISE(ABORT,'fixture'); END;");
            assert(r2_ci_reasoning_save(b,s.work,s.queue,s.index,&sel,&d,reader,src,&saved)==R2_CI_CONCEPT_ERROR);
            assert(!scalar(s.work,"SELECT count(*) FROM ci_extended_synthesis;"));
            sql(s.work,"DROP TRIGGER fail_extended_synth;");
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
    checkpoint.version++;
    assert(!r2_ci_concept_checkpoint_insert_tx(s.work,&checkpoint,&different));
    checkpoint.version++;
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
    sql(s.work,"CREATE TRIGGER fail_gap BEFORE INSERT ON ci_extended_gap BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(prepare_result(&s,src,&t,&sel,&in)==-1 &&
        !scalar(s.work,"SELECT count(*) FROM ci_extended_gap;"));
    sql(s.work,"DROP TRIGGER fail_gap;");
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
