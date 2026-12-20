#ifndef R2_CI_FORMATION_MODEL_H
#define R2_CI_FORMATION_MODEL_H
#include <json-c/json.h>
#include "r2_ci_formation_result.h"
#include "r2_ci_reasoning_model.h"

/* The model receives only the two exact utterances and their ordered
 * identities. Retrieval relevance is explicitly not a relationship.
 * These strings never enter the foreground conversation history. */
static inline char *r2_ci_formation_json_pair(const R2CIFormationOffer *offer,
    const char *prior,size_t prior_length,const char *turn,size_t turn_length)
{
    if(!r2_ci_formation_offer_valid(offer) || offer->state!=R2_CI_FORM_PENDING ||
        !prior || !turn || !prior_length || !turn_length ||
        prior_length>R2_CI_FORMATION_TEXT_BYTES || turn_length>R2_CI_FORMATION_TEXT_BYTES ||
        prior[prior_length] || turn[turn_length] || memchr(prior,0,prior_length) ||
        memchr(turn,0,turn_length) || !r2_input_is_utf8(prior) || !r2_input_is_utf8(turn)) return NULL;
    struct json_object *root=json_object_new_object();
    int ok=root && !r2_ci_reasoning_json_add(root,"prior_event",json_object_new_int64(offer->prior)) &&
        !r2_ci_reasoning_json_add(root,"prior_user_text",json_object_new_string_len(prior,(int)prior_length)) &&
        !r2_ci_reasoning_json_add(root,"current_event",json_object_new_int64(offer->turn)) &&
        !r2_ci_reasoning_json_add(root,"current_user_text",json_object_new_string_len(turn,(int)turn_length));
    char *result=NULL;
    if(ok) {
        const char *s=json_object_to_json_string_ext(root,JSON_C_TO_STRING_PLAIN);
        size_t n=s?strlen(s):0;
        /* The two admitted strings bound this object, even at six JSON
         * bytes per source byte. The host separately checks model context. */
        if(n) {
            result=malloc(n+1);
            if(result) memcpy(result,s,n+1);
        }
    }
    if(root) json_object_put(root);
    return result;
}
static inline char *r2_ci_formation_json(const R2CIFormationInput *in)
{
    if(!r2_ci_formation_input_valid(in)) return NULL;
    return r2_ci_formation_json_pair(&in->offer,in->user[0],in->lengths[0],
        in->user[1],in->lengths[1]);
}

/* Worst case: six JSON bytes per source byte, two positive int64 IDs,
 * four keys, punctuation. At a sufficiently large window no probe reads
 * are needed. Otherwise resolve exact native endpoints without publishing
 * a registry observation or claiming a revision receipt. The normal
 * preparation path still owns stale/invalid/oversized native disposition
 * and fresh receipt validation. No input bytes survive this probe. */
#define R2_CI_FORMATION_JSON_UPPER (12U*R2_CI_FORMATION_TEXT_BYTES+256U)
static inline R2CIFormationProbeResult r2_ci_formation_probe_context(
    const R2CIFormationOffer *offer,R2CISourceReader read,void *source,
    int (*yield)(void *),void *yield_ctx,size_t json_budget)
{
    if(!r2_ci_formation_offer_valid(offer) || offer->state!=R2_CI_FORM_PENDING || !read)
        return R2_CI_FORM_PROBE_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_FORM_PROBE_YIELD;
    if(json_budget>=R2_CI_FORMATION_JSON_UPPER) return R2_CI_FORM_PROBE_ALLOW;
    char text[2][R2_CI_FORMATION_TEXT_BYTES+1]={{0}};
    size_t lengths[2]={0};
    for(size_t i=0;i<2;i++) {
        if(yield && yield(yield_ctx)) return R2_CI_FORM_PROBE_YIELD;
        R2EvidenceKey key={offer->generation,R2_EVIDENCE_LIFE_LOG,i?offer->turn:offer->prior};
        R2EvidenceScopedPage page={0};
        R2CIResolution status=r2_ci_resolve_key(read,source,&key,&page);
        const R2EvidenceField *field=status==R2_CI_RESOLVED?
            r2_ci_reasoning_user(page.page.records):NULL;
        int usable=field && field->length<=R2_CI_FORMATION_TEXT_BYTES;
        if(usable) {
            lengths[i]=field->length;
            memcpy(text[i],field->bytes,lengths[i]);
            usable=r2_input_is_utf8(text[i]);
        }
        r2_evidence_scoped_release(&page);
        if(yield && yield(yield_ctx)) return R2_CI_FORM_PROBE_YIELD;
        /* Never turn a native owner failure or source-size violation into
         * a configuration miss. Let the established owner resolve it. */
        if(!usable) return R2_CI_FORM_PROBE_ALLOW;
    }
    char *json=r2_ci_formation_json_pair(offer,text[0],lengths[0],text[1],lengths[1]);
    if(!json) return R2_CI_FORM_PROBE_ERROR;
    size_t length=strlen(json);
    free(json);
    if(yield && yield(yield_ctx)) return R2_CI_FORM_PROBE_YIELD;
    return length>json_budget?R2_CI_FORM_PROBE_DEFER:R2_CI_FORM_PROBE_ALLOW;
}
static inline int r2_ci_formation_model_text(struct json_object *obj,const char *key,char *out,size_t capacity)
{
    struct json_object *v=NULL;
    if(!json_object_object_get_ex(obj,key,&v) || !json_object_is_type(v,json_type_string)) return -1;
    const char *s=json_object_get_string(v);int n=json_object_get_string_len(v);
    if(!s || n<=0 || (size_t)n>=capacity || memchr(s,0,(size_t)n) || !r2_input_is_utf8(s)) return -1;
    memcpy(out,s,(size_t)n);out[n]=0;return 0;
}
/* The original complete-JSON parser is used by the production caller.
 * {"proposal":null} is a real decision, not an extraction failure.
 * A proposal requires a scoped claim and exact excerpts of BOTH
 * user utterances; quote matching establishes attribution only. */
static inline int r2_ci_formation_parse(const R2CIFormationInput *in,struct json_object *root,
    R2CIFormationDecision *out)
{
    if(!out) return -1;
    *out=(R2CIFormationDecision){0};
    if(!r2_ci_formation_input_valid(in) || !root || !json_object_is_type(root,json_type_object) ||
        json_object_object_length(root)!=1) return -1;
    struct json_object *p=NULL;
    if(!json_object_object_get_ex(root,"proposal",&p)) return -1;
    if(!p || json_object_is_type(p,json_type_null)) return 0;
    R2CIFormationDecision d={.propose=1};
    if(!json_object_is_type(p,json_type_object) || json_object_object_length(p)!=4 ||
        r2_ci_formation_model_text(p,"predicate",d.predicate,sizeof(d.predicate)) ||
        r2_ci_formation_model_text(p,"scope",d.scope,sizeof(d.scope))) return -1;
    const char *names[2]={"prior_quote","current_quote"};
    for(size_t i=0;i<2;i++) {
        char quote[513]={0};
        if(r2_ci_formation_model_text(p,names[i],quote,sizeof(quote))) return -1;
        R2EvidenceField field={.type=R2_EVIDENCE_TEXT,.bytes=(unsigned char *)in->user[i],.length=in->lengths[i]};
        d.length[i]=strlen(quote);
        if(!r2_ci_reasoning_span(&field,quote,d.length[i],&d.offset[i])) return -1;
    }
    if(!r2_ci_formation_decision_valid(in,&d)) return -1;
    *out=d;return 0;
}
#endif
