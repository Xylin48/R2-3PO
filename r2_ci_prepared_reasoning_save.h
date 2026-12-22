#ifndef R2_CI_PREPARED_REASONING_SAVE_H
#define R2_CI_PREPARED_REASONING_SAVE_H
#include "r2_ci_prepared_reasoning_input.h"

/* Exact original append tables, not a general workspace writer.
 * The thread is updated by CAS; previous semantic receipts cannot be
 * updated or deleted. Allow only the named original epoch/identity
 * trigger programs to maintain their derived rows. */
static inline int r2_ci_prepared_reasoning_save_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedExtendedBuildGuard *g=context;
    if(r2_ci_prepared_extended_build_read_action(action,first,second)) return SQLITE_OK;
    if(g->work && first && schema && !strcmp(schema,"main")) {
        if(program && !strcmp(first,"ci_extended_review_edge_v1") &&
            ((action==SQLITE_INSERT && !strcmp(program,"ci_extended_review_edge_append")) ||
             (action==SQLITE_DELETE && (!strcmp(program,"ci_extended_review_edge_order") ||
                                        !strcmp(program,"ci_extended_review_edge_delete"))))) return SQLITE_OK;
        if(!program) {
            if(action==SQLITE_INSERT) {
                const char *tables[]={"ci_thread_dep","ci_concept_checkpoint","ci_concept_reasoning",
                    "ci_concept_reasoning_source","ci_concept_knowledge_intent","ci_cumulative_session",
                    "ci_cumulative_step","ci_cumulative_assessment","ci_cumulative_synthesis",
                    "ci_cumulative_synthesis_source","ci_cumulative_manifest","ci_cumulative_manifest_source",
                    "ci_cumulative_manifest_page","ci_extended_session","ci_extended_assessment",
                    "ci_extended_synthesis","ci_extended_deferred_v1","ci_extended_deferral_seal_v1",
                    "ci_extended_retry_v1","ci_extended_decision_v1","ci_concept_comparison_receipt",
                    "ci_concept_rotation_receipt","ci_concept_rotation_gap","ci_extended_progress_cache_v1"};
                for(size_t i=0;i<sizeof(tables)/sizeof(tables[0]);i++)
                    if(!sqlite3_stricmp(first,tables[i])) return SQLITE_OK;
            }
            if(action==SQLITE_DELETE && !sqlite3_stricmp(first,"ci_thread_dep")) return SQLITE_OK;
            if(action==SQLITE_UPDATE && !sqlite3_stricmp(first,"ci_thread") && second &&
                (!sqlite3_stricmp(second,"version") || !sqlite3_stricmp(second,"target") ||
                 !sqlite3_stricmp(second,"stage") || !sqlite3_stricmp(second,"state") ||
                 !sqlite3_stricmp(second,"note"))) return SQLITE_OK;
            if(action==SQLITE_UPDATE && !sqlite3_stricmp(first,"ci_extended_progress_cache_v1")) return SQLITE_OK;
        } else if(action==SQLITE_INSERT || action==SQLITE_UPDATE) {
            if(action==SQLITE_INSERT && !strcmp(program,"ci_cumulative_manifest_identity_capture") &&
                !sqlite3_stricmp(first,"ci_cumulative_manifest_identity")) return SQLITE_OK;
            if(!sqlite3_stricmp(first,"ci_extended_audit_epoch")) {
                const char *programs[]={"ci_concept_checkpoint_audit_i","ci_concept_reasoning_audit_i",
                    "ci_concept_reasoning_audit_replace_i","ci_concept_reasoning_source_audit_i",
                    "ci_concept_knowledge_intent_audit_i","ci_cumulative_assessment_audit_i",
                    "ci_cumulative_synthesis_audit_i","ci_extended_session_audit_i",
                    "ci_extended_assessment_audit_i","ci_extended_assessment_audit_replace_i",
                    "ci_extended_synthesis_audit_i","ci_extended_synthesis_audit_replace_i",
                    "ci_extended_deferred_v1_audit_i","ci_extended_deferred_v1_audit_replace_i",
                    "ci_concept_reasoning_deferred_audit_i","ci_concept_reasoning_source_deferred_audit_i",
                    "ci_concept_knowledge_intent_deferred_audit_i","ci_cumulative_assessment_deferred_audit_i",
                    "ci_cumulative_synthesis_deferred_audit_i","ci_extended_assessment_deferred_audit_i",
                    "ci_extended_synthesis_deferred_audit_i","ci_extended_deferral_seal_v1_deferred_audit_i"};
                for(size_t i=0;i<sizeof(programs)/sizeof(programs[0]);i++)
                    if(!strcmp(program,programs[i])) return SQLITE_OK;
            }
            if(!sqlite3_stricmp(first,"ci_extended_root_epoch_v1") &&
                (!strcmp(program,"ci_extended_assessment_root_epoch_i") ||
                 !strcmp(program,"ci_extended_assessment_root_epoch_replace_i") ||
                 !strcmp(program,"ci_extended_deferred_v1_root_epoch_i") ||
                 !strcmp(program,"ci_extended_deferred_v1_root_epoch_replace_i"))) return SQLITE_OK;
        }
    }
    g->denied=1;return SQLITE_DENY;
}
typedef struct {
    const R2CIConceptSelection *s;
    const R2CIReasoningInput *input;
    const R2CIReasoningDecision *decision;
    R2CIThread saved;
} R2CIPreparedReasoningSave;

static inline int r2_ci_prepared_reasoning_save_scoped_tx(R2CIPreparedConnections *p,void *context,
    const R2CIPreparedKnowledgeReadCut *cut)
{
    if(cut && (cut->manifest!=&p->manifest || cut->source!=p->episodic ||
        !r2_ci_prepared_knowledge_read_bound(p->knowledge,cut))) return -1;
    R2CIIndexBinding layout=cut?r2_ci_prepared_knowledge_read_bound:r2_ci_prepared_knowledge_bound_tx;
    const void *expected=cut?(const void *)cut:(const void *)&p->manifest;
    R2CIPreparedReasoningSave *c=context;
    const R2CIConceptSelection *s=c->s;
    const R2CIReasoningDecision *d=c->decision;
    const R2CIReasoningInput *in=c->input;
    if(!r2_ci_concept_selection_bases_same(&s->base,&in->base) ||
        !r2_ci_concept_selection_bases_same(&s->base,&d->base)) return 0;
    R2CIReasoningInput verified={0};
    R2CIPreparedReasoningPlan plan={.p=p,.s=s,.input=&verified,.status=R2_CI_PREPARED_REASON_INPUT_ERROR};
    int n=r2_ci_prepared_reasoning_plan_using_tx(&plan,layout,expected);
    if(n) return n<0?-1:0;
    R2CIReasoningScope scope=r2_ci_reasoning_scope(&s->refresh.sources);
    if(!r2_ci_reasoning_scope_same(&scope,&d->scope) ||
        !r2_ci_cumulative_same(&verified.cumulative,&in->cumulative) ||
        !r2_ci_synthesis_same(&verified.synthesis,&in->synthesis) ||
        !r2_ci_extended_attention_same(&verified.extended,&in->extended) ||
        !r2_ci_extended_synthesis_same(&verified.extended_synthesis,&in->extended_synthesis)) return 0;
    verified.count=in->count;
    for(size_t i=0;i<in->count;i++) {
        const R2CIReasoningSource *a=&in->items[i];
        if(a->position>=s->refresh.sources.count ||
            !s->refresh.observations[a->position].exact_observation ||
            !r2_ci_prepared_revision_equal(&a->receipt,&s->refresh.observations[a->position].receipt) ||
            !r2_ci_prepared_revision_equal(&a->receipt,&d->considered[i])) return 0;
        verified.items[i]=*a;
        unsigned roles=s->refresh.sources.sources[a->position].roles;
        if(roles&R2_CI_CONCEPT_SUBJECT) verified.endpoint_slots[0]=i+1;
        if(roles&R2_CI_CONCEPT_OBJECT) verified.endpoint_slots[1]=i+1;
        if(verified.extended.next.ref && r2_evidence_key_equal(&a->receipt.key,&verified.extended.next.key))
            verified.extended_slot=i+1;
    }
    plan.final=1;
    n=r2_ci_prepared_reasoning_plan_using_tx(&plan,layout,expected);
    if(n) return n<0?-1:0;
    /* Recompute eligibility, but do not add an option omitted by the
       original bounded JSON contract. The original parser already
       required the offered option and exact input slot/quote. */
    if((d->knowledge.kind==R2_CI_KNOWLEDGE_REAFFIRM && !verified.reaffirm_allowed) ||
        (d->knowledge.kind==R2_CI_KNOWLEDGE_ADOPT && !d->cumulative_adopt && !verified.adopt_allowed) ||
        (d->cumulative_adopt && (!verified.cumulative_adopt_allowed ||
         memcmp(verified.manifest_digest,d->manifest_digest,32))) ||
        (d->extended_adopt && (!verified.extended_adopt_allowed ||
         memcmp(verified.extended_offer.manifest,d->extended_offer.manifest,32) ||
         memcmp(verified.extended_offer.seal,d->extended_offer.seal,32))) ||
        !r2_ci_cumulative_assessments_valid(s,&verified.cumulative,d->considered,d->considered_count,d->assessments))
        return 0;
    if(d->extended_retry && !r2_ci_extended_retry_allowed(&verified.extended)) return 0;
    if(verified.extended.progress.retry.version && (d->extended_slot || d->extended_deferred_slot) &&
        !r2_ci_extended_prior_same(&verified.extended_prior,&d->extended_prior)) return 0;
    if((d->extended_slot || d->extended_deferred_slot) &&
        (d->extended_slot?d->extended_slot:d->extended_deferred_slot)!=verified.extended_slot) return 0;
    R2CICoordinator binding=r2_ci_prepared_extended_binding(&p->manifest);
    R2CIConceptContinuation continuation={0};
    if(r2_ci_concept_continuation_work_tx(&binding,p->work,s->thread,&continuation)!=1 ||
        !r2_ci_thread_equal(&continuation.thread,&plan.thread)) return -1;
    R2CIThread next=plan.thread;
    if(next.version!=s->version || next.stage==INT64_MAX || next.state>=R2_CI_THREAD_COMPLETED) return 0;
    next.stage++;next.state=d->wait?R2_CI_THREAD_WAITING:R2_CI_THREAD_SUSPENDED;
    memcpy(next.note,d->note,strlen(d->note)+1);
    for(size_t j=0;j<d->considered_count;j++) {
        const R2CIRevision *v=&d->considered[j];
        size_t i=0;for(;i<next.count;i++) if(r2_evidence_key_equal(&next.deps[i].key,&v->key)) break;
        if(i<next.count) next.deps[i]=*v;
        else if(next.count<R2_CI_THREAD_DEPS) next.deps[next.count++]=*v;
    }
    int64_t epoch=0;
    if(s->extended.progress.session.start && r2_ci_audit_epoch(p->work,s->thread,&epoch)) return -1;
    R2CIReasoningAppendContext append={.decision=d,.sources=&s->refresh.sources,.selection=s,
        .cumulative=&verified.cumulative,.extended_epoch=epoch,.names=R2_CI_STAGE_NAMES_LEGACY};
    R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(&p->manifest);
    R2CIConceptResult result=r2_ci_concept_checkpoint_save_owned_tx(&binding,p->work,p->knowledge,
        &s->review,&continuation.saved,&next,layout,expected,&tokens,
        r2_ci_reasoning_append_scoped,&append,&c->saved);
    return result==R2_CI_CONCEPT_OK?1:result==R2_CI_CONCEPT_RETRY?0:-1;
}

static inline int r2_ci_prepared_reasoning_save_tx(R2CIPreparedConnections *p,void *context)
{return r2_ci_prepared_reasoning_save_scoped_tx(p,context,NULL);}

/* The original attention-gap decision must still match its selected
 * source. A resolved but inadmissible utterance is re-read, not assumed
 * to be absent merely because it was omitted by the input budget. */
static inline R2CIPreparedReasonInputStatus r2_ci_prepared_reasoning_gap_check(R2CIPreparedConnections *p,
    const size_t quota[5],const R2CIConceptSelection *s,const R2CIReasoningDecision *d,
    const R2EvidenceKey *key,R2CIAttentionGap gap,R2CISourceReader read,void *native)
{
    for(size_t i=0;i<d->considered_count;i++)
        if(r2_evidence_key_equal(key,&d->considered[i].key)) return R2_CI_PREPARED_REASON_INPUT_ERROR;
    size_t pos=0;
    for(;pos<s->refresh.sources.count;pos++)
        if(r2_evidence_key_equal(key,&s->refresh.sources.sources[pos].key)) break;
    if(pos==s->refresh.sources.count) return R2_CI_PREPARED_REASON_INPUT_ERROR;
    const R2CIConceptObservation *o=&s->refresh.observations[pos];
    int resolved=o->exact_observation && o->status==R2_CI_RESOLVED;
    if(gap==R2_CI_ATTENTION_UNAVAILABLE)
        return resolved?R2_CI_PREPARED_REASON_INPUT_RETRY:R2_CI_PREPARED_REASON_INPUT_READY;
    if(gap!=R2_CI_ATTENTION_NO_TEXT) return R2_CI_PREPARED_REASON_INPUT_ERROR;
    if(!resolved) return R2_CI_PREPARED_REASON_INPUT_RETRY;
    R2EvidenceScopedPage page={0};
    R2CIPreparedConceptStatus rc=r2_ci_prepared_selection_payload(p,quota,s,pos,read,native,&page);
    int admitted=rc==R2_CI_PREPARED_CONCEPT_COMPLETE &&
        r2_ci_reasoning_admissible_user(r2_ci_reasoning_user(page.page.records));
    r2_evidence_scoped_release(&page);
    if(rc!=R2_CI_PREPARED_CONCEPT_COMPLETE) return r2_ci_prepared_reason_input_status(rc);
    return admitted?R2_CI_PREPARED_REASON_INPUT_RETRY:R2_CI_PREPARED_REASON_INPUT_READY;
}
typedef enum {
    R2_CI_PREPARED_REASON_SAVE_ERROR=-1,R2_CI_PREPARED_REASON_SAVE_RETRY=0,
    R2_CI_PREPARED_REASON_SAVE_COMMITTED,R2_CI_PREPARED_REASON_SAVE_PENDING,
    R2_CI_PREPARED_REASON_SAVE_RECOVERY_REQUIRED,R2_CI_PREPARED_REASON_SAVE_YIELDED
} R2CIPreparedReasonSaveStatus;
static inline R2CIPreparedReasonSaveStatus r2_ci_prepared_reason_save_status(R2CIPreparedReasonInputStatus rc)
{
    return rc==R2_CI_PREPARED_REASON_INPUT_ERROR?R2_CI_PREPARED_REASON_SAVE_ERROR:
        rc==R2_CI_PREPARED_REASON_INPUT_PENDING?R2_CI_PREPARED_REASON_SAVE_PENDING:
        rc==R2_CI_PREPARED_REASON_INPUT_RECOVERY_REQUIRED?R2_CI_PREPARED_REASON_SAVE_RECOVERY_REQUIRED:
        rc==R2_CI_PREPARED_REASON_INPUT_YIELDED?R2_CI_PREPARED_REASON_SAVE_YIELDED:R2_CI_PREPARED_REASON_SAVE_RETRY;
}
/* Accept the actual returned JSON, not a fabricated receipt. Re-read
 * each original utterance outside all derived locks and compare the
 * full text, preserving the inference-time observation and quote span.
 * The final transaction rechecks selection/plan before the original
 * checkpoint CAS and original append. No native/model callback runs
 * inside the workspace writer. */
static inline R2CIPreparedReasonSaveStatus r2_ci_prepared_reasoning_accept(R2CIPreparedConnections *p,
    const size_t quota[5],const R2CIConceptSelection *s,const R2CIReasoningInput *in,struct json_object *response,
    R2CISourceReader read,void *native,R2CIYield yield,void *yield_context,R2CIThread *out)
{
    if(!out) return R2_CI_PREPARED_REASON_SAVE_ERROR;
    *out=(R2CIThread){0};
    if(!quota || !s || !in || !read || !response || !in->json ||
        s->result!=R2_CI_CONCEPT_REFRESH_COMPLETE || !in->count || in->count>R2_CI_REASON_INPUT_MAX ||
        s->thread!=in->thread || s->version!=in->version || !r2_ci_concept_same(&s->review,&in->review) ||
        !r2_ci_prepared_concept_bound(p,&s->refresh)) return R2_CI_PREPARED_REASON_SAVE_ERROR;
    if(!r2_ci_concept_selection_bases_same(&s->base,&in->base)) return R2_CI_PREPARED_REASON_SAVE_RETRY;
    if(yield && yield(yield_context)) return R2_CI_PREPARED_REASON_SAVE_YIELDED;
    for(size_t i=0;i<in->count;i++) if(!in->items[i].text || !in->items[i].length ||
        in->items[i].length>R2_CI_REASON_SOURCE_BYTES || in->items[i].position>=s->refresh.sources.count)
        return R2_CI_PREPARED_REASON_SAVE_ERROR;
    R2CIReasoningDecision d={0};
    if(r2_ci_reasoning_parse(in,response,&d)) return R2_CI_PREPARED_REASON_SAVE_ERROR;
    R2CIConceptReview current={0};
    R2CIPreparedConceptStatus check=r2_ci_prepared_selection_check(p,quota,s,1,&current);
    if(check!=R2_CI_PREPARED_CONCEPT_COMPLETE)
        return r2_ci_prepared_reason_save_status(r2_ci_prepared_reason_input_status(check));
    for(size_t i=0;i<in->count;i++) {
        if(yield && yield(yield_context)) return R2_CI_PREPARED_REASON_SAVE_YIELDED;
        const R2CIReasoningSource *a=&in->items[i];
        const R2CIConceptObservation *old=&s->refresh.observations[a->position];
        if(!old->exact_observation || !r2_ci_prepared_revision_equal(&old->receipt,&a->receipt))
            return R2_CI_PREPARED_REASON_SAVE_RETRY;
        R2EvidenceScopedPage page={0};
        check=r2_ci_prepared_selection_payload(p,quota,s,a->position,read,native,&page);
        const R2EvidenceField *f=check==R2_CI_PREPARED_CONCEPT_COMPLETE?r2_ci_reasoning_user(page.page.records):NULL;
        int same=r2_ci_reasoning_admissible_user(f) && f->length==a->length && !memcmp(f->bytes,a->text,a->length);
        r2_evidence_scoped_release(&page);
        if(check!=R2_CI_PREPARED_CONCEPT_COMPLETE)
            return r2_ci_prepared_reason_save_status(r2_ci_prepared_reason_input_status(check));
        if(!same) return R2_CI_PREPARED_REASON_SAVE_RETRY;
    }
    const R2CIConceptSources *sources=&s->refresh.sources;
    for(size_t i=0;i<R2_CI_HISTORY_FOCUS_MAX;i++) if(d.gaps[i]) {
        if(yield && yield(yield_context)) return R2_CI_PREPARED_REASON_SAVE_YIELDED;
        if(!sources->rotation_epoch || !sources->rotation_roots[i] || !sources->focus_rows[i].id)
            return R2_CI_PREPARED_REASON_SAVE_ERROR;
        R2CIPreparedReasonInputStatus n=r2_ci_prepared_reasoning_gap_check(p,quota,s,&d,
            &sources->focus_rows[i].lineage.root.key,d.gaps[i],read,native);
        if(n!=R2_CI_PREPARED_REASON_INPUT_READY) return r2_ci_prepared_reason_save_status(n);
    }
    if(d.comparison_gap) {
        if(yield && yield(yield_context)) return R2_CI_PREPARED_REASON_SAVE_YIELDED;
        if(!sources->comparison_requested || !sources->comparison_selected.id) return R2_CI_PREPARED_REASON_SAVE_ERROR;
        R2CIPreparedReasonInputStatus n=r2_ci_prepared_reasoning_gap_check(p,quota,s,&d,
            &sources->comparison_selected.key,d.comparison_gap,read,native);
        if(n!=R2_CI_PREPARED_REASON_INPUT_READY) return r2_ci_prepared_reason_save_status(n);
    }
    if(yield && yield(yield_context)) return R2_CI_PREPARED_REASON_SAVE_YIELDED;
    R2CIPreparedReasoningSave c={.s=s,.input=in,.decision=&d};
    R2CIPreparedReasonWorkStatus n=r2_ci_prepared_reasoning_work_scoped(p,quota,
        r2_ci_prepared_reasoning_save_scoped_tx,&c,r2_ci_prepared_reasoning_save_authorize,&c.saved);
    if(n==R2_CI_PREPARED_REASON_WORK_COMMITTED) {*out=c.saved;return R2_CI_PREPARED_REASON_SAVE_COMMITTED;}
    return n==R2_CI_PREPARED_REASON_WORK_RECOVERY_REQUIRED?R2_CI_PREPARED_REASON_SAVE_RECOVERY_REQUIRED:
        n==R2_CI_PREPARED_REASON_WORK_WAIT?R2_CI_PREPARED_REASON_SAVE_RETRY:R2_CI_PREPARED_REASON_SAVE_ERROR;
}
#endif
