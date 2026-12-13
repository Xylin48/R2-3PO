#ifndef R2_CI_REASONING_RECEIPT_H
#define R2_CI_REASONING_RECEIPT_H
#include "r2_ci_knowledge_result.h"
#include "r2_ci_cumulative_manifest_store.h"
#include "r2_ci_extended_decision.h"
#include "r2_ci_audit_epoch.h"
#include "r2_ci_turn_bridge.h"
#include "r2_input.h"

/* A recorded interpretation and optional pending classification, owned by
 * the existing continuation cache. It is NOT another native observation.
 * Only the original source identity/revision and quote span are retained;
 * the user's original text stays in Life Log. Receipt and thread checkpoint
 * commit together. Cross-store classification is a later idempotent unit. */
typedef enum {
    R2_CI_REASON_NO_CLASS=0,R2_CI_REASON_PENDING,R2_CI_REASON_APPLIED,
    R2_CI_REASON_OBSOLETE,R2_CI_REASON_CAPACITY
} R2CIReasoningState;
#define R2_CI_REASON_INPUT_MAX 3
#define R2_CI_REASON_SOURCE_BYTES 1536
/* Disposable identity of the attention scope that produced the model
 * input. This is not a replacement for the canonical concept digest. */
typedef struct {
    int64_t epoch,through,comparison_after,comparison_cue;
    int64_t roots[R2_CI_HISTORY_FOCUS_MAX],classifications[R2_CI_HISTORY_FOCUS_MAX];
    int64_t after[R2_CI_HISTORY_FOCUS_MAX];
} R2CIReasoningScope;
static inline R2CIReasoningScope r2_ci_reasoning_scope(const R2CIConceptSources *s)
{
    R2CIReasoningScope v={0};
    if(s && s->comparison_selected.id) {
        v.comparison_after=s->comparison_after;v.comparison_cue=s->comparison_selected.id;
    }
    if(s && s->rotation_epoch) {
        v.epoch=s->rotation_epoch;v.through=s->rotation_through;
        memcpy(v.roots,s->rotation_roots,sizeof(v.roots));
        memcpy(v.classifications,s->focus_ids,sizeof(v.classifications));
        memcpy(v.after,s->rotation_after,sizeof(v.after));
    }
    return v;
}
static inline int r2_ci_reasoning_scope_same(const R2CIReasoningScope *a,const R2CIReasoningScope *b)
{
    return a && b && a->epoch==b->epoch && a->through==b->through &&
        a->comparison_after==b->comparison_after && a->comparison_cue==b->comparison_cue &&
        !memcmp(a->roots,b->roots,sizeof(a->roots)) &&
        !memcmp(a->classifications,b->classifications,sizeof(a->classifications)) &&
        !memcmp(a->after,b->after,sizeof(a->after));
}
typedef struct {
    int wait;
    R2CIReasoningScope scope;
    R2CIKnowledgeIntent knowledge;
    int cumulative_adopt,extended_adopt;
    R2CIExtendedOffer extended_offer;
    unsigned char manifest_digest[32];
    R2CICumulativePlan cumulative;
    R2CISynthesisPlan synthesis;
    char synthesis_note[R2_CI_SYNTHESIS_NOTE+1];
    R2CIAssessment assessments[R2_CI_CUMULATIVE_SLOTS];
    R2CIExtendedAttention extended;
    R2CIExtendedSynthesisPlan extended_synthesis;
    R2CIExtendedPrior extended_prior;
    int extended_retry;
    size_t extended_slot,extended_deferred_slot;
    R2CIAssessment extended_assessment;
    char extended_deferred_note[R2_CI_EXTENDED_NOTE+1];
    char extended_synthesis_note[R2_CI_EXTENDED_SYNTH_NOTE+1];
    R2CIAttentionGap gaps[R2_CI_HISTORY_FOCUS_MAX],comparison_gap;
    size_t considered_count;
    R2CIRevision considered[R2_CI_REASON_INPUT_MAX];
    char note[R2_CI_THREAD_NOTE+1];
    int polarity;
    R2CIRevision source;
    size_t offset,length;
} R2CIReasoningDecision;
typedef struct {
    int64_t id,thread,version;
    R2CIConceptReview review;
    R2CIComparisonCue comparison;
    R2CIReasoningDecision decision;
    R2CIReasoningState state;
} R2CIReasoningReceipt;

static inline int r2_ci_reasoning_init(sqlite3 *work)
{
    if(!r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,
        "CREATE TABLE IF NOT EXISTS main.ci_concept_reasoning("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,thread INTEGER NOT NULL,version INTEGER NOT NULL,"
        "wait INTEGER NOT NULL CHECK(wait IN(0,1)),note TEXT NOT NULL CHECK(length(CAST(note AS BLOB)) BETWEEN 1 AND 1024),"
        "polarity INTEGER NOT NULL CHECK(polarity IN(-1,0,1)),generation BLOB,native_id INTEGER,observation INTEGER,revision INTEGER,digest BLOB,"
        "quote_offset INTEGER,quote_length INTEGER,status INTEGER NOT NULL CHECK(status BETWEEN 0 AND 4),"
        "CHECK((polarity=0 AND status=0 AND generation IS NULL AND native_id IS NULL AND observation IS NULL AND revision IS NULL AND digest IS NULL AND quote_offset IS NULL AND quote_length IS NULL) OR "
        "(polarity IN(-1,1) AND status BETWEEN 1 AND 4 AND typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16) AND "
        "typeof(native_id)='integer' AND native_id>0 AND typeof(revision)='integer' AND revision>0 AND typeof(observation)='integer' AND observation>=revision AND "
        "typeof(digest)='blob' AND length(digest)=32 AND typeof(quote_offset)='integer' AND quote_offset>=0 AND typeof(quote_length)='integer' AND quote_length BETWEEN 1 AND 512)),"
        "UNIQUE(thread,version),FOREIGN KEY(thread,version) REFERENCES ci_concept_checkpoint(thread,version));"
        "CREATE INDEX IF NOT EXISTS main.ci_concept_reasoning_pending ON ci_concept_reasoning(status,id);"
        "CREATE INDEX IF NOT EXISTS main.ci_concept_reasoning_thread_status ON ci_concept_reasoning(thread,status);"
        "CREATE TABLE IF NOT EXISTS main.ci_concept_reasoning_source("
        "receipt INTEGER NOT NULL REFERENCES ci_concept_reasoning(id),slot INTEGER NOT NULL CHECK(slot BETWEEN 1 AND 3),"
        "generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "native_id INTEGER NOT NULL CHECK(native_id>0),observation INTEGER NOT NULL,revision INTEGER NOT NULL CHECK(revision>0 AND observation>=revision),"
        "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),"
        "PRIMARY KEY(receipt,slot),UNIQUE(receipt,generation,native_id));",NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if(ok) ok=sqlite3_prepare_v2(work,"SELECT id,thread,version,wait,note,polarity,generation,native_id,observation,revision,digest,quote_offset,quote_length,status FROM main.ci_concept_reasoning LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if(sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    if(r2_ci_finish(work,ok)) return -1;
    if(r2_ci_concept_rotation_cursor_init(work)) return -1;
    if(r2_ci_concept_rotation_gap_init(work)) return -1;
    if(r2_ci_concept_comparison_cursor_init(work)) return -1;
    if(r2_ci_knowledge_intent_init(work)) return -1;
    if(r2_ci_cumulative_init(work)) return -1;
    if(r2_ci_synthesis_init(work)) return -1;
    if(r2_ci_manifest_store_init(work) || r2_ci_extended_init(work)) return -1;
    return r2_ci_extended_synthesis_init(work);
}
static inline int r2_ci_reasoning_intent_valid(const R2CIReasoningDecision *d)
{
    if(!d || (d->wait!=0 && d->wait!=1) || !d->note[0] || !memchr(d->note,0,sizeof(d->note)) ||
        d->polarity<-1 || d->polarity>1) return 0;
    if(!d->polarity) return !d->length && !d->offset;
    return r2_evidence_key_valid(&d->source.key) && d->source.key.owner==R2_EVIDENCE_LIFE_LOG &&
        d->source.status==R2_CI_RESOLVED && d->source.known==R2_CI_REV_PRESENT &&
        d->source.revision>0 && d->source.observation>=d->source.revision &&
        d->length>0 && d->length<=512 && d->offset<=INT64_MAX-d->length;
}
static inline int r2_ci_reasoning_decision_valid(const R2CIReasoningDecision *d)
{
    if(!r2_ci_reasoning_intent_valid(d) || !d->considered_count || d->considered_count>R2_CI_REASON_INPUT_MAX ||
        !r2_ci_knowledge_intent_valid(&d->knowledge,d->considered_count) || (d->polarity && d->knowledge.kind)) return 0;
    for(size_t i=0;i<R2_CI_HISTORY_FOCUS_MAX;i++)
        if((d->gaps[i]!=R2_CI_ATTENTION_NO_GAP && d->gaps[i]!=R2_CI_ATTENTION_UNAVAILABLE &&
            d->gaps[i]!=R2_CI_ATTENTION_NO_TEXT) ||
            (d->gaps[i] && (!d->scope.epoch || !d->scope.roots[i] || !d->scope.classifications[i]))) return 0;
    if((d->comparison_gap!=R2_CI_ATTENTION_NO_GAP && d->comparison_gap!=R2_CI_ATTENTION_UNAVAILABLE &&
        d->comparison_gap!=R2_CI_ATTENTION_NO_TEXT) ||
        (d->comparison_gap && d->scope.comparison_cue<=0)) return 0;
    if(d->extended_adopt && (d->extended_adopt!=1 || d->polarity || d->knowledge.kind || d->cumulative.start ||
        d->extended_slot || d->extended_deferred_slot || d->extended_assessment.kind || d->extended_synthesis_note[0] ||
        !d->extended.progress.session.start || d->extended.progress.gaps || d->extended.progress.deferred || d->extended.next.ref ||
        d->extended.progress.done!=d->extended.progress.session.total || d->extended_synthesis.count ||
        d->extended_synthesis.last.through!=d->extended.progress.done)) return 0;
    if(d->extended_retry) {
        if(d->extended_retry!=1 || d->wait || d->polarity || d->knowledge.kind ||
            d->cumulative.start || d->cumulative_adopt || d->extended_adopt ||
            d->synthesis_note[0] || d->extended_slot || d->extended_deferred_slot ||
            d->extended_assessment.kind || d->extended_assessment.note[0] ||
            d->extended_deferred_note[0] || d->extended_synthesis_note[0] ||
            d->extended_prior.kind || !r2_ci_extended_retry_allowed(&d->extended)) return 0;
        for(size_t i=0;i<R2_CI_CUMULATIVE_SLOTS;i++) if(d->assessments[i].kind) return 0;
    }
    if((d->cumulative_adopt!=0 && d->cumulative_adopt!=1) ||
        (d->cumulative_adopt && (d->knowledge.kind!=R2_CI_KNOWLEDGE_ADOPT ||
         !d->cumulative.start || d->cumulative.done!=d->cumulative.total || !d->synthesis.start ||
         d->synthesis.count || d->synthesis.after!=d->synthesis.total))) return 0;
    if(d->synthesis_note[0] && (d->polarity || d->knowledge.kind || !d->cumulative.start ||
        d->cumulative.done!=d->cumulative.total || !d->synthesis.count ||
        d->synthesis.count>R2_CI_SYNTHESIS_PAGE || d->synthesis.start!=d->cumulative.start ||
        !memchr(d->synthesis_note,0,sizeof(d->synthesis_note)) || !r2_input_is_utf8(d->synthesis_note))) return 0;
    for(size_t i=0;i<R2_CI_CUMULATIVE_SLOTS;i++) {
        const R2CIAssessment *a=&d->assessments[i];
        if(!a->kind) {if(a->note[0]) return 0;continue;}
        if(d->polarity || d->knowledge.kind || d->synthesis_note[0] || !d->cumulative.start || i>=d->considered_count ||
            a->kind<R2_CI_ASSESS_SUPPORT || a->kind>R2_CI_ASSESS_UNCERTAIN ||
            !a->note[0] || !memchr(a->note,0,sizeof(a->note)) || !r2_input_is_utf8(a->note)) return 0;
    }
    if(d->extended_slot || d->extended_deferred_slot || d->extended_assessment.kind || d->extended_synthesis_note[0]) {
        if(d->polarity || d->knowledge.kind || d->synthesis_note[0] || d->cumulative.start ||
            !d->extended.progress.session.start) return 0;
        for(size_t i=0;i<R2_CI_CUMULATIVE_SLOTS;i++) if(d->assessments[i].kind) return 0;
        if(d->extended_deferred_slot) {
            if(d->extended_slot || d->extended_assessment.kind || d->extended_assessment.note[0] ||
                d->extended_synthesis_note[0] || d->extended_deferred_slot>d->considered_count ||
                !d->extended.next.ref || !r2_evidence_key_equal(&d->extended.next.key,
                    &d->considered[d->extended_deferred_slot-1].key) ||
                d->extended.progress.done+d->extended.progress.gaps+d->extended.progress.deferred>=d->extended.progress.session.total ||
                !d->extended_deferred_note[0] || !memchr(d->extended_deferred_note,0,sizeof(d->extended_deferred_note)) ||
                !r2_input_is_utf8(d->extended_deferred_note)) return 0;
        } else if(d->extended_slot) {
            const R2CIAssessment *a=&d->extended_assessment;
            if(d->extended_slot>d->considered_count || d->extended_synthesis_note[0] ||
                !d->extended.next.ref || d->extended.progress.done>=d->extended.progress.session.total ||
                !r2_evidence_key_equal(&d->extended.next.key,&d->considered[d->extended_slot-1].key) ||
                a->kind<R2_CI_ASSESS_SUPPORT || a->kind>R2_CI_ASSESS_UNCERTAIN ||
                !a->note[0] || !memchr(a->note,0,sizeof(a->note)) || !r2_input_is_utf8(a->note)) return 0;
        } else if(d->extended_assessment.kind || d->extended_assessment.note[0] ||
            d->extended.next.ref || d->extended.progress.gaps || d->extended.progress.deferred ||
            d->extended.progress.done!=d->extended.progress.session.total ||
            !d->extended_synthesis_note[0] || !memchr(d->extended_synthesis_note,0,sizeof(d->extended_synthesis_note)) ||
            !r2_input_is_utf8(d->extended_synthesis_note) ||
            !d->extended_synthesis.count || d->extended_synthesis.count>R2_CI_EXTENDED_SYNTH_PAGE) return 0;
    } else if(d->extended_assessment.note[0]) return 0;
    if(!d->extended_deferred_slot && d->extended_deferred_note[0]) return 0;
    if((d->extended_slot || d->extended_deferred_slot) &&
        (!!d->extended.progress.retry.version!=!!d->extended_prior.kind)) return 0;
    int matched=!d->polarity;
    for(size_t i=0;i<d->considered_count;i++) {
        const R2CIRevision *v=&d->considered[i];
        if(!r2_evidence_key_valid(&v->key) || v->key.owner!=R2_EVIDENCE_LIFE_LOG ||
            v->status!=R2_CI_RESOLVED || v->known!=R2_CI_REV_PRESENT ||
            v->revision<=0 || v->observation<v->revision) return 0;
        for(size_t j=0;j<i;j++) if(r2_evidence_key_equal(&v->key,&d->considered[j].key)) return 0;
        if(d->polarity && r2_ci_revision_matches(v,&d->source) && v->observation==d->source.observation) matched=1;
    }
    return matched;
}
/* Exact user wording only. R2's generated reply may be historical context
 * but does not supply independent support for R2's own interpretation. */
static inline const R2EvidenceField *r2_ci_reasoning_user(const R2EvidenceRecord *r)
{
    if(!r2_ci_turn_valid(r)) return NULL;
    const R2EvidenceField *f=&r->fields[R2_EVIDENCE_LOG_ARCHIVE_USER];
    if(f->type==R2_EVIDENCE_NULL) f=&r->fields[R2_EVIDENCE_LOG_PENDING_USER];
    return f->type==R2_EVIDENCE_TEXT && f->bytes && f->length && !memchr(f->bytes,0,f->length)?f:NULL;
}
/* Share the native text admission rule between model preparation and
 * return-time validation. No truncated or invented substitute text. */
static inline int r2_ci_reasoning_admissible_user(const R2EvidenceField *f)
{
    if(!f || !f->bytes || !f->length || f->length>R2_CI_REASON_SOURCE_BYTES ||
        memchr(f->bytes,0,f->length)) return 0;
    char text[R2_CI_REASON_SOURCE_BYTES+1];
    memcpy(text,f->bytes,f->length);text[f->length]=0;
    return r2_input_is_utf8(text);
}
static inline int r2_ci_reasoning_span(const R2EvidenceField *f,const char *quote,size_t length,size_t *offset)
{
    if(!offset) return 0;
    *offset=0;
    if(!f || !quote || !length || length>512 || length>f->length || memchr(quote,0,length)) return 0;
    for(size_t i=0;i<=f->length-length;i++) if(!memcmp(f->bytes+i,quote,length)) {*offset=i;return 1;}
    return 0;
}
static inline int r2_ci_reasoning_append(sqlite3 *work,const R2CIThread *t,
    const R2CIConceptReview *review,void *context)
{
    const R2CIReasoningDecision *d=context;
    if(!work || sqlite3_get_autocommit(work) || !t || !review ||
        !r2_ci_reasoning_decision_valid(d) || strcmp(t->note,d->note) ||
        t->state!=(d->wait?R2_CI_THREAD_WAITING:R2_CI_THREAD_SUSPENDED)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"INSERT INTO main.ci_concept_reasoning(thread,version,wait,note,polarity,generation,native_id,observation,revision,digest,quote_offset,quote_length,status) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t->version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,d->wait);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,4,d->note,-1,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,5,d->polarity);
    if(d->polarity) {
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,d->source.key.generation.bytes,16,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,7,d->source.key.id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,8,d->source.observation);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,9,d->source.revision);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,10,d->source.digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,11,(int64_t)d->offset);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,12,(int64_t)d->length);
    }
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,13,d->polarity?R2_CI_REASON_PENDING:R2_CI_REASON_NO_CLASS);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t id=sqlite3_last_insert_rowid(work);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1 && id>0;
    st=NULL;
    rc=ok?sqlite3_prepare_v2(work,"INSERT INTO main.ci_concept_reasoning_source(receipt,slot,generation,native_id,observation,revision,digest) VALUES(?1,?2,?3,?4,?5,?6,?7);",-1,&st,NULL):SQLITE_ERROR;
    for(size_t i=0;rc==SQLITE_OK && i<d->considered_count;i++) {
        const R2CIRevision *v=&d->considered[i];
        rc=sqlite3_bind_int64(st,1,id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,2,(int)i+1);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,v->key.generation.bytes,16,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,v->key.id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,v->observation);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,v->revision);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,v->digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(work)==1?sqlite3_reset(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_OK?0:-1;
}

/* The original reasoning receipt and scoped historical attention receipt
 * share one workspace transaction. Only exact source slots already stored
 * by reasoning_append can advance semantic progress. A separate gap receipt
 * can advance traversal, never semantic coverage. */
typedef struct {
    const R2CIReasoningDecision *decision;
    const R2CIConceptSources *sources;
    const R2CIConceptSelection *selection;
    const R2CICumulativePlan *cumulative;
    int64_t extended_epoch;
    R2CIStageNames names;
} R2CIReasoningAppendContext;
/* The expanded decision is still the original knowledge intent. Attach
 * its complete manifest in the same workspace checkpoint transaction;
 * no pending operation is visible with only the final three slots. */
static inline int r2_ci_reasoning_manifest_append_tx(sqlite3 *work,const R2CIThread *t,
    const R2CIConceptReview *review,const R2CIReasoningAppendContext *a)
{
    if(!a || !a->decision || !a->selection) return -1;
    if(!a->decision->cumulative_adopt) return 0;
    R2CIManifestOperation o={0};
    if(r2_ci_manifest_export_tx(work,a->selection,&o.manifest)!=1 ||
        memcmp(o.manifest.digest,a->decision->manifest_digest,32) ||
        !r2_ci_manifest_eligible(&o.manifest,review)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT r.id FROM main.ci_concept_reasoning r JOIN main.ci_concept_knowledge_intent k ON k.receipt=r.id "
        "WHERE r.thread=?1 AND r.version=?2 AND r.polarity=0 AND k.kind=2 AND k.state=1 AND r.note=?3;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t->version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,3,a->decision->note,-1,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER &&
        (o.receipt=sqlite3_column_int64(st,0))>0) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    memcpy(o.decision_note,a->decision->note,strlen(a->decision->note)+1);
    if(r2_ci_manifest_operation_hash(&o,o.digest)) return -1;
    int64_t id=0;
    return r2_ci_manifest_store_put_named_tx(work,a->names==R2_CI_STAGE_NAMES_WORKSPACE?
        R2_CI_MANIFEST_NAMES_WORKSPACE:R2_CI_MANIFEST_NAMES_LEGACY,&o,&id) || id<=0?-1:0;
}
/* The selected disposition is only one part of the actual inference.
 * Check the ordinary receipt and every supplied slot after all writes,
 * including any triggers that ran before the disposition referenced it. */
static inline int r2_ci_reasoning_extended_receipt_check_tx(sqlite3 *work,const R2CIThread *t,
    const R2CIReasoningDecision *d)
{
    if(r2_ci_reasoning_slots_check_tx(work,t,d->considered,d->considered_count)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT 1 FROM main.ci_concept_reasoning WHERE thread=?1 "
        "AND version=?2 AND wait=?3 AND note=?4 AND polarity=0 AND status=0;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,t->id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,t->version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,d->wait);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,4,d->note,-1,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int exact=rc==SQLITE_ROW && sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && exact?0:-1;
}

/* A fresh assessment creates its session once, a deferral appends its
 * independent seal, and a synthesis page has one audit-tracked row.
 * Ordinary receipt/slot/checkpoint writes do not modify old history. */
static inline int r2_ci_reasoning_extended_epoch_delta(const R2CIThread *t,const R2CIReasoningDecision *d)
{
    if(d->extended_slot) return 1+(d->extended.progress.session.start==t->version);
    if(d->extended_deferred_slot) return 2;
    if(d->extended_synthesis_note[0]) return 1;
    return 0;
}
static inline int r2_ci_reasoning_append_scoped(sqlite3 *work,const R2CIThread *t,
    const R2CIConceptReview *review,void *context)
{
    const R2CIReasoningAppendContext *a=context;
    if(!a || (a->names!=R2_CI_STAGE_NAMES_LEGACY && a->names!=R2_CI_STAGE_NAMES_WORKSPACE) ||
        !a->decision || !a->sources || !a->selection ||
        (a->selection->extended.progress.session.start &&
         (r2_ci_extended_gap_work_current(work,t->id,&a->selection->gap_cursor)!=1 ||
          r2_ci_extended_root_work_current(work,t->id,R2_CI_ROOT_DEFERRED,&a->selection->root_cursor[0],0)!=1 ||
          r2_ci_extended_root_work_current(work,t->id,R2_CI_ROOT_ASSESSED,&a->selection->root_cursor[1],0)!=1))) return -1;
    int guard=a->selection->extended.progress.session.start!=0;
    int64_t epoch=0;
    if(guard && (r2_ci_audit_epoch_named(work,a->names,t->id,&epoch) || epoch!=a->extended_epoch)) return -1;
    const R2CIReasoningDecision *d=a->decision;
    R2CIExtendedProgress idle_prior={0};
    R2CIExtendedAppendGuard idle_guard={0};
    const R2CIExtendedProgress *selected=&a->selection->extended.progress;
    if(guard && (selected->gaps || selected->deferred) &&
        !d->extended_slot && !d->extended_deferred_slot && !d->extended_synthesis_note[0] &&
        !d->extended_retry && !d->extended_adopt) {
        if(r2_ci_extended_progress_named_tx(work,a->names,t->id,t->version-1,review,&idle_prior)!=1 ||
            !r2_ci_extended_progress_same(selected,&idle_prior) ||
            r2_ci_extended_append_guard_named_tx(work,a->names,t->version-1,&idle_prior,&idle_guard)) return -1;
    }
    if(r2_ci_reasoning_append(work,t,review,(void *)d)) return -1;
    const R2CIConceptSources *s=a->sources;
    if(r2_ci_knowledge_intent_append_tx(work,t,&a->decision->knowledge,a->decision->considered,a->decision->considered_count)) return -1;
    if(!a->cumulative || r2_ci_cumulative_append_tx(work,t,review,a->selection,a->cumulative,
        a->decision->considered,a->decision->considered_count,a->decision->assessments)) return -1;
    if(r2_ci_synthesis_append_tx(work,t,review,a->selection,a->cumulative,
        &a->decision->synthesis,a->decision->synthesis_note)) return -1;
    if(r2_ci_reasoning_manifest_append_tx(work,t,review,a)) return -1;
    if(d->extended.progress.retry.version && (d->extended_slot || d->extended_deferred_slot)) {
        size_t slot=d->extended_slot?d->extended_slot:d->extended_deferred_slot;
        R2CIExtendedPrior prior={0};
        if(r2_ci_extended_prior_read_tx(work,&d->extended.progress,review,&d->extended.next,
            &d->considered[slot-1],&prior)!=1 ||
            !r2_ci_extended_prior_same(&prior,&d->extended_prior)) return -1;
    }
    if(d->extended_adopt && r2_ci_extended_decision_append_named_tx(work,a->names,t,review,&d->extended_offer,
        d->note,d->considered,d->considered_count)) return -1;
    if(d->extended_slot && r2_ci_extended_assessment_append_named_tx(work,a->names,t,review,&d->extended,
        &d->considered[d->extended_slot-1],d->extended_slot,d->extended_assessment.kind,d->extended_assessment.note)) return -1;
    if(d->extended_deferred_slot && r2_ci_extended_deferred_append_named_tx(work,a->names,t,review,&d->extended,
        &d->considered[d->extended_deferred_slot-1],d->extended_deferred_slot,d->extended_deferred_note)) return -1;
    if(d->extended_synthesis_note[0] && r2_ci_extended_synthesis_append_named_tx(work,a->names,t,review,&d->extended.progress,
        &d->extended_synthesis,d->extended_synthesis_note)) return -1;
    if(s->comparison_selected.id) {
        if(!s->comparison_requested || s->candidate!=review->candidate) return -1;
        const R2CIComparisonCue *cue=&s->comparison_selected;
        size_t slot=0;
        for(size_t j=0;j<a->decision->considered_count;j++)
            if(r2_evidence_key_equal(&cue->key,&a->decision->considered[j].key)) {slot=j+1;break;}
        if(slot || a->decision->comparison_gap) {
            if(r2_ci_concept_comparison_cursor_append_tx(work,t->id,t->version,s->candidate,cue->id,
                &cue->key,slot,slot?&a->decision->considered[slot-1]:NULL,a->decision->comparison_gap)) return -1;
        }
    } else if(a->decision->comparison_gap) return -1;
    if(s->rotation_epoch && (!s->rotation_requested || !review->review.whole_history.complete ||
        review->candidate!=s->candidate ||
        review->review.whole_history.epoch!=s->rotation_epoch ||
        review->review.whole_history.through!=s->rotation_through)) return -1;
    for(size_t i=0;s->rotation_epoch && i<R2_CI_HISTORY_FOCUS_MAX;i++) {
        const R2CIHistoryRow *row=&s->focus_rows[i];
        if(!row->id && !s->rotation_roots[i]) continue;
        if(row->id<=0 || row->id!=s->focus_ids[i] || s->rotation_roots[i]<=0) return -1;
        int supplied=0;
        for(size_t j=0;j<a->decision->considered_count;j++) {
            const R2CIRevision *fresh=&a->decision->considered[j];
            if(!r2_evidence_key_equal(&row->lineage.root.key,&fresh->key)) continue;
            if(a->decision->gaps[i] || r2_ci_concept_rotation_cursor_append_tx(work,t->id,t->version,i,
                s->rotation_roots[i],row->id,s->rotation_epoch,s->rotation_through,j+1,fresh)) return -1;
            supplied=1;break;
        }
        if(!supplied && a->decision->gaps[i] &&
            r2_ci_concept_rotation_gap_append_tx(work,t->id,t->version,i,s->rotation_roots[i],
                row->id,s->rotation_epoch,s->rotation_through,&row->lineage.root.key,a->decision->gaps[i])) return -1;
    }
    if(d->extended_retry && r2_ci_extended_retry_append_named_tx(work,a->names,t,review,&d->extended)) return -1;
    if(d->extended_slot || d->extended_deferred_slot || d->extended_synthesis_note[0] ||
        d->extended_retry || d->extended_adopt) {
        if(!guard || r2_ci_reasoning_extended_receipt_check_tx(work,t,d)) return -1;
    }
    if(idle_guard.enabled && r2_ci_extended_idle_advance_named_tx(work,a->names,t->version,review,&idle_prior,&idle_guard)) return -1;
    if(guard && (r2_ci_audit_epoch_named(work,a->names,t->id,&epoch) || epoch<a->extended_epoch ||
        epoch-a->extended_epoch!=r2_ci_reasoning_extended_epoch_delta(t,d))) return -1;
    /* All earlier canonical members must survive this transaction.
       An explicit assessment or deferral adds exactly one lane row. */
    if(a->selection->extended.progress.session.start &&
        (r2_ci_extended_root_work_current(work,t->id,R2_CI_ROOT_DEFERRED,&a->selection->root_cursor[0],
            d->extended_deferred_slot!=0)!=1 ||
         r2_ci_extended_root_work_current(work,t->id,R2_CI_ROOT_ASSESSED,&a->selection->root_cursor[1],
            d->extended_slot!=0)!=1)) return -1;
    return 0;
}

/* Verify a recorded retrieval gap against the same completed source
 * sweep. For a resolved source, prove that the exact native text is still
 * inadmissible; a quota omission alone cannot consume traversal. */
static inline R2CIConceptResult r2_ci_reasoning_gap_current(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,const R2CIConceptSelection *selection,
    const R2CIReasoningDecision *d,const R2EvidenceKey *key,R2CIAttentionGap gap,
    R2CISourceReader read,void *source)
{
    const R2CIConceptSources *s=&selection->refresh.sources;
    for(size_t j=0;j<d->considered_count;j++)
        if(r2_evidence_key_equal(key,&d->considered[j].key)) return R2_CI_CONCEPT_ERROR;
    size_t pos=0;
    for(;pos<s->count;pos++) if(r2_evidence_key_equal(key,&s->sources[pos].key)) break;
    if(pos==s->count) return R2_CI_CONCEPT_ERROR;
    const R2CIConceptObservation *o=&selection->refresh.observations[pos];
    int resolved=o->exact_observation && o->status==R2_CI_RESOLVED;
    if(gap==R2_CI_ATTENTION_UNAVAILABLE) {
        if(resolved) return R2_CI_CONCEPT_RETRY;
    } else if(gap==R2_CI_ATTENTION_NO_TEXT) {
        if(!resolved) return R2_CI_CONCEPT_RETRY;
        R2EvidenceScopedPage p={0};
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_payload(binding,work,queue,index,selection,pos,read,source,&p);
        int admitted=rc==R2_CI_CONCEPT_REFRESH_COMPLETE &&
            r2_ci_reasoning_admissible_user(r2_ci_reasoning_user(p.page.records));
        r2_evidence_scoped_release(&p);
        if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE || admitted)
            return rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
    } else return R2_CI_CONCEPT_ERROR;
    return R2_CI_CONCEPT_OK;
}
static inline R2CIConceptResult r2_ci_reasoning_gaps_current(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,const R2CIConceptSelection *selection,
    const R2CIReasoningDecision *d,R2CISourceReader read,void *source)
{
    const R2CIConceptSources *s=&selection->refresh.sources;
    for(size_t i=0;i<R2_CI_HISTORY_FOCUS_MAX;i++) {
        R2CIAttentionGap gap=d->gaps[i];
        if(!gap) continue;
        if(!s->rotation_epoch || !s->rotation_roots[i] || !s->focus_rows[i].id) return R2_CI_CONCEPT_ERROR;
        R2CIConceptResult rc=r2_ci_reasoning_gap_current(binding,work,queue,index,selection,d,
            &s->focus_rows[i].lineage.root.key,gap,read,source);
        if(rc!=R2_CI_CONCEPT_OK) return rc;
    }
    if(d->comparison_gap) {
        if(!s->comparison_requested || !s->comparison_selected.id) return R2_CI_CONCEPT_ERROR;
        return r2_ci_reasoning_gap_current(binding,work,queue,index,selection,d,
            &s->comparison_selected.key,d->comparison_gap,read,source);
    }
    return R2_CI_CONCEPT_OK;
}

/* Save the actual reasoning result and its proposed classification intent
 * in the original thread transaction. The caller has checked any quote
 * against its exact selected native payload. Do not claim an index write
 * until the separate pending classification unit acknowledges it. */
static inline R2CIConceptResult r2_ci_reasoning_save(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,const R2CIConceptSelection *selection,
    const R2CIReasoningDecision *d,R2CISourceReader read,void *source,R2CIThread *out)
{
    if(!out) return R2_CI_CONCEPT_ERROR;
    *out=(R2CIThread){0};
    if(!selection || selection->result!=R2_CI_CONCEPT_REFRESH_COMPLETE ||
        !r2_ci_reasoning_decision_valid(d) || !read) return R2_CI_CONCEPT_ERROR;
    const R2CIConceptSources *sources=&selection->refresh.sources;
    R2CIReasoningScope scope=r2_ci_reasoning_scope(sources);
    if(!r2_ci_reasoning_scope_same(&scope,&d->scope)) return R2_CI_CONCEPT_RETRY;
    if(d->knowledge.kind==R2_CI_KNOWLEDGE_ADOPT &&
        (r2_ci_meta_learning_eligibility(&selection->review.review)!=R2_CI_LEARN_ELIGIBLE ||
         (!d->cumulative_adopt && !r2_ci_knowledge_complete_input(sources,d->considered,d->considered_count))))
        return R2_CI_CONCEPT_RETRY;
    if(d->knowledge.kind==R2_CI_KNOWLEDGE_REAFFIRM &&
        (r2_ci_meta_basis_state(&selection->review.review)==R2_CI_ORIGIN_CURRENT || sources->history_before ||
         sources->comparison_pending || sources->comparison_older))
        return R2_CI_CONCEPT_RETRY;
    R2CIConceptRefreshResult rc=r2_ci_concept_selection_current(binding,work,queue,index,selection);
    if(rc!=R2_CI_CONCEPT_REFRESH_PROGRESS) return rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
    for(size_t i=0;i<d->considered_count;i++) {
        const R2CIRevision *receipt=&d->considered[i];
        size_t pos=0;
        for(;pos<selection->refresh.sources.count;pos++)
            if(r2_evidence_key_equal(&selection->refresh.sources.sources[pos].key,&receipt->key)) break;
        if(pos==selection->refresh.sources.count ||
            !selection->refresh.observations[pos].exact_observation ||
            !r2_ci_revision_matches(receipt,&selection->refresh.observations[pos].receipt) ||
            receipt->observation!=selection->refresh.observations[pos].receipt.observation) return R2_CI_CONCEPT_ERROR;
        R2EvidenceScopedPage p={0};
        rc=r2_ci_concept_selection_payload(binding,work,queue,index,selection,pos,read,source,&p);
        if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE) return rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
        const R2EvidenceField *f=r2_ci_reasoning_user(p.page.records);
        int classified=d->polarity && r2_evidence_key_equal(&receipt->key,&d->source.key);
        int valid=r2_ci_reasoning_admissible_user(f) &&
            (!classified || (d->offset<=f->length && d->length<=f->length-d->offset));
        if(valid && d->knowledge.kind==R2_CI_KNOWLEDGE_REAFFIRM)
            for(size_t j=0;j<2;j++) if(d->knowledge.slot[j]==i+1) {
                unsigned role=j?R2_CI_CONCEPT_OBJECT:R2_CI_CONCEPT_SUBJECT;
                valid=(sources->sources[pos].roles&role) &&
                    d->knowledge.offset[j]<=f->length &&
                    d->knowledge.length[j]<=f->length-d->knowledge.offset[j];
            }
        r2_evidence_scoped_release(&p);
        if(!valid) return R2_CI_CONCEPT_ERROR;
    }
    R2CIConceptResult gaps=r2_ci_reasoning_gaps_current(binding,work,queue,index,selection,d,read,source);
    if(gaps!=R2_CI_CONCEPT_OK) return gaps;
    R2CIConceptReview current={0};
    rc=r2_ci_concept_refresh_finish(index,&selection->refresh,&current);
    if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE || !r2_ci_concept_same(&current,&selection->review))
        return rc==R2_CI_CONCEPT_REFRESH_ERROR?R2_CI_CONCEPT_ERROR:R2_CI_CONCEPT_RETRY;
    R2CICumulativePlan cumulative={0};
    if(r2_ci_cumulative_plan(work,selection,&cumulative)<0) return R2_CI_CONCEPT_ERROR;
    if((d->cumulative.start && !r2_ci_cumulative_same(&d->cumulative,&cumulative)) ||
        !r2_ci_cumulative_assessments_valid(selection,&cumulative,d->considered,d->considered_count,d->assessments))
        return R2_CI_CONCEPT_RETRY;
    if(d->synthesis_note[0] || d->cumulative_adopt) {
        R2CISynthesisPlan synthesis={0};
        int n=r2_ci_synthesis_plan(work,selection,&cumulative,&synthesis);
        if(n<0) return R2_CI_CONCEPT_ERROR;
        if(n!=1 || !r2_ci_synthesis_same(&d->synthesis,&synthesis)) return R2_CI_CONCEPT_RETRY;
    }
    if(d->cumulative_adopt) {
        R2CICumulativeManifest manifest={0};
        int n=r2_ci_manifest_export(work,selection,&manifest);
        if(n<0) return R2_CI_CONCEPT_ERROR;
        if(n!=1 || memcmp(manifest.digest,d->manifest_digest,32) || !r2_ci_manifest_eligible(&manifest,&current))
            return R2_CI_CONCEPT_RETRY;
    }
    if(d->extended_adopt) {
        R2CIExtendedOffer fresh={0};
        int n=r2_ci_extended_offer(binding,work,queue,index,selection->thread,selection->version,&current,&fresh);
        if(n<0) return R2_CI_CONCEPT_ERROR;
        if(n!=1 || memcmp(fresh.seal,d->extended_offer.seal,32) ||
            memcmp(fresh.manifest,d->extended_offer.manifest,32)) return R2_CI_CONCEPT_RETRY;
    }
    int64_t extended_epoch=0;
    if(selection->extended.progress.session.start &&
        r2_ci_audit_epoch(work,selection->thread,&extended_epoch)) return R2_CI_CONCEPT_ERROR;
    if(selection->extended.progress.session.start ||
        d->extended_slot || d->extended_deferred_slot || d->extended_synthesis_note[0] || d->extended_retry) {
        R2CIExtendedAttention extended={0};
        int n=r2_ci_extended_attention(work,index,selection->thread,selection->version,&current,&extended);
        if(n<0) return R2_CI_CONCEPT_ERROR;
        if(n!=1 || !r2_ci_extended_attention_same(&extended,&selection->extended) ||
            ((d->extended.progress.session.start || d->extended_slot || d->extended_deferred_slot ||
              d->extended_synthesis_note[0] || d->extended_retry) &&
             !r2_ci_extended_attention_same(&extended,&d->extended))) return R2_CI_CONCEPT_RETRY;
        if(d->extended_retry) {
            if(!r2_ci_extended_retry_allowed(&extended)) return R2_CI_CONCEPT_RETRY;
            if(sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_CONCEPT_ERROR;
            int64_t epoch=0;
            int valid=!r2_ci_audit_epoch(work,selection->thread,&epoch) && epoch==extended_epoch &&
                !r2_ci_extended_retry_deferrals_tx(work,&extended.progress);
            if(r2_ci_finish(work,valid)) return R2_CI_CONCEPT_ERROR;
        }
        if(extended.progress.retry.version && (d->extended_slot || d->extended_deferred_slot)) {
            size_t slot=d->extended_slot?d->extended_slot:d->extended_deferred_slot;
            R2CIExtendedPrior prior={0};
            if(r2_ci_extended_prior_read(work,&extended.progress,&current,&extended.next,
                &d->considered[slot-1],&prior)!=1) return R2_CI_CONCEPT_ERROR;
            if(!r2_ci_extended_prior_same(&prior,&d->extended_prior)) return R2_CI_CONCEPT_RETRY;
        }
        if(d->extended_synthesis_note[0]) {
            R2CIExtendedSynthesisPlan plan={0};
            n=r2_ci_extended_synthesis_plan(work,&extended.progress,selection->version,&plan);
            if(n<0) return R2_CI_CONCEPT_ERROR;
            if(n!=1 || !r2_ci_extended_synthesis_same(&plan,&d->extended_synthesis)) return R2_CI_CONCEPT_RETRY;
        }
    }
    R2CIThread t={0};
    if(r2_ci_thread_load(work,selection->thread,&t)!=1) return R2_CI_CONCEPT_ERROR;
    if(t.version!=selection->version || t.state>=R2_CI_THREAD_COMPLETED || t.stage==INT64_MAX) return R2_CI_CONCEPT_RETRY;
    t.stage++;t.state=d->wait?R2_CI_THREAD_WAITING:R2_CI_THREAD_SUSPENDED;
    memcpy(t.note,d->note,strlen(d->note)+1);
    /* Keep old dependencies; add all actually considered sources where
       space permits. The immutable reasoning-source rows preserve every
       input receipt even if the legacy thread dependency quota is full. */
    for(size_t j=0;j<d->considered_count;j++) {
        const R2CIRevision *v=&d->considered[j];
        size_t i=0;for(;i<t.count;i++) if(r2_evidence_key_equal(&t.deps[i].key,&v->key)) break;
        if(i<t.count) t.deps[i]=*v;
        else if(t.count<R2_CI_THREAD_DEPS) t.deps[t.count++]=*v;
    }
    R2CIReasoningAppendContext append={.decision=d,.sources=&selection->refresh.sources,
        .selection=selection,.cumulative=&cumulative,.extended_epoch=extended_epoch};
    R2CIConceptResult result=r2_ci_concept_checkpoint_save_with(binding,work,queue,index,&current,&t,r2_ci_reasoning_append_scoped,&append);
    if(result==R2_CI_CONCEPT_OK) *out=t;
    return result;
}
#endif
