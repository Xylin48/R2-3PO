#ifndef R2_CI_EXTENDED_STAGE_SCHEMA_H
#define R2_CI_EXTENDED_STAGE_SCHEMA_H
#include "r2_ci_episode_sqlite.h"

/* All variants share one DDL definition. P is a compile-time literal;
 * only the fixed prefixes below are used, never a caller-supplied SQL name. */
#define R2_CI_STAGE_BUMP(P,KEY) \
    "INSERT INTO " P "ci_extended_stage_epoch_v1(manifest,serial) VALUES(" KEY ",1) " \
    "ON CONFLICT(manifest) DO UPDATE SET serial=serial+1;"
#define R2_CI_STAGE_MUTATIONS(P,TABLE,KEY) \
    "CREATE TRIGGER IF NOT EXISTS main." P TABLE "_stage_epoch_i_v1 AFTER INSERT ON " P TABLE \
    " BEGIN " R2_CI_STAGE_BUMP(P,"new." KEY) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." P TABLE "_stage_epoch_u_v1 AFTER UPDATE ON " P TABLE \
    " BEGIN " R2_CI_STAGE_BUMP(P,"old." KEY) R2_CI_STAGE_BUMP(P,"new." KEY) " END;" \
    "CREATE TRIGGER IF NOT EXISTS main." P TABLE "_stage_epoch_d_v1 AFTER DELETE ON " P TABLE \
    " BEGIN " R2_CI_STAGE_BUMP(P,"old." KEY) " END;"

#define R2_CI_STAGE_GROUP_1(P) \
    "CREATE TABLE IF NOT EXISTS main." P "ci_extended_manifest_v1(" \
    "id BLOB PRIMARY KEY NOT NULL CHECK(length(id)=32),header BLOB NOT NULL," \
    "position INTEGER NOT NULL DEFAULT 0 CHECK(position>=0),cursor BLOB,checksum BLOB,seal BLOB," \
    "CHECK((position=0 AND cursor IS NULL AND checksum IS NULL AND seal IS NULL) OR " \
    "(position>0 AND cursor IS NOT NULL AND length(checksum)=32 AND checksum IS NOT NULL))," \
    "CHECK(seal IS NULL OR length(seal)=32)) WITHOUT ROWID;" \
    "CREATE TABLE IF NOT EXISTS main." P "ci_extended_frame_v1(" \
    "manifest BLOB NOT NULL REFERENCES " P "ci_extended_manifest_v1(id),position INTEGER NOT NULL CHECK(position>0)," \
    "kind INTEGER NOT NULL,source_ref INTEGER,generation BLOB,owner INTEGER,native_id INTEGER,page_end INTEGER," \
    "payload BLOB NOT NULL,PRIMARY KEY(manifest,position),UNIQUE(manifest,source_ref)," \
    "UNIQUE(manifest,generation,owner,native_id),UNIQUE(manifest,page_end)," \
    "CHECK((kind=1 AND source_ref IS NOT NULL AND source_ref>0 AND generation IS NOT NULL AND length(generation)=16 " \
    "AND owner IS NOT NULL AND native_id IS NOT NULL AND native_id>0 AND page_end IS NULL) OR " \
    "(kind=2 AND page_end IS NOT NULL AND page_end>0 AND source_ref IS NULL AND generation IS NULL " \
    "AND owner IS NULL AND native_id IS NULL))) WITHOUT ROWID;"

#define R2_CI_STAGE_GROUP_2(P) \
    "CREATE TABLE IF NOT EXISTS main." P "ci_extended_verify_v1(" \
    "manifest BLOB PRIMARY KEY NOT NULL REFERENCES " P "ci_extended_manifest_v1(id),position INTEGER NOT NULL," \
    "cursor BLOB NOT NULL,checksum BLOB NOT NULL CHECK(length(checksum)=32)," \
    "verified INTEGER NOT NULL CHECK(verified IN(0,1))) WITHOUT ROWID;" \
    "CREATE TABLE IF NOT EXISTS main." P "ci_extended_stage_epoch_v1(" \
    "manifest BLOB PRIMARY KEY NOT NULL CHECK(typeof(manifest)='blob' AND length(manifest)=32)," \
    "serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0)) WITHOUT ROWID;" \
    R2_CI_STAGE_MUTATIONS(P,"ci_extended_manifest_v1","id") \
    R2_CI_STAGE_MUTATIONS(P,"ci_extended_frame_v1","manifest")

#define R2_CI_STAGE_GROUP_3(P) \
    "CREATE TRIGGER IF NOT EXISTS main." P "ci_extended_verify_header_i_v1 AFTER INSERT ON " P "ci_extended_manifest_v1 " \
    "BEGIN DELETE FROM " P "ci_extended_verify_v1 WHERE manifest=new.id; END;" \
    "CREATE TRIGGER IF NOT EXISTS main." P "ci_extended_frame_integer_i_v1 BEFORE INSERT ON " P "ci_extended_frame_v1 " \
    "WHEN typeof(new.position)<>'integer' OR typeof(new.kind)<>'integer' OR " \
    "(new.kind=1 AND (typeof(new.source_ref)<>'integer' OR typeof(new.owner)<>'integer' OR typeof(new.native_id)<>'integer')) OR " \
    "(new.kind=2 AND typeof(new.page_end)<>'integer') " \
    "BEGIN SELECT RAISE(ABORT,'invalid frame identity type'); END;" \
    "CREATE TRIGGER IF NOT EXISTS main." P "ci_extended_frame_integer_u_v1 BEFORE UPDATE ON " P "ci_extended_frame_v1 " \
    "WHEN typeof(new.position)<>'integer' OR typeof(new.kind)<>'integer' OR " \
    "(new.kind=1 AND (typeof(new.source_ref)<>'integer' OR typeof(new.owner)<>'integer' OR typeof(new.native_id)<>'integer')) OR " \
    "(new.kind=2 AND typeof(new.page_end)<>'integer') " \
    "BEGIN SELECT RAISE(ABORT,'invalid frame identity type'); END;" \
    "CREATE TRIGGER IF NOT EXISTS main." P "ci_extended_verify_frame_i AFTER INSERT ON " P "ci_extended_frame_v1 " \
    "BEGIN DELETE FROM " P "ci_extended_verify_v1 WHERE manifest=new.manifest; END;" \
    "CREATE TRIGGER IF NOT EXISTS main." P "ci_extended_verify_frame_d AFTER DELETE ON " P "ci_extended_frame_v1 " \
    "BEGIN DELETE FROM " P "ci_extended_verify_v1 WHERE manifest=old.manifest; END;" \
    "CREATE TRIGGER IF NOT EXISTS main." P "ci_extended_verify_frame_u AFTER UPDATE ON " P "ci_extended_frame_v1 " \
    "BEGIN DELETE FROM " P "ci_extended_verify_v1 WHERE manifest IN(old.manifest,new.manifest); END;" \
    "CREATE TRIGGER IF NOT EXISTS main." P "ci_extended_verify_header_u AFTER UPDATE ON " P "ci_extended_manifest_v1 " \
    "BEGIN DELETE FROM " P "ci_extended_verify_v1 WHERE manifest IN(old.id,new.id); END;" \
    "CREATE TRIGGER IF NOT EXISTS main." P "ci_extended_verify_header_d AFTER DELETE ON " P "ci_extended_manifest_v1 " \
    "BEGIN DELETE FROM " P "ci_extended_verify_v1 WHERE manifest=old.id; END;"

/* An isolated physical-layout experiment may use role-local names. The
 * existing runtime keeps the legacy name set in each independent file. */
typedef enum {
    R2_CI_STAGE_NAMES_LEGACY=0,
    R2_CI_STAGE_NAMES_WORKSPACE,
    R2_CI_STAGE_NAMES_INDEX
} R2CIStageNames;

/* Execute the same constraints and triggers inside a caller-owned write
 * transaction. No role selection is inferred from a filename or handle. */
static inline int r2_ci_extended_stage_schema_tx(sqlite3 *db,R2CIStageNames names)
{
    static const char *const groups[][3]={
        {R2_CI_STAGE_GROUP_1(""),R2_CI_STAGE_GROUP_2(""),R2_CI_STAGE_GROUP_3("")},
        {R2_CI_STAGE_GROUP_1("r2w_"),R2_CI_STAGE_GROUP_2("r2w_"),R2_CI_STAGE_GROUP_3("r2w_")},
        {R2_CI_STAGE_GROUP_1("r2i_"),R2_CI_STAGE_GROUP_2("r2i_"),R2_CI_STAGE_GROUP_3("r2i_")}
    };
    if(!db || sqlite3_get_autocommit(db) ||
        names<R2_CI_STAGE_NAMES_LEGACY || names>R2_CI_STAGE_NAMES_INDEX) return -1;
    for(size_t n=0;n<3;n++)
        if(sqlite3_exec(db,groups[names][n],NULL,NULL,NULL)!=SQLITE_OK) return -1;
    return 0;
}

/* Preserve the existing production interface and transaction boundary. */
static inline int r2_ci_extended_stage_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    return r2_ci_finish(db,!r2_ci_extended_stage_schema_tx(db,R2_CI_STAGE_NAMES_LEGACY));
}
#undef R2_CI_STAGE_GROUP_3
#undef R2_CI_STAGE_GROUP_2
#undef R2_CI_STAGE_GROUP_1
#undef R2_CI_STAGE_MUTATIONS
#undef R2_CI_STAGE_BUMP
#endif
