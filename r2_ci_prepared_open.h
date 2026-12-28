#ifndef R2_CI_PREPARED_OPEN_H
#define R2_CI_PREPARED_OPEN_H
#include "r2_ci_prepared_source.h"
#include "r2_ci_native_paths.h"
#include "r2_ci_layout_guard.h"

typedef enum {
    R2_CI_PREPARED_OPEN_INVALID=-1,R2_CI_PREPARED_OPEN_CURRENT=0,
    R2_CI_PREPARED_OPEN_PENDING=1,R2_CI_PREPARED_OPEN_REPLAY=2
} R2CIPreparedOpenState;
/* Four existing role connections for the existing serialized scheduler.
 * An opened placement is NOT a ready scheduler. Pending/replay are
 * explicit recovery states; legacy recurrent dispatch must never use it. */
/* Local integrity belongs to one pinned, authenticated role snapshot.
 * Only a guarded owning writer may carry it through a successful commit.
 * It never replaces role identity, semantic receipts or projection state. */
typedef struct {
    sqlite3 *db;
    R2CIPreparedManifest manifest;
    R2CIPreparedCutVersion version;
    int valid,queue; /* role: 0 workspace, 1 queue, 2 episodic FK only */
} R2CIPreparedAuxIntegrityProof;
typedef struct {
    sqlite3 *work,*queue,*episodic,*knowledge;
    R2CIStoreLocks locks;
    R2CIPreparedManifest manifest;
    R2CIPreparedCutProof cut_proof; /* disposable, owned by these exact handles */
    R2CIPreparedAuxIntegrityProof work_integrity,queue_integrity,source_integrity;
    int opened;
    R2CIPreparedOpenState state;
} R2CIPreparedConnections;

/* Never release cooperative directory ownership while a handle may still
 * be usable. A retained statement or transaction must be finished first;
 * on close failure the remaining handles and locks stay owned for retry. */
static inline int r2_ci_prepared_connections_close(R2CIPreparedConnections *p)
{
    if(!p) return -1;
    sqlite3 **db[]={&p->knowledge,&p->episodic,&p->queue,&p->work};
    for(size_t i=0;i<4;i++) if(*db[i] && (!sqlite3_get_autocommit(*db[i]) || sqlite3_next_stmt(*db[i],NULL))) return -1;
    p->opened=0;r2_ci_prepared_cut_proof_clear(&p->cut_proof);
    p->work_integrity=p->queue_integrity=p->source_integrity=(R2CIPreparedAuxIntegrityProof){0};
    for(size_t i=0;i<4;i++) if(*db[i]) {
        if(sqlite3_close(*db[i])!=SQLITE_OK) return -1;
        *db[i]=NULL;
    }
    r2_ci_store_locks_release(&p->locks);*p=(R2CIPreparedConnections){0};return 0;
}
static inline int r2_ci_prepared_open_check(sqlite3 *db)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"PRAGMA main.quick_check(1);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW && r2_ci_prepared_text(st,0,"ok") && sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok;
}
/* Workspace/queue identities are ordinary role metadata, not a new
 * allocation. The existing prepared manifest pins their lineage. Check
 * the exact quota, workspace cursor lineage and queue destination. Full
 * workspace/queue semantic readers remain required before lane use. */
static inline int r2_ci_prepared_aux_tx(sqlite3 *db,const R2CIPreparedManifest *m,const size_t quota[5],int queue)
{
    if(!db || !m || (queue!=0 && queue!=1) || (!queue && !quota) || sqlite3_get_autocommit(db) || !r2_ci_legacy_layout_allowed(db) ||
        !r2_ci_prepared_scalar(db,"PRAGMA main.application_id;",queue?1379021656:1379021655) ||
        !r2_ci_prepared_scalar(db,"PRAGMA main.user_version;",1) ||
        !r2_ci_prepared_scalar(db,"PRAGMA foreign_keys;",1) ||
        !r2_ci_prepared_scalar(db,"PRAGMA recursive_triggers;",1) ||
        !r2_ci_prepared_scalar(db,"SELECT count(*) FROM temp.sqlite_schema;",0) ||
        !r2_ci_prepared_scalar(db,"SELECT count(*) FROM pragma_database_list WHERE name NOT IN('main','temp');",0)) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,queue?
        "SELECT id,token,target FROM main.ci_queue_meta;":
        "SELECT id,store,generation,next_id,q1,q2,q3,q4,q5 FROM main.ci_workspace_meta;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW && r2_ci_prepared_int(st,0,1) &&
        r2_ci_prepared_blob(st,1,m->token[queue?R2_CI_PREPARED_QUEUE_TOKEN:R2_CI_PREPARED_WORK_TOKEN],16);
    if(queue) ok=ok && r2_ci_prepared_blob(st,2,m->token[R2_CI_PREPARED_TARGET_TOKEN],16);
    else {
        ok=ok && sqlite3_column_type(st,2)==SQLITE_INTEGER && sqlite3_column_int64(st,2)>=0 &&
            sqlite3_column_type(st,3)==SQLITE_INTEGER && sqlite3_column_int64(st,3)>0;
        for(size_t i=0;ok && i<5;i++) ok=r2_ci_prepared_int(st,(int)i+4,(int64_t)quota[i]);
    }
    if(ok) ok=sqlite3_step(st)==SQLITE_DONE;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    if(queue) return 0;
    st=NULL;rc=sqlite3_prepare_v2(db,"SELECT id,target,journal FROM main.ci_delivery;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=rc==SQLITE_ROW && r2_ci_prepared_int(st,0,1) && r2_ci_prepared_blob(st,1,m->token[R2_CI_PREPARED_TARGET_TOKEN],16) &&
        r2_ci_prepared_blob(st,2,m->token[R2_CI_PREPARED_JOURNAL_TOKEN],16) && sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}
static inline int r2_ci_prepared_aux_snapshot(sqlite3 *db,const R2CIPreparedManifest *m,const size_t quota[5],int queue)
{
    if(!db || !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=!r2_ci_prepared_aux_tx(db,m,quota,queue);
    return !r2_ci_prepared_rollback_owned(db) && ok?0:-1;
}
/* Authenticate the open state inside the caller's source reservation and
 * knowledge snapshot. A pending prefix permits recovery only. */
static inline R2CIPreparedOpenState r2_ci_prepared_open_state_owned_using_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,int full_history,R2CIPreparedCutProof *proof,int *authenticated_current)
{
    if(authenticated_current) *authenticated_current=0;
    R2CIPreparedOpenState state=R2_CI_PREPARED_OPEN_INVALID;
    R2CIPreparedCursor a={0},b={0};R2CIPreparedGroup g={0};int64_t head=0;
    R2CIPreparedCutProof sampled={0};
    int retained_pending=0;
    if(!full_history && r2_ci_prepared_cut_proof_hit_tx(source,target,m,proof,0,&a)) {
        if(proof->fk_checked) {
            if(authenticated_current) *authenticated_current=1;
            state=R2_CI_PREPARED_OPEN_CURRENT;goto done;
        }
        /* An unchanged authenticated canonical cut may lack only FK
           evidence (for example, an earlier cold current-cut reader).
           Establish the missing invariant independently in these
           pinned snapshots; do not repeat the receipt/row proof.
           A changed/unsupported witness still takes the full path. */
        if(!r2_ci_prepared_fk_clean(source) || !r2_ci_prepared_fk_clean(target)) goto done;
        if(r2_ci_prepared_cut_proof_hit_tx(source,target,m,proof,0,&a)) {
            proof->fk_checked=1;
            if(authenticated_current) *authenticated_current=1;
            state=R2_CI_PREPARED_OPEN_CURRENT;goto done;
        }
    }
    if(!full_history && r2_ci_prepared_cut_phase_hit_tx(source,target,m,proof,1)) {
        state=R2_CI_PREPARED_OPEN_PENDING;retained_pending=1;goto done;
    }
    if(!full_history && r2_ci_prepared_cut_phase_hit_tx(source,target,m,proof,2)) {
        state=R2_CI_PREPARED_OPEN_REPLAY;retained_pending=1;goto done;
    }
    if(proof) (void)r2_ci_prepared_cut_roles_snapshot_tx(source,target,m,&sampled);
    int next=sampled.valid?r2_ci_prepared_delivery_state_readonly_tx(source,target,m,&sampled,&a,&b,&head,&g):
        r2_ci_prepared_delivery_state_tx(source,target,m,&a,&b,&head,&g);
    if(next<0 || !r2_ci_prepared_fk_clean(source) || !r2_ci_prepared_fk_clean(target) ||
        (full_history && r2_ci_prepared_history_tx(source,m,head))) goto done;
    if(!next) {
        /* delivery_state_tx already authenticated both cursors, the
         * complete target receipt chain, the exact source tail and their
         * equality at head in these same owned transactions. The FK and
         * optional history checks above are read-only. Do not walk the
         * same growing receipt chain a second time in this idle probe.
         * Still validate the actual canonical rows on BOTH roles, and
         * require the sealed seed at zero, as current_tx does. */
        if(r2_ci_prepared_current_rows_tx(source,target,m,a.after)) {
            state=R2_CI_PREPARED_OPEN_CURRENT;
            r2_ci_prepared_cut_record_readonly_tx(source,target,m,proof,&sampled,&a,1);
            if(proof && proof->valid) proof->checked_span_width=full_history;
        }
    } else if(r2_ci_prepared_cursor_group(&b,&g)) {
        if(!r2_ci_prepared_group_images_tx(source,target,m,&g,0) &&
            (g.last!=head || r2_ci_prepared_same_rows_tx(source,target,m))) state=R2_CI_PREPARED_OPEN_REPLAY;
    } else if(r2_ci_prepared_cursor_equal(&a,&b)) {
        if(!b.after) {
            unsigned char rows[32];
            if(r2_ci_prepared_rows_hash_tx(target,m,rows) || memcmp(rows,m->base,32)) goto done;
        } else {
            /* The last acknowledged group's final images must still be
               present at this prefix, even if newer source groups wait. */
            sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(source,"SELECT first FROM main.r2_ci_projection_group_v1 WHERE last=?;",-1,&st,NULL);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,b.after);
            if(rc==SQLITE_OK) rc=sqlite3_step(st);
            int64_t first=rc==SQLITE_ROW?sqlite3_column_int64(st,0):0;
            int ok=rc==SQLITE_ROW && first>0 && first<=b.after && r2_ci_prepared_int(st,0,first) && sqlite3_step(st)==SQLITE_DONE;
            R2CIPreparedGroup prior={0};
            if(sqlite3_finalize(st)!=SQLITE_OK || !ok || r2_ci_prepared_group_next_tx(source,m,first-1,&prior)!=1 ||
                !r2_ci_prepared_cursor_group(&b,&prior) || r2_ci_prepared_group_images_tx(source,target,m,&prior,0)) goto done;
        }
        state=R2_CI_PREPARED_OPEN_PENDING;
    }
    /* Record only what the independent open checks authenticated. A
     * pending prefix has no rolled-back preview and cannot dispense with
     * replay constraints or the final equality check. */
    if(proof && sampled.valid && sampled.head==head &&
        (state==R2_CI_PREPARED_OPEN_PENDING || state==R2_CI_PREPARED_OPEN_REPLAY) &&
        r2_ci_prepared_cursor_equal(&sampled.cursor,&a) &&
        r2_ci_prepared_cursor_equal(&sampled.target_cursor,&b)) {
        sampled.fk_checked=1;
        sampled.phase=state==R2_CI_PREPARED_OPEN_PENDING?1:2;
        sampled.pending=g;
        sampled.checked_span_width=full_history;
        *proof=sampled;retained_pending=1;
    }
done:
    if(state==R2_CI_PREPARED_OPEN_INVALID || (state!=R2_CI_PREPARED_OPEN_CURRENT && !retained_pending))
        r2_ci_prepared_cut_proof_clear(proof);
    return state;
}
static inline R2CIPreparedOpenState r2_ci_prepared_open_state_owned_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,int full_history,R2CIPreparedCutProof *proof)
{return r2_ci_prepared_open_state_owned_using_tx(source,target,m,full_history,proof,NULL);}

/* Validate the legal restart states without applying, repairing or ACKing
 * anything. In a pending prefix the final current-cut check is deferred
 * until all pending groups have been delivered. */
static inline R2CIPreparedOpenState r2_ci_prepared_open_state_proof_checked(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,int full_history,R2CIPreparedCutProof *proof)
{
    if(!m || !r2_ci_prepared_delivery_connections(source,target)) {
        r2_ci_prepared_cut_proof_clear(proof);return R2_CI_PREPARED_OPEN_INVALID;
    }
    int reserved=sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reserved!=SQLITE_OK) {
        if(!r2_ci_prepared_reservation_blocked(source,target,reserved)) r2_ci_prepared_cut_proof_clear(proof);
        return R2_CI_PREPARED_OPEN_INVALID;
    }
    R2CIPreparedOpenState state=R2_CI_PREPARED_OPEN_INVALID;
    if(sqlite3_exec(target,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK)
        state=r2_ci_prepared_open_state_owned_tx(source,target,m,full_history,proof);
    int target_cleanup=r2_ci_prepared_rollback_owned(target);
    int source_cleanup=r2_ci_prepared_rollback_owned(source);
    if(target_cleanup || source_cleanup) state=R2_CI_PREPARED_OPEN_INVALID;
    if(state==R2_CI_PREPARED_OPEN_INVALID) r2_ci_prepared_cut_proof_clear(proof);
    return state;
}
static inline R2CIPreparedOpenState r2_ci_prepared_open_state_checked(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,int full_history)
{return r2_ci_prepared_open_state_proof_checked(source,target,m,full_history,NULL);}
/* Standalone/borrowed callers keep complete current-cut checks. The
 * existing connection owner may reuse an unchanged authenticated cut. */
static inline R2CIPreparedOpenState r2_ci_prepared_open_state(sqlite3 *source,sqlite3 *target,const R2CIPreparedManifest *m)
{return r2_ci_prepared_open_state_checked(source,target,m,0);}
static inline R2CIPreparedOpenState r2_ci_prepared_connections_state(R2CIPreparedConnections *p)
{
    if(!p || !p->opened) return R2_CI_PREPARED_OPEN_INVALID;
    return r2_ci_prepared_open_state_proof_checked(p->episodic,p->knowledge,&p->manifest,0,&p->cut_proof);
}
/* Explicit existing-only prepared connection ownership. The manifest and
 * four native witness tokens must come from independent configuration,
 * never from the candidate files. Native lock held by caller throughout.
 * No CREATE, initialization, migration, attachment or automatic recovery. */
static inline int r2_ci_prepared_connections_open(R2CIPreparedConnections *p,
    const char *const paths[4],int native,const R2CIPreparedManifest *m,
    const unsigned char witness[4][16],const size_t quota[5])
{
    if(!p || p->opened || p->work || p->queue || p->episodic || p->knowledge || p->locks.count ||
        !r2_ci_prepared_manifest_valid(m) || !witness || memcmp(witness,m->token,64) || !quota) return -1;
    size_t total=0;
    for(size_t i=0;i<5;i++) {if(quota[i]>64-total) return -1;total+=quota[i];}
    if(!total) return -1;
    R2CIStorePath initial[4],current[4];
    if(r2_ci_store_paths_check_prepared(paths,initial) || r2_ci_native_paths_exclude(native,initial,4) ||
        r2_ci_store_locks_acquire_prepared(paths,initial,native,&p->locks)) return -1;
    sqlite3 **db[]={&p->work,&p->queue,&p->episodic,&p->knowledge};
    const int flags=SQLITE_OPEN_READWRITE|SQLITE_OPEN_FULLMUTEX|SQLITE_OPEN_NOFOLLOW;
    for(size_t i=0;i<4;i++) {
        if(sqlite3_open_v2(paths[i],db[i],flags,NULL)!=SQLITE_OK || sqlite3_busy_timeout(*db[i],2000)!=SQLITE_OK ||
            sqlite3_exec(*db[i],"PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;PRAGMA synchronous=FULL;",NULL,NULL,NULL)!=SQLITE_OK ||
            !r2_ci_prepared_open_check(*db[i])) goto fail;
    }
    if(r2_ci_store_paths_check_prepared(paths,current) || r2_ci_native_paths_exclude(native,current,4)) goto fail;
    for(size_t i=0;i<4;i++) if(!r2_ci_store_paths_same_main(&initial[i],&current[i],0)) goto fail;
    if(r2_ci_prepared_aux_snapshot(p->work,m,quota,0) || r2_ci_prepared_aux_snapshot(p->queue,m,quota,1)) goto fail;
    R2CIPreparedOpenState state=r2_ci_prepared_open_state_proof_checked(p->episodic,p->knowledge,m,1,&p->cut_proof);
    if(state==R2_CI_PREPARED_OPEN_INVALID) goto fail;
    p->manifest=*m;p->state=state;p->opened=1;return 0;
fail:
    (void)r2_ci_prepared_connections_close(p);return -1;
}
#endif
