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
#ifdef NDEBUG
#error "capacity verification requires assertions"
#endif
typedef enum { NO_LIMIT, EVENT_LIMIT, PENDING_LIMIT, LEARNING_LIMIT, SELF_REPORT_LIMIT, ARCHIVE_LIMIT } Boundary;
static Boundary target;
static int full_count, target_hits, completed[ARCHIVE_LIMIT+1], observed_full[ARCHIVE_LIMIT+1];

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
    const char learning[]="INSERT INTO r2_log_pending_learning(";
    const char self_report[]="INSERT INTO r2_log_pending_self_reports(";
    const char archive[]="INSERT INTO r2_log_conversations(";
    if(!strncmp(sql,event,sizeof(event)-1)) return EVENT_LIMIT;
    if(!strncmp(sql,pending,sizeof(pending)-1)) return PENDING_LIMIT;
    if(!strncmp(sql,learning,sizeof(learning)-1)) return LEARNING_LIMIT;
    if(!strncmp(sql,self_report,sizeof(self_report)-1)) return SELF_REPORT_LIMIT;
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
        target_hits++;
        assert(target_hits==1 && !sqlite3_get_autocommit(owner));
        set_ceiling(scalar(owner,"PRAGMA page_count"));
    }
    int rc=__real_sqlite3_step(st);
    if(at!=NO_LIMIT) {
        if(rc==SQLITE_DONE) completed[at]++;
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

static void counts(int64_t events,int64_t pending,int64_t archived,int64_t learning,int64_t reports)
{
    assert(sqlite3_get_autocommit(owner));
    assert(scalar(owner,"SELECT count(*) FROM r2_log_events WHERE event_type='conversation_turn'")==events);
    assert(scalar(owner,"SELECT count(*) FROM r2_log_pending_conversations")==pending);
    assert(scalar(owner,"SELECT count(*) FROM r2_log_conversations")==archived);
    assert(scalar(owner,"SELECT count(*) FROM r2_log_pending_learning")==learning);
    assert(scalar(owner,"SELECT count(*) FROM r2_log_pending_self_reports")==reports);
}

static void exact_text(sqlite3_stmt *st,int column,const char *expected)
{
    assert(sqlite3_column_type(st,column)==SQLITE_TEXT);
    const unsigned char *value=sqlite3_column_text(st,column);
    size_t n=strlen(expected);
    assert(value && (size_t)sqlite3_column_bytes(st,column)==n && !memcmp(value,expected,n));
}

static void exact_intents(int64_t event,const char *user,const char *reply)
{
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(owner,"SELECT user_text,assistant_text,tool_result FROM "
        "r2_log_pending_learning WHERE event_id=?",-1,&st,NULL)==SQLITE_OK);
    assert(sqlite3_bind_int64(st,1,event)==SQLITE_OK && sqlite3_step(st)==SQLITE_ROW);
    exact_text(st,0,user); exact_text(st,1,reply);
    assert(sqlite3_column_type(st,2)==SQLITE_NULL);
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
    st=NULL;
    assert(sqlite3_prepare_v2(owner,"SELECT assistant_text,extraction FROM "
        "r2_log_pending_self_reports WHERE event_id=?",-1,&st,NULL)==SQLITE_OK);
    assert(sqlite3_bind_int64(st,1,event)==SQLITE_OK && sqlite3_step(st)==SQLITE_ROW);
    exact_text(st,0,reply);
    assert(sqlite3_column_type(st,1)==SQLITE_NULL);
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
}

static int64_t constrained_turn(Boundary limit,int64_t old_max,const char *user,const char *reply)
{
    assert(target==NO_LIMIT);
    target_hits=full_count=0;
    memset(completed,0,sizeof(completed));
    target=limit;
    /* Generated replies use this exact original owner entry point. */
    int64_t result=r2_log_conversation_turn_for_learning(user,reply,NULL,0,NULL,0,NULL);
    target=NO_LIMIT;
    assert(target_hits==1 && full_count==1);
    for(Boundary at=EVENT_LIMIT;at<=ARCHIVE_LIMIT;at++)
        assert(completed[at]==(at<limit));
    observed_full[limit]=full_count;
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
    int64_t learning=scalar(owner,"SELECT count(*) FROM r2_log_pending_learning");
    int64_t reports=scalar(owner,"SELECT count(*) FROM r2_log_pending_self_reports");
    int64_t pages=scalar(owner,"PRAGMA page_count");
    int64_t page_size=scalar(owner,"PRAGMA page_size");
    int64_t old_max=scalar(owner,"PRAGMA max_page_count");
    assert(pending==0 && archived==count && learning==0 && reports==0);
    assert(pages>0 && page_size>0 && pages<=4194304/page_size && old_max>pages);
    /* More payload bytes than the entire initial private file. The actual
       preceding inserts may grow it; cap only at the selected next write. */
    size_t size=(size_t)(pages*page_size)+65536;
    char *large=malloc(size+1),*large_reply=malloc(size+1);
    assert(large && large_reply);
    memset(large,'x',size); large[size]=0;
    memset(large_reply,'y',size); large_reply[size]=0;
    for(Boundary limit=EVENT_LIMIT;limit<=SELF_REPORT_LIMIT;limit++) {
        assert(constrained_turn(limit,old_max,large,large_reply)<0);
        counts(count,pending,archived,learning,reports);
        exact_latest(before,original,reply);
    }
    /* Archive publication is not the acceptance transaction. Its refusal
       must leave the exact authoritative pending turn readable. */
    int64_t accepted=constrained_turn(ARCHIVE_LIMIT,old_max,large,large_reply);
    assert(accepted>before);
    counts(count+1,pending+1,archived,learning+1,reports+1);
    exact_latest(accepted,large,large_reply);
    exact_intents(accepted,large,large_reply);
    exact_before(accepted,before,original,reply);
    r2_log_shutdown(); owner=NULL;
    capture=1;
    assert(r2_log_init()==0 && owner);
    capture=0;
    counts(count+1,pending,archived+1,learning+1,reports+1);
    exact_latest(accepted,large,large_reply);
    exact_intents(accepted,large,large_reply);
    exact_before(accepted,before,original,reply);
    assert(r2_log_replay_conversation_archives()==0);
    counts(count+1,pending,archived+1,learning+1,reports+1);
    exact_intents(accepted,large,large_reply);
    int64_t after=r2_log_conversation_turn(recovery,reply);
    assert(after>accepted);
    exact_latest(after,recovery,reply);
    counts(count+2,pending,archived+2,learning+1,reports+1);
    r2_log_shutdown(); owner=NULL;
    capture=1;
    assert(r2_log_init()==0 && owner);
    capture=0;
    exact_latest(after,recovery,reply);
    exact_before(after,accepted,large,large_reply);
    exact_intents(accepted,large,large_reply);
    counts(count+2,pending,archived+2,learning+1,reports+1);
    r2_log_shutdown(); owner=NULL;
    free(large); free(large_reply);
    int total=0;
    for(Boundary at=EVENT_LIMIT;at<=ARCHIVE_LIMIT;at++) total+=observed_full[at];
    printf("NATIVE CAPACITY sqlite_full=%d event_full=%d pending_full=%d learning_full=%d "
           "self_report_full=%d archive_full=%d before=%" PRId64 " accepted=%" PRId64 " after=%" PRId64 "\n",
           total,observed_full[EVENT_LIMIT],observed_full[PENDING_LIMIT],observed_full[LEARNING_LIMIT],
           observed_full[SELF_REPORT_LIMIT],observed_full[ARCHIVE_LIMIT],before,accepted,after);
    return 0;
}
