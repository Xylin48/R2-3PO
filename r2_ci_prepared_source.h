#ifndef R2_CI_PREPARED_SOURCE_H
#define R2_CI_PREPARED_SOURCE_H
#include "r2_ci_prepared_delivery.h"

/* Grouped canonical mutations on a current prepared cut. Native evidence
 * must be resolved before entering this writer. A trusted synchronous
 * callback can use the original source _tx functions on writer->db, but
 * cannot own transactions, change connection state, or fabricate capture
 * events. All reference REPLACE statements must use the typed helper. */
typedef struct {sqlite3 *db;int64_t first;int span_write,turn_write,scan_write,denied;} R2CIPreparedSourceWriter;
typedef int (*R2CIPreparedSourceWrite)(R2CIPreparedSourceWriter *,void *);
typedef enum {
    R2_CI_PREPARED_SOURCE_CLEANUP_FAILED=-2,
    R2_CI_PREPARED_SOURCE_FAILED=-1,
    R2_CI_PREPARED_SOURCE_NO_GROUP=0,
    R2_CI_PREPARED_SOURCE_COMMITTED=1,
    R2_CI_PREPARED_SOURCE_COMMITTED_RELEASE_FAILED=2
} R2CIPreparedSourceResult;
static inline int r2_ci_prepared_capture_program(const char *program)
{
    if(!program) return 0;
    static const char *const actions[]={"insert","update","delete"};
    for(size_t i=0;i<3;i++) for(size_t j=0;j<3;j++) {
        char name[96];int n=snprintf(name,sizeof(name),"r2_ci_projection_%s_%s_v1",r2_ci_prepared_tables[i],actions[j]);
        if(n>0 && (size_t)n<sizeof(name) && !strcmp(program,name)) return 1;
    }
    return 0;
}
static inline int r2_ci_prepared_source_authorize(void *context,int action,const char *first,
    const char *second,const char *schema,const char *program)
{
    R2CIPreparedSourceWriter *w=context;
    if(action==SQLITE_READ || action==SQLITE_SELECT || action==SQLITE_FUNCTION || action==SQLITE_RECURSIVE) return SQLITE_OK;
    if(action==SQLITE_PRAGMA && (r2_ci_prepared_identity_pragma(first,second) ||
        (w->scan_write==1 && first && second && schema && !program && !strcmp(schema,"main") &&
         !sqlite3_stricmp(first,"table_info") && !sqlite3_stricmp(second,"ci_turn_scan_gap")))) return SQLITE_OK;
    if((action==SQLITE_INSERT || action==SQLITE_UPDATE || action==SQLITE_DELETE) && schema && !strcmp(schema,"main") && first) {
        /* Typed local scan admission/checkpoints retain the original
           episodic cursor; no mirror mutation or feed reset is authorized. */
        if(w->scan_write) {
            if(!program) {
                if((w->scan_write==1 || w->scan_write==2) && action==SQLITE_INSERT &&
                    (!sqlite3_stricmp(first,"ci_turn_scan") || !sqlite3_stricmp(first,"ci_turn_scan_queue"))) return SQLITE_OK;
                if(w->scan_write==1 && ((action==SQLITE_INSERT && !sqlite3_stricmp(first,"ci_turn_scan_gap")) ||
                    (action==SQLITE_UPDATE && second && !sqlite3_stricmp(first,"ci_turn_scan") &&
                     (!sqlite3_stricmp(second,"after_id") || !sqlite3_stricmp(second,"done"))))) return SQLITE_OK;
                if(w->scan_write==2 && !sqlite3_stricmp(first,"ci_turn_feed") &&
                    (action==SQLITE_INSERT || (action==SQLITE_UPDATE && second && !sqlite3_stricmp(second,"scan_id")))) return SQLITE_OK;
                if(w->scan_write==3 && !sqlite3_stricmp(first,"ci_turn_gap_progress") &&
                    (action==SQLITE_INSERT || (action==SQLITE_UPDATE && second &&
                     (!sqlite3_stricmp(second,"scan_id") || !sqlite3_stricmp(second,"native_id") ||
                      !sqlite3_stricmp(second,"through_scan") || !sqlite3_stricmp(second,"through_native"))))) return SQLITE_OK;
                if(w->scan_write==4 && action==SQLITE_UPDATE && second && !sqlite3_stricmp(first,"ci_turn_scan_gap") &&
                    !sqlite3_stricmp(second,"repaired_job")) return SQLITE_OK;
            }
            w->denied=1;return SQLITE_DENY;
        }
        for(size_t i=0;i<3;i++) if(!sqlite3_stricmp(first,r2_ci_prepared_tables[i])) return SQLITE_OK;
        if(action==SQLITE_INSERT && !strcmp(first,"r2_ci_projection_event_v1") && r2_ci_prepared_capture_program(program)) return SQLITE_OK;
        if(action==SQLITE_INSERT && !strcmp(first,"r2_ci_projection_ref_replace_v1") && w->span_write && !program) return SQLITE_OK;
        /* Typed turn publication writes only authoritative episode data.
           The canonical ref is still captured and previewed normally. */
        if(w->turn_write && !program && ((action==SQLITE_INSERT &&
            (!sqlite3_stricmp(first,"ci_episode") || !sqlite3_stricmp(first,"ci_member") || !sqlite3_stricmp(first,"ci_turn_receipt"))) ||
            (action==SQLITE_UPDATE && second && !sqlite3_stricmp(first,"ci_episode") && !sqlite3_stricmp(second,"revision")))) return SQLITE_OK;
        /* Local source trigger side effects are part of the sealed catalog.
           They may not mutate lineage, capture metadata, or internal tables. */
        if(program && !sqlite3_strnicmp(first,"ci_",3) && !r2_ci_prepared_protected(first) &&
            sqlite3_stricmp(first,"ci_runtime_set_v1") && sqlite3_stricmp(first,"ci_consolidation_meta") &&
            sqlite3_stricmp(first,"ci_change_meta")) return SQLITE_OK;
    }
    w->denied=1;return SQLITE_DENY;
}
static inline int r2_ci_prepared_open_group_tx(sqlite3 *db,int64_t first)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"SELECT id,first FROM main.r2_ci_projection_open_group_v1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW && r2_ci_prepared_int(st,0,1) && r2_ci_prepared_int(st,1,first) && sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok;
}
/* Capture the original REPLACE statement's contiguous reference events.
 * The span is recorded in the same open source group; failure poisons the
 * callback even if it ignores the helper's return code. */
static inline int r2_ci_prepared_source_replace_tx(R2CIPreparedSourceWriter *w,const R2CIPreparedRow *row)
{
    if(!w) return -1;
    sqlite3 *db=w->db;int64_t before=0,after=0;
    if(!db || !row || row->entity!=0 || w->span_write || w->denied ||
        sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE || !r2_ci_prepared_open_group_tx(db,w->first) ||
        r2_ci_prepared_event_head_tx(db,&before) || before==INT64_MAX || before<w->first-1) goto fail;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"INSERT OR REPLACE INTO main.ci_ref(id,generation,owner,native_id) VALUES(?,?,?,?);",-1,&st,NULL);
    if(rc==SQLITE_OK && r2_ci_prepared_bind_row(st,1,row,0)) rc=SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok || r2_ci_prepared_event_head_tx(db,&after) ||
        after<=before || after-before>3 || r2_ci_prepared_replace_members(db,before+1,after)) goto fail;
    st=NULL;w->span_write=1;
    rc=sqlite3_prepare_v2(db,"INSERT INTO main.r2_ci_projection_ref_replace_v1(first,last) VALUES(?,?);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,before+1);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,after);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=rc==SQLITE_DONE && sqlite3_changes(db)==1;
    rc=sqlite3_finalize(st);w->span_write=0;
    if(rc!=SQLITE_OK || !ok) goto fail;
    return 0;
fail:
    w->denied=1;return -1;
}
/* The caller owns the source write transaction and must roll back on -1.
 * This routine publishes no transaction and performs no native I/O. */
static inline int r2_ci_prepared_stage_group_tx(sqlite3 *db,const R2CIPreparedManifest *m,
    R2CIPreparedSourceWrite write,void *context,R2CIPreparedGroup *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedGroup){0};
    R2CIPreparedCursor cursor={0},verify={0};int64_t head=0,last=0;
    if(!db || !m || !write || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE || sqlite3_next_stmt(db,NULL) ||
        r2_ci_prepared_source_cursor_tx(db,m,&cursor,&head) || cursor.after!=head || head==INT64_MAX) return -1;
    int64_t first=head+1;sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"INSERT INTO main.r2_ci_projection_open_group_v1(id,first) VALUES(1,?);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,first);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok || !r2_ci_prepared_open_group_tx(db,first)) return -1;
    R2CIPreparedSourceWriter w={.db=db,.first=first};
    if(sqlite3_set_authorizer(db,r2_ci_prepared_source_authorize,&w)!=SQLITE_OK) return -1;
    rc=write(&w,context);
    if(sqlite3_set_authorizer(db,NULL,NULL)!=SQLITE_OK || rc || w.denied || w.span_write || w.turn_write || w.scan_write || sqlite3_next_stmt(db,NULL) ||
        sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE || !r2_ci_prepared_open_group_tx(db,first) ||
        r2_ci_prepared_event_head_tx(db,&last) || last<head) return -1;
    R2CIPreparedGroup group={0};
    if(last>head) {
        group.first=first;group.last=last;
        if(r2_ci_prepared_group_hash_tx(db,m,first,last,group.digest)) return -1;
        st=NULL;rc=sqlite3_prepare_v2(db,"INSERT INTO main.r2_ci_projection_group_v1(first,last,digest) VALUES(?,?,?);",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,first);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,last);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,group.digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=rc==SQLITE_DONE && sqlite3_changes(db)==1;
        if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    }
    if(sqlite3_exec(db,"DELETE FROM main.r2_ci_projection_open_group_v1 WHERE id=1;",NULL,NULL,NULL)!=SQLITE_OK ||
        sqlite3_changes(db)!=1 || r2_ci_prepared_role_identity_tx(db,m,R2_CI_PREPARED_EPISODIC,&verify) ||
        !r2_ci_prepared_cursor_equal(&cursor,&verify)) return -1;
    R2CIPreparedGroup readback={0};rc=r2_ci_prepared_group_next_tx(db,m,head,&readback);
    if(last==head) return rc==0?0:-1;
    if(rc!=1 || readback.first!=first || readback.last!=last || memcmp(readback.digest,group.digest,32)) return -1;
    *out=group;return 1;
}
/* Source writer first; target writer is only a rollback-only constraint
 * preview held through source commit. Publication/ACK remains independent.
 * Comparing all canonical rows also rejects uncaptured source mutations. */
static inline R2CIPreparedSourceResult r2_ci_prepared_write_source_proof(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedSourceWrite write,void *context,R2CIPreparedGroup *out)
{
    if(!out) return R2_CI_PREPARED_SOURCE_FAILED;
    *out=(R2CIPreparedGroup){0};
    if(!m || !write || !r2_ci_prepared_delivery_connections(source,target) ||
        sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_SOURCE_FAILED;
    R2CIPreparedCursor cut={0},verified={0};R2CIPreparedGroup group={0};int committed=0,reusable=0;
    R2CIPreparedCutProof next={0};
    R2CIPreparedSourceResult status=R2_CI_PREPARED_SOURCE_FAILED;
    if(sqlite3_exec(target,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK || r2_ci_prepared_current_proof_tx(source,target,m,proof,&cut)) goto done;
    /* A retained clean starting target can be restored by rolling back
       the preview. Otherwise the original independent delivery checks
       are still necessary before publishing an owned pending proof. */
    reusable=proof && proof->valid && proof->fk_checked;
    if(reusable && r2_ci_prepared_prior_images_tx(source,target,m,&cut)) reusable=0;
    r2_ci_prepared_cut_proof_clear(proof);
    int rc=r2_ci_prepared_stage_group_tx(source,m,write,context,&group);
    if(rc<0) goto done;
    /* Authenticate the retained prefix against the still unmodified
       target before its rollback-only preview. Do not certify a source
       append solely from the new tail or the final row comparison. */
    if(reusable && (r2_ci_prepared_target_cursor_tx(source,target,m,&verified) ||
        !r2_ci_prepared_cursor_equal(&cut,&verified))) goto done;
    if((rc && r2_ci_prepared_group_images_tx(source,target,m,&group,1)) ||
        !r2_ci_prepared_fk_clean(source) || !r2_ci_prepared_fk_clean(target) || !r2_ci_prepared_same_rows_tx(source,target,m)) goto done;
    if(reusable && !r2_ci_prepared_cut_roles_snapshot_tx(source,target,m,&next) &&
        r2_ci_prepared_cursor_equal(&cut,&next.cursor) && r2_ci_prepared_cursor_equal(&cut,&next.target_cursor) &&
        (rc?group.first==cut.after+1 && group.last==next.head:next.head==cut.after)) {
        next.fk_checked=1;next.phase=rc?1:0;next.pending=group;
    } else r2_ci_prepared_cut_proof_clear(&next);
    if(sqlite3_exec(source,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(source)) {
        committed=1;status=rc?R2_CI_PREPARED_SOURCE_COMMITTED:R2_CI_PREPARED_SOURCE_NO_GROUP;
    }
done:
    {int a=r2_ci_prepared_rollback_owned(target),b=r2_ci_prepared_rollback_owned(source);
    if(a || b) status=committed?R2_CI_PREPARED_SOURCE_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_SOURCE_CLEANUP_FAILED;
    if(proof && committed && !a && !b && next.valid && !r2_ci_prepared_cut_release_versions(&next))
        *proof=next;
    else r2_ci_prepared_cut_proof_clear(proof);}
    if(committed) *out=group;
    return status;
}
static inline R2CIPreparedSourceResult r2_ci_prepared_write_source(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedSourceWrite write,void *context,R2CIPreparedGroup *out)
{return r2_ci_prepared_write_source_proof(source,target,m,NULL,write,context);}
#endif
