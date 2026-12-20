#include <stdlib.h>
#include "r2_ci_prepared_group.h"
typedef struct {int statements,steps;} SpanTrace;

static int span_trace(unsigned mask,void *context,void *statement,void *unused)
{
    (void)unused;
    SpanTrace *trace=context;
    const char *sql=mask==SQLITE_TRACE_PROFILE?sqlite3_sql(statement):NULL;
    if(sql && strstr(sql,"INDEXED BY sqlite_autoindex_r2_ci_projection_ref_replace_v1_1")) {
        trace->statements++;
        trace->steps+=sqlite3_stmt_status(statement,SQLITE_STMTSTATUS_VM_STEP,0);
    }
    return 0;
}

int main(int argc,char **argv)
{
    int trace_tail=argc==5 && !strcmp(argv[4],"tail");
    int history=argc==5 && !strcmp(argv[4],"history");
    if(argc!=4 && !trace_tail && !history) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    sqlite3 *db=NULL;if(sqlite3_open_v2(argv[2],&db,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    if(sqlite3_exec(db,"PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
    SpanTrace trace={0};
    if(trace_tail && sqlite3_trace_v2(db,SQLITE_TRACE_PROFILE,span_trace,&trace)!=SQLITE_OK) return 2;
    int64_t boundary=strtoll(argv[3],NULL,10);
    R2CIPreparedGroup group={0};
    int rc=history?r2_ci_prepared_history_tx(db,&m,boundary):
        r2_ci_prepared_group_next_tx(db,&m,boundary,&group);
    if(trace_tail && (rc!=1 || trace.statements!=2 || trace.steps>256)) return 2;
    if(sqlite3_get_autocommit(db) || sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)!=SQLITE_OK || sqlite3_close(db)!=SQLITE_OK) return 2;
    if(rc<0) return group.first || group.last || r2_ci_prepared_nonzero(group.digest,32)?2:1;
    if(!rc) {puts(history?"history":"idle");return 0;}
    printf("%" PRId64 ":%" PRId64 ":",group.first,group.last);
    for(size_t i=0;i<32;i++) printf("%02x",group.digest[i]);
    puts("");return 0;
}
