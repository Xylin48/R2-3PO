#include <stddef.h>
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <sqlite3.h>
static int r2_ci_scalar(sqlite3 *db,const char *sql,int64_t *out){
 sqlite3_stmt *s=NULL;
 if(sqlite3_prepare_v2(db,sql,-1,&s,NULL)!=SQLITE_OK)return -1;
 int ok=sqlite3_step(s)==SQLITE_ROW && sqlite3_column_type(s,0)==SQLITE_INTEGER;
 if(ok)*out=sqlite3_column_int64(s,0);
 return sqlite3_finalize(s)==SQLITE_OK && ok?0:-1;
}
#include "original_fence.h"
int main(void){
 unsigned left=0; int due=0;
 if(r2_ci_host_split_source(&left,1,0,1,0,0)) due=1;
 printf("earned: left=%u due=%d\n",left,due);
 if(r2_ci_host_split_source(&left,1,0,0,1,1)) due=1;
 printf("after observed debt: left=%u due=%d\n",left,due);
 assert(left==0 && due==1);
}
