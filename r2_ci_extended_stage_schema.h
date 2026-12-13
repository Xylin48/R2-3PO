#ifndef R2_CI_EXTENDED_STAGE_SCHEMA_H
#define R2_CI_EXTENDED_STAGE_SCHEMA_H
#include "r2_ci_episode_sqlite.h"

/* Per-manifest mutation fence. Old executables can still write their
 * original rows; additive triggers track those writes too. */
#define R2_CI_STAGE_BUMP(KEY) \
    "INSERT INTO ci_extended_stage_epoch_v1(manifest,serial) VALUES(" KEY ",1) " \
    "ON CONFLICT(manifest) DO UPDATE SET serial=serial+1;"
#define R2_CI_STAGE_MUTATIONS(TABLE,KEY) \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_stage_epoch_i_v1 AFTER INSERT ON " TABLE \
    " BEGIN " R2_CI_STAGE_BUMP("new." KEY) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_stage_epoch_u_v1 AFTER UPDATE ON " TABLE \
    " BEGIN " R2_CI_STAGE_BUMP("old." KEY) R2_CI_STAGE_BUMP("new." KEY) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." TABLE "_stage_epoch_d_v1 AFTER DELETE ON " TABLE \
    " BEGIN " R2_CI_STAGE_BUMP("old." KEY) " END;"

/* Isolated provenance sidecars. No result/intent foreign key is created
 * by staging. Each digest identifies an exact pre-decision manifest. */
static inline int r2_ci_extended_stage_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_extended_manifest_v1("
        "id BLOB PRIMARY KEY NOT NULL CHECK(length(id)=32),header BLOB NOT NULL,"
        "position INTEGER NOT NULL DEFAULT 0 CHECK(position>=0),cursor BLOB,checksum BLOB,seal BLOB,"
        "CHECK((position=0 AND cursor IS NULL AND checksum IS NULL AND seal IS NULL) OR "
        "(position>0 AND cursor IS NOT NULL AND length(checksum)=32 AND checksum IS NOT NULL)),"
        "CHECK(seal IS NULL OR length(seal)=32)) WITHOUT ROWID;"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_frame_v1("
        "manifest BLOB NOT NULL REFERENCES ci_extended_manifest_v1(id),position INTEGER NOT NULL CHECK(position>0),"
        "kind INTEGER NOT NULL,source_ref INTEGER,generation BLOB,owner INTEGER,native_id INTEGER,page_end INTEGER,"
        "payload BLOB NOT NULL,PRIMARY KEY(manifest,position),UNIQUE(manifest,source_ref),"
        "UNIQUE(manifest,generation,owner,native_id),UNIQUE(manifest,page_end),"
        "CHECK((kind=1 AND source_ref IS NOT NULL AND source_ref>0 AND generation IS NOT NULL AND length(generation)=16 "
        "AND owner IS NOT NULL AND native_id IS NOT NULL AND native_id>0 AND page_end IS NULL) OR "
        "(kind=2 AND page_end IS NOT NULL AND page_end>0 AND source_ref IS NULL AND generation IS NULL "
        "AND owner IS NULL AND native_id IS NULL))) WITHOUT ROWID;",
        NULL,NULL,NULL)==SQLITE_OK;
    if(ok) ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_extended_verify_v1("
        "manifest BLOB PRIMARY KEY NOT NULL REFERENCES ci_extended_manifest_v1(id),position INTEGER NOT NULL,"
        "cursor BLOB NOT NULL,checksum BLOB NOT NULL CHECK(length(checksum)=32),"
        "verified INTEGER NOT NULL CHECK(verified IN(0,1))) WITHOUT ROWID;"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_stage_epoch_v1("
        "manifest BLOB PRIMARY KEY NOT NULL CHECK(typeof(manifest)='blob' AND length(manifest)=32),"
        "serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0)) WITHOUT ROWID;"
        R2_CI_STAGE_MUTATIONS("ci_extended_manifest_v1","id")
        R2_CI_STAGE_MUTATIONS("ci_extended_frame_v1","manifest"),
        NULL,NULL,NULL)==SQLITE_OK;
    if(ok) ok=sqlite3_exec(db,
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_verify_header_i_v1 AFTER INSERT ON ci_extended_manifest_v1 "
        "BEGIN DELETE FROM ci_extended_verify_v1 WHERE manifest=new.id; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_frame_integer_i_v1 BEFORE INSERT ON ci_extended_frame_v1 "
        "WHEN typeof(new.position)<>'integer' OR typeof(new.kind)<>'integer' OR "
        "(new.kind=1 AND (typeof(new.source_ref)<>'integer' OR typeof(new.owner)<>'integer' OR typeof(new.native_id)<>'integer')) OR "
        "(new.kind=2 AND typeof(new.page_end)<>'integer') "
        "BEGIN SELECT RAISE(ABORT,'invalid frame identity type'); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_frame_integer_u_v1 BEFORE UPDATE ON ci_extended_frame_v1 "
        "WHEN typeof(new.position)<>'integer' OR typeof(new.kind)<>'integer' OR "
        "(new.kind=1 AND (typeof(new.source_ref)<>'integer' OR typeof(new.owner)<>'integer' OR typeof(new.native_id)<>'integer')) OR "
        "(new.kind=2 AND typeof(new.page_end)<>'integer') "
        "BEGIN SELECT RAISE(ABORT,'invalid frame identity type'); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_verify_frame_i AFTER INSERT ON ci_extended_frame_v1 "
        "BEGIN DELETE FROM ci_extended_verify_v1 WHERE manifest=new.manifest; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_verify_frame_d AFTER DELETE ON ci_extended_frame_v1 "
        "BEGIN DELETE FROM ci_extended_verify_v1 WHERE manifest=old.manifest; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_verify_frame_u AFTER UPDATE ON ci_extended_frame_v1 "
        "BEGIN DELETE FROM ci_extended_verify_v1 WHERE manifest IN(old.manifest,new.manifest); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_verify_header_u AFTER UPDATE ON ci_extended_manifest_v1 "
        "BEGIN DELETE FROM ci_extended_verify_v1 WHERE manifest IN(old.id,new.id); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_verify_header_d AFTER DELETE ON ci_extended_manifest_v1 "
        "BEGIN DELETE FROM ci_extended_verify_v1 WHERE manifest=old.id; END;",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}
#undef R2_CI_STAGE_MUTATIONS
#undef R2_CI_STAGE_BUMP
#endif
