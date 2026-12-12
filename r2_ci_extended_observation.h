#ifndef R2_CI_EXTENDED_OBSERVATION_H
#define R2_CI_EXTENDED_OBSERVATION_H
#include "r2_ci_extended_stage.h"

#define R2_CI_OBSERVATION_GUARD(ROW) \
    "INSERT INTO ci_extended_delivery_epoch_v1(manifest,serial) VALUES(" ROW ".manifest,1) " \
    "ON CONFLICT(manifest) DO UPDATE SET serial=serial+1;"
#define R2_CI_OBSERVATION_FROZEN(ROW) \
    "SELECT CASE WHEN EXISTS(SELECT 1 FROM ci_extended_delivery_proof_v1 WHERE manifest=" ROW ".manifest) " \
    "THEN RAISE(ABORT,'published delivery observation') END;"

static inline int r2_ci_extended_observation_init(sqlite3 *db)
{
    if(!sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_extended_delivery_epoch_v1("
        "manifest BLOB PRIMARY KEY NOT NULL REFERENCES ci_extended_manifest_v1(id),"
        "serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0)) WITHOUT ROWID;"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_delivery_source_v1("
        "manifest BLOB NOT NULL,position INTEGER NOT NULL,observation INTEGER NOT NULL,"
        "revision INTEGER NOT NULL CHECK(revision>0 AND observation>=revision),"
        "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),"
        "PRIMARY KEY(manifest,position),FOREIGN KEY(manifest,position) REFERENCES ci_extended_frame_v1(manifest,position)) WITHOUT ROWID;"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_delivery_proof_v1("
        "manifest BLOB PRIMARY KEY NOT NULL REFERENCES ci_extended_result_v1(manifest),"
        "serial INTEGER NOT NULL,sources INTEGER NOT NULL CHECK(sources>0),"
        "chain BLOB NOT NULL CHECK(length(chain)=32),proof BLOB NOT NULL CHECK(length(proof)=32)) WITHOUT ROWID;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_i AFTER INSERT ON ci_extended_delivery_source_v1 BEGIN "
        R2_CI_OBSERVATION_FROZEN("new") R2_CI_OBSERVATION_GUARD("new") "END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_u AFTER UPDATE ON ci_extended_delivery_source_v1 BEGIN "
        R2_CI_OBSERVATION_FROZEN("old") R2_CI_OBSERVATION_FROZEN("new")
        R2_CI_OBSERVATION_GUARD("old") "END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_d AFTER DELETE ON ci_extended_delivery_source_v1 BEGIN "
        R2_CI_OBSERVATION_FROZEN("old") R2_CI_OBSERVATION_GUARD("old") "END;"
        /* Frame kind 1 is the existing source-frame wire/schema
           identity; synthesis pages are not native observations. */
        "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_frame_i_v2 BEFORE INSERT ON ci_extended_delivery_source_v1 "
        "WHEN typeof(new.position)<>'integer' OR new.position<=0 OR "
        "typeof(new.observation)<>'integer' OR typeof(new.revision)<>'integer' OR "
        "NOT EXISTS(SELECT 1 FROM ci_extended_frame_v1 WHERE manifest=new.manifest "
        "AND position=new.position AND kind=1) "
        "BEGIN SELECT RAISE(ABORT,'delivery observation requires source frame'); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_frame_u_v2 BEFORE UPDATE ON ci_extended_delivery_source_v1 "
        "WHEN typeof(new.position)<>'integer' OR new.position<=0 OR "
        "typeof(new.observation)<>'integer' OR typeof(new.revision)<>'integer' OR "
        "NOT EXISTS(SELECT 1 FROM ci_extended_frame_v1 WHERE manifest=new.manifest "
        "AND position=new.position AND kind=1) "
        "BEGIN SELECT RAISE(ABORT,'delivery observation requires source frame'); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_key BEFORE UPDATE OF manifest,position "
        "ON ci_extended_delivery_source_v1 BEGIN SELECT RAISE(ABORT,'immutable delivery source identity'); END;"
        /* REPLACE may bypass the ordinary delete trigger when
           recursive triggers are disabled. Reject the occupied key
           before SQLite resolves its uniqueness conflict. */
        "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_proof_i BEFORE INSERT ON ci_extended_delivery_proof_v1 "
        "WHEN EXISTS(SELECT 1 FROM ci_extended_delivery_proof_v1 WHERE manifest=new.manifest) "
        "BEGIN SELECT RAISE(ABORT,'immutable delivery proof'); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_proof_u BEFORE UPDATE ON ci_extended_delivery_proof_v1 "
        "BEGIN SELECT RAISE(ABORT,'immutable delivery proof'); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_proof_d BEFORE DELETE ON ci_extended_delivery_proof_v1 "
        "BEGIN SELECT RAISE(ABORT,'immutable delivery proof'); END;",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}
#undef R2_CI_OBSERVATION_GUARD
#undef R2_CI_OBSERVATION_FROZEN

static inline int r2_ci_extended_observation_epoch(sqlite3 *db,const unsigned char id[32],int64_t *out)
{
    *out=0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT serial FROM main.ci_extended_delivery_epoch_v1 WHERE manifest=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        *out=sqlite3_column_int64(st,0);
        rc=*out>0 && sqlite3_column_type(st,0)==SQLITE_INTEGER?sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* A legacy/damaged store may already contain an observation on a
 * non-source frame. Check the interval ending at this exact position
 * during the ordinary sweep. A damaged REAL ordinal (such as 1.5)
 * must not fall between two otherwise valid integer frame visits. */
static inline int r2_ci_extended_observation_absent_tx(sqlite3 *db,const unsigned char id[32],int64_t position)
{
    if(position<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT 1 FROM main.ci_extended_delivery_source_v1 "
        "WHERE manifest=?1 AND position>?2 AND position<=?3 LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,position-1);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,position);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* Separate indexed range probes also reject legacy orphan positions
 * outside the verified frame extent, even with foreign keys disabled.
 * Together with exact source readback and non-source absence, these
 * establish complete delivery membership without a final full scan. */
static inline int r2_ci_extended_observation_extent_tx(sqlite3 *db,const unsigned char id[32],int64_t through)
{
    if(through<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT EXISTS(SELECT 1 FROM main.ci_extended_delivery_source_v1 "
        "WHERE manifest=?1 AND position<1) OR EXISTS(SELECT 1 FROM main.ci_extended_delivery_source_v1 "
        "WHERE manifest=?1 AND position>?2);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,through);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER &&
        sqlite3_column_int(st,0)==0 && sqlite3_step(st)==SQLITE_DONE;
    return sqlite3_finalize(st)==SQLITE_OK && ok?0:-1;
}

/* Verify the actual stored observation, not just its epoch increment.
 * A trigger that substitutes a different row with the same net
 * mutation count must not authenticate the native reader's receipt. */
static inline int r2_ci_extended_observation_exact_tx(sqlite3 *db,const unsigned char id[32],int64_t position,
    const R2CIRevision *now)
{
    if(position<=0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT position,observation,revision,digest FROM main.ci_extended_delivery_source_v1 "
        "WHERE manifest=?1 AND position>?2 AND position<=?3 ORDER BY position LIMIT 2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,position-1);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,position);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int exact=0;
    if(rc==SQLITE_ROW) {
        unsigned char digest[32];
        exact=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_int64(st,0)==position &&
            sqlite3_column_type(st,1)==SQLITE_INTEGER && sqlite3_column_int64(st,1)==now->observation &&
            sqlite3_column_type(st,2)==SQLITE_INTEGER && sqlite3_column_int64(st,2)==now->revision &&
            !r2_ci_extended_blob(st,3,digest,32) && !memcmp(digest,now->digest,32);
        rc=sqlite3_step(st);
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && exact?0:-1;
}

/* The manifest frame already owns the native key. The delivery receipt
 * adds the exact revision observation returned by the fresh owner read. */
static inline int r2_ci_extended_observation_append(sqlite3 *db,const unsigned char id[32],int64_t position,
    const R2CIRevision *now,int64_t previous)
{
    if(!db || !id || !now || position<=0 || previous<0 || previous==INT64_MAX ||
        now->revision<=0 || now->observation<now->revision ||
        !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t serial=0;
    int ok=!r2_ci_extended_observation_epoch(db,id,&serial) && serial==previous;
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_extended_delivery_source_v1 "
        "(manifest,position,observation,revision,digest) VALUES(?1,?2,?3,?4,?5) "
        "ON CONFLICT(manifest,position) DO UPDATE SET observation=excluded.observation,"
        "revision=excluded.revision,digest=excluded.digest;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,position);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,now->observation);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,now->revision);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,now->digest,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1 &&
        !r2_ci_extended_observation_exact_tx(db,id,position,now) &&
        !r2_ci_extended_observation_epoch(db,id,&serial) && serial==previous+1;
    return r2_ci_finish(db,ok);
}

static inline int r2_ci_extended_delivery_hash(const char *tag,const unsigned char prior[32],
    const unsigned char binding[32],int64_t first,int64_t second,const unsigned char digest[32],
    unsigned char out[32])
{
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    unsigned int bytes=0;
    if(!ctx) return -1;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,strlen(tag)) && r2_ci_concept_hash_bytes(ctx,prior,32) &&
        r2_ci_concept_hash_bytes(ctx,binding,32) &&
        r2_ci_digest_u64(ctx,(uint64_t)first) && r2_ci_digest_u64(ctx,(uint64_t)second) &&
        r2_ci_concept_hash_bytes(ctx,digest,32) && EVP_DigestFinal_ex(ctx,out,&bytes)==1 && bytes==32;
    EVP_MD_CTX_free(ctx);
    return ok?0:-1;
}

static inline int r2_ci_extended_delivery_proof_exact_tx(sqlite3 *db,const unsigned char id[32],
    const unsigned char chain[32],const unsigned char proof[32],int64_t serial,int64_t sources)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT serial,sources,chain,proof FROM main.ci_extended_delivery_proof_v1 "
        "WHERE manifest=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int exact=0;
    if(rc==SQLITE_ROW) {
        unsigned char saved_chain[32],saved_proof[32];
        exact=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_int64(st,0)==serial &&
            sqlite3_column_type(st,1)==SQLITE_INTEGER && sqlite3_column_int64(st,1)==sources &&
            !r2_ci_extended_blob(st,2,saved_chain,32) && !memcmp(chain,saved_chain,32) &&
            !r2_ci_extended_blob(st,3,saved_proof,32) && !memcmp(proof,saved_proof,32);
        rc=sqlite3_step(st);
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && exact?0:-1;
}

static inline int r2_ci_extended_delivery_proof_tx(sqlite3 *db,const unsigned char id[32],
    const unsigned char operation[32],const unsigned char chain[32],int64_t serial,int64_t sources)
{
    unsigned char proof[32];
    int64_t stored=0;
    if(!db || !id || !operation || !chain || serial<=0 || sources<=0 || sources>serial ||
        sqlite3_get_autocommit(db) || r2_ci_extended_observation_epoch(db,id,&stored) || stored!=serial ||
        r2_ci_extended_delivery_hash("R2-CI-delivery-proof-v1",operation,id,serial,sources,chain,proof)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_extended_delivery_proof_v1 "
        "(manifest,serial,sources,chain,proof) VALUES(?1,?2,?3,?4,?5);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,serial);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,sources);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,4,chain,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,proof,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1 &&
        !r2_ci_extended_delivery_proof_exact_tx(db,id,chain,proof,serial,sources) &&
        !r2_ci_extended_observation_epoch(db,id,&stored) && stored==serial?0:-1;
}

/* Existing committed results predate this optional ledger. Once any
 * delivery observations exist, an exact terminal proof is required. */
static inline int r2_ci_extended_delivery_check_tx(sqlite3 *db,const unsigned char id[32],
    const unsigned char operation[32],int64_t sources)
{
    int64_t installed=0,serial=0;
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND "
        "name='ci_extended_delivery_proof_v1';",&installed)) return -1;
    if(!installed) return 0;
    if(r2_ci_extended_observation_epoch(db,id,&serial)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT serial,sources,chain,proof FROM main.ci_extended_delivery_proof_v1 "
        "WHERE manifest=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        unsigned char chain[32],proof[32],expected[32];
        int ok=serial>0 && sources>0 && sources<=serial &&
            sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_int64(st,0)==serial &&
            sqlite3_column_type(st,1)==SQLITE_INTEGER && sqlite3_column_int64(st,1)==sources &&
            !r2_ci_extended_blob(st,2,chain,32) && !r2_ci_extended_blob(st,3,proof,32) &&
            !r2_ci_extended_delivery_hash("R2-CI-delivery-proof-v1",operation,id,serial,sources,chain,expected) &&
            !memcmp(expected,proof,32);
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    } else if(rc==SQLITE_DONE) {
        /* The legacy exception requires actual absence of delivery
           evidence, not just absence of its epoch/proof metadata.
           A damaged store may retain source rows after losing both. */
        if(serial) rc=SQLITE_ERROR;
        else {
            rc=sqlite3_finalize(st);st=NULL;
            if(rc==SQLITE_OK) rc=sqlite3_prepare_v2(db,"SELECT 1 FROM main.ci_extended_delivery_source_v1 "
                "WHERE manifest=?1 LIMIT 1;",-1,&st,NULL);
            if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,id,32,SQLITE_STATIC);
            if(rc==SQLITE_OK) rc=sqlite3_step(st);
            if(rc==SQLITE_ROW) rc=SQLITE_ERROR;
        }
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}
#endif
