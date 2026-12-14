#ifndef R2_CI_KNOWLEDGE_RESULT_H
#define R2_CI_KNOWLEDGE_RESULT_H
#include "r2_ci_knowledge_intent.h"
#include "r2_ci_cumulative_manifest_store.h"
#include "r2_ci_extended_result.h"

/* Derived learned relations are revisions of existing directed candidates.
 * They never become synthetic native Life Log edges or independent votes.
 * The adoption decision and its exact sources survive workspace replacement. */
typedef struct {
    R2EvidenceGeneration workspace;
    int64_t receipt,thread,version;
    R2CIConceptReview review;
    R2CIKnowledgeIntent decision;
    size_t count;
    R2CIRevision sources[3];
    R2CIManifestOperation expanded; /* optional complete cumulative adoption */
} R2CIKnowledgeOperation;
typedef struct {int64_t id,basis;} R2CIKnowledgeResult;
typedef enum {
    R2_CI_ADOPTION_NONE=0,R2_CI_ADOPTION_CURRENT,R2_CI_ADOPTION_RECONSIDER,R2_CI_ADOPTION_DISPUTED
} R2CIAdoptionState;
typedef struct {int64_t id;R2CIAdoptionState state;int extended;} R2CIAdoption;

static inline int r2_ci_knowledge_operation_valid(const R2CIKnowledgeOperation *o)
{
    if(!o || !r2_evidence_generation_valid(&o->workspace) || o->receipt<=0 || o->thread<=0 ||
        o->version<=0 || o->review.candidate<=0 || !r2_evidence_generation_valid(&o->review.target) ||
        !r2_evidence_generation_valid(&o->review.journal) || !o->count || o->count>3 ||
        !r2_ci_knowledge_intent_valid(&o->decision,o->count) || o->decision.kind==R2_CI_KNOWLEDGE_NONE) return 0;
    if(o->expanded.receipt) {
        const R2CICumulativeManifest *m=&o->expanded.manifest;
        if(o->decision.kind!=R2_CI_KNOWLEDGE_ADOPT || !r2_ci_manifest_operation_valid(&o->expanded) ||
            o->expanded.receipt!=o->receipt || m->thread!=o->thread || m->version+1!=o->version ||
            m->candidate!=o->review.candidate || memcmp(m->workspace.bytes,o->workspace.bytes,16) ||
            memcmp(m->target.bytes,o->review.target.bytes,16) || memcmp(m->journal.bytes,o->review.journal.bytes,16) ||
            memcmp(m->review,o->review.digest,32)) return 0;
    }
    for(size_t i=0;i<o->count;i++) {
        const R2CIRevision *r=&o->sources[i];
        if(!r2_evidence_key_valid(&r->key) || r->key.owner!=R2_EVIDENCE_LIFE_LOG ||
            r->status!=R2_CI_RESOLVED || r->known!=R2_CI_REV_PRESENT ||
            r->revision<=0 || r->observation<r->revision) return 0;
        for(size_t j=0;j<i;j++) if(r2_evidence_key_equal(&r->key,&o->sources[j].key)) return 0;
        if(o->expanded.receipt) {
            const R2CICumulativeManifest *m=&o->expanded.manifest;
            int found=0;
            for(size_t j=0;j<m->count;j++) if(r2_ci_revision_matches(r,&m->sources[j].source) &&
                r->observation==m->sources[j].source.observation) {found=1;break;}
            if(!found) return 0;
        }
    }
    return 1;
}
static inline int r2_ci_knowledge_result_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_knowledge_result("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,candidate INTEGER NOT NULL REFERENCES ci_candidate(id),"
        "workspace BLOB NOT NULL CHECK(typeof(workspace)='blob' AND length(workspace)=16 AND workspace<>zeroblob(16)),"
        "thread INTEGER NOT NULL CHECK(thread>0),version INTEGER NOT NULL CHECK(version>0),receipt INTEGER NOT NULL CHECK(receipt>0),"
        "kind INTEGER NOT NULL CHECK(kind IN(1,2)),reviewed BLOB NOT NULL CHECK(typeof(reviewed)='blob' AND length(reviewed)=32),"
        "basis INTEGER REFERENCES ci_basis_reaffirmation(id),source_count INTEGER NOT NULL CHECK(source_count BETWEEN 1 AND 3),"
        "UNIQUE(workspace,thread,version),UNIQUE(workspace,receipt),"
        "CHECK((kind=1 AND basis IS NOT NULL AND basis>0) OR (kind=2 AND basis IS NULL)));"
        "CREATE INDEX IF NOT EXISTS main.ci_knowledge_result_candidate ON ci_knowledge_result(candidate,kind,id DESC);"
        "CREATE TABLE IF NOT EXISTS main.ci_knowledge_result_source("
        "result INTEGER NOT NULL REFERENCES ci_knowledge_result(id),slot INTEGER NOT NULL CHECK(slot BETWEEN 1 AND 3),"
        "source INTEGER NOT NULL REFERENCES ci_ref(id),observation INTEGER NOT NULL,"
        "revision INTEGER NOT NULL CHECK(revision>0 AND observation>=revision),"
        "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),"
        "PRIMARY KEY(result,slot),UNIQUE(result,source));",
        NULL,NULL,NULL)==SQLITE_OK;
    if(r2_ci_finish(db,ok)) return -1;
    return r2_ci_manifest_store_init(db);
}

/* Legacy read-only indexes may predate the optional cumulative ledger. */
static inline int r2_ci_knowledge_manifest_named_tx(sqlite3 *db,R2CIManifestStoreNames names,
    const R2EvidenceGeneration *workspace,int64_t receipt,R2CIManifestOperation *out)
{
    *out=(R2CIManifestOperation){0};
    int64_t present=0,id=0;
    if(names<0 || names>=R2_CI_MANIFEST_NAMES_COUNT ||
        r2_ci_scalar(db,r2_ci_manifest_read_sql[names].present,&present)) return -1;
    if(present) return r2_ci_manifest_store_read_named_tx(db,names,workspace,receipt,out,&id);
    if(names!=R2_CI_MANIFEST_NAMES_LEGACY) return -1;
    /* A missing optional table is legitimate on an older read-only index,
       but not for an operation whose independent identity survived. */
    int installed=0;unsigned char digest[32];
    int marked=r2_ci_manifest_identity_named_tx(db,names,workspace,receipt,&installed,digest);
    return marked==0?0:-1;
}

static inline int r2_ci_knowledge_manifest_tx(sqlite3 *db,const R2EvidenceGeneration *workspace,
    int64_t receipt,R2CIManifestOperation *out)
{return r2_ci_knowledge_manifest_named_tx(db,R2_CI_MANIFEST_NAMES_LEGACY,workspace,receipt,out);}

static inline int r2_ci_knowledge_bind_operation(sqlite3_stmt *st,const R2CIKnowledgeOperation *o)
{
    int rc=sqlite3_bind_blob(st,1,o->workspace.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,o->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,o->version);
    return rc;
}

/* Reaffirmation is attached to the exact directed endpoint pair. It is
 * not a new formation offer and does not modify the original origin. */
static inline int r2_ci_basis_bind(sqlite3_stmt *st,const R2CIKnowledgeOperation *o,
    const int64_t refs[2])
{
    int rc=r2_ci_knowledge_bind_operation(st,o);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,o->review.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,o->review.digest,32,SQLITE_TRANSIENT);
    for(size_t i=0;rc==SQLITE_OK && i<2;i++) {
        const R2CIRevision *r=&o->sources[o->decision.slot[i]-1];
        int col=8+(int)i*5;
        rc=sqlite3_bind_int64(st,6+(int)i,refs[i]);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,col,r->observation);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,col+1,r->revision);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,col+2,r->digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,col+3,(int64_t)o->decision.offset[i]);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,col+4,(int64_t)o->decision.length[i]);
    }
    return rc;
}
static inline int r2_ci_basis_refs_tx(sqlite3 *db,const R2CIKnowledgeOperation *o,int64_t refs[2])
{
    for(size_t i=0;i<2;i++) {
        const R2EvidenceKey *key=&o->sources[o->decision.slot[i]-1].key;
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(db,"SELECT id FROM main.ci_ref WHERE generation=?1 AND owner=?2 AND native_id=?3;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=r2_ci_bind_key(st,key);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER &&
            (refs[i]=sqlite3_column_int64(st,0))>0) rc=sqlite3_step(st);
        else rc=SQLITE_ERROR;
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    }
    return refs[0]!=refs[1]?0:-1;
}
static inline int r2_ci_basis_exact_tx(sqlite3 *db,const R2CIKnowledgeOperation *o,int64_t id)
{
    int64_t refs[2]={0};
    if(id<=0 || r2_ci_basis_refs_tx(db,o,refs)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT 1 FROM main.ci_basis_reaffirmation r JOIN main.ci_candidate c ON c.id=r.candidate "
        "WHERE r.workspace=?1 AND r.thread=?2 AND r.version=?3 AND r.candidate=?4 AND r.reviewed=?5 "
        "AND r.subject=?6 AND r.object=?7 AND r.subject=c.subject AND r.object=c.object "
        "AND r.subject_observation=?8 AND r.subject_revision=?9 AND r.subject_digest=?10 "
        "AND r.subject_offset=?11 AND r.subject_length=?12 AND r.object_observation=?13 "
        "AND r.object_revision=?14 AND r.object_digest=?15 AND r.object_offset=?16 AND r.object_length=?17 AND r.id=?18;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=r2_ci_basis_bind(st,o,refs);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,18,id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}
static inline int r2_ci_basis_insert_tx(sqlite3 *db,const R2CIKnowledgeOperation *o,int64_t *id)
{
    *id=0;
    int64_t refs[2]={0};
    if(r2_ci_basis_refs_tx(db,o,refs)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_basis_reaffirmation(workspace,thread,version,candidate,reviewed,subject,object,"
        "subject_observation,subject_revision,subject_digest,subject_offset,subject_length,"
        "object_observation,object_revision,object_digest,object_offset,object_length) "
        "SELECT ?1,?2,?3,c.id,?5,c.subject,c.object,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17 "
        "FROM main.ci_candidate c WHERE c.id=?4 AND c.subject=?6 AND c.object=?7;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=r2_ci_basis_bind(st,o,refs);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t result=sqlite3_last_insert_rowid(db);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1 ||
        r2_ci_basis_exact_tx(db,o,result)) return -1;
    *id=result;return 0;
}

/* Exact replay, including all source receipts and the actual basis row.
 * A later correction or adoption does not change this historical result. */
static inline int r2_ci_knowledge_result_read_named_using_tx(sqlite3 *db,const R2CIKnowledgeOperation *o,
    R2CIManifestStoreNames names,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected,R2CIKnowledgeResult *out)
{
    if(!out) return -1;
    *out=(R2CIKnowledgeResult){0};
    if(!db || !r2_ci_knowledge_operation_valid(o) ||
        (names!=R2_CI_MANIFEST_NAMES_LEGACY && names!=R2_CI_MANIFEST_NAMES_INDEX) ||
        (layout && (sqlite3_get_autocommit(db) || !layout(db,expected)))) return -1;
    R2CIIndexTokens tokens={0};
    if(r2_ci_index_tokens_tx(db,layout,expected,projected,&tokens) ||
        memcmp(tokens.target.bytes,o->review.target.bytes,16) || memcmp(tokens.journal.bytes,o->review.journal.bytes,16)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT id,basis,candidate,kind,reviewed,receipt,source_count FROM main.ci_knowledge_result "
        "WHERE workspace=?1 AND thread=?2 AND version=?3;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=r2_ci_knowledge_bind_operation(st,o);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIKnowledgeResult v={0};
    if(found) {
        v.id=sqlite3_column_int64(st,0);v.basis=sqlite3_column_int64(st,1);
        const void *d=sqlite3_column_type(st,4)==SQLITE_BLOB && sqlite3_column_bytes(st,4)==32?sqlite3_column_blob(st,4):NULL;
        int ok=sqlite3_column_type(st,0)==SQLITE_INTEGER && v.id>0 &&
            (o->decision.kind==R2_CI_KNOWLEDGE_REAFFIRM?
             sqlite3_column_type(st,1)==SQLITE_INTEGER && v.basis>0:sqlite3_column_type(st,1)==SQLITE_NULL) &&
            sqlite3_column_type(st,2)==SQLITE_INTEGER && sqlite3_column_int64(st,2)==o->review.candidate &&
            sqlite3_column_type(st,3)==SQLITE_INTEGER && sqlite3_column_int64(st,3)==(int64_t)o->decision.kind &&
            d && !memcmp(d,o->review.digest,32) && sqlite3_column_type(st,5)==SQLITE_INTEGER &&
            sqlite3_column_int64(st,5)==o->receipt && sqlite3_column_type(st,6)==SQLITE_INTEGER &&
            sqlite3_column_int64(st,6)==(int64_t)o->count;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        "SELECT s.slot,r.generation,r.owner,r.native_id,s.observation,s.revision,s.digest "
        "FROM main.ci_knowledge_result_source s LEFT JOIN main.ci_ref r ON r.id=s.source "
        "WHERE s.result=?1 ORDER BY s.slot LIMIT 4;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v.id);
    size_t n=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(n>=o->count) {rc=SQLITE_ERROR;break;}
        const R2CIRevision *x=&o->sources[n];R2EvidenceKey key={0};
        const void *d=sqlite3_column_type(st,6)==SQLITE_BLOB && sqlite3_column_bytes(st,6)==32?sqlite3_column_blob(st,6):NULL;
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_int64(st,0)!=(int64_t)n+1 ||
            r2_ci_relation_key(st,1,&key) || !r2_evidence_key_equal(&key,&x->key) ||
            sqlite3_column_type(st,4)!=SQLITE_INTEGER || sqlite3_column_int64(st,4)!=x->observation ||
            sqlite3_column_type(st,5)!=SQLITE_INTEGER || sqlite3_column_int64(st,5)!=x->revision ||
            !d || memcmp(d,x->digest,32)) {rc=SQLITE_ERROR;break;}
        n++;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || n!=o->count ||
        (v.basis && r2_ci_basis_exact_tx(db,o,v.basis))) return -1;
    R2CIManifestOperation expanded={0};
    int manifest=r2_ci_knowledge_manifest_named_tx(db,names,
        &o->workspace,o->receipt,&expanded);
    if(manifest<0 || (manifest!=0)!=(o->expanded.receipt!=0) ||
        (manifest && memcmp(expanded.digest,o->expanded.digest,32))) return -1;
    *out=v;return 1;
}

/* The single-file experiment's historical layout-aware API retains its
 * prefixed namespace. Split prepared roles use explicit legacy names
 * plus a role-bound transaction; layout no longer has to imply naming. */
static inline int r2_ci_knowledge_result_read_using_tx(sqlite3 *db,const R2CIKnowledgeOperation *o,
    R2CIIndexBinding layout,const void *expected,R2CIKnowledgeResult *out)
{return r2_ci_knowledge_result_read_named_using_tx(db,o,
    layout?R2_CI_MANIFEST_NAMES_INDEX:R2_CI_MANIFEST_NAMES_LEGACY,layout,expected,NULL,out);}

static inline int r2_ci_knowledge_result_read_tx(sqlite3 *db,const R2CIKnowledgeOperation *o,
    R2CIKnowledgeResult *out)
{return r2_ci_knowledge_result_read_using_tx(db,o,NULL,NULL,out);}

/* Query the most recent adopted revision only. The proposition is still
 * owned by ci_candidate and the original sources. An observed change
 * requires reconsideration, not erasure or automatic re-adoption. */
static inline int r2_ci_bounded_adoption_named_using_tx(sqlite3 *db,const R2CIConceptReview *review,R2CIAdoption *out,
    R2CIManifestStoreNames names,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{
    if(!out) return -1;
    *out=(R2CIAdoption){0};
    if(!db || sqlite3_get_autocommit(db) || !review || review->candidate<=0 ||
        (names!=R2_CI_MANIFEST_NAMES_LEGACY && names!=R2_CI_MANIFEST_NAMES_INDEX) ||
        (layout && !layout(db,expected))) return -1;
    int64_t exists=0;
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_knowledge_result';",&exists)) return -1;
    if(!exists) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT id,reviewed,source_count,workspace,receipt,thread,version FROM main.ci_knowledge_result WHERE candidate=?1 AND kind=2 ORDER BY id DESC LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,review->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIAdoption v={0};size_t count=0;
    R2EvidenceGeneration workspace={0};int64_t receipt=0,thread=0,version=0;unsigned char reviewed[32]={0};
    if(found) {
        v.id=sqlite3_column_int64(st,0);
        const void *d=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==32?sqlite3_column_blob(st,1):NULL;
        int64_t n=sqlite3_column_int64(st,2);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || v.id<=0 || !d ||
            sqlite3_column_type(st,2)!=SQLITE_INTEGER || n<1 || n>3 ||
            r2_ci_manifest_blob(st,3,workspace.bytes,16) || !r2_evidence_generation_valid(&workspace) ||
            sqlite3_column_type(st,4)!=SQLITE_INTEGER || (receipt=sqlite3_column_int64(st,4))<=0 ||
            sqlite3_column_type(st,5)!=SQLITE_INTEGER || (thread=sqlite3_column_int64(st,5))<=0 ||
            sqlite3_column_type(st,6)!=SQLITE_INTEGER || (version=sqlite3_column_int64(st,6))<=0) rc=SQLITE_ERROR;
        else {
            memcpy(reviewed,d,32);count=(size_t)n;
            R2CILearnEligibility e=r2_ci_meta_learning_eligibility(&review->review);
            v.state=e==R2_CI_LEARN_DISPUTED?R2_CI_ADOPTION_DISPUTED:
                e==R2_CI_LEARN_ELIGIBLE && !review->comparison_pending && !review->comparison_older &&
                !memcmp(d,review->digest,32)?R2_CI_ADOPTION_CURRENT:R2_CI_ADOPTION_RECONSIDER;
            rc=sqlite3_step(st);
        }
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) {
        /* Read and validate the preserved source set, even for a historical
           adoption. A current label additionally needs complete matching
           source coverage, not just a coincidentally matching digest. */
        st=NULL;
        rc=sqlite3_prepare_v2(db,
            "SELECT s.slot,r.generation,r.owner,r.native_id,s.observation,s.revision,s.digest "
            "FROM main.ci_knowledge_result_source s LEFT JOIN main.ci_ref r ON r.id=s.source "
            "WHERE s.result=?1 ORDER BY s.slot LIMIT 4;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v.id);
        R2CIRevision receipts[3]={0};size_t n=0;
        if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
            if(n>=count) {rc=SQLITE_ERROR;break;}
            R2CIRevision *x=&receipts[n];
            const void *d=sqlite3_column_type(st,6)==SQLITE_BLOB && sqlite3_column_bytes(st,6)==32?sqlite3_column_blob(st,6):NULL;
            x->observation=sqlite3_column_int64(st,4);x->revision=sqlite3_column_int64(st,5);
            x->status=R2_CI_RESOLVED;x->known=R2_CI_REV_PRESENT;
            if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_int64(st,0)!=(int64_t)n+1 ||
                r2_ci_relation_key(st,1,&x->key) || x->key.owner!=R2_EVIDENCE_LIFE_LOG ||
                sqlite3_column_type(st,4)!=SQLITE_INTEGER || sqlite3_column_type(st,5)!=SQLITE_INTEGER ||
                x->revision<=0 || x->observation<x->revision || !d) {rc=SQLITE_ERROR;break;}
            memcpy(x->digest,d,32);
            for(size_t j=0;j<n;j++) if(r2_evidence_key_equal(&x->key,&receipts[j].key)) {rc=SQLITE_ERROR;break;}
            if(rc!=SQLITE_ROW) break;
            n++;
        }
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || n!=count) return -1;
        R2CIManifestOperation expanded={0};
        int has=r2_ci_knowledge_manifest_named_tx(db,names,
            &workspace,receipt,&expanded);
        if(has<0) return -1;
        if(has) {
            const R2CICumulativeManifest *m=&expanded.manifest;
            if(m->candidate!=review->candidate || m->thread!=thread || m->version+1!=version ||
                memcmp(m->target.bytes,review->target.bytes,16) || memcmp(m->journal.bytes,review->journal.bytes,16) ||
                memcmp(m->review,reviewed,32)) return -1;
            for(size_t i=0;i<count;i++) {
                int matched=0;
                for(size_t j=0;j<m->count;j++) if(r2_ci_revision_matches(&receipts[i],&m->sources[j].source) &&
                    receipts[i].observation==m->sources[j].source.observation) {matched=1;break;}
                if(!matched) return -1;
            }
            if(v.state==R2_CI_ADOPTION_CURRENT) {
                int n=r2_ci_manifest_current_owned_tx(db,m,layout,expected,projected);
                if(n<0) return -1;
                if(!n || !r2_ci_manifest_eligible(m,review)) v.state=R2_CI_ADOPTION_RECONSIDER;
            }
        } else if(v.state==R2_CI_ADOPTION_CURRENT) {
            R2CIConceptSources s={0};R2CIConceptReview current={0};
            if(r2_ci_concept_sources_attention_owned_tx(db,review->candidate,NULL,-1,&s,&current,layout,expected,projected)!=1 ||
                !r2_ci_concept_same(review,&current) || !r2_ci_knowledge_complete_input(&s,receipts,count)) return -1;
            for(size_t i=0;i<count;i++)
                if(r2_ci_candidate_receipt_current_tx(db,&receipts[i])!=1 ||
                    r2_ci_registry_dependency_tx(db,&receipts[i])!=R2_CI_RESOLVED) return -1;
        }
    }
    *out=v;return found;
}

static inline int r2_ci_bounded_adoption_using_tx(sqlite3 *db,const R2CIConceptReview *review,R2CIAdoption *out,
    R2CIIndexBinding layout,const void *expected)
{return r2_ci_bounded_adoption_named_using_tx(db,review,out,
    layout?R2_CI_MANIFEST_NAMES_INDEX:R2_CI_MANIFEST_NAMES_LEGACY,layout,expected,NULL);}

static inline int r2_ci_bounded_adoption_tx(sqlite3 *db,const R2CIConceptReview *review,R2CIAdoption *out)
{return r2_ci_bounded_adoption_using_tx(db,review,out,NULL,NULL);}

/* A separate publication ledger keeps old binaries from interpreting an
 * extended result as adoption based solely on the three decision slots. */
static inline int r2_ci_adoption_named_using_tx(sqlite3 *db,const R2CIConceptReview *review,R2CIAdoption *out,
    R2CIManifestStoreNames names,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{
    int bounded=r2_ci_bounded_adoption_named_using_tx(db,review,out,names,layout,expected,projected);
    if(bounded<0 || out->state==R2_CI_ADOPTION_CURRENT) return bounded;
    R2CIExtendedResultReceipt receipt={0};
    R2CIExtendedStage stage={0};R2CIExtendedManifestCursor cursor={0};int64_t id=0;
    int found=r2_ci_extended_result_read_named_tx(db,names==R2_CI_MANIFEST_NAMES_INDEX?R2_CI_STAGE_NAMES_INDEX:R2_CI_STAGE_NAMES_LEGACY,
        NULL,0,review->candidate,&receipt,&stage,&cursor,&id);
    if(found!=1) return found<0?-1:bounded;
    *out=(R2CIAdoption){.id=id,.extended=1,.state=R2_CI_ADOPTION_RECONSIDER};
    if(r2_ci_meta_learning_eligibility(&review->review)==R2_CI_LEARN_DISPUTED)
        out->state=R2_CI_ADOPTION_DISPUTED;
    else if(r2_ci_extended_manifest_eligible(&stage.header,&cursor,review))
        out->state=R2_CI_ADOPTION_CURRENT;
    return 1;
}

static inline int r2_ci_adoption_using_tx(sqlite3 *db,const R2CIConceptReview *review,R2CIAdoption *out,
    R2CIIndexBinding layout,const void *expected)
{return r2_ci_adoption_named_using_tx(db,review,out,
    layout?R2_CI_MANIFEST_NAMES_INDEX:R2_CI_MANIFEST_NAMES_LEGACY,layout,expected,NULL);}

static inline int r2_ci_adoption_tx(sqlite3 *db,const R2CIConceptReview *review,R2CIAdoption *out)
{return r2_ci_adoption_using_tx(db,review,out,NULL,NULL);}

/* Read-only original eligibility predicate. Return 0 eligible, 1
 * semantic rejection, -1 error. A terminal disposition can recheck
 * this predicate without attempting or rolling back a knowledge write. */
static inline int r2_ci_knowledge_eligible_named_using_tx(sqlite3 *db,const R2CIKnowledgeOperation *o,
    R2CIManifestStoreNames names,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{
    if(!db || sqlite3_get_autocommit(db) || !r2_ci_knowledge_operation_valid(o) ||
        (names!=R2_CI_MANIFEST_NAMES_LEGACY && names!=R2_CI_MANIFEST_NAMES_INDEX) ||
        (layout && !layout(db,expected))) return -1;
    R2CIConceptSources s={0};R2CIConceptReview current={0};
    int found=r2_ci_concept_sources_attention_owned_tx(db,o->review.candidate,NULL,-1,&s,&current,layout,expected,projected);
    if(found<0) return -1;
    if(!found || !r2_ci_concept_same(&o->review,&current)) return 1;
    for(size_t i=0;i<o->count;i++) {
        int n=r2_ci_candidate_receipt_current_tx(db,&o->sources[i]);
        if(n<0) return -1;
        if(!n || r2_ci_registry_dependency_tx(db,&o->sources[i])!=R2_CI_RESOLVED) return 1;
        size_t j=0;
        for(;j<s.count;j++) if(r2_evidence_key_equal(&s.sources[j].key,&o->sources[i].key)) break;
        if(j==s.count) return 1;
    }
    if(o->decision.kind==R2_CI_KNOWLEDGE_REAFFIRM) {
        if(s.history_before || s.comparison_pending || s.comparison_older ||
            r2_ci_meta_basis_state(&current.review)==R2_CI_ORIGIN_CURRENT) return 1;
        for(size_t i=0;i<2;i++) {
            unsigned role=i?R2_CI_CONCEPT_OBJECT:R2_CI_CONCEPT_SUBJECT;
            const R2EvidenceKey *key=&o->sources[o->decision.slot[i]-1].key;
            size_t j=0;
            for(;j<s.count;j++) if((s.sources[j].roles&role) && r2_evidence_key_equal(&s.sources[j].key,key)) break;
            if(j==s.count) return 1;
        }
    } else {
        if(r2_ci_meta_learning_eligibility(&current.review)!=R2_CI_LEARN_ELIGIBLE) return 1;
        if(o->expanded.receipt) {
            int n=r2_ci_manifest_current_owned_tx(db,&o->expanded.manifest,layout,expected,projected);
            if(n<0) return -1;
            if(!n || !r2_ci_manifest_eligible(&o->expanded.manifest,&current)) return 1;
        } else if(!r2_ci_knowledge_complete_input(&s,o->sources,o->count)) return 1;
        R2CIAdoption existing={0};
        if(r2_ci_adoption_named_using_tx(db,&current,&existing,names,layout,expected,projected)<0) return -1;
        if(existing.state==R2_CI_ADOPTION_CURRENT) return 1;
    }
    return 0;
}

static inline int r2_ci_knowledge_eligible_using_tx(sqlite3 *db,const R2CIKnowledgeOperation *o,
    R2CIIndexBinding layout,const void *expected)
{return r2_ci_knowledge_eligible_named_using_tx(db,o,
    layout?R2_CI_MANIFEST_NAMES_INDEX:R2_CI_MANIFEST_NAMES_LEGACY,layout,expected,NULL);}

/* Caller owns an index write transaction and has freshly resolved every
 * original supplied native utterance. Return 0 committed/replayed, 1
 * obsolete/ineligible, -1 failure. Caller rolls back nonzero results. */
static inline int r2_ci_knowledge_result_commit_named_using_tx(sqlite3 *db,const R2CIKnowledgeOperation *o,
    R2CIManifestStoreNames names,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected,R2CIKnowledgeResult *out)
{
    if(!out) return -1;
    *out=(R2CIKnowledgeResult){0};
    if(!db || sqlite3_get_autocommit(db) || !r2_ci_knowledge_operation_valid(o) ||
        (layout && (sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE || !layout(db,expected)))) return -1;
    R2CIKnowledgeResult v={0};int found=r2_ci_knowledge_result_read_named_using_tx(db,o,names,layout,expected,projected,&v);
    if(found<0) return -1;
    if(found) {*out=v;return 0;}
    int eligibility=r2_ci_knowledge_eligible_named_using_tx(db,o,names,layout,expected,projected);
    if(eligibility) return eligibility;
    if(o->decision.kind==R2_CI_KNOWLEDGE_REAFFIRM && r2_ci_basis_insert_tx(db,o,&v.basis)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_knowledge_result(workspace,thread,version,receipt,candidate,kind,reviewed,basis,source_count) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=r2_ci_knowledge_bind_operation(st,o);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,o->receipt);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,o->review.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,6,o->decision.kind);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,o->review.digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK && v.basis) rc=sqlite3_bind_int64(st,8,v.basis);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,9,(int64_t)o->count);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    v.id=sqlite3_last_insert_rowid(db);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1 || v.id<=0) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_knowledge_result_source(result,slot,source,observation,revision,digest) "
        "VALUES(?1,?2,?3,?4,?5,?6);",-1,&st,NULL);
    for(size_t i=0;rc==SQLITE_OK && i<o->count;i++) {
        const R2CIRevision *r=&o->sources[i];int64_t ref=0;
        /* A partition may resolve only an existing projected reference.
           The canonical authority owns allocation, including no-op INSERTs. */
        if(layout?r2_ci_ref_read_tx(db,&r->key,&ref)!=1:r2_ci_ref(db,&r->key,&ref)!=0) {rc=SQLITE_ERROR;break;}
        rc=sqlite3_bind_int64(st,1,v.id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,(int64_t)i+1);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,ref);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,r->observation);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,r->revision);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,r->digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(db)==1?sqlite3_reset(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_OK) return -1;
    if(o->expanded.receipt) {
        int64_t manifest=0;
        if(r2_ci_manifest_store_put_named_tx(db,names,
            &o->expanded,&manifest) || manifest<=0) return -1;
    }
    R2CIKnowledgeResult saved={0};
    if(r2_ci_knowledge_result_read_named_using_tx(db,o,names,layout,expected,projected,&saved)!=1 || saved.id!=v.id || saved.basis!=v.basis) return -1;
    *out=v;return 0;
}

static inline int r2_ci_knowledge_result_commit_using_tx(sqlite3 *db,const R2CIKnowledgeOperation *o,
    R2CIIndexBinding layout,const void *expected,R2CIKnowledgeResult *out)
{return r2_ci_knowledge_result_commit_named_using_tx(db,o,
    layout?R2_CI_MANIFEST_NAMES_INDEX:R2_CI_MANIFEST_NAMES_LEGACY,layout,expected,NULL,out);}

static inline int r2_ci_knowledge_result_commit_tx(sqlite3 *db,const R2CIKnowledgeOperation *o,
    R2CIKnowledgeResult *out)
{return r2_ci_knowledge_result_commit_using_tx(db,o,NULL,NULL,out);}
#endif
