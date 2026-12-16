/* G09: actual SQLite capacity refusal in the original Life Log owner.
 * Linker wrappers observe real calls; none returns a fabricated SQLite
 * result. The private owner connection alone receives a page ceiling.
 * No system disk quota, live source, or persistent production change. */
#include "Log.h"
#include "r2_diary.h"
#include <assert.h>
#include <inttypes.h>
#include <sqlite3.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static sqlite3 *owner;
static int capture, observe, full_count;

void r2_sj_index_event(int64_t id,const char *category,const char *type,const char *source)
{ (void)id; (void)category; (void)type; (void)source; }

int __real_sqlite3_open_v2(const char *,sqlite3 **,int,const char *);
int __real_sqlite3_step(sqlite3_stmt *);
int __real_sqlite3_exec(sqlite3 *,const char *,int (*)(void *,int,char **,char **),void *,char **);

int __wrap_sqlite3_open_v2(const char *path,sqlite3 **db,int flags,const char *vfs)
{
    int rc=__real_sqlite3_open_v2(path,db,flags,vfs);
    if(capture && rc==SQLITE_OK && path && !strcmp(path,R2_DIARY_DATABASE)) {
        assert(!owner); owner=*db;
    }
    return rc;
}

int __wrap_sqlite3_step(sqlite3_stmt *st)
{
    int rc=__real_sqlite3_step(st);
    if(observe && sqlite3_db_handle(st)==owner && (rc&255)==SQLITE_FULL) full_count++;
    return rc;
}

int __wrap_sqlite3_exec(sqlite3 *db,const char *sql,int (*callback)(void *,int,char **,char **),
                       void *context,char **error)
{
    int rc=__real_sqlite3_exec(db,sql,callback,context,error);
    if(observe && db==owner && (rc&255)==SQLITE_FULL) full_count++;
    return rc;
}

static int64_t scalar(sqlite3 *db,const char *sql)
{
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(db,sql,-1,&st,NULL)==SQLITE_OK);
    assert(sqlite3_step(st)==SQLITE_ROW);
    int64_t result=sqlite3_column_int64(st,0);
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
    return result;
}

static void exact_latest(int64_t expected,const char *user,const char *reply)
{
    char *u=NULL,*a=NULL;
    assert(r2_log_latest_conversation(&u,&a)==expected);
    assert(u && a && !strcmp(u,user) && !strcmp(a,reply));
    free(u); free(a);
}

int main(void)
{
    const char *original="Capacity fixture original conversation.";
    const char *reply="Capacity fixture exact reply.";
    const char *recovery="Capacity fixture recovery conversation.";
    capture=1;
    assert(r2_log_init()==0 && owner);
    capture=0;
    int64_t before=r2_log_conversation_turn(original,reply);
    assert(before>0);
    exact_latest(before,original,reply);
    int64_t count=scalar(owner,"SELECT count(*) FROM r2_log_events WHERE event_type='conversation_turn'");
    int64_t pending=scalar(owner,"SELECT count(*) FROM r2_log_pending_conversations");
    int64_t pages=scalar(owner,"PRAGMA page_count");
    int64_t page_size=scalar(owner,"PRAGMA page_size");
    int64_t old_max=scalar(owner,"PRAGMA max_page_count");
    assert(pages>0 && page_size>0 && pages<=4194304/page_size && old_max>pages);
    char pragma[96];
    snprintf(pragma,sizeof(pragma),"PRAGMA max_page_count=%" PRId64,pages);
    assert(scalar(owner,pragma)==pages);
    /* More payload bytes than the entire private file can accommodate.
       Allocate only a bounded fixture buffer; no disk filling. */
    size_t size=(size_t)(pages*page_size)+65536;
    char *large=malloc(size+1);
    assert(large);
    memset(large,'x',size); large[size]=0;
    observe=1;
    int64_t refused=r2_log_conversation_turn(large,reply);
    observe=0;
    free(large);
    assert(refused<0 && full_count>0);
    assert(sqlite3_get_autocommit(owner));
    assert(scalar(owner,"SELECT count(*) FROM r2_log_events WHERE event_type='conversation_turn'")==count);
    assert(scalar(owner,"SELECT count(*) FROM r2_log_pending_conversations")==pending);
    exact_latest(before,original,reply);
    snprintf(pragma,sizeof(pragma),"PRAGMA max_page_count=%" PRId64,old_max);
    assert(scalar(owner,pragma)==old_max);
    int64_t after=r2_log_conversation_turn(recovery,reply);
    assert(after>before);
    exact_latest(after,recovery,reply);
    assert(scalar(owner,"SELECT count(*) FROM r2_log_events WHERE event_type='conversation_turn'")==count+1);
    r2_log_shutdown(); owner=NULL;
    assert(r2_log_init()==0);
    exact_latest(after,recovery,reply);
    r2_log_shutdown();
    printf("NATIVE CAPACITY sqlite_full=%d before=%" PRId64 " after=%" PRId64 "\n",full_count,before,after);
    return 0;
}
