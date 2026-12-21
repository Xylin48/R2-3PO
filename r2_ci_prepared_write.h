#ifndef R2_CI_PREPARED_WRITE_H
#define R2_CI_PREPARED_WRITE_H
#include "r2_ci_prepared_cut.h"

/* A synchronous, trusted callback receives only the knowledge connection.
 * No native/model I/O, connection configuration, transaction control or
 * retained statements are allowed. Connections are exclusively owned,
 * with no preinstalled authorizers or concurrent users. */
typedef int (*R2CIPreparedKnowledgeWrite)(sqlite3 *,void *);
/* A known retry before publication. The transaction must still roll
 * back. Only independent unchanged-snapshot checks can retain a proof. */
enum {R2_CI_PREPARED_WRITE_CALLBACK_RETRY=2};
typedef enum {
    R2_CI_PREPARED_WRITE_FAILED=-1,
    R2_CI_PREPARED_WRITE_CLEANUP_FAILED=-2,
    R2_CI_PREPARED_WRITE_COMMITTED=0,
    R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED=1
} R2CIPreparedWriteResult;
typedef struct {char **names;size_t count;int denied;} R2CIPreparedWriteGuard;

static inline int r2_ci_prepared_protected(const char *name)
{
    if(!name || !sqlite3_strnicmp(name,"sqlite_",7) ||
        !sqlite3_strnicmp(name,"r2_ci_projection_",17) ||
        !sqlite3_stricmp(name,"r2_ci_split_role_v1")) return 1;
    for(size_t i=0;i<3;i++) if(!sqlite3_stricmp(name,r2_ci_prepared_tables[i])) return 1;
    return 0;
}
static inline void r2_ci_prepared_write_guard_free(R2CIPreparedWriteGuard *g)
{
    for(size_t i=0;i<g->count;i++) sqlite3_free(g->names[i]);
    sqlite3_free(g->names);*g=(R2CIPreparedWriteGuard){0};
}
static inline int r2_ci_prepared_write_guard_load(sqlite3 *db,R2CIPreparedWriteGuard *g)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"SELECT name FROM main.sqlite_schema WHERE type='table';",-1,&st,NULL),ok=1;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        const char *p=(const char *)sqlite3_column_text(st,0);
        if(!p || sqlite3_column_type(st,0)!=SQLITE_TEXT) {ok=0;break;}
        if(r2_ci_prepared_protected(p)) continue;
        if(g->count>=SIZE_MAX/sizeof(*g->names)-1) {ok=0;break;}
        char **next=sqlite3_realloc64(g->names,(g->count+1)*sizeof(*g->names));
        if(!next) {ok=0;break;}
        g->names=next;
        char *name=sqlite3_mprintf("%s",p);if(!name) {ok=0;break;}
        g->names[g->count++]=name;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok || rc!=SQLITE_DONE) {
        r2_ci_prepared_write_guard_free(g);return -1;
    }
    return 0;
}
/* Read-only identity checks used by existing role-bound semantic callbacks.
 * A non-null argument is a setter or parameterized PRAGMA, never allowed. */
static inline int r2_ci_prepared_identity_pragma(const char *first,const char *second)
{
    return first && !second && (!sqlite3_stricmp(first,"application_id") ||
        !sqlite3_stricmp(first,"user_version") || !sqlite3_stricmp(first,"foreign_keys") ||
        !sqlite3_stricmp(first,"recursive_triggers") || !sqlite3_stricmp(first,"database_list"));
}
typedef struct {int denied;} R2CIPreparedReadGuard;
static inline int r2_ci_prepared_read_authorize(void *context,int action,
    const char *first,const char *second,const char *schema,const char *program)
{
    (void)schema;(void)program;
    R2CIPreparedReadGuard *g=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE ||
        (action==SQLITE_PRAGMA && (r2_ci_prepared_identity_pragma(first,second) ||
          (first && !second && !sqlite3_stricmp(first,"schema_version"))))) return SQLITE_OK;
    g->denied=1;return SQLITE_DENY;
}
static inline int r2_ci_prepared_knowledge_authorize(void *context,int action,
    const char *first,const char *second,const char *schema,const char *program)
{
    (void)program;
    R2CIPreparedWriteGuard *g=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE)
        return SQLITE_OK;
    if(action==SQLITE_PRAGMA && r2_ci_prepared_identity_pragma(first,second)) return SQLITE_OK;
    if((action==SQLITE_INSERT || action==SQLITE_UPDATE || action==SQLITE_DELETE) &&
        schema && !strcmp(schema,"main") && first && !r2_ci_prepared_protected(first))
        for(size_t i=0;i<g->count;i++) if(!sqlite3_stricmp(first,g->names[i])) return SQLITE_OK;
    /* A callback must not be able to swallow an authorizer refusal and
       commit a different, partially successful outcome. */
    g->denied=1;return SQLITE_DENY;
}
static inline int r2_ci_prepared_fk_clean(sqlite3 *db)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"PRAGMA main.foreign_key_check;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
}
/* This only preserves a previously authenticated FK-clean starting
 * snapshot through guarded DML. It is not a standalone integrity scan.
 * The owner must forbid changes to enforcement/configuration. */
static inline int r2_ci_prepared_fk_resolved_tx(sqlite3 *db)
{
#ifdef SQLITE_DBSTATUS_DEFERRED_FKS
    int pending=0,high=0;
    return db && sqlite3_txn_state(db,"main")==SQLITE_TXN_WRITE &&
        r2_ci_prepared_scalar(db,"PRAGMA foreign_keys;",1) &&
        sqlite3_db_status(db,SQLITE_DBSTATUS_DEFERRED_FKS,&pending,&high,0)==SQLITE_OK && !pending;
#else
    (void)db;return 0;
#endif
}
static inline int r2_ci_prepared_rollback_owned(sqlite3 *db)
{
    if(sqlite3_get_autocommit(db)) return 0;
    return sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(db)?0:-1;
}
/* Acquire source first, then target. Only the knowledge commit publishes
 * data; source is a read-only writer reservation released by rollback.
 * Failed/uncertain commit is never an ACK. Distinguish successful target
 * commit followed by failed source release, so callers cannot assume the
 * publication was undone. No queue or workspace receipt is advanced here. */
static inline R2CIPreparedWriteResult r2_ci_prepared_write_current_proof(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedKnowledgeWrite write,void *context)
{
    if(!source || !target || source==target || !m || !write ||
        !sqlite3_get_autocommit(source) || !sqlite3_get_autocommit(target) ||
        sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(target,NULL)) {
        r2_ci_prepared_cut_proof_clear(proof);return R2_CI_PREPARED_WRITE_FAILED;
    }
    sqlite3_int64 source_start=sqlite3_total_changes64(source),target_start=sqlite3_total_changes64(target);
    int reserved=sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reserved!=SQLITE_OK) {
        if(!r2_ci_prepared_reservation_blocked(source,target,reserved)) r2_ci_prepared_cut_proof_clear(proof);
        return R2_CI_PREPARED_WRITE_FAILED;
    }
    R2CIPreparedCursor before={0},source_after={0},target_after={0};
    R2CIPreparedWriteGuard g={0};R2CIPreparedReadGuard source_read={0};
    int installed=0,source_guard=0,committed=0,cleanup=0,unchanged_retry=0,blocked=0;
    reserved=sqlite3_exec(target,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reserved!=SQLITE_OK) {
        blocked=r2_ci_prepared_second_reservation_blocked(source,target,reserved,source_start,target_start);
        goto done;
    }
    if(r2_ci_prepared_current_proof_tx(source,target,m,proof,&before) || r2_ci_prepared_write_guard_load(target,&g)) goto done;
    /* A clean authenticated starting snapshot plus enabled SQLite FK
       enforcement preserves that invariant through the guarded write.
       Deferred constraints still have to pass the actual COMMIT. Without
       that starting proof, retain the complete target FK scan. */
    int fk_preserved=proof && proof->valid && proof->fk_checked;
    if(sqlite3_set_authorizer(source,r2_ci_prepared_read_authorize,&source_read)!=SQLITE_OK) goto done;
    source_guard=1;
    if(sqlite3_set_authorizer(target,r2_ci_prepared_knowledge_authorize,&g)!=SQLITE_OK) goto done;
    installed=1;
    sqlite3_int64 source_changes=sqlite3_total_changes64(source);
    int rc=write(target,context);
    if(sqlite3_set_authorizer(target,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    installed=0;
    if(sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) {cleanup=1;goto done;}
    source_guard=0;
    /* The source is still reserved and read-only. On the target, the
       catalogued authorizer forbids writes to all canonical tables,
       receipt/cursor tables and role identity, including trigger writes.
       Thus the authenticated canonical rows and receipt prefix remain
       unchanged in these same owned transactions. Retain independent
       role/cursor identity and FK checks without rescanning the prefix. */
    if(g.denied || source_read.denied ||
        sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(target,NULL) ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE ||
        sqlite3_txn_state(target,"main")!=SQLITE_TXN_WRITE ||
        sqlite3_total_changes64(source)!=source_changes) goto done;
    if(rc) {
        unchanged_retry=rc==R2_CI_PREPARED_WRITE_CALLBACK_RETRY &&
            /* Retaining an unchanged canonical proof does not create
               an FK-clean witness. A cold proof keeps fk_checked=0,
               so later operations requiring FKs still validate them. */
            r2_ci_prepared_cut_proof_hit_tx(source,target,m,proof,0,NULL);
        goto done;
    }
    if(r2_ci_prepared_role_identity_tx(source,m,R2_CI_PREPARED_EPISODIC,&source_after) ||
        r2_ci_prepared_role_identity_tx(target,m,R2_CI_PREPARED_KNOWLEDGE,&target_after) ||
        before.after!=source_after.after || memcmp(before.digest,source_after.digest,32) ||
        before.after!=target_after.after || memcmp(before.digest,target_after.digest,32) ||
        (!fk_preserved && !r2_ci_prepared_fk_clean(target))) goto done;
    /* The trusted callback could change only semantic tables. Its
       successful FK check and exact role/cursor readback preserve the
       previous canonical proof. Capture the new target SQL counter
       and the OLD external data-version in the owned write snapshot.
       After commit, update only the pager counter: a separate writer
       between commit and the next snapshot must change data_version
       and invalidate reuse. Do not certify an unguarded mutation. */
    R2CIPreparedCutVersion changed={0};
    int reusable=proof && proof->valid &&
        !r2_ci_prepared_cut_version_tx(target,&changed) &&
        changed.external==proof->version[1].external && changed.schema==proof->version[1].schema;
    if(sqlite3_exec(target,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(target)) {
        committed=1;
#ifdef SQLITE_FCNTL_DATA_VERSION
        if(reusable && sqlite3_total_changes64(target)==changed.changes &&
            sqlite3_file_control(target,"main",SQLITE_FCNTL_DATA_VERSION,&changed.pager)==SQLITE_OK)
            proof->version[1]=changed;
        else r2_ci_prepared_cut_proof_clear(proof);
#else
        (void)reusable;r2_ci_prepared_cut_proof_clear(proof);
#endif
    }
done:
    if(installed && sqlite3_set_authorizer(target,NULL,NULL)!=SQLITE_OK) cleanup=1;
    if(source_guard && sqlite3_set_authorizer(source,NULL,NULL)!=SQLITE_OK) cleanup=1;
    r2_ci_prepared_write_guard_free(&g);
    if(r2_ci_prepared_rollback_owned(target)) cleanup=1;
    if(r2_ci_prepared_rollback_owned(source)) cleanup=1;
    if(cleanup || (!committed && !blocked && (!unchanged_retry || r2_ci_prepared_cut_release_versions(proof))))
        r2_ci_prepared_cut_proof_clear(proof);
    if(committed) return cleanup?R2_CI_PREPARED_WRITE_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_WRITE_COMMITTED;
    return cleanup?R2_CI_PREPARED_WRITE_CLEANUP_FAILED:R2_CI_PREPARED_WRITE_FAILED;
}
static inline R2CIPreparedWriteResult r2_ci_prepared_write_current(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedKnowledgeWrite write,void *context)
{return r2_ci_prepared_write_current_proof(source,target,m,NULL,write,context);}
#endif
