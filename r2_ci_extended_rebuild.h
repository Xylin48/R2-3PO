#ifndef R2_CI_EXTENDED_REBUILD_H
#define R2_CI_EXTENDED_REBUILD_H
#include "r2_ci_extended_progress_cache.h"

/* A partially verified aggregate is never a progress result or an
 * inference authorization. Only an exact complete snapshot may enter
 * the existing aggregate cache. Ordinary readers retain the full
 * original predicates, independent of this disposable derived cursor. */
enum { R2_CI_EXT_PROGRESS_PENDING=2 };
enum { R2_CI_EXT_REBUILD_GAPS=1,R2_CI_EXT_REBUILD_DEFERRED=2 };

static inline int r2_ci_extended_rebuild_proof(const unsigned char scope[32],int64_t epoch,
    int64_t version,int phase,const R2CIExtendedProgress *p,unsigned char out[32])
{
    const int64_t fields[]={epoch,version,phase,p->gaps,p->gap_fence,p->deferred,
        p->deferred_after,p->deferred_fence,p->traversed_after};
    return r2_ci_extended_progress_cache_hash("R2-CI-disposition-rebuild-v1",scope,NULL,
        fields,sizeof(fields)/sizeof(fields[0]),out);
}

static inline int r2_ci_extended_rebuild_valid(int64_t version,int phase,
    int64_t fence,const R2CIExtendedProgress *p)
{
    return r2_ci_extended_progress_cache_valid(version,p) &&
        (!p->gaps || p->gap_fence==fence) &&
        (!p->deferred || p->deferred_fence==fence) &&
        ((phase==R2_CI_EXT_REBUILD_GAPS && p->gaps>0 && !p->deferred) ||
         (phase==R2_CI_EXT_REBUILD_DEFERRED && p->deferred>0));
}

static inline int r2_ci_extended_rebuild_load_tx(sqlite3 *work,int64_t version,int64_t epoch,
    int64_t fence,const unsigned char scope[32],int *phase,R2CIExtendedProgress *p)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT phase,gaps,gap_fence,deferred,deferred_after,deferred_fence,traversed_after,proof "
        "FROM main.ci_extended_progress_rebuild_v1 WHERE thread=?1 AND epoch=?2 AND version=?3 AND scope=?4;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,epoch);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,scope,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    int saved_phase=0;R2CIExtendedProgress saved=*p;
    if(found) {
        int64_t value=sqlite3_column_int64(st,0);
        int ok=sqlite3_column_type(st,0)==SQLITE_INTEGER &&
            (value==R2_CI_EXT_REBUILD_GAPS || value==R2_CI_EXT_REBUILD_DEFERRED);
        saved_phase=(int)value;
        int64_t *fields[]={&saved.gaps,&saved.gap_fence,&saved.deferred,&saved.deferred_after,
            &saved.deferred_fence,&saved.traversed_after};
        for(int j=0;ok && j<6;j++) {
            *fields[j]=sqlite3_column_int64(st,j+1);
            ok=sqlite3_column_type(st,j+1)==SQLITE_INTEGER;
        }
        unsigned char proof[32],actual[32];
        ok=ok && r2_ci_extended_rebuild_valid(version,saved_phase,fence,&saved) &&
            !r2_ci_extended_blob(st,7,proof,32) &&
            !r2_ci_extended_rebuild_proof(scope,epoch,version,saved_phase,&saved,actual) &&
            !memcmp(proof,actual,32);
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) {*p=saved;*phase=saved_phase;}
    return found;
}

static inline int r2_ci_extended_rebuild_current_named_tx(sqlite3 *work,R2CIStageNames names,int64_t version,int64_t epoch,
    const unsigned char scope[32],const R2CIExtendedProgress *p)
{
    int64_t now=0;unsigned char actual[32];
    return !r2_ci_audit_epoch_named(work,names,p->session.thread,&now) && now==epoch &&
        !r2_ci_extended_progress_cache_scope_named(work,names,version,p,actual) && !memcmp(scope,actual,32);
}

static inline int r2_ci_extended_rebuild_current_tx(sqlite3 *work,int64_t version,int64_t epoch,
    const unsigned char scope[32],const R2CIExtendedProgress *p)
{return r2_ci_extended_rebuild_current_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,version,epoch,scope,p);}

static inline int r2_ci_extended_rebuild_save_named_tx(sqlite3 *work,R2CIStageNames names,int64_t version,int64_t epoch,
    int64_t fence,const unsigned char scope[32],int phase,const R2CIExtendedProgress *p)
{
    unsigned char proof[32];
    if(!r2_ci_extended_rebuild_valid(version,phase,fence,p) ||
        r2_ci_extended_rebuild_proof(scope,epoch,version,phase,p,proof) ||
        !r2_ci_extended_rebuild_current_named_tx(work,names,version,epoch,scope,p)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"INSERT INTO main.ci_extended_progress_rebuild_v1(thread,scope,epoch,version,phase,"
        "gaps,gap_fence,deferred,deferred_after,deferred_fence,traversed_after,proof) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12) ON CONFLICT(thread) DO UPDATE SET "
        "scope=excluded.scope,epoch=excluded.epoch,version=excluded.version,phase=excluded.phase,"
        "gaps=excluded.gaps,gap_fence=excluded.gap_fence,deferred=excluded.deferred,"
        "deferred_after=excluded.deferred_after,deferred_fence=excluded.deferred_fence,"
        "traversed_after=excluded.traversed_after,proof=excluded.proof;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,scope,32,SQLITE_TRANSIENT);
    const int64_t fields[]={epoch,version,phase,p->gaps,p->gap_fence,p->deferred,
        p->deferred_after,p->deferred_fence,p->traversed_after};
    for(int j=0;rc==SQLITE_OK && j<9;j++) rc=sqlite3_bind_int64(st,j+3,fields[j]);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,12,proof,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(work)!=1) return -1;
    R2CIExtendedProgress saved=*p;int saved_phase=0;
    return r2_ci_extended_rebuild_load_tx(work,version,epoch,fence,scope,&saved_phase,&saved)==1 &&
        saved_phase==phase && r2_ci_extended_progress_cache_fields_same(p,&saved) &&
        r2_ci_extended_rebuild_current_named_tx(work,names,version,epoch,scope,p)?0:-1;
}

static inline int r2_ci_extended_rebuild_save_tx(sqlite3 *work,int64_t version,int64_t epoch,
    int64_t fence,const unsigned char scope[32],int phase,const R2CIExtendedProgress *p)
{return r2_ci_extended_rebuild_save_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,version,epoch,fence,scope,phase,p);}

static inline int r2_ci_extended_rebuild_clear_tx(sqlite3 *work,int64_t thread)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"DELETE FROM main.ci_extended_progress_rebuild_v1 WHERE thread=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1?0:-1;
}

/* The first probe has no lower bound, so a damaged zero/negative ordinal
 * cannot be skipped. Later probes resume a verified contiguous prefix.
 * Inspect one lookahead before the range aggregate: even legacy gaps
 * without a unique ordinal constraint cannot multiply a predecessor
 * join or hide duplicate ordinals at the page boundary. */
static inline int r2_ci_extended_rebuild_page_tx(sqlite3 *work,const R2CIExtendedProgress *p,
    int phase,int64_t fence,int64_t *count,int *more)
{
    *count=0;*more=0;
    if(phase!=R2_CI_EXT_REBUILD_GAPS && phase!=R2_CI_EXT_REBUILD_DEFERRED) return -1;
    int deferred=phase==R2_CI_EXT_REBUILD_DEFERRED;
    int64_t prefix=deferred?p->deferred:p->gaps;
    if(p->done<0 || p->done>p->session.total || p->gaps<0 ||
        p->gaps>p->session.total-p->done || p->deferred<0 ||
        p->deferred>p->session.total-p->done-p->gaps || (!deferred && p->deferred)) return -1;
    int64_t remaining=p->session.total-p->done-p->gaps-p->deferred;
    const char *base=deferred?
        "SELECT ordinal FROM main.ci_extended_deferred_v1 WHERE thread=?1 AND review=?2 AND fence=?3":
        "SELECT ordinal FROM main.ci_extended_gap WHERE thread=?1 AND review=?2 AND fence=?3";
    char *sql=sqlite3_mprintf("%s%s",base,prefix?" AND ordinal>?4 ORDER BY ordinal LIMIT ?5;":
        " ORDER BY ordinal LIMIT ?5;");
    if(!sql) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,sql,-1,&st,NULL);sqlite3_free(sql);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,fence);
    if(rc==SQLITE_OK && prefix) rc=sqlite3_bind_int64(st,4,prefix);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,5,R2_CI_INVENTORY_PAGE_MAX+1);
    int64_t seen=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(seen>=remaining || seen>=R2_CI_INVENTORY_PAGE_MAX+1 ||
            sqlite3_column_type(st,0)!=SQLITE_INTEGER ||
            sqlite3_column_int64(st,0)!=prefix+seen+1) {rc=SQLITE_ERROR;break;}
        seen++;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *more=seen>R2_CI_INVENTORY_PAGE_MAX;
    *count=*more?R2_CI_INVENTORY_PAGE_MAX:seen;
    return 0;
}

static inline int r2_ci_extended_rebuild_review_rows_tx(sqlite3 *work,
    const R2CIExtendedProgress *p,int phase)
{
    const char *sql=phase==R2_CI_EXT_REBUILD_GAPS?
        "SELECT 1 FROM main.ci_extended_gap WHERE thread=?1 AND review=?2 LIMIT 1;":
        "SELECT 1 FROM main.ci_extended_deferred_v1 WHERE thread=?1 AND review=?2 LIMIT 1;";
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}

/* At most one page in each lane per visit. Deferrals must follow the
 * complete gap prefix because their attribution query excludes every
 * gap in the same pass. Keep the legacy zero-count fence semantics. */
static inline int r2_ci_extended_rebuild_lane_tx(sqlite3 *work,int64_t version,
    R2CIExtendedProgress *p,int phase,int64_t fence)
{
    int64_t prefix=phase==R2_CI_EXT_REBUILD_GAPS?p->gaps:p->deferred;
    int64_t count=0;int more=0;
    if(!prefix) {
        int found=r2_ci_extended_rebuild_review_rows_tx(work,p,phase);
        if(found<=0) return found<0?-1:1;
    }
    if(phase==R2_CI_EXT_REBUILD_GAPS) p->gap_fence=fence;
    else p->deferred_fence=fence;
    if(r2_ci_extended_rebuild_page_tx(work,p,phase,fence,&count,&more)) return -1;
    if(!count) {
        if(prefix) return -1; /* a saved incomplete prefix promised a later row */
        if(phase==R2_CI_EXT_REBUILD_DEFERRED) p->deferred_fence=0;
        return 1;
    }
    int rc=phase==R2_CI_EXT_REBUILD_GAPS?
        r2_ci_extended_gap_scan_range_tx(work,version,p,1,count):
        r2_ci_extended_deferred_scan_range_tx(work,version,p,1,count);
    return rc?-1:more?R2_CI_EXT_PROGRESS_PENDING:1;
}

/* Caller supplied the independently planned assessment base and has
 * already checked for an exact cache hit. A cold proof can be resumed
 * across restart, but never across an epoch, schema, review, pass or
 * assessment change. Read and publish within the same transaction. */
static inline int r2_ci_extended_rebuild_step_named_tx(sqlite3 *work,R2CIStageNames names,int64_t version,R2CIExtendedProgress *p)
{
    if((names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE) || !work || sqlite3_get_autocommit(work) || !p || version<=0 ||
        p->session.thread<=0 || p->done<0 || p->done>p->session.total ||
        p->gaps || p->deferred) return -1;
    int64_t installed=0,epoch=0,fence=0;unsigned char scope[32];
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' "
        "AND name='ci_extended_progress_rebuild_v1';",&installed)) return -1;
    if(!installed) return r2_ci_extended_gap_progress_tx(work,version,p) ||
        r2_ci_extended_deferred_progress_tx(work,version,p) ||
        r2_ci_extended_progress_cache_publish_named_tx(work,names,version,p)?-1:1;
    p->traversed_after=p->after;
    /* Ordinary all-assessed sessions need neither a rebuild cursor nor
       a historical fence search when neither ledger has this review. */
    int gaps=r2_ci_extended_rebuild_review_rows_tx(work,p,R2_CI_EXT_REBUILD_GAPS);
    int deferred=r2_ci_extended_rebuild_review_rows_tx(work,p,R2_CI_EXT_REBUILD_DEFERRED);
    if(gaps<0 || deferred<0) return -1;
    if(!gaps && !deferred) return 1;
    if(r2_ci_audit_epoch_named(work,names,p->session.thread,&epoch) ||
        r2_ci_extended_pass_fence_tx(work,p,version,&fence) ||
        r2_ci_extended_progress_cache_scope_named(work,names,version,p,scope)) return -1;
    int phase=R2_CI_EXT_REBUILD_GAPS;
    int loaded=r2_ci_extended_rebuild_load_tx(work,version,epoch,fence,scope,&phase,p);
    if(loaded<0) return -1;
    if(phase==R2_CI_EXT_REBUILD_GAPS) {
        int n=r2_ci_extended_rebuild_lane_tx(work,version,p,phase,fence);
        if(n<0) return -1;
        if(n==R2_CI_EXT_PROGRESS_PENDING)
            return r2_ci_extended_rebuild_save_named_tx(work,names,version,epoch,fence,scope,phase,p)?-1:n;
        phase=R2_CI_EXT_REBUILD_DEFERRED;
    }
    int n=r2_ci_extended_rebuild_lane_tx(work,version,p,phase,fence);
    if(n<0) return -1;
    if(n==R2_CI_EXT_PROGRESS_PENDING)
        return r2_ci_extended_rebuild_save_named_tx(work,names,version,epoch,fence,scope,phase,p)?-1:n;
    if((loaded && r2_ci_extended_rebuild_clear_tx(work,p->session.thread)) ||
        !r2_ci_extended_rebuild_current_named_tx(work,names,version,epoch,scope,p) ||
        r2_ci_extended_progress_cache_publish_named_tx(work,names,version,p)) return -1;
    return 1;
}

static inline int r2_ci_extended_rebuild_step_tx(sqlite3 *work,int64_t version,R2CIExtendedProgress *p)
{return r2_ci_extended_rebuild_step_named_tx(work,R2_CI_STAGE_NAMES_LEGACY,version,p);}
#endif
