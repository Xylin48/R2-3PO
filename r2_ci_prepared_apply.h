#ifndef R2_CI_PREPARED_APPLY_H
#define R2_CI_PREPARED_APPLY_H
#include "r2_ci_prepared_write.h"

/* Typed canonical rows. No text-to-SQL interpolation of row values. */
typedef struct {int type,n;int64_t number;unsigned char bytes[32];} R2CIPreparedCell;
typedef struct {int entity;R2CIPreparedCell cell[9];} R2CIPreparedRow;
typedef struct {R2CIPreparedRow row;int present;} R2CIPreparedImage;
typedef struct {R2CIPreparedImage *items;size_t count;} R2CIPreparedImages;
static const int r2_ci_prepared_width[]={4,4,9},r2_ci_prepared_key_width[]={1,1,3};
static const char *const r2_ci_prepared_select[]={
    "SELECT id,generation,owner,native_id FROM main.ci_ref WHERE id=?;",
    "SELECT owner,observation,status,generation FROM main.ci_owner_probe WHERE owner=?;",
    "SELECT generation,owner,native_id,observation,revision,status,known,format,digest FROM main.ci_source_revision WHERE generation=? AND owner=? AND native_id=?;"
};
static const char *const r2_ci_prepared_insert[]={
    "INSERT INTO main.ci_ref(id,generation,owner,native_id) VALUES(?,?,?,?);",
    "INSERT INTO main.ci_owner_probe(owner,observation,status,generation) VALUES(?,?,?,?);",
    "INSERT INTO main.ci_source_revision(generation,owner,native_id,observation,revision,status,known,format,digest) VALUES(?,?,?,?,?,?,?,?,?);"
};
static const char *const r2_ci_prepared_update[]={
    "UPDATE main.ci_ref SET id=?,generation=?,owner=?,native_id=? WHERE id=?;",
    "UPDATE main.ci_owner_probe SET owner=?,observation=?,status=?,generation=? WHERE owner=?;",
    "UPDATE main.ci_source_revision SET generation=?,owner=?,native_id=?,observation=?,revision=?,status=?,known=?,format=?,digest=? WHERE generation=? AND owner=? AND native_id=?;"
};
static const char *const r2_ci_prepared_delete[]={
    "DELETE FROM main.ci_ref WHERE id=?;", "DELETE FROM main.ci_owner_probe WHERE owner=?;",
    "DELETE FROM main.ci_source_revision WHERE generation=? AND owner=? AND native_id=?;"
};
static inline int r2_ci_prepared_cell_equal(const R2CIPreparedCell *a,const R2CIPreparedCell *b)
{
    if(a->type!=b->type) return 0;
    if(a->type==SQLITE_INTEGER) return a->number==b->number;
    if(a->type==SQLITE_BLOB) return a->n==b->n && !memcmp(a->bytes,b->bytes,(size_t)a->n);
    return a->type==SQLITE_NULL;
}
static inline int r2_ci_prepared_rows_equal(const R2CIPreparedRow *a,const R2CIPreparedRow *b,int key_only)
{
    if(a->entity!=b->entity || a->entity<0 || a->entity>2) return 0;
    int width=key_only?r2_ci_prepared_key_width[a->entity]:r2_ci_prepared_width[a->entity];
    for(int i=0;i<width;i++) if(!r2_ci_prepared_cell_equal(&a->cell[i],&b->cell[i])) return 0;
    return 1;
}
static inline int r2_ci_prepared_row_decode(const unsigned char *raw,int n,int entity,R2CIPreparedRow *out)
{
    if(entity<0 || entity>2 || !out || !r2_ci_prepared_row_valid(raw,n,entity)) return -1;
    struct json_tokener *tok=json_tokener_new();if(!tok) return -1;
    json_tokener_set_flags(tok,JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
    struct json_object *row=json_tokener_parse_ex(tok,(const char *)raw,n);
    int ok=json_tokener_get_error(tok)==json_tokener_success && row;
    R2CIPreparedRow value={.entity=entity};
    for(int i=0;ok && i<r2_ci_prepared_width[entity];i++) {
        struct json_object *v=r2_ci_prepared_cell(row,(size_t)i,"integer");R2CIPreparedCell *c=&value.cell[i];
        if(v) {c->type=SQLITE_INTEGER;c->number=json_object_get_int64(v);continue;}
        if(r2_ci_prepared_null_cell(row,(size_t)i)) {c->type=SQLITE_NULL;continue;}
        v=r2_ci_prepared_cell(row,(size_t)i,"blob");
        if(!v) {ok=0;break;}
        c->type=SQLITE_BLOB;c->n=json_object_get_string_len(v)/2;
        if(c->n<0 || c->n>32) {ok=0;break;}
        const char *p=json_object_get_string(v);
        for(int j=0;j<c->n;j++) {
            int a=p[j*2],b=p[j*2+1];
            c->bytes[j]=(unsigned char)(((a<='9'?a-'0':a-'A'+10)<<4)|(b<='9'?b-'0':b-'A'+10));
        }
    }
    if(row) json_object_put(row);
    json_tokener_free(tok);
    if(!ok) return -1;
    *out=value;return 0;
}
static inline int r2_ci_prepared_row_sql(sqlite3_stmt *st,int entity,R2CIPreparedRow *out)
{
    R2CIPreparedRow row={.entity=entity};
    if(entity<0 || entity>2 || sqlite3_column_count(st)!=r2_ci_prepared_width[entity]) return -1;
    for(int i=0;i<r2_ci_prepared_width[entity];i++) {
        R2CIPreparedCell *c=&row.cell[i];c->type=sqlite3_column_type(st,i);
        if(c->type==SQLITE_INTEGER) c->number=sqlite3_column_int64(st,i);
        else if(c->type==SQLITE_BLOB) {
            c->n=sqlite3_column_bytes(st,i);const void *p=sqlite3_column_blob(st,i);
            if(c->n<=0 || c->n>32 || !p) return -1;
            memcpy(c->bytes,p,(size_t)c->n);
        } else if(c->type!=SQLITE_NULL) return -1;
    }
    *out=row;return 0;
}
static inline int r2_ci_prepared_bind_row(sqlite3_stmt *st,int start,const R2CIPreparedRow *r,int key_only)
{
    int width=key_only?r2_ci_prepared_key_width[r->entity]:r2_ci_prepared_width[r->entity];
    for(int i=0;i<width;i++) {
        const R2CIPreparedCell *c=&r->cell[i];int rc=SQLITE_ERROR;
        if(c->type==SQLITE_INTEGER) rc=sqlite3_bind_int64(st,start+i,c->number);
        else if(c->type==SQLITE_BLOB) rc=sqlite3_bind_blob(st,start+i,c->bytes,c->n,SQLITE_TRANSIENT);
        else if(c->type==SQLITE_NULL) rc=sqlite3_bind_null(st,start+i);
        if(rc!=SQLITE_OK) return -1;
    }
    return 0;
}
static inline int r2_ci_prepared_read_row(sqlite3 *db,const R2CIPreparedRow *key,R2CIPreparedRow *out)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,r2_ci_prepared_select[key->entity],-1,&st,NULL);
    if(rc==SQLITE_OK && !r2_ci_prepared_bind_row(st,1,key,1)) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
    int result=-1;
    if(rc==SQLITE_DONE) result=0;
    else if(rc==SQLITE_ROW && !r2_ci_prepared_row_sql(st,key->entity,out) && sqlite3_step(st)==SQLITE_DONE) result=1;
    return sqlite3_finalize(st)==SQLITE_OK?result:-1;
}
static inline int r2_ci_prepared_image_matches(sqlite3 *db,const R2CIPreparedRow *row,int present)
{
    R2CIPreparedRow found={0};int n=r2_ci_prepared_read_row(db,row,&found);
    return present?n==1 && r2_ci_prepared_rows_equal(row,&found,0):n==0;
}
static inline int r2_ci_prepared_change_row(sqlite3 *db,const R2CIPreparedRow *old,const R2CIPreparedRow *new_row)
{
    if((!old && !new_row) || (old && new_row && old->entity!=new_row->entity)) return -1;
    int entity=old?old->entity:new_row->entity;
    if(entity<0 || entity>2) return -1;
    if((old && !r2_ci_prepared_image_matches(db,old,1)) || (!old && !r2_ci_prepared_image_matches(db,new_row,0))) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,old?(new_row?r2_ci_prepared_update[entity]:r2_ci_prepared_delete[entity]):r2_ci_prepared_insert[entity],-1,&st,NULL);
    if(rc==SQLITE_OK && new_row && r2_ci_prepared_bind_row(st,1,new_row,0)) rc=SQLITE_ERROR;
    if(rc==SQLITE_OK && old && r2_ci_prepared_bind_row(st,new_row?r2_ci_prepared_width[entity]+1:1,old,1)) rc=SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok || (new_row && !r2_ci_prepared_image_matches(db,new_row,1)) ||
        (old && (!new_row || !r2_ci_prepared_rows_equal(old,new_row,1)) && !r2_ci_prepared_image_matches(db,old,0))) return -1;
    return 0;
}
/* A captured REPLACE is a single original-form SQL statement. Replaying
 * DELETE and INSERT separately can violate a retained FK and changes the
 * semantics of the original BEFORE INSERT trigger. */
static inline int r2_ci_prepared_replace_row(sqlite3 *db,const R2CIPreparedRow old[2],int count,const R2CIPreparedRow *row)
{
    if(!row || row->entity!=0 || count<0 || count>2 || (count && !old)) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"SELECT id,generation,owner,native_id FROM main.ci_ref WHERE id=? OR (generation=? AND owner=? AND native_id=?);",-1,&st,NULL);
    int seen=0,ok=1;
    if(rc==SQLITE_OK && r2_ci_prepared_bind_row(st,1,row,0)) rc=SQLITE_ERROR;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        R2CIPreparedRow found={0};int match=-1;
        if(r2_ci_prepared_row_sql(st,0,&found)) {ok=0;break;}
        for(int i=0;i<count;i++) if(!(seen&(1<<i)) && r2_ci_prepared_rows_equal(&found,&old[i],0)) match=i;
        if(match<0) {ok=0;break;}
        seen|=1<<match;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok || rc!=SQLITE_DONE || seen!=(1<<count)-1) return -1;
    st=NULL;rc=sqlite3_prepare_v2(db,"INSERT OR REPLACE INTO main.ci_ref(id,generation,owner,native_id) VALUES(?,?,?,?);",-1,&st,NULL);
    if(rc==SQLITE_OK && r2_ci_prepared_bind_row(st,1,row,0)) rc=SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok || !r2_ci_prepared_image_matches(db,row,1)) return -1;
    for(int i=0;i<count;i++) if(!r2_ci_prepared_rows_equal(&old[i],row,1) && !r2_ci_prepared_image_matches(db,&old[i],0)) return -1;
    return 0;
}
static inline int r2_ci_prepared_image_set(R2CIPreparedImages *set,const R2CIPreparedRow *row,int present)
{
    for(size_t i=0;i<set->count;i++) if(r2_ci_prepared_rows_equal(&set->items[i].row,row,1)) {
        set->items[i]=(R2CIPreparedImage){.row=*row,.present=present};return 0;
    }
    if(set->count>=SIZE_MAX/sizeof(*set->items)-1) return -1;
    R2CIPreparedImage *p=sqlite3_realloc64(set->items,(set->count+1)*sizeof(*set->items));if(!p) return -1;
    set->items=p;set->items[set->count++]=(R2CIPreparedImage){.row=*row,.present=present};return 0;
}
static inline int r2_ci_prepared_image_event(sqlite3_stmt *st,R2CIPreparedRow *old,R2CIPreparedRow *row,int *has_old,int *has_new)
{
    int entity=r2_ci_prepared_text(st,1,"ci_ref")?0:r2_ci_prepared_text(st,1,"ci_owner_probe")?1:
        r2_ci_prepared_text(st,1,"ci_source_revision")?2:-1;
    if(entity<0) return -1;
    *has_old=sqlite3_column_type(st,3)!=SQLITE_NULL;*has_new=sqlite3_column_type(st,4)!=SQLITE_NULL;
    if((*has_old && r2_ci_prepared_row_decode(sqlite3_column_text(st,3),sqlite3_column_bytes(st,3),entity,old)) ||
        (*has_new && r2_ci_prepared_row_decode(sqlite3_column_text(st,4),sqlite3_column_bytes(st,4),entity,row))) return -1;
    return 0;
}
static inline void r2_ci_prepared_mirror_gate(sqlite3_context *ctx,int n,sqlite3_value **argv)
{(void)n;(void)argv;sqlite3_result_int(ctx,1);}
/* Internal replay for a group authenticated under this still-owned source
 * write transaction. Apply failure requires rollback of the entire target
 * transaction, including a rollback-only preview. */
static inline int r2_ci_prepared_walk_authenticated_group_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedGroup group,int apply,int *direct_only)
{
    if(direct_only) *direct_only=0;
    if(!source || !target || source==target || group.first<=0 || group.last<group.first ||
        sqlite3_get_autocommit(target) || sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE ||
        (apply && sqlite3_txn_state(target,"main")!=SQLITE_TXN_WRITE)) return -1;
    R2CIPreparedCursor target_identity={0};
    if(r2_ci_prepared_role_identity_tx(target,m,R2_CI_PREPARED_KNOWLEDGE,&target_identity)) return -1;
    if(apply && sqlite3_create_function_v2(target,"r2_ci_apply_projection_v1",0,SQLITE_UTF8,NULL,r2_ci_prepared_mirror_gate,NULL,NULL,NULL)!=SQLITE_OK) return -1;
    /* Each typed mutation verifies one direct change. Count actual
       statements, not capture events: a typed REPLACE consumes its
       validated conflict-delete events in the one INSERT OR REPLACE. */
    sqlite3_int64 changes=sqlite3_total_changes64(target),writes=0;
    sqlite3_stmt *events=NULL,*spans=NULL;R2CIPreparedImages images={0};
    int rc=sqlite3_prepare_v2(source,"SELECT sequence,entity,operation,before_row,after_row FROM main.r2_ci_projection_event_v1 WHERE sequence BETWEEN ? AND ? ORDER BY sequence;",-1,&events,NULL);
    int ok=rc==SQLITE_OK && sqlite3_bind_int64(events,1,group.first)==SQLITE_OK && sqlite3_bind_int64(events,2,group.last)==SQLITE_OK;
    int sr=ok?sqlite3_prepare_v2(source,"SELECT first,last FROM main.r2_ci_projection_ref_replace_v1 WHERE first BETWEEN ? AND ? ORDER BY first;",-1,&spans,NULL):SQLITE_ERROR;
    ok=ok && sr==SQLITE_OK && sqlite3_bind_int64(spans,1,group.first)==SQLITE_OK && sqlite3_bind_int64(spans,2,group.last)==SQLITE_OK;
    if(ok) sr=sqlite3_step(spans);
    int64_t span_first=sr==SQLITE_ROW?sqlite3_column_int64(spans,0):0,span_last=sr==SQLITE_ROW?sqlite3_column_int64(spans,1):0;
    R2CIPreparedRow conflicts[2];int conflict_count=0;
    if(ok) while((rc=sqlite3_step(events))==SQLITE_ROW) {
        int64_t sequence=sqlite3_column_int64(events,0);R2CIPreparedRow old={0},row={0};int has_old=0,has_new=0;
        if(r2_ci_prepared_image_event(events,&old,&row,&has_old,&has_new) ||
            (has_old && r2_ci_prepared_image_set(&images,&old,0)) || (has_new && r2_ci_prepared_image_set(&images,&row,1))) {ok=0;break;}
        if(sr==SQLITE_ROW && sequence>=span_first && sequence<=span_last) {
            if(sequence<span_last) {
                if(!has_old || has_new || conflict_count==2) {ok=0;break;}
                conflicts[conflict_count++]=old;
            } else {
                if(has_old || !has_new || (apply && r2_ci_prepared_replace_row(target,conflicts,conflict_count,&row))) {ok=0;break;}
                if(apply) writes++;
                conflict_count=0;sr=sqlite3_step(spans);
                span_first=sr==SQLITE_ROW?sqlite3_column_int64(spans,0):0;span_last=sr==SQLITE_ROW?sqlite3_column_int64(spans,1):0;
            }
        } else if(apply) {
            if(r2_ci_prepared_change_row(target,has_old?&old:NULL,has_new?&row:NULL)) {ok=0;break;}
            writes++;
        }
    }
    int a=sqlite3_finalize(events),b=sqlite3_finalize(spans);
    ok=ok && a==SQLITE_OK && b==SQLITE_OK && rc==SQLITE_DONE && sr==SQLITE_DONE && !conflict_count;
    for(size_t i=0;ok && i<images.count;i++) ok=r2_ci_prepared_image_matches(target,&images.items[i].row,images.items[i].present);
    sqlite3_free(images.items);
    if(apply && sqlite3_create_function_v2(target,"r2_ci_apply_projection_v1",0,SQLITE_UTF8,NULL,NULL,NULL,NULL,NULL)!=SQLITE_OK) ok=0;
    sqlite3_int64 after=sqlite3_total_changes64(target);
    if(ok && apply && direct_only && changes>=0 && after>=changes && after-changes==writes) *direct_only=1;
    return ok?0:-1;
}
/* Authenticate and walk one group. Apply mode requires an owned target
 * writer; verify mode only reads final images (including repeated keys).
 * checked_width requires an independent retained-span audit of this
 * exact pinned source version.
 * On any apply failure the caller MUST roll back the entire transaction.
 * All statements are finalized and the connection-local gate is removed. */
static inline int r2_ci_prepared_group_images_span_tx(sqlite3 *source,sqlite3 *target,const R2CIPreparedManifest *m,
    const R2CIPreparedGroup *expected,int apply,int *direct_only,int checked_width)
{
    if(direct_only) *direct_only=0;
    if(!source || !target || source==target || !expected || expected->first<=0 ||
        sqlite3_get_autocommit(source) || sqlite3_get_autocommit(target) || sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE ||
        (apply && sqlite3_txn_state(target,"main")!=SQLITE_TXN_WRITE)) return -1;
    R2CIPreparedGroup group={0};
    if(r2_ci_prepared_group_next_span_tx(source,m,expected->first-1,checked_width,&group)!=1 || group.last!=expected->last ||
        memcmp(group.digest,expected->digest,32)) return -1;
    return r2_ci_prepared_walk_authenticated_group_tx(source,target,m,group,apply,direct_only);
}
static inline int r2_ci_prepared_group_images_observed_tx(sqlite3 *source,sqlite3 *target,const R2CIPreparedManifest *m,
    const R2CIPreparedGroup *expected,int apply,int *direct_only)
{return r2_ci_prepared_group_images_span_tx(source,target,m,expected,apply,direct_only,0);}
static inline int r2_ci_prepared_group_images_tx(sqlite3 *source,sqlite3 *target,const R2CIPreparedManifest *m,
    const R2CIPreparedGroup *expected,int apply)
{return r2_ci_prepared_group_images_observed_tx(source,target,m,expected,apply,NULL);}
/* Check the exact last acknowledged group's final images before carrying
 * a current proof across a new pending source append. At zero the
 * current-cut proof already checked the sealed seed. */
static inline int r2_ci_prepared_prior_images_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,const R2CIPreparedCursor *cursor,int checked_width)
{
    if(!cursor || cursor->after<0) return -1;
    if(!cursor->after) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(source,"SELECT first FROM main.r2_ci_projection_group_v1 WHERE last=?;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,cursor->after);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t first=rc==SQLITE_ROW?sqlite3_column_int64(st,0):0;
    int ok=rc==SQLITE_ROW && first>0 && first<=cursor->after && r2_ci_prepared_int(st,0,first) &&
        sqlite3_step(st)==SQLITE_DONE;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    R2CIPreparedGroup group={.first=first,.last=cursor->after};
    memcpy(group.digest,cursor->digest,32);
    return r2_ci_prepared_group_images_span_tx(source,target,m,&group,0,NULL,checked_width);
}
#endif
