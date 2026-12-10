#ifndef R2_CI_EXTENDED_STAGE_SCHEMA_H
#define R2_CI_EXTENDED_STAGE_SCHEMA_H
#include "r2_ci_episode_sqlite.h"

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
#endif
