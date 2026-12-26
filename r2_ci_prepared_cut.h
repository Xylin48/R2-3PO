#ifndef R2_CI_PREPARED_CUT_H
#define R2_CI_PREPARED_CUT_H
#include "r2_ci_prepared_group.h"

static inline int r2_ci_prepared_delivery_connections(sqlite3 *source,sqlite3 *target)
{return source && target && source!=target && sqlite3_get_autocommit(source) && sqlite3_get_autocommit(target) &&
    !sqlite3_next_stmt(source,NULL) && !sqlite3_next_stmt(target,NULL);}
/* A busy first reservation acquired neither snapshot and ran no owner
 * SQL. Retain the previous witness unchanged; the next pinned operation
 * still has to match both versions before using it. */
static inline int r2_ci_prepared_reservation_blocked(sqlite3 *source,sqlite3 *target,int rc)
{
    int primary=rc&0xff;
    return (primary==SQLITE_BUSY || primary==SQLITE_LOCKED) &&
        r2_ci_prepared_delivery_connections(source,target) &&
        sqlite3_txn_state(source,"main")==SQLITE_TXN_NONE &&
        sqlite3_txn_state(target,"main")==SQLITE_TXN_NONE;
}
/* No owner SQL has run between these two reservations. Preserve an old
 * witness only after clean release, never certify a new cut here. The
 * next actual pinned operation must authenticate both versions. */
static inline int r2_ci_prepared_second_reservation_blocked(sqlite3 *source,sqlite3 *target,int rc,
    sqlite3_int64 source_changes,sqlite3_int64 target_changes)
{
    int primary=rc&0xff;
    return (primary==SQLITE_BUSY || primary==SQLITE_LOCKED) &&
        !sqlite3_get_autocommit(source) && sqlite3_txn_state(source,"main")==SQLITE_TXN_WRITE &&
        sqlite3_get_autocommit(target) && sqlite3_txn_state(target,"main")==SQLITE_TXN_NONE &&
        !sqlite3_next_stmt(source,NULL) && !sqlite3_next_stmt(target,NULL) &&
        sqlite3_total_changes64(source)==source_changes && sqlite3_total_changes64(target)==target_changes;
}

/* Canonical schema and row digests match the detached Python projection.
 * This validates a current cut, never supplies a missing group or ACK.
 * The source write reservation must remain held until the target operation
 * ends. No native reader/model call belongs inside that reservation. */
static const char *const r2_ci_prepared_tables[]={"ci_ref","ci_owner_probe","ci_source_revision"};
static const char *const r2_ci_prepared_columns[][9]={
    {"id","generation","owner","native_id"},
    {"owner","observation","status","generation"},
    {"generation","owner","native_id","observation","revision","status","known","format","digest"}
};
/* Read native typed cells directly. Their canonical encoding is still
 * the original compact JSON typed-row image, not a new digest format.
 * The event journal continues to use its independent JSON validator. */
static const char *const r2_ci_prepared_rows[]={
    "SELECT id,generation,owner,native_id FROM main.ci_ref ORDER BY id;",
    "SELECT owner,observation,status,generation FROM main.ci_owner_probe ORDER BY owner;",
    "SELECT generation,owner,native_id,observation,revision,status,known,format,digest FROM main.ci_source_revision ORDER BY generation,owner,native_id;"
};

static inline int r2_ci_prepared_sql_int(sqlite3_stmt *st,int col,int64_t lo,int64_t hi)
{
    if(sqlite3_column_type(st,col)!=SQLITE_INTEGER) return 0;
    int64_t n=sqlite3_column_int64(st,col);return n>=lo && n<=hi;
}
static inline int r2_ci_prepared_sql_blob(sqlite3_stmt *st,int col,int n,int token)
{
    if(sqlite3_column_type(st,col)!=SQLITE_BLOB || sqlite3_column_bytes(st,col)!=n) return 0;
    const unsigned char *p=sqlite3_column_blob(st,col);if(!p) return 0;
    unsigned char any=0;for(int i=0;i<n;i++) any|=p[i];
    return !token || any;
}
static inline int r2_ci_prepared_sql_row_valid(sqlite3_stmt *st,size_t entity)
{
    if(entity==0) return sqlite3_column_count(st)==4 &&
        r2_ci_prepared_sql_int(st,0,1,INT64_MAX) && r2_ci_prepared_sql_blob(st,1,16,1) &&
        r2_ci_prepared_sql_int(st,2,1,6) && r2_ci_prepared_sql_int(st,3,1,INT64_MAX);
    if(entity==1) {
        if(sqlite3_column_count(st)!=4 || !r2_ci_prepared_sql_int(st,0,1,7) ||
            !r2_ci_prepared_sql_int(st,1,1,INT64_MAX) || !r2_ci_prepared_sql_int(st,2,1,6)) return 0;
        int64_t status=sqlite3_column_int64(st,2);
        return (status==1 || status==3 || status==5 || status==6) &&
            (r2_ci_prepared_sql_blob(st,3,16,1) || (status!=1 && sqlite3_column_type(st,3)==SQLITE_NULL));
    }
    if(entity!=2 || sqlite3_column_count(st)!=9 ||
        !r2_ci_prepared_sql_blob(st,0,16,1) || !r2_ci_prepared_sql_int(st,1,1,7) ||
        !r2_ci_prepared_sql_int(st,2,1,INT64_MAX) || !r2_ci_prepared_sql_int(st,3,1,INT64_MAX) ||
        !r2_ci_prepared_sql_int(st,4,0,sqlite3_column_int64(st,3)) ||
        !r2_ci_prepared_sql_int(st,5,1,6) || !r2_ci_prepared_sql_int(st,6,0,2) ||
        !r2_ci_prepared_sql_int(st,7,1,1)) return 0;
    int64_t revision=sqlite3_column_int64(st,4),status=sqlite3_column_int64(st,5),known=sqlite3_column_int64(st,6);
    return ((known==0)==(revision==0)) && (status!=1 || known==1) && (status!=2 || known==2) &&
        (known==1?r2_ci_prepared_sql_blob(st,8,32,0):sqlite3_column_type(st,8)==SQLITE_NULL);
}
/* After type/range validation, at most nine cells, two fixed blobs and
 * seven 19-digit nonnegative integers fit in 512 bytes. Check each append
 * anyway; malformed/unsupported rows cannot contribute to a seal. */
static inline int r2_ci_prepared_sql_row_hash(EVP_MD_CTX *ctx,sqlite3_stmt *st,size_t entity)
{
    if(!r2_ci_prepared_sql_row_valid(st,entity)) return 0;
    static const char hex[]="0123456789ABCDEF";
    char row[512];size_t used=0;row[used++]='[';
    int cols=sqlite3_column_count(st);
    for(int i=0;i<cols;i++) {
        if(used+1>=sizeof(row)) return 0;
        if(i) row[used++]=',';
        int n=0;
        switch(sqlite3_column_type(st,i)) {
        case SQLITE_INTEGER:
            n=snprintf(row+used,sizeof(row)-used,"[\"integer\",%" PRId64 "]",(int64_t)sqlite3_column_int64(st,i));
            if(n<0 || (size_t)n>=sizeof(row)-used) return 0;
            used+=(size_t)n;break;
        case SQLITE_BLOB: {
            int bytes=sqlite3_column_bytes(st,i);
            const unsigned char *p=sqlite3_column_blob(st,i);
            static const char prefix[]="[\"blob\",\"";
            if(!p || bytes<0 || bytes>32 || sizeof(prefix)-1+(size_t)bytes*2+2>=sizeof(row)-used) return 0;
            memcpy(row+used,prefix,sizeof(prefix)-1);used+=sizeof(prefix)-1;
            for(int j=0;j<bytes;j++) {row[used++]=hex[p[j]>>4];row[used++]=hex[p[j]&15];}
            row[used++]='"';row[used++]=']';break;
        }
        case SQLITE_NULL: {
            static const char value[]="[\"null\",null]";
            if(sizeof(value)-1>=sizeof(row)-used) return 0;
            memcpy(row+used,value,sizeof(value)-1);used+=sizeof(value)-1;break;
        }
        default:return 0;
        }
    }
    if(sizeof(row)-used<2) return 0;
    row[used++]=']';row[used++]='\n';
    return EVP_DigestUpdate(ctx,row,used)==1;
}

static inline int r2_ci_prepared_schema_hash_tx(sqlite3 *db,unsigned char out[32])
{
    if(!db || !out || sqlite3_get_autocommit(db)) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();if(!ctx) return -1;
    static const char tag[]="R2-CI-projection-schema-v1";
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 && EVP_DigestUpdate(ctx,tag,sizeof(tag))==1;
    for(size_t i=0;ok && i<3;i++) {
        sqlite3_stmt *st=NULL;
        int rc=sqlite3_prepare_v2(db,"SELECT name FROM pragma_table_info(?,'main') ORDER BY cid;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,1,r2_ci_prepared_tables[i],-1,SQLITE_STATIC);
        size_t j=0,width=i==2?9u:4u;
        if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
            if(j>=width || !r2_ci_prepared_text(st,0,r2_ci_prepared_columns[i][j++])) {ok=0;break;}
        }
        ok=sqlite3_finalize(st)==SQLITE_OK && ok && rc==SQLITE_DONE && j==width;
        st=NULL;rc=ok?sqlite3_prepare_v2(db,"SELECT sql FROM main.sqlite_schema WHERE type='table' AND name=?;",-1,&st,NULL):SQLITE_ERROR;
        if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,1,r2_ci_prepared_tables[i],-1,SQLITE_STATIC);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        const char *name=r2_ci_prepared_tables[i];
        ok=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_TEXT &&
            EVP_DigestUpdate(ctx,"[",1)==1 && r2_ci_prepared_json_string(ctx,(const unsigned char *)name,(int)strlen(name)) &&
            EVP_DigestUpdate(ctx,", ",2)==1 && r2_ci_prepared_json_string(ctx,sqlite3_column_text(st,0),sqlite3_column_bytes(st,0)) &&
            EVP_DigestUpdate(ctx,"]\n",2)==1 && sqlite3_step(st)==SQLITE_DONE;
        ok=sqlite3_finalize(st)==SQLITE_OK && ok;
    }
    unsigned char digest[32];unsigned int n=0;
    ok=ok && EVP_DigestFinal_ex(ctx,digest,&n)==1 && n==32;
    EVP_MD_CTX_free(ctx);
    if(!ok) return -1;
    memcpy(out,digest,32);return 0;
}
static inline int r2_ci_prepared_rows_hash_tx(sqlite3 *db,const R2CIPreparedManifest *m,unsigned char out[32])
{
    unsigned char schema[32];
    if(!out || !m || r2_ci_prepared_schema_hash_tx(db,schema) || memcmp(schema,m->schema,32)) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();if(!ctx) return -1;
    static const char tag[]="R2-CI-projection-base-v1";
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 && EVP_DigestUpdate(ctx,tag,sizeof(tag))==1 &&
        EVP_DigestUpdate(ctx,schema,32)==1;
    for(size_t i=0;ok && i<3;i++) {
        const char *name=r2_ci_prepared_tables[i];
        ok=EVP_DigestUpdate(ctx,name,strlen(name)+1)==1;
        sqlite3_stmt *st=NULL;int rc=ok?sqlite3_prepare_v2(db,r2_ci_prepared_rows[i],-1,&st,NULL):SQLITE_ERROR;
        if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
            if(!r2_ci_prepared_sql_row_hash(ctx,st,i)) {ok=0;break;}
        }
        ok=sqlite3_finalize(st)==SQLITE_OK && ok && rc==SQLITE_DONE;
    }
    unsigned char digest[32];unsigned int n=0;
    ok=ok && EVP_DigestFinal_ex(ctx,digest,&n)==1 && n==32;
    EVP_MD_CTX_free(ctx);
    if(!ok) return -1;
    memcpy(out,digest,32);return 0;
}
/* At a nonzero current cut, equality of the complete validated typed
 * rows is the actual contract. Comparing both ordered streams is stronger
 * than comparing their hashes and avoids serializing or hashing either
 * stream. This is not a cached proof; both snapshots are re-read on each
 * call and their independent sealed schemas are checked first. */
static inline int r2_ci_prepared_sql_rows_equal(sqlite3_stmt *a,sqlite3_stmt *b,size_t entity)
{
    if(!r2_ci_prepared_sql_row_valid(a,entity) || !r2_ci_prepared_sql_row_valid(b,entity)) return 0;
    int cols=sqlite3_column_count(a);
    for(int i=0;i<cols;i++) {
        int type=sqlite3_column_type(a,i);
        if(type!=sqlite3_column_type(b,i)) return 0;
        if(type==SQLITE_INTEGER) {
            if(sqlite3_column_int64(a,i)!=sqlite3_column_int64(b,i)) return 0;
        } else if(type==SQLITE_BLOB) {
            int n=sqlite3_column_bytes(a,i);
            const void *x=sqlite3_column_blob(a,i),*y=sqlite3_column_blob(b,i);
            if(n!=sqlite3_column_bytes(b,i) || !x || !y || memcmp(x,y,(size_t)n)) return 0;
        } else if(type!=SQLITE_NULL) return 0;
    }
    return 1;
}
static inline int r2_ci_prepared_rows_equal_tx(sqlite3 *source,sqlite3 *target,const R2CIPreparedManifest *m)
{
    unsigned char schema[32];
    if(!source || !target || source==target || !m ||
        r2_ci_prepared_schema_hash_tx(source,schema) || memcmp(schema,m->schema,32) ||
        r2_ci_prepared_schema_hash_tx(target,schema) || memcmp(schema,m->schema,32)) return 0;
    for(size_t i=0;i<3;i++) {
        sqlite3_stmt *a=NULL,*b=NULL;
        int ra=sqlite3_prepare_v2(source,r2_ci_prepared_rows[i],-1,&a,NULL);
        int rb=sqlite3_prepare_v2(target,r2_ci_prepared_rows[i],-1,&b,NULL);
        int ok=ra==SQLITE_OK && rb==SQLITE_OK;
        while(ok) {
            ra=sqlite3_step(a);rb=sqlite3_step(b);
            if(ra==SQLITE_DONE && rb==SQLITE_DONE) break;
            if(ra!=SQLITE_ROW || rb!=SQLITE_ROW || !r2_ci_prepared_sql_rows_equal(a,b,i)) {ok=0;break;}
        }
        int fa=sqlite3_finalize(a),fb=sqlite3_finalize(b);
        if(!ok || ra!=SQLITE_DONE || rb!=SQLITE_DONE || fa!=SQLITE_OK || fb!=SQLITE_OK) return 0;
    }
    return 1;
}
/* Called only after the source/target cursors have been authenticated at
 * the same head in these owned transactions. The externally sealed base
 * remains mandatory at zero; never infer it from two matching stores. */
static inline int r2_ci_prepared_current_rows_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,int64_t after)
{
    if(!source || !target || source==target || !m || after<0 ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE || sqlite3_get_autocommit(target)) return 0;
    if(after) return r2_ci_prepared_rows_equal_tx(source,target,m);
    unsigned char x[32],y[32];
    return !r2_ci_prepared_rows_hash_tx(source,m,x) && !r2_ci_prepared_rows_hash_tx(target,m,y) &&
        !memcmp(x,y,32) && !memcmp(x,m->base,32);
}
/* An acknowledged nonzero source tail must name an authenticated group,
 * not just an existing last sequence. */
/* Only a freshly authenticated role cursor from this SAME owned
 * transaction may enter this tail reader. Public/borrowed callers keep
 * the complete role predicate below. */
static inline int r2_ci_prepared_source_tail_authenticated_tx(sqlite3 *db,const R2CIPreparedManifest *m,
    const R2CIPreparedCursor *role_cursor,int64_t *head,int checked_width)
{
    if(!db || !m || !role_cursor || !head || sqlite3_get_autocommit(db) || role_cursor->after<0) return -1;
    *head=0;
    R2CIPreparedCursor cursor=*role_cursor;int64_t tail=0;unsigned char schema[32];
    if(r2_ci_prepared_schema_hash_tx(db,schema) || memcmp(schema,m->schema,32) ||
        r2_ci_prepared_group_head_tx(db,&tail) || cursor.after>tail) return -1;
    if(cursor.after) {
        sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"SELECT first FROM main.r2_ci_projection_group_v1 WHERE last=?;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,cursor.after);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        int64_t first=rc==SQLITE_ROW?sqlite3_column_int64(st,0):0;
        int ok=rc==SQLITE_ROW && first>0 && first<=cursor.after && r2_ci_prepared_int(st,0,first) && sqlite3_step(st)==SQLITE_DONE;
        R2CIPreparedGroup g={0};
        if(sqlite3_finalize(st)!=SQLITE_OK || !ok || r2_ci_prepared_group_next_span_tx(db,m,first-1,checked_width,&g)!=1 ||
            g.last!=cursor.after || memcmp(g.digest,cursor.digest,32)) return -1;
    }
    *head=tail;return 0;
}
static inline int r2_ci_prepared_source_cursor_span_tx(sqlite3 *db,const R2CIPreparedManifest *m,
    R2CIPreparedCursor *out,int64_t *head,int checked_width)
{
    if(!out || !head) return -1;
    *out=(R2CIPreparedCursor){0};*head=0;
    R2CIPreparedCursor cursor={0};
    if(r2_ci_prepared_role_identity_tx(db,m,R2_CI_PREPARED_EPISODIC,&cursor) ||
        r2_ci_prepared_source_tail_authenticated_tx(db,m,&cursor,head,checked_width)) return -1;
    *out=cursor;return 0;
}
static inline int r2_ci_prepared_source_cursor_tx(sqlite3 *db,const R2CIPreparedManifest *m,
    R2CIPreparedCursor *out,int64_t *head)
{return r2_ci_prepared_source_cursor_span_tx(db,m,out,head,0);}
/* Verify a complete target receipt chain, including the exact source group
 * metadata for each receipt. The source tail is authenticated separately;
 * this is not a historical replay of every source event. */
/* Same snapshot contract as source_tail_authenticated_tx. Receipt
 * traversal and its independent projection schema are not cached. */
static inline int r2_ci_prepared_target_history_authenticated_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,const R2CIPreparedCursor *role_cursor)
{
    if(!source || !target || source==target || !m || !role_cursor || role_cursor->after<0 ||
        sqlite3_get_autocommit(source) || sqlite3_get_autocommit(target)) return -1;
    R2CIPreparedCursor cursor=*role_cursor,walk={0};unsigned char schema[32];
    if(r2_ci_prepared_schema_hash_tx(target,schema) || memcmp(schema,m->schema,32)) return -1;
    memcpy(walk.digest,m->base,32);
    sqlite3_stmt *st=NULL,*group=NULL;
    int rc=sqlite3_prepare_v2(target,"SELECT first,last,prior,digest FROM main.r2_ci_projection_group_receipt_v1 ORDER BY first;",-1,&st,NULL);
    /* Both transactions already pin a snapshot. Walk the applied source
       prefix in primary-key order alongside its receipts, instead of
       seeking back into the source B-tree once per receipt. */
    int ok=rc==SQLITE_OK && sqlite3_prepare_v2(source,
        "SELECT first,last,digest FROM main.r2_ci_projection_group_v1 WHERE first<=? ORDER BY first;",
        -1,&group,NULL)==SQLITE_OK && sqlite3_bind_int64(group,1,cursor.after)==SQLITE_OK;
    if(ok) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t first=sqlite3_column_int64(st,0),last=sqlite3_column_int64(st,1);
        if(walk.after==INT64_MAX || first!=walk.after+1 || last<first || last>cursor.after ||
            !r2_ci_prepared_int(st,0,first) || !r2_ci_prepared_int(st,1,last) ||
            !r2_ci_prepared_blob(st,2,walk.digest,32) || sqlite3_column_type(st,3)!=SQLITE_BLOB ||
            sqlite3_column_bytes(st,3)!=32 || !sqlite3_column_blob(st,3)) {ok=0;break;}
        memcpy(walk.digest,sqlite3_column_blob(st,3),32);
        if(sqlite3_step(group)!=SQLITE_ROW || !r2_ci_prepared_int(group,0,first) ||
            !r2_ci_prepared_int(group,1,last) || !r2_ci_prepared_blob(group,2,walk.digest,32)) {ok=0;break;}
        walk.after=last;
    }
    if(ok && rc==SQLITE_DONE) ok=sqlite3_step(group)==SQLITE_DONE;
    int a=sqlite3_finalize(st),b=sqlite3_finalize(group);
    if(a!=SQLITE_OK || b!=SQLITE_OK || !ok || rc!=SQLITE_DONE || walk.after!=cursor.after ||
        memcmp(walk.digest,cursor.digest,32)) return -1;
    return 0;
}
static inline int r2_ci_prepared_target_cursor_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCursor *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedCursor){0};
    R2CIPreparedCursor cursor={0};
    if(!source || source==target || sqlite3_get_autocommit(source) ||
        r2_ci_prepared_role_identity_tx(target,m,R2_CI_PREPARED_KNOWLEDGE,&cursor) ||
        r2_ci_prepared_target_history_authenticated_tx(source,target,m,&cursor)) return -1;
    *out=cursor;return 0;
}
/* The caller owns both transactions, with source BEGIN IMMEDIATE first.
 * Validate before AND after a knowledge operation; never use a lagging cut
 * or commit/rollback on behalf of the caller. At zero, require the sealed
 * seed. At later cuts compare actual canonical rows on both roles. */
static inline int r2_ci_prepared_current_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCursor *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedCursor){0};
    if(!source || !target || source==target || sqlite3_get_autocommit(source) || sqlite3_get_autocommit(target) ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE) return -1;
    R2CIPreparedCursor a={0},b={0};int64_t head=0;
    if(r2_ci_prepared_source_cursor_tx(source,m,&a,&head) || a.after!=head ||
        r2_ci_prepared_target_cursor_tx(source,target,m,&b) || a.after!=b.after || memcmp(a.digest,b.digest,32) ||
        !r2_ci_prepared_current_rows_tx(source,target,m,a.after)) return -1;
    *out=a;return 0;
}

/* Reuse an independently authenticated current cut only while the
 * SAME exclusively owned SQLite handles observe unchanged database
 * versions. This is disposable connection-lifetime evidence, never an
 * on-disk seal, a substitute for opening/restart verification, or proof
 * against raw-file tampering. A mutation or unsupported file-control
 * operation falls back to the complete current_tx proof.
 *
 * PRAGMA data_version detects other SQLite connections' commits;
 * SQLITE_FCNTL_DATA_VERSION also detects the current pager's changes.
 * total_changes covers same-connection SQL writes before commit. The
 * schema cookie and independently sealed role identities are rechecked
 * in the new snapshots. Counters alone never authorize a cursor. */
typedef struct {
    sqlite3_int64 changes;
    int64_t external,schema;
    unsigned int pager;
} R2CIPreparedCutVersion;
typedef struct {
    sqlite3 *source,*target;
    R2CIPreparedManifest manifest;
    R2CIPreparedCursor cursor,target_cursor;
    int64_t head;
    R2CIPreparedGroup pending;
    R2CIPreparedCutVersion version[2];
    int valid,fk_checked,phase; /* 0 current, 1 authenticated pending, 2 applied awaiting ACK */
    int checked_span_width; /* authenticated complete source replacement-span widths */
    int tail_images_checked; /* phase 0: final images of this exact acknowledged tail */
    int direct_preview; /* phase 1 only: exact typed replay without extra DML */
    int canonical_preview; /* phase 1: complete typed canonical mutation witness */
} R2CIPreparedCutProof;
static inline void r2_ci_prepared_cut_proof_clear(R2CIPreparedCutProof *p)
{if(p) *p=(R2CIPreparedCutProof){0};}
static inline int r2_ci_prepared_cut_pragma_tx(sqlite3 *db,const char *sql,int64_t *out)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER;
    int64_t value=ok?sqlite3_column_int64(st,0):0;
    if(ok) ok=sqlite3_step(st)==SQLITE_DONE;
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    *out=value;return 0;
}
static inline int r2_ci_prepared_cut_version_tx(sqlite3 *db,R2CIPreparedCutVersion *out)
{
    R2CIPreparedCutVersion v={0};
    if(!db || sqlite3_get_autocommit(db) || sqlite3_txn_state(db,"main")==SQLITE_TXN_NONE ||
        !r2_ci_prepared_scalar(db,"PRAGMA read_uncommitted;",0) ||
        r2_ci_prepared_cut_pragma_tx(db,"PRAGMA main.data_version;",&v.external) ||
        r2_ci_prepared_cut_pragma_tx(db,"PRAGMA main.schema_version;",&v.schema)) return -1;
#ifdef SQLITE_FCNTL_DATA_VERSION
    if(sqlite3_file_control(db,"main",SQLITE_FCNTL_DATA_VERSION,&v.pager)!=SQLITE_OK) return -1;
#else
    return -1;
#endif
    v.changes=sqlite3_total_changes64(db);
    if(v.changes<0) return -1;
    *out=v;return 0;
}
static inline int r2_ci_prepared_cut_version_equal(const R2CIPreparedCutVersion *a,const R2CIPreparedCutVersion *b)
{return a->changes==b->changes && a->external==b->external && a->schema==b->schema && a->pager==b->pager;}
/* Role reads pin the current snapshots BEFORE sampling their versions.
 * The source reservation prevents another source writer from racing the
 * head. The target is a stable SQLite read or write snapshot. */
static inline int r2_ci_prepared_cut_roles_snapshot_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *out)
{
    if(!out || !source || !target || source==target || !m ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE || sqlite3_get_autocommit(target)) return -1;
    R2CIPreparedCutProof p={.source=source,.target=target,.manifest=*m};
    if(r2_ci_prepared_role_identity_tx(source,m,R2_CI_PREPARED_EPISODIC,&p.cursor) ||
        r2_ci_prepared_role_identity_tx(target,m,R2_CI_PREPARED_KNOWLEDGE,&p.target_cursor) ||
        r2_ci_prepared_group_head_tx(source,&p.head) || p.cursor.after>p.head ||
        p.target_cursor.after>p.head ||
        r2_ci_prepared_cut_version_tx(source,&p.version[0]) ||
        r2_ci_prepared_cut_version_tx(target,&p.version[1])) return -1;
    p.valid=1;*out=p;return 0;
}
static inline int r2_ci_prepared_cut_same_cursor(const R2CIPreparedCursor *a,const R2CIPreparedCursor *b)
{return a->after==b->after && !memcmp(a->digest,b->digest,32);}
#ifdef R2_TEST_PREPARED_LAYOUT
/* Test-only witness filled from the owner's already pinned snapshots. */
typedef struct {
    int roles_verified;
    int64_t source_ack, target_applied, source_head;
} R2CIPreparedForegroundCutWitness;
static _Thread_local R2CIPreparedForegroundCutWitness *r2_ci_foreground_cut_witness;
#endif

static inline int r2_ci_prepared_cut_proof_snapshot_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *out)
{
    R2CIPreparedCutProof p={0};
    if(r2_ci_prepared_cut_roles_snapshot_tx(source,target,m,&p)) return -1;
#ifdef R2_TEST_PREPARED_LAYOUT
    if(r2_ci_foreground_cut_witness)
        *r2_ci_foreground_cut_witness=(R2CIPreparedForegroundCutWitness){
            .roles_verified=1,.source_ack=p.cursor.after,
            .target_applied=p.target_cursor.after,.source_head=p.head};
#endif
    if(p.cursor.after!=p.head || !r2_ci_prepared_cut_same_cursor(&p.cursor,&p.target_cursor)) return -1;
    *out=p;return 0;
}
/* A pending or applied group may belong to an earlier prefix of the
 * source stream. Only the separately marked preview witnesses establish
 * equality with the source head or validate the uncommitted replay. */
static inline int r2_ci_prepared_cut_phase_hit_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *p,int phase)
{
    if(!p || !p->valid || p->phase!=phase) return 0;
    R2CIPreparedCutProof now={0};
    if(p->source!=source || p->target!=target || !m || memcmp(&p->manifest,m,sizeof(*m)) ||
        r2_ci_prepared_cut_roles_snapshot_tx(source,target,m,&now) || p->head!=now.head ||
        !r2_ci_prepared_cut_same_cursor(&p->cursor,&now.cursor) ||
        !r2_ci_prepared_cut_same_cursor(&p->target_cursor,&now.target_cursor) ||
        !r2_ci_prepared_cut_version_equal(&p->version[0],&now.version[0]) ||
        !r2_ci_prepared_cut_version_equal(&p->version[1],&now.version[1]) ||
        (phase && (!p->fk_checked || p->cursor.after==INT64_MAX ||
         p->pending.first!=p->cursor.after+1 || p->pending.last<p->pending.first || p->pending.last>p->head ||
         (phase==1 && !r2_ci_prepared_cut_same_cursor(&p->cursor,&p->target_cursor)) ||
         (phase==2 && (p->target_cursor.after!=p->pending.last ||
          memcmp(p->target_cursor.digest,p->pending.digest,32)))))) {
        r2_ci_prepared_cut_proof_clear(p);return 0;
    }
    return 1;
}
/* Refresh only the local pager counters after our own commit or rollback.
 * Keep the external and schema samples from the authenticated snapshots.
 * The next pinned read must independently match those original values. */
static inline int r2_ci_prepared_cut_release_versions(R2CIPreparedCutProof *p)
{
    if(!p || !p->valid) return -1;
#ifdef SQLITE_FCNTL_DATA_VERSION
    sqlite3 *db[]={p->source,p->target};
    for(size_t i=0;i<2;i++) {
        if(!sqlite3_get_autocommit(db[i]) || sqlite3_next_stmt(db[i],NULL) ||
            sqlite3_total_changes64(db[i])!=p->version[i].changes ||
            sqlite3_file_control(db[i],"main",SQLITE_FCNTL_DATA_VERSION,&p->version[i].pager)!=SQLITE_OK) {
            r2_ci_prepared_cut_proof_clear(p);return -1;
        }
    }
    return 0;
#else
    r2_ci_prepared_cut_proof_clear(p);return -1;
#endif
}
static inline int r2_ci_prepared_cut_proof_hit_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *p,int need_fk,R2CIPreparedCursor *out)
{
    if(!r2_ci_prepared_cut_phase_hit_tx(source,target,m,p,0)) return 0;
    if(p->cursor.after!=p->head || !r2_ci_prepared_cut_same_cursor(&p->cursor,&p->target_cursor) ||
        (need_fk && !p->fk_checked)) return 0;
    if(out) *out=p->cursor;
    return 1;
}
/* Only the owner that just completed the full proof may call record.
 * Keep the original before/after snapshot samples equal. If a version
 * cannot be obtained, the successful operation remains successful but
 * no reusable proof is installed. */
static inline void r2_ci_prepared_cut_proof_record_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *p,const R2CIPreparedCutProof *before,
    const R2CIPreparedCursor *verified,int fk_checked)
{
    if(!p) return;
    r2_ci_prepared_cut_proof_clear(p);
    R2CIPreparedCutProof now={0};
    if(!before || !before->valid || !verified ||
        r2_ci_prepared_cut_proof_snapshot_tx(source,target,m,&now) ||
        before->source!=now.source || before->target!=now.target ||
        memcmp(&before->manifest,&now.manifest,sizeof(now.manifest)) ||
        before->cursor.after!=now.cursor.after || memcmp(before->cursor.digest,now.cursor.digest,32) ||
        verified->after!=now.cursor.after || memcmp(verified->digest,now.cursor.digest,32) ||
        !r2_ci_prepared_cut_version_equal(&before->version[0],&now.version[0]) ||
        !r2_ci_prepared_cut_version_equal(&before->version[1],&now.version[1])) return;
    now.fk_checked=fk_checked;*p=now;
}
/* Only for the read-only owner paths immediately below and in open.
 * Both roles were fully authenticated in these same pinned snapshots.
 * No callback, native I/O or DML has occurred; a changed or unsupported
 * version cannot install a reusable proof. The old general recorder
 * remains for callers with different mutation/ownership contracts. */
static inline void r2_ci_prepared_cut_record_readonly_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *p,const R2CIPreparedCutProof *before,
    const R2CIPreparedCursor *verified,int fk_checked)
{
    if(!p) return;
    r2_ci_prepared_cut_proof_clear(p);
    R2CIPreparedCutVersion a={0},b={0};
    if(!before || !before->valid || !verified || !m ||
        before->source!=source || before->target!=target ||
        memcmp(&before->manifest,m,sizeof(*m)) || before->cursor.after!=before->head ||
        !r2_ci_prepared_cut_same_cursor(&before->cursor,&before->target_cursor) ||
        !r2_ci_prepared_cut_same_cursor(&before->cursor,verified) ||
        sqlite3_txn_state(source,"main")!=SQLITE_TXN_WRITE || sqlite3_get_autocommit(target) ||
        sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(target,NULL) ||
        r2_ci_prepared_cut_version_tx(source,&a) || r2_ci_prepared_cut_version_tx(target,&b) ||
        !r2_ci_prepared_cut_version_equal(&before->version[0],&a) ||
        !r2_ci_prepared_cut_version_equal(&before->version[1],&b)) return;
    *p=*before;p->fk_checked=fk_checked;
}
static inline int r2_ci_prepared_current_proof_tx(sqlite3 *source,sqlite3 *target,
    const R2CIPreparedManifest *m,R2CIPreparedCutProof *p,R2CIPreparedCursor *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedCursor){0};
    if(!p) return r2_ci_prepared_current_tx(source,target,m,out);
    R2CIPreparedCutProof before={0};
    /* First authenticate the actual current role snapshots ONCE. A
       cold version mismatch is not permission to reuse an old cut. */
    if(r2_ci_prepared_cut_proof_snapshot_tx(source,target,m,&before)) {
        r2_ci_prepared_cut_proof_clear(p);
        return r2_ci_prepared_current_tx(source,target,m,out);
    }
    if(p->valid && !p->phase && p->source==source && p->target==target &&
        !memcmp(&p->manifest,m,sizeof(*m)) && p->head==before.head &&
        r2_ci_prepared_cut_same_cursor(&p->cursor,&before.cursor) &&
        r2_ci_prepared_cut_same_cursor(&p->target_cursor,&before.target_cursor) &&
        r2_ci_prepared_cut_version_equal(&p->version[0],&before.version[0]) &&
        r2_ci_prepared_cut_version_equal(&p->version[1],&before.version[1])) {
        *out=p->cursor;return 0;
    }
    r2_ci_prepared_cut_proof_clear(p);
    int64_t head=0;
    if(r2_ci_prepared_source_tail_authenticated_tx(source,m,&before.cursor,&head,0) ||
        head!=before.head || r2_ci_prepared_target_history_authenticated_tx(source,target,m,&before.target_cursor) ||
        !r2_ci_prepared_current_rows_tx(source,target,m,before.cursor.after)) return -1;
    *out=before.cursor;
    r2_ci_prepared_cut_record_readonly_tx(source,target,m,p,&before,out,0);
    return 0;
}
#endif
