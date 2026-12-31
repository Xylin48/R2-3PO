#define _GNU_SOURCE
#include <assert.h>
#include <time.h>
#include <inttypes.h>
#include <stdlib.h>
#ifdef G08_SELECTION_PROFILE
#include "g08_whole_trace_support.h"
#endif
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_reasoning_save.h"

/* Detached original check only. Real archived current-cut database owners
 * and native set witness; original selection_begin builds the selection.
 * No artificial selection, native write, model attempt or semantic advance.
 * A repeated stable read is intentionally NOT an integrated workload. */
static uint64_t stamp(clockid_t clock)
{
    struct timespec t;
    assert(clock_gettime(clock,&t)==0);
    return (uint64_t)t.tv_sec*UINT64_C(1000000000)+(uint64_t)t.tv_nsec;
}

static int observe_cue_seek(unsigned event,void *context,void *statement,void *sql)
{
    (void)sql;
    const char prefix[]="SELECT 1 FROM main.ci_candidate_cue WHERE candidate=?1 ORDER BY id DESC LIMIT 1 OFFSET ?2;";
    const char *query=sqlite3_sql(statement);
    if(event==SQLITE_TRACE_STMT && query && !strcmp(query,prefix)) {
        unsigned *calls=context;
        ++*calls;
    }
    return 0;
}

static int refuse_cue_read(void *context,int action,const char *table,const char *column,
    const char *database,const char *trigger)
{
    (void)context;(void)column;(void)database;(void)trigger;
    return action==SQLITE_READ && table && !strcmp(table,"ci_candidate_cue")?SQLITE_DENY:SQLITE_OK;
}

static void cue_receipts(R2CIPreparedConnections *p,const size_t quota[5],
    const R2CIConceptSelection *selected)
{
    unsigned guarded=0,standalone=0;
    assert(sqlite3_trace_v2(p->knowledge,SQLITE_TRACE_STMT,observe_cue_seek,&guarded)==SQLITE_OK);
    assert(r2_ci_prepared_selection_check(p,quota,selected,0,NULL)==R2_CI_PREPARED_CONCEPT_PROGRESS);
    assert(sqlite3_trace_v2(p->knowledge,0,NULL,NULL)==SQLITE_OK);
    assert(guarded==G08_EXPECT_CUE_READS);
    int64_t candidate=selected->extended.progress.session.candidate;
    assert(sqlite3_exec(p->knowledge,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK);
    assert(sqlite3_trace_v2(p->knowledge,SQLITE_TRACE_STMT,observe_cue_seek,&standalone)==SQLITE_OK);
    R2CIInventoryState inventory={0};
    assert(r2_ci_inventory_observed_tx(p->knowledge,candidate,&inventory)==1 && inventory.complete);
    assert(sqlite3_trace_v2(p->knowledge,0,NULL,NULL)==SQLITE_OK && standalone==1);
    assert(sqlite3_set_authorizer(p->knowledge,refuse_cue_read,NULL)==SQLITE_OK);
    assert(r2_ci_inventory_observed_tx(p->knowledge,candidate,&inventory)<0 && !inventory.complete);
    assert(sqlite3_set_authorizer(p->knowledge,NULL,NULL)==SQLITE_OK);
    assert(sqlite3_exec(p->knowledge,"ROLLBACK;",NULL,NULL,NULL)==SQLITE_OK);
    assert(!sqlite3_next_stmt(p->knowledge,NULL));
    assert(r2_ci_prepared_selection_check(p,quota,selected,0,NULL)==R2_CI_PREPARED_CONCEPT_PROGRESS);
}

int main(int argc,char **argv)
{
    assert(argc==10);
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    assert(dir>=0 && !flock(dir,LOCK_EX|LOCK_NB));
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    size_t quota[5]={16,16,8,8,8};
    int64_t version=strtoll(argv[7],NULL,10),head=strtoll(argv[8],NULL,10);
    unsigned count=(unsigned)strtoul(argv[9],NULL,10);
    assert(version>0 && head>0 && count>0 && count<=400);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    assert(!r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding));
    assert(p.cut_proof.valid && p.cut_proof.fk_checked && p.cut_proof.head==head);
    R2CIThread before={0},after={0};
    assert(r2_ci_thread_load(p.work,1,&before)==1 && before.version==version);
    R2CIConceptSelection sel={0};
    R2CIPreparedConceptStatus status;
    unsigned units=0;
    do {
        status=r2_ci_prepared_selection_begin(&p,quota,1,version,NULL,NULL,&sel);
        assert(++units<=100);
    } while(status==R2_CI_PREPARED_CONCEPT_RETRY);
    assert(status==R2_CI_PREPARED_CONCEPT_PROGRESS && sel.thread==1 && sel.version==version);
    assert(sel.extended.progress.session.start==56 && sel.extended.next.ref>0);
    assert(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)==R2_CI_PREPARED_CONCEPT_PROGRESS);
    sel.base.thread_digest[0]^=1;
    assert(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)==R2_CI_PREPARED_CONCEPT_RETRY);
    sel.base.thread_digest[0]^=1;
    sel.base.checkpoint.digest[0]^=1;
    assert(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)==R2_CI_PREPARED_CONCEPT_RETRY);
    sel.base.checkpoint.digest[0]^=1;
    assert(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)==R2_CI_PREPARED_CONCEPT_PROGRESS);
    cue_receipts(&p,quota,&sel);
    sqlite3 *db[]={p.work,p.queue,p.episodic,p.knowledge};
    sqlite3_int64 changes[4];
    for(size_t j=0;j<4;j++) changes[j]=sqlite3_total_changes64(db[j]);
    uint64_t w=stamp(CLOCK_MONOTONIC),c=stamp(CLOCK_THREAD_CPUTIME_ID);
    for(unsigned i=0;i<count;i++) {
#ifdef G08_SELECTION_PROFILE
        g08_whole_root_on();
        uint32_t root=g08_whole_enter("slice",i);
#endif
        status=r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL);
#ifdef G08_SELECTION_PROFILE
        g08_whole_leave(root,status,0,0);g08_whole_root_off();
#endif
        assert(status==R2_CI_PREPARED_CONCEPT_PROGRESS);
        assert(r2_ci_prepared_aux_connections(&p));
        for(size_t j=0;j<4;j++) {
            assert(sqlite3_total_changes64(db[j])==changes[j]);
            assert(sqlite3_get_autocommit(db[j]) && !sqlite3_next_stmt(db[j],NULL));
        }
    }
    uint64_t cpu=stamp(CLOCK_THREAD_CPUTIME_ID)-c,wall=stamp(CLOCK_MONOTONIC)-w;
    assert(r2_ci_thread_load(p.work,1,&after)==1 && r2_ci_thread_equal(&before,&after));
    assert(r2_ci_prepared_open_state_proof_checked(p.episodic,p.knowledge,&p.manifest,1,&p.cut_proof)==R2_CI_PREPARED_OPEN_CURRENT);
    assert(p.cut_proof.valid && p.cut_proof.fk_checked && p.cut_proof.head==head);
    printf("{\"cue_seeks\":%u,\"count\":%u,\"version\":%" PRId64 ",\"head\":%" PRId64 ",\"selection_begin_units\":%u,"
           "\"done\":%" PRId64 ",\"deferred\":%" PRId64 ",\"next_ref\":%" PRId64 ",\"cpu_ns\":%" PRIu64 ",\"wall_ns\":%" PRIu64 "}\n",
           G08_EXPECT_CUE_READS,count,version,head,units,sel.extended.progress.done,sel.extended.progress.deferred,sel.extended.next.ref,cpu,wall);
    assert(!r2_ci_prepared_connections_close(&p) && !close(dir));
#ifdef G08_SELECTION_PROFILE
    g08_whole_dump();
#endif
    return 0;
}
