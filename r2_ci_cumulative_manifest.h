#ifndef R2_CI_CUMULATIVE_MANIFEST_H
#define R2_CI_CUMULATIVE_MANIFEST_H
#include "r2_ci_cumulative_synthesis.h"

/* A transferable, revision-bound description of one completed review.
 * Native utterances stay with their owner. The manifest preserves
 * interpretations and every dependency, not just the final three slots.
 * This layer prepares adoption; it does not itself adopt a relation. */
#define R2_CI_MANIFEST_ROOT_MAX 42
#define R2_CI_MANIFEST_PAGE_MAX ((R2_CI_MANIFEST_ROOT_MAX+1)/2)
typedef struct {
    R2CIRevision source;
    unsigned roles;
    int64_t assessment_observation; /* original supplied receipt, not the later reread */
    R2CICumulativeRationale rationale; /* zero for a verified mirror */
} R2CIManifestSource;
typedef struct {
    int64_t receipt,version,prior_receipt;
    size_t from,through;
    unsigned char prior_digest[32],digest[32];
    char note[R2_CI_SYNTHESIS_NOTE+1];
} R2CIManifestPage;
typedef struct {
    R2EvidenceGeneration workspace,target,journal;
    int64_t candidate,thread,start,version;
    size_t count,roots,pages;
    unsigned char review[32],inventory[32],chain[32],digest[32];
    R2CIManifestSource sources[R2_CI_CONCEPT_SOURCE_MAX];
    R2CIManifestPage page[R2_CI_MANIFEST_PAGE_MAX];
} R2CICumulativeManifest;

static inline int r2_ci_manifest_hash(const R2CICumulativeManifest *m,unsigned char out[32])
{
    if(!m || !out || !r2_evidence_generation_valid(&m->workspace) ||
        !r2_evidence_generation_valid(&m->target) || !r2_evidence_generation_valid(&m->journal) ||
        m->candidate<=0 || m->thread<=0 || m->start<=0 || m->version<m->start ||
        !m->count || m->count>R2_CI_CONCEPT_SOURCE_MAX || m->roots<4 ||
        m->roots>R2_CI_MANIFEST_ROOT_MAX || m->roots>m->count ||
        m->pages!=(m->roots+1)/2 || m->pages>R2_CI_MANIFEST_PAGE_MAX) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new(),*inventory=EVP_MD_CTX_new(),*chain=EVP_MD_CTX_new();
    const char tag[]="R2-CI-cumulative-manifest-v1";
    const char itag[]="R2-CI-cumulative-inventory-v1";
    const char ctag[]="R2-CI-cumulative-synthesis-chain-v1";
    int ok=ctx && inventory && chain &&
        EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        EVP_DigestInit_ex(inventory,EVP_sha256(),NULL)==1 &&
        EVP_DigestInit_ex(chain,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_concept_hash_bytes(ctx,m->workspace.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,m->target.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,m->journal.bytes,16) &&
        r2_ci_digest_u64(ctx,(uint64_t)m->candidate) &&
        r2_ci_digest_u64(ctx,(uint64_t)m->thread) &&
        r2_ci_digest_u64(ctx,(uint64_t)m->start) &&
        r2_ci_digest_u64(ctx,(uint64_t)m->version) &&
        r2_ci_concept_hash_bytes(ctx,m->review,32) &&
        r2_ci_concept_hash_bytes(ctx,m->inventory,32) &&
        r2_ci_concept_hash_bytes(ctx,m->chain,32) &&
        r2_ci_digest_u64(ctx,m->count) && r2_ci_digest_u64(ctx,m->roots) &&
        r2_ci_digest_u64(ctx,m->pages) &&
        r2_ci_concept_hash_bytes(inventory,itag,sizeof(itag)-1) &&
        r2_ci_concept_hash_bytes(inventory,m->target.bytes,16) &&
        r2_ci_concept_hash_bytes(inventory,m->journal.bytes,16) &&
        r2_ci_concept_hash_bytes(inventory,m->review,32) &&
        r2_ci_digest_u64(inventory,(uint64_t)m->candidate) &&
        r2_ci_digest_u64(inventory,m->count) &&
        r2_ci_concept_hash_bytes(chain,ctag,sizeof(ctag)-1) &&
        r2_ci_concept_hash_bytes(chain,m->inventory,32) &&
        r2_ci_digest_u64(chain,(uint64_t)m->thread) &&
        r2_ci_digest_u64(chain,(uint64_t)m->start);
    size_t roots=0;
    for(size_t i=0;ok && i<m->count;i++) {
        const R2CIManifestSource *s=&m->sources[i];const R2CIRevision *r=&s->source;
        const R2CICumulativeRationale *a=&s->rationale;
        ok=r2_evidence_key_valid(&r->key) && r->status==R2_CI_RESOLVED &&
            r->known==R2_CI_REV_PRESENT && r->revision>0 && r->observation>=r->revision &&
            s->roles && !(s->roles&~31u);
        for(size_t j=0;ok && j<i;j++)
            if(r2_evidence_key_equal(&r->key,&m->sources[j].source.key)) ok=0;
        if(!ok) break;
        ok=r2_ci_concept_hash_bytes(inventory,r->key.generation.bytes,16) &&
            r2_ci_digest_u64(inventory,r->key.owner) &&
            r2_ci_digest_u64(inventory,(uint64_t)r->key.id) &&
            r2_ci_digest_u64(inventory,s->roles) &&
            r2_ci_digest_u64(inventory,(uint64_t)r->revision) &&
            r2_ci_concept_hash_bytes(inventory,r->digest,32) &&
            r2_ci_concept_hash_bytes(ctx,r->key.generation.bytes,16) &&
            r2_ci_digest_u64(ctx,r->key.owner) && r2_ci_digest_u64(ctx,(uint64_t)r->key.id) &&
            r2_ci_digest_u64(ctx,s->roles) && r2_ci_digest_u64(ctx,(uint64_t)r->observation) &&
            r2_ci_digest_u64(ctx,(uint64_t)r->revision) && r2_ci_concept_hash_bytes(ctx,r->digest,32);
        if(!ok) break;
        if(r->key.owner==R2_EVIDENCE_LIFE_LOG) {
            unsigned char actual[32];
            ok=r2_evidence_key_equal(&r->key,&a->key) &&
                a->ref.receipt>0 && a->ref.receipt<m->page[0].receipt &&
                a->ref.version>=m->start && a->ref.version<m->page[0].version &&
                s->assessment_observation>=r->revision && s->assessment_observation<=r->observation &&
                a->ref.slot>=1 && a->ref.slot<=R2_CI_CUMULATIVE_SLOTS &&
                memchr(a->assessment.note,0,sizeof(a->assessment.note)) &&
                r2_input_is_utf8(a->assessment.note) &&
                r2_ci_assessment_digest(a->assessment.kind,a->assessment.note,strlen(a->assessment.note),actual) &&
                !memcmp(actual,a->ref.rationale_digest,32);
            for(size_t j=0;ok && j<i;j++) {
                const R2CICumulativeRationale *prior=&m->sources[j].rationale;
                if(prior->ref.receipt==a->ref.receipt && prior->ref.slot==a->ref.slot) ok=0;
            }
            if(ok) ok=r2_ci_digest_u64(ctx,(uint64_t)a->ref.receipt) &&
                r2_ci_digest_u64(ctx,(uint64_t)a->ref.version) &&
                r2_ci_digest_u64(ctx,a->ref.slot) &&
                r2_ci_digest_u64(ctx,(uint64_t)s->assessment_observation) &&
                r2_ci_concept_hash_bytes(ctx,a->ref.rationale_digest,32);
            roots++;
        } else if(r->key.owner==R2_EVIDENCE_SENSORY_INDEX) {
            int linked=0;
            for(size_t j=0;j<m->count;j++) {
                const R2EvidenceKey *k=&m->sources[j].source.key;
                if(k->owner==R2_EVIDENCE_LIFE_LOG && k->id==r->key.id &&
                    !memcmp(k->generation.bytes,r->key.generation.bytes,16)) linked=1;
            }
            ok=linked && s->roles==R2_CI_CONCEPT_EVIDENCE && !s->assessment_observation && !a->ref.receipt &&
                !a->ref.version && !a->ref.slot && !a->assessment.kind && !a->assessment.note[0];
        } else ok=0;
    }
    if(roots!=m->roots) ok=0;
    size_t after=0;
    for(size_t i=0;ok && i<m->pages;i++) {
        const R2CIManifestPage *p=&m->page[i],*prior=i?&m->page[i-1]:NULL;
        size_t width=m->roots-after<2?m->roots-after:2;
        unsigned char actual[32],zero[32]={0};
        ok=width && p->from==after && p->through==after+width &&
            p->receipt>(prior?prior->receipt:0) && p->version>(prior?prior->version:m->start) &&
            p->version<=m->version && p->prior_receipt==(prior?prior->receipt:0) &&
            !memcmp(p->prior_digest,prior?prior->digest:zero,32) &&
            memchr(p->note,0,sizeof(p->note)) && r2_input_is_utf8(p->note) &&
            r2_ci_synthesis_digest(p->note,strlen(p->note),actual) && !memcmp(actual,p->digest,32);
        if(ok) ok=r2_ci_digest_u64(chain,(uint64_t)p->receipt) &&
            r2_ci_digest_u64(chain,(uint64_t)p->version) && r2_ci_digest_u64(chain,p->through) &&
            r2_ci_concept_hash_bytes(chain,p->digest,32) &&
            r2_ci_digest_u64(ctx,(uint64_t)p->receipt) && r2_ci_digest_u64(ctx,(uint64_t)p->version) &&
            r2_ci_digest_u64(ctx,p->from) && r2_ci_digest_u64(ctx,p->through) &&
            r2_ci_digest_u64(ctx,(uint64_t)p->prior_receipt) &&
            r2_ci_concept_hash_bytes(ctx,p->prior_digest,32) && r2_ci_concept_hash_bytes(ctx,p->digest,32);
        after=p->through;
    }
    unsigned char ih[32],ch[32];unsigned int n=0;
    if(ok) ok=after==m->roots && EVP_DigestFinal_ex(inventory,ih,&n)==1 && n==32 &&
        !memcmp(ih,m->inventory,32) && EVP_DigestFinal_ex(chain,ch,&n)==1 && n==32 &&
        !memcmp(ch,m->chain,32) && EVP_DigestFinal_ex(ctx,out,&n)==1 && n==32;
    EVP_MD_CTX_free(ctx);EVP_MD_CTX_free(inventory);EVP_MD_CTX_free(chain);
    return ok?0:-1;
}

/* Recover the actual assessment-time source receipt. The later
 * selection may have observed the unchanged revision repeatedly. */
static inline int r2_ci_manifest_assessment_observation_tx(sqlite3 *work,R2CIManifestSource *s)
{
    const R2CIAssessmentRef *a=&s->rationale.ref;const R2CIRevision *r=&s->source;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT observation FROM main.ci_concept_reasoning_source "
        "WHERE receipt=?1 AND slot=?2 AND generation=?3 AND native_id=?4 AND revision=?5 AND digest=?6;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,a->receipt);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,(int64_t)a->slot);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,r->key.generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,r->key.id);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,r->revision);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,r->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {
        s->assessment_observation=sqlite3_column_int64(st,0);
        rc=s->assessment_observation>=r->revision && s->assessment_observation<=r->observation?
            sqlite3_step(st):SQLITE_ERROR;
    } else rc=SQLITE_ERROR;
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* Export under the workspace read snapshot. All previous synthesis pages
 * and rationale slots have already been verified by synthesis_plan_tx.
 * Reconstruct exact identities rather than trusting a final summary. */
static inline int r2_ci_manifest_export_tx(sqlite3 *work,const R2CIConceptSelection *sel,
    R2CICumulativeManifest *out)
{
    if(!out) return -1;
    *out=(R2CICumulativeManifest){0};
    if(!work || sqlite3_get_autocommit(work) || !sel) return -1;
    R2CICumulativePlan coverage={0};
    int rc=r2_ci_cumulative_plan_tx(work,sel,&coverage);
    if(rc!=1) return rc;
    if(!coverage.start || coverage.done!=coverage.total) return 0;
    R2CISynthesisPlan synth={0};
    rc=r2_ci_synthesis_plan_tx(work,sel,&coverage,&synth);
    if(rc!=1) return rc;
    if(synth.count || synth.after!=coverage.total) return 0;
    R2CICumulativeManifest *m=out;
    m->workspace=sel->workspace;m->target=sel->review.target;m->journal=sel->review.journal;
    m->candidate=sel->review.candidate;m->thread=sel->thread;m->start=coverage.start;m->version=sel->version;
    m->count=sel->refresh.sources.count;m->roots=coverage.total;
    memcpy(m->review,sel->review.digest,32);memcpy(m->inventory,coverage.inventory,32);memcpy(m->chain,synth.chain,32);
    size_t root=0;
    for(size_t i=0;i<m->count;i++) {
        m->sources[i].source=sel->refresh.observations[i].receipt;
        m->sources[i].roles=sel->refresh.sources.sources[i].roles&~R2_CI_CONCEPT_ROTATING_COMPARISON;
        if(m->sources[i].source.key.owner==R2_EVIDENCE_LIFE_LOG &&
            (r2_ci_synthesis_rationale_tx(work,sel,&coverage,root++,&m->sources[i].rationale) ||
             r2_ci_manifest_assessment_observation_tx(work,&m->sources[i]))) goto fail;
    }
    if(root!=m->roots) goto fail;
    sqlite3_stmt *st=NULL;
    rc=sqlite3_prepare_v2(work,
        "SELECT receipt,version,from_count,through_count,prior_receipt,prior_digest,note,note_digest "
        "FROM main.ci_cumulative_synthesis WHERE thread=?1 AND start_version=?2 ORDER BY through_count LIMIT 22;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,m->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,m->start);
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(m->pages>=R2_CI_MANIFEST_PAGE_MAX) {rc=SQLITE_ERROR;break;}
        R2CIManifestPage *p=&m->page[m->pages];
        p->receipt=sqlite3_column_int64(st,0);p->version=sqlite3_column_int64(st,1);
        int64_t from=sqlite3_column_int64(st,2),through=sqlite3_column_int64(st,3);
        p->prior_receipt=sqlite3_column_int64(st,4);
        const void *prior=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==32?sqlite3_column_blob(st,5):NULL;
        const void *digest=sqlite3_column_type(st,7)==SQLITE_BLOB && sqlite3_column_bytes(st,7)==32?sqlite3_column_blob(st,7):NULL;
        if(from<0 || through<=from || through>R2_CI_MANIFEST_ROOT_MAX || !digest ||
            r2_ci_concept_text(st,6,p->note,sizeof(p->note)) ||
            (from && !prior) || (!from && sqlite3_column_type(st,5)!=SQLITE_NULL)) {rc=SQLITE_ERROR;break;}
        p->from=(size_t)from;p->through=(size_t)through;
        if(prior) memcpy(p->prior_digest,prior,32);
        memcpy(p->digest,digest,32);m->pages++;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || r2_ci_manifest_hash(m,m->digest)) goto fail;
    return 1;
fail:
    *out=(R2CICumulativeManifest){0};return -1;
}
static inline int r2_ci_manifest_export(sqlite3 *work,const R2CIConceptSelection *sel,R2CICumulativeManifest *out)
{
    if(!work || !sqlite3_get_autocommit(work) || sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_manifest_export_tx(work,sel,out);
    if(r2_ci_finish(work,n>=0)) {*out=(R2CICumulativeManifest){0};return -1;}
    return n;
}

/* Validate a preserved manifest against the complete current registry
 * snapshot. This is not a native refresh. The delivery owner must still
 * visit every dependency outside a destination write transaction. */
static inline int r2_ci_manifest_current_owned_tx(sqlite3 *index,const R2CICumulativeManifest *m,
    R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{
    unsigned char digest[32];
    if(!index || sqlite3_get_autocommit(index) || r2_ci_manifest_hash(m,digest) ||
        memcmp(digest,m->digest,32)) return -1;
    R2CIConceptSources s={0};R2CIConceptReview review={0};
    int n=r2_ci_concept_sources_attention_owned_tx(index,m->candidate,NULL,-1,&s,&review,layout,expected,projected);
    if(n!=1) return n;
    if(memcmp(review.target.bytes,m->target.bytes,16) || memcmp(review.journal.bytes,m->journal.bytes,16) ||
        memcmp(review.digest,m->review,32) || s.count!=m->count ||
        s.history_before || s.comparison_pending || s.comparison_older) return 0;
    for(size_t i=0;i<m->count;i++) {
        const R2CIRevision *r=&m->sources[i].source;
        if(!r2_evidence_key_equal(&s.sources[i].key,&r->key) || s.sources[i].roles!=m->sources[i].roles) return 0;
        n=r2_ci_candidate_receipt_current_tx(index,r);
        if(n<0) return -1;
        if(!n || r2_ci_registry_dependency_tx(index,r)!=R2_CI_RESOLVED) return 0;
    }
    return 1;
}

static inline int r2_ci_manifest_current_using_tx(sqlite3 *index,const R2CICumulativeManifest *m,
    R2CIIndexBinding layout,const void *expected)
{return r2_ci_manifest_current_owned_tx(index,m,layout,expected,NULL);}

static inline int r2_ci_manifest_current_tx(sqlite3 *index,const R2CICumulativeManifest *m)
{return r2_ci_manifest_current_using_tx(index,m,NULL,NULL);}

/* Eligibility is separate from adoption. A contradiction or uncertain
 * assessment requires reconsideration even if prior classification
 * counts look favorable. Require support from distinct native roots,
 * with one outside the formation pair. No mirror adds a vote. */
static inline int r2_ci_manifest_eligible(const R2CICumulativeManifest *m,const R2CIConceptReview *review)
{
    unsigned char digest[32];
    if(!review || r2_ci_manifest_hash(m,digest) || memcmp(digest,m->digest,32) ||
        review->candidate!=m->candidate || memcmp(review->digest,m->review,32) ||
        memcmp(review->target.bytes,m->target.bytes,16) || memcmp(review->journal.bytes,m->journal.bytes,16) ||
        review->comparison_pending || review->comparison_older ||
        r2_ci_meta_learning_eligibility(&review->review)!=R2_CI_LEARN_ELIGIBLE) return 0;
    size_t supporting=0,later=0;
    for(size_t i=0;i<m->count;i++) {
        const R2CIManifestSource *s=&m->sources[i];
        if(s->source.key.owner!=R2_EVIDENCE_LIFE_LOG) continue;
        if(s->rationale.assessment.kind==R2_CI_ASSESS_CONTRADICT || s->rationale.assessment.kind==R2_CI_ASSESS_UNCERTAIN) return 0;
        if(s->rationale.assessment.kind==R2_CI_ASSESS_SUPPORT) {
            supporting++;
            if(!(s->roles&(R2_CI_CONCEPT_SUBJECT|R2_CI_CONCEPT_OBJECT))) later++;
        }
    }
    return supporting>=2 && later>0;
}
#endif
