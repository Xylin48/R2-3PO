#ifndef R2_CI_SINGLE_FILE_HISTORY_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_HISTORY_EXPERIMENT_H
#include "r2_ci_single_file_formation_experiment.h"
#include "r2_ci_history_scan.h"
#include "r2_ci_history_reduce.h"
#include "r2_ci_inventory_native.h"

/* The scan's actual historical classification and coverage cursor are
 * pinned across registry refreshes. A newer append does not widen the
 * captured pass; a replaced row cannot advance its original counters. */
typedef struct {
    const R2CISingleFileExpected *expected;
    const R2CIHistoryScan *scan;
    const R2CIHistoryPage *page;
} R2CISingleHistoryBinding;

static inline int r2_ci_single_file_history_page_same(const R2CIHistoryPage *a,const R2CIHistoryPage *b)
{
    if(a->candidate!=b->candidate || a->after!=b->after || a->through!=b->through ||
        a->next_after!=b->next_after || a->count!=1 || b->count!=1 || a->has_more!=b->has_more) return 0;
    const R2CIHistoryRow *x=&a->rows[0],*y=&b->rows[0];
    return x->id==y->id && x->polarity==y->polarity && x->lineage.basis==y->lineage.basis &&
        r2_ci_revision_matches(&x->lineage.evidence,&y->lineage.evidence) &&
        r2_ci_revision_matches(&x->lineage.root,&y->lineage.root);
}

static inline int r2_ci_single_file_history_bound(sqlite3 *db,const void *context)
{
    const R2CISingleHistoryBinding *b=context;
    if(!b || !b->scan || !b->page || !r2_ci_single_file_current_tx(db,b->expected)) return 0;
    R2CIHistoryScan current={0};R2CIHistoryPage page={0};
    return r2_ci_history_scan_read(db,&b->expected->lineage,b->scan->candidate,&current)==1 &&
        r2_ci_history_scan_same(b->scan,&current) &&
        r2_ci_candidate_history_page_using_tx(db,current.candidate,current.after,current.through,1,
            r2_ci_single_file_index_layout,b->expected,&page)==1 &&
        r2_ci_single_file_history_page_same(b->page,&page);
}

static inline R2CIHistoryResult r2_ci_single_file_history_step(sqlite3 *db,
    const R2CISingleFileExpected *expected,int64_t candidate,int64_t now,int repeat,
    R2CISourceReader read,void *source,R2CIYield yield,void *yield_ctx,R2CIHistoryScan *out)
{
    if(!out) return R2_CI_HISTORY_ERROR;
    *out=(R2CIHistoryScan){0};
    if(!expected || !read || candidate<=0 || now<0 || (repeat!=0 && repeat!=1))
        return R2_CI_HISTORY_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_HISTORY_YIELDED;
    if(r2_ci_single_file_begin_write(db,expected)) return R2_CI_HISTORY_ERROR;
    R2CIHistoryScan old={0};
    int found=r2_ci_history_scan_read(db,&expected->lineage,candidate,&old);
    int64_t before=0,through=0;
    if(found<0 || r2_ci_candidate_window_tx(db,candidate,&before,&through) ||
        (found && through<old.through)) goto error;
    if(!found || old.complete) {
        if(!before || (found && through==old.through && !repeat)) {
            if(r2_ci_single_file_finish_write(db,expected,1)) return R2_CI_HISTORY_ERROR;
            if(found) *out=old;
            return R2_CI_HISTORY_IDLE;
        }
        if(found && old.pass==INT64_MAX) goto error;
        R2CIHistoryScan next={.candidate=candidate,.pass=found?old.pass+1:1,.through=through};
        int n=r2_ci_history_scan_write_tx(db,&expected->lineage,found?&old:NULL,&next);
        if(n) {
            if(sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_HISTORY_ERROR;
            return n<0?R2_CI_HISTORY_ERROR:R2_CI_HISTORY_RETRY;
        }
        int64_t low=0,high=0;
        if(r2_ci_candidate_window_tx(db,candidate,&low,&high) || low!=before || high!=through) goto error;
        if(r2_ci_single_file_finish_write(db,expected,1)) return R2_CI_HISTORY_ERROR;
        *out=next;return R2_CI_HISTORY_PROGRESS;
    }
    R2CIHistoryPage p={0};
    if(r2_ci_candidate_history_page_using_tx(db,candidate,old.after,old.through,1,
        r2_ci_single_file_index_layout,expected,&p)!=1 ||
        p.count!=1 || p.next_after<=old.after || p.next_after>old.through ||
        (!p.has_more && p.next_after!=old.through) || (p.has_more && p.next_after==old.through))
        goto error;
    if(r2_ci_single_file_finish_write(db,expected,1)) return R2_CI_HISTORY_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_HISTORY_YIELDED;
    R2CISingleHistoryBinding binding={expected,&old,&p};
    const R2CIHistoryRow *row=&p.rows[0];
    int a=r2_ci_history_scan_source_using(db,&row->lineage.evidence,read,source,
        r2_ci_single_file_history_bound,&binding);
    if(a<0) return R2_CI_HISTORY_ERROR;
    if(a==3) return R2_CI_HISTORY_RETRY;
    int b=a;
    if(!r2_evidence_key_equal(&row->lineage.evidence.key,&row->lineage.root.key)) {
        if(yield && yield(yield_ctx)) return R2_CI_HISTORY_YIELDED;
        b=r2_ci_history_scan_source_using(db,&row->lineage.root,read,source,
            r2_ci_single_file_history_bound,&binding);
        if(b<0) return R2_CI_HISTORY_ERROR;
        if(b==3) return R2_CI_HISTORY_RETRY;
    }
    R2CIHistoryScan next=old;next.after=p.next_after;next.visited++;
    if(a==2 || b==2) next.unavailable++;
    else if(a==1 || b==1) next.changed++;
    else {
        next.current++;
        if(row->polarity<0) {
            next.negative++;
            if(!next.first_negative) next.first_negative=row->id;
        }
    }
    next.complete=next.after==next.through;
    if(next.complete) next.completed_at=now;
    if(r2_ci_single_file_begin_write(db,expected)) return R2_CI_HISTORY_ERROR;
    if(!r2_ci_single_file_history_bound(db,&binding)) goto error;
    int n=r2_ci_history_scan_write_tx(db,&expected->lineage,&old,&next);
    if(n) {
        if(sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_HISTORY_ERROR;
        return n<0?R2_CI_HISTORY_ERROR:R2_CI_HISTORY_RETRY;
    }
    R2CIHistoryPage checked={0};
    if(r2_ci_candidate_history_page_using_tx(db,candidate,old.after,old.through,1,
        r2_ci_single_file_index_layout,expected,&checked)!=1 ||
        !r2_ci_single_file_history_page_same(&p,&checked)) goto error;
    if(r2_ci_single_file_finish_write(db,expected,1)) return R2_CI_HISTORY_ERROR;
    *out=next;return next.complete?R2_CI_HISTORY_COMPLETE:R2_CI_HISTORY_PROGRESS;
error:
    (void)r2_ci_single_file_finish_write(db,expected,0);return R2_CI_HISTORY_ERROR;
}
#endif
