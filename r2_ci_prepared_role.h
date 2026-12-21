#ifndef R2_CI_PREPARED_ROLE_H
#define R2_CI_PREPARED_ROLE_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sqlite3.h>
#include <openssl/evp.h>

/* Format-3 detached split placement. This is an identity check, NOT a
 * proof of a current projection cut. The caller owns the transaction
 * and must additionally validate grouped receipts and canonical rows. */
enum { R2_CI_PREPARED_EPISODIC=0,R2_CI_PREPARED_KNOWLEDGE=1,
       R2_CI_PREPARED_WORK_TOKEN=0,R2_CI_PREPARED_QUEUE_TOKEN,
       R2_CI_PREPARED_TARGET_TOKEN,R2_CI_PREPARED_JOURNAL_TOKEN,
       R2_CI_PREPARED_STREAM_TOKEN,R2_CI_PREPARED_KNOWLEDGE_TOKEN,
       R2_CI_PREPARED_TOKENS };
/* Role enumerators and token enumerators are separate logical domains. */
typedef struct {
    unsigned char catalog[2][32],token[R2_CI_PREPARED_TOKENS][16];
    unsigned char schema[32],base[32],placement[16];
} R2CIPreparedManifest;
typedef struct {int64_t after;unsigned char digest[32];} R2CIPreparedCursor;

static inline int r2_ci_prepared_nonzero(const unsigned char *p,size_t n)
{
    for(size_t i=0;i<n;i++) if(p[i]) return 1;
    return 0;
}
static inline int r2_ci_prepared_manifest_valid(const R2CIPreparedManifest *m)
{
    if(!m || !r2_ci_prepared_nonzero(m->placement,16)) return 0;
    for(size_t i=0;i<R2_CI_PREPARED_TOKENS;i++) {
        if(!r2_ci_prepared_nonzero(m->token[i],16)) return 0;
        /* The original four lineage tokens retain their legacy contract;
           the stream and knowledge tokens must be independent. */
        if(i>=R2_CI_PREPARED_STREAM_TOKEN)
            for(size_t j=0;j<i;j++) if(!memcmp(m->token[i],m->token[j],16)) return 0;
    }
    return 1;
}
static inline int r2_ci_prepared_take(const char **p,size_t *left,const char *literal)
{
    size_t n=strlen(literal);
    if(*left<n || memcmp(*p,literal,n)) return -1;
    *p+=n;*left-=n;return 0;
}
static inline int r2_ci_prepared_hex_digit(unsigned char c)
{return c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:-1;}
static inline int r2_ci_prepared_hex(const char **p,size_t *left,unsigned char *out,size_t n)
{
    if(n>*left/2) return -1;
    for(size_t i=0;i<n;i++) {
        int hi=r2_ci_prepared_hex_digit((unsigned char)(*p)[2*i]);
        int lo=r2_ci_prepared_hex_digit((unsigned char)(*p)[2*i+1]);
        if(hi<0 || lo<0) return -1;
        out[i]=(unsigned char)((hi<<4)|lo);
    }
    *p+=2*n;*left-=2*n;return 0;
}
/* Python manifest_bytes uses sorted keys, lower-case hex, default JSON
 * separators and one final newline. Reject noncanonical bytes and all
 * unknown formats; never accept a witness inferred from a candidate DB. */
static inline int r2_ci_prepared_manifest_decode(const char *p,size_t left,R2CIPreparedManifest *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedManifest){0};
    if(!p) return -1;
    R2CIPreparedManifest m={0};
    if(r2_ci_prepared_take(&p,&left,"{\"catalogs\": {\"episodic\": \"") ||
        r2_ci_prepared_hex(&p,&left,m.catalog[0],32) ||
        r2_ci_prepared_take(&p,&left,"\", \"knowledge\": \"") ||
        r2_ci_prepared_hex(&p,&left,m.catalog[1],32) ||
        r2_ci_prepared_take(&p,&left,"\"}, \"delivery\": [\"")) return -1;
    for(size_t i=0;i<R2_CI_PREPARED_TOKENS;i++)
        if(r2_ci_prepared_hex(&p,&left,m.token[i],16) ||
            r2_ci_prepared_take(&p,&left,"\", \"")) return -1;
    if(r2_ci_prepared_hex(&p,&left,m.schema,32) ||
        r2_ci_prepared_take(&p,&left,"\", \"") ||
        r2_ci_prepared_hex(&p,&left,m.base,32) ||
        r2_ci_prepared_take(&p,&left,"\"], \"format\": 3, \"placement\": \"") ||
        r2_ci_prepared_hex(&p,&left,m.placement,16) ||
        r2_ci_prepared_take(&p,&left,"\"}\n") || left || !r2_ci_prepared_manifest_valid(&m)) return -1;
    *out=m;return 0;
}

/* The physical catalog encoding is the existing C/Python single-file
 * layout hash: ordered text fields with unsigned big-endian lengths. */
static inline int r2_ci_prepared_hash_text(EVP_MD_CTX *ctx,sqlite3_stmt *st,int col)
{
    if(sqlite3_column_type(st,col)!=SQLITE_TEXT) return 0;
    const unsigned char *p=sqlite3_column_text(st,col);
    int n=sqlite3_column_bytes(st,col);
    if(!p || n<0) return 0;
    unsigned char length[8]={0};uint64_t v=(uint64_t)n;
    for(int j=7;j>=0;j--) {length[j]=(unsigned char)v;v>>=8;}
    return EVP_DigestUpdate(ctx,length,sizeof(length))==1 && EVP_DigestUpdate(ctx,p,(size_t)n)==1;
}
static inline int r2_ci_prepared_hash_query(sqlite3 *db,EVP_MD_CTX *ctx,const char *sql,int cols)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL),ok=1;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        for(int i=0;ok && i<cols;i++) ok=r2_ci_prepared_hash_text(ctx,st,i);
        if(!ok) break;
    }
    return sqlite3_finalize(st)==SQLITE_OK && ok && rc==SQLITE_DONE;
}
static inline int r2_ci_prepared_text(sqlite3_stmt *st,int col,const char *p)
{
    if(sqlite3_column_type(st,col)!=SQLITE_TEXT || sqlite3_column_bytes(st,col)!=(int)strlen(p)) return 0;
    const unsigned char *v=sqlite3_column_text(st,col);
    return v && !memcmp(v,p,strlen(p));
}

/* The physical hash already visits the exact names and SQL of every
 * noninternal object. Check role exclusions and the exact mirror guards
 * in that same pinned read, without changing the sealed hash encoding
 * or the separate creation-order hash. No schema proof is cached. */
typedef struct {const char *name,*sql;} R2CIPreparedMirrorProgram;
#define R2_CI_PREPARED_MIRROR(table,action,lower) \
    {#table "_" #lower "_projection_only", \
     "CREATE TRIGGER " #table "_" #lower "_projection_only BEFORE " #action " ON " #table " " \
     "WHEN r2_ci_apply_projection_v1() IS NOT 1 " \
     "BEGIN SELECT RAISE(ABORT,'canonical mirror belongs to projection'); END"}
static const R2CIPreparedMirrorProgram r2_ci_prepared_mirrors[]={
    R2_CI_PREPARED_MIRROR(ci_owner_probe,DELETE,delete),
    R2_CI_PREPARED_MIRROR(ci_owner_probe,INSERT,insert),
    R2_CI_PREPARED_MIRROR(ci_owner_probe,UPDATE,update),
    R2_CI_PREPARED_MIRROR(ci_ref,DELETE,delete),
    R2_CI_PREPARED_MIRROR(ci_ref,INSERT,insert),
    R2_CI_PREPARED_MIRROR(ci_ref,UPDATE,update),
    R2_CI_PREPARED_MIRROR(ci_source_revision,DELETE,delete),
    R2_CI_PREPARED_MIRROR(ci_source_revision,INSERT,insert),
    R2_CI_PREPARED_MIRROR(ci_source_revision,UPDATE,update)
};
#undef R2_CI_PREPARED_MIRROR
static inline int r2_ci_prepared_hash_physical(sqlite3 *db,EVP_MD_CTX *ctx,int role)
{
    const char *forbidden=role==R2_CI_PREPARED_EPISODIC?"r2_ci_projection_ack_v1":
        role==R2_CI_PREPARED_KNOWLEDGE?"r2_ci_projection_target_v1":NULL;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,
        "SELECT type,name,tbl_name,sql FROM main.sqlite_schema "
        "WHERE name NOT GLOB 'sqlite_*' ORDER BY type,name;",-1,&st,NULL),ok=1;
    unsigned seen=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        for(int i=0;ok && i<4;i++) ok=r2_ci_prepared_hash_text(ctx,st,i);
        if(!ok || (forbidden && r2_ci_prepared_text(st,1,forbidden))) {ok=0;break;}
        if(role==R2_CI_PREPARED_KNOWLEDGE && r2_ci_prepared_text(st,0,"trigger")) {
            const unsigned char *name=sqlite3_column_text(st,1);
            int bytes=sqlite3_column_bytes(st,1);
            if(!name || bytes<0) {ok=0;break;}
            for(size_t i=0;i<sizeof(r2_ci_prepared_mirrors)/sizeof(r2_ci_prepared_mirrors[0]);i++) {
                const R2CIPreparedMirrorProgram *guard=&r2_ci_prepared_mirrors[i];
                size_t n=strlen(guard->name);
                if((size_t)bytes!=n || memcmp(name,guard->name,n)) continue;
                unsigned bit=1u<<i;
                if((seen&bit) || !r2_ci_prepared_text(st,3,guard->sql)) ok=0;
                else seen|=bit;
                break;
            }
        }
        if(!ok) break;
    }
    return sqlite3_finalize(st)==SQLITE_OK && ok && rc==SQLITE_DONE &&
        (role!=R2_CI_PREPARED_KNOWLEDGE || seen==0x1ffu);
}
static inline int r2_ci_prepared_catalog_hash_role(sqlite3 *db,unsigned char out[32],int role)
{
    if(!db || !out || sqlite3_get_autocommit(db)) return -1;
    static const char layout_tag[]="R2-CI-layout-catalog-v1",split_tag[]="R2-CI-split-catalog-v1";
    unsigned char physical[32],actual[32];unsigned int n=0;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        EVP_DigestUpdate(ctx,layout_tag,sizeof(layout_tag)-1)==1 &&
        r2_ci_prepared_hash_physical(db,ctx,role) &&
        EVP_DigestFinal_ex(ctx,physical,&n)==1 && n==32 &&
        EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        EVP_DigestUpdate(ctx,split_tag,sizeof(split_tag))==1 &&
        EVP_DigestUpdate(ctx,physical,sizeof(physical))==1 &&
        r2_ci_prepared_hash_query(db,ctx,"SELECT name FROM main.sqlite_schema WHERE type='trigger' "
            "ORDER BY tbl_name,rowid;",1) && EVP_DigestFinal_ex(ctx,actual,&n)==1 && n==32;
    EVP_MD_CTX_free(ctx);
    if(!ok) return -1;
    memcpy(out,actual,32);return 0;
}
static inline int r2_ci_prepared_catalog_hash(sqlite3 *db,unsigned char out[32])
{return r2_ci_prepared_catalog_hash_role(db,out,-1);}
static inline int r2_ci_prepared_blob(sqlite3_stmt *st,int col,const unsigned char *p,int n)
{
    if(sqlite3_column_type(st,col)!=SQLITE_BLOB || sqlite3_column_bytes(st,col)!=n) return 0;
    const void *v=sqlite3_column_blob(st,col);
    return v && !memcmp(v,p,(size_t)n);
}
static inline int r2_ci_prepared_int(sqlite3_stmt *st,int col,int64_t v)
{return sqlite3_column_type(st,col)==SQLITE_INTEGER && sqlite3_column_int64(st,col)==v;}
static inline int r2_ci_prepared_scalar(sqlite3 *db,const char *sql,int64_t v)
{
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW && r2_ci_prepared_int(st,0,v) && sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok;
}
static inline int r2_ci_prepared_mirror_programs(sqlite3 *db)
{
    /* These arrays follow binary name order. Check all nine programs in
       one schema scan, independently of the externally sealed catalog. */
    static const char *const tables[]={"ci_owner_probe","ci_ref","ci_source_revision"};
    static const char *const actions[]={"DELETE","INSERT","UPDATE"},*const lower[]={"delete","insert","update"};
    char names[9][96];
    for(size_t i=0;i<9;i++) {
        int n=snprintf(names[i],sizeof(names[i]),"%s_%s_projection_only",tables[i/3],lower[i%3]);
        if(n<0 || (size_t)n>=sizeof(names[i])) return -1;
    }
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT name,sql FROM main.sqlite_schema WHERE type='trigger' "
        "AND name IN(?1,?2,?3,?4,?5,?6,?7,?8,?9) ORDER BY name COLLATE BINARY;",-1,&st,NULL);
    for(size_t i=0;rc==SQLITE_OK && i<9;i++)
        rc=sqlite3_bind_text(st,(int)i+1,names[i],-1,SQLITE_STATIC);
    int ok=rc==SQLITE_OK;
    for(size_t i=0;ok && i<9;i++) {
        char sql[512];
        int n=snprintf(sql,sizeof(sql),"CREATE TRIGGER %s BEFORE %s ON %s "
            "WHEN r2_ci_apply_projection_v1() IS NOT 1 "
            "BEGIN SELECT RAISE(ABORT,'canonical mirror belongs to projection'); END",
            names[i],actions[i%3],tables[i/3]);
        ok=n>=0 && (size_t)n<sizeof(sql) && sqlite3_step(st)==SQLITE_ROW &&
            r2_ci_prepared_text(st,0,names[i]) && r2_ci_prepared_text(st,1,sql);
    }
    if(ok) ok=sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}
static inline int r2_ci_prepared_tokens(sqlite3 *db,const char *sql,const R2CIPreparedManifest *m,
    size_t first,size_t count)
{
    if(first>R2_CI_PREPARED_TOKENS || count>R2_CI_PREPARED_TOKENS-first) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW;
    for(size_t i=0;ok && i<count;i++) ok=r2_ci_prepared_blob(st,(int)i,m->token[first+i],16);
    if(ok) ok=sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}
/* Verify the external placement, full physical catalog, connection flags,
 * source lineage and role-local cursor identity in one owned snapshot.
 * No writes, transactions, recovery, or claim of freshness are made. */
static inline int r2_ci_prepared_role_identity_tx(sqlite3 *db,const R2CIPreparedManifest *m,
    int role,R2CIPreparedCursor *out)
{
    if(!out) return -1;
    *out=(R2CIPreparedCursor){0};
    if(!db || sqlite3_get_autocommit(db) || !r2_ci_prepared_manifest_valid(m) ||
        (role!=R2_CI_PREPARED_EPISODIC && role!=R2_CI_PREPARED_KNOWLEDGE)) return -1;
    int source=role==R2_CI_PREPARED_EPISODIC;
    if(!r2_ci_prepared_scalar(db,"PRAGMA main.application_id;",source?1379021641:0x5232434B) ||
        !r2_ci_prepared_scalar(db,"PRAGMA main.user_version;",1) ||
        !r2_ci_prepared_scalar(db,"PRAGMA foreign_keys;",1) ||
        !r2_ci_prepared_scalar(db,"PRAGMA recursive_triggers;",1) ||
        !r2_ci_prepared_scalar(db,"SELECT count(*) FROM pragma_database_list WHERE name NOT IN('main','temp');",0) ||
        !r2_ci_prepared_scalar(db,"SELECT count(*) FROM temp.sqlite_schema;",0)) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,
        "SELECT id,placement,role FROM main.r2_ci_split_role_v1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW && r2_ci_prepared_int(st,0,1) && r2_ci_prepared_blob(st,1,m->placement,16) &&
        r2_ci_prepared_text(st,2,source?"episodic":"knowledge") && sqlite3_step(st)==SQLITE_DONE;
    unsigned char actual[32];
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok || r2_ci_prepared_catalog_hash_role(db,actual,role) ||
        memcmp(actual,m->catalog[role],32)) return -1;
    if(source) {
        if(r2_ci_prepared_tokens(db,"SELECT workspace,queue,target,journal FROM main.ci_runtime_set_v1;",m,0,4) ||
            r2_ci_prepared_tokens(db,"SELECT token FROM main.ci_consolidation_meta WHERE id=1;",m,R2_CI_PREPARED_TARGET_TOKEN,1) ||
            r2_ci_prepared_tokens(db,"SELECT token FROM main.ci_change_meta WHERE id=1;",m,R2_CI_PREPARED_JOURNAL_TOKEN,1) ||
            r2_ci_prepared_tokens(db,"SELECT workspace,queue,target,journal,stream FROM main.r2_ci_projection_source_v1 WHERE id=1;",m,0,5)) return -1;
    }
    st=NULL;rc=sqlite3_prepare_v2(db,source?
        "SELECT id,workspace,queue,target,journal,stream,knowledge,schema_hash,base_hash,after_id,digest FROM main.r2_ci_projection_group_ack_v1;":
        "SELECT id,workspace,queue,target,journal,stream,knowledge,schema_hash,base_hash,after_id,digest FROM main.r2_ci_projection_group_target_v1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=rc==SQLITE_ROW && r2_ci_prepared_int(st,0,1);
    for(size_t i=0;ok && i<R2_CI_PREPARED_TOKENS;i++) ok=r2_ci_prepared_blob(st,(int)i+1,m->token[i],16);
    R2CIPreparedCursor cursor={0};
    if(ok) ok=r2_ci_prepared_blob(st,7,m->schema,32) && r2_ci_prepared_blob(st,8,m->base,32) &&
        sqlite3_column_type(st,9)==SQLITE_INTEGER && sqlite3_column_int64(st,9)>=0 &&
        sqlite3_column_type(st,10)==SQLITE_BLOB && sqlite3_column_bytes(st,10)==32 && sqlite3_column_blob(st,10);
    if(ok) {
        cursor.after=sqlite3_column_int64(st,9);
        memcpy(cursor.digest,sqlite3_column_blob(st,10),32);
        ok=(cursor.after || !memcmp(cursor.digest,m->base,32)) && sqlite3_step(st)==SQLITE_DONE;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || !ok) return -1;
    *out=cursor;return 0;
}
#endif
