#ifndef R2_CI_TURN_CONTEXT_H
#define R2_CI_TURN_CONTEXT_H
#include "r2_ci_knowledge_attention.h"
#include "r2_ci_concept_sources.h"

/* Optional foreground metadata from a genuinely selected native cue.
 * No additional inference, workspace activation, classification, or
 * source mutation. The read-only index connection is not a new owner.
 * A small independent source budget bounds the synchronous recheck;
 * larger concepts remain available to the background selected path. */
#define R2_CI_CONTEXT_CUES 2
#define R2_CI_CONTEXT_SOURCES 6
typedef struct {
    R2CIConceptReview review;
    R2CIAdoption adoption;
    R2EvidenceKey cue;
    char predicate[1025],scope[2049];
    size_t sources,verified;
    int64_t historical_roots;
    char synthesis[R2_CI_EXTENDED_SYNTH_NOTE+1];
} R2CITurnConceptContext;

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

/* 1 selected, 0 no bounded usable review, -1 index error. Snapshot
 * classification and observed native receipts, release the index
 * transaction, then re-read actual sources without modifying registry.
 * A final review comparison rejects concurrent registry/classification
 * changes. If even one source is unavailable or changed, do not expose
 * old counts as current. Only proposal metadata may be returned, with
 * verified< sources explicitly indicating an incomplete fresh review.
 * This is not a global atomic observation or proof of truth. */
static inline int r2_ci_turn_concept_context(sqlite3 *index,const R2EvidenceGeneration *target,
    const R2EvidenceGeneration *journal,const int64_t *ids,size_t count,
    R2CISourceReader read,void *source,R2CITurnConceptContext *out)
{
    if(!out) return -1;
    *out=(R2CITurnConceptContext){0};
    if(!index || !target || !journal || !ids || !count || !read ||
        !sqlite3_get_autocommit(index) || !r2_ci_schema_ready(index)) return -1;
    if(count>R2_CI_CONTEXT_CUES) count=R2_CI_CONTEXT_CUES;
    R2EvidenceKey keys[R2_CI_CONTEXT_CUES]={0};
    size_t nk=0;
    for(size_t i=0;i<count;i++) {
        R2EvidenceKey key={0};
        if(r2_ci_turn_context_key(read,source,ids[i],&key)!=1) continue;
        int duplicate=0;
        for(size_t j=0;j<nk;j++) if(r2_evidence_key_equal(&keys[j],&key)) duplicate=1;
        if(!duplicate) keys[nk++]=key;
    }
    if(!nk) return 0;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2EvidenceGeneration t={0},j={0};
    int ok=!r2_ci_consolidation_token(index,&t) && !r2_ci_delivery_token(index,&j) &&
        !memcmp(t.bytes,target->bytes,16) && !memcmp(j.bytes,journal->bytes,16);
    R2CIKnowledgeItem items[1]={0};size_t n=0;
    for(size_t i=0;ok && i<nk;i++)
        ok=!r2_ci_knowledge_collect_key(index,R2_CI_KNOWLEDGE_HYPOTHESIS,&keys[i],0,INT64_MAX,1,UINT64_C(1)<<i,items,&n);
    R2CIConceptSources s={0};R2CIConceptReview review={0};R2CIAdoption adoption={0};
    R2CIRevision receipts[R2_CI_CONTEXT_SOURCES]={0};
    size_t cue_position=SIZE_MAX,checks=0;
    R2CITurnConceptContext v={0};
    if(ok && n) ok=r2_ci_concept_sources_tx(index,items[0].id,&s,&review)==1 &&
        r2_ci_adoption_tx(index,&review,&adoption)>=0;
    if(ok && n && adoption.extended) {
        R2CIExtendedStage stage={0};R2CIExtendedManifestCursor cursor={0};
        R2CIExtendedResultReceipt receipt={0};int64_t result=0;
        ok=r2_ci_extended_result_read_tx(index,NULL,0,review.candidate,&receipt,&stage,&cursor,&result)==1 &&
            result==adoption.id;
        if(ok) {
            v.historical_roots=stage.header.assessment.done;
            memcpy(v.synthesis,cursor.page.note,sizeof(v.synthesis));
        }
    }
    if(ok && n && (adoption.extended || s.count<=R2_CI_CONTEXT_SOURCES)) {
        for(size_t i=0;ok && i<s.count;i++) {
            int cue=0;
            for(size_t k=0;k<nk;k++) if(r2_evidence_key_equal(&keys[k],&s.sources[i].key)) cue=1;
            if(adoption.extended && !cue && !(s.sources[i].roles&(R2_CI_CONCEPT_SUBJECT|R2_CI_CONCEPT_OBJECT))) continue;
            if(checks==R2_CI_CONTEXT_SOURCES) {ok=0;break;}
            R2CIRevision *receipt=&receipts[checks];
            int rc=r2_ci_revision_read_tx(index,&s.sources[i].key,receipt);
            if(rc<0) {ok=0;break;}
            if(!rc || r2_ci_registry_dependency_tx(index,receipt)!=R2_CI_RESOLVED)
                receipt->status=R2_CI_INVALID;
            if(cue && receipt->status==R2_CI_RESOLVED && cue_position==SIZE_MAX) cue_position=checks;
            checks++;
        }
    }
    if(r2_ci_finish(index,ok)) return -1;
    if(!n || cue_position==SIZE_MAX) return 0;
    v.review=review;v.adoption=adoption;v.cue=receipts[cue_position].key;v.sources=checks;
    int cue_verified=0;
    for(size_t i=0;i<checks;i++) {
        if(receipts[i].status!=R2_CI_RESOLVED) continue;
        R2EvidenceScopedPage p={0};unsigned char digest[32]={0};
        R2CIResolution rc=r2_ci_resolve_key(read,source,&receipts[i].key,&p);
        int same=rc==R2_CI_RESOLVED && !r2_ci_digest_record(&receipts[i].key,p.page.records,digest) &&
            !memcmp(receipts[i].digest,digest,32);
        r2_evidence_scoped_release(&p);
        if(same) {v.verified++;if(i==cue_position) cue_verified=1;}
    }
    if(!cue_verified) return 0;
    if(sqlite3_exec(index,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIConceptReview after={0};R2CIAdoption adopted={0};
    int found=r2_ci_concept_review_tx(index,review.candidate,&after);
    int matched=found==1 && r2_ci_concept_same(&review,&after);
    int status=matched?r2_ci_adoption_tx(index,&after,&adopted):0;
    if(r2_ci_finish(index,found>=0 && status>=0)) return -1;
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
        if(v.adoption.id) v.adoption.state=R2_CI_ADOPTION_RECONSIDER;
    }
    *out=v;return 1;
}
#endif
