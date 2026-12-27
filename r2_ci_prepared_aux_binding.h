#ifndef R2_CI_PREPARED_AUX_BINDING_H
#define R2_CI_PREPARED_AUX_BINDING_H
#include "r2_ci_prepared_native_open.h"
#include "r2_ci_workspace.h"
#include "r2_ci_delivery.h"
#include "r2_ci_formation_queue.h"

/* This is a semantic binding snapshot, not a claim that a restored
 * activation is fresh, or that every retained queue payload is valid.
 * The existing finite visit path validates individual pending records. */
typedef struct {
    R2CIWorkspace workspace;
    R2CIDelivery delivery;
} R2CIPreparedAuxBinding;
static inline int r2_ci_prepared_aux_shape(sqlite3 *db,const char *sql)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}
static inline int r2_ci_prepared_aux_thread_target(sqlite3 *work,const R2CIPreparedManifest *m)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT 1 FROM main.ci_thread WHERE target IS NOT ?1 LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,m->token[R2_CI_PREPARED_TARGET_TOKEN],16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}
/* The original journal reader requires the acknowledged boundary to
 * exist and active to be the next actual event, not done+1. The retained
 * journal is not pruned. No dependency freshness is inferred here. */
static inline int r2_ci_prepared_delivery_boundary_tx(sqlite3 *source,const R2CIDelivery *d)
{
    R2CIChange event={0};
    if(d->done && r2_ci_delivery_read(source,0,d->done,&event)!=1) return -1;
    if(d->active && (r2_ci_delivery_read(source,d->done,0,&event)!=1 || event.id!=d->active)) return -1;
    return 0;
}
/* Identity and semantic boundaries are always checked by the caller.
 * An ordinary read must be pinned; a guarded writer may reuse the exact
 * clean STARTING snapshot before any mutation. No generic writer or
 * borrowed caller acquires a proof of a changed database here. */
static inline int r2_ci_prepared_aux_integrity_mode_tx(sqlite3 *db,const R2CIPreparedManifest *m,int queue,
    R2CIPreparedAuxIntegrityProof *proof,int writer)
{
    R2CIPreparedCutVersion before={0},after={0};
    int mode=writer?SQLITE_TXN_WRITE:SQLITE_TXN_READ;
    int sampled=proof && sqlite3_txn_state(db,"main")==mode &&
        !r2_ci_prepared_cut_version_tx(db,&before);
    if(sampled && proof->valid && proof->db==db && proof->queue==queue &&
        !memcmp(&proof->manifest,m,sizeof(*m)) &&
        r2_ci_prepared_cut_version_equal(&proof->version,&before)) return 0;
    if(proof) *proof=(R2CIPreparedAuxIntegrityProof){0};
    if((!queue && r2_ci_prepared_aux_thread_target(db,m)) || !r2_ci_prepared_fk_clean(db)) return -1;
    if(sampled && sqlite3_txn_state(db,"main")==mode &&
        !r2_ci_prepared_cut_version_tx(db,&after) &&
        r2_ci_prepared_cut_version_equal(&before,&after))
        *proof=(R2CIPreparedAuxIntegrityProof){.db=db,.manifest=*m,.version=after,.valid=1,.queue=queue};
    return 0;
}
static inline int r2_ci_prepared_aux_integrity_tx(sqlite3 *db,const R2CIPreparedManifest *m,int queue,
    R2CIPreparedAuxIntegrityProof *proof)
{return r2_ci_prepared_aux_integrity_mode_tx(db,m,queue,proof,0);}
static inline int r2_ci_prepared_workspace_identity_tx(sqlite3 *work,sqlite3 *source,
    const R2CIPreparedManifest *m,const size_t quota[5],R2CIPreparedAuxBinding *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedAuxBinding){0};R2CIPreparedAuxBinding v={0};
    if(!source || source==work || sqlite3_get_autocommit(source) ||
        r2_ci_prepared_aux_tx(work,m,quota,0) || !r2_ci_workspace_db_ready(work) ||
        r2_ci_workspace_load_tx(work,&v.workspace) || memcmp(v.workspace.quota,quota,sizeof(v.workspace.quota)) ||
        memcmp(v.workspace.store.bytes,m->token[R2_CI_PREPARED_WORK_TOKEN],16) ||
        r2_ci_delivery_cursor_tx(work,&v.delivery) ||
        memcmp(v.delivery.target.bytes,m->token[R2_CI_PREPARED_TARGET_TOKEN],16) ||
        memcmp(v.delivery.journal.bytes,m->token[R2_CI_PREPARED_JOURNAL_TOKEN],16) ||
        r2_ci_prepared_aux_shape(work,"SELECT t.id,t.version,t.target,t.stage,t.state,t.note,d.ordinal,d.generation,d.owner,d.native_id,d.observation,d.revision,d.digest FROM main.ci_thread t JOIN main.ci_thread_dep d ON d.thread=t.id LIMIT 0;") ||
        r2_ci_prepared_delivery_boundary_tx(source,&v.delivery)) return -1;
    *out=v;return 0;
}
static inline int r2_ci_prepared_workspace_binding_proof_tx(sqlite3 *work,sqlite3 *source,
    const R2CIPreparedManifest *m,const size_t quota[5],R2CIPreparedAuxIntegrityProof *proof,R2CIPreparedAuxBinding *out)
{
    if(r2_ci_prepared_workspace_identity_tx(work,source,m,quota,out) ||
        r2_ci_prepared_aux_integrity_tx(work,m,0,proof)) {
        if(proof) *proof=(R2CIPreparedAuxIntegrityProof){0};
        if(out) *out=(R2CIPreparedAuxBinding){0};
        return -1;
    }
    return 0;
}
static inline int r2_ci_prepared_workspace_binding_tx(sqlite3 *work,sqlite3 *source,
    const R2CIPreparedManifest *m,const size_t quota[5],R2CIPreparedAuxBinding *out)
{return r2_ci_prepared_workspace_binding_proof_tx(work,source,m,quota,NULL,out);}
/* The target invariant is not a foreign key. The original ordinary
 * thread table has no outgoing foreign keys or generated target;
 * unfamiliar DDL retains the full scan after guarded mutations. */
static inline int r2_ci_prepared_workspace_target_schema_tx(sqlite3 *work)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT sql FROM main.sqlite_schema WHERE type='table' AND name='ci_thread';",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW && r2_ci_prepared_text(st,0,
        "CREATE TABLE ci_thread(id INTEGER PRIMARY KEY AUTOINCREMENT,version INTEGER NOT NULL CHECK(version>0),target BLOB NOT NULL CHECK(typeof(target)='blob' AND length(target)=16),stage INTEGER NOT NULL CHECK(stage>=0),state INTEGER NOT NULL CHECK(state BETWEEN 1 AND 5),note TEXT NOT NULL CHECK(length(CAST(note AS BLOB))<=1024))") &&
        sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok;
}
static inline int r2_ci_prepared_workspace_write_begin_tx(R2CIPreparedConnections *p,const size_t quota[5],R2CIPreparedAuxBinding *out)
{
    if(!p || sqlite3_txn_state(p->work,"main")!=SQLITE_TXN_WRITE ||
        r2_ci_prepared_workspace_identity_tx(p->work,p->episodic,&p->manifest,quota,out) ||
        r2_ci_prepared_aux_integrity_mode_tx(p->work,&p->manifest,0,&p->work_integrity,1)) {
        if(p) p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};
        if(out) *out=(R2CIPreparedAuxBinding){0};
        return -1;
    }
    return 0;
}
/* Only an audited, callback-specific authorizer and exact DML readback
 * may supply target_preserved: no new/changed target, or each affected
 * thread's independently reread manifest target. It does not authorize
 * arbitrary callbacks or substitute FK status for the target invariant. */
static inline int r2_ci_prepared_workspace_write_end_tx(R2CIPreparedConnections *p,const size_t quota[5],
    int target_preserved,R2CIPreparedAuxBinding *out,R2CIPreparedAuxIntegrityProof *next)
{
    if(!p || !next) return -1;
    *next=(R2CIPreparedAuxIntegrityProof){0};sqlite3 *work=p->work;
    if(sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE || sqlite3_next_stmt(work,NULL) ||
        r2_ci_prepared_workspace_identity_tx(work,p->episodic,&p->manifest,quota,out)) return -1;
    R2CIPreparedAuxIntegrityProof *start=&p->work_integrity;
    R2CIPreparedCutVersion changed={0};
    int sampled=start->valid && start->db==work && start->queue==0 &&
        !memcmp(&start->manifest,&p->manifest,sizeof(p->manifest)) &&
        !r2_ci_prepared_cut_version_tx(work,&changed) &&
        changed.external==start->version.external && changed.schema==start->version.schema &&
        changed.changes>=start->version.changes;
    int targets=sampled && target_preserved &&
        (r2_ci_prepared_cut_version_equal(&start->version,&changed) ||
         r2_ci_prepared_workspace_target_schema_tx(work));
    if(!targets && r2_ci_prepared_aux_thread_target(work,&p->manifest)) return -1;
    if(!(sampled && r2_ci_prepared_fk_resolved_tx(work)) && !r2_ci_prepared_fk_clean(work)) return -1;
    if(sampled) *next=(R2CIPreparedAuxIntegrityProof){.db=work,.manifest=p->manifest,.version=changed,.valid=1,.queue=0};
    return 0;
}
static inline void r2_ci_prepared_workspace_write_finish(R2CIPreparedConnections *p,
    R2CIPreparedAuxIntegrityProof *next,int retained,int cleanup)
{
    p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};
#ifdef SQLITE_FCNTL_DATA_VERSION
    if(retained && !cleanup && next && next->valid && next->db==p->work &&
        sqlite3_get_autocommit(p->work) && !sqlite3_next_stmt(p->work,NULL) &&
        sqlite3_total_changes64(p->work)==next->version.changes &&
        sqlite3_file_control(p->work,"main",SQLITE_FCNTL_DATA_VERSION,&next->version.pager)==SQLITE_OK)
        p->work_integrity=*next;
#else
    (void)next;(void)retained;(void)cleanup;
#endif
}
static inline int r2_ci_prepared_queue_identity_tx(sqlite3 *queue,const R2CIPreparedManifest *m)
{
    return r2_ci_prepared_aux_tx(queue,m,NULL,1) ||
        r2_ci_prepared_aux_shape(queue,"SELECT id,generation,owner,native_id,revision,digest,observation,method,state,attempt,episode FROM main.ci_job LIMIT 0;") ||
        r2_ci_prepared_aux_shape(queue,"SELECT job,attempt,owner FROM main.ci_job_claim_owner LIMIT 0;") ||
        r2_ci_prepared_aux_shape(queue,"SELECT id,generation,prior_id,turn_id,state,candidate FROM main.ci_formation_offer LIMIT 0;")?-1:0;
}
static inline int r2_ci_prepared_queue_binding_proof_tx(sqlite3 *queue,const R2CIPreparedManifest *m,
    R2CIPreparedAuxIntegrityProof *proof)
{
    int rc=r2_ci_prepared_queue_identity_tx(queue,m) ||
        r2_ci_prepared_aux_integrity_tx(queue,m,1,proof)?-1:0;
    if(rc && proof) *proof=(R2CIPreparedAuxIntegrityProof){0};
    return rc;
}
static inline int r2_ci_prepared_queue_binding_tx(sqlite3 *queue,const R2CIPreparedManifest *m)
{return r2_ci_prepared_queue_binding_proof_tx(queue,m,NULL);}
/* A refused auxiliary reservation is not a write attempt if SQLite
 * reports lock contention and the exclusive handle never acquired a
 * transaction. Preserve only the earlier witness; the next pinned
 * operation independently authenticates it. */
static inline int r2_ci_prepared_aux_reservation_blocked(sqlite3 *db,int rc)
{
    int primary=rc&0xff;
    return (primary==SQLITE_BUSY || primary==SQLITE_LOCKED) &&
        sqlite3_get_autocommit(db) && !sqlite3_next_stmt(db,NULL) &&
        sqlite3_txn_state(db,"main")==SQLITE_TXN_NONE;
}
static inline int r2_ci_prepared_queue_reservation_blocked(sqlite3 *queue,int rc)
{return r2_ci_prepared_aux_reservation_blocked(queue,rc);}
static inline int r2_ci_prepared_aux_reserve(sqlite3 *db,int *attempted)
{
    *attempted=1;
    int rc=sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(r2_ci_prepared_aux_reservation_blocked(db,rc)) *attempted=0;
    return rc;
}
/* Only after authenticating the current source/knowledge cut. No
 * workspace callback has run, and release still must succeed. */
static inline int r2_ci_prepared_workspace_reserve_current(R2CIPreparedConnections *p,
    int *attempted,int *unchanged_cut)
{
    int rc=r2_ci_prepared_aux_reserve(p->work,attempted);
    if(rc!=SQLITE_OK && !*attempted)
        *unchanged_cut=r2_ci_prepared_cut_proof_hit_tx(p->episodic,p->knowledge,
            &p->manifest,&p->cut_proof,0,NULL);
    return rc;
}
/* A guarded queue writer starts with independently clean FKs. The
 * existing callback-specific authorizer disallows transaction/configuration
 * changes and unapproved DML, with foreign_keys continuously enabled.
 * After the exact transition, require identity and no escaped statements.
 * If the version witness is unavailable or deferred FK status is uncertain,
 * perform the original complete check. Only a successful real commit
 * can publish a changed witness; an untouched no-receipt read may
 * retain its starting witness after clean rollback. */
static inline int r2_ci_prepared_queue_write_begin_tx(R2CIPreparedConnections *p)
{
    if(!p || sqlite3_txn_state(p->queue,"main")!=SQLITE_TXN_WRITE ||
        r2_ci_prepared_queue_identity_tx(p->queue,&p->manifest) ||
        r2_ci_prepared_aux_integrity_mode_tx(p->queue,&p->manifest,1,&p->queue_integrity,1)) {
        if(p) p->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};
        return -1;
    }
    return 0;
}
static inline int r2_ci_prepared_queue_write_end_tx(R2CIPreparedConnections *p,R2CIPreparedAuxIntegrityProof *next)
{
    if(!p || !next) return -1;
    *next=(R2CIPreparedAuxIntegrityProof){0};
    sqlite3 *q=p->queue;
    if(sqlite3_txn_state(q,"main")!=SQLITE_TXN_WRITE || sqlite3_next_stmt(q,NULL) ||
        r2_ci_prepared_queue_identity_tx(q,&p->manifest)) return -1;
    R2CIPreparedAuxIntegrityProof *start=&p->queue_integrity;
    R2CIPreparedCutVersion changed={0};
    int sampled=start->valid && start->db==q && start->queue==1 &&
        !memcmp(&start->manifest,&p->manifest,sizeof(p->manifest)) &&
        !r2_ci_prepared_cut_version_tx(q,&changed) &&
        changed.external==start->version.external && changed.schema==start->version.schema &&
        changed.changes>=start->version.changes;
    int preserved=sampled && r2_ci_prepared_fk_resolved_tx(q);
    if(!preserved && !r2_ci_prepared_fk_clean(q)) return -1;
    if(sampled) *next=(R2CIPreparedAuxIntegrityProof){.db=q,.manifest=p->manifest,.version=changed,.valid=1,.queue=1};
    return 0;
}
static inline void r2_ci_prepared_queue_write_finish(R2CIPreparedConnections *p,
    R2CIPreparedAuxIntegrityProof *next,int retained,int cleanup)
{
    p->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};
#ifdef SQLITE_FCNTL_DATA_VERSION
    if(retained && !cleanup && next && next->valid && next->db==p->queue &&
        sqlite3_get_autocommit(p->queue) && !sqlite3_next_stmt(p->queue,NULL) &&
        sqlite3_total_changes64(p->queue)==next->version.changes &&
        sqlite3_file_control(p->queue,"main",SQLITE_FCNTL_DATA_VERSION,&next->version.pager)==SQLITE_OK)
        p->queue_integrity=*next;
#else
    (void)next;(void)retained;(void)cleanup;
#endif
}
static inline int r2_ci_prepared_aux_source_tx(sqlite3 *source,const R2CIPreparedManifest *m)
{
    R2CIPreparedCursor cursor={0};
    return r2_ci_prepared_role_identity_tx(source,m,R2_CI_PREPARED_EPISODIC,&cursor) ||
        r2_ci_prepared_aux_shape(source,"SELECT id,owner,generation,native_id FROM main.ci_change LIMIT 0;") ||
        r2_ci_prepared_aux_shape(source,"SELECT q.generation,q.owner,q.native_id,q.revision,q.digest,q.method,q.episode,e.id,e.kind,e.anchor_ref,m.ref_id,m.role FROM main.ci_turn_receipt q LEFT JOIN main.ci_episode e ON e.id=q.episode LEFT JOIN main.ci_member m ON m.episode_id=e.id LIMIT 0;")?-1:0;
}
/* Only an owner holding the authenticated source reservation constructs
 * this witness. It is valid while that operation runs reads on source
 * and may commit on a different role. It never survives source release. */
typedef struct {
    sqlite3 *db;
    sqlite3_int64 changes;
} R2CIPreparedPinnedSource;
static inline int r2_ci_prepared_pinned_source_bound(sqlite3 *db,const void *context)
{
    const R2CIPreparedPinnedSource *source=context;
    return source && db && db==source->db && !sqlite3_get_autocommit(db) &&
        sqlite3_txn_state(db,"main")==SQLITE_TXN_WRITE &&
        sqlite3_total_changes64(db)==source->changes;
}
/* Historical consolidation receipt operations pin the source writer
 * without modifying it. The source half of an exact FK-clean cut may
 * seed this local witness even while projection is pending; this is
 * NOT a current knowledge proof. Independently validate role identity
 * and exact receipt in the caller. Changed/unsupported source versions
 * require the original complete FK check. */
static inline int r2_ci_prepared_source_integrity_tx(R2CIPreparedConnections *p)
{
    if(!p || sqlite3_txn_state(p->episodic,"main")!=SQLITE_TXN_WRITE ||
        r2_ci_prepared_aux_source_tx(p->episodic,&p->manifest)) {
        if(p) p->source_integrity=(R2CIPreparedAuxIntegrityProof){0};
        return -1;
    }
    R2CIPreparedCutVersion now={0};
    const R2CIPreparedCutProof *cut=&p->cut_proof;
    if(cut->valid && cut->fk_checked && cut->source==p->episodic &&
        !memcmp(&cut->manifest,&p->manifest,sizeof(p->manifest)) &&
        !r2_ci_prepared_cut_version_tx(p->episodic,&now) &&
        r2_ci_prepared_cut_version_equal(&cut->version[0],&now)) {
        p->source_integrity=(R2CIPreparedAuxIntegrityProof){.db=p->episodic,.manifest=p->manifest,.version=now,.valid=1,.queue=2};
        return 0;
    }
    return r2_ci_prepared_aux_integrity_mode_tx(p->episodic,&p->manifest,2,&p->source_integrity,1);
}
/* Source-only receipt callers have already authenticated this role in
 * their writer. On a refused queue reservation, verify that exact sample
 * before preserving it through clean rollback, without resampling it. */
static inline int r2_ci_prepared_source_integrity_unchanged_tx(R2CIPreparedConnections *p)
{
    R2CIPreparedAuxIntegrityProof *proof=&p->source_integrity;
    R2CIPreparedCutVersion now={0};
    return proof->valid && proof->db==p->episodic && proof->queue==2 &&
        !memcmp(&proof->manifest,&p->manifest,sizeof(p->manifest)) &&
        sqlite3_txn_state(p->episodic,"main")==SQLITE_TXN_WRITE && !sqlite3_next_stmt(p->episodic,NULL) &&
        !r2_ci_prepared_cut_version_tx(p->episodic,&now) &&
        r2_ci_prepared_cut_version_equal(&proof->version,&now);
}
static inline int r2_ci_prepared_aux_connections(const R2CIPreparedConnections *p)
{
    if(!p || !p->opened || !r2_ci_prepared_manifest_valid(&p->manifest)) return 0;
    sqlite3 *db[]={p->episodic,p->knowledge,p->work,p->queue};
    for(size_t i=0;i<4;i++) {
        if(!db[i] || !sqlite3_get_autocommit(db[i]) || sqlite3_next_stmt(db[i],NULL)) return 0;
        for(size_t j=0;j<i;j++) if(db[i]==db[j]) return 0;
    }
    return 1;
}
/* Pin authoritative journal/receipt state before opening the independent
 * auxiliary snapshots. Only read operations; pending projection is
 * legal for binding but still blocks all knowledge-dependent consumers. */
static inline int r2_ci_prepared_aux_binding(R2CIPreparedConnections *p,const size_t quota[5],R2CIPreparedAuxBinding *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedAuxBinding){0};R2CIPreparedAuxBinding v={0};
    if(!quota || !r2_ci_prepared_aux_connections(p) || sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int work_attempted=0,queue_attempted=0,work_bound=0,queue_bound=0;
    if(!r2_ci_prepared_aux_source_tx(p->episodic,&p->manifest)) {
        work_attempted=1;
        int rc=sqlite3_exec(p->work,"BEGIN;",NULL,NULL,NULL);
        if(r2_ci_prepared_aux_reservation_blocked(p->work,rc)) work_attempted=0;
        if(rc==SQLITE_OK &&
            !r2_ci_prepared_workspace_binding_proof_tx(p->work,p->episodic,&p->manifest,quota,&p->work_integrity,&v)) {
            work_bound=1;queue_attempted=1;
            rc=sqlite3_exec(p->queue,"BEGIN;",NULL,NULL,NULL);
            if(r2_ci_prepared_aux_reservation_blocked(p->queue,rc)) queue_attempted=0;
            if(rc==SQLITE_OK && !r2_ci_prepared_queue_binding_proof_tx(p->queue,&p->manifest,&p->queue_integrity))
                queue_bound=1;
        }
    }
    int a=r2_ci_prepared_rollback_owned(p->queue),b=r2_ci_prepared_rollback_owned(p->work),c=r2_ci_prepared_rollback_owned(p->episodic);
    /* A source refusal never visited either independent role. A later
       queue refusal does not undo an already authenticated workspace
       snapshot. Release uncertainty still invalidates both. */
    if(a || b || c || (work_attempted && !work_bound)) p->work_integrity=(R2CIPreparedAuxIntegrityProof){0};
    if(a || b || c || (queue_attempted && !queue_bound)) p->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};
    if(!work_bound || !queue_bound || a || b || c) return -1;
    *out=v;return 0;
}
/* Read one exact consolidation job and its original authoritative receipt.
 * An ACKED row without that exact episode is an incompatible restore.
 * A claimed job with a receipt is normal after a denied independent ACK.
 * No live native read, inference, claim or queue mutation occurs here. */
static inline int r2_ci_prepared_job_snapshot(R2CIPreparedConnections *p,int64_t id,R2CIJob *out,int64_t *receipt)
{
    if(!out || !receipt) return -1;
    *out=(R2CIJob){0};*receipt=0;R2CIJob v={0};int64_t episode=0;int n=-1;
    if(id<=0 || !r2_ci_prepared_aux_connections(p) || sqlite3_exec(p->episodic,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int queue_attempted=0;
    if(!r2_ci_prepared_aux_source_tx(p->episodic,&p->manifest)) {
        queue_attempted=1;
        int rc=sqlite3_exec(p->queue,"BEGIN;",NULL,NULL,NULL);
        if(r2_ci_prepared_aux_reservation_blocked(p->queue,rc)) queue_attempted=0;
        if(rc==SQLITE_OK && !r2_ci_prepared_queue_binding_proof_tx(p->queue,&p->manifest,&p->queue_integrity)) {
            n=r2_ci_job_read_using_tx(p->queue,id,r2_ci_queue_legacy_identity,NULL,&v);
            if(n==1) {
                int r=r2_ci_receipt_tx(p->episodic,&v.input,&episode);
                if(r<0 || (v.state==R2_CI_JOB_ACKED && (r!=1 || episode!=v.episode))) n=-1;
            }
        }
    }
    int a=r2_ci_prepared_rollback_owned(p->queue),b=r2_ci_prepared_rollback_owned(p->episodic);
    if(a || b || (queue_attempted && n<0)) p->queue_integrity=(R2CIPreparedAuxIntegrityProof){0};
    if(a || b || n<0) return -1;
    if(n==1) {*out=v;*receipt=episode;}
    return n;
}
/* Explicit semantic-ready opener, still NOT a complete scheduler. Do not
 * enable production dispatch until the remaining role-aware lanes exist. */
static inline int r2_ci_prepared_connections_open_semantic_native(R2CIPreparedConnections *p,
    const char *const paths[4],int native,const char *manifest_path,const size_t quota[5],R2CIPreparedAuxBinding *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedAuxBinding){0};
    if(r2_ci_prepared_connections_open_native(p,paths,native,manifest_path,quota)) return -1;
    if(!r2_ci_prepared_aux_binding(p,quota,out)) return 0;
    (void)r2_ci_prepared_connections_close(p);return -1;
}
#endif
