#ifndef R2_CI_SINGLE_FILE_RECURRENT_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_RECURRENT_EXPERIMENT_H
#include "r2_ci_single_file_feed_experiment.h"
#include "r2_ci_recurrent.h"

/* Detached cooperative maintenance only. A fixture owner token is not a
 * production lease. No automatic recovery of another owner's attempt. */
static inline int r2_ci_single_file_job_next(sqlite3 *db,const R2CISingleFileExpected *expected,
    R2CIJobState state,int64_t *after,int64_t *through,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!db || !after || !through || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t a=*after,t=*through,id=0;
    int n=r2_ci_single_file_current_tx(db,expected)?
        r2_ci_coordinator_job_next_query(db,state,&a,&t,&id):-1;
    if(r2_ci_finish(db,n>=0)) return -1;
    *after=a;*through=t;*out=id;return n;
}

/* Select the finite-round identity in one authenticated read snapshot.
 * No claim, receipt, callback or durable update belongs to this unit.
 * The original visit order and deferred pacing are retained; a failed
 * selection never publishes a partially examined disposable cursor. */
static inline int r2_ci_single_file_job_select(sqlite3 *db,const R2CISingleFileExpected *expected,
    R2CICoordinator *c,int64_t *out,R2CIJobState *state)
{
    if(!out || !state) return -1;
    *out=0;*state=0;
    if(!db || !expected || !c || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CICoordinator next=*c;
    int64_t id=0;
    int selected=-1,replay=next.replay_first;
    R2CIJobState wanted=R2_CI_JOB_PENDING;
    if(r2_ci_single_file_current_tx(db,expected)) {
        selected=0;
        if(next.retry_deferred) {
            if(next.deferred_wait) next.deferred_wait--;
            else {
                next.deferred_wait=R2_CI_DEFERRED_INTERVAL-1;
                selected=r2_ci_coordinator_job_next_query(db,R2_CI_JOB_DEFERRED,
                    &next.deferred_after,&next.deferred_through,&id);
                if(selected>0) {wanted=R2_CI_JOB_DEFERRED;replay=0;}
            }
        }
        if(!selected) next.replay_first=!replay;
        for(int visit=0;!selected && visit<2;visit++) {
            wanted=replay?R2_CI_JOB_CLAIMED:R2_CI_JOB_PENDING;
            selected=r2_ci_coordinator_job_next_query(db,wanted,
                replay?&next.claimed_after:&next.pending_after,
                replay?&next.claimed_through:&next.pending_through,&id);
            if(selected) break;
            replay=!replay;
        }
    }
    if(r2_ci_finish(db,selected>=0)) return -1;
    if(selected<0) return -1;
    *c=next;*out=id;
    if(selected) *state=wanted;
    return selected;
}

static inline int r2_ci_single_file_consolidation_visit(sqlite3 *db,const R2CISingleFileExpected *expected,
    R2CICoordinator *c,R2CISourceReader read,void *source,R2CITick *out)
{
    int64_t id=0;
    R2CIJobState state=0;
    int selected=r2_ci_single_file_job_select(db,expected,c,&id,&state);
    if(selected<0) return -1;
    if(!selected) return 0;
    int replay=state==R2_CI_JOB_CLAIMED;
    R2CIJob j={0};
    if(replay) {
        int found=r2_ci_single_file_job_read(db,expected,id,&j);
        if(found<0) {out->failed_job=id;return -1;}
        if(!found || j.state!=R2_CI_JOB_CLAIMED) return 0;
        int n=r2_ci_single_file_job_replay_ack(db,expected,&j);
        if(n==1) {out->acknowledged++;return 1;}
        if(n==0) {
            n=r2_ci_single_file_release_uncommitted(db,expected,&j,&c->claim_owner);
            if(n==1) {out->deferred++;return 1;}
        }
        if(n<0) out->failed_job=id;
        return n;
    }
    if(r2_ci_single_file_job_claim(db,expected,id,state,&c->claim_owner,&j)) {
        out->failed_job=id;return -1;
    }
    int n=r2_ci_single_file_process_claim(db,expected,&j,&c->claim_owner,read,source,c->retry_deferred);
    if(n==0) out->acknowledged++;
    else if(n==1) out->deferred++;
    else if(n==2) out->superseded++;
    else {
        out->failed_job=id;
        if(c->retry_deferred && r2_ci_single_file_release_uncommitted(db,expected,&j,&c->claim_owner)==1)
            out->deferred++;
        return -1;
    }
    return 1;
}

static inline int r2_ci_single_file_maintenance(sqlite3 *db,const R2CISingleFileExpected *expected,
    R2CICoordinator *c,R2CISourceReader read,void *source,size_t budget,R2CIYield yield,void *yield_ctx,R2CITick *out)
{
    if(!out) return -1;
    *out=(R2CITick){0};
    if(!c || !expected || !read || !budget || budget>R2_CI_TICK_MAX ||
        !r2_evidence_generation_valid(&c->claim_owner) ||
        !r2_ci_coordinator_same(c,&expected->lineage) ||
        (c->next_lane!=R2_CI_LANE_DELIVERY && c->next_lane!=R2_CI_LANE_CONSOLIDATION)) return -1;
    if(yield && yield(yield_ctx)) {out->yielded=1;return 0;}
    R2CICoordinator actual={0};
    if(r2_ci_single_file_binding_snapshot(db,expected,&actual,NULL)) return -1;
    while(out->attempted<budget) {
        unsigned stopped=out->idle|out->blocked;
        if(stopped==(R2_CI_LANE_DELIVERY|R2_CI_LANE_CONSOLIDATION)) break;
        if(yield && yield(yield_ctx)) {out->yielded=1;break;}
        unsigned lane=c->next_lane;
        if(stopped&lane) lane=lane==R2_CI_LANE_DELIVERY?R2_CI_LANE_CONSOLIDATION:R2_CI_LANE_DELIVERY;
        c->next_lane=lane==R2_CI_LANE_DELIVERY?R2_CI_LANE_CONSOLIDATION:R2_CI_LANE_DELIVERY;
        out->attempted++;
        int n=-1;
        if(lane==R2_CI_LANE_DELIVERY) {
            R2CISingleOwnedPrefix cut={0};
            if(!r2_ci_single_file_begin_prefix(db,expected,&cut)) {
                R2CIDeliveryFault fault={0};
                n=r2_ci_delivery_step_using(db,db,&fault,r2_ci_single_file_owned_prefix_layout,&cut);
                if(r2_ci_single_file_finish_write(db,expected,n>=0)) n=-1;
                if(n<0) out->delivery_fault=fault;
                else if(n) out->delivery_steps++;
            }
        } else n=r2_ci_single_file_consolidation_visit(db,expected,c,read,source,out);
        if(n<0) out->blocked|=lane;
        else if(!n) out->idle|=lane;
        if(r2_ci_single_file_binding_snapshot(db,expected,&actual,NULL)) {
            out->blocked|=R2_CI_LANE_DELIVERY|R2_CI_LANE_CONSOLIDATION;break;
        }
    }
    return 0;
}

/* Use the original finite high-water cursor and page fault narrowing.
 * These lanes produce metadata; no result is a decision or action.
 * Concept discovery only offers threads for explicit selection. */
static inline int r2_ci_single_file_high_water(sqlite3 *db,const R2CISingleFileExpected *expected,
    const char *sql,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!db || !sql || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t value=0;
    int ok=r2_ci_single_file_current_tx(db,expected) && !r2_ci_scalar(db,sql,&value) && value>=0;
    if(r2_ci_finish(db,ok)) return -1;
    *out=value;return 0;
}

static inline int r2_ci_single_file_discovery(sqlite3 *db,const R2CISingleFileExpected *expected,
    R2CIRecurrent *r,R2CIRecurrentLane lane,R2CIKnowledgeKind kind,int64_t now,size_t limit,
    R2CISourceReader read,void *source,R2CIRecurrentStep *out)
{
    if(!out) return -1;
    *out=(R2CIRecurrentStep){.lane=lane};
    if(!r || !expected || !r2_ci_coordinator_same(&r->maintenance,&expected->lineage) ||
        now<0 || !limit || limit>R2_CI_THREAD_PAGE_MAX || limit>R2_CI_TRIGGER_PAGE_MAX) return -1;
    R2CIRecurrentCursor *saved=NULL;unsigned mask=0;const char *maximum=NULL;
    if(lane==R2_CI_RECURRENT_ATTENTION) {
        saved=&r->attention;mask=R2_CI_DISCOVERY_ATTENTION;
        maximum="SELECT coalesce(max(id),0) FROM main.ci_thread;";
    } else if(lane==R2_CI_RECURRENT_PROSPECTIVE) {
        saved=&r->prospective;mask=R2_CI_DISCOVERY_PROSPECTIVE;
        maximum="SELECT coalesce(max(id),0) FROM main.ci_trigger;";
    } else if(lane==R2_CI_RECURRENT_KNOWLEDGE && kind==R2_CI_KNOWLEDGE_HYPOTHESIS) {
        saved=&r->hypotheses;mask=R2_CI_DISCOVERY_HYPOTHESIS;
        maximum="SELECT coalesce(max(id),0) FROM main.ci_candidate;";
    } else if(lane==R2_CI_RECURRENT_KNOWLEDGE && kind==R2_CI_KNOWLEDGE_ASSOCIATION) {
        saved=&r->associations;mask=R2_CI_DISCOVERY_ASSOCIATION;
        maximum="SELECT coalesce(max(edge_ref),0) FROM main.ci_relation;";
    } else if(lane==R2_CI_RECURRENT_CONCEPT) {
        if(r->selection.thread) {out->status=R2_CI_RECURRENT_IDLE;return 0;}
        saved=&r->concepts;mask=R2_CI_DISCOVERY_CONCEPT;
        maximum="SELECT coalesce(max(thread),0) FROM main.ci_concept_checkpoint;";
    } else if(lane==R2_CI_RECURRENT_REFRESH && read) {
        saved=&r->refresh;mask=R2_CI_DISCOVERY_REFRESH;
        maximum="SELECT next_id-1 FROM main.ci_workspace_meta WHERE id=1;";
    } else return -1;
    if(!r2_ci_recurrent_cursor_valid(*saved)) return -1;
    R2CIRecurrentCursor scan=*saved;
    if(!scan.through && r2_ci_single_file_high_water(db,expected,maximum,&scan.through)) {
        out->status=R2_CI_RECURRENT_BLOCKED;return 0;
    }
    size_t cap=r2_ci_recurrent_discovery_limit(r,mask,limit),count=0;
    R2CIPageFault fault={0};int more=0;int64_t next=scan.after;
    int ok=0;
    if(lane==R2_CI_RECURRENT_ATTENTION) {
        R2CIAttentionPage p={0};
        int rc=r2_ci_attention_page_observed_using(db,db,scan.after,scan.through,cap,&p,&fault,
            r2_ci_single_file_index_layout,expected);
        ok=!rc && r2_ci_recurrent_page_valid(&r->maintenance,&p.workspace,&p.target,
            scan,p.next_after,p.count,cap,p.has_more);
        if(ok) {out->page.attention=p;count=p.count;next=p.next_after;more=p.has_more;}
        else if(!rc) fault=(R2CIPageFault){0};
    } else if(lane==R2_CI_RECURRENT_PROSPECTIVE) {
        R2CITriggerPage p={0};
        int rc=r2_ci_trigger_page_observed_using(db,db,0,NULL,now,scan.after,scan.through,cap,&p,&fault,
            r2_ci_single_file_index_layout,expected);
        ok=!rc && r2_ci_recurrent_page_valid(&r->maintenance,&p.workspace,&p.target,
            scan,p.next_after,p.count,cap,p.has_more);
        if(ok) {out->page.prospective=p;count=p.count;next=p.next_after;more=p.has_more;}
        else if(!rc) fault=(R2CIPageFault){0};
    } else if(lane==R2_CI_RECURRENT_KNOWLEDGE) {
        R2CIKnowledgePage p={0};out->knowledge_kind=kind;
        int rc=r2_ci_knowledge_page_observed_using(db,db,kind,scan.after,scan.through,cap,&p,&fault,
            r2_ci_single_file_index_layout,expected);
        ok=!rc && p.kind==kind && r2_ci_recurrent_page_valid(&r->maintenance,&p.workspace,&p.target,
            scan,p.next_after,p.count,cap,p.has_more);
        if(ok) {out->page.knowledge=p;count=p.count;next=p.next_after;more=p.has_more;}
        else if(!rc) fault=(R2CIPageFault){0};
    } else if(lane==R2_CI_RECURRENT_CONCEPT) {
        R2CIConceptPage p={0};
        int rc=r2_ci_concept_page_observed_using(&r->maintenance,db,db,db,scan.after,scan.through,cap,
            &p,&fault,r2_ci_single_file_index_layout,expected);
        ok=!rc && r2_ci_recurrent_page_valid(&r->maintenance,&p.workspace,&p.target,
            scan,p.next_after,p.count,cap,p.has_more);
        if(ok) {out->page.concepts=p;count=p.count;next=p.next_after;more=p.has_more;}
        else if(!rc) fault=(R2CIPageFault){0};
    } else {
        cap=1;
        R2CICueRefresh p={0};
        int rc=r2_ci_single_file_refresh_cue(db,expected,scan.after,scan.through,read,source,&p,&fault);
        ok=rc>=0 && rc<=1 && (rc?p.activation>scan.after && p.activation<=scan.through:!p.activation) &&
            !memcmp(p.workspace.bytes,r->maintenance.workspace.bytes,16) &&
            !memcmp(p.target.bytes,r->maintenance.target.bytes,16);
        if(ok) {out->page.refresh=p;count=(size_t)rc;next=rc?p.activation:scan.after;more=rc && next<scan.through;}
        else if(rc>=0) fault=(R2CIPageFault){0};
    }
    if(!ok) {
        r2_ci_recurrent_discovery_fault(r,saved,scan,mask,cap,fault,out);return 0;
    }
    r2_ci_recurrent_discovery_advance(r,saved,scan,mask,next,more,out);
    out->status=count?R2_CI_RECURRENT_PROGRESS:R2_CI_RECURRENT_IDLE;
    return 0;
}
#endif
