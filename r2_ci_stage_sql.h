#ifndef R2_CI_STAGE_SQL_H
#define R2_CI_STAGE_SQL_H
#include "r2_ci_extended_stage_schema.h"

/* Exact stage SQL with fixed, explicit role-local names. The production
 * legacy variant remains the original query text; only the experimental
 * namespaced variants insert a literal prefix. No dynamic SQL parsing. */
typedef enum {
    R2_CI_STAGE_SQL_EPOCH,
    R2_CI_STAGE_SQL_LOAD,
    R2_CI_STAGE_SQL_BEGIN,
    R2_CI_STAGE_SQL_READ,
    R2_CI_STAGE_SQL_INSERT_TX,
    R2_CI_STAGE_SQL_SAVE_TX,
    R2_CI_STAGE_SQL_EXTENT,
    R2_CI_STAGE_SQL_VERIFIED_CURSOR,
    R2_CI_STAGE_SQL_VERIFY_DURABLE,
    R2_CI_STAGE_SQL_COUNT
} R2CIStageQuery;

#define R2_CI_STAGE_Q_EPOCH(P) \
    "SELECT serial FROM main." P "ci_extended_stage_epoch_v1 WHERE manifest=?1;"
#define R2_CI_STAGE_Q_LOAD(P) \
    "SELECT header,position,cursor,checksum,seal FROM " \
    "main." P "ci_extended_manifest_v1 WHERE id=?1;"
#define R2_CI_STAGE_Q_BEGIN(P) \
    "INSERT INTO main." P "ci_extended_manifest_v1(id,header) VALUES(?1,?2) " \
    "ON CONFLICT(id) DO NOTHING;"
#define R2_CI_STAGE_Q_READ(P) \
    "SELECT kind,source_ref,generation,owner,native_id,page_end,payload,position " \
    "FROM main." P "ci_extended_frame_v1 WHERE manifest=?1 AND position>?2 AND position<=?3 ORDER BY position LIMIT 2;"
#define R2_CI_STAGE_Q_INSERT_TX(P) \
    "INSERT INTO main." P "ci_extended_frame_v1(manifest,position,kind," \
    "source_ref,generation,owner,native_id,page_end,payload) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9);"
#define R2_CI_STAGE_Q_SAVE_TX(P) \
    "UPDATE main." P "ci_extended_manifest_v1 SET position=?2,cursor=?3," \
    "checksum=?4,seal=?5 WHERE id=?1 AND position=?2-1 AND seal IS NULL;"
#define R2_CI_STAGE_Q_EXTENT(P) \
    "SELECT position,EXISTS(SELECT 1 FROM main." P "ci_extended_frame_v1 " \
    "WHERE manifest=?1 AND position<1) FROM main." P "ci_extended_frame_v1 " \
    "WHERE manifest=?1 ORDER BY position DESC LIMIT 1;"
#define R2_CI_STAGE_Q_VERIFIED_CURSOR(P) \
    "SELECT position,cursor,checksum,verified FROM main." P "ci_extended_verify_v1 " \
    "WHERE manifest=?1;"
#define R2_CI_STAGE_Q_VERIFY_DURABLE(P) \
    "INSERT INTO main." P "ci_extended_verify_v1(manifest,position,cursor,checksum,verified) " \
    "VALUES(?1,?2,?3,?4,?5) ON CONFLICT(manifest) DO UPDATE SET position=excluded.position," \
    "cursor=excluded.cursor,checksum=excluded.checksum,verified=excluded.verified;"

static inline int r2_ci_stage_sql_prepare(sqlite3 *db,R2CIStageNames names,
    R2CIStageQuery query,sqlite3_stmt **out)
{
    static const char *const statements[][R2_CI_STAGE_SQL_COUNT]={
        {R2_CI_STAGE_Q_EPOCH(""),
         R2_CI_STAGE_Q_LOAD(""),
         R2_CI_STAGE_Q_BEGIN(""),
         R2_CI_STAGE_Q_READ(""),
         R2_CI_STAGE_Q_INSERT_TX(""),
         R2_CI_STAGE_Q_SAVE_TX(""),
         R2_CI_STAGE_Q_EXTENT(""),
         R2_CI_STAGE_Q_VERIFIED_CURSOR(""),
         R2_CI_STAGE_Q_VERIFY_DURABLE("")},
        {R2_CI_STAGE_Q_EPOCH("r2w_"),
         R2_CI_STAGE_Q_LOAD("r2w_"),
         R2_CI_STAGE_Q_BEGIN("r2w_"),
         R2_CI_STAGE_Q_READ("r2w_"),
         R2_CI_STAGE_Q_INSERT_TX("r2w_"),
         R2_CI_STAGE_Q_SAVE_TX("r2w_"),
         R2_CI_STAGE_Q_EXTENT("r2w_"),
         R2_CI_STAGE_Q_VERIFIED_CURSOR("r2w_"),
         R2_CI_STAGE_Q_VERIFY_DURABLE("r2w_")},
        {R2_CI_STAGE_Q_EPOCH("r2i_"),
         R2_CI_STAGE_Q_LOAD("r2i_"),
         R2_CI_STAGE_Q_BEGIN("r2i_"),
         R2_CI_STAGE_Q_READ("r2i_"),
         R2_CI_STAGE_Q_INSERT_TX("r2i_"),
         R2_CI_STAGE_Q_SAVE_TX("r2i_"),
         R2_CI_STAGE_Q_EXTENT("r2i_"),
         R2_CI_STAGE_Q_VERIFIED_CURSOR("r2i_"),
         R2_CI_STAGE_Q_VERIFY_DURABLE("r2i_")}
    };
    if(!out) return SQLITE_MISUSE;
    *out=NULL;
    if(!db || (unsigned)names>R2_CI_STAGE_NAMES_INDEX ||
        (unsigned)query>=R2_CI_STAGE_SQL_COUNT) return SQLITE_MISUSE;
    return sqlite3_prepare_v2(db,statements[names][query],-1,out,NULL);
}
#undef R2_CI_STAGE_Q_EPOCH
#undef R2_CI_STAGE_Q_LOAD
#undef R2_CI_STAGE_Q_BEGIN
#undef R2_CI_STAGE_Q_READ
#undef R2_CI_STAGE_Q_INSERT_TX
#undef R2_CI_STAGE_Q_SAVE_TX
#undef R2_CI_STAGE_Q_EXTENT
#undef R2_CI_STAGE_Q_VERIFIED_CURSOR
#undef R2_CI_STAGE_Q_VERIFY_DURABLE
#endif
