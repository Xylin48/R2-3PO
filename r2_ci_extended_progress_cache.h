#ifndef R2_CI_EXTENDED_PROGRESS_CACHE_H
#define R2_CI_EXTENDED_PROGRESS_CACHE_H
#include "r2_ci_extended_state.h"
#include "r2_ci_audit_epoch.h"

/* Reuse only an unchanged, completely validated aggregate snapshot.
 * The deferral lane includes exact rationale and seal verification.
 * This cache alone does not authorize canonical membership, synthesis
 * or adoption. A changed epoch/scope still executes the original
 * aggregate readers. No writes from ordinary progress reads. */
static inline int r2_ci_extended_progress_cache_hash(const char *domain,
    const unsigned char a[32],const unsigned char b[32],const int64_t *fields,size_t count,
    unsigned char out[32])
{
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    unsigned int size=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,domain,strlen(domain)) &&
        r2_ci_concept_hash_bytes(ctx,a,32) && (!b || r2_ci_concept_hash_bytes(ctx,b,32));
    for(size_t i=0;ok && i<count;i++) ok=r2_ci_digest_u64(ctx,(uint64_t)fields[i]);
    ok=ok && EVP_DigestFinal_ex(ctx,out,&size)==1 && size==32;
    EVP_MD_CTX_free(ctx);return ok?0:-1;
}

static inline int r2_ci_extended_progress_cache_scope_named(sqlite3 *work,R2CIStageNames names,int64_t version,
    const R2CIExtendedProgress *p,unsigned char out[32])
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) return -1;
    const R2CIExtendedRetry *r=&p->retry;
    int64_t fields[]={version,0,0,p->done,p->after,p->last_receipt,p->last_version,
        r->supported,r->basis_fence,r->version,r->receipt,r->prior_start,r->prior_done,r->prior_deferred};
    /* A newly inserted earlier checkpoint can change the actual fence
       even if it did not previously own an assessment or receipt. */
    if(r2_ci_extended_pass_fence_tx(work,p,version,&fields[1]) ||
        r2_ci_scalar(work,"PRAGMA main.schema_version;",&fields[2])) return -1;
    /* Rebuild proofs made before seal_required was validated at full width. */
    return r2_ci_extended_progress_cache_hash(names==R2_CI_STAGE_NAMES_LEGACY?
        "R2-CI-disposition-scope-v3":"R2-CI-workspace-disposition-scope-v3",p->session.seed,p->chain,
        fields,sizeof(fields)/sizeof(fields[0]),out);
}

static inline int r2_ci_extended_progress_cache_scope(sqlite3 *work,int64_t version,
    const R2CIExtendedProgress *p,unsigned char out[32])
{return r2_ci_extended_progress_cache_scope_named(work,R2_CI_STAGE_NAMES_LEGACY,version,p,out);}

static inline int r2_ci_extended_progress_cache_proof(const unsigned char scope[32],int64_t epoch,
    int64_t version,const R2CIExtendedProgress *p,unsigned char out[32])
{
    const int64_t fields[]={epoch,version,p->gaps,p->gap_fence,p->deferred,
        p->deferred_after,p->deferred_fence,p->traversed_after};
    return r2_ci_extended_progress_cache_hash("R2-CI-disposition-cache-v1",scope,NULL,
        fields,sizeof(fields)/sizeof(fields[0]),out);
}

static inline int r2_ci_extended_progress_cache_valid(int64_t version,const R2CIExtendedProgress *p)
{
    return version>0 && p->done>=0 && p->done<=p->session.total &&
        p->gaps>=0 && p->gaps<=p->session.total-p->done &&
        p->deferred>=0 && p->deferred<=p->session.total-p->done-p->gaps &&
        (p->gaps || p->deferred) && p->gap_fence>=0 && p->gap_fence<=version &&
        p->deferred_fence>=0 && p->deferred_fence<=version &&
        ((p->deferred>0 && p->deferred_after>0) ||
         (!p->deferred && !p->deferred_after && !p->deferred_fence)) &&
        p->traversed_after>0 && p->traversed_after>=p->after &&
        p->traversed_after>=p->deferred_after;
}

static inline int r2_ci_extended_progress_cache_fields_same(const R2CIExtendedProgress *a,
    const R2CIExtendedProgress *b)
{
    return a->gaps==b->gaps && a->gap_fence==b->gap_fence && a->deferred==b->deferred &&
        a->deferred_after==b->deferred_after && a->deferred_fence==b->deferred_fence &&
        a->traversed_after==b->traversed_after;
}

/* Missing table is an older workspace contract; missing or obsolete
 * row is a cache miss. A matching scope with damaged proof is an error. */
static inline int r2_ci_extended_progress_cache_read_named_tx(sqlite3 *work,R2CIStageNames names,int64_t version,
    R2CIExtendedProgress *p)
{
    if((names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) || !work || sqlite3_get_autocommit(work) || !p || p->session.thread<=0 || version<=0) return -1;
    int64_t installed=0,epoch=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' "
        "AND name='ci_extended_progress_cache_v1';",&installed)) return -1;
    if(!installed) return 0;
    if(r2_ci_audit_epoch_named(work,names,p->session.thread,&epoch)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT scope,gaps,gap_fence,deferred,deferred_after,deferred_fence,traversed_after,proof "
        "FROM main.ci_extended_progress_cache_v1 WHERE thread=?1 AND epoch=?2 AND version=?3;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,epoch);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,version);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int match=0;
    R2CIExtendedProgress saved=*p;
    if(rc==SQLITE_ROW) {
        unsigned char scope[32],actual[32],proof[32];
        int ok=!r2_ci_extended_blob(st,0,scope,32) &&
            !r2_ci_extended_progress_cache_scope_named(work,names,version,p,actual);
        if(ok && !memcmp(scope,actual,32)) {
            int64_t *fields[]={&saved.gaps,&saved.gap_fence,&saved.deferred,&saved.deferred_after,
                &saved.deferred_fence,&saved.traversed_after};
            for(int j=0;ok && j<6;j++) {
                *fields[j]=sqlite3_column_int64(st,j+1);
                ok=sqlite3_column_type(st,j+1)==SQLITE_INTEGER;
            }
            ok=ok && r2_ci_extended_progress_cache_valid(version,&saved) &&
                !r2_ci_extended_blob(st,7,proof,32) &&
                !r2_ci_extended_progress_cache_proof(scope,epoch,version,&saved,actual) &&
                !memcmp(proof,actual,32);
            match=ok;
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(match) *p=saved;
    return match;
}

static inline int r2_ci_extended_progress_cache_read_tx(sqlite3 *work,int64_t version,
    R2CIExtendedProgress *p)
{return r2_ci_extended_progress_cache_read_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,version,p);}

/* Called only after the cold reader or checked append has validated
 * this exact snapshot in the current transaction. A cold selection
 * can promote its deferred transaction for this derived write. */
static inline int r2_ci_extended_progress_cache_publish_named_tx(sqlite3 *work,R2CIStageNames names,int64_t version,
    const R2CIExtendedProgress *p)
{
    if((names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) || !work || sqlite3_get_autocommit(work) || !p) return -1;
    if(!p->gaps && !p->deferred) return 0;
    int64_t installed=0,epoch=0,after=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' "
        "AND name='ci_extended_progress_cache_v1';",&installed)) return -1;
    if(!installed) return 0;
    R2CIExtendedProgress saved=*p;
    int found=r2_ci_extended_progress_cache_read_named_tx(work,names,version,&saved);
    if(found<0) return -1;
    if(found) return r2_ci_extended_progress_cache_fields_same(p,&saved)?0:-1;
    unsigned char scope[32],proof[32];
    if(!r2_ci_extended_progress_cache_valid(version,p) ||
        r2_ci_audit_epoch_named(work,names,p->session.thread,&epoch) ||
        r2_ci_extended_progress_cache_scope_named(work,names,version,p,scope) ||
        r2_ci_extended_progress_cache_proof(scope,epoch,version,p,proof)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"INSERT INTO main.ci_extended_progress_cache_v1(thread,scope,epoch,version,"
        "gaps,gap_fence,deferred,deferred_after,deferred_fence,traversed_after,proof) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11) "
        "ON CONFLICT(thread) DO UPDATE SET scope=excluded.scope,epoch=excluded.epoch,version=excluded.version,"
        "gaps=excluded.gaps,gap_fence=excluded.gap_fence,deferred=excluded.deferred,deferred_after=excluded.deferred_after,"
        "deferred_fence=excluded.deferred_fence,traversed_after=excluded.traversed_after,proof=excluded.proof;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,scope,32,SQLITE_TRANSIENT);
    const int64_t fields[]={epoch,version,p->gaps,p->gap_fence,p->deferred,p->deferred_after,p->deferred_fence,p->traversed_after};
    for(int j=0;rc==SQLITE_OK && j<8;j++) rc=sqlite3_bind_int64(st,j+3,fields[j]);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,11,proof,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1 &&
        !r2_ci_audit_epoch_named(work,names,p->session.thread,&after) && after==epoch &&
        r2_ci_extended_progress_cache_read_named_tx(work,names,version,&saved)==1 &&
        r2_ci_extended_progress_cache_fields_same(p,&saved)?0:-1;
}

static inline int r2_ci_extended_progress_cache_publish_tx(sqlite3 *work,int64_t version,
    const R2CIExtendedProgress *p)
{return r2_ci_extended_progress_cache_publish_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,version,p);}
#endif
