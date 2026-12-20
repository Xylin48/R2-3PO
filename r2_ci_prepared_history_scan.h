#ifndef R2_CI_PREPARED_HISTORY_SCAN_H
#define R2_CI_PREPARED_HISTORY_SCAN_H
#include "r2_ci_prepared_maintenance.h"

/* Preserve the original durable history cursor and its recorded row
 * counts. A visit captures one classification and at most two distinct
 * native dependencies. Observation delivery and scan advancement are
 * independent: a failed workspace commit leaves its cursor unchanged. */
typedef struct {
    R2CIPreparedConnections *p;
    const size_t *quota;
    int64_t candidate,now;
    int repeat,found,seed,selected,cleanup;
    int64_t before,through;
    R2CIHistoryScan old,next;
    R2CIHistoryPage page;
    R2CIPreparedEvidence observed[2];
    size_t count;
    R2CIPreparedMaintenanceStatus status;
} R2CIPreparedHistoryScan;
static inline int r2_ci_prepared_history_page_tx(sqlite3 *index,const R2CIPreparedManifest *m,
    const R2CIHistoryScan *old,R2CIHistoryPage *out)
{
    int n=r2_ci_candidate_history_page_using_tx(index,old->candidate,old->after,old->through,1,
        r2_ci_prepared_knowledge_bound_tx,m,out);
    return n==1 && out->count==1 && out->next_after>old->after && out->next_after<=old->through &&
        (out->has_more==(out->next_after<old->through))?1:n<0?-1:0;
}
static inline int r2_ci_prepared_history_row_same(const R2CIHistoryRow *a,const R2CIHistoryRow *b)
{
    return a->id==b->id && a->polarity==b->polarity && a->lineage.basis==b->lineage.basis &&
        r2_ci_revision_matches(&a->lineage.evidence,&b->lineage.evidence) &&
        r2_ci_revision_matches(&a->lineage.root,&b->lineage.root);
}
static inline int r2_ci_prepared_history_plan_tx(R2CIPreparedHistoryScan *c)
{
    R2CIPreparedConnections *p=c->p;
    R2CICoordinator binding=r2_ci_prepared_extended_binding(&p->manifest);
    c->found=r2_ci_history_scan_read(p->work,&binding,c->candidate,&c->old);
    if(c->found<0 || r2_ci_candidate_window_tx(p->knowledge,c->candidate,&c->before,&c->through) ||
        (c->found && c->through<c->old.through)) return -1;
    if(!c->found || c->old.complete) {
        if(!c->before || (c->found && c->old.through==c->through && !c->repeat)) {
            c->next=c->old;c->status=R2_CI_PREPARED_MAINT_IDLE;return 0;
        }
        if(c->found && c->old.pass==INT64_MAX) return -1;
        c->next=(R2CIHistoryScan){.candidate=c->candidate,.pass=c->found?c->old.pass+1:1,.through=c->through};
        c->seed=1;c->status=R2_CI_PREPARED_MAINT_PROGRESS;return 0;
    }
    int n=r2_ci_prepared_history_page_tx(p->knowledge,&p->manifest,&c->old,&c->page);
    if(n!=1) return -1;
    c->selected=1;c->status=R2_CI_PREPARED_MAINT_PROGRESS;
    return 0;
}
static inline int r2_ci_prepared_history_plan_read(sqlite3 *index,void *context)
{
    R2CIPreparedHistoryScan *c=context;R2CIPreparedConnections *p=c->p;
    if(index!=p->knowledge || sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIPreparedAuxBinding binding={0};int n=-1;
    if(!r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,c->quota,&p->work_integrity,&binding))
        n=r2_ci_prepared_history_plan_tx(c);
    if(r2_ci_prepared_rollback_owned(p->work)) {p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};c->cleanup=1;return -1;}
    return n;
}
static inline int r2_ci_prepared_history_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedExtendedBuildGuard *g=context;
    if(r2_ci_prepared_extended_build_read_action(action,first,second)) return SQLITE_OK;
    if(g->work && first && schema && !strcmp(schema,"main") && !program &&
        (action==SQLITE_INSERT || action==SQLITE_UPDATE) &&
        (!strcmp(first,"ci_history_scan") || !strcmp(first,"ci_history_completed"))) return SQLITE_OK;
    g->denied=1;return SQLITE_DENY;
}
static inline int r2_ci_prepared_history_category(const R2CIRevision *r,const R2CIPreparedEvidence *v)
{
    if(v->resolution==R2_CI_MISSING) return 1;
    if(v->resolution!=R2_CI_RESOLVED) return 2;
    return r2_ci_revision_matches(r,&v->revision)?0:1;
}
static inline int r2_ci_prepared_history_commit_tx(R2CIPreparedConnections *p,void *context)
{
    R2CIPreparedHistoryScan *c=context;R2CICoordinator binding=r2_ci_prepared_extended_binding(&p->manifest);
    R2CIHistoryScan old={0};int n=r2_ci_history_scan_read(p->work,&binding,c->candidate,&old);
    if(n<0) return -1;
    if(n!=c->found || (n && !r2_ci_history_scan_same(&old,&c->old))) return 0;
    int64_t before=0,through=0;
    if(r2_ci_candidate_window_tx(p->knowledge,c->candidate,&before,&through)) return -1;
    if(c->seed) {
        if(before!=c->before || through!=c->through) return 0;
    } else {
        if(!c->selected || through<c->old.through) return 0;
        R2CIHistoryPage page={0};n=r2_ci_prepared_history_page_tx(p->knowledge,&p->manifest,&old,&page);
        if(n<0) return -1;
        if(!n || page.next_after!=c->page.next_after || page.has_more!=c->page.has_more ||
            !r2_ci_prepared_history_row_same(&page.rows[0],&c->page.rows[0])) return 0;
        const R2CIHistoryRow *row=&page.rows[0];
        const R2CIRevision *deps[]={&row->lineage.evidence,&row->lineage.root};
        size_t count=r2_evidence_key_equal(&deps[0]->key,&deps[1]->key)?1:2;
        if(c->count!=count) return -1;
        for(size_t i=0;i<count;i++) {
            n=r2_ci_prepared_maint_observed_tx(p->knowledge,&deps[i]->key,&c->observed[i]);
            if(n!=1) return n;
        }
        int a=r2_ci_prepared_history_category(deps[0],&c->observed[0]);
        int b=count==1?a:r2_ci_prepared_history_category(deps[1],&c->observed[1]);
        c->next=old;c->next.after=page.next_after;c->next.visited++;
        if(a==2 || b==2) c->next.unavailable++;
        else if(a==1 || b==1) c->next.changed++;
        else {
            c->next.current++;
            if(row->polarity<0) {c->next.negative++;if(!c->next.first_negative)c->next.first_negative=row->id;}
        }
        c->next.complete=c->next.after==c->next.through;
        if(c->next.complete) c->next.completed_at=c->now;
    }
    sqlite3_int64 prior=sqlite3_total_changes64(p->work);
    n=r2_ci_history_scan_write_tx(p->work,&binding,c->found?&c->old:NULL,&c->next);
    if(n) return n<0?-1:0;
    if(sqlite3_total_changes64(p->work)-prior!=1+c->next.complete) return -1;
    return 1;
}
static inline R2CIPreparedMaintenanceStatus r2_ci_prepared_history_scan(R2CIPreparedConnections *p,
    const size_t quota[5],int64_t candidate,int64_t now,int repeat,R2CISourceReader read,void *native,
    R2CIYield yield,void *yield_ctx,R2CIHistoryScan *out)
{
    if(!out) return R2_CI_PREPARED_MAINT_ERROR;
    *out=(R2CIHistoryScan){0};
    if(!quota || candidate<=0 || now<0 || (repeat!=0 && repeat!=1) || !read ||
        !r2_ci_prepared_aux_connections(p)) return R2_CI_PREPARED_MAINT_ERROR;
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_MAINT_YIELDED;
    R2CIPreparedMaintenanceStatus cut=r2_ci_prepared_maint_cut(p);
    if(cut!=R2_CI_PREPARED_MAINT_PROGRESS) return cut;
    R2CIPreparedHistoryScan c={.p=p,.quota=quota,.candidate=candidate,.now=now,.repeat=repeat};
    int n=r2_ci_prepared_read_current_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,r2_ci_prepared_history_plan_read,&c);
    if(n || c.cleanup) return n==-2 || c.cleanup?R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED:R2_CI_PREPARED_MAINT_ERROR;
    if(c.status==R2_CI_PREPARED_MAINT_IDLE) {*out=c.next;return c.status;}
    if(c.selected) {
        const R2CIHistoryRow *row=&c.page.rows[0];
        const R2EvidenceKey *keys[]={&row->lineage.evidence.key,&row->lineage.root.key};
        c.count=r2_evidence_key_equal(keys[0],keys[1])?1:2;
        for(size_t i=0;i<c.count;i++) {
            if(yield && yield(yield_ctx)) return R2_CI_PREPARED_MAINT_YIELDED;
            R2EvidenceScopedPage page={0};
            R2CIPreparedEvidenceStatus rc=r2_ci_prepared_evidence_observe_proof(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,keys[i],read,native,0,&c.observed[i],&page);
            r2_evidence_scoped_release(&page);
            cut=r2_ci_prepared_maint_evidence_status(rc);
            if(cut!=R2_CI_PREPARED_MAINT_PROGRESS) return cut;
        }
    }
    if(yield && yield(yield_ctx)) return R2_CI_PREPARED_MAINT_YIELDED;
    R2CIPreparedReasonWorkStatus rc=r2_ci_prepared_reasoning_work_bound(p,quota,
        r2_ci_prepared_history_commit_tx,&c,r2_ci_prepared_history_authorize,1,NULL);
    if(rc==R2_CI_PREPARED_REASON_WORK_COMMITTED) {
        *out=c.next;return c.next.complete?R2_CI_PREPARED_MAINT_COMPLETE:R2_CI_PREPARED_MAINT_PROGRESS;
    }
    if(rc==R2_CI_PREPARED_REASON_WORK_WAIT) {
        cut=r2_ci_prepared_maint_cut(p);
        return cut==R2_CI_PREPARED_MAINT_PROGRESS?R2_CI_PREPARED_MAINT_RETRY:cut;
    }
    return rc==R2_CI_PREPARED_REASON_WORK_RECOVERY_REQUIRED?R2_CI_PREPARED_MAINT_RECOVERY_REQUIRED:R2_CI_PREPARED_MAINT_ERROR;
}
#endif
