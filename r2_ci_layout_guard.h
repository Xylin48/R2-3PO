#ifndef R2_CI_LAYOUT_GUARD_H
#define R2_CI_LAYOUT_GUARD_H
#include <sqlite3.h>

/* The episodic role intentionally shares the legacy application ID.
 * Reject prepared layout objects before a legacy initializer can add
 * missing tables to a partition. Match all object kinds and case forms. */
static inline int r2_ci_legacy_layout_allowed(sqlite3 *db)
{
    if(!db) return 0;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,
        "SELECT 1 FROM main.sqlite_schema WHERE lower(name)='r2_ci_split_role_v1' "
        "OR substr(lower(name),1,17)='r2_ci_projection_' "
        "OR substr(lower(name),1,13)='r2_ci_layout_' LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
}
#endif
