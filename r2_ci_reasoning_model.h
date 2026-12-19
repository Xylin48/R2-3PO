#ifndef R2_CI_REASONING_MODEL_H
#define R2_CI_REASONING_MODEL_H
#include <json-c/json.h>
#include "r2_input.h"
#include "r2_ci_reasoning_pending.h"

/* Bounded disposable reasoning input. Source text is copied only for
 * the lifetime of this inference, never into the persistent receipt.
 * A source slot identifies an exact selected native user utterance.
 * Omitted/oversize records are not silently truncated. */
#define R2_CI_REASON_READ_MAX 6
#define R2_CI_REASON_GAP_COMMITTED 2
#define R2_CI_REASON_YIELDED (-2)
#define R2_CI_REASON_JSON_BYTES 8192
typedef struct {
    size_t position,length;
    R2CIRevision receipt;
    char *text;
} R2CIReasoningSource;
typedef struct {
    int64_t thread,version;
    R2CIConceptSelectionBase base;
    R2CIConceptReview review;
    R2CIReasoningScope scope;
    R2CICumulativePlan cumulative;
    R2CISynthesisPlan synthesis;
    int synthesis_available,cumulative_adopt_allowed;
    R2CIExtendedAttention extended;
    R2CIExtendedSynthesisPlan extended_synthesis;
    R2CIExtendedPrior extended_prior;
    size_t extended_slot;
    int extended_synthesis_available,extended_adopt_allowed,extended_retry_available;
    R2CIExtendedOffer extended_offer;
    unsigned char manifest_digest[32];
    R2CIAttentionGap gaps[R2_CI_HISTORY_FOCUS_MAX],comparison_gap;
    size_t count,total,endpoint_slots[2];
    int reaffirm_allowed,adopt_allowed;
    R2CIAdoption adoption;
    R2CIReasoningSource items[R2_CI_REASON_INPUT_MAX];
    char *json;
} R2CIReasoningInput;

static inline void r2_ci_reasoning_input_release(R2CIReasoningInput *v)
{
    if(!v) return;
    for(size_t i=0;i<v->count && i<R2_CI_REASON_INPUT_MAX;i++) free(v->items[i].text);
    free(v->json);*v=(R2CIReasoningInput){0};
}
static inline int r2_ci_reasoning_json_add(struct json_object *obj,const char *key,struct json_object *value)
{
    if(!obj || !value || json_object_object_add(obj,key,value)) {
        if(value) json_object_put(value);
        return -1;
    }
    return 0;
}
/* Historical classification labels refer to an original receipt,
 * never to the freshly resolved utterance unless its revision matches.
 * Preserve every selected classification of this root, including
 * conflicting or unresolved lineage. No old prose is reconstructed. */
static inline int r2_ci_reasoning_history_json(struct json_object *row,
    const R2CIConceptSources *sources,const R2CIRevision *fresh)
{
    struct json_object *items=NULL;
    const char *kind[]={"observed negative","stale classification","unavailable classification"};
    for(size_t i=0;i<R2_CI_HISTORY_FOCUS_MAX;i++) {
        const R2CIHistoryRow *old=&sources->focus_rows[i];
        if(!old->id || !r2_evidence_key_equal(&old->lineage.root.key,&fresh->key)) continue;
        if(!items) items=json_object_new_array();
        if(!items) return -1;
        struct json_object *v=json_object_new_object();
        int ok=v &&
            !r2_ci_reasoning_json_add(v,"classification_id",json_object_new_int64(old->id)) &&
            !r2_ci_reasoning_json_add(v,"prior_polarity",json_object_new_int(old->polarity)) &&
            !r2_ci_reasoning_json_add(v,"observed_category",json_object_new_string(kind[i])) &&
            !r2_ci_reasoning_json_add(v,"classified_root_revision",json_object_new_int64(old->lineage.root.revision)) &&
            !r2_ci_reasoning_json_add(v,"classified_evidence_owner",json_object_new_int(old->lineage.evidence.key.owner)) &&
            !r2_ci_reasoning_json_add(v,"classified_evidence_revision",json_object_new_int64(old->lineage.evidence.revision)) &&
            !r2_ci_reasoning_json_add(v,"root_revision_matches_input",json_object_new_boolean(
                r2_ci_revision_matches(&old->lineage.root,fresh)));
        if(!ok || json_object_array_add(items,v)) {
            if(v) json_object_put(v);
            json_object_put(items);return -1;
        }
    }
    return items?r2_ci_reasoning_json_add(row,"older_classifications",items):0;
}
/* Report selected older anchors that did not fit or could not supply
 * text. These are not source slots and cannot be classified by ID.
 * In particular an unavailable old root cannot silently disappear
 * from the evidence description just because no payload was read. */
static inline int r2_ci_reasoning_omitted_history_json(struct json_object *root,
    const R2CIReasoningInput *in,const R2CIConceptSelection *s)
{
    struct json_object *items=NULL;
    const char *kind[]={"observed negative","stale classification","unavailable classification"};
    for(size_t i=0;i<R2_CI_HISTORY_FOCUS_MAX;i++) {
        const R2CIHistoryRow *old=&s->refresh.sources.focus_rows[i];
        if(!old->id) continue;
        int included=0;
        for(size_t j=0;j<in->count;j++)
            if(r2_evidence_key_equal(&old->lineage.root.key,&in->items[j].receipt.key)) {included=1;break;}
        if(included) continue;
        if(!items) items=json_object_new_array();
        if(!items) return -1;
        struct json_object *v=json_object_new_object();
        int ok=v &&
            !r2_ci_reasoning_json_add(v,"classification_id",json_object_new_int64(old->id)) &&
            !r2_ci_reasoning_json_add(v,"native_event",json_object_new_int64(old->lineage.root.key.id)) &&
            !r2_ci_reasoning_json_add(v,"observed_category",json_object_new_string(kind[i])) &&
            !r2_ci_reasoning_json_add(v,"prior_polarity",json_object_new_int(old->polarity)) &&
            !r2_ci_reasoning_json_add(v,"omission_reason",json_object_new_string(
                in->gaps[i]==R2_CI_ATTENTION_UNAVAILABLE?"source unavailable":
                in->gaps[i]==R2_CI_ATTENTION_NO_TEXT?"no admissible utterance":"not supplied within this input budget"));
        if(!ok || json_object_array_add(items,v)) {
            if(v) json_object_put(v);
            json_object_put(items);return -1;
        }
    }
    return items?r2_ci_reasoning_json_add(root,"older_attention_without_supplied_text",items):0;
}
static inline const char *r2_ci_assessment_label(R2CIAssessmentKind kind)
{
    switch(kind) {
    case R2_CI_ASSESS_SUPPORT:return "support";
    case R2_CI_ASSESS_CONTRADICT:return "contradict";
    case R2_CI_ASSESS_IRRELEVANT:return "irrelevant";
    case R2_CI_ASSESS_UNCERTAIN:return "uncertain";
    default:return "unassessed";
    }
}
/* Optional extended operations are advertised only if the exact
 * target or synthesis page is visible in the final inference JSON. */
static inline int r2_ci_reasoning_extended_json(struct json_object *root,R2CIReasoningInput *v)
{
    const R2CIExtendedProgress *p=&v->extended.progress;
    /* Availability belongs to the final serialized view, not a prior
       successful serialization of the same input or its copied plan. */
    v->extended_synthesis_available=0;v->extended_retry_available=0;
    if(!p->session.start) {
        v->extended_slot=0;v->extended_adopt_allowed=0;
        return 0;
    }
    int synthesis_phase=!v->extended.next.ref && !p->gaps && !p->deferred && p->done==p->session.total;
    int retry_available=r2_ci_extended_retry_allowed(&v->extended);
    if(!v->extended.next.ref) v->extended_slot=0;
    if(!synthesis_phase || v->extended_synthesis.count) v->extended_adopt_allowed=0;
    struct json_object *stage=json_object_new_object();
    int ok=stage &&
        !r2_ci_reasoning_json_add(stage,"unresolved_roots",json_object_new_int64(p->gaps)) &&
        !r2_ci_reasoning_json_add(stage,"deferred_roots",json_object_new_int64(p->deferred)) &&
        !r2_ci_reasoning_json_add(stage,"visited_roots",json_object_new_int64(p->done+p->gaps+p->deferred)) &&
        !r2_ci_reasoning_json_add(stage,"explicitly_assessed",json_object_new_int64(p->done)) &&
        !r2_ci_reasoning_json_add(stage,"distinct_native_roots",json_object_new_int64(p->session.total)) &&
        !r2_ci_reasoning_json_add(stage,"retry_available",json_object_new_boolean(retry_available)) &&
        !r2_ci_reasoning_json_add(stage,"review_pass",json_object_new_int(p->retry.version?2:1)) &&
        !r2_ci_reasoning_json_add(stage,"scope",json_object_new_string(
            "ordered historical interpretations; mirrors are dependencies, not votes"));
    if(ok && v->extended.next.ref) {
        ok=!r2_ci_reasoning_json_add(stage,"assessment_slot",json_object_new_int((int)v->extended_slot)) &&
            !r2_ci_reasoning_json_add(stage,"target_available",json_object_new_boolean(v->extended_slot!=0)) &&
            !r2_ci_reasoning_json_add(stage,"next_native_event",json_object_new_int64(v->extended.next.key.id));
        if(ok && p->retry.version && v->extended_slot) {
            const R2CIExtendedPrior *prior=&v->extended_prior;
            const char *label=prior->kind==R2_CI_EXTENDED_PRIOR_DEFER?"defer":
                prior->kind>=R2_CI_ASSESS_SUPPORT && prior->kind<=R2_CI_ASSESS_UNCERTAIN?
                r2_ci_assessment_label((R2CIAssessmentKind)prior->kind):NULL;
            struct json_object *old=json_object_new_object();
            ok=old && label && prior->receipt>0 && prior->revision>0 &&
                !r2_ci_reasoning_json_add(old,"kind",json_object_new_string(label)) &&
                !r2_ci_reasoning_json_add(old,"reasoning_receipt",json_object_new_int64(prior->receipt)) &&
                !r2_ci_reasoning_json_add(old,"source_revision",json_object_new_int64(prior->revision)) &&
                !r2_ci_reasoning_json_add(old,"note",json_object_new_string(prior->note));
            if(ok) {ok=!r2_ci_reasoning_json_add(stage,"prior_disposition",old);old=NULL;}
            if(old) json_object_put(old);
        }
    } else if(ok && synthesis_phase) {
        const R2CIExtendedSynthesisPlan *s=&v->extended_synthesis;
        struct json_object *page=json_object_new_array();
        ok=page && !r2_ci_reasoning_json_add(stage,"integrated_rationales",json_object_new_int64(s->last.through)) &&
            !r2_ci_reasoning_json_add(stage,"synthesis_complete",json_object_new_boolean(s->last.through==p->done)) &&
            !r2_ci_reasoning_json_add(stage,"previous_synthesis",json_object_new_string(s->last.note));
        for(size_t i=0;ok && i<s->count;i++) {
            const R2CIExtendedAssessment *a=&s->page[i];
            struct json_object *row=json_object_new_object();
            ok=row &&
                !r2_ci_reasoning_json_add(row,"native_event",json_object_new_int64(a->source.key.id)) &&
                !r2_ci_reasoning_json_add(row,"source_revision",json_object_new_int64(a->source.revision)) &&
                !r2_ci_reasoning_json_add(row,"reasoning_receipt",json_object_new_int64(a->receipt)) &&
                !r2_ci_reasoning_json_add(row,"kind",json_object_new_string(r2_ci_assessment_label((R2CIAssessmentKind)a->kind))) &&
                !r2_ci_reasoning_json_add(row,"prior_interpretation",json_object_new_string(a->note));
            if(ok && !json_object_array_add(page,row)) row=NULL;else ok=0;
            if(row) json_object_put(row);
        }
        if(ok) {ok=!r2_ci_reasoning_json_add(stage,"next_rationales",page);page=NULL;}
        if(page) json_object_put(page);
    }
    if(ok && v->extended_adopt_allowed) {
        char seal[65];r2_ci_extended_seal_text(v->extended_offer.seal,seal);
        ok=!r2_ci_reasoning_json_add(stage,"adoption_seal",json_object_new_string(seal));
    }
    if(ok) {ok=!r2_ci_reasoning_json_add(root,"extended_semantic_review",stage);stage=NULL;}
    if(stage) json_object_put(stage);
    if(!ok) return -1;
    const char *text=json_object_to_json_string_ext(root,JSON_C_TO_STRING_PLAIN);
    if(!text) return -1;
    if(strlen(text)>R2_CI_REASON_JSON_BYTES) {
        json_object_object_del(root,"extended_semantic_review");v->extended_slot=0;v->extended_adopt_allowed=0;
    } else {
        v->extended_synthesis_available=synthesis_phase && v->extended_synthesis.count!=0;
        v->extended_retry_available=retry_available;
    }
    return 0;
}
static inline int r2_ci_reasoning_input_json(R2CIReasoningInput *v,const R2CIConceptSelection *s,const R2CIThread *t)
{
    if(!v || !s || !t || !r2_ci_concept_selection_bases_same(&v->base,&s->base) ||
        !r2_ci_concept_selection_thread_same(&s->base,t)) return -1;
    v->synthesis_available=0;
    v->extended_synthesis_available=0;
    if(!v->synthesis.start) v->cumulative_adopt_allowed=0;
    struct json_object *root=json_object_new_object(),*rows=json_object_new_array();
    const R2CIConceptSources *sources=&s->refresh.sources;
    const R2CIMetaReview *m=&s->review.review;
    int ok=root && rows && r2_input_is_utf8(sources->predicate) && r2_input_is_utf8(sources->scope) &&
        r2_input_is_utf8(t->note) &&
        !r2_ci_reasoning_json_add(root,"candidate",json_object_new_int64(sources->candidate)) &&
        !r2_ci_reasoning_json_add(root,"predicate",json_object_new_string(sources->predicate)) &&
        !r2_ci_reasoning_json_add(root,"scope",json_object_new_string(sources->scope)) &&
        !r2_ci_reasoning_json_add(root,"prior_note",json_object_new_string(t->note)) &&
        !r2_ci_reasoning_json_add(root,"source_identities",json_object_new_int64((int64_t)v->total)) &&
        !r2_ci_reasoning_json_add(root,"recent_comparison_sources",json_object_new_int64((int64_t)s->review.comparisons)) &&
        !r2_ci_reasoning_json_add(root,"comparison_reconciliation_pending",json_object_new_boolean(s->review.comparison_pending)) &&
        !r2_ci_reasoning_json_add(root,"older_comparison_cues_outside_window",json_object_new_boolean(s->review.comparison_older)) &&
        !r2_ci_reasoning_json_add(root,"included_user_utterances",json_object_new_int64((int64_t)v->count)) &&
        !r2_ci_reasoning_json_add(root,"registry_review_incomplete",json_object_new_boolean(m->incomplete)) &&
        !r2_ci_reasoning_json_add(root,"recorded_formation_basis",json_object_new_string(
            m->origin.state==R2_CI_ORIGIN_CURRENT?"observed current":m->origin.state==R2_CI_ORIGIN_CHANGED?"changed":
            m->origin.state==R2_CI_ORIGIN_UNAVAILABLE?"unavailable":"not recorded")) &&
        !r2_ci_reasoning_json_add(root,"reaffirmation_available",json_object_new_boolean(v->reaffirm_allowed)) &&
        !r2_ci_reasoning_json_add(root,"adoption_available",json_object_new_boolean(v->adopt_allowed)) &&
        !r2_ci_reasoning_json_add(root,"effective_proposal_basis",json_object_new_string(
            r2_ci_meta_basis_state(m)==R2_CI_ORIGIN_CURRENT?"observed current":
            r2_ci_meta_basis_state(m)==R2_CI_ORIGIN_CHANGED?"changed":
            r2_ci_meta_basis_state(m)==R2_CI_ORIGIN_UNAVAILABLE?"unavailable":"not recorded")) &&
        !r2_ci_reasoning_json_add(root,"adoption_state",json_object_new_string(
            v->adoption.state==R2_CI_ADOPTION_CURRENT?"current working relation":
            v->adoption.state==R2_CI_ADOPTION_DISPUTED?"disputed":
            v->adoption.state==R2_CI_ADOPTION_RECONSIDER?"reconsider":"not adopted")) &&
        !r2_ci_reasoning_json_add(root,"learning_eligibility",json_object_new_string(
            r2_ci_meta_learning_label(r2_ci_meta_learning_eligibility(m)))) &&
        !r2_ci_reasoning_json_add(root,"classification_window_rows",json_object_new_int64((int64_t)m->evidence.records)) &&
        !r2_ci_reasoning_json_add(root,"older_classifications_not_reviewed",json_object_new_boolean(m->evidence.history_before!=0)) &&
        !r2_ci_reasoning_json_add(root,"historical_classifications",json_object_new_int64((int64_t)m->evidence.historical)) &&
        !r2_ci_reasoning_json_add(root,"observed_supporting_roots",json_object_new_int64((int64_t)m->evidence.supporting)) &&
        !r2_ci_reasoning_json_add(root,"supporting_roots_outside_endpoints",json_object_new_int64((int64_t)m->evidence.later_supporting)) &&
        !r2_ci_reasoning_json_add(root,"observed_contradicting_roots",json_object_new_int64((int64_t)m->evidence.contradicting)) &&
        !r2_ci_reasoning_json_add(root,"observed_mixed_roots",json_object_new_int64((int64_t)m->evidence.mixed));
    if(ok && v->cumulative.start) {
        struct json_object *coverage=json_object_new_object();
        size_t counts[5]={0};
        for(size_t i=0;i<sources->count;i++) if(v->cumulative.assessed[i])
            counts[v->cumulative.assessed[i]]++;
        ok=coverage &&
            !r2_ci_reasoning_json_add(coverage,"session_start",json_object_new_int64(v->cumulative.start)) &&
            !r2_ci_reasoning_json_add(coverage,"distinct_native_roots",json_object_new_int64((int64_t)v->cumulative.total)) &&
            !r2_ci_reasoning_json_add(coverage,"explicitly_assessed",json_object_new_int64((int64_t)v->cumulative.done)) &&
            !r2_ci_reasoning_json_add(coverage,"support",json_object_new_int64((int64_t)counts[R2_CI_ASSESS_SUPPORT])) &&
            !r2_ci_reasoning_json_add(coverage,"contradict",json_object_new_int64((int64_t)counts[R2_CI_ASSESS_CONTRADICT])) &&
            !r2_ci_reasoning_json_add(coverage,"irrelevant",json_object_new_int64((int64_t)counts[R2_CI_ASSESS_IRRELEVANT])) &&
            !r2_ci_reasoning_json_add(coverage,"uncertain",json_object_new_int64((int64_t)counts[R2_CI_ASSESS_UNCERTAIN])) &&
            !r2_ci_reasoning_json_add(coverage,"scope",json_object_new_string(
                "prior explicit assessments of exact revisions, not additional votes or authorization to adopt"));
        if(ok) {ok=!r2_ci_reasoning_json_add(root,"cumulative_review",coverage);coverage=NULL;}
        if(coverage) json_object_put(coverage);
    }
    if(ok && (sources->history_before || sources->comparison_older)) {
        const R2CIInventoryState *i=&s->review.inventory;
        struct json_object *catalog=json_object_new_object();
        ok=catalog &&
            !r2_ci_reasoning_json_add(catalog,"complete_observed_inventory",json_object_new_boolean(i->complete)) &&
            !r2_ci_reasoning_json_add(catalog,"scope",json_object_new_string(
                "dependency catalog only; not freshly resolved utterances or completed semantic review"));
        if(ok && i->complete) ok=
            !r2_ci_reasoning_json_add(catalog,"epoch",json_object_new_int64(i->boundary.epoch)) &&
            !r2_ci_reasoning_json_add(catalog,"classification_rows",json_object_new_int64(i->classified)) &&
            !r2_ci_reasoning_json_add(catalog,"comparison_rows",json_object_new_int64(i->cues)) &&
            !r2_ci_reasoning_json_add(catalog,"distinct_dependencies",json_object_new_int64(i->sources)) &&
            !r2_ci_reasoning_json_add(catalog,"distinct_life_log_roots",json_object_new_int64(i->roots));
        if(ok && i->complete) {
            const R2CIInventoryNativeState *n=&s->review.native_inventory;
            ok=!r2_ci_reasoning_json_add(catalog,"native_sweep_validated",json_object_new_boolean(n->phase==R2_CI_INV_NATIVE_COMPLETE));
            if(ok && n->phase==R2_CI_INV_NATIVE_COMPLETE) ok=
                !r2_ci_reasoning_json_add(catalog,"native_dependencies_attempted",json_object_new_int64(n->visited)) &&
                !r2_ci_reasoning_json_add(catalog,"native_dependencies_current",json_object_new_int64(n->current)) &&
                !r2_ci_reasoning_json_add(catalog,"admissible_life_log_roots",json_object_new_int64(n->current_text)) &&
                !r2_ci_reasoning_json_add(catalog,"native_sweep_scope",json_object_new_string(
                    "sequential reads validated against one observed registry epoch; not semantic review or simultaneous native snapshot"));
        }
        if(ok) {ok=!r2_ci_reasoning_json_add(root,"extended_inventory",catalog);catalog=NULL;}
        if(catalog) json_object_put(catalog);
    }
    if(ok && m->whole_history.complete) {
        const R2CIHistoryReduction *w=&m->whole_history;
        struct json_object *history=json_object_new_object();
        ok=history &&
            !r2_ci_reasoning_json_add(history,"scope",json_object_new_string("whole observed classification ledger; not fresh native source text")) &&
            !r2_ci_reasoning_json_add(history,"rows",json_object_new_int64(w->visited)) &&
            !r2_ci_reasoning_json_add(history,"historical",json_object_new_int64(w->historical)) &&
            !r2_ci_reasoning_json_add(history,"stale",json_object_new_int64(w->stale)) &&
            !r2_ci_reasoning_json_add(history,"unavailable",json_object_new_int64(w->unavailable)) &&
            !r2_ci_reasoning_json_add(history,"supporting_roots",json_object_new_int64(w->supporting)) &&
            !r2_ci_reasoning_json_add(history,"contradicting_roots",json_object_new_int64(w->contradicting)) &&
            !r2_ci_reasoning_json_add(history,"mixed_roots",json_object_new_int64(w->mixed));
        if(ok) {ok=!r2_ci_reasoning_json_add(root,"whole_history_observed_reduction",history);history=NULL;}
        if(history) json_object_put(history);
    }
    for(size_t i=0;ok && i<v->count;i++) {
        struct json_object *row=json_object_new_object();
        const R2CIReasoningSource *a=&v->items[i];
        ok=row && !r2_ci_reasoning_json_add(row,"slot",json_object_new_int((int)i+1)) &&
            !r2_ci_reasoning_json_add(row,"native_event",json_object_new_int64(a->receipt.key.id)) &&
            !r2_ci_reasoning_json_add(row,"source_revision",json_object_new_int64(a->receipt.revision)) &&
            !r2_ci_reasoning_json_add(row,"retrieval_comparison",json_object_new_boolean(
                (sources->sources[a->position].roles & R2_CI_CONCEPT_COMPARISON)!=0)) &&
            !r2_ci_reasoning_json_add(row,"rotating_comparison",json_object_new_boolean(
                (sources->sources[a->position].roles & R2_CI_CONCEPT_ROTATING_COMPARISON)!=0)) &&
            !r2_ci_reasoning_json_add(row,"proposal_endpoint",json_object_new_boolean(
                (sources->sources[a->position].roles & (R2_CI_CONCEPT_SUBJECT|R2_CI_CONCEPT_OBJECT))!=0)) &&
            !r2_ci_reasoning_json_add(row,"proposal_role",json_object_new_string(
                v->endpoint_slots[0]==i+1 && v->endpoint_slots[1]==i+1?"both":
                v->endpoint_slots[0]==i+1?"subject":v->endpoint_slots[1]==i+1?"object":"none")) &&
            !r2_ci_reasoning_json_add(row,"user_text",json_object_new_string_len(a->text,(int)a->length));
        if(ok && v->cumulative.start)
            ok=!r2_ci_reasoning_json_add(row,"cumulative_assessment",json_object_new_string(
                r2_ci_assessment_label(v->cumulative.assessed[a->position])));
        if(ok) ok=!r2_ci_reasoning_history_json(row,sources,&a->receipt);
        if(ok && !json_object_array_add(rows,row)) row=NULL;
        else ok=0;
        if(row) json_object_put(row);
    }
    if(ok) ok=!r2_ci_reasoning_omitted_history_json(root,v,s);
    if(ok && sources->comparison_selected.id) {
        int supplied=0;
        for(size_t i=0;i<v->count;i++)
            if(r2_evidence_key_equal(&sources->comparison_selected.key,&v->items[i].receipt.key)) supplied=1;
        ok=!r2_ci_reasoning_json_add(root,"selected_comparison_cue",json_object_new_int64(sources->comparison_selected.id)) &&
            !r2_ci_reasoning_json_add(root,"comparison_attention",json_object_new_string(
                supplied?"supplied utterance":v->comparison_gap==R2_CI_ATTENTION_UNAVAILABLE?"source unavailable":
                v->comparison_gap==R2_CI_ATTENTION_NO_TEXT?"no admissible utterance":"not supplied within this input budget"));
    }
    if(ok) {
        /* The helper consumes rows on both success and failure. */
        ok=!r2_ci_reasoning_json_add(root,"utterances",rows);rows=NULL;
    }
    /* A complete assessment session may offer one exact synthesis page.
       The original utterances remain required; remove this optional
       page as a whole when it cannot fit. */
    int synthesis_visible=0;
    if(ok && v->synthesis.start) {
        struct json_object *stage=json_object_new_object(),*page=json_object_new_array();
        ok=stage && page &&
            !r2_ci_reasoning_json_add(stage,"integrated_rationales",json_object_new_int64((int64_t)v->synthesis.after)) &&
            !r2_ci_reasoning_json_add(stage,"total_rationales",json_object_new_int64((int64_t)v->synthesis.total)) &&
            !r2_ci_reasoning_json_add(stage,"complete",json_object_new_boolean(!v->synthesis.count)) &&
            !r2_ci_reasoning_json_add(stage,"adoption_available",json_object_new_boolean(v->cumulative_adopt_allowed)) &&
            !r2_ci_reasoning_json_add(stage,"previous_synthesis",json_object_new_string(v->synthesis.prior_note)) &&
            !r2_ci_reasoning_json_add(stage,"scope",json_object_new_string("prior attributed interpretations, not new native evidence or authorization to adopt"));
        for(size_t i=0;ok && i<v->synthesis.count;i++) {
            const R2CICumulativeRationale *a=&v->synthesis.page[i];
            struct json_object *row=json_object_new_object();
            ok=row &&
                !r2_ci_reasoning_json_add(row,"native_event",json_object_new_int64(a->key.id)) &&
                !r2_ci_reasoning_json_add(row,"reasoning_receipt",json_object_new_int64(a->ref.receipt)) &&
                !r2_ci_reasoning_json_add(row,"assessment_slot",json_object_new_int64((int64_t)a->ref.slot)) &&
                !r2_ci_reasoning_json_add(row,"kind",json_object_new_string(r2_ci_assessment_label(a->assessment.kind))) &&
                !r2_ci_reasoning_json_add(row,"prior_interpretation",json_object_new_string(a->assessment.note));
            if(ok && !json_object_array_add(page,row)) row=NULL;else ok=0;
            if(row) json_object_put(row);
        }
        if(ok) {ok=!r2_ci_reasoning_json_add(stage,"next_rationales",page);page=NULL;}
        if(ok) {ok=!r2_ci_reasoning_json_add(root,"cumulative_synthesis",stage);stage=NULL;}
        if(page) json_object_put(page);
        if(stage) json_object_put(stage);
        if(ok) {
            const char *with_page=json_object_to_json_string_ext(root,JSON_C_TO_STRING_PLAIN);
            if(!with_page) ok=0;
            else if(strlen(with_page)>R2_CI_REASON_JSON_BYTES) {
                json_object_object_del(root,"cumulative_synthesis");v->cumulative_adopt_allowed=0;
            }
            else {synthesis_visible=1;v->synthesis_available=v->synthesis.count!=0;}
        }
    }
    /* A bounded excerpt of prior rationale, explicitly historical. Keep
       it separate from native utterances; omit the whole optional excerpt
       if it cannot fit without displacing required input. */
    if(ok && !synthesis_visible && v->cumulative.recent_count) {
        struct json_object *recent=json_object_new_array();
        if(!recent) ok=0;
        for(size_t i=0;ok && i<v->cumulative.recent_count;i++) {
            const R2CICumulativeRationale *a=&v->cumulative.recent[i];
            struct json_object *row=json_object_new_object();
            ok=row &&
                !r2_ci_reasoning_json_add(row,"native_event",json_object_new_int64(a->key.id)) &&
                !r2_ci_reasoning_json_add(row,"reasoning_receipt",json_object_new_int64(a->ref.receipt)) &&
                !r2_ci_reasoning_json_add(row,"kind",json_object_new_string(r2_ci_assessment_label(a->assessment.kind))) &&
                !r2_ci_reasoning_json_add(row,"prior_interpretation",json_object_new_string(a->assessment.note));
            if(ok && !json_object_array_add(recent,row)) row=NULL;else ok=0;
            if(row) json_object_put(row);
        }
        if(ok) {ok=!r2_ci_reasoning_json_add(root,"recent_cumulative_rationales",recent);recent=NULL;}
        if(recent) json_object_put(recent);
        if(ok) {
            const char *with_notes=json_object_to_json_string_ext(root,JSON_C_TO_STRING_PLAIN);
            if(!with_notes) ok=0;
            else if(strlen(with_notes)>R2_CI_REASON_JSON_BYTES)
                json_object_object_del(root,"recent_cumulative_rationales");
        }
    }
    if(ok) ok=!r2_ci_reasoning_extended_json(root,v);
    if(ok) {
        const char *text=json_object_to_json_string_ext(root,JSON_C_TO_STRING_PLAIN);
        size_t n=text?strlen(text):0;
        if(!n || n>R2_CI_REASON_JSON_BYTES) ok=0;
        else {
            v->json=malloc(n+1);
            if(v->json) memcpy(v->json,text,n+1);else ok=0;
        }
    }
    if(rows) json_object_put(rows);
    if(root) json_object_put(root);
    return ok?0:-1;
}

/* Mark only a scoped root for which retrieval was actually unsuccessful.
 * A root left unread because the input budget is full remains unconsumed. */
static inline void r2_ci_reasoning_note_gap(R2CIReasoningInput *v,const R2CIConceptSources *s,
    const R2EvidenceKey *key,R2CIAttentionGap reason)
{
    if(s->comparison_selected.id && r2_evidence_key_equal(key,&s->comparison_selected.key)) v->comparison_gap=reason;
    if(!s->rotation_epoch) return;
    for(size_t i=0;i<R2_CI_HISTORY_FOCUS_MAX;i++)
        if(s->rotation_roots[i] && s->focus_rows[i].id &&
            r2_evidence_key_equal(key,&s->focus_rows[i].lineage.root.key)) v->gaps[i]=reason;
}


typedef R2CIConceptRefreshResult (*R2CIReasoningPayload)(const void *,size_t,
    R2CISourceReader,void *,R2EvidenceScopedPage *);
typedef int (*R2CIReasoningGapRecord)(const void *,size_t,R2CIExtendedGapReason);

/* The prepared plans own no allocations. Transfer only a complete
 * bounded set of actual utterances to the caller. Storage-specific
 * adapters own the fresh payload and deterministic gap transactions. */
static inline int r2_ci_reasoning_collect(const R2CIConceptSelection *s,
    R2CIReasoningPayload payload,R2CIReasoningGapRecord gap_record,const void *context,
    R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,R2CIReasoningInput *out)
{
    if(!s || !payload || !gap_record || !read || !out || out->count || out->json ||
        out->total!=s->refresh.sources.count || out->total>R2_CI_CONCEPT_SOURCE_MAX || s->version<=0)
        return -1;
    R2CIReasoningInput v=*out;
    for(size_t i=0;i<v.total;i++) {
        const R2CIConceptObservation *o=&s->refresh.observations[i];
        if(!o->exact_observation || o->status!=R2_CI_RESOLVED) {
            r2_ci_reasoning_note_gap(&v,&s->refresh.sources,&s->refresh.sources.sources[i].key,R2_CI_ATTENTION_UNAVAILABLE);
            if(s->refresh.sources.sources[i].roles&R2_CI_CONCEPT_EXTENDED_ROOT) {
                R2CIExtendedGapReason gap=r2_ci_extended_resolution_gap(o->status);
                if(!gap) return -1;
                if(yield && yield(yield_ctx)) return R2_CI_REASON_YIELDED;
                return gap_record(context,i,gap)?-1:R2_CI_REASON_GAP_COMMITTED;
            }
        }
    }
    size_t order[R2_CI_CONCEPT_SOURCE_MAX],n=0,priority=SIZE_MAX,older=SIZE_MAX;
    /* Preserve the three-slot receipt contract. Give one historical
       root first opportunity and rotate categories on later checkpoints.
       This is bounded selection, not a claim that every old root has
       received semantic review. Unavailable payloads remain omitted. */
    for(size_t k=0;k<R2_CI_HISTORY_FOCUS_MAX && older==SIZE_MAX;k++) {
        size_t kind=((size_t)(s->version-1)%R2_CI_HISTORY_FOCUS_MAX+k)%R2_CI_HISTORY_FOCUS_MAX;
        const R2CIHistoryRow *row=&s->refresh.sources.focus_rows[kind];
        if(!row->id) continue;
        for(size_t i=0;i<v.total;i++) if(
            (s->refresh.sources.sources[i].roles&R2_CI_CONCEPT_OLDER_ROOT) &&
            r2_evidence_key_equal(&s->refresh.sources.sources[i].key,&row->lineage.root.key) &&
            s->refresh.observations[i].exact_observation &&
            s->refresh.observations[i].status==R2_CI_RESOLVED) {older=i;break;}
    }
    /* The explicit comparison cursor has its own slot opportunity even
       when this source has a prior classification. If it coincides with
       historical attention, one actual utterance satisfies both. */
    for(size_t i=0;i<v.total;i++) if(i!=older &&
        (s->refresh.sources.sources[i].roles&R2_CI_CONCEPT_ROTATING_COMPARISON) &&
        s->refresh.observations[i].exact_observation &&
        s->refresh.observations[i].status==R2_CI_RESOLVED) {priority=i;break;}
    for(size_t i=0;priority==SIZE_MAX && i<v.total;i++) {
        unsigned roles=s->refresh.sources.sources[i].roles;
        if(i!=older && (roles&R2_CI_CONCEPT_COMPARISON) &&
            !(roles&(R2_CI_CONCEPT_EVIDENCE|R2_CI_CONCEPT_ROOT|R2_CI_CONCEPT_OLDER_EVIDENCE|R2_CI_CONCEPT_OLDER_ROOT)) &&
            s->refresh.observations[i].exact_observation &&
            s->refresh.observations[i].status==R2_CI_RESOLVED) {priority=i;break;}
    }
    if(older!=SIZE_MAX) order[n++]=older;
    if(priority!=SIZE_MAX) order[n++]=priority;
    for(size_t i=0;i<v.total;i++) if(i!=priority && i!=older) order[n++]=i;
    /* Keep existing priority order within each group. Only an actual
       prior assessment, not a retrieval receipt, moves a root behind
       unassessed roots. No new inference budget or forced review. */
    if(v.cumulative.start && v.cumulative.done<v.cumulative.total) {
        size_t reordered[R2_CI_CONCEPT_SOURCE_MAX],used=0;
        for(int pass=0;pass<2;pass++) for(size_t k=0;k<n;k++) {
            size_t pos=order[k];
            if((v.cumulative.assessed[pos]!=R2_CI_ASSESS_NONE)==pass) reordered[used++]=pos;
        }
        memcpy(order,reordered,n*sizeof(order[0]));
    }
    if(v.extended.next.ref) {
        for(size_t k=0;k<n;k++) if(r2_evidence_key_equal(&v.extended.next.key,&s->refresh.sources.sources[order[k]].key)) {
            size_t pos=order[k];memmove(order+1,order,k*sizeof(order[0]));order[0]=pos;break;
        }
    }
    /* Leave room for the actual synthesis page without increasing the
       existing input budget; ordinary/assessment turns keep three slots. */
    size_t reads=0,slot_limit=v.extended_synthesis.count?1:R2_CI_REASON_INPUT_MAX;
    for(size_t k=0;k<n && v.count<slot_limit && reads<R2_CI_REASON_READ_MAX;k++) {
        size_t i=order[k];
        const R2CIConceptObservation *o=&s->refresh.observations[i];
        if(s->refresh.sources.sources[i].key.owner!=R2_EVIDENCE_LIFE_LOG ||
            !o->exact_observation || o->status!=R2_CI_RESOLVED) continue;
        if(yield && yield(yield_ctx)) {
            r2_ci_reasoning_input_release(&v);
            return R2_CI_REASON_YIELDED;
        }
        reads++;
        R2EvidenceScopedPage p={0};
        R2CIConceptRefreshResult rc=payload(context,i,read,source,&p);
        if(rc!=R2_CI_CONCEPT_REFRESH_COMPLETE) {r2_evidence_scoped_release(&p);goto fail;}
        const R2EvidenceField *f=r2_ci_reasoning_user(p.page.records);
        if(r2_ci_reasoning_admissible_user(f)) {
            char *copy=malloc(f->length+1);
            if(!copy) {r2_evidence_scoped_release(&p);goto fail;}
            memcpy(copy,f->bytes,f->length);copy[f->length]=0;
            v.items[v.count++]=(R2CIReasoningSource){i,f->length,o->receipt,copy};
        } else {
            r2_ci_reasoning_note_gap(&v,&s->refresh.sources,&o->receipt.key,R2_CI_ATTENTION_NO_TEXT);
            if(s->refresh.sources.sources[i].roles&R2_CI_CONCEPT_EXTENDED_ROOT) {
                R2CIExtendedGapReason gap=!f?R2_CI_EXT_GAP_NO_TEXT:
                    f->length>R2_CI_REASON_SOURCE_BYTES?R2_CI_EXT_GAP_OVERSIZE:R2_CI_EXT_GAP_INVALID_TEXT;
                r2_evidence_scoped_release(&p);
                r2_ci_reasoning_input_release(&v);
                if(yield && yield(yield_ctx)) return R2_CI_REASON_YIELDED;
                return gap_record(context,i,gap)?-1:R2_CI_REASON_GAP_COMMITTED;
            }
        }
        r2_evidence_scoped_release(&p);
    }
    if(!v.count) {r2_ci_reasoning_input_release(&v);return 0;}
    R2CIRevision considered[R2_CI_REASON_INPUT_MAX]={0};
    for(size_t i=0;i<v.count;i++) {
        considered[i]=v.items[i].receipt;
        if(v.extended.next.ref && r2_evidence_key_equal(&v.extended.next.key,&considered[i].key)) v.extended_slot=i+1;
        unsigned roles=s->refresh.sources.sources[v.items[i].position].roles;
        if(roles&R2_CI_CONCEPT_SUBJECT) v.endpoint_slots[0]=i+1;
        if(roles&R2_CI_CONCEPT_OBJECT) v.endpoint_slots[1]=i+1;
    }
    *out=v;return 1;
fail:
    r2_ci_reasoning_input_release(&v);return -1;
}

typedef struct {
    const R2CICoordinator *binding;
    sqlite3 *work,*queue,*index;
    const R2CIConceptSelection *selection;
} R2CIReasoningLegacyInput;

static inline R2CIConceptRefreshResult r2_ci_reasoning_legacy_payload(const void *context,size_t position,
    R2CISourceReader read,void *source,R2EvidenceScopedPage *out)
{
    const R2CIReasoningLegacyInput *b=context;
    return r2_ci_concept_selection_payload(b->binding,b->work,b->queue,b->index,b->selection,position,read,source,out);
}

static inline int r2_ci_reasoning_legacy_gap(const void *context,size_t position,R2CIExtendedGapReason reason)
{
    const R2CIReasoningLegacyInput *b=context;
    return r2_ci_concept_selection_record_gap(b->binding,b->work,b->queue,b->index,b->selection,position,reason);
}

/* 2 observed gap committed, 1 input prepared, 0 no admissible utterance,
 * -1 changed selection, invalid input or allocation failure, -2 foreground yield.
 * Larger proposals remain in the durable continuation, not discarded. */
static inline int r2_ci_reasoning_input(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,const R2CIConceptSelection *s,
    R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,R2CIReasoningInput *out)
{
    if(!out) return -1;
    *out=(R2CIReasoningInput){0};
    if(!s || s->result!=R2_CI_CONCEPT_REFRESH_COMPLETE || !read ||
        r2_ci_concept_selection_current(binding,work,queue,index,s)!=R2_CI_CONCEPT_REFRESH_PROGRESS) return -1;
    R2CIThread t={0};
    if(r2_ci_thread_load(work,s->thread,&t)!=1 || t.version!=s->version ||
        !r2_ci_concept_selection_thread_same(&s->base,&t)) return -1;
    R2CIReasoningInput v={.thread=s->thread,.version=s->version,.base=s->base,.review=s->review,
        .scope=r2_ci_reasoning_scope(&s->refresh.sources),.total=s->refresh.sources.count};
    /* Reserve the first opportunity for a newly linked, unclassified
       experience. Preserve endpoints and existing source order after
       it. A bounded inference is not exhaustive comparison coverage. */
    if(v.total>R2_CI_CONCEPT_SOURCE_MAX || r2_ci_cumulative_plan(work,s,&v.cumulative)<0) return -1;
    if(v.cumulative.start && v.cumulative.done==v.cumulative.total &&
        r2_ci_synthesis_plan(work,s,&v.cumulative,&v.synthesis)<0) return -1;
    int extended=r2_ci_extended_attention(work,index,s->thread,s->version,&s->review,&v.extended);
    if(extended<0 || extended==R2_CI_EXT_PROGRESS_PENDING ||
        !r2_ci_extended_attention_same(&v.extended,&s->extended)) return -1;
    if(extended==1 && !v.extended.next.ref && !v.extended.progress.gaps && !v.extended.progress.deferred &&
        r2_ci_extended_synthesis_plan(work,&v.extended.progress,s->version,&v.extended_synthesis)!=1) return -1;
    R2CIReasoningLegacyInput context={binding,work,queue,index,s};
    int collected=r2_ci_reasoning_collect(s,r2_ci_reasoning_legacy_payload,r2_ci_reasoning_legacy_gap,
        &context,read,source,yield,yield_ctx,&v);
    if(collected!=1) return collected;
    R2CIRevision considered[R2_CI_REASON_INPUT_MAX]={0};
    for(size_t i=0;i<v.count;i++) considered[i]=v.items[i].receipt;
    if(v.extended.progress.retry.version && v.extended_slot &&
        r2_ci_extended_prior_read(work,&v.extended.progress,&v.review,&v.extended.next,
            &considered[v.extended_slot-1],&v.extended_prior)!=1) goto fail;
    v.reaffirm_allowed=!s->refresh.sources.history_before && !s->refresh.sources.comparison_pending &&
        !s->refresh.sources.comparison_older && v.endpoint_slots[0] && v.endpoint_slots[1] &&
        v.endpoint_slots[0]!=v.endpoint_slots[1] && r2_ci_meta_basis_state(&s->review.review)!=R2_CI_ORIGIN_CURRENT;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) goto fail;
    R2CIConceptReview current={0};
    int ok=r2_ci_concept_review_tx(index,s->review.candidate,&current)==1 &&
        r2_ci_concept_same(&current,&s->review) && r2_ci_adoption_tx(index,&current,&v.adoption)>=0;
    if(r2_ci_finish(index,ok)) goto fail;
    v.adopt_allowed=v.adoption.state!=R2_CI_ADOPTION_CURRENT &&
        r2_ci_meta_learning_eligibility(&s->review.review)==R2_CI_LEARN_ELIGIBLE &&
        r2_ci_knowledge_complete_input(&s->refresh.sources,considered,v.count);
    if(v.adoption.state!=R2_CI_ADOPTION_CURRENT && v.synthesis.start && !v.synthesis.count &&
        v.synthesis.after==v.synthesis.total) {
        R2CICumulativeManifest manifest={0};
        int n=r2_ci_manifest_export(work,s,&manifest);
        if(n<0) goto fail;
        if(n==1 && r2_ci_manifest_eligible(&manifest,&current)) {
            v.cumulative_adopt_allowed=1;memcpy(v.manifest_digest,manifest.digest,32);
        }
    }
    if(v.adoption.state!=R2_CI_ADOPTION_CURRENT && v.extended.progress.session.start &&
        v.extended_synthesis.last.through==v.extended.progress.session.total) {
        int n=r2_ci_extended_offer(binding,work,queue,index,s->thread,s->version,&current,&v.extended_offer);
        if(n<0) goto fail;
        v.extended_adopt_allowed=n;
    }
    if(r2_ci_concept_selection_current(binding,work,queue,index,s)!=R2_CI_CONCEPT_REFRESH_PROGRESS ||
        r2_ci_reasoning_input_json(&v,s,&t)) goto fail;
    *out=v;return 1;
fail:
    r2_ci_reasoning_input_release(&v);return -1;
}

/* New optional knowledge decision. The legacy three-member response
 * remains valid; a classification and a knowledge decision cannot be
 * returned together. Endpoint quotes must refer to the directed roles. */
static inline int r2_ci_reasoning_parse_knowledge(const R2CIReasoningInput *in,
    struct json_object *obj,R2CIKnowledgeIntent *out)
{
    *out=(R2CIKnowledgeIntent){0};
    if(!obj || json_object_is_type(obj,json_type_null)) return 0;
    struct json_object *kind=NULL;
    if(!json_object_is_type(obj,json_type_object) ||
        !json_object_object_get_ex(obj,"kind",&kind) || !json_object_is_type(kind,json_type_string)) return -1;
    const char *name=json_object_get_string(kind);
    int n=json_object_get_string_len(kind);
    if(!name) return -1;
    if(n==5 && !memcmp(name,"adopt",5)) {
        if(!in->adopt_allowed || json_object_object_length(obj)!=1) return -1;
        out->kind=R2_CI_KNOWLEDGE_ADOPT;return 0;
    }
    if(n!=8 || memcmp(name,"reaffirm",8) || !in->reaffirm_allowed || json_object_object_length(obj)!=3) return -1;
    R2CIKnowledgeIntent v={.kind=R2_CI_KNOWLEDGE_REAFFIRM};
    const char *roles[]={"subject","object"};
    for(size_t i=0;i<2;i++) {
        struct json_object *endpoint=NULL,*slot=NULL,*quote=NULL;
        if(!json_object_object_get_ex(obj,roles[i],&endpoint) || !json_object_is_type(endpoint,json_type_object) ||
            json_object_object_length(endpoint)!=2 ||
            !json_object_object_get_ex(endpoint,"slot",&slot) || !json_object_is_type(slot,json_type_int) ||
            !json_object_object_get_ex(endpoint,"quote",&quote) || !json_object_is_type(quote,json_type_string)) return -1;
        int64_t pos=json_object_get_int64(slot);
        if(pos<=0 || (uint64_t)pos>in->count || (size_t)pos!=in->endpoint_slots[i]) return -1;
        const R2CIReasoningSource *a=&in->items[pos-1];
        const char *q=json_object_get_string(quote);int bytes=json_object_get_string_len(quote);
        R2EvidenceField field={.type=R2_EVIDENCE_TEXT,.bytes=(unsigned char *)a->text,.length=a->length};
        if(bytes<=0 || !q || !r2_input_is_utf8(q) || !r2_ci_reasoning_span(&field,q,(size_t)bytes,&v.offset[i])) return -1;
        v.slot[i]=(size_t)pos;v.length[i]=(size_t)bytes;
    }
    if(!r2_ci_knowledge_intent_valid(&v,in->count)) return -1;
    *out=v;return 0;
}

/* Optional explicit source-by-source evaluation. Only the actual supplied
 * slots may be assessed, once per unchanged session. The note is an
 * interpretation, never an independent observation or classification. */
static inline int r2_ci_reasoning_parse_assessments(const R2CIReasoningInput *in,
    struct json_object *array,R2CIAssessment out[R2_CI_CUMULATIVE_SLOTS])
{
    if(!array || json_object_is_type(array,json_type_null)) return 0;
    if(!in->cumulative.start || !json_object_is_type(array,json_type_array)) return -1;
    size_t n=json_object_array_length(array);
    if(!n || n>in->count) return -1;
    for(size_t i=0;i<n;i++) {
        struct json_object *row=json_object_array_get_idx(array,i),*slot=NULL,*kind=NULL,*note=NULL;
        if(!row || !json_object_is_type(row,json_type_object) || json_object_object_length(row)!=3 ||
            !json_object_object_get_ex(row,"slot",&slot) || !json_object_is_type(slot,json_type_int) ||
            !json_object_object_get_ex(row,"kind",&kind) || !json_object_is_type(kind,json_type_string) ||
            !json_object_object_get_ex(row,"note",&note) || !json_object_is_type(note,json_type_string)) return -1;
        int64_t pos=json_object_get_int64(slot);
        if(pos<=0 || (uint64_t)pos>in->count || out[pos-1].kind ||
            in->items[pos-1].position>=R2_CI_CONCEPT_SOURCE_MAX ||
            in->cumulative.assessed[in->items[pos-1].position]) return -1;
        const char *label=json_object_get_string(kind),*reason=json_object_get_string(note);
        int bytes=json_object_get_string_len(kind),length=json_object_get_string_len(note);
        if(!label || !reason || length<=0 || length>R2_CI_CUMULATIVE_NOTE ||
            memchr(reason,0,(size_t)length) || !r2_input_is_utf8(reason)) return -1;
        R2CIAssessmentKind matched=R2_CI_ASSESS_NONE;
        for(int k=R2_CI_ASSESS_SUPPORT;k<=R2_CI_ASSESS_UNCERTAIN;k++) {
            const char *known=r2_ci_assessment_label((R2CIAssessmentKind)k);
            if((size_t)bytes==strlen(known) && !memcmp(label,known,(size_t)bytes)) matched=(R2CIAssessmentKind)k;
        }
        if(!matched) return -1;
        out[pos-1].kind=matched;memcpy(out[pos-1].note,reason,(size_t)length);
    }
    return 0;
}

/* A synthesis choice may integrate exactly the supplied page, never
 * skip an unseen page or reinterpret its progress as adoption. */
static inline int r2_ci_reasoning_parse_synthesis(const R2CIReasoningInput *in,
    struct json_object *obj,char out[R2_CI_SYNTHESIS_NOTE+1])
{
    if(!obj || json_object_is_type(obj,json_type_null)) return 0;
    struct json_object *note=NULL;
    if(!in->synthesis_available || !in->synthesis.count ||
        !json_object_is_type(obj,json_type_object) || json_object_object_length(obj)!=1 ||
        !json_object_object_get_ex(obj,"note",&note) || !json_object_is_type(note,json_type_string)) return -1;
    const char *text=json_object_get_string(note);int length=json_object_get_string_len(note);
    if(!text || length<=0 || length>R2_CI_SYNTHESIS_NOTE ||
        memchr(text,0,(size_t)length) || !r2_input_is_utf8(text)) return -1;
    memcpy(out,text,(size_t)length);return 0;
}

/* The production caller uses the existing complete-JSON parser. Require
 * the typed result, not permissive conversion of numeric/string fields.
 * A classification must refer to a supplied source slot and an exact
 * nonempty substring of its original user utterance. This validates
 * attribution, not whether the model's semantic conclusion is correct. */
static inline int r2_ci_reasoning_parse_extended(const R2CIReasoningInput *in,struct json_object *review,
    struct json_object *synthesis,R2CIReasoningDecision *d)
{
    if(review && !json_object_is_type(review,json_type_null)) {
        struct json_object *slot=NULL,*kind=NULL,*note=NULL;
        if(!in->extended_slot || !json_object_is_type(review,json_type_object) || json_object_object_length(review)!=3 ||
            !json_object_object_get_ex(review,"slot",&slot) || !json_object_is_type(slot,json_type_int) ||
            !json_object_object_get_ex(review,"kind",&kind) || !json_object_is_type(kind,json_type_string) ||
            !json_object_object_get_ex(review,"note",&note) || !json_object_is_type(note,json_type_string) ||
            json_object_get_int64(slot)!=(int64_t)in->extended_slot) return -1;
        const char *label=json_object_get_string(kind),*text=json_object_get_string(note);
        int length=json_object_get_string_len(note),bytes=json_object_get_string_len(kind);
        if(!label || !text || length<=0 || length>R2_CI_EXTENDED_NOTE || memchr(text,0,(size_t)length) ||
            !r2_input_is_utf8(text)) return -1;
        if(bytes==5 && !memcmp(label,"defer",5)) {
            d->extended_deferred_slot=in->extended_slot;
            memcpy(d->extended_deferred_note,text,(size_t)length);
        } else {
            for(int k=R2_CI_ASSESS_SUPPORT;k<=R2_CI_ASSESS_UNCERTAIN;k++) {
                const char *known=r2_ci_assessment_label((R2CIAssessmentKind)k);
                if((size_t)bytes==strlen(known) && !memcmp(label,known,(size_t)bytes)) d->extended_assessment.kind=(R2CIAssessmentKind)k;
            }
            if(!d->extended_assessment.kind) return -1;
            d->extended_slot=in->extended_slot;memcpy(d->extended_assessment.note,text,(size_t)length);
        }
    }
    if(synthesis && !json_object_is_type(synthesis,json_type_null)) {
        struct json_object *note=NULL;
        if(!in->extended_synthesis_available || !json_object_is_type(synthesis,json_type_object) ||
            json_object_object_length(synthesis)!=1 || !json_object_object_get_ex(synthesis,"note",&note) ||
            !json_object_is_type(note,json_type_string)) return -1;
        const char *text=json_object_get_string(note);int length=json_object_get_string_len(note);
        if(!text || length<=0 || length>R2_CI_EXTENDED_SYNTH_NOTE || memchr(text,0,(size_t)length) ||
            !r2_input_is_utf8(text)) return -1;
        memcpy(d->extended_synthesis_note,text,(size_t)length);
    }
    return 0;
}
static inline int r2_ci_reasoning_parse(const R2CIReasoningInput *in,struct json_object *obj,
    R2CIReasoningDecision *out)
{
    if(!out) return -1;
    *out=(R2CIReasoningDecision){0};
    if(!in || !in->count || in->count>R2_CI_REASON_INPUT_MAX || !obj ||
        !json_object_is_type(obj,json_type_object) ||
        (json_object_object_length(obj)!=3 && json_object_object_length(obj)!=4)) return -1;
    struct json_object *wait=NULL,*note=NULL,*classification=NULL,*knowledge=NULL,*review=NULL,*synthesis=NULL,
        *extended_review=NULL,*extended_synthesis=NULL,*extended_retry=NULL;
    int has_retry=json_object_object_get_ex(obj,"extended_retry",&extended_retry);
    if(json_object_object_length(obj)==4 && !json_object_object_get_ex(obj,"knowledge",&knowledge) &&
        !json_object_object_get_ex(obj,"review",&review) && !json_object_object_get_ex(obj,"synthesis",&synthesis) &&
        !json_object_object_get_ex(obj,"extended_review",&extended_review) &&
        !json_object_object_get_ex(obj,"extended_synthesis",&extended_synthesis) && !has_retry) return -1;
    if(!json_object_object_get_ex(obj,"wait",&wait) || !json_object_is_type(wait,json_type_boolean) ||
        !json_object_object_get_ex(obj,"note",&note) || !json_object_is_type(note,json_type_string) ||
        !json_object_object_get_ex(obj,"classification",&classification)) return -1;
    R2CIReasoningDecision v={.wait=json_object_get_boolean(wait),.base=in->base,.scope=in->scope,.cumulative=in->cumulative,
        .synthesis=in->synthesis,.extended=in->extended,.extended_synthesis=in->extended_synthesis,
        .extended_prior=in->extended_prior,.considered_count=in->count};
    if(has_retry) {
        if(!in->extended_retry_available || !json_object_is_type(extended_retry,json_type_boolean) ||
            !json_object_get_boolean(extended_retry)) return -1;
        v.extended_retry=1;
    }
    memcpy(v.gaps,in->gaps,sizeof(v.gaps));v.comparison_gap=in->comparison_gap;
    for(size_t i=0;i<in->count;i++) v.considered[i]=in->items[i].receipt;
    const char *text=json_object_get_string(note);int n=json_object_get_string_len(note);
    if(!text || n<=0 || n>R2_CI_THREAD_NOTE || memchr(text,0,(size_t)n) || !r2_input_is_utf8(text)) return -1;
    memcpy(v.note,text,(size_t)n);
    if(classification && !json_object_is_type(classification,json_type_null)) {
        struct json_object *slot=NULL,*polarity=NULL,*quote=NULL;
        if(!json_object_is_type(classification,json_type_object) || json_object_object_length(classification)!=3 ||
            !json_object_object_get_ex(classification,"slot",&slot) || !json_object_is_type(slot,json_type_int) ||
            !json_object_object_get_ex(classification,"polarity",&polarity) || !json_object_is_type(polarity,json_type_int) ||
            !json_object_object_get_ex(classification,"quote",&quote) || !json_object_is_type(quote,json_type_string)) return -1;
        int64_t pos=json_object_get_int64(slot),pol=json_object_get_int64(polarity);
        if(pos<=0 || (uint64_t)pos>in->count || (pol!=1 && pol!=-1)) return -1;
        const R2CIReasoningSource *a=&in->items[pos-1];
        const char *q=json_object_get_string(quote);int bytes=json_object_get_string_len(quote);
        R2EvidenceField field={.type=R2_EVIDENCE_TEXT,.bytes=(unsigned char *)a->text,.length=a->length};
        if(bytes<=0 || !q || !r2_input_is_utf8(q) || !r2_ci_reasoning_span(&field,q,(size_t)bytes,&v.offset)) return -1;
        v.polarity=(int)pol;v.length=(size_t)bytes;v.source=a->receipt;
    }
    struct json_object *kind=NULL;
    int expanded=knowledge && json_object_is_type(knowledge,json_type_object) &&
        json_object_object_get_ex(knowledge,"kind",&kind) && json_object_is_type(kind,json_type_string) &&
        json_object_get_string_len(kind)==16 && !memcmp(json_object_get_string(kind),"adopt_cumulative",16);
    if(expanded) {
        if(!in->cumulative_adopt_allowed || json_object_object_length(knowledge)!=1) return -1;
        v.knowledge.kind=R2_CI_KNOWLEDGE_ADOPT;v.cumulative_adopt=1;
        memcpy(v.manifest_digest,in->manifest_digest,32);
    } else if(kind && json_object_is_type(kind,json_type_string) && json_object_get_string_len(kind)==14 &&
        !memcmp(json_object_get_string(kind),"adopt_extended",14)) {
        struct json_object *value=NULL;char expected[65];
        r2_ci_extended_seal_text(in->extended_offer.seal,expected);
        if(!in->extended_adopt_allowed || json_object_object_length(knowledge)!=2 ||
            !json_object_object_get_ex(knowledge,"seal",&value) || !json_object_is_type(value,json_type_string) ||
            json_object_get_string_len(value)!=64 || memcmp(expected,json_object_get_string(value),64)) return -1;
        v.extended_adopt=1;v.extended_offer=in->extended_offer;
    } else if(r2_ci_reasoning_parse_knowledge(in,knowledge,&v.knowledge)) return -1;
    if(r2_ci_reasoning_parse_assessments(in,review,v.assessments) ||
        r2_ci_reasoning_parse_synthesis(in,synthesis,v.synthesis_note) ||
        r2_ci_reasoning_parse_extended(in,extended_review,extended_synthesis,&v) || !r2_ci_reasoning_decision_valid(&v)) return -1;
    *out=v;return 0;
}

/* Recheck every utterance actually supplied to the model after inference.
 * A changed source is not substituted into the old reasoning result.
 * No model call or native owner lock spans a destination transaction. */
static inline int r2_ci_reasoning_input_current(const R2CICoordinator *binding,
    sqlite3 *work,sqlite3 *queue,sqlite3 *index,const R2CIConceptSelection *s,
    const R2CIReasoningInput *in,R2CISourceReader read,void *source)
{
    if(!s || !in || !read || !in->count || in->count>R2_CI_REASON_INPUT_MAX ||
        s->thread!=in->thread || s->version!=in->version || !r2_ci_concept_same(&s->review,&in->review)) return -1;
    if(!r2_ci_concept_selection_bases_same(&s->base,&in->base)) return 0;
    R2CIReasoningScope scope=r2_ci_reasoning_scope(&s->refresh.sources);
    if(!r2_ci_reasoning_scope_same(&scope,&in->scope)) return 0;
    R2CICumulativePlan cumulative={0};
    if(r2_ci_cumulative_plan(work,s,&cumulative)<0) return -1;
    if(!r2_ci_cumulative_same(&in->cumulative,&cumulative)) return 0;
    if(in->synthesis.start) {
        R2CISynthesisPlan synthesis={0};
        int n=r2_ci_synthesis_plan(work,s,&cumulative,&synthesis);
        if(n<0) return -1;
        if(n!=1 || !r2_ci_synthesis_same(&in->synthesis,&synthesis)) return 0;
    }
    if(in->extended.progress.session.start) {
        R2CIExtendedAttention current={0};
        int n=r2_ci_extended_attention(work,index,s->thread,s->version,&s->review,&current);
        if(n<0) return -1;
        if(n!=1 || !r2_ci_extended_attention_same(&current,&in->extended)) return 0;
        if(current.progress.retry.version && in->extended_slot) {
            R2CIExtendedPrior prior={0};
            if(in->extended_slot>in->count ||
                r2_ci_extended_prior_read(work,&current.progress,&s->review,&current.next,
                    &in->items[in->extended_slot-1].receipt,&prior)!=1) return -1;
            if(!r2_ci_extended_prior_same(&prior,&in->extended_prior)) return 0;
        }
        if(!current.next.ref && !current.progress.gaps && !current.progress.deferred) {
            R2CIExtendedSynthesisPlan plan={0};
            n=r2_ci_extended_synthesis_plan(work,&current.progress,s->version,&plan);
            if(n<0) return -1;
            if(n!=1 || !r2_ci_extended_synthesis_same(&plan,&in->extended_synthesis)) return 0;
        }
    }
    if(in->extended_adopt_allowed) {
        R2CIExtendedOffer current={0};
        int n=r2_ci_extended_offer(binding,work,queue,index,s->thread,s->version,&s->review,&current);
        if(n<0) return -1;
        if(n!=1 || memcmp(current.manifest,in->extended_offer.manifest,32) ||
            memcmp(current.seal,in->extended_offer.seal,32)) return 0;
    }
    if(in->cumulative_adopt_allowed) {
        R2CICumulativeManifest manifest={0};
        int n=r2_ci_manifest_export(work,s,&manifest);
        if(n<0) return -1;
        if(n!=1 || memcmp(manifest.digest,in->manifest_digest,32)) return 0;
    }
    for(size_t i=0;i<in->count;i++) {
        const R2CIReasoningSource *a=&in->items[i];
        if(a->position>=s->refresh.sources.count ||
            !s->refresh.observations[a->position].exact_observation ||
            !r2_ci_revision_matches(&a->receipt,&s->refresh.observations[a->position].receipt) ||
            a->receipt.observation!=s->refresh.observations[a->position].receipt.observation) return 0;
        R2EvidenceScopedPage p={0};
        R2CIConceptRefreshResult rc=r2_ci_concept_selection_payload(binding,work,queue,index,s,a->position,read,source,&p);
        const R2EvidenceField *f=rc==R2_CI_CONCEPT_REFRESH_COMPLETE?r2_ci_reasoning_user(p.page.records):NULL;
        int same=f && f->length==a->length && !memcmp(f->bytes,a->text,a->length);
        r2_evidence_scoped_release(&p);
        if(!same) return rc==R2_CI_CONCEPT_REFRESH_ERROR?-1:0;
    }
    return 1;
}
#endif
