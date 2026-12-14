#ifndef R2_CI_FORMATION_VISIT_H
#define R2_CI_FORMATION_VISIT_H
#include "r2_ci_formation_contract.h"

/* Shared finite identity-only visit round. Keep the bound fixed while
 * visiting pending IDs, including gaps and offers with malformed payloads.
 * A newly appended offer belongs to the next round. Caller selects the
 * appropriate queue identity boundary; no payload is parsed here. */
static inline int r2_ci_formation_visit_query(sqlite3 *queue,int64_t *after,int64_t *through,int64_t *receipt)
{
    if(!receipt || !after || !through) return -1;
    *receipt=0;
    if(!queue || *after<0 || *through<*after) return -1;
    int64_t bound=*through;
    if(!bound && r2_ci_scalar(queue,"SELECT COALESCE(max(id),0) FROM main.ci_formation_offer;",&bound)) return -1;
    if(bound<*after) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(queue,"SELECT id FROM main.ci_formation_offer WHERE state=1 AND id>?1 AND id<=?2 ORDER BY id LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,*after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,bound);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;int64_t id=0;
    if(found) {
        id=sqlite3_column_int64(st,0);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && id>*after && id<=bound?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *after=found?id:0;*through=found?bound:0;*receipt=id;
    return found;
}
#endif
