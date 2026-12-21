/* G09: actual SQLite capacity refusal in the original Life Log owner.
 * Linker wrappers constrain only the private owner connection at an exact
 * transaction boundary and observe real SQLite results. No fabricated
 * error return, system disk quota, live source, or production change. */
#ifdef R2_C021_OBSERVATION
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "Log.h"
#include "r2_diary.h"
#include <assert.h>
#include <inttypes.h>
#include <sqlite3.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef R2_C021_OBSERVATION
#include "r2_evidence_identity_sqlite.h"
#include <fcntl.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#ifndef R2_C021_ENCODING
#define R2_C021_ENCODING "UTF-8"
#endif
#ifndef R2_C021_MIB
#define R2_C021_MIB 32
#endif
#ifndef R2_C021_AMBIGUOUS
#define R2_C021_AMBIGUOUS 0
#endif
#endif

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


#ifdef R2_C021_OBSERVATION
/* Opt-in measurement of the actual Life Log owner, using the same private
 * native-owner fixture link inputs and SQLite wrappers as capacity tests.
 * Also link --wrap=pthread_mutex_lock and --wrap=pthread_mutex_unlock.
 * Never run against an existing or production database. */
static int c021_lock_capture,c021_locks,c021_unlocks;
static pthread_mutex_t *c021_mutex;
static int64_t c021_acquired,c021_held;
static int64_t c021_now(void)
{
    struct timespec ts;
    assert(clock_gettime(CLOCK_MONOTONIC,&ts)==0);
    return (int64_t)ts.tv_sec*INT64_C(1000000000)+ts.tv_nsec;
}
int __real_pthread_mutex_lock(pthread_mutex_t *);
int __real_pthread_mutex_unlock(pthread_mutex_t *);
int __wrap_pthread_mutex_lock(pthread_mutex_t *m)
{
    int rc=__real_pthread_mutex_lock(m);
    if(c021_lock_capture) {
        assert(rc==0 && !c021_locks && !c021_mutex);
        c021_locks++;c021_mutex=m;c021_acquired=c021_now();
    }
    return rc;
}
int __wrap_pthread_mutex_unlock(pthread_mutex_t *m)
{
    if(c021_lock_capture) {
        assert(m==c021_mutex && c021_locks==1 && !c021_unlocks);
        c021_held=c021_now()-c021_acquired;
        c021_unlocks++;
    }
    return __real_pthread_mutex_unlock(m);
}
typedef struct {
    const char *raw,*metadata,*identity,*storage;
    int raw_count,metadata_count,identity_count,storage_count,exact_count;
} C021Trace;
static int c021_trace(unsigned event,void *context,void *statement,void *unused)
{
    (void)unused;
    if(event!=SQLITE_TRACE_STMT) return 0;
    C021Trace *t=context;const char *sql=sqlite3_sql(statement);
    if(!sql) return 0;
    if(!strcmp(sql,t->raw)) t->raw_count++;
    else if(!strcmp(sql,t->metadata)) t->metadata_count++;
    else if(!strcmp(sql,t->identity)) t->identity_count++;
    else if(!strcmp(sql,t->storage)) t->storage_count++;
    else if(!strncmp(sql,"SELECT \"",8) && strstr(sql," WHERE _rowid_=?1;")) t->exact_count++;
    return 0;
}
static int c021_db_counter(int op)
{
    int value=0,unused=0;
    assert(sqlite3_db_status(owner,op,&value,&unused,0)==SQLITE_OK);
    return value;
}
static int c021_observe(const char *label,int turns,int64_t after,int64_t through,
                        size_t limit,R2EvidenceScopedPage *page)
{
    C021Trace trace={0};size_t fields=0;
    assert(!r2_evidence_queries_all(R2_EVIDENCE_LIFE_LOG,turns,&trace.raw,&trace.metadata,
        &trace.identity,&trace.storage,NULL,&fields) && fields==R2_EVIDENCE_LOG_FIELDS);
    assert(sqlite3_trace_v2(owner,SQLITE_TRACE_STMT,c021_trace,&trace)==SQLITE_OK);
    int cache_before=c021_db_counter(SQLITE_DBSTATUS_CACHE_USED);
    int hit_before=c021_db_counter(SQLITE_DBSTATUS_CACHE_HIT);
    int miss_before=c021_db_counter(SQLITE_DBSTATUS_CACHE_MISS);
    sqlite3_int64 mem_before=0,unused=0,current=0,peak=0,largest=0;
    assert(sqlite3_status64(SQLITE_STATUS_MEMORY_USED,&mem_before,&unused,1)==SQLITE_OK);
    assert(sqlite3_status64(SQLITE_STATUS_MALLOC_SIZE,&unused,&largest,1)==SQLITE_OK);
    c021_locks=c021_unlocks=0;c021_mutex=NULL;c021_held=0;
    int64_t start=c021_now();c021_lock_capture=1;
    int rc=turns?r2_log_turn_discovery_page(after,through,limit,page):
        r2_log_evidence_scoped_page_with_limit(after,through,limit,page);
    c021_lock_capture=0;int64_t wall=c021_now()-start;
    assert(c021_locks==1 && c021_unlocks==1 && c021_held>=0 && wall>=c021_held);
    assert(sqlite3_status64(SQLITE_STATUS_MEMORY_USED,&current,&peak,0)==SQLITE_OK);
    assert(sqlite3_status64(SQLITE_STATUS_MALLOC_SIZE,&unused,&largest,0)==SQLITE_OK);
    assert(sqlite3_trace_v2(owner,0,NULL,NULL)==SQLITE_OK);
    printf("C021 %s rc=%d rows=%zu cursor=%" PRId64 " more=%d oversized=%" PRId64
           " wall_ns=%" PRId64 " owner_lock_ns=%" PRId64
           " sqlite_memory_before=%" PRId64 " sqlite_memory_peak=%" PRId64
           " sqlite_memory_after=%" PRId64 " sqlite_largest_allocation=%" PRId64
           " cache_before=%d cache_after=%d cache_hit_delta=%d cache_miss_delta=%d"
           " raw=%d metadata=%d storage=%d exact_field=%d identity=%d\n",
           label,rc,page->page.count,page->page.next_after_id,page->page.has_more,page->oversized.id,
           wall,c021_held,(int64_t)mem_before,(int64_t)peak,(int64_t)current,(int64_t)largest,
           cache_before,c021_db_counter(SQLITE_DBSTATUS_CACHE_USED),
           c021_db_counter(SQLITE_DBSTATUS_CACHE_HIT)-hit_before,
           c021_db_counter(SQLITE_DBSTATUS_CACHE_MISS)-miss_before,
           trace.raw_count,trace.metadata_count,trace.storage_count,trace.exact_count,trace.identity_count);
    assert(sqlite3_get_autocommit(owner) && !sqlite3_next_stmt(owner,NULL));
    return rc;
}
static void c021_plan(const char *label,const char *query,int64_t after,int64_t through)
{
    char *sql=sqlite3_mprintf("EXPLAIN QUERY PLAN %s",query);assert(sql);
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(owner,sql,-1,&st,NULL);sqlite3_free(sql);
    if(rc!=SQLITE_OK) {
        printf("C021 plan=%s unavailable=%d\n",label,rc);
        sqlite3_finalize(st);return;
    }
    assert(r2_evidence_bind_range(st,after,through,2)==SQLITE_OK);
    while((rc=sqlite3_step(st))==SQLITE_ROW)
        printf("C021 plan=%s %s\n",label,sqlite3_column_text(st,3));
    assert(rc==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
}
static void c021_exact_row(const R2EvidenceScopedPage *page,int64_t id,const char *user)
{
    assert(page->page.count==1 && page->page.next_after_id==id && !page->oversized.id);
    const R2EvidenceRecord *r=&page->page.records[0];
    const R2EvidenceField *f=&r->fields[R2_EVIDENCE_LOG_ARCHIVE_USER];
    assert(r->id==id && r->owner==R2_EVIDENCE_LIFE_LOG && f->type==R2_EVIDENCE_TEXT &&
        f->length==strlen(user) && !memcmp(f->bytes,user,f->length));
}
static int c021_observation(void)
{
    /* All private path macros must be passed to both translation units.
       Refuse defaults and refuse an existing database even in a fixture. */
    assert(!strcmp(R2_ROOT,".") && !strcmp(R2_WORKSPACE,".") &&
        !strcmp(R2_DIARY_DATABASE,"c021-owner.db"));
    const char *encoding=R2_C021_ENCODING;
    assert(!strcmp(encoding,"UTF-8") || !strcmp(encoding,"UTF-16le") || !strcmp(encoding,"UTF-16be"));
    assert(R2_C021_MIB>=16 && R2_C021_MIB<=128 &&
        (R2_C021_AMBIGUOUS==0 || R2_C021_AMBIGUOUS==1));
    int fd=open(R2_DIARY_DATABASE,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    assert(fd>=0 && close(fd)==0);
    assert(sqlite3_config(SQLITE_CONFIG_MEMSTATUS,1)==SQLITE_OK);
    sqlite3 *seed=NULL;
    assert(__real_sqlite3_open_v2(R2_DIARY_DATABASE,&seed,SQLITE_OPEN_READWRITE,NULL)==SQLITE_OK);
    char *setup=sqlite3_mprintf("PRAGMA encoding=%Q;CREATE TABLE c021_seed(x);DROP TABLE c021_seed;",encoding);
    assert(setup && sqlite3_exec(seed,setup,NULL,NULL,NULL)==SQLITE_OK);
    sqlite3_free(setup);assert(sqlite3_close(seed)==SQLITE_OK);
    capture=1;assert(r2_log_init()==0 && owner);capture=0;
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(owner,"PRAGMA encoding;",-1,&st,NULL)==SQLITE_OK &&
        sqlite3_step(st)==SQLITE_ROW && !strcmp((const char*)sqlite3_column_text(st,0),encoding));
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
    R2EvidenceGeneration generation={0};assert(!r2_log_evidence_enroll(&generation));
    int64_t before=r2_log_conversation_turn("c021 before","reply");
    int64_t target=r2_log_conversation_turn("c021 archive","reply");
    int64_t after=r2_log_conversation_turn("c021 after","reply");
    assert(before>0 && target>before && after>target);
    /* Seed a larger legacy archived utterance after the normal owner has
       published its identity. No seeding or full-payload read is measured. */
    const char *update=R2_C021_AMBIGUOUS?
        "UPDATE main.r2_log_conversations SET user_text=replace(hex(zeroblob(?1)),'0','a')||char(0) WHERE event_id=?2;":
        "UPDATE main.r2_log_conversations SET user_text=replace(hex(zeroblob(?1)),'0','a') WHERE event_id=?2;";
    int64_t bytes=(int64_t)R2_C021_MIB*1024*1024;
    assert(sqlite3_prepare_v2(owner,update,-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_int64(st,1,bytes/2)==SQLITE_OK && sqlite3_bind_int64(st,2,target)==SQLITE_OK &&
        sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(owner)==1 && sqlite3_finalize(st)==SQLITE_OK);
    printf("C021 sqlite=%s source_id=%s encoding=%s archived_utf8_bytes=%" PRId64
           " ambiguous=%d memory_status=enabled cache_state=post_seed\n",
           sqlite3_libversion(),sqlite3_sourceid(),encoding,bytes+R2_C021_AMBIGUOUS,R2_C021_AMBIGUOUS);
    sqlite3_int64 changes=sqlite3_total_changes64(owner);
    R2EvidenceScopedPage page={0};
    assert(c021_observe("oversized-first",0,target-1,target,1,&page)==R2_EVIDENCE_PAYLOAD_TOO_LARGE &&
        !page.page.records && !page.page.count && page.oversized.id==target &&
        page.oversized.conversation_turn && !memcmp(page.generation.bytes,generation.bytes,16));
    r2_evidence_scoped_release(&page);
    assert(c021_observe("affordable-prefix",1,before-1,target,2,&page)==0 &&
        page.page.has_more && !memcmp(page.generation.bytes,generation.bytes,16));
    c021_exact_row(&page,before,"c021 before");r2_evidence_scoped_release(&page);
    assert(c021_observe("tail",0,after-1,after,1,&page)==0 && !page.page.has_more);
    c021_exact_row(&page,after,"c021 after");r2_evidence_scoped_release(&page);
    for(int turns=0;turns<=1;turns++) {
        const char *raw=NULL,*meta=NULL,*ids=NULL,*storage=NULL;size_t fields=0;
        assert(!r2_evidence_queries_all(R2_EVIDENCE_LIFE_LOG,turns,&raw,&meta,&ids,&storage,NULL,&fields));
        c021_plan(turns?"turn-raw":"raw",raw,before-1,target);
        if(sqlite3_libversion_number()>=3043000) c021_plan(turns?"turn-metadata":"metadata",meta,before-1,target);
        c021_plan(turns?"turn-storage":"storage",storage,before-1,target);
        c021_plan(turns?"turn-identity":"identity",ids,before-1,target);
    }
    /* Independently verify complete retained archive bytes only AFTER
       the measured owner visits, not just SQL length before a NUL. */
    assert(sqlite3_prepare_v2(owner,"SELECT user_text FROM main.r2_log_conversations WHERE event_id=?1;",-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_int64(st,1,target)==SQLITE_OK && sqlite3_step(st)==SQLITE_ROW &&
        sqlite3_column_type(st,0)==SQLITE_TEXT);
    const unsigned char *value=sqlite3_column_text(st,0);
    assert(value && sqlite3_column_bytes(st,0)==bytes+R2_C021_AMBIGUOUS);
    for(int64_t i=0;i<bytes;i++) assert(value[i]=='a');
    if(R2_C021_AMBIGUOUS) assert(value[bytes]==0);
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK &&
        sqlite3_total_changes64(owner)==changes);
    r2_log_shutdown();owner=NULL;
    return 0;
}
#endif

int main(void)
{
#ifdef R2_C021_OBSERVATION
    return c021_observation();
#endif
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
