#ifndef R2_CI_EXTENDED_LINK_SCHEMA_H
#define R2_CI_EXTENDED_LINK_SCHEMA_H
#include "r2_ci_extended_stage_schema.h"

/* Downstream tables have distinct names already. Only references to the
 * two duplicated stage schemas require a role-local prefix. The same
 * DDL definitions serve the existing independent-file layout. These
 * functions execute DDL only; callers own any transaction. */

#define R2_CI_OBSERVATION_GUARD(ROW) \
    "INSERT INTO ci_extended_delivery_epoch_v1(manifest,serial) VALUES(" ROW ".manifest,1) " \
    "ON CONFLICT(manifest) DO UPDATE SET serial=serial+1;"
#define R2_CI_OBSERVATION_FROZEN(ROW) \
    "SELECT CASE WHEN EXISTS(SELECT 1 FROM ci_extended_delivery_proof_v1 WHERE manifest=" ROW ".manifest) " \
    "THEN RAISE(ABORT,'published delivery observation') END;"

#define R2_CI_RESULT_LINK_DDL(P) \
    "CREATE TABLE IF NOT EXISTS main.ci_extended_result_v1(" \
    "id INTEGER PRIMARY KEY AUTOINCREMENT,candidate INTEGER NOT NULL REFERENCES ci_candidate(id)," \
    "workspace BLOB NOT NULL,receipt INTEGER NOT NULL,thread INTEGER NOT NULL,version INTEGER NOT NULL," \
    "manifest BLOB NOT NULL REFERENCES " P "ci_extended_manifest_v1(id),seal BLOB NOT NULL,operation BLOB NOT NULL," \
    "note TEXT NOT NULL,slots BLOB NOT NULL," \
    "UNIQUE(workspace,receipt),UNIQUE(workspace,thread,version),UNIQUE(manifest));" \
    "CREATE INDEX IF NOT EXISTS main.ci_extended_result_candidate_v1 ON ci_extended_result_v1(candidate,id DESC);"

static inline int r2_ci_extended_result_schema(sqlite3 *db,R2CIStageNames names)
{
    if(!db || (names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_INDEX)) return -1;
    const char *sql=names==R2_CI_STAGE_NAMES_LEGACY?R2_CI_RESULT_LINK_DDL(""):R2_CI_RESULT_LINK_DDL("r2i_");
    return sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK?0:-1;
}
#undef R2_CI_RESULT_LINK_DDL

#define R2_CI_DECISION_LINK_DDL(P) \
    "CREATE TABLE IF NOT EXISTS main.ci_extended_decision_v1(" \
    "workspace BLOB NOT NULL CHECK(length(workspace)=16),receipt INTEGER NOT NULL UNIQUE " \
    "REFERENCES ci_concept_reasoning(id),manifest BLOB NOT NULL UNIQUE REFERENCES " P "ci_extended_manifest_v1(id)," \
    "seal BLOB NOT NULL CHECK(length(seal)=32),note TEXT NOT NULL,operation BLOB NOT NULL CHECK(length(operation)=32)," \
    "state INTEGER NOT NULL DEFAULT 1 CHECK(state BETWEEN 1 AND 3),PRIMARY KEY(workspace,receipt)) WITHOUT ROWID;" \
    "CREATE INDEX IF NOT EXISTS main.ci_extended_decision_pending ON ci_extended_decision_v1(workspace,state,receipt);" \
    "CREATE INDEX IF NOT EXISTS main.ci_extended_decision_pending_receipt_v1 " \
    "ON ci_extended_decision_v1(receipt) WHERE state=1;"

static inline int r2_ci_extended_decision_schema(sqlite3 *db,R2CIStageNames names)
{
    if(!db || (names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_WORKSPACE)) return -1;
    const char *sql=names==R2_CI_STAGE_NAMES_LEGACY?R2_CI_DECISION_LINK_DDL(""):R2_CI_DECISION_LINK_DDL("r2w_");
    return sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK?0:-1;
}
#undef R2_CI_DECISION_LINK_DDL

#define R2_CI_OBSERVATION_LINK_DDL(P) \
    "CREATE TABLE IF NOT EXISTS main.ci_extended_delivery_epoch_v1(" \
    "manifest BLOB PRIMARY KEY NOT NULL REFERENCES " P "ci_extended_manifest_v1(id)," \
    "serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0)) WITHOUT ROWID;" \
    "CREATE TABLE IF NOT EXISTS main.ci_extended_delivery_source_v1(" \
    "manifest BLOB NOT NULL,position INTEGER NOT NULL,observation INTEGER NOT NULL," \
    "revision INTEGER NOT NULL CHECK(revision>0 AND observation>=revision)," \
    "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32)," \
    "PRIMARY KEY(manifest,position),FOREIGN KEY(manifest,position) REFERENCES " P "ci_extended_frame_v1(manifest,position)) WITHOUT ROWID;" \
    "CREATE TABLE IF NOT EXISTS main.ci_extended_delivery_proof_v1(" \
    "manifest BLOB PRIMARY KEY NOT NULL REFERENCES ci_extended_result_v1(manifest)," \
    "serial INTEGER NOT NULL,sources INTEGER NOT NULL CHECK(sources>0)," \
    "chain BLOB NOT NULL CHECK(length(chain)=32),proof BLOB NOT NULL CHECK(length(proof)=32)) WITHOUT ROWID;" \
    "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_i AFTER INSERT ON ci_extended_delivery_source_v1 BEGIN " \
    R2_CI_OBSERVATION_FROZEN("new") R2_CI_OBSERVATION_GUARD("new") "END;" \
    "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_u AFTER UPDATE ON ci_extended_delivery_source_v1 BEGIN " \
    R2_CI_OBSERVATION_FROZEN("old") R2_CI_OBSERVATION_FROZEN("new") \
    R2_CI_OBSERVATION_GUARD("old") "END;" \
    "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_d AFTER DELETE ON ci_extended_delivery_source_v1 BEGIN " \
    R2_CI_OBSERVATION_FROZEN("old") R2_CI_OBSERVATION_GUARD("old") "END;" \
    "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_frame_i_v2 BEFORE INSERT ON ci_extended_delivery_source_v1 " \
    "WHEN typeof(new.position)<>'integer' OR new.position<=0 OR " \
    "typeof(new.observation)<>'integer' OR typeof(new.revision)<>'integer' OR " \
    "NOT EXISTS(SELECT 1 FROM " P "ci_extended_frame_v1 WHERE manifest=new.manifest " \
    "AND position=new.position AND kind=1) " \
    "BEGIN SELECT RAISE(ABORT,'delivery observation requires source frame'); END;" \
    "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_frame_u_v2 BEFORE UPDATE ON ci_extended_delivery_source_v1 " \
    "WHEN typeof(new.position)<>'integer' OR new.position<=0 OR " \
    "typeof(new.observation)<>'integer' OR typeof(new.revision)<>'integer' OR " \
    "NOT EXISTS(SELECT 1 FROM " P "ci_extended_frame_v1 WHERE manifest=new.manifest " \
    "AND position=new.position AND kind=1) " \
    "BEGIN SELECT RAISE(ABORT,'delivery observation requires source frame'); END;" \
    "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_key BEFORE UPDATE OF manifest,position " \
    "ON ci_extended_delivery_source_v1 BEGIN SELECT RAISE(ABORT,'immutable delivery source identity'); END;" \
    "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_proof_i BEFORE INSERT ON ci_extended_delivery_proof_v1 " \
    "WHEN EXISTS(SELECT 1 FROM ci_extended_delivery_proof_v1 WHERE manifest=new.manifest) " \
    "BEGIN SELECT RAISE(ABORT,'immutable delivery proof'); END;" \
    "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_proof_u BEFORE UPDATE ON ci_extended_delivery_proof_v1 " \
    "BEGIN SELECT RAISE(ABORT,'immutable delivery proof'); END;" \
    "CREATE TRIGGER IF NOT EXISTS main.ci_ext_delivery_proof_d BEFORE DELETE ON ci_extended_delivery_proof_v1 " \
    "BEGIN SELECT RAISE(ABORT,'immutable delivery proof'); END;"

static inline int r2_ci_extended_observation_schema(sqlite3 *db,R2CIStageNames names)
{
    if(!db || (names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_INDEX)) return -1;
    const char *sql=names==R2_CI_STAGE_NAMES_LEGACY?R2_CI_OBSERVATION_LINK_DDL(""):R2_CI_OBSERVATION_LINK_DDL("r2i_");
    return sqlite3_exec(db,sql,NULL,NULL,NULL)==SQLITE_OK?0:-1;
}
#undef R2_CI_OBSERVATION_LINK_DDL

#undef R2_CI_OBSERVATION_FROZEN
#undef R2_CI_OBSERVATION_GUARD
#endif
