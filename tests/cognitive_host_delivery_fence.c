#include <stddef.h>
#include <assert.h>
#include <sqlite3.h>
#include <stdint.h>
static int r2_ci_scalar(sqlite3 *db,const char *sql,int64_t *out){
 sqlite3_stmt *s=NULL;
 if(sqlite3_prepare_v2(db,sql,-1,&s,NULL)!=SQLITE_OK)return -1;
 int ok=sqlite3_step(s)==SQLITE_ROW && sqlite3_column_type(s,0)==SQLITE_INTEGER;
 if(ok)*out=sqlite3_column_int64(s,0);
 return sqlite3_finalize(s)==SQLITE_OK && ok?0:-1;
}
#include "r2_ci_host_delivery_fence.h"
#define SQL(q) assert(sqlite3_exec(db,q,0,0,0)==SQLITE_OK)
#define CLEAR(a,b,c) r2_ci_host_delivery_clear(db,&f,a,b,c)
int main(void){
 sqlite3 *db=NULL;R2CIHostDeliveryFence f={0};
 assert(!sqlite3_open(":memory:",&db));
 assert(!CLEAR(4,4,0));
 SQL("CREATE TABLE ci_job(id INTEGER PRIMARY KEY,state INTEGER);CREATE INDEX ci_job_ready ON ci_job(state,id);");
 assert(!CLEAR(4,4,0));
 SQL("INSERT INTO ci_job VALUES(1,1),(2,5)");
 assert(!CLEAR(3,4,0) && !CLEAR(4,4,1) && !CLEAR(4,4,0) && f.last==2);
 SQL("UPDATE ci_job SET state=2 WHERE id=1; INSERT INTO ci_job VALUES(3,1)");
 assert(!CLEAR(4,4,0));
 SQL("UPDATE ci_job SET state=3 WHERE id=1");
 assert(!CLEAR(4,4,0));
 SQL("UPDATE ci_job SET state=5 WHERE id=1");
 assert(CLEAR(4,4,0) && f.last==2 && !CLEAR(5,5,0));
 SQL("UPDATE ci_job SET state=4 WHERE id=3");
 assert(CLEAR(5,5,0));
 SQL("BEGIN");assert(!CLEAR(5,5,0));SQL("ROLLBACK");
 SQL("DROP TABLE ci_job");assert(!CLEAR(5,5,0));
 unsigned left=0;
 assert(r2_ci_host_continue_source(&left,1,0,1,0) && left==3);
 for(int i=0;i<3;i++) assert(r2_ci_host_continue_source(&left,1,1,0,0));
 assert(!left && !r2_ci_host_continue_source(&left,1,1,0,0));
 assert(r2_ci_host_continue_source(&left,1,0,1,0));
 assert(!r2_ci_host_continue_source(&left,1,1,0,1) && !left);
 assert(r2_ci_host_continue_source(&left,1,0,1,0));
 assert(!r2_ci_host_continue_source(&left,0,1,0,0) && !left);
 assert(r2_ci_host_continue_source(&left,1,0,1,0));
 assert(!r2_ci_host_continue_source(&left,1,0,0,0) && !left);
 assert(r2_ci_host_split_source(&left,1,0,1,0,0));
 for(unsigned i=7;i;i--) {
    assert(!r2_ci_host_split_source(&left,1,0,0,1,0) && left==i);
    assert(r2_ci_host_split_source(&left,1,1,0,0,0));
 }
 assert(!r2_ci_host_split_source(&left,1,1,0,0,0) && !left);
 assert(r2_ci_host_split_source(&left,1,0,1,0,0));
 assert(!r2_ci_host_split_source(&left,1,0,0,1,1) && !left);
 assert(r2_ci_host_split_source(&left,1,0,1,0,0));
 assert(!r2_ci_host_split_source(&left,1,0,0,0,0) && !left);
 /* Single-file policy cancels even the last issued credit, including
  * ordinary-lane interruption and recent debt after an outer return. */
 int single_due=0;
 r2_ci_host_continue_source_credit(&left,&single_due,1,0,1,0);
 assert(left==3 && single_due);
 for(unsigned i=3;i;i--) {
    r2_ci_host_continue_source_credit(&left,&single_due,1,1,0,0);
    assert(left==i-1 && single_due);
 }
 r2_ci_host_continue_source_credit(&left,&single_due,1,0,0,1);
 assert(!left && !single_due);
 r2_ci_host_continue_source_credit(&left,&single_due,1,0,1,0);
 r2_ci_host_continue_source_credit(&left,&single_due,1,0,0,0);
 assert(!left && !single_due);
 r2_ci_host_continue_source_credit(&left,&single_due,1,0,1,0);
 r2_ci_host_continue_source_credit(&left,&single_due,0,1,0,0);
 assert(!left && !single_due);
 /* A canceled burst must not leave its already issued dispatch live.
  * This includes the final issued credit when its remainder is zero. */
 int due=0;
 r2_ci_host_split_source_credit(&left,&due,1,0,1,0,0);
 assert(left==7 && due==1);
 r2_ci_host_split_source_credit(&left,&due,1,0,0,1,0);
 assert(left==7 && due==1);
 r2_ci_host_split_source_credit(&left,&due,1,0,0,1,1);
 assert(!left && !due);
 r2_ci_host_split_source_credit(&left,&due,1,0,1,0,0);
 for(unsigned i=7;i;i--) {
    due=0; /* scheduler consumed the previous credit */
    r2_ci_host_split_source_credit(&left,&due,1,1,0,0,0);
    assert(left==i-1 && due==1);
 }
 r2_ci_host_split_source_credit(&left,&due,1,0,0,1,1);
 assert(!left && !due);
 r2_ci_host_split_source_credit(&left,&due,1,0,1,0,0);
 r2_ci_host_split_source_credit(&left,&due,0,0,0,1,0);
 assert(!left && !due);
 r2_ci_host_split_source_credit(&left,&due,1,0,1,0,0);
 r2_ci_host_split_source_credit(&left,&due,1,0,0,0,0);
 assert(!left && !due);
 r2_ci_host_split_source_credit(&left,&due,1,0,1,0,0);
 for(unsigned i=7;i;i--) {
    due=0;
    r2_ci_host_split_source_credit(&left,&due,1,1,0,0,0);
 }
 due=0;
 r2_ci_host_split_source_credit(&left,&due,1,1,0,0,0);
 assert(!left && !due);
 assert(sqlite3_close(db)==SQLITE_OK);
}
