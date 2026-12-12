#ifndef R2_CI_INVENTORY_PAGE_H
#define R2_CI_INVENTORY_PAGE_H
#include "r2_ci_inventory_state.h"

/* Metadata only. A page does not resolve native payloads, assess
 * relevance, or attest that a remembered statement is true. Bind each
 * page to the same complete observed inventory receipt. */
#define R2_CI_INVENTORY_PAGE_MAX 8
typedef struct {
    int64_t ref;
    R2EvidenceKey key;
    unsigned roles;
} R2CIInventoryItem;
typedef struct {
    int64_t after,visited;
} R2CIInventoryCursor;
typedef struct {
    R2CIInventoryCursor next;
    size_t count;
    int complete;
    R2CIInventoryItem items[R2_CI_INVENTORY_PAGE_MAX];
} R2CIInventoryPage;

/* 1 valid page, 0 invalidated/not ready, -1 malformed or database error.
 * Caller retains the exact receipt and previous returned cursor. */
static inline int r2_ci_inventory_page_tx(sqlite3 *db,const R2CIInventoryState *expected,
    R2CIInventoryCursor cursor,size_t limit,R2CIInventoryPage *out)
{
    if(!out) return -1;
    *out=(R2CIInventoryPage){0};
    if(!db || sqlite3_get_autocommit(db) || !r2_ci_inventory_state_valid(expected) ||
        !expected->complete || cursor.after<0 || cursor.visited<0 ||
        cursor.visited>expected->sources || (cursor.after==0)!=(cursor.visited==0) ||
        !limit || limit>R2_CI_INVENTORY_PAGE_MAX) return -1;
    R2CIInventoryState now={0};
    int n=r2_ci_inventory_observed_tx(db,expected->boundary.candidate,&now);
    if(n!=1) return n;
    if(!r2_ci_inventory_state_same(expected,&now)) return 0;
    sqlite3_stmt *st=NULL;
    /* Check that a resumed cursor still names an inventory member.
       Its ordinal is a traversal count supplied by the original caller,
       not an authorization or proof of semantic coverage. */
    if(cursor.after) {
        int rc=sqlite3_prepare_v2(db,
            "SELECT 1 FROM main.ci_inventory_source WHERE candidate=?1 AND epoch=?2 AND source=?3;",-1,&st,NULL);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,now.boundary.candidate);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,now.boundary.epoch);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,cursor.after);
        if(rc==SQLITE_OK) rc=sqlite3_step(st);
        if(rc==SQLITE_ROW) rc=sqlite3_step(st);else rc=SQLITE_ERROR;
        if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
        st=NULL;
    }
    int rc=sqlite3_prepare_v2(db,
        "SELECT s.source,s.roles,r.generation,r.owner,r.native_id FROM main.ci_inventory_source s "
        "LEFT JOIN main.ci_ref r ON r.id=s.source WHERE s.candidate=?1 AND s.epoch=?2 AND s.source>?3 "
        "ORDER BY s.source LIMIT ?4;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,now.boundary.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,now.boundary.epoch);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,cursor.after);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,(int64_t)limit+1);
    R2CIInventoryPage v={.next=cursor};int more=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        R2CIInventoryItem item={.ref=sqlite3_column_int64(st,0)};
        int64_t roles=sqlite3_column_int64(st,1);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_type(st,1)!=SQLITE_INTEGER ||
            item.ref<=v.next.after || roles<=0 || roles>31 || r2_ci_relation_key(st,2,&item.key) ||
            v.next.visited>=now.sources) {rc=SQLITE_ERROR;break;}
        if(v.count==limit) {more=1;rc=sqlite3_step(st);break;}
        item.roles=(unsigned)roles;
        v.items[v.count++]=item;v.next.after=item.ref;v.next.visited++;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE ||
        (more && v.next.visited>=now.sources) || (!more && v.next.visited!=now.sources)) return -1;
    v.complete=!more;*out=v;return 1;
}
static inline int r2_ci_inventory_page(sqlite3 *db,const R2CIInventoryState *expected,
    R2CIInventoryCursor cursor,size_t limit,R2CIInventoryPage *out)
{
    if(!out) return -1;
    *out=(R2CIInventoryPage){0};
    if(!db || !sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int n=r2_ci_inventory_page_tx(db,expected,cursor,limit,out);
    if(r2_ci_finish(db,n>=0)) {*out=(R2CIInventoryPage){0};return -1;}
    return n;
}
#endif
