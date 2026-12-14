#ifndef R2_CI_EXTENDED_STAGE_H
#define R2_CI_EXTENDED_STAGE_H
#include "r2_ci_extended_wire.h"
#include "r2_ci_stage_sql.h"

typedef struct {
    R2CIExtendedManifest header;
    R2CIExtendedManifestCursor cursor;
    int64_t position;
    int sealed;
    unsigned char seal[32];
} R2CIExtendedStage;

static inline int r2_ci_stage_epoch_named(sqlite3 *db,R2CIStageNames names,const unsigned char id[32],int64_t *out)
{
    *out=0;
    sqlite3_stmt *q=NULL;
    int rc=r2_ci_stage_sql_prepare(db,names,R2_CI_STAGE_SQL_EPOCH,&q);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(q,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(q);
    if(rc==SQLITE_ROW) {
        *out=sqlite3_column_int64(q,0);
        rc=sqlite3_column_type(q,0)==SQLITE_INTEGER && *out>0?sqlite3_step(q):SQLITE_ERROR;
    }
    return sqlite3_finalize(q)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

static inline int r2_ci_stage_wire_column(sqlite3_stmt *st,int col,R2CIExtendedWire *w)
{
    int n=sqlite3_column_bytes(st,col);
    const void *bytes=sqlite3_column_blob(st,col);
    if(sqlite3_column_type(st,col)!=SQLITE_BLOB || n<=0 || (size_t)n>sizeof(w->bytes) || !bytes) return -1;
    memcpy(w->bytes,bytes,(size_t)n);
    w->limit=(size_t)n;w->at=0;w->reading=1;
    return 0;
}

/* The progress checksum binds a restart to the original header and position.
 * Independent verification below starts at the seed and ignores this cache. */
static inline int r2_ci_stage_checksum(const unsigned char id[32],int64_t position,
    const R2CIExtendedWire *cursor,unsigned char digest[32])
{
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    unsigned int n=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,"R2CI-stage-v1",13) &&
        r2_ci_concept_hash_bytes(ctx,id,32) && r2_ci_digest_u64(ctx,(uint64_t)position) &&
        r2_ci_concept_hash_bytes(ctx,cursor->bytes,cursor->at) &&
        EVP_DigestFinal_ex(ctx,digest,&n)==1 && n==32;
    EVP_MD_CTX_free(ctx);
    return ok?0:-1;
}

/* Return one for a validated header and resumable checkpoint, zero if absent. */
static inline int r2_ci_stage_load_named(sqlite3 *db,R2CIStageNames names,const unsigned char id[32],R2CIExtendedStage *out)
{
    sqlite3_stmt *st=NULL;
    int rc=r2_ci_stage_sql_prepare(db,names,R2_CI_STAGE_SQL_LOAD,&st);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    R2CIExtendedStage s={0};
    if(found) {
        R2CIExtendedWire w={0};
        int ok=!r2_ci_stage_wire_column(st,0,&w) && !r2_ci_wire_header(&w,&s.header) && w.at==w.limit &&
            !memcmp(id,s.header.digest,32) && !r2_ci_extended_manifest_cursor_init(&s.header,&s.cursor);
        s.position=sqlite3_column_int64(st,1);
        ok=ok && sqlite3_column_type(st,1)==SQLITE_INTEGER;
        if(ok && s.position>0) {
            unsigned char digest[32],saved[32];
            ok=!r2_ci_stage_wire_column(st,2,&w) && !r2_ci_wire_cursor(&w,&s.cursor) && w.at==w.limit &&
                !r2_ci_stage_checksum(id,s.position,&w,digest) && !r2_ci_extended_blob(st,3,saved,32) &&
                !memcmp(saved,digest,32);
        } else ok=ok && s.position==0 && sqlite3_column_type(st,2)==SQLITE_NULL &&
            sqlite3_column_type(st,3)==SQLITE_NULL;
        s.sealed=sqlite3_column_type(st,4)!=SQLITE_NULL;
        if(ok && s.sealed) {
            unsigned char expected[32];
            ok=!r2_ci_extended_blob(st,4,s.seal,32) &&
                !r2_ci_extended_manifest_seal(&s.header,&s.cursor,expected) && !memcmp(s.seal,expected,32);
        } else if(ok) ok=!r2_ci_extended_manifest_complete(&s.header,&s.cursor);
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *out=s;
    return found;
}

/* Initialize once, allowing exact replay without overwriting an existing row. */
static inline int r2_ci_stage_begin_named_tx(sqlite3 *db,R2CIStageNames names,const R2CIExtendedManifest *header)
{
    if(!db || !header) return -1;
    R2CIExtendedManifest m=*header;
    R2CIExtendedManifestCursor initial={0};
    R2CIExtendedWire w={.limit=sizeof(w.bytes)};
    if(r2_ci_extended_manifest_cursor_init(&m,&initial) || r2_ci_wire_header(&w,&m) ||
        sqlite3_get_autocommit(db) || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    int64_t before=0,after=0;
    int ok=!r2_ci_stage_epoch_named(db,names,m.digest,&before);
    sqlite3_stmt *st=NULL;
    int rc=ok?r2_ci_stage_sql_prepare(db,names,R2_CI_STAGE_SQL_BEGIN,&st):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,m.digest,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,w.bytes,(int)w.at,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    int added=sqlite3_changes(db);
    R2CIExtendedStage s={0};
    R2CIExtendedWire exact={.limit=sizeof(exact.bytes)};
    ok=ok && (added==0 || added==1) && r2_ci_stage_load_named(db,names,m.digest,&s)==1 &&
        (!added || (!s.position && !s.sealed)) &&
        !r2_ci_wire_header(&exact,&s.header) && exact.at==w.at &&
        !memcmp(exact.bytes,w.bytes,w.at) &&
        !r2_ci_stage_epoch_named(db,names,m.digest,&after) && after>=before && after-before==added;
    return ok?0:-1;
}

static inline int r2_ci_stage_begin_named(sqlite3 *db,R2CIStageNames names,const R2CIExtendedManifest *header)
{
    if(!db || !header || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    return r2_ci_finish(db,!r2_ci_stage_begin_named_tx(db,names,header));
}

/* Validate the SQL identity independently against the exchanged record. */
static inline int r2_ci_stage_read_named(sqlite3 *db,R2CIStageNames names,const unsigned char id[32],int64_t position,
    R2CIExtendedFrame *out)
{
    if(position<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=r2_ci_stage_sql_prepare(db,names,R2_CI_STAGE_SQL_READ,&st);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,position-1);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,position);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    R2CIExtendedFrame f={0};
    if(found) {
        R2CIExtendedWire w={0};
        int ok=!r2_ci_stage_wire_column(st,6,&w) && !r2_ci_wire_frame(&w,&f) && w.at==w.limit &&
            sqlite3_column_type(st,7)==SQLITE_INTEGER && sqlite3_column_int64(st,7)==position &&
            sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_int64(st,0)==(int64_t)f.kind;
        if(ok && f.kind==R2_CI_MANIFEST_SOURCE) {
            R2CIInventoryItem *item=&f.data.source.item;
            unsigned char generation[16];
            ok=sqlite3_column_type(st,1)==SQLITE_INTEGER && sqlite3_column_type(st,3)==SQLITE_INTEGER &&
                sqlite3_column_type(st,4)==SQLITE_INTEGER &&
                sqlite3_column_int64(st,1)==item->ref && !r2_ci_extended_blob(st,2,generation,16) &&
                !memcmp(generation,item->key.generation.bytes,16) &&
                sqlite3_column_int64(st,3)==(int64_t)item->key.owner && sqlite3_column_int64(st,4)==item->key.id &&
                sqlite3_column_type(st,5)==SQLITE_NULL;
        } else if(ok) ok=sqlite3_column_type(st,5)==SQLITE_INTEGER &&
            sqlite3_column_int64(st,5)==f.data.synthesis.through &&
            sqlite3_column_type(st,1)==SQLITE_NULL && sqlite3_column_type(st,2)==SQLITE_NULL &&
            sqlite3_column_type(st,3)==SQLITE_NULL && sqlite3_column_type(st,4)==SQLITE_NULL;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *out=f;
    return found;
}

static inline int r2_ci_stage_insert_tx_named(sqlite3 *db,R2CIStageNames names,const unsigned char id[32],int64_t position,
    const R2CIExtendedFrame *f,const R2CIExtendedWire *wire)
{
    sqlite3_stmt *st=NULL;
    int rc=r2_ci_stage_sql_prepare(db,names,R2_CI_STAGE_SQL_INSERT_TX,&st);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,position);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,f->kind);
    if(f->kind==R2_CI_MANIFEST_SOURCE) {
        const R2CIInventoryItem *item=&f->data.source.item;
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,item->ref);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,item->key.generation.bytes,16,SQLITE_STATIC);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,6,item->key.owner);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,7,item->key.id);
    } else if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,8,f->data.synthesis.through);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,9,wire->bytes,(int)wire->at,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1?0:-1;
}

static inline int r2_ci_stage_save_tx_named(sqlite3 *db,R2CIStageNames names,R2CIExtendedStage *s)
{
    unsigned char checksum[32],seal[32];
    R2CIExtendedWire wire={.limit=sizeof(wire.bytes)};
    int complete=r2_ci_extended_manifest_complete(&s->header,&s->cursor);
    if(r2_ci_wire_cursor(&wire,&s->cursor) ||
        r2_ci_stage_checksum(s->header.digest,s->position,&wire,checksum) ||
        (complete && r2_ci_extended_manifest_seal(&s->header,&s->cursor,seal))) return -1;
    sqlite3_stmt *st=NULL;
    int rc=r2_ci_stage_sql_prepare(db,names,R2_CI_STAGE_SQL_SAVE_TX,&st);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,s->header.digest,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,s->position);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,wire.bytes,(int)wire.at,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,checksum,32,SQLITE_STATIC);
    if(rc==SQLITE_OK && complete) rc=sqlite3_bind_blob(st,5,seal,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1?0:-1;
}

/* 1 new frame, 0 byte-identical replay, -1 rejected. Commit the record,
 * progress and optional terminal receipt together, even at the destination. */
static inline int r2_ci_stage_append_expected_named_tx(sqlite3 *db,R2CIStageNames names,const unsigned char id[32],int64_t position,
    const R2CIExtendedFrame *frame,const unsigned char *expected_seal)
{
    if(!db || !id || !frame) return -1;
    R2CIExtendedFrame f=*frame;
    R2CIExtendedWire wire={.limit=sizeof(wire.bytes)};
    if(position<1 || r2_ci_wire_frame(&wire,&f) || sqlite3_get_autocommit(db) ||
        sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    R2CIExtendedStage s={0};
    int64_t before=0,after=0;
    int ok=!r2_ci_stage_epoch_named(db,names,id,&before) && r2_ci_stage_load_named(db,names,id,&s)==1,added=0;
    if(ok && position<=s.position) {
        R2CIExtendedWire existing={.limit=sizeof(existing.bytes)};
        ok=r2_ci_stage_read_named(db,names,id,position,&f)==1 && !r2_ci_wire_frame(&existing,&f) &&
            existing.at==wire.at && !memcmp(existing.bytes,wire.bytes,wire.at);
    } else if(ok) {
        ok=!s.sealed && position-1==s.position && !r2_ci_extended_manifest_accept(&s.header,frame,&s.cursor);
        if(ok && expected_seal && r2_ci_extended_manifest_complete(&s.header,&s.cursor)) {
            unsigned char seal[32];
            ok=!r2_ci_extended_manifest_seal(&s.header,&s.cursor,seal) && !memcmp(seal,expected_seal,32);
        }
        s.position=position;
        ok=ok && !r2_ci_stage_insert_tx_named(db,names,id,position,frame,&wire) && !r2_ci_stage_save_tx_named(db,names,&s);
        if(ok) {
            R2CIExtendedStage saved={0};
            R2CIExtendedWire exact={.limit=sizeof(exact.bytes)},wanted={.limit=sizeof(wanted.bytes)},
                actual={.limit=sizeof(actual.bytes)};
            ok=r2_ci_stage_read_named(db,names,id,position,&f)==1 && !r2_ci_wire_frame(&exact,&f) &&
                exact.at==wire.at && !memcmp(exact.bytes,wire.bytes,wire.at) &&
                r2_ci_stage_load_named(db,names,id,&saved)==1 && saved.position==position &&
                !r2_ci_wire_cursor(&wanted,&s.cursor) && !r2_ci_wire_cursor(&actual,&saved.cursor) &&
                wanted.at==actual.at && !memcmp(wanted.bytes,actual.bytes,wanted.at) &&
                !r2_ci_stage_epoch_named(db,names,id,&after) && after>=before && after-before==3;
        }
        added=ok;
    }
    return ok?added:-1;
}

static inline int r2_ci_stage_append_expected_named(sqlite3 *db,R2CIStageNames names,const unsigned char id[32],int64_t position,
    const R2CIExtendedFrame *frame,const unsigned char *expected_seal)
{
    if(!db || !id || !frame || position<1 || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_stage_append_expected_named_tx(db,names,id,position,frame,expected_seal);
    return r2_ci_finish(db,n>=0)?-1:n;
}

static inline int r2_ci_stage_append_named(sqlite3 *db,R2CIStageNames names,const unsigned char id[32],int64_t position,
    const R2CIExtendedFrame *frame)
{
    return r2_ci_stage_append_expected_named(db,names,id,position,frame,NULL);
}

/* The terminal extent is an indexed seek. A sparse extra row beyond the
 * declared tail must be rejected even when position+1 is absent. */
static inline int r2_ci_stage_extent_named(sqlite3 *db,R2CIStageNames names,const R2CIExtendedStage *s)
{
    sqlite3_stmt *st=NULL;
    int rc=r2_ci_stage_sql_prepare(db,names,R2_CI_STAGE_SQL_EXTENT,&st);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,s->header.digest,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW && s->position>0 && sqlite3_column_type(st,0)==SQLITE_INTEGER &&
        sqlite3_column_int64(st,0)==s->position && !sqlite3_column_int(st,1)) rc=sqlite3_step(st);
    else if(rc!=SQLITE_DONE || s->position!=0) rc=SQLITE_ERROR;
    /* A newly initialized stage has no frame yet. Only actual absence
       is valid at position zero; a stray zero/negative row is not. */
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

static inline int r2_ci_stage_verified_cursor_named(sqlite3 *db,R2CIStageNames names,const R2CIExtendedStage *s,
    int64_t *position,R2CIExtendedManifestCursor *cursor,int *verified)
{
    *position=0;*verified=0;
    if(!s->sealed || r2_ci_extended_manifest_cursor_init(&s->header,cursor)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=r2_ci_stage_sql_prepare(db,names,R2_CI_STAGE_SQL_VERIFIED_CURSOR,&st);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,s->header.digest,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        R2CIExtendedWire wire={0};
        unsigned char checksum[32],saved[32],seal[32];
        *position=sqlite3_column_int64(st,0);
        sqlite3_int64 stored_verified=sqlite3_column_int64(st,3);
        int ok=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,3)==SQLITE_INTEGER &&
            stored_verified==(*position==s->position) &&
            *position>0 && *position<=s->position && !r2_ci_stage_wire_column(st,1,&wire) &&
            !r2_ci_wire_cursor(&wire,cursor) && wire.at==wire.limit &&
            !r2_ci_stage_checksum(s->seal,*position,&wire,checksum) &&
            !r2_ci_extended_blob(st,2,saved,32) && !memcmp(checksum,saved,32) &&
            (!stored_verified || (!r2_ci_extended_manifest_seal(&s->header,cursor,seal) && !memcmp(seal,s->seal,32)));
        if(ok) *verified=(int)stored_verified;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

static inline int r2_ci_stage_verify_durable_named_tx(sqlite3 *db,R2CIStageNames names,const unsigned char id[32])
{
    if(!db || !id || sqlite3_get_autocommit(db) || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return -1;
    R2CIExtendedStage s={0};
    R2CIExtendedManifestCursor cursor={0};
    int64_t pos=0,epoch=0,after=0;int verified=0;
    int ok=!r2_ci_stage_epoch_named(db,names,id,&epoch) && r2_ci_stage_load_named(db,names,id,&s)==1 &&
        !r2_ci_stage_verified_cursor_named(db,names,&s,&pos,&cursor,&verified);
    if(!ok || verified) return ok?0:-1;
    R2CIExtendedFrame frame={0};
    unsigned char seal[32],checksum[32];
    R2CIExtendedWire wire={.limit=sizeof(wire.bytes)};
    ok=pos<s.position && r2_ci_stage_read_named(db,names,id,++pos,&frame)==1 &&
        !r2_ci_extended_manifest_accept(&s.header,&frame,&cursor) && !r2_ci_wire_cursor(&wire,&cursor) &&
        !r2_ci_stage_checksum(s.seal,pos,&wire,checksum);
    if(ok && pos==s.position)
        ok=!r2_ci_stage_extent_named(db,names,&s) && !r2_ci_extended_manifest_seal(&s.header,&cursor,seal) &&
            !memcmp(seal,s.seal,32);
    sqlite3_stmt *st=NULL;
    int rc=ok?r2_ci_stage_sql_prepare(db,names,R2_CI_STAGE_SQL_VERIFY_DURABLE,&st):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,pos);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,wire.bytes,(int)wire.at,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,checksum,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,5,pos==s.position);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if(ok) {
        R2CIExtendedManifestCursor saved={0};
        R2CIExtendedWire exact={.limit=sizeof(exact.bytes)};
        int64_t saved_pos=0;int saved_verified=0;
        ok=!r2_ci_stage_verified_cursor_named(db,names,&s,&saved_pos,&saved,&saved_verified) &&
            saved_pos==pos && saved_verified==(pos==s.position) &&
            !r2_ci_wire_cursor(&exact,&saved) && exact.at==wire.at &&
            !memcmp(exact.bytes,wire.bytes,wire.at) &&
            !r2_ci_stage_epoch_named(db,names,id,&after) && after==epoch;
    }
    return ok?1:-1;
}

static inline int r2_ci_stage_verify_durable_named(sqlite3 *db,R2CIStageNames names,const unsigned char id[32])
{
    if(!db || !id || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_stage_verify_durable_named_tx(db,names,id);
    return r2_ci_finish(db,n>=0)?-1:n;
}

/* Existing callers retain their original names and independent-file semantics.
 * Experimental callers must explicitly select the physical namespace. */
static inline int r2_ci_stage_epoch(sqlite3 *db,const unsigned char id[32],int64_t *out)
{
    return r2_ci_stage_epoch_named(db,R2_CI_STAGE_NAMES_LEGACY,id,out);
}

static inline int r2_ci_stage_load(sqlite3 *db,const unsigned char id[32],R2CIExtendedStage *out)
{
    return r2_ci_stage_load_named(db,R2_CI_STAGE_NAMES_LEGACY,id,out);
}

static inline int r2_ci_stage_begin(sqlite3 *db,const R2CIExtendedManifest *header)
{
    return r2_ci_stage_begin_named(db,R2_CI_STAGE_NAMES_LEGACY,header);
}

static inline int r2_ci_stage_read(sqlite3 *db,const unsigned char id[32],int64_t position,
    R2CIExtendedFrame *out)
{
    return r2_ci_stage_read_named(db,R2_CI_STAGE_NAMES_LEGACY,id,position,out);
}

static inline int r2_ci_stage_insert_tx(sqlite3 *db,const unsigned char id[32],int64_t position,
    const R2CIExtendedFrame *f,const R2CIExtendedWire *wire)
{
    return r2_ci_stage_insert_tx_named(db,R2_CI_STAGE_NAMES_LEGACY,id,position,f,wire);
}

static inline int r2_ci_stage_save_tx(sqlite3 *db,R2CIExtendedStage *s)
{
    return r2_ci_stage_save_tx_named(db,R2_CI_STAGE_NAMES_LEGACY,s);
}

static inline int r2_ci_stage_append_expected(sqlite3 *db,const unsigned char id[32],int64_t position,
    const R2CIExtendedFrame *frame,const unsigned char *expected_seal)
{
    return r2_ci_stage_append_expected_named(db,R2_CI_STAGE_NAMES_LEGACY,id,position,frame,expected_seal);
}

static inline int r2_ci_stage_append(sqlite3 *db,const unsigned char id[32],int64_t position,
    const R2CIExtendedFrame *frame)
{
    return r2_ci_stage_append_named(db,R2_CI_STAGE_NAMES_LEGACY,id,position,frame);
}

static inline int r2_ci_stage_extent(sqlite3 *db,const R2CIExtendedStage *s)
{
    return r2_ci_stage_extent_named(db,R2_CI_STAGE_NAMES_LEGACY,s);
}

static inline int r2_ci_stage_verified_cursor(sqlite3 *db,const R2CIExtendedStage *s,
    int64_t *position,R2CIExtendedManifestCursor *cursor,int *verified)
{
    return r2_ci_stage_verified_cursor_named(db,R2_CI_STAGE_NAMES_LEGACY,s,position,cursor,verified);
}

static inline int r2_ci_stage_verify_durable(sqlite3 *db,const unsigned char id[32])
{
    return r2_ci_stage_verify_durable_named(db,R2_CI_STAGE_NAMES_LEGACY,id);
}

/* Run a fresh verification from the seed against persisted bytes only.
 * Bind the namespace to the reader, not a fresh argument on each step.
 * The physical data/schema version fence remains conservative: any write
 * in the shared physical file can invalidate a namespaced reader. */
typedef struct {
    R2CIExtendedAuditStore snapshot;
    R2CIExtendedStage stage;
    R2CIExtendedManifestCursor cursor;
    int64_t position;
    R2CIStageNames names;
} R2CIExtendedStageReader;

static inline int r2_ci_stage_verify_begin_named(sqlite3 *db,R2CIStageNames names,
    const unsigned char id[32],R2CIExtendedStageReader *out)
{
    if(!out) return -1;
    *out=(R2CIExtendedStageReader){0};
    if((unsigned)names>R2_CI_STAGE_NAMES_INDEX || !id) return -1;
    R2CIExtendedStageReader r={.names=names};
    if(r2_ci_extended_audit_store(db,&r.snapshot)) return -1;
    int found=r2_ci_stage_load_named(db,names,id,&r.stage);
    if(found<0 || r2_ci_extended_audit_store_current(db,&r.snapshot)!=1) return -1;
    if(!found || !r.stage.sealed) return 0;
    if(r2_ci_extended_manifest_cursor_init(&r.stage.header,&r.cursor)) return -1;
    *out=r;
    return 1;
}

static inline int r2_ci_stage_verify_begin(sqlite3 *db,const unsigned char id[32],R2CIExtendedStageReader *out)
{
    return r2_ci_stage_verify_begin_named(db,R2_CI_STAGE_NAMES_LEGACY,id,out);
}

/* 1 verified one frame, 0 finished with the expected seal, -1 inconsistent. */
static inline int r2_ci_stage_verify_next_named(sqlite3 *db,R2CIExtendedStageReader *r)
{
    if(!r || (unsigned)r->names>R2_CI_STAGE_NAMES_INDEX ||
        r2_ci_extended_audit_store_current(db,&r->snapshot)!=1 || r->position==INT64_MAX) return -1;
    R2CIExtendedFrame f={0};
    int n=r2_ci_stage_read_named(db,r->names,r->stage.header.digest,r->position+1,&f);
    if(r2_ci_extended_audit_store_current(db,&r->snapshot)!=1) return -1;
    if(r->position==r->stage.position) {
        unsigned char seal[32];
        return n==0 && !r2_ci_stage_extent_named(db,r->names,&r->stage) &&
            !r2_ci_extended_manifest_seal(&r->stage.header,&r->cursor,seal) &&
            !memcmp(r->stage.seal,seal,32) &&
            r2_ci_extended_audit_store_current(db,&r->snapshot)==1?0:-1;
    }
    if(n!=1 || r2_ci_extended_manifest_accept(&r->stage.header,&f,&r->cursor)) return -1;
    r->position++;
    return 1;
}

static inline int r2_ci_stage_verify_next(sqlite3 *db,R2CIExtendedStageReader *r)
{
    return r && r->names==R2_CI_STAGE_NAMES_LEGACY?r2_ci_stage_verify_next_named(db,r):-1;
}

/* One selected-thread turn stages at most one dependency or synthesis.
 * Re-open the exact durable audit boundary each time, then recover the
 * exporter from the persisted prefix. Ordinary same-revision observations
 * can advance between frames. Previously staged observations stay exact. */
static inline int r2_ci_extended_stage_step(const R2CICoordinator *b,sqlite3 *work,sqlite3 *queue,
    sqlite3 *index,int64_t thread,int64_t version)
{
    R2CIExtendedManifestExport e={0};
    int ready=r2_ci_extended_manifest_export_begin(b,work,queue,index,thread,version,&e);
    if(ready!=1) return ready;
    R2CIExtendedStage s={0};
    int found=r2_ci_stage_load(work,e.header.digest,&s);
    if(found<0) return -1;
    if(!found) return r2_ci_stage_begin(work,&e.header)?-1:1;
    if(s.sealed) return r2_ci_stage_verify_durable(work,e.header.digest);
    e.cursor=s.cursor;
    e.scan.cursor=(R2CIInventoryCursor){.after=s.cursor.ref,.visited=s.cursor.visited};
    e.scan.assessed=s.cursor.roots;e.scan.mirrors=s.cursor.visited-s.cursor.roots;
    e.scan.assessment=s.cursor.assessment;e.scan.page=s.cursor.page;
    R2CIExtendedFrame f={0};
    if(s.position==INT64_MAX || r2_ci_extended_manifest_export_next(work,index,&e,&f)!=1) return -1;
    return r2_ci_stage_append(work,e.header.digest,s.position+1,&f);
}
#endif
