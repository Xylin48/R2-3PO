/* G09: actual SQLite capacity refusal in the original Life Log owner.
 * Linker wrappers constrain only the private owner connection at an exact
 * transaction boundary and observe real SQLite results. No fabricated
 * error return, system disk quota, live source, or production change. */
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
static int capture;
typedef enum { NO_LIMIT, EVENT_LIMIT, PENDING_LIMIT, ARCHIVE_LIMIT } Boundary;
static Boundary target;
static int full_count, target_hits, event_done, pending_done, archive_done;

void r2_sj_index_event(int64_t id,const char *category,const char *type,const char *source)
{ (void)id; (void)category; (void)type; (void)source; }

int __real_sqlite3_open_v2(const char *,sqlite3 **,int,const char *);
int __real_sqlite3_step(sqlite3_stmt *);
int __real_sqlite3_exec(sqlite3 *,const char *,int (*)(void *,int,char **,char **),void *,char **);

/* Use the real step for our own queries, not the observing wrapper. */
static int64_t scalar(sqlite3 *db,const char *sql)
{
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(db,sql,-1,&st,NULL)==SQLITE_OK);
    assert(__real_sqlite3_step(st)==SQLITE_ROW);
    int64_t result=sqlite3_column_int64(st,0);
    assert(__real_sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
    return result;
}

static void set_ceiling(int64_t pages)
{
    char pragma[96];
    snprintf(pragma,sizeof(pragma),"PRAGMA max_page_count=%" PRId64,pages);
    assert(scalar(owner,pragma)==pages);
}

static Boundary boundary(sqlite3_stmt *st)
{
    const char *sql=sqlite3_sql(st);
    if(!sql) return NO_LIMIT;
    const char event[]="INSERT INTO r2_log_events ";
    const char pending[]="INSERT INTO r2_log_pending_conversations ";
    const char archive[]="INSERT INTO r2_log_conversations(";
    if(!strncmp(sql,event,sizeof(event)-1)) return EVENT_LIMIT;
    if(!strncmp(sql,pending,sizeof(pending)-1)) return PENDING_LIMIT;
    if(!strncmp(sql,archive,sizeof(archive)-1)) return ARCHIVE_LIMIT;
    return NO_LIMIT;
}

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
    Boundary at=target!=NO_LIMIT && sqlite3_db_handle(st)==owner ? boundary(st) : NO_LIMIT;
    if(at!=NO_LIMIT && at==target) {
        assert(!target_hits++ && !sqlite3_get_autocommit(owner));
        set_ceiling(scalar(owner,"PRAGMA page_count"));
    }
    int rc=__real_sqlite3_step(st);
    if(at!=NO_LIMIT) {
        if(rc==SQLITE_DONE) {
            if(at==EVENT_LIMIT) event_done++;
            if(at==PENDING_LIMIT) pending_done++;
            if(at==ARCHIVE_LIMIT) archive_done++;
        }
        if(at==target && (rc&255)==SQLITE_FULL) full_count++;
    }
    return rc;
}

int __wrap_sqlite3_exec(sqlite3 *db,const char *sql,int (*callback)(void *,int,char **,char **),
                       void *context,char **error)
{
    return __real_sqlite3_exec(db,sql,callback,context,error);
}

static void exact_before(int64_t fence,int64_t expected,const char *user,const char *reply)
{
    char *u=NULL,*a=NULL;
    assert(r2_log_conversation_before(fence,&u,&a)==expected);
    assert(u && a && !strcmp(u,user) && !strcmp(a,reply));
    free(u); free(a);
}

static void exact_latest(int64_t expected,const char *user,const char *reply)
{
    char *u=NULL,*a=NULL;
    assert(r2_log_latest_conversation(&u,&a)==expected);
    assert(u && a && !strcmp(u,user) && !strcmp(a,reply));
    free(u); free(a);
}

static void counts(int64_t events,int64_t pending,int64_t archived)
{
    assert(sqlite3_get_autocommit(owner));
    assert(scalar(owner,"SELECT count(*) FROM r2_log_events WHERE event_type='conversation_turn'")==events);
    assert(scalar(owner,"SELECT count(*) FROM r2_log_pending_conversations")==pending);
    assert(scalar(owner,"SELECT count(*) FROM r2_log_conversations")==archived);
}

static int64_t constrained_turn(Boundary limit,int64_t old_max,const char *user,const char *reply)
{
    assert(target==NO_LIMIT);
    target_hits=event_done=pending_done=archive_done=full_count=0;
    target=limit;
    int64_t result=r2_log_conversation_turn(user,reply);
    target=NO_LIMIT;
    assert(target_hits==1 && full_count==1 && archive_done==0);
    assert(event_done==(limit!=EVENT_LIMIT) && pending_done==(limit==ARCHIVE_LIMIT));
    assert(sqlite3_get_autocommit(owner));
    set_ceiling(old_max);
    return result;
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
    int64_t archived=scalar(owner,"SELECT count(*) FROM r2_log_conversations");
    int64_t pages=scalar(owner,"PRAGMA page_count");
    int64_t page_size=scalar(owner,"PRAGMA page_size");
    int64_t old_max=scalar(owner,"PRAGMA max_page_count");
    assert(pending==0 && archived==count);
    assert(pages>0 && page_size>0 && pages<=4194304/page_size && old_max>pages);
    /* More payload bytes than the entire initial private file. The actual
       preceding inserts may grow it; cap only at the selected next write. */
    size_t size=(size_t)(pages*page_size)+65536;
    char *large=malloc(size+1);
    assert(large);
    memset(large,'x',size); large[size]=0;
    for(Boundary limit=EVENT_LIMIT;limit<=PENDING_LIMIT;limit++) {
        assert(constrained_turn(limit,old_max,large,reply)<0);
        counts(count,pending,archived);
        exact_latest(before,original,reply);
    }
    /* Archive publication is not the acceptance transaction. Its refusal
       must leave the exact authoritative pending turn readable. */
    int64_t accepted=constrained_turn(ARCHIVE_LIMIT,old_max,large,reply);
    assert(accepted>before);
    counts(count+1,pending+1,archived);
    exact_latest(accepted,large,reply);
    exact_before(accepted,before,original,reply);
    r2_log_shutdown(); owner=NULL;
    capture=1;
    assert(r2_log_init()==0 && owner);
    capture=0;
    counts(count+1,pending,archived+1);
    exact_latest(accepted,large,reply);
    exact_before(accepted,before,original,reply);
    assert(r2_log_replay_conversation_archives()==0);
    counts(count+1,pending,archived+1);
    free(large);
    int64_t after=r2_log_conversation_turn(recovery,reply);
    assert(after>accepted);
    exact_latest(after,recovery,reply);
    counts(count+2,pending,archived+2);
    r2_log_shutdown(); owner=NULL;
    assert(r2_log_init()==0);
    exact_latest(after,recovery,reply);
    r2_log_shutdown();
    printf("NATIVE CAPACITY sqlite_full=3 event_full=1 pending_full=1 archive_full=1 before=%" PRId64
           " accepted=%" PRId64 " after=%" PRId64 "\n",before,accepted,after);
    return 0;
}
