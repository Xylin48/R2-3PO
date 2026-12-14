#ifndef R2_CI_INVENTORY_BUILD_H
#define R2_CI_INVENTORY_BUILD_H
#include "r2_ci_concept_sources.h"
#include "r2_ci_inventory_state.h"

/* A durable, ordered inventory reduction. Each transaction visits two
 * endpoints (initialization), one classification, or one comparison.
 * Classification and cue ledgers remain authoritative. The cache has
 * one row per distinct source, not one vote per retrieval occurrence. */
static inline int r2_ci_inventory_source_tx(sqlite3 *db,R2CIInventoryState *v,
    int64_t ref,const R2EvidenceKey *key,unsigned roles)
{
    if(ref<=0 || !r2_evidence_key_valid(key) || !roles || (roles&~31u)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT r.generation,r.owner,r.native_id,s.epoch,s.roles FROM main.ci_ref r "
        "LEFT JOIN main.ci_inventory_source s ON s.source=r.id AND s.candidate=?1 WHERE r.id=?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v->boundary.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,ref);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int fresh=1;unsigned merged=roles;
    if(rc==SQLITE_ROW) {
        R2EvidenceKey actual={0};
        int ok=!r2_ci_relation_key(st,0,&actual) && r2_evidence_key_equal(&actual,key);
        if(ok && sqlite3_column_type(st,3)!=SQLITE_NULL) {
            int64_t epoch=sqlite3_column_int64(st,3),old=sqlite3_column_int64(st,4);
            ok=sqlite3_column_type(st,3)==SQLITE_INTEGER && sqlite3_column_type(st,4)==SQLITE_INTEGER &&
                epoch>0 && epoch<=v->boundary.epoch && old>0 && old<=31;
            if(ok && epoch==v->boundary.epoch) {fresh=0;merged|=(unsigned)old;}
        } else if(ok && sqlite3_column_type(st,4)!=SQLITE_NULL) ok=0;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    } else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_inventory_source(candidate,source,epoch,roles) VALUES(?1,?2,?3,?4) "
        "ON CONFLICT(candidate,source) DO UPDATE SET epoch=excluded.epoch,roles=excluded.roles;",-1,&st,NULL);
    const int64_t values[]={v->boundary.candidate,ref,v->boundary.epoch,merged};
    for(int i=0;rc==SQLITE_OK && i<4;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        "SELECT 1 FROM main.ci_inventory_source WHERE candidate=?1 AND source=?2 AND epoch=?3 AND roles=?4;",
        -1,&st,NULL);
    for(int i=0;rc==SQLITE_OK && i<4;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(fresh) {
        if(v->sources==INT64_MAX || (key->owner==R2_EVIDENCE_LIFE_LOG && v->roots==INT64_MAX)) return -1;
        v->sources++;
        if(key->owner==R2_EVIDENCE_LIFE_LOG) v->roots++;
    }
    return 0;
}
static inline int r2_ci_inventory_hash_finish(EVP_MD_CTX *ctx,R2CIInventoryState *v)
{
    unsigned int bytes=0;
    return EVP_DigestFinal_ex(ctx,v->digest,&bytes)==1 && bytes==32;
}
static inline int r2_ci_inventory_seed_owned_tx(sqlite3 *db,const R2CIInventoryBoundary *b,R2CIIndexBinding layout,
    const void *expected,const R2CIIndexTokens *projected,R2CIInventoryState *out)
{
    R2CIInventoryState v={.boundary=*b};
    int64_t endpoint_count=0;
    R2CIIndexTokens tokens={0};
    if(r2_ci_index_tokens_tx(db,layout,expected,projected,&tokens)) return -1;
    R2EvidenceGeneration target=tokens.target,journal=tokens.journal;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();if(!ctx) return -1;
    const char tag[]="R2-CI-full-inventory-v1";
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_concept_hash_bytes(ctx,target.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,journal.bytes,16) &&
        r2_ci_digest_u64(ctx,(uint64_t)b->candidate) &&
        r2_ci_digest_u64(ctx,(uint64_t)b->epoch) &&
        r2_ci_digest_u64(ctx,(uint64_t)b->classification_through) &&
        r2_ci_digest_u64(ctx,(uint64_t)b->cue_through);
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,
        "SELECT c.predicate,c.scope,a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id,c.subject,c.object "
        "FROM main.ci_candidate c JOIN main.ci_ref a ON a.id=c.subject JOIN main.ci_ref b ON b.id=c.object WHERE c.id=?1;",
        -1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,b->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        R2EvidenceKey a={0},z={0};
        int64_t ar=sqlite3_column_int64(st,8),zr=sqlite3_column_int64(st,9);
        ok=sqlite3_column_type(st,0)==SQLITE_TEXT && sqlite3_column_bytes(st,0)>0 &&
            sqlite3_column_type(st,1)==SQLITE_TEXT && sqlite3_column_bytes(st,1)>0 &&
            sqlite3_column_type(st,8)==SQLITE_INTEGER && sqlite3_column_type(st,9)==SQLITE_INTEGER &&
            !r2_ci_relation_key(st,2,&a) && !r2_ci_relation_key(st,5,&z) &&
            a.owner==R2_EVIDENCE_LIFE_LOG && z.owner==R2_EVIDENCE_LIFE_LOG &&
            r2_ci_concept_hash_columns(ctx,st,0,10) &&
            r2_ci_concept_hash_source(db,ctx,&a) && r2_ci_concept_hash_source(db,ctx,&z) &&
            !r2_ci_inventory_source_tx(db,&v,ar,&a,R2_CI_CONCEPT_SUBJECT) &&
            !r2_ci_inventory_source_tx(db,&v,zr,&z,R2_CI_CONCEPT_OBJECT);
        endpoint_count=ar==zr?1:2;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    } else rc=SQLITE_ERROR;
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && v.sources==endpoint_count && v.roots==endpoint_count &&
        r2_ci_inventory_hash_finish(ctx,&v);
    EVP_MD_CTX_free(ctx);
    if(!ok) return -1;
    v.complete=!b->classification_through && !b->cue_through;
    *out=v;return 0;
}

static inline int r2_ci_inventory_seed_using_tx(sqlite3 *db,const R2CIInventoryBoundary *b,R2CIIndexBinding layout,
    const void *expected,R2CIInventoryState *out)
{return r2_ci_inventory_seed_owned_tx(db,b,layout,expected,NULL,out);}

static inline int r2_ci_inventory_seed_tx(sqlite3 *db,const R2CIInventoryBoundary *b,R2CIInventoryState *out)
{return r2_ci_inventory_seed_using_tx(db,b,NULL,NULL,out);}

/* A chained hash over the exact original classification row, including
 * recorded revision lineage and the latest observed dependency state.
 * One row per call; no arbitrary history-length buffer or model input. */
static inline int r2_ci_inventory_classification_tx(sqlite3 *db,R2CIInventoryState *v)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT e.id,e.polarity,e.basis,e.ev_rev,e.root_rev,e.ev_digest,e.root_digest,"
        "a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id,e.evidence,e.root "
        "FROM main.ci_candidate_evidence e LEFT JOIN main.ci_ref a ON a.id=e.evidence "
        "LEFT JOIN main.ci_ref b ON b.id=e.root "
        "WHERE e.candidate=?1 AND e.id>?2 AND e.id<=?3 ORDER BY e.id LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v->boundary.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,v->classification_after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,v->boundary.classification_through);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    const char tag[]="classification";
    R2CIHistoryRow row={0};
    int ok=rc==SQLITE_ROW && ctx && !r2_ci_history_row_read(st,&row) &&
        row.id>v->classification_after && row.id<=v->boundary.classification_through &&
        sqlite3_column_type(st,13)==SQLITE_INTEGER && sqlite3_column_type(st,14)==SQLITE_INTEGER &&
        EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,v->digest,32) &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_concept_hash_columns(ctx,st,0,15) &&
        r2_ci_concept_hash_source(db,ctx,&row.lineage.evidence.key) &&
        r2_ci_concept_hash_source(db,ctx,&row.lineage.root.key) &&
        !r2_ci_inventory_source_tx(db,v,sqlite3_column_int64(st,13),&row.lineage.evidence.key,R2_CI_CONCEPT_EVIDENCE) &&
        !r2_ci_inventory_source_tx(db,v,sqlite3_column_int64(st,14),&row.lineage.root.key,R2_CI_CONCEPT_ROOT) &&
        r2_ci_inventory_hash_finish(ctx,v);
    EVP_MD_CTX_free(ctx);
    rc=ok?sqlite3_step(st):SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || v->classified==INT64_MAX) return -1;
    v->classification_after=row.id;v->classified++;
    return 0;
}
/* Validate the exact discovery receipt with the existing cue decoder.
 * Its role remains comparison, not a positive or negative assessment. */
static inline int r2_ci_inventory_cue_tx(sqlite3 *db,R2CIInventoryState *v)
{
    R2CIComparisonCue cue={0};
    if(r2_ci_candidate_cue_next_tx(db,v->boundary.candidate,v->cue_after,v->boundary.cue_through,&cue)!=1) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT id,source,anchor,queue,offer FROM main.ci_candidate_cue WHERE candidate=?1 AND id=?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,v->boundary.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,cue.id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    const char tag[]="comparison";
    int ok=rc==SQLITE_ROW && ctx && sqlite3_column_type(st,1)==SQLITE_INTEGER &&
        EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,v->digest,32) &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_concept_hash_columns(ctx,st,0,5) &&
        r2_ci_concept_hash_source(db,ctx,&cue.key) &&
        !r2_ci_inventory_source_tx(db,v,sqlite3_column_int64(st,1),&cue.key,R2_CI_CONCEPT_COMPARISON) &&
        r2_ci_inventory_hash_finish(ctx,v);
    EVP_MD_CTX_free(ctx);
    rc=ok?sqlite3_step(st):SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || v->cues==INT64_MAX) return -1;
    v->cue_after=cue.id;v->cues++;
    return 0;
}
static inline int r2_ci_inventory_write_tx(sqlite3 *db,const R2CIInventoryState *v)
{
    if(!r2_ci_inventory_state_valid(v)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "INSERT INTO main.ci_inventory_pass(candidate,epoch,classification_through,cue_through,classification_after,cue_after,"
        "classified,cues,sources,roots,complete,digest) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12) "
        "ON CONFLICT(candidate) DO UPDATE SET epoch=excluded.epoch,classification_through=excluded.classification_through,"
        "cue_through=excluded.cue_through,classification_after=excluded.classification_after,cue_after=excluded.cue_after,"
        "classified=excluded.classified,cues=excluded.cues,sources=excluded.sources,roots=excluded.roots,"
        "complete=excluded.complete,digest=excluded.digest;",-1,&st,NULL);
    const int64_t values[]={v->boundary.candidate,v->boundary.epoch,v->boundary.classification_through,
        v->boundary.cue_through,v->classification_after,v->cue_after,v->classified,v->cues,v->sources,v->roots,v->complete};
    for(int i=0;rc==SQLITE_OK && i<11;i++) rc=sqlite3_bind_int64(st,i+1,values[i]);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,12,v->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1) return -1;
    R2CIInventoryState saved={0};
    if(r2_ci_inventory_read_tx(db,v->boundary.candidate,&saved)!=1 ||
        !r2_ci_inventory_boundary_same(&saved.boundary,&v->boundary) ||
        saved.classification_after!=v->classification_after || saved.cue_after!=v->cue_after ||
        saved.classified!=v->classified || saved.cues!=v->cues || saved.sources!=v->sources ||
        saved.roots!=v->roots || saved.complete!=v->complete || memcmp(saved.digest,v->digest,32)) return -1;
    return 0;
}

/* 1 advanced one durable unit, 0 no work, -1 transaction failure.
 * Same-epoch boundary changes violate the invalidation contract; do not
 * accidentally merge cache rows from two passes with the same stamp. */
static inline int r2_ci_inventory_step_owned_tx(sqlite3 *db,int64_t candidate,
    R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected,R2CIInventoryState *out)
{
    if(!out) return -1;
    *out=(R2CIInventoryState){0};
    if(!db || candidate<=0 || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE || (!layout && !r2_ci_schema_ready(db))) return -1;
    if(layout && !layout(db,expected)) return -1;
    R2CIInventoryBoundary b={0};
    int n=r2_ci_inventory_boundary_tx(db,candidate,&b);
    if(n!=1 || !b.extended || b.pending) return n<0?-1:0;
    R2CIInventoryState v={0};n=r2_ci_inventory_read_tx(db,candidate,&v);
    int ok=n>=0;
    if(ok && n && v.boundary.epoch==b.epoch && !r2_ci_inventory_boundary_same(&v.boundary,&b)) ok=0;
    if(ok && n && v.boundary.epoch>b.epoch) ok=0;
    if(ok && n && r2_ci_inventory_boundary_same(&v.boundary,&b) && v.complete) {
        v.boundary=b;
        *out=v;return 0;
    }
    if(ok && (!n || v.boundary.epoch!=b.epoch)) ok=!r2_ci_inventory_seed_owned_tx(db,&b,layout,expected,projected,&v);
    else if(ok) {
        v.boundary=b;
        if(v.classification_after<b.classification_through) ok=!r2_ci_inventory_classification_tx(db,&v);
        else if(v.cue_after<b.cue_through) ok=!r2_ci_inventory_cue_tx(db,&v);
        else ok=0;
    }
    if(ok) {
        v.complete=v.classification_after==b.classification_through && v.cue_after==b.cue_through;
        ok=!r2_ci_inventory_write_tx(db,&v);
        if(ok && layout) {
            R2CIInventoryBoundary saved={0};
            ok=layout(db,expected) && r2_ci_inventory_boundary_tx(db,candidate,&saved)==1 &&
                saved.extended && !saved.pending && r2_ci_inventory_boundary_same(&b,&saved);
        }
    }
    if(!ok) return -1;
    *out=v;return 1;
}
static inline int r2_ci_inventory_step_using(sqlite3 *db,int64_t candidate,
    R2CIIndexBinding layout,const void *expected,R2CIInventoryState *out)
{
    if(!out) return -1;
    *out=(R2CIInventoryState){0};
    if(!db || candidate<=0 || !sqlite3_get_autocommit(db) || (!layout && !r2_ci_schema_ready(db)) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIInventoryState value={0};
    int n=r2_ci_inventory_step_owned_tx(db,candidate,layout,expected,NULL,&value);
    if(r2_ci_finish(db,n>=0)) return -1;
    if(n>=0) *out=value;
    return n;
}

static inline int r2_ci_inventory_step(sqlite3 *db,int64_t candidate,R2CIInventoryState *out)
{return r2_ci_inventory_step_using(db,candidate,NULL,NULL,out);}
#endif
