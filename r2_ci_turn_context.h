#ifndef R2_CI_TURN_CONTEXT_H
#define R2_CI_TURN_CONTEXT_H
#include "r2_ci_knowledge_attention.h"
#include "r2_ci_concept_sources.h"
#include "r2_ci_reasoning_receipt.h"
#include <json-c/json.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include "r2_input.h"

/* Optional foreground metadata from a genuinely selected native cue.
 * No additional inference, workspace activation, classification, or
 * source mutation. The read-only index connection is not a new owner.
 * A small independent source budget bounds the synchronous recheck;
 * larger concepts remain available to the background selected path. */
/* Discovery may look past recent dialogue in the existing topic results.
 * Keep direct callers and native freshness checks on their prior bound. */
#define R2_CI_CONTEXT_CUES 12
/* Keep the original positional prefix, plus one exact selected record
 * per later native search (16 ordinary + two supplemental searches).
 * The discovery bitset, candidate cap and fresh source cap still bound
 * work. ID-only callers retain their original two-cue contract. */
#define R2_CI_CONTEXT_LATE_CUES 18
#define R2_CI_CONTEXT_OBSERVED_CUES (R2_CI_CONTEXT_CUES+R2_CI_CONTEXT_LATE_CUES)
#define R2_CI_CONTEXT_DIRECT_CUES 2
_Static_assert(R2_CI_CONTEXT_OBSERVED_CUES<=64,"observed cue bitset capacity");
#define R2_CI_CONTEXT_SOURCES 6
#define R2_CI_CONTEXT_CANDIDATES 4
/* A transient fingerprint of a native record actually selected by the
 * owner, before constructing inference context. This is not a registry
 * revision or an additional persistent observation. */
typedef struct {
    R2EvidenceKey key;
    unsigned char digest[R2_CI_DIGEST_BYTES];
} R2CITurnCueReceipt;
typedef struct {
    R2CIConceptReview review;
    R2CIAdoption adoption;
    R2EvidenceKey cue;
    char predicate[1025],scope[2049];
    size_t sources,verified;
    int64_t historical_roots;
    char synthesis[R2_CI_EXTENDED_SYNTH_NOTE+1];
    /* A freshly verified native endpoint, not an additional observation
       or a classification. May be absent even for a current adoption. */
    R2CITurnCueReceipt feedback_anchor;
} R2CITurnConceptContext;

/* The existing formation/comparison lane recognizes original candidate
 * endpoints. An older classified root can legitimately cue an adoption
 * without being an endpoint. Preserve one actual endpoint receipt from
 * the same completed fresh review for later foreground feedback.
 * Prefer the recalled endpoint itself, then subject, then object.
 * Never fabricate an observed receipt from just the candidate identity. */
static inline void r2_ci_turn_feedback_anchor(R2CITurnConceptContext *v,
    const R2CIConceptSources *s,const R2CIRevision receipts[R2_CI_CONTEXT_SOURCES],
    const unsigned char user_verified[R2_CI_CONTEXT_SOURCES],size_t checks)
{
    if(!v) return;
    v->feedback_anchor=(R2CITurnCueReceipt){0};
    if(!s || !receipts || !user_verified || !checks || checks>R2_CI_CONTEXT_SOURCES ||
        s->count>R2_CI_CONCEPT_SOURCE_MAX || v->review.candidate<=0 ||
        v->review.candidate!=s->candidate || v->adoption.id<=0 ||
        v->adoption.state!=R2_CI_ADOPTION_CURRENT || v->sources!=checks ||
        v->verified!=checks || !r2_evidence_key_valid(&v->cue) ||
        v->cue.owner!=R2_EVIDENCE_LIFE_LOG) return;
    for(unsigned pass=0;pass<3;pass++) {
        for(size_t i=0;i<s->count;i++) {
            const R2CIConceptSource *endpoint=&s->sources[i];
            if(!(endpoint->roles&(R2_CI_CONCEPT_SUBJECT|R2_CI_CONCEPT_OBJECT)) ||
                !r2_evidence_key_valid(&endpoint->key) || endpoint->key.owner!=R2_EVIDENCE_LIFE_LOG ||
                memcmp(endpoint->key.generation.bytes,v->cue.generation.bytes,16) ||
                (!pass && !r2_evidence_key_equal(&endpoint->key,&v->cue)) ||
                (pass==1 && !(endpoint->roles&R2_CI_CONCEPT_SUBJECT)) ||
                (pass==2 && !(endpoint->roles&R2_CI_CONCEPT_OBJECT))) continue;
            for(size_t j=0;j<checks;j++) {
                if(!user_verified[j] || receipts[j].status!=R2_CI_RESOLVED ||
                    !r2_evidence_key_equal(&endpoint->key,&receipts[j].key)) continue;
                v->feedback_anchor.key=receipts[j].key;
                memcpy(v->feedback_anchor.digest,receipts[j].digest,R2_CI_DIGEST_BYTES);
                return;
            }
        }
    }
}

static inline int r2_ci_turn_context_key(R2CISourceReader read,void *source,int64_t id,R2EvidenceKey *out)
{
    *out=(R2EvidenceKey){0};
    if(!read || id<=0) return -1;
    R2EvidenceScopedPage p={0};
    int rc=read(source,R2_EVIDENCE_LIFE_LOG,id-1,id,1,&p);
    R2EvidenceKey key={p.generation,R2_EVIDENCE_LIFE_LOG,id};
    int ok=!rc && r2_evidence_key_valid(&key) && p.page.count==1 && p.page.records &&
        !p.page.has_more && p.page.next_after_id==id && r2_evidence_record_valid(p.page.records) &&
        p.page.records->id==id && p.page.records->owner==key.owner;
    r2_evidence_scoped_release(&p);
    if(ok) *out=key;
    return ok?1:0;
}

/* The complete catalog is the current extended result's historical
 * source membership, not the small reasoning review window. Query one
 * exact key through its indexed reference; never enumerate the history
 * on the foreground path. A membership row is not a fresh native read. */
static inline int r2_ci_turn_context_member_tx(sqlite3 *index,const R2CIConceptReview *review,
    const R2EvidenceKey *key)
{
    if(!review->inventory.complete || !r2_evidence_key_valid(key)) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,
        "SELECT s.roles FROM main.ci_inventory_source s WHERE s.candidate=?4 AND s.epoch=?5 "
        "AND s.source=(SELECT id FROM main.ci_ref WHERE generation=?1 AND owner=?2 AND native_id=?3);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=r2_ci_bind_key(st,key);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,review->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,review->inventory.boundary.epoch);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) {
        int64_t roles=sqlite3_column_int64(st,0);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && roles>0 && roles<=31?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}

/* Add an exact observed dependency once. Keep even unavailable keys
 * in the denominator, but never resolve them as if they had a receipt. */
static inline int r2_ci_turn_context_receipt_tx(sqlite3 *index,const R2EvidenceKey *key,
    R2CIRevision receipts[R2_CI_CONTEXT_SOURCES],size_t *checks,size_t *position)
{
    for(size_t i=0;i<*checks;i++) if(r2_evidence_key_equal(&receipts[i].key,key)) {
        *position=i;return 0;
    }
    if(*checks>=R2_CI_CONTEXT_SOURCES) return -1;
    R2CIRevision *receipt=&receipts[*checks];
    int rc=r2_ci_revision_read_tx(index,key,receipt);
    if(rc<0) return -1;
    if(!rc || r2_ci_registry_dependency_tx(index,receipt)!=R2_CI_RESOLVED) {
        receipt->key=*key;receipt->status=R2_CI_INVALID;
    }
    *position=(*checks)++;return 0;
}

/* The original index identity must survive both index snapshots. Native
 * owner callbacks execute between them, outside the index transaction. */
static inline int r2_ci_turn_context_binding_tx(sqlite3 *index,
    const R2EvidenceGeneration *target,const R2EvidenceGeneration *journal)
{
    R2EvidenceGeneration t={0},j={0};
    return !r2_ci_consolidation_token(index,&t) && !r2_ci_delivery_token(index,&j) &&
        !memcmp(t.bytes,target->bytes,16) && !memcmp(j.bytes,journal->bytes,16);
}

static inline int r2_ci_turn_context_binding_using_tx(sqlite3 *index,
    const R2EvidenceGeneration *target,const R2EvidenceGeneration *journal,
    R2CIIndexBinding layout,const void *expected)
{
    if(!layout) return r2_ci_turn_context_binding_tx(index,target,journal);
    R2EvidenceGeneration t={0},j={0};
    return layout(index,expected) && !r2_ci_consolidation_token_row(index,&t) &&
        !r2_ci_delivery_token(index,&j) && !memcmp(t.bytes,target->bytes,16) &&
        !memcmp(j.bytes,journal->bytes,16);
}

/* 1 selected, 0 no bounded usable review, -1 index error. Snapshot
 * classification and observed native receipts, release the index
 * transaction, then re-read actual sources without modifying registry.
 * A final review comparison rejects concurrent registry/classification
 * changes. If even one source is unavailable or changed, do not expose
 * old counts as current. Only proposal metadata may be returned, with
 * verified< sources explicitly indicating an incomplete fresh review.
 * This is not a global atomic observation or proof of truth. */
static inline int r2_ci_turn_concept_context_observed_limit_named_using(sqlite3 *index,const R2EvidenceGeneration *target,
    const R2EvidenceGeneration *journal,const R2EvidenceGeneration *generation,
    const int64_t *ids,size_t count,const R2CITurnCueReceipt *observed,size_t observed_limit,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *expected,
    R2CIManifestStoreNames names,const R2CIIndexTokens *projected,R2CITurnConceptContext *out)
{
    if(!out) return -1;
    *out=(R2CITurnConceptContext){0};
    if(!index || !target || !journal || !ids || !count || !read ||
        (names!=R2_CI_MANIFEST_NAMES_LEGACY && names!=R2_CI_MANIFEST_NAMES_INDEX) ||
        (projected && (!layout || names!=R2_CI_MANIFEST_NAMES_LEGACY ||
            memcmp(projected->target.bytes,target->bytes,16) || memcmp(projected->journal.bytes,journal->bytes,16))) ||
        ((generation || observed) && !r2_evidence_generation_valid(generation)) ||
        (observed && (!observed_limit || observed_limit>R2_CI_CONTEXT_OBSERVED_CUES)) ||
        !sqlite3_get_autocommit(index) || (!layout && !r2_ci_schema_ready(index))) return -1;
    size_t cue_limit=observed?observed_limit:R2_CI_CONTEXT_DIRECT_CUES;
    if(count>cue_limit) count=cue_limit;
    R2EvidenceKey keys[R2_CI_CONTEXT_OBSERVED_CUES]={0};
    const R2CITurnCueReceipt *selected_receipts[R2_CI_CONTEXT_OBSERVED_CUES]={0};
    size_t nk=0;
    for(size_t i=0;i<count;i++) {
        R2EvidenceKey key={0};
        if(observed) {
            key=observed[i].key;
            if(!r2_evidence_key_valid(&key) || key.owner!=R2_EVIDENCE_LIFE_LOG ||
                key.id!=ids[i]) continue;
        } else if(r2_ci_turn_context_key(read,source,ids[i],&key)!=1) continue;
        /* A numeric cue belongs to the original native search snapshot.
           A replacement owner with a colliding ID is not that cue. */
        if(generation && memcmp(key.generation.bytes,generation->bytes,16)) continue;
        int duplicate=0;
        for(size_t j=0;j<nk;j++) if(r2_evidence_key_equal(&keys[j],&key)) duplicate=1;
        if(!duplicate) {
            keys[nk]=key;
            if(observed) selected_receipts[nk]=&observed[i];
            ++nk;
        }
    }
    if(!nk) return 0;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=(projected?layout(index,expected):r2_ci_turn_context_binding_using_tx(index,target,journal,layout,expected));
    R2CIKnowledgeItem items[R2_CI_CONTEXT_CANDIDATES]={0};size_t n=0;
    uint64_t bits[R2_CI_CONTEXT_OBSERVED_CUES]={0};
    for(size_t i=0;i<nk;i++) bits[i]=UINT64_C(1)<<i;
    if(ok) ok=!r2_ci_knowledge_collect_many(index,R2_CI_KNOWLEDGE_HYPOTHESIS,keys,bits,nk,
        0,INT64_MAX,R2_CI_CONTEXT_CANDIDATES,items,&n);
    R2CIConceptSources s={0};R2CIConceptReview review={0};R2CIAdoption adoption={0};
    R2CIRevision receipts[R2_CI_CONTEXT_SOURCES]={0};
    size_t cue_positions[R2_CI_CONTEXT_OBSERVED_CUES]={0},checks=0;
    R2CITurnConceptContext v={0};int selected=0;
    /* Consider a small bounded prefix of exact-key matches. An oversized
       or unavailable first review cannot suppress a later usable one.
       Candidate IDs are traversal order, not semantic confidence. Only
       the selected plan incurs native dependency reads. */
    for(size_t k=0;ok && k<n && !selected;k++) {
        checks=0;v=(R2CITurnConceptContext){0};
        memset(receipts,0,sizeof(receipts));
        for(size_t i=0;i<nk;i++) cue_positions[i]=SIZE_MAX;
        ok=r2_ci_concept_sources_attention_owned_tx(index,items[k].id,NULL,-1,&s,&review,layout,expected,projected)==1 &&
            r2_ci_adoption_named_using_tx(index,&review,&adoption,names,layout,expected,projected)>=0;
        if(!ok) break;
        if(!adoption.extended && s.count>R2_CI_CONTEXT_SOURCES) continue;
        if(adoption.extended && adoption.state==R2_CI_ADOPTION_CURRENT) {
            R2CIExtendedStage stage={0};R2CIExtendedManifestCursor cursor={0};
            R2CIExtendedResultReceipt receipt={0};int64_t result=0;
            ok=r2_ci_extended_result_read_named_tx(index,names==R2_CI_MANIFEST_NAMES_INDEX?R2_CI_STAGE_NAMES_INDEX:R2_CI_STAGE_NAMES_LEGACY,
                NULL,0,review.candidate,&receipt,&stage,&cursor,&result)==1 &&
                result==adoption.id;
            if(!ok) break;
            v.historical_roots=stage.header.assessment.done;
            memcpy(v.synthesis,cursor.page.note,sizeof(v.synthesis));
        }
        /* Preserve the legacy bounded review. Extended adoption instead
           checks endpoints plus the actual selected cue(s), including an
           old root outside all bounded classification/focus windows. */
        for(size_t i=0;ok && i<s.count;i++) {
            if(adoption.extended && !(s.sources[i].roles&(R2_CI_CONCEPT_SUBJECT|R2_CI_CONCEPT_OBJECT))) continue;
            size_t position=0;
            ok=!r2_ci_turn_context_receipt_tx(index,&s.sources[i].key,receipts,&checks,&position);
        }
        size_t extended_cues=0;
        for(size_t i=0;ok && i<nk;i++) {
            if(!(items[k].matched&(UINT64_C(1)<<i))) continue;
            if(adoption.extended) {
                if(extended_cues==R2_CI_CONTEXT_DIRECT_CUES) break;
                if(adoption.state==R2_CI_ADOPTION_CURRENT) {
                    int member=r2_ci_turn_context_member_tx(index,&review,&keys[i]);
                    if(member<0) {ok=0;break;}
                    if(!member) continue;
                }
                ok=!r2_ci_turn_context_receipt_tx(index,&keys[i],receipts,&checks,&cue_positions[i]);
                extended_cues++;
            } else {
                for(size_t j=0;j<checks;j++)
                    if(r2_evidence_key_equal(&receipts[j].key,&keys[i])) {cue_positions[i]=j;break;}
            }
            if(ok && cue_positions[i]!=SIZE_MAX) {
                R2CIRevision *receipt=&receipts[cue_positions[i]];
                /* Same generation and ID do not identify the bytes
                   selected by the earlier topic query. A refreshed
                   receipt cannot replace the original observation.
                   Retain the failed dependency in the check count. */
                if(selected_receipts[i] && receipt->status==R2_CI_RESOLVED &&
                    memcmp(receipt->digest,selected_receipts[i]->digest,R2_CI_DIGEST_BYTES))
                    receipt->status=R2_CI_INVALID;
                if(receipt->status==R2_CI_RESOLVED) selected=1;
            }
        }
    }
    if(r2_ci_finish(index,ok && (projected?layout(index,expected):r2_ci_turn_context_binding_using_tx(index,target,journal,layout,expected)))) return -1;
    if(!selected) return 0;
    v.review=review;v.adoption=adoption;v.sources=checks;
    unsigned char verified[R2_CI_CONTEXT_SOURCES]={0},user_verified[R2_CI_CONTEXT_SOURCES]={0};
    for(size_t i=0;i<checks;i++) {
        if(receipts[i].status!=R2_CI_RESOLVED) continue;
        R2EvidenceScopedPage p={0};unsigned char digest[32]={0};
        R2CIResolution rc=r2_ci_resolve_key(read,source,&receipts[i].key,&p);
        int same=rc==R2_CI_RESOLVED && !r2_ci_digest_record(&receipts[i].key,p.page.records,digest) &&
            !memcmp(receipts[i].digest,digest,32);
        if(same) {
            v.verified++;verified[i]=1;
            /* The same native read already used for freshness. Do not
               queue non-conversation or oversized/invalid utterances. */
            user_verified[i]=r2_ci_reasoning_admissible_user(r2_ci_reasoning_user(p.page.records));
        }
        r2_evidence_scoped_release(&p);
    }
    /* Prefer the first actually verified selected cue, not the ordering
       of endpoints or the first merely registry-current receipt. */
    size_t cue_position=SIZE_MAX;
    for(size_t i=0;i<nk;i++)
        if(cue_positions[i]!=SIZE_MAX && verified[cue_positions[i]]) {cue_position=cue_positions[i];break;}
    if(cue_position==SIZE_MAX) return 0;
    v.cue=receipts[cue_position].key;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    /* A competing index rebind is a global failure, even if every
       candidate, classification and source receipt happens to match. */
    if(!(projected?layout(index,expected):r2_ci_turn_context_binding_using_tx(index,target,journal,layout,expected))) {
        (void)r2_ci_finish(index,0);
        return -1;
    }
    R2CIConceptReview after={0};R2CIAdoption adopted={0};
    int found=r2_ci_concept_review_owned_tx(index,review.candidate,&after,layout,expected,projected);
    int matched=found==1 && r2_ci_concept_same(&review,&after);
    int status=matched?r2_ci_adoption_named_using_tx(index,&after,&adopted,names,layout,expected,projected):0;
    int exact=1;
    /* An older relevance cue may be outside the canonical review
       fingerprint when an extended adoption already needs reconsideration.
       Check every positively verified receipt in the final snapshot,
       not only the aggregate review digest. Identical new observations
       are allowed, changed revisions and rewound receipts are not. */
    for(size_t i=0;matched && status>=0 && exact && i<checks;i++) {
        if(!verified[i]) continue;
        R2CIRevision now={0};
        int n=r2_ci_revision_read_tx(index,&receipts[i].key,&now);
        if(n<0) exact=-1;
        else if(!n || !r2_ci_revision_matches(&receipts[i],&now) ||
            now.observation<receipts[i].observation ||
            r2_ci_registry_dependency_tx(index,&now)!=R2_CI_RESOLVED) exact=0;
        if(exact!=1) break;
    }
    if(r2_ci_finish(index,found>=0 && status>=0 && exact>=0 &&
        (projected?layout(index,expected):r2_ci_turn_context_binding_using_tx(index,target,journal,layout,expected)))) return -1;
    if(!exact) return 0;
    if(!matched || adopted.id!=adoption.id || adopted.extended!=adoption.extended || adopted.state!=adoption.state) return 0;
    memcpy(v.predicate,s.predicate,sizeof(v.predicate));memcpy(v.scope,s.scope,sizeof(v.scope));
    /* No count from an incomplete fresh source check is carried as a
       current review. Preserve candidate identity and fingerprint only. */
    if(v.verified!=v.sources) {
        R2CIOriginReview origin=v.review.review.origin;
        if(origin.state==R2_CI_ORIGIN_CURRENT) origin.state=R2_CI_ORIGIN_UNAVAILABLE;
        R2CIBasisReview basis=v.review.review.basis;
        if(basis.state==R2_CI_ORIGIN_CURRENT) basis.state=R2_CI_ORIGIN_UNAVAILABLE;
        v.review.review=(R2CIMetaReview){.state=R2_CI_META_UNRESOLVED,.incomplete=1,.origin=origin,.basis=basis};
        if(v.adoption.state==R2_CI_ADOPTION_CURRENT) v.adoption.state=R2_CI_ADOPTION_RECONSIDER;
    }
    /* A prior synthesis is not present-tense evidence after a failed
       fresh check or a disputed/obsolete adoption. */
    if(v.adoption.state!=R2_CI_ADOPTION_CURRENT) {
        v.historical_roots=0;memset(v.synthesis,0,sizeof(v.synthesis));
    }
    r2_ci_turn_feedback_anchor(&v,&s,receipts,user_verified,checks);
    *out=v;return 1;
}

/* Keep legacy and combined-layout callers unchanged. A split layout has
 * projected tokens and unprefixed destination tables, supplied explicitly. */
static inline int r2_ci_turn_concept_context_observed_limit_using(sqlite3 *index,const R2EvidenceGeneration *target,
    const R2EvidenceGeneration *journal,const R2EvidenceGeneration *generation,
    const int64_t *ids,size_t count,const R2CITurnCueReceipt *observed,size_t observed_limit,
    R2CISourceReader read,void *source,R2CIIndexBinding layout,const void *expected,
    R2CITurnConceptContext *out)
{
    return r2_ci_turn_concept_context_observed_limit_named_using(index,target,journal,generation,ids,count,
        observed,observed_limit,read,source,layout,expected,
        layout?R2_CI_MANIFEST_NAMES_INDEX:R2_CI_MANIFEST_NAMES_LEGACY,NULL,out);
}

static inline int r2_ci_turn_concept_context_observed_limit(sqlite3 *index,const R2EvidenceGeneration *target,
    const R2EvidenceGeneration *journal,const R2EvidenceGeneration *generation,
    const int64_t *ids,size_t count,const R2CITurnCueReceipt *observed,size_t observed_limit,
    R2CISourceReader read,void *source,R2CITurnConceptContext *out)
{
    return r2_ci_turn_concept_context_observed_limit_using(index,target,journal,generation,ids,count,
        observed,observed_limit,read,source,NULL,NULL,out);
}

/* The legacy observed API accepts a history count larger than the
 * fixed twelve-entry receipt array; callers need not allocate more
 * observations merely because more native rows were materialized. */
static inline int r2_ci_turn_concept_context_observed(sqlite3 *index,const R2EvidenceGeneration *target,
    const R2EvidenceGeneration *journal,const R2EvidenceGeneration *generation,
    const int64_t *ids,size_t count,const R2CITurnCueReceipt *observed,
    R2CISourceReader read,void *source,R2CITurnConceptContext *out)
{
    return r2_ci_turn_concept_context_observed_limit(index,target,journal,generation,ids,count,
        observed,R2_CI_CONTEXT_CUES,read,source,out);
}

/* The compacted topic path instead supplies count entries in BOTH
 * arrays. Reject excess counts before reading either array. The
 * existing ID-only and fixed-prefix interfaces remain unchanged. */
static inline int r2_ci_turn_concept_context_observed_counted(sqlite3 *index,const R2EvidenceGeneration *target,
    const R2EvidenceGeneration *journal,const R2EvidenceGeneration *generation,
    const int64_t *ids,size_t count,const R2CITurnCueReceipt *observed,
    R2CISourceReader read,void *source,R2CITurnConceptContext *out)
{
    if(!out) return -1;
    *out=(R2CITurnConceptContext){0};
    if(!observed || !count || count>R2_CI_CONTEXT_OBSERVED_CUES) return -1;
    return r2_ci_turn_concept_context_observed_limit(index,target,journal,generation,ids,count,
        observed,count,read,source,out);
}

/* Existing ID-only and generation-scoped callers preserve their original
 * contracts. */
static inline int r2_ci_turn_concept_context_scoped(sqlite3 *index,const R2EvidenceGeneration *target,
    const R2EvidenceGeneration *journal,const R2EvidenceGeneration *generation,
    const int64_t *ids,size_t count,
    R2CISourceReader read,void *source,R2CITurnConceptContext *out)
{
    return r2_ci_turn_concept_context_observed(index,target,journal,generation,ids,count,NULL,read,source,out);
}

static inline int r2_ci_turn_concept_context(sqlite3 *index,const R2EvidenceGeneration *target,
    const R2EvidenceGeneration *journal,const int64_t *ids,size_t count,
    R2CISourceReader read,void *source,R2CITurnConceptContext *out)
{
    return r2_ci_turn_concept_context_scoped(index,target,journal,NULL,ids,count,read,source,out);
}

/* The existing foreground text format is shared, including the original
 * escaping and complete-proposal byte budget. Use portable C formatting
 * so the detached C11 fixtures need no GNU asprintf declaration. */
static inline int r2_ci_turn_context_format(char **out,const char *format,...)
{
    *out=NULL;
    va_list args,copy;
    va_start(args,format);va_copy(copy,args);
    int n=vsnprintf(NULL,0,format,args);
    va_end(args);
    if(n<0) {va_end(copy);return -1;}
    char *text=malloc((size_t)n+1);
    if(!text) {va_end(copy);return -1;}
    int written=vsnprintf(text,(size_t)n+1,format,copy);
    va_end(copy);
    if(written!=n) {free(text);return -1;}
    *out=text;return n;
}

static inline char *r2_ci_turn_context_text(const R2CITurnConceptContext *context,
    int64_t *selected_cue,R2CITurnCueReceipt *feedback_anchor)
{
    if(selected_cue) *selected_cue=0;
    if(feedback_anchor) *feedback_anchor=(R2CITurnCueReceipt){0};
    if(!context || context->review.candidate<=0 || !r2_evidence_key_valid(&context->cue) ||
        !memchr(context->predicate,0,sizeof(context->predicate)) ||
        !memchr(context->scope,0,sizeof(context->scope)) ||
        !memchr(context->synthesis,0,sizeof(context->synthesis)) ||
        !r2_input_is_utf8(context->predicate) || !r2_input_is_utf8(context->scope)) return NULL;
    R2CITurnConceptContext v=*context;
    struct json_object *predicate = json_object_new_string(v.predicate);
    struct json_object *scope = json_object_new_string(v.scope);
    char *result = NULL;
    if (predicate && scope) {
        const char *p = json_object_to_json_string_ext(predicate, JSON_C_TO_STRING_PLAIN);
        const char *s = json_object_to_json_string_ext(scope, JSON_C_TO_STRING_PLAIN);
        /* Optional metadata never truncates a proposal into a different
           meaning or displaces an arbitrarily large original record. */
        if (p && s && strlen(p) <= 1024 && strlen(s) <= 1024 - strlen(p)) {
            const R2CIMetaReview *m = &v.review.review;
            const char *state = m->state == R2_CI_META_DISPUTED ? "disputed" :
                m->state == R2_CI_META_SUPPORT_ONLY ? "support only" :
                m->state == R2_CI_META_CONTRADICTION_ONLY ? "contradiction only" : "unresolved";
            const char *basis = m->origin.state == R2_CI_ORIGIN_CURRENT ? "observed current" :
                m->origin.state == R2_CI_ORIGIN_CHANGED ? "changed" :
                m->origin.state == R2_CI_ORIGIN_UNAVAILABLE ? "unavailable" : "not recorded";
            R2CIOriginState effective = r2_ci_meta_basis_state(m);
            const char *effective_basis = effective == R2_CI_ORIGIN_CURRENT ? "observed current" :
                effective == R2_CI_ORIGIN_CHANGED ? "changed" :
                effective == R2_CI_ORIGIN_UNAVAILABLE ? "unavailable" : "not recorded";
            const char *adoption = v.adoption.state == R2_CI_ADOPTION_CURRENT ? "explicitly adopted working relation" :
                v.adoption.state == R2_CI_ADOPTION_DISPUTED ? "disputed prior adoption" :
                v.adoption.state == R2_CI_ADOPTION_RECONSIDER ? "prior adoption requires reconsideration" : "not adopted";
            int n;
            if (v.adoption.extended && v.adoption.state == R2_CI_ADOPTION_CURRENT) {
                struct json_object *note = json_object_new_string(v.synthesis);
                const char *note_json = note ? json_object_to_json_string_ext(note, JSON_C_TO_STRING_PLAIN) : NULL;
                n = note_json ? r2_ci_turn_context_format(&result,
                    "Related scoped relation %" PRId64 " (Life Log cue %" PRId64 "): predicate=%s; scope=%s. "
                    "Extended adoption receipt in index=%" PRId64 "; observed historical roots=%" PRId64 ". "
                    "Fresh cue and endpoint checks: %zu/%zu. Prior integrated interpretation=%s. "
                    "Treat this as a revisable working relation.\n",
                    v.review.candidate, v.cue.id, p, s, v.adoption.id, v.historical_roots,
                    v.verified, v.sources, note_json) : -1;
                if (note) json_object_put(note);
            } else if (v.adoption.extended)
                n = r2_ci_turn_context_format(&result,
                    "Related scoped hypothesis %" PRId64 " (Life Log cue %" PRId64 "): predicate=%s; scope=%s. "
                    "Prior extended adoption receipt=%" PRId64 "; adoption=%s. "
                    "Fresh cue and endpoint checks: %zu/%zu; observed historical review is not a fresh full-source verification. "
                    "Prior integrated interpretation is not current evidence.\n",
                    v.review.candidate, v.cue.id, p, s, v.adoption.id, adoption, v.verified, v.sources);
            else if (v.verified != v.sources)
                n = r2_ci_turn_context_format(&result,
                    "Related provisional hypothesis %" PRId64 " (Life Log cue %" PRId64 "): predicate=%s; scope=%s. "
                    "Fresh source checks: %zu/%zu. Recorded formation basis=%s; effective basis=%s; adoption=%s. Comparison reconciliation pending=%s; older comparison cues outside window=%s. Review incomplete; prior classifications are not current evidence.\n",
                    v.review.candidate, v.cue.id, p, s, v.verified, v.sources, basis, effective_basis, adoption,
                    v.review.comparison_pending ? "yes" : "no", v.review.comparison_older ? "yes" : "no");
            else
                n = r2_ci_turn_context_format(&result,
                    "Related provisional hypothesis %" PRId64 " (Life Log cue %" PRId64 "): predicate=%s; scope=%s. "
                    "Fresh source checks: %zu/%zu; recorded formation basis=%s; effective basis=%s; adoption=%s; observed classification state=%s; incomplete=%s. "
                    "Comparison reconciliation pending=%s; older comparison cues outside window=%s. "
                    "Classification window: %zu rows; older history outside review=%s. "
                    "Within this window, distinct classified roots: supporting=%zu, contradicting=%zu, mixed=%zu; stale classifications=%zu, unavailable=%zu, historical=%zu. "
                    "These are recorded interpretations, not established truth or independent observations.\n",
                    v.review.candidate, v.cue.id, p, s, v.verified, v.sources, basis, effective_basis, adoption, state,
                    m->incomplete ? "yes" : "no", v.review.comparison_pending ? "yes" : "no",
                    v.review.comparison_older ? "yes" : "no", m->evidence.records, m->evidence.history_before ? "yes" : "no",
                    m->evidence.supporting, m->evidence.contradicting,
                    m->evidence.mixed, m->evidence.stale, m->evidence.unavailable, m->evidence.historical);
            if (n < 0) result = NULL;
        }
    }
    if (predicate) json_object_put(predicate);
    if (scope) json_object_put(scope);
    if (result && selected_cue) *selected_cue = v.cue.id;
    if (result && feedback_anchor) *feedback_anchor=v.feedback_anchor;
    return result;
}

/* Same native cue test used before initial admission and again after
 * the authoritative conversation commits. No registry mutation. */
static inline int r2_ci_turn_formation_cue_current(const R2CITurnCueReceipt *cue,
    R2CISourceReader read,void *source)
{
    if(!read || !cue || !r2_evidence_key_valid(&cue->key) || cue->key.owner!=R2_EVIDENCE_LIFE_LOG)
        return 0;
    R2EvidenceScopedPage p={0};
    R2CIResolution rc=r2_ci_resolve_key(read,source,&cue->key,&p);
    unsigned char digest[R2_CI_DIGEST_BYTES]={0};
    int ok=rc==R2_CI_RESOLVED && r2_ci_reasoning_user(p.page.records) &&
        !r2_ci_digest_record(&cue->key,p.page.records,digest) &&
        !memcmp(cue->digest,digest,sizeof(digest));
    r2_evidence_scoped_release(&p);
    return ok;
}

/* The initial foreground admission examines only the two original
 * native retrieval cues. Feedback from an actually delivered relation
 * may later replace that selection; the caller owns turn-local state. */
static inline int r2_ci_turn_formation_cue_select(const R2EvidenceGeneration *generation,
    const int64_t *ids,size_t count,const R2CITurnCueReceipt *cues,
    R2CISourceReader read,void *source,R2CITurnCueReceipt *out)
{
    if(!out) return -1;
    *out=(R2CITurnCueReceipt){0};
    if(!ids || !cues || !read || !r2_evidence_generation_valid(generation)) return -1;
    if(count>R2_CI_CONTEXT_DIRECT_CUES) count=R2_CI_CONTEXT_DIRECT_CUES;
    for(size_t i=0;i<count;i++) {
        if(cues[i].key.id!=ids[i] ||
            memcmp(cues[i].key.generation.bytes,generation->bytes,16)) continue;
        if(r2_ci_turn_formation_cue_current(&cues[i],read,source)) {*out=cues[i];return 1;}
    }
    return 0;
}

static inline int r2_ci_turn_formation_bounds_match(const R2CITurnCueReceipt *cue,
    int64_t turn,const R2EvidenceBounds *bounds)
{
    return cue && r2_evidence_key_valid(&cue->key) && cue->key.owner==R2_EVIDENCE_LIFE_LOG &&
        turn>cue->key.id && bounds && bounds->owner==R2_EVIDENCE_LIFE_LOG &&
        bounds->through>=turn && !memcmp(bounds->generation.bytes,cue->key.generation.bytes,16);
}

/* Only the first actually delivered eligible relation may redirect
 * this turn's existing formation opportunity. Retrieval or formatting
 * alone is not delivery. No native check or mutation occurs here; the
 * selected receipt is checked again when the native turn commits. */
static inline int r2_ci_turn_formation_feedback(R2CITurnCueReceipt *cue,int *accepted,
    const R2CITurnCueReceipt *anchor,int delivered)
{
    if(!cue || !accepted || !delivered || *accepted || !anchor ||
        !r2_evidence_key_valid(&anchor->key) || anchor->key.owner!=R2_EVIDENCE_LIFE_LOG)
        return 0;
    *cue=*anchor;*accepted=1;return 1;
}
#endif
