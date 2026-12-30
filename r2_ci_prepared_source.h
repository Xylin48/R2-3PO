#ifndef R2_CI_PREPARED_SOURCE_H
#define R2_CI_PREPARED_SOURCE_H
#include "r2_ci_prepared_delivery.h"

/* Grouped canonical mutations on a current prepared cut. Native evidence
 * must be resolved before entering this writer. A trusted synchronous
 * callback can use the original source _tx functions on writer->db, but
 * cannot own transactions, change connection state, or fabricate capture
 * events. All reference REPLACE statements must use the typed helper. */
/* Fixed-size evidence witness, not a second journal. Only the actual
 * typed owner/revision/reference operations may declare a scope. */
typedef struct {R2CIPreparedRow before,after;int has_before;} R2CIPreparedSourceDelta;
typedef struct {
    sqlite3 *db;int64_t first;
    const R2CIPreparedManifest *role_manifest;
    int role_guard_active,role_authenticated;
    int span_write,span_insert_authorized,turn_write,scan_write,denied,canonical_write;
    int witness_enabled,bounded,scope,unscoped;
    size_t delta_count;
    R2CIPreparedSourceDelta delta[3];
} R2CIPreparedSourceWriter;
/* Only the staging owner installs this short-lived role witness after
 * complete role authentication, an exact metadata-only open-group
 * insertion and the existing source authorizer. The callback cannot
 * change schema, connection flags or role/lineage metadata. Retain the
 * original independent full role validation after releasing the guard.
 * Uncertain initial metadata effects take the full predicate instead. */
static inline int r2_ci_prepared_source_writer_matches(const R2CIPreparedSourceWriter *w,
    const R2CIPreparedManifest *m)
{
    return w && m && w->role_manifest && w->role_guard_active &&
        !memcmp(w->role_manifest,m,sizeof(*m));
}
static inline int r2_ci_prepared_source_writer_bound_tx(sqlite3 *db,const void *context)
{
    const R2CIPreparedSourceWriter *w=context;
    if(!w || !db || db!=w->db || !w->role_manifest || !w->role_guard_active ||
        w->denied || sqlite3_get_autocommit(db) ||
        sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return 0;
    R2CIPreparedCursor cursor={0};
    return w->role_authenticated ||
        !r2_ci_prepared_role_identity_tx(db,w->role_manifest,R2_CI_PREPARED_EPISODIC,&cursor);
}
/* Disposable witness for this one guarded staging transaction.
 * It is not a persisted history certificate or a successful commit. */
typedef struct {int prefix_untouched,canonical_untouched,canonical_complete,rollback_retry,checked_span_width;} R2CIPreparedStageWitness;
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
/* A scoped UPSERT may write only the original non-key fields. An
 * indirect, delete, different table, or out-of-scope canonical write
 * remains subject to the original authorization but disqualifies the
 * bounded proof. The actual typed APIs each execute one statement. */
static inline int r2_ci_prepared_source_scope_action(int entity,int action,const char *column)
{
    if(action==SQLITE_INSERT) return 1;
    if(action!=SQLITE_UPDATE || !column || !entity) return 0;
    static const char *const owner[]={"observation","status","generation"};
    static const char *const revision[]={"observation","revision","status","known","digest"};
    const char *const *names=entity==1?owner:revision;
    size_t n=entity==1?sizeof(owner)/sizeof(*owner):sizeof(revision)/sizeof(*revision);
    for(size_t i=0;i<n;i++) if(!sqlite3_stricmp(column,names[i])) return 1;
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
        for(size_t i=0;i<3;i++) if(!sqlite3_stricmp(first,r2_ci_prepared_tables[i])) {
            w->canonical_write=1;
            if(program || w->scope!=(int)i+1 || !r2_ci_prepared_source_scope_action((int)i,action,second)) w->unscoped=1;
            return SQLITE_OK;
        }
        if(action==SQLITE_INSERT && !strcmp(first,"r2_ci_projection_event_v1") && r2_ci_prepared_capture_program(program)) return SQLITE_OK;
        if(action==SQLITE_INSERT && !strcmp(first,"r2_ci_projection_ref_replace_v1") && w->span_write && !program) {
            w->span_insert_authorized=1;return SQLITE_OK;
        }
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
/* The exact table definitions are those emitted by r2_ci_init,
 * r2_ci_registry_init and r2_ci_revision_init. This is recognition
 * only, not a new schema or migration. The normal full proof still
 * supports other sealed layouts. The known definitions have no
 * canonical FK actions or implicit ON CONFLICT REPLACE policy. */
static inline int r2_ci_prepared_canonical_schema_exact_tx(sqlite3 *db)
{
    static const char *const sql[]={
        "CREATE TABLE ci_ref(id INTEGER PRIMARY KEY AUTOINCREMENT,generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "owner INTEGER NOT NULL CHECK(owner BETWEEN 1 AND 6),native_id INTEGER NOT NULL CHECK(native_id>0),UNIQUE(generation,owner,native_id))",
        "CREATE TABLE ci_owner_probe(owner INTEGER PRIMARY KEY CHECK(owner BETWEEN 1 AND 7),"
        "observation INTEGER NOT NULL CHECK(observation>0),status INTEGER NOT NULL CHECK(status IN(1,3,5,6)),"
        "generation BLOB CHECK(generation IS NULL OR (typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16))),"
        "CHECK(status<>1 OR generation IS NOT NULL))",
        "CREATE TABLE ci_source_revision(generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "owner INTEGER NOT NULL CHECK(owner BETWEEN 1 AND 7),native_id INTEGER NOT NULL CHECK(native_id>0),"
        "observation INTEGER NOT NULL CHECK(observation>0),revision INTEGER NOT NULL CHECK(revision>=0 AND revision<=observation),"
        "status INTEGER NOT NULL CHECK(status BETWEEN 1 AND 6),known INTEGER NOT NULL CHECK(known IN(0,1,2)),"
        "format INTEGER NOT NULL CHECK(format=1),digest BLOB,"
        "CHECK((known=0 AND revision=0) OR (known<>0 AND revision>0)),"
        "CHECK((known=1 AND typeof(digest)='blob' AND length(digest)=32) OR (known<>1 AND digest IS NULL)),"
        "CHECK((status<>1 OR known=1) AND (status<>2 OR known=2)),PRIMARY KEY(generation,owner,native_id))"
    };
    sqlite3_stmt *st=NULL;
    int ok=sqlite3_prepare_v2(db,"SELECT sql FROM main.sqlite_schema WHERE type='table' AND name=?;",-1,&st,NULL)==SQLITE_OK;
    for(size_t i=0;ok && i<sizeof(sql)/sizeof(sql[0]);i++) {
        int rc=sqlite3_bind_text(st,1,r2_ci_prepared_tables[i],-1,SQLITE_STATIC);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=rc==SQLITE_ROW && r2_ci_prepared_text(st,0,sql[i]) && sqlite3_step(st)==SQLITE_DONE;
        if(sqlite3_reset(st)!=SQLITE_OK) ok=0;
    }
    return sqlite3_finalize(st)==SQLITE_OK && ok;
}
static inline void r2_ci_prepared_source_witness_begin(R2CIPreparedSourceWriter *w)
{
    if(w->witness_enabled && !w->canonical_write && !w->scope && !w->delta_count &&
        r2_ci_prepared_canonical_schema_exact_tx(w->db)) w->bounded=1;
}
/* known_absent is only for the reference allocator after its original
 * natural-key absence check. Its exact AUTOINCREMENT table and ordinary
 * INSERT cannot silently replace an existing ID or natural key. */
static inline void r2_ci_prepared_source_witness_before(R2CIPreparedSourceWriter *w,
    const R2CIPreparedRow *key,int known_absent,R2CIPreparedSourceDelta *d)
{
    *d=(R2CIPreparedSourceDelta){0};
    if(!w->bounded) return;
    if(w->scope || key->entity<0 || key->entity>2 || (known_absent && key->entity!=0)) {w->bounded=0;return;}
    int found=known_absent?0:r2_ci_prepared_read_row(w->db,key,&d->before);
    if(found<0) {w->bounded=0;return;}
    d->has_before=found;w->scope=key->entity+1;
}
static inline void r2_ci_prepared_source_witness_after(R2CIPreparedSourceWriter *w,
    const R2CIPreparedRow *key,int changed,R2CIPreparedSourceDelta *d)
{
    int scope=w->scope;w->scope=0;
    if(!w->bounded) return;
    if(scope!=key->entity+1 || r2_ci_prepared_read_row(w->db,key,&d->after)!=1 ||
        (d->has_before && !r2_ci_prepared_rows_equal(&d->before,&d->after,1))) {w->bounded=0;return;}
    if(!changed) {
        if(!d->has_before || !r2_ci_prepared_rows_equal(&d->before,&d->after,0)) w->bounded=0;
        return;
    }
    if(w->delta_count>=sizeof(w->delta)/sizeof(*w->delta)) {w->bounded=0;return;}
    w->delta[w->delta_count++]=*d;
}
/* Do not infer capture completeness from trigger names or a tail count.
 * Compare every appended event with independently read old/new images
 * in the exact typed operation order. Any mismatch falls back. */
static inline int r2_ci_prepared_source_witness_matches(R2CIPreparedSourceWriter *w,const R2CIPreparedGroup *g)
{
    if(!w->bounded || w->unscoped || w->scope || !w->delta_count || g->first<=0 ||
        g->last<g->first || g->last-g->first+1!=(int64_t)w->delta_count) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(w->db,"SELECT sequence,entity,operation,before_row,after_row FROM main.r2_ci_projection_event_v1 WHERE sequence BETWEEN ? AND ? ORDER BY sequence;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,g->first);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,g->last);
    int ok=rc==SQLITE_OK;
    for(size_t i=0;ok && i<w->delta_count;i++) {
        const R2CIPreparedSourceDelta *d=&w->delta[i];
        R2CIPreparedRow old={0},row={0};int has_old=0,has_new=0;
        ok=sqlite3_step(st)==SQLITE_ROW && r2_ci_prepared_int(st,0,g->first+(int64_t)i) &&
            r2_ci_prepared_text(st,2,d->has_before?"update":"insert") &&
            !r2_ci_prepared_image_event(st,&old,&row,&has_old,&has_new) &&
            has_old==d->has_before && has_new &&
            (!has_old || r2_ci_prepared_rows_equal(&old,&d->before,0)) &&
            r2_ci_prepared_rows_equal(&row,&d->after,0);
    }
    if(ok) ok=sqlite3_step(st)==SQLITE_DONE;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return 0;
    st=NULL;rc=sqlite3_prepare_v2(w->db,"SELECT 1 FROM main.r2_ci_projection_ref_replace_v1 WHERE first BETWEEN ? AND ? LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,g->first);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,g->last);
    ok=rc==SQLITE_OK && sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok;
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
static inline int r2_ci_prepared_stage_meta_tx(sqlite3 *db,int operation,int64_t first,
    const R2CIPreparedGroup *group,int *metadata_only)
{
    if(!db || !metadata_only || operation<0 || operation>2 || (operation==1 && !group)) return -1;
    const char *sql=operation==0?
        "INSERT INTO main.r2_ci_projection_open_group_v1(id,first) VALUES(1,?);":
        operation==1?"INSERT INTO main.r2_ci_projection_group_v1(first,last,digest) VALUES(?,?,?);":
        "DELETE FROM main.r2_ci_projection_open_group_v1 WHERE id=1;";
    R2CIPreparedMetaTrace trace={.table=operation==1?"r2_ci_projection_group_v1":"r2_ci_projection_open_group_v1",
        .action=operation==2?SQLITE_DELETE:SQLITE_INSERT};
    sqlite3_int64 changes=sqlite3_total_changes64(db);
    if(sqlite3_set_authorizer(db,r2_ci_prepared_meta_trace,&trace)!=SQLITE_OK) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_OK && operation!=2) rc=sqlite3_bind_int64(st,1,first);
    if(rc==SQLITE_OK && operation==1) rc=sqlite3_bind_int64(st,2,group->last);
    if(rc==SQLITE_OK && operation==1) rc=sqlite3_bind_blob(st,3,group->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_DONE && sqlite3_changes(db)==1;
    int finalized=sqlite3_finalize(st),released=sqlite3_set_authorizer(db,NULL,NULL);
    if(finalized!=SQLITE_OK || released!=SQLITE_OK || !ok) return -1;
    *metadata_only=*metadata_only && !trace.uncertain && sqlite3_total_changes64(db)-changes==1;
    return 0;
}
/* The caller owns the source write transaction and must roll back on -1.
 * This routine publishes no transaction and performs no native I/O. */
static inline int r2_ci_prepared_stage_group_observed_tx(sqlite3 *db,const R2CIPreparedManifest *m,
    R2CIPreparedSourceWrite write,void *context,R2CIPreparedGroup *out,
    const R2CIPreparedCursor *authenticated,int checked_width,R2CIPreparedStageWitness *witness)
{
    if(witness) *witness=(R2CIPreparedStageWitness){0};
    if(!out) return -1;
    *out=(R2CIPreparedGroup){0};
    R2CIPreparedCursor cursor={0},verify={0};int64_t head=0,last=0;
    if(!db || !m || !write || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE || sqlite3_next_stmt(db,NULL)) return -1;
    if(authenticated) {
        /* The writer just authenticated this source and target in the
           same pinned transactions. Recheck the role and exact head
           before staging, without rehashing the previous group. */
        if(r2_ci_prepared_role_identity_tx(db,m,R2_CI_PREPARED_EPISODIC,&cursor) ||
            r2_ci_prepared_group_head_tx(db,&head) ||
            !r2_ci_prepared_cursor_equal(&cursor,authenticated)) return -1;
    } else if(r2_ci_prepared_source_cursor_tx(db,m,&cursor,&head)) return -1;
    if(cursor.after!=head || head==INT64_MAX) return -1;
    int64_t first=head+1;int metadata_only=1,rc=0;
    if(r2_ci_prepared_stage_meta_tx(db,0,first,NULL,&metadata_only) ||
        !r2_ci_prepared_open_group_tx(db,first)) return -1;
    R2CIPreparedSourceWriter w={.db=db,.first=first,.witness_enabled=witness!=NULL,
        .role_manifest=m,.role_authenticated=metadata_only};
    if(sqlite3_set_authorizer(db,r2_ci_prepared_source_authorize,&w)!=SQLITE_OK) return -1;
    w.role_guard_active=1;
    rc=write(&w,context);
    w.role_guard_active=0;
    if(sqlite3_set_authorizer(db,NULL,NULL)!=SQLITE_OK || w.denied || w.span_write || w.turn_write || w.scan_write || sqlite3_next_stmt(db,NULL) ||
        sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE || !r2_ci_prepared_open_group_tx(db,first)) return -1;
    if(rc) {
        if(witness && metadata_only && rc==R2_CI_PREPARED_WRITE_CALLBACK_RETRY)
            witness->rollback_retry=1;
        return -1;
    }
    if(r2_ci_prepared_event_head_tx(db,&last) || last<head) return -1;
    /* Metadata tracing excludes indirect writes from the staging
       statements. The source callback may change the span table only
       through the observed typed insert; that case retains full overlap. */
    checked_width=checked_width && metadata_only && !w.span_insert_authorized;
    R2CIPreparedGroup group={0};
    if(last>head) {
        group.first=first;group.last=last;
        int hash=checked_width?r2_ci_prepared_group_hash_span_tx(db,m,first,last,
            R2_CI_PREPARED_SPAN_CHECKED_WIDTH,group.digest):r2_ci_prepared_group_hash_tx(db,m,first,last,group.digest);
        if(hash) return -1;
        if(r2_ci_prepared_stage_meta_tx(db,1,first,&group,&metadata_only)) return -1;
    }
    if(r2_ci_prepared_stage_meta_tx(db,2,first,NULL,&metadata_only) ||
        r2_ci_prepared_role_identity_tx(db,m,R2_CI_PREPARED_EPISODIC,&verify) ||
        !r2_ci_prepared_cursor_equal(&cursor,&verify)) return -1;
    checked_width=checked_width && metadata_only;
    R2CIPreparedGroup readback={0};rc=r2_ci_prepared_group_next_span_tx(db,m,head,checked_width,&readback);
    if(last==head?rc!=0:
        rc!=1 || readback.first!=first || readback.last!=last || memcmp(readback.digest,group.digest,32)) return -1;
    /* The callback authorizer cannot update/delete old group metadata
       or insert new group rows. The three owner SQL statements above
       are direct INSERT/DELETE (not REPLACE) and their exact change
       counts and observed SQL exclude additional trigger/FK writes.
       Only the new group's verified metadata may have been appended. Canonical
       equality is unchanged only when no canonical write was even
       authorized during the guarded callback. */
    if(witness) {
        witness->prefix_untouched=metadata_only;
        witness->canonical_untouched=metadata_only && !w.canonical_write && last==head;
        witness->canonical_complete=metadata_only && last>head && r2_ci_prepared_source_witness_matches(&w,&group);
        witness->checked_span_width=checked_width;
    }
    *out=group;return last==head?0:1;
}
static inline int r2_ci_prepared_stage_group_tx(sqlite3 *db,const R2CIPreparedManifest *m,
    R2CIPreparedSourceWrite write,void *context,R2CIPreparedGroup *out)
{return r2_ci_prepared_stage_group_observed_tx(db,m,write,context,out,NULL,0,NULL);}
/* Source writer first; target writer is only a rollback-only constraint
 * preview held through source commit. Publication/ACK remains independent.
 * Comparing all canonical rows also rejects uncaptured source mutations. */
static inline R2CIPreparedSourceResult r2_ci_prepared_write_source_proof(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *proof,R2CIPreparedSourceWrite write,void *context,R2CIPreparedGroup *out)
{
    if(!out) return R2_CI_PREPARED_SOURCE_FAILED;
    *out=(R2CIPreparedGroup){0};
    if(!m || !write || !r2_ci_prepared_delivery_connections(source,target)) return R2_CI_PREPARED_SOURCE_FAILED;
    sqlite3_int64 source_start=sqlite3_total_changes64(source),target_start=sqlite3_total_changes64(target);
    if(sqlite3_exec(source,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_PREPARED_SOURCE_FAILED;
    R2CIPreparedCursor cut={0},verified={0};R2CIPreparedGroup group={0};int committed=0,reusable=0,rollback_retry=0;
    R2CIPreparedReadGuard target_guard={0};int target_guard_installed=0,guard_cleanup=0;
    R2CIPreparedStageWitness stage={0};R2CIPreparedCutProof start={0},next={0};
    R2CIPreparedProjectionTrace preview_trace={0};
    R2CIPreparedSourceResult status=R2_CI_PREPARED_SOURCE_FAILED;
    int blocked=0,reserved=sqlite3_exec(target,"BEGIN IMMEDIATE;",NULL,NULL,NULL);
    if(reserved!=SQLITE_OK) {
        blocked=r2_ci_prepared_second_reservation_blocked(source,target,reserved,source_start,target_start);
        goto done;
    }
    if(r2_ci_prepared_current_proof_tx(source,target,m,proof,&cut)) goto done;
    /* A retained clean starting target can be restored by rolling back
       the preview. Otherwise the original independent delivery checks
       are still necessary before publishing an owned pending proof. */
    reusable=proof && proof->valid && proof->fk_checked;
    if(reusable && !proof->tail_images_checked &&
        r2_ci_prepared_prior_images_tx(source,target,m,&cut,proof->checked_span_width)) reusable=0;
    if(reusable) {
        start=*proof;
        start.tail_images_checked=1;
    }
    r2_ci_prepared_cut_proof_clear(proof);
    if(sqlite3_set_authorizer(target,r2_ci_prepared_read_authorize,&target_guard)!=SQLITE_OK) goto done;
    target_guard_installed=1;
    sqlite3_int64 target_changes=sqlite3_total_changes64(target);
    int rc=r2_ci_prepared_stage_group_observed_tx(source,m,write,context,&group,
        reusable?&cut:NULL,start.checked_span_width,reusable?&stage:NULL);
    if(sqlite3_set_authorizer(target,NULL,NULL)!=SQLITE_OK) {guard_cleanup=1;goto done;}
    target_guard_installed=0;
    if(target_guard.denied || sqlite3_next_stmt(target,NULL) ||
        sqlite3_txn_state(target,"main")!=SQLITE_TXN_WRITE || sqlite3_total_changes64(target)!=target_changes) goto done;
    if(rc<0) {
        /* A stale CAS can follow a registry write and an open-group
         * insertion. These writes are still inside the original source
         * transaction. Only a clean rollback of both owned snapshots can
         * restore the original cut. SQLite's change counter includes
         * rolled-back writes, so retain its sampled value separately. */
        R2CIPreparedCutVersion spent={0},target_now={0};
        if(stage.rollback_retry && start.valid &&
            sqlite3_txn_state(source,"main")==SQLITE_TXN_WRITE && !sqlite3_next_stmt(source,NULL) &&
            !r2_ci_prepared_cut_version_tx(source,&spent) && !r2_ci_prepared_cut_version_tx(target,&target_now) &&
            spent.external==start.version[0].external && spent.schema==start.version[0].schema &&
            spent.changes>=start.version[0].changes &&
            r2_ci_prepared_cut_version_equal(&target_now,&start.version[1])) {
            next=start;next.version[0].changes=spent.changes;rollback_retry=1;
        }
        goto done;
    }
    /* The earlier authenticated prefix is still exact when the guarded
       source callback and direct metadata writes preserve it and the
       target was read-only during staging. Retain the independent full
       receipt walk when the stage cannot establish that witness. */
    if(reusable && !stage.prefix_untouched &&
        (r2_ci_prepared_target_cursor_tx(source,target,m,&verified) ||
         !r2_ci_prepared_cursor_equal(&cut,&verified))) goto done;
    int local_only=reusable && stage.canonical_untouched && !rc;
    /* Local-only writes cannot alter the already verified canonical
       rows or target FKs. Source FK enforcement remains on, and its
       real COMMIT must still satisfy any deferred local constraints.
       Canonical writes require either the exact typed mutation witness
       and verified preview or the original complete comparison. */
    int direct=0,preview_tracing=rc && reusable;
    if(preview_tracing) {
        if(sqlite3_set_authorizer(target,r2_ci_prepared_projection_trace,&preview_trace)!=SQLITE_OK) goto done;
        target_guard_installed=1;
    }
    /* Staging already read back the sealed group and authenticated its
       events and spans. Nothing has written to the source since then.
       Independent publication still authenticates the committed group. */
    int preview=rc?r2_ci_prepared_walk_authenticated_group_tx(source,target,m,group,1,&direct):0;
    if(target_guard_installed) {
        if(sqlite3_set_authorizer(target,NULL,NULL)!=SQLITE_OK) {guard_cleanup=1;goto done;}
        target_guard_installed=0;
    }
    int bounded=stage.canonical_complete && preview_tracing &&
        !preview_trace.uncertain && !preview_trace.canonical_indirect &&
        r2_ci_prepared_canonical_schema_exact_tx(target);
    /* Both starting roles were authenticated. All actual source
       canonical changes are independently matched to the appended
       events; typed target replay checked every before/final image.
       Local semantic trigger effects may be legal but cannot alter
       any other canonical row in the bounded case. The rollback-only
       preview must still satisfy all foreign keys before source commit. */
    if(preview || (!local_only &&
        ((!(bounded && r2_ci_prepared_fk_resolved_tx(source)) && !r2_ci_prepared_fk_clean(source)) ||
         (!(bounded && r2_ci_prepared_fk_resolved_tx(target)) && !r2_ci_prepared_fk_clean(target)) ||
         (!bounded && !r2_ci_prepared_same_rows_tx(source,target,m))))) goto done;
    if(reusable && !r2_ci_prepared_cut_roles_snapshot_tx(source,target,m,&next) &&
        r2_ci_prepared_cursor_equal(&cut,&next.cursor) && r2_ci_prepared_cursor_equal(&cut,&next.target_cursor) &&
        (rc?group.first==cut.after+1 && group.last==next.head:next.head==cut.after)) {
        next.fk_checked=1;next.phase=rc?1:0;next.pending=group;
        next.checked_span_width=stage.checked_span_width;
        next.tail_images_checked=local_only;
        next.direct_preview=preview_tracing && direct && !preview_trace.uncertain && !preview_trace.indirect;
        next.canonical_preview=bounded;
    } else r2_ci_prepared_cut_proof_clear(&next);
    if(sqlite3_exec(source,"COMMIT;",NULL,NULL,NULL)==SQLITE_OK && sqlite3_get_autocommit(source)) {
        committed=1;status=rc?R2_CI_PREPARED_SOURCE_COMMITTED:R2_CI_PREPARED_SOURCE_NO_GROUP;
    }
done:
    if(target_guard_installed && sqlite3_set_authorizer(target,NULL,NULL)!=SQLITE_OK) guard_cleanup=1;
    {int a=r2_ci_prepared_rollback_owned(target),b=r2_ci_prepared_rollback_owned(source);
    if(a || b || guard_cleanup) status=committed?R2_CI_PREPARED_SOURCE_COMMITTED_RELEASE_FAILED:R2_CI_PREPARED_SOURCE_CLEANUP_FAILED;
    if(proof && (committed || rollback_retry) && !a && !b && !guard_cleanup &&
        next.valid && !r2_ci_prepared_cut_release_versions(&next))
        *proof=next;
    else if(!blocked || a || b || guard_cleanup) r2_ci_prepared_cut_proof_clear(proof);}
    if(committed) *out=group;
    return status;
}
static inline R2CIPreparedSourceResult r2_ci_prepared_write_source(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedSourceWrite write,void *context,R2CIPreparedGroup *out)
{return r2_ci_prepared_write_source_proof(source,target,m,NULL,write,context,out);}
#endif
