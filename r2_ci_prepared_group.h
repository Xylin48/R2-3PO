#ifndef R2_CI_PREPARED_GROUP_H
#define R2_CI_PREPARED_GROUP_H
#include "r2_ci_prepared_role.h"
#include <json-c/json.h>
#include <inttypes.h>

/* Read and authenticate one immutable source group in the caller's
 * episodic snapshot. No mutation, projection, or acknowledgment. */
typedef struct {int64_t first,last;unsigned char digest[32];} R2CIPreparedGroup;
static inline int r2_ci_prepared_hash_u64(EVP_MD_CTX *ctx,uint64_t v)
{
    unsigned char b[8];for(int i=7;i>=0;i--) {b[i]=(unsigned char)v;v>>=8;}
    return EVP_DigestUpdate(ctx,b,sizeof(b))==1;
}
static inline int r2_ci_prepared_json_string(EVP_MD_CTX *ctx,const unsigned char *s,int n)
{
    if(!s || n<0 || EVP_DigestUpdate(ctx,"\"",1)!=1) return 0;
    for(int i=0;i<n;i++) {
        unsigned char c=s[i];const char *esc=NULL;char small[7];
        switch(c) {
        case '"':esc="\\\"";break;case '\\':esc="\\\\";break;
        case '\b':esc="\\b";break;case '\f':esc="\\f";break;
        case '\n':esc="\\n";break;case '\r':esc="\\r";break;case '\t':esc="\\t";break;
        default:
            if(c>127) return 0; /* Canonical typed row images are ASCII. */
            if(c<32 || c==127) {snprintf(small,sizeof(small),"\\u%04x",(unsigned)c);esc=small;}
        }
        if(esc?EVP_DigestUpdate(ctx,esc,strlen(esc))!=1:EVP_DigestUpdate(ctx,&c,1)!=1) return 0;
    }
    return EVP_DigestUpdate(ctx,"\"",1)==1;
}
static inline int r2_ci_prepared_json_kind(struct json_object *o,const char *kind)
{return o && json_object_get_type(o)==json_type_string &&
    (size_t)json_object_get_string_len(o)==strlen(kind) && !memcmp(json_object_get_string(o),kind,strlen(kind));}
static inline struct json_object *r2_ci_prepared_cell(struct json_object *row,size_t i,const char *kind)
{
    struct json_object *c=json_object_array_get_idx(row,i);
    if(!c || json_object_get_type(c)!=json_type_array || json_object_array_length(c)!=2 ||
        !r2_ci_prepared_json_kind(json_object_array_get_idx(c,0),kind)) return NULL;
    return json_object_array_get_idx(c,1);
}
static inline int r2_ci_prepared_null_cell(struct json_object *row,size_t i)
{
    struct json_object *c=json_object_array_get_idx(row,i);
    return c && json_object_get_type(c)==json_type_array && json_object_array_length(c)==2 &&
        r2_ci_prepared_json_kind(json_object_array_get_idx(c,0),"null") && !json_object_array_get_idx(c,1);
}
static inline int r2_ci_prepared_row_int(struct json_object *row,size_t i,int64_t min,int64_t max,int64_t *out)
{
    struct json_object *v=r2_ci_prepared_cell(row,i,"integer");
    if(!v || json_object_get_type(v)!=json_type_int || json_object_get_uint64(v)>INT64_MAX) return 0;
    int64_t n=json_object_get_int64(v);
    if(n<min || n>max) return 0;
    *out=n;return 1;
}
static inline int r2_ci_prepared_row_blob(struct json_object *row,size_t i,int bytes,int token)
{
    struct json_object *v=r2_ci_prepared_cell(row,i,"blob");
    if(!v || json_object_get_type(v)!=json_type_string || json_object_get_string_len(v)!=2*bytes) return 0;
    const char *p=json_object_get_string(v);int nonzero=0;
    for(int j=0;j<2*bytes;j++) {
        if(!((p[j]>='0' && p[j]<='9') || (p[j]>='A' && p[j]<='F'))) return 0;
        nonzero|=p[j]!='0';
    }
    return !token || nonzero;
}
/* Match the existing Python decode_row value constraints for all three
 * projected tables. Invalid or non-ASCII encodings fail closed. */
static inline int r2_ci_prepared_row_valid(const unsigned char *raw,int n,int entity)
{
    if(!raw || n<=0) return 0;
    for(int i=0;i<n;i++) if(raw[i]>127 || !raw[i]) return 0;
    struct json_tokener *tok=json_tokener_new();if(!tok) return 0;
    json_tokener_set_flags(tok,JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
    struct json_object *row=json_tokener_parse_ex(tok,(const char *)raw,n);
    int ok=json_tokener_get_error(tok)==json_tokener_success && json_tokener_get_parse_end(tok)==(size_t)n &&
        row && json_object_get_type(row)==json_type_array && json_object_array_length(row)==(entity==2?9u:4u);
    int64_t a=0,b=0,c=0,d=0,e=0;
    if(ok && entity==0) ok=r2_ci_prepared_row_int(row,0,1,INT64_MAX,&a) && r2_ci_prepared_row_blob(row,1,16,1) &&
        r2_ci_prepared_row_int(row,2,1,6,&a) && r2_ci_prepared_row_int(row,3,1,INT64_MAX,&a);
    else if(ok && entity==1) ok=r2_ci_prepared_row_int(row,0,1,7,&a) && r2_ci_prepared_row_int(row,1,1,INT64_MAX,&a) &&
        r2_ci_prepared_row_int(row,2,1,6,&b) && (b==1 || b==3 || b==5 || b==6) &&
        (r2_ci_prepared_row_blob(row,3,16,1) || (b!=1 && r2_ci_prepared_null_cell(row,3)));
    else if(ok && entity==2) ok=r2_ci_prepared_row_blob(row,0,16,1) && r2_ci_prepared_row_int(row,1,1,7,&a) &&
        r2_ci_prepared_row_int(row,2,1,INT64_MAX,&a) && r2_ci_prepared_row_int(row,3,1,INT64_MAX,&b) &&
        r2_ci_prepared_row_int(row,4,0,b,&c) && r2_ci_prepared_row_int(row,5,1,6,&d) &&
        r2_ci_prepared_row_int(row,6,0,2,&e) && r2_ci_prepared_row_int(row,7,1,1,&a) &&
        ((e==0)==(c==0)) && (d!=1 || e==1) && (d!=2 || e==2) &&
        (e==1?r2_ci_prepared_row_blob(row,8,32,0):r2_ci_prepared_null_cell(row,8));
    else if(ok) ok=0;
    if(row) json_object_put(row);
    json_tokener_free(tok);return ok;
}
static inline int r2_ci_prepared_event_hash(sqlite3_stmt *st,const R2CIPreparedManifest *m,
    int64_t expected,unsigned char out[32])
{
    if(!r2_ci_prepared_int(st,0,expected)) return -1;
    int entity=r2_ci_prepared_text(st,1,"ci_ref")?0:r2_ci_prepared_text(st,1,"ci_owner_probe")?1:
        r2_ci_prepared_text(st,1,"ci_source_revision")?2:-1;
    int old_null=sqlite3_column_type(st,3)==SQLITE_NULL,new_null=sqlite3_column_type(st,4)==SQLITE_NULL;
    if(entity<0 || !((old_null && !new_null && r2_ci_prepared_text(st,2,"insert")) ||
        (!old_null && !new_null && r2_ci_prepared_text(st,2,"update")) ||
        (!old_null && new_null && r2_ci_prepared_text(st,2,"delete")))) return -1;
    static const char tag[]="R2-CI-projection-event-v1";
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();if(!ctx) return -1;
    char first[32];int n=snprintf(first,sizeof(first),"[%" PRId64,expected);
    int ok=n>0 && (size_t)n<sizeof(first) && EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        EVP_DigestUpdate(ctx,tag,sizeof(tag))==1 && EVP_DigestUpdate(ctx,m->token,5*16)==1 &&
        EVP_DigestUpdate(ctx,first,(size_t)n)==1;
    for(int i=1;ok && i<5;i++) {
        ok=EVP_DigestUpdate(ctx,",",1)==1;
        if(!ok) break;
        if(i>=3 && sqlite3_column_type(st,i)==SQLITE_NULL) ok=EVP_DigestUpdate(ctx,"null",4)==1;
        else {
            const unsigned char *p=sqlite3_column_text(st,i);int len=sqlite3_column_bytes(st,i);
            ok=sqlite3_column_type(st,i)==SQLITE_TEXT && (i<3 || r2_ci_prepared_row_valid(p,len,entity)) &&
                r2_ci_prepared_json_string(ctx,p,len);
        }
    }
    unsigned int bytes=0;
    ok=ok && EVP_DigestUpdate(ctx,"]",1)==1 && EVP_DigestFinal_ex(ctx,out,&bytes)==1 && bytes==32;
    EVP_MD_CTX_free(ctx);return ok?0:-1;
}
static inline int r2_ci_prepared_event_head_tx(sqlite3 *db,int64_t *out)
{
    if(!db || !out || sqlite3_get_autocommit(db)) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,
        "SELECT COALESCE(max(sequence),0) FROM main.r2_ci_projection_event_v1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t head=rc==SQLITE_ROW?sqlite3_column_int64(st,0):-1;
    int ok=rc==SQLITE_ROW && head>=0 && r2_ci_prepared_int(st,0,head) && sqlite3_step(st)==SQLITE_DONE;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    st=NULL;rc=sqlite3_prepare_v2(db,"SELECT seq FROM main.sqlite_sequence WHERE name='r2_ci_projection_event_v1';",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=(rc==SQLITE_DONE && !head) || (rc==SQLITE_ROW && r2_ci_prepared_int(st,0,head) && sqlite3_step(st)==SQLITE_DONE);
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    *out=head;return 0;
}
static inline int r2_ci_prepared_group_head_tx(sqlite3 *db,int64_t *out)
{
    int64_t head=0;
    if(!out || r2_ci_prepared_event_head_tx(db,&head) ||
        !r2_ci_prepared_scalar(db,"SELECT count(*) FROM main.r2_ci_projection_open_group_v1;",0) ||
        !r2_ci_prepared_scalar(db,"SELECT COALESCE(max(last),0) FROM main.r2_ci_projection_group_v1;",head)) return -1;
    *out=head;return 0;
}
static inline int r2_ci_prepared_replace_members(sqlite3 *db,int64_t first,int64_t last)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,
        "SELECT sequence,entity,operation FROM main.r2_ci_projection_event_v1 WHERE sequence BETWEEN ? AND ? ORDER BY sequence;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,first);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,last);
    int64_t expected=first;int done=0,ok=1;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(done || !r2_ci_prepared_int(st,0,expected) || !r2_ci_prepared_text(st,1,"ci_ref") ||
            !r2_ci_prepared_text(st,2,expected==last?"insert":"delete")) {ok=0;break;}
        if(expected==last) done=1;else expected++;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && ok && done?0:-1;
}
typedef enum {
    R2_CI_PREPARED_SPAN_OVERLAP,
    R2_CI_PREPARED_SPAN_TAIL,
    R2_CI_PREPARED_SPAN_CHECKED_WIDTH
} R2CIPreparedSpanLookup;

/* New groups and their immediate predecessor are next to the event tail.
 * Selecting by last leaves all possible crossings in the result and
 * avoids revisiting the earlier prefix. An older or unknown shape may
 * still use the original full-overlap predicate. */
static inline int r2_ci_prepared_tail_span_index_tx(sqlite3 *db,int64_t last)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "WITH tail AS (SELECT max(sequence) AS last FROM main.r2_ci_projection_event_v1) "
        "SELECT 1 FROM main.sqlite_schema,tail WHERE type='index' "
        "AND tbl_name='r2_ci_projection_ref_replace_v1' "
        "AND name='sqlite_autoindex_r2_ci_projection_ref_replace_v1_1' AND sql IS NULL "
        "AND (?1=tail.last OR EXISTS(SELECT 1 FROM main.r2_ci_projection_group_v1 "
        "WHERE first=?2 AND last=tail.last));",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,last);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,last==INT64_MAX?0:last+1);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW && sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok;
}

/* Retain the original hash byte order. Using the checked-width lookup
 * requires a complete span audit and proof that the span table is unchanged. */
static inline int r2_ci_prepared_group_hash_span_tx(sqlite3 *db,const R2CIPreparedManifest *m,
    int64_t first,int64_t last,R2CIPreparedSpanLookup lookup,unsigned char out[32])
{
    if(!db || !m || !out || sqlite3_get_autocommit(db) || first<=0 || last<first) return -1;
    R2CIPreparedGroup group={.first=first,.last=last};sqlite3_stmt *st=NULL;int rc=SQLITE_OK,ok=1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();if(!ctx) return -1;
    static const char tag[]="R2-CI-projection-group-v1";
    ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 && EVP_DigestUpdate(ctx,tag,sizeof(tag))==1 &&
        EVP_DigestUpdate(ctx,m->token,5*16)==1 && r2_ci_prepared_hash_u64(ctx,(uint64_t)group.first) &&
        r2_ci_prepared_hash_u64(ctx,(uint64_t)group.last);
    st=NULL;rc=ok?sqlite3_prepare_v2(db,"SELECT sequence,entity,operation,before_row,after_row FROM main.r2_ci_projection_event_v1 "
        "WHERE sequence BETWEEN ? AND ? ORDER BY sequence;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,group.first);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,group.last);
    int64_t next=group.first;int done=0;unsigned char digest[32];
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(done || r2_ci_prepared_event_hash(st,m,next,digest) || EVP_DigestUpdate(ctx,digest,32)!=1) {ok=0;break;}
        if(next==group.last) done=1;else next++;
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && ok && rc==SQLITE_DONE && done;
    const char *spans=lookup==R2_CI_PREPARED_SPAN_TAIL?
        "main.r2_ci_projection_ref_replace_v1 INDEXED BY sqlite_autoindex_r2_ci_projection_ref_replace_v1_1":
        lookup==R2_CI_PREPARED_SPAN_CHECKED_WIDTH?"main.r2_ci_projection_ref_replace_v1 NOT INDEXED":
        "main.r2_ci_projection_ref_replace_v1";
    const char *where=lookup==R2_CI_PREPARED_SPAN_CHECKED_WIDTH?
        "first BETWEEN ?3 AND ?1 AND last>=?2":"last>=?2 AND first<=?1";
    int64_t earliest=first<=2?1:first-2;
    char sql[256];
    snprintf(sql,sizeof(sql),"SELECT count(*) FROM %s WHERE %s;",spans,where);
    st=NULL;rc=ok?sqlite3_prepare_v2(db,sql,-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,group.last);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,group.first);
    if(rc==SQLITE_OK && lookup==R2_CI_PREPARED_SPAN_CHECKED_WIDTH) rc=sqlite3_bind_int64(st,3,earliest);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t count=rc==SQLITE_ROW?sqlite3_column_int64(st,0):-1;
    ok=rc==SQLITE_ROW && count>=0 && r2_ci_prepared_int(st,0,count) && sqlite3_step(st)==SQLITE_DONE &&
        r2_ci_prepared_hash_u64(ctx,(uint64_t)count);
    ok=sqlite3_finalize(st)==SQLITE_OK && ok;
    snprintf(sql,sizeof(sql),"SELECT first,last FROM %s WHERE %s ORDER BY first;",spans,where);
    st=NULL;rc=ok?sqlite3_prepare_v2(db,sql,-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,group.last);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,group.first);
    if(rc==SQLITE_OK && lookup==R2_CI_PREPARED_SPAN_CHECKED_WIDTH) rc=sqlite3_bind_int64(st,3,earliest);
    int64_t seen=0,previous=group.first-1;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t a=sqlite3_column_int64(st,0),b=sqlite3_column_int64(st,1);
        if(seen==count || !r2_ci_prepared_int(st,0,a) || !r2_ci_prepared_int(st,1,b) ||
            a<=previous || b<a || b>group.last || b-a>2 || r2_ci_prepared_replace_members(db,a,b) ||
            !r2_ci_prepared_hash_u64(ctx,(uint64_t)a) || !r2_ci_prepared_hash_u64(ctx,(uint64_t)b)) {ok=0;break;}
        previous=b;seen++;
    }
    unsigned int bytes=0;
    ok=sqlite3_finalize(st)==SQLITE_OK && ok && rc==SQLITE_DONE && seen==count &&
        EVP_DigestFinal_ex(ctx,digest,&bytes)==1 && bytes==32;
    EVP_MD_CTX_free(ctx);
    if(!ok) return -1;
    memcpy(out,digest,32);return 0;
}
/* Compute the same immutable group hash before sealing or on readback.
 * The caller owns the source snapshot and has validated its lineage. */
static inline int r2_ci_prepared_group_hash_tx(sqlite3 *db,const R2CIPreparedManifest *m,
    int64_t first,int64_t last,unsigned char out[32])
{
    if(!db || !m || !out || sqlite3_get_autocommit(db) || first<=0 || last<first) return -1;
    R2CIPreparedSpanLookup lookup=r2_ci_prepared_tail_span_index_tx(db,last)?
        R2_CI_PREPARED_SPAN_TAIL:R2_CI_PREPARED_SPAN_OVERLAP;
    return r2_ci_prepared_group_hash_span_tx(db,m,first,last,lookup,out);
}
/* Full source-history audit for initial prepared opening and detached
 * acceptance, not a recurrent per-unit read. The caller owns a source
 * snapshot with verified role identity. Check every sealed group (including
 * pending groups), complete event coverage, and every replacement span.
 * This authenticates retained bytes, not reconstruction of the seed rows. */
static inline int r2_ci_prepared_history_tx(sqlite3 *db,const R2CIPreparedManifest *m,int64_t head)
{
    int64_t actual=0;
    if(!m || head<0 || r2_ci_prepared_group_head_tx(db,&actual) || actual!=head) return -1;
    /* Check every retained span once before the group walk. For a
     * well-typed span of width at most three, only starts within two
     * of a group can cross its left boundary. The group loop still
     * rejects crossings, overlap and incorrect member events. */
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,
        "SELECT count(*) FROM main.r2_ci_projection_ref_replace_v1 "
        "WHERE typeof(first)<>'integer' OR typeof(last)<>'integer' OR first<=0 "
        "OR last<first OR last-first>2 OR last>?;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,head);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int spans_ok=rc==SQLITE_ROW && r2_ci_prepared_int(st,0,0) && sqlite3_step(st)==SQLITE_DONE;
    if(sqlite3_finalize(st)!=SQLITE_OK || !spans_ok) return -1;
    st=NULL;rc=sqlite3_prepare_v2(db,
        "SELECT first,last,digest FROM main.r2_ci_projection_group_v1 ORDER BY first;",-1,&st,NULL);
    int64_t tail=0;int ok=rc==SQLITE_OK;
    if(ok) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t first=sqlite3_column_int64(st,0),last=sqlite3_column_int64(st,1);
        unsigned char seal[32];
        if(tail==INT64_MAX || first!=tail+1 || last<first || last>head ||
            !r2_ci_prepared_int(st,0,first) || !r2_ci_prepared_int(st,1,last) ||
            r2_ci_prepared_group_hash_span_tx(db,m,first,last,R2_CI_PREPARED_SPAN_CHECKED_WIDTH,seal) ||
            !r2_ci_prepared_blob(st,2,seal,32)) {ok=0;break;}
        tail=last;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok || rc!=SQLITE_DONE || tail!=head) return -1;
    /* A gap/extra sequence not selected by any contiguous group must not
     * survive merely because max(sequence) matches the durable high-water. */
    st=NULL;rc=sqlite3_prepare_v2(db,"SELECT count(*) FROM main.r2_ci_projection_event_v1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=rc==SQLITE_ROW && r2_ci_prepared_int(st,0,head) && sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}
/* Return 1 for an authenticated group, 0 at the exact tail, -1 on
 * inconsistent history. The caller's cursor may not split a group. */
static inline int r2_ci_prepared_group_next_span_tx(sqlite3 *db,const R2CIPreparedManifest *m,
    int64_t after,int checked_width,R2CIPreparedGroup *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedGroup){0};R2CIPreparedCursor identity={0};int64_t head=0;
    if(after<0 || r2_ci_prepared_role_identity_tx(db,m,R2_CI_PREPARED_EPISODIC,&identity) ||
        r2_ci_prepared_group_head_tx(db,&head) || after>head) return -1;
    sqlite3_stmt *st=NULL;int rc=SQLITE_OK,ok=1;
    if(after) {
        rc=sqlite3_prepare_v2(db,"SELECT count(*) FROM main.r2_ci_projection_group_v1 WHERE last=?;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,after);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        ok=rc==SQLITE_ROW && r2_ci_prepared_int(st,0,1) && sqlite3_step(st)==SQLITE_DONE;
        if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    }
    if(after==head) return 0;
    R2CIPreparedGroup group={.first=after+1};st=NULL;
    rc=sqlite3_prepare_v2(db,"SELECT last,digest FROM main.r2_ci_projection_group_v1 WHERE first=?;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,group.first);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_BLOB &&
        sqlite3_column_bytes(st,1)==32 && sqlite3_column_blob(st,1);
    if(ok) {group.last=sqlite3_column_int64(st,0);memcpy(group.digest,sqlite3_column_blob(st,1),32);
        ok=group.last>=group.first && group.last<=head && sqlite3_step(st)==SQLITE_DONE;}
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    unsigned char digest[32];
    int hash=checked_width?r2_ci_prepared_group_hash_span_tx(db,m,group.first,group.last,
        R2_CI_PREPARED_SPAN_CHECKED_WIDTH,digest):r2_ci_prepared_group_hash_tx(db,m,group.first,group.last,digest);
    if(hash || memcmp(digest,group.digest,32)) return -1;
    *out=group;return 1;
}
static inline int r2_ci_prepared_group_next_tx(sqlite3 *db,const R2CIPreparedManifest *m,
    int64_t after,R2CIPreparedGroup *out)
{return r2_ci_prepared_group_next_span_tx(db,m,after,0,out);}
#endif
