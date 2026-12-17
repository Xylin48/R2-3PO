/* Actual default-VFS contention on a private database; no mocked results. */
#define _POSIX_C_SOURCE 200809L
#include <sqlite3.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int run(sqlite3 *db,const char *sql,int expected)
{
    int rc=sqlite3_exec(db,sql,NULL,NULL,NULL);
    if(rc!=expected) fprintf(stderr,"fixture returned %d, expected %d\n",rc,expected);
    return rc!=expected;
}
static void *release(void *arg)
{
    struct timespec pause={0,80000000L};
    while(nanosleep(&pause,&pause)) {}
    return run(arg,"COMMIT",SQLITE_OK)?arg:NULL;
}
int main(int argc,char **argv)
{
    sqlite3 *a=NULL,*b=NULL;
    int flags=SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX;
    if(argc!=2 || sqlite3_open_v2("r2_memory.db",&a,flags,NULL) ||
       sqlite3_open_v2("r2_memory.db",&b,flags,NULL) ||
       run(a,"CREATE TABLE t(x); INSERT INTO t VALUES(1)",SQLITE_OK) ||
       sqlite3_busy_timeout(b,25) || run(a,"BEGIN IMMEDIATE",SQLITE_OK)) return 1;
    if(!strcmp(argv[1],"timeout")) {
        sqlite3_stmt *st=NULL;
        if(run(b,"BEGIN IMMEDIATE",SQLITE_BUSY) || run(a,"COMMIT",SQLITE_OK) ||
           sqlite3_prepare_v2(a,"SELECT x FROM t",-1,&st,NULL) ||
           sqlite3_step(st)!=SQLITE_ROW || run(a,"DROP TABLE t",SQLITE_LOCKED) ||
           sqlite3_finalize(st)) return 2;
    } else if(!strcmp(argv[1],"retry")) {
        pthread_t thread; void *status=NULL;
        if(sqlite3_busy_timeout(b,1000) || pthread_create(&thread,NULL,release,a)) return 3;
        int failed=run(b,"BEGIN IMMEDIATE",SQLITE_OK);
        if(pthread_join(thread,&status) || status || failed || run(b,"COMMIT",SQLITE_OK)) return 4;
    } else return 5;
    if(sqlite3_close(b) || sqlite3_close(a)) return 6;
    return 0;
}
