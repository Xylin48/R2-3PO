#ifndef R2_CI_PREPARED_WORKSPACE_DELIVERY_H
#define R2_CI_PREPARED_WORKSPACE_DELIVERY_H
#include "r2_ci_prepared_aux_binding.h"
#include "r2_ci_thread_reconcile.h"
#include "r2_ci_prepared_write.h"

/* The authoritative journal and dependency receipts live in the episodic
 * role. A source writer reservation pins them across independent workspace
 * commits. No native read, inference, or automatic resume is authorized. */
typedef enum {
    R2_CI_PREPARED_WORK_ERROR=-1,R2_CI_PREPARED_WORK_IDLE=0,
    R2_CI_PREPARED_WORK_PROGRESS=1,R2_CI_PREPARED_WORK_RECOVERY_REQUIRED=2
} R2CIPreparedWorkStatus;
typedef struct {
    R2CIDeliveryFault fault;
    int64_t event,thread;
    int thread_committed,cursor_committed;
} R2CIPreparedWorkReport;
typedef struct {int denied,checkpoint;} R2CIPreparedWorkGuard;
static inline int r2_ci_prepared_work_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedWorkGuard *g=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE ||
        (action==SQLITE_PRAGMA && r2_ci_prepared_identity_pragma(first,second))) return SQLITE_OK;
    if(first && schema && !program && !strcmp(schema,"main")) {
        if(g->checkpoint && action==SQLITE_UPDATE && second && !sqlite3_stricmp(first,"ci_delivery") &&
            (!sqlite3_stricmp(second,"done") || !sqlite3_stricmp(second,"active") ||
             !sqlite3_stricmp(second,"through_id") || !sqlite3_stricmp(second,"after_id"))) return SQLITE_OK;
        if(!g->checkpoint && ((action==SQLITE_UPDATE && second && !sqlite3_stricmp(first,"ci_thread") &&
            (!sqlite3_stricmp(second,"version") || !sqlite3_stricmp(second,"target") || !sqlite3_stricmp(second,"stage") ||
             !sqlite3_stricmp(second,"state") || !sqlite3_stricmp(second,"note"))) ||
            ((action==SQLITE_INSERT || action==SQLITE_DELETE) && !sqlite3_stricmp(first,"ci_thread_dep")))) return SQLITE_OK;
    }
    g->denied=1;return SQLITE_DENY;
}
static inline int r2_ci_prepared_work_source_bound(sqlite3 *db,const void *expected)
{return !r2_ci_prepared_aux_source_tx(db,expected);}
static inline int r2_ci_prepared_work_page(sqlite3 *work,const R2CIDelivery *old,const R2CIChange *event,
    R2CIThreadPage *page,R2CIDeliveryFault *fault)
{
    R2CIPageFault failed={0};
    int rc=r2_ci_thread_delivery_page_tx(work,event->owner,event->exact?&event->key:NULL,
        old->after,old->through,page,&failed);
    if(rc) fault->thread=failed.id;
    return rc;
}
/* One event activation or one bounded dependent page. The WAITING transition is
 * committed separately from the cursor ACK. Replay re-reviews the saved
 * WAITING thread and does not increment its version again. Re-read the
 * selected page and exact saved checkpoint before ACK after the first
 * commit, so a competing workspace edit cannot be silently skipped. */
static inline R2CIPreparedWorkStatus r2_ci_prepared_workspace_delivery_step(R2CIPreparedConnections *p,
    const size_t quota[5],R2CIPreparedWorkReport *out)
{
    if(!out) return R2_CI_PREPARED_WORK_ERROR;
    *out=(R2CIPreparedWorkReport){.fault={.stage=R2_CI_DELIVERY_FAULT_BINDING}};
    if(!quota || !r2_ci_prepared_aux_connections(p) || sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_WORK_ERROR;
    sqlite3 *source=p->episodic,*work=p->work;const R2CIPreparedManifest *m=&p->manifest;
    R2CIPreparedAuxBinding binding={0},checked={0};R2CIDelivery old={0},next={0};R2CIChange event={0};
    R2CIThreadPage page={0},again={0};R2CIPreparedWorkGuard guard={0};
    R2CIPreparedWorkStatus status=R2_CI_PREPARED_WORK_ERROR;int installed=0,cleanup=0,work_attempted=0;
    R2CIPreparedAuxIntegrityProof proof_next={0};
    if(r2_ci_prepared_aux_source_tx(source,m) || r2_ci_prepared_aux_reserve(work,&work_attempted)!=SQLITE_OK ||
        r2_ci_prepared_workspace_write_begin_tx(p,quota,&binding)) goto done;
    old=next=binding.delivery;
    out->fault.stage=R2_CI_DELIVERY_FAULT_EVENT;out->fault.event=old.active;
    int rc=r2_ci_delivery_read(source,old.done,0,&event);
    if(rc<0 || (old.active && (rc!=1 || event.id!=old.active))) goto done;
    if(!rc) {proof_next=p->work_integrity;status=R2_CI_PREPARED_WORK_IDLE;goto done;}
    out->event=out->fault.event=event.id;
    if(!old.active) {
        next.active=event.id;
        if(r2_ci_scalar(work,"SELECT COALESCE(MAX(id),0) FROM main.ci_thread;",&next.through) || next.through<0) goto done;
    } else {
        out->fault.stage=R2_CI_DELIVERY_FAULT_DEPENDENT;
        if(r2_ci_prepared_work_page(work,&old,&event,&page,&out->fault)) goto done;
        if(page.count) {
            R2CIThread thread=page.items[0];R2CIThreadReview review={0};
            out->thread=out->fault.thread=thread.id;out->fault.stage=R2_CI_DELIVERY_FAULT_RECONCILE;
            if(r2_ci_thread_review_using_tx(source,&thread,r2_ci_prepared_work_source_bound,m,&review)) goto done;
            if(thread.state==R2_CI_THREAD_ACTIVE && review.unresolved) {
                thread.state=R2_CI_THREAD_WAITING;
                if(sqlite3_set_authorizer(work,r2_ci_prepared_work_authorize,&guard)!=SQLITE_OK) goto done;
                installed=1;
                rc=r2_ci_thread_save_tx(work,&thread);
                if(sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
                installed=0;
                if(rc || guard.denied || sqlite3_next_stmt(work,NULL) ||
                    memcmp(thread.target.bytes,m->token[R2_CI_PREPARED_TARGET_TOKEN],16) ||
                    r2_ci_prepared_workspace_write_end_tx(p,quota,1,&checked,&proof_next) ||
                    !r2_ci_delivery_equal(&old,&checked.delivery) ||
                    sqlite3_exec(work,"COMMIT;",NULL,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(work)) goto done;
                out->thread_committed=1;status=R2_CI_PREPARED_WORK_RECOVERY_REQUIRED;
                /* The first real commit owns a distinct version. A later
                 * failure after reservation clears it; a refused idle
                 * reservation leaves it unchanged. Reopening authenticates
                 * any competing edit. */
                r2_ci_prepared_workspace_write_finish(p,&proof_next,1,0);
                proof_next=(R2CIPreparedAuxIntegrityProof){0};
                if(r2_ci_prepared_aux_reserve(work,&work_attempted)!=SQLITE_OK ||
                    r2_ci_prepared_workspace_write_begin_tx(p,quota,&checked) || !r2_ci_delivery_equal(&old,&checked.delivery) ||
                    r2_ci_prepared_work_page(work,&old,&event,&again,&out->fault) || again.count!=1 ||
                    again.next_after!=page.next_after || again.has_more!=page.has_more || !r2_ci_thread_equal(&thread,&again.items[0])) goto done;
            }
        }
        next.after=page.next_after;
        if(!page.has_more) {next.done=old.active;next.active=next.through=next.after=0;}
    }
    out->fault.stage=R2_CI_DELIVERY_FAULT_CHECKPOINT;
    guard=(R2CIPreparedWorkGuard){.checkpoint=1};
    if(sqlite3_set_authorizer(work,r2_ci_prepared_work_authorize,&guard)!=SQLITE_OK) goto done;
    installed=1;
    rc=r2_ci_delivery_checkpoint_tx(work,&old,&next);
    if(sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    installed=0;
    if(rc || guard.denied || sqlite3_next_stmt(work,NULL) || sqlite3_next_stmt(source,NULL) ||
        r2_ci_prepared_workspace_write_end_tx(p,quota,1,&checked,&proof_next) || !r2_ci_delivery_equal(&next,&checked.delivery) ||
        sqlite3_exec(work,"COMMIT;",NULL,NULL,NULL)!=SQLITE_OK || !sqlite3_get_autocommit(work)) goto done;
    out->cursor_committed=1;status=R2_CI_PREPARED_WORK_PROGRESS;
done:
    if(installed && sqlite3_set_authorizer(work,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(r2_ci_prepared_rollback_owned(work)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(cleanup) status=R2_CI_PREPARED_WORK_RECOVERY_REQUIRED;
    if(work_attempted || cleanup) r2_ci_prepared_workspace_write_finish(p,&proof_next,status==R2_CI_PREPARED_WORK_IDLE || status==R2_CI_PREPARED_WORK_PROGRESS,cleanup);
    if(status==R2_CI_PREPARED_WORK_IDLE || status==R2_CI_PREPARED_WORK_PROGRESS) out->fault=(R2CIDeliveryFault){0};
    return status;
}
#endif
