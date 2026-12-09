#ifndef R2_CI_EPISODE_JOIN_H
#define R2_CI_EPISODE_JOIN_H

#include "r2_ci_activity_sqlite.h"

/* IDs in the two existing episode tables are not interchangeable. These
 * are index candidates only; resolve original records before recall. */
typedef enum { R2_CI_EPISODE_TURN=1,R2_CI_EPISODE_ACTIVITY=2 } R2CIEpisodeKind;
typedef enum { R2_CI_BOUNDARY_TURN=1,R2_CI_BOUNDARY_START=2,R2_CI_BOUNDARY_END=3 } R2CIBoundaryRole;
typedef struct {
    R2CIEpisodeKind kind;
    int64_t id,revision;
    R2CIBoundaryRole role;
} R2CIEpisodeBoundary;

typedef struct {
    R2CIRelation relation;
    R2CIEpisodeBoundary from[3],to[3];
    size_t from_count,to_count;
} R2CIEpisodeJoin;

/* At most one candidate per role by the original UNIQUE constraints.
 * A missing candidate is not a missing source event. No new membership
 * is inferred from an edge or from equal titles/IDs. */
static inline int r2_ci_episode_boundaries_tx(sqlite3 *db,const R2EvidenceKey *key,
    R2CIEpisodeBoundary out[3],size_t *count)
{
    *count=0;
    if (!r2_evidence_key_valid(key) || key->owner!=R2_EVIDENCE_LIFE_LOG) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "WITH ref AS (SELECT id FROM main.ci_ref WHERE generation=?1 AND owner=?2 AND native_id=?3) "
        "SELECT 1,id,revision,1 FROM main.ci_episode WHERE anchor_ref=(SELECT id FROM ref) AND kind='conversation_turn' "
        "UNION ALL SELECT 2,id,revision,2 FROM main.ci_activity WHERE start_ref=(SELECT id FROM ref) AND generation=?1 "
        "UNION ALL SELECT 2,id,revision,3 FROM main.ci_activity WHERE end_ref=(SELECT id FROM ref) AND generation=?1 "
        "ORDER BY 4;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=r2_ci_bind_key(st,key);
    size_t n=0;
    int prev=0;
    if (rc==SQLITE_OK) while ((rc=sqlite3_step(st))==SQLITE_ROW) {
        int kind=sqlite3_column_int(st,0),role=sqlite3_column_int(st,3);
        int64_t id=sqlite3_column_int64(st,1),rev=sqlite3_column_int64(st,2);
        if (n>=3 || sqlite3_column_type(st,1)!=SQLITE_INTEGER || sqlite3_column_type(st,2)!=SQLITE_INTEGER ||
            id<=0 || rev<=0 || role<=prev || role>3 || kind!=(role==1?1:2)) {rc=SQLITE_ERROR;break;}
        out[n++]=(R2CIEpisodeBoundary){kind,id,rev,role};prev=role;
    }
    if (sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *count=n;
    return 0;
}

/* Read edge direction and both endpoint memberships from one index snapshot.
 * Requires the relation and activity extensions. 1 found, 0 absent, -1 error.
 * No source payload or proof of currently valid episode membership returned. */
static inline int r2_ci_join_episode_relation(sqlite3 *db,int64_t edge,R2CIEpisodeJoin *out)
{
    if (!out) return -1;
    *out=(R2CIEpisodeJoin){0};
    if (!db || edge<=0 || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIEpisodeJoin v={0};
    int rc=r2_ci_relation_read_tx(db,edge,&v.relation);
    if (rc==1 && (r2_ci_episode_boundaries_tx(db,&v.relation.from,v.from,&v.from_count) ||
                  r2_ci_episode_boundaries_tx(db,&v.relation.to,v.to,&v.to_count))) rc=-1;
    if (r2_ci_finish(db,rc>=0)) return -1;
    if (rc==1) *out=v;
    return rc;
}

#endif
