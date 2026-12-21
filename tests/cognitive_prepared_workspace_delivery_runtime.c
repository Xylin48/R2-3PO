#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_workspace_delivery.h"
typedef struct {int commits,deny;} Fixture;
static int deny_commit(void *context)
{Fixture *f=context;return ++f->commits==f->deny;}
typedef struct {
    sqlite3 *other;
    const char *edit;
    int begins,edit_result,fk_scans,target_scans;
} WorkspaceTrace;

static int trace_workspace(unsigned mask,void *context,void *statement,void *unused)
{
    (void)unused;
    if(mask!=SQLITE_TRACE_STMT) return 0;
    WorkspaceTrace *trace=context;
    const char *sql=sqlite3_sql(statement);
    if(!sql) return 0;
    if(!strcmp(sql,"PRAGMA main.foreign_key_check;")) trace->fk_scans++;
    if(!strcmp(sql,"SELECT 1 FROM main.ci_thread WHERE target IS NOT ?1 LIMIT 1;")) trace->target_scans++;
    /* This notification precedes execution of the second BEGIN. The
     * first workspace commit has released its writer reservation. */
    if(!strcmp(sql,"BEGIN IMMEDIATE;") && ++trace->begins==2 && trace->edit)
        trace->edit_result=sqlite3_exec(trace->other,trace->edit,NULL,NULL,NULL);
    return 0;
}

static int workspace_proof_fixture(R2CIPreparedConnections *p,const size_t quota[5],
    const char *work_path,const char *mode)
{
    int compete=!strcmp(mode,"compete"),drift=!strcmp(mode,"target-drift"),blocked=!strcmp(mode,"blocked-reopen");
    WorkspaceTrace trace={.edit_result=SQLITE_ERROR};
    if(compete || drift || blocked) {
        trace.edit=blocked?"BEGIN IMMEDIATE;":compete?"UPDATE main.ci_thread SET note='competing checkpoint' WHERE id=1;":
            "UPDATE main.ci_thread SET target=zeroblob(16) WHERE id=2;";
        if(sqlite3_open_v2(work_path,&trace.other,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK) {
            sqlite3_close(trace.other);return -1;
        }
    }
    R2CIPreparedWorkReport report={0};
    int rc=-1;
    if(r2_ci_prepared_workspace_delivery_step(p,quota,&report)!=R2_CI_PREPARED_WORK_PROGRESS ||
        report.event!=1 || report.thread_committed || !report.cursor_committed ||
        sqlite3_trace_v2(p->work,SQLITE_TRACE_STMT,trace_workspace,&trace)!=SQLITE_OK) goto done;

    int reusable=p->work_integrity.valid,fk_status=0;
#ifdef SQLITE_DBSTATUS_DEFERRED_FKS
    int pending=0,high=0;
    fk_status=sqlite3_db_status(p->work,SQLITE_DBSTATUS_DEFERRED_FKS,&pending,&high,0)==SQLITE_OK && !pending;
#endif
    if(blocked && sqlite3_busy_timeout(p->work,0)!=SQLITE_OK) goto done;
    R2CIPreparedWorkStatus status=r2_ci_prepared_workspace_delivery_step(p,quota,&report);
    if(trace.begins!=2 || report.event!=1 || report.thread!=1 || !report.thread_committed ||
        !r2_ci_prepared_aux_connections(p)) goto done;
    if(trace.edit) {
        R2CIDelivery cursor={0};
        if(trace.edit_result!=SQLITE_OK || status!=R2_CI_PREPARED_WORK_RECOVERY_REQUIRED ||
            report.cursor_committed || (!blocked && p->work_integrity.valid) ||
            (blocked && reusable && !p->work_integrity.valid) ||
            (drift && !trace.target_scans) ||
            sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
        int read=r2_ci_delivery_cursor_tx(p->work,&cursor);
        if(r2_ci_prepared_rollback_owned(p->work) || read || cursor.done ||
            cursor.active!=1 || cursor.through!=2 || cursor.after) goto done;
        if(drift && sqlite3_exec(trace.other,"UPDATE main.ci_thread SET target=(SELECT target FROM main.ci_thread WHERE id=1) WHERE id=2;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
        if(blocked && sqlite3_exec(trace.other,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) goto done;
        trace.edit=NULL;
        if(r2_ci_prepared_workspace_delivery_step(p,quota,&report)!=R2_CI_PREPARED_WORK_PROGRESS ||
            report.event!=1 || report.thread!=1 || report.thread_committed || !report.cursor_committed) goto done;
    } else {
        if(status!=R2_CI_PREPARED_WORK_PROGRESS || !report.cursor_committed ||
            (reusable && trace.target_scans) || (reusable && fk_status && trace.fk_scans) ||
            (!reusable && (!trace.target_scans || !trace.fk_scans))) goto done;
    }
    trace.target_scans=trace.fk_scans=0;
    reusable=p->work_integrity.valid;
    if(r2_ci_prepared_workspace_delivery_step(p,quota,&report)!=R2_CI_PREPARED_WORK_IDLE ||
        report.event || report.thread_committed || report.cursor_committed ||
        (reusable && (trace.target_scans || trace.fk_scans)) ||
        (!reusable && (!trace.target_scans || !trace.fk_scans)) ||
        !r2_ci_prepared_aux_connections(p)) goto done;
    rc=0;
done:
    if(sqlite3_trace_v2(p->work,0,NULL,NULL)!=SQLITE_OK) rc=-1;
    if(trace.other) {
        if(!sqlite3_get_autocommit(trace.other) && sqlite3_exec(trace.other,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK) rc=-1;
        if(sqlite3_close(trace.other)!=SQLITE_OK) rc=-1;
    }
    return rc;
}
int main(int argc,char **argv)
{
    if(argc!=8) return 2;
    int native=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(native<0 || flock(native,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={2,2,2,2,2};
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,native,argv[1],quota,&binding)) {
        if(r2_ci_prepared_connections_close(&p) || close(native)) return 2;
        puts("-2:0:0:0:0:0:0");return 0;
    }
    if(!strcmp(argv[7],"proof") || !strcmp(argv[7],"compete") || !strcmp(argv[7],"target-drift") || !strcmp(argv[7],"blocked-reopen")) {
        int status=workspace_proof_fixture(&p,quota,paths[0],argv[7]);
        if(r2_ci_prepared_connections_close(&p) || close(native) || status) return 2;
        puts("workspace proof checked");return 0;
    }
    Fixture f={.deny=atoi(argv[7])};
    if(f.deny) sqlite3_commit_hook(p.work,deny_commit,&f);
    R2CIPreparedWorkReport report={0};
    int rc=r2_ci_prepared_workspace_delivery_step(&p,quota,&report);
    if(!r2_ci_prepared_aux_connections(&p)) return 2;
    printf("%d:%" PRId64 ":%" PRId64 ":%d:%d:%d:%" PRId64 "\n",rc,report.event,report.thread,report.thread_committed,report.cursor_committed,report.fault.stage,report.fault.thread);
    if(r2_ci_prepared_connections_close(&p) || close(native)) return 2;
    return 0;
}
