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

static int count_assessment_reads(unsigned event,void *context,void *statement,void *sql)
{
    (void)sql;
    const char *text=sqlite3_sql(statement);
    const char prefix[]="SELECT a.ordinal,a.ref,a.receipt,a.slot,a.version,";
    if(event==SQLITE_TRACE_STMT && text && !strncmp(text,prefix,sizeof(prefix)-1)) {
        unsigned *reads=context;
        ++*reads;
    }
    return 0;
}

static void assessment_fault(R2CIPreparedConnections *p,const size_t quota[5],
    const R2CIConceptSelection *sel,const char *name)
{
    const R2CIExtendedProgress *progress=&sel->extended.progress;
    int predecessor=strcmp(name,"tail-note")!=0;
    int64_t ordinal=progress->done-predecessor;
    assert(ordinal>0);
    const char *change=NULL;
    if(!strcmp(name,"tail-note") || !strcmp(name,"predecessor-note"))
        change="UPDATE main.ci_extended_assessment SET note='changed fixture note' WHERE thread=?1 AND start_version=?2 AND ordinal=?3;";
    else if(!strcmp(name,"predecessor-chain"))
        change="UPDATE main.ci_extended_assessment SET chain=zeroblob(32) WHERE thread=?1 AND start_version=?2 AND ordinal=?3;";
    else if(!strcmp(name,"predecessor-source"))
        change="UPDATE main.ci_concept_reasoning_source SET digest=zeroblob(32) WHERE (receipt,slot)=(SELECT receipt,slot FROM main.ci_extended_assessment WHERE thread=?1 AND start_version=?2 AND ordinal=?3);";
    else if(!strcmp(name,"predecessor-missing"))
        change="DELETE FROM main.ci_extended_assessment WHERE thread=?1 AND start_version=?2 AND ordinal=?3;";
    else if(!strcmp(name,"predecessor-conflict"))
        change="INSERT INTO main.ci_concept_knowledge_intent SELECT receipt,2,3,0,0,0,0,0,0 FROM main.ci_extended_assessment WHERE thread=?1 AND start_version=?2 AND ordinal=?3;";
    assert(change);
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(p->work,change,-1,&st,NULL)==SQLITE_OK);
    assert(sqlite3_bind_int64(st,1,sel->thread)==SQLITE_OK);
    assert(sqlite3_bind_int64(st,2,progress->session.start)==SQLITE_OK);
    assert(sqlite3_bind_int64(st,3,ordinal)==SQLITE_OK);
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(p->work)==1);
    assert(sqlite3_finalize(st)==SQLITE_OK);
    assert(sqlite3_get_autocommit(p->work));
    (void)quota;
}

static unsigned expect_fault(R2CIPreparedConnections *p,const size_t quota[5],
    const R2CIConceptSelection *selection,const char *name)
{
    sqlite3 *db[]={p->work,p->queue,p->episodic,p->knowledge};
    sqlite3_int64 changes[4];
    for(size_t j=0;j<4;j++) changes[j]=sqlite3_total_changes64(db[j]);
    unsigned reads=0;
    assert(sqlite3_trace_v2(p->work,SQLITE_TRACE_STMT,count_assessment_reads,&reads)==SQLITE_OK);
    assert(r2_ci_prepared_selection_check(p,quota,selection,0,NULL)==R2_CI_PREPARED_CONCEPT_ERROR);
    assert(sqlite3_trace_v2(p->work,0,NULL,NULL)==SQLITE_OK);
    assert(reads==(!strcmp(name,"tail-note")?1u:2u));
    for(size_t j=0;j<4;j++) {
        assert(sqlite3_total_changes64(db[j])==changes[j]);
        assert(sqlite3_get_autocommit(db[j]) && !sqlite3_next_stmt(db[j],NULL));
    }
    return reads;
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
    const char *fault=getenv("G08_ASSESSMENT_FAULT");
    if(fault) {
        assessment_fault(&p,quota,&sel,fault);
        unsigned first=expect_fault(&p,quota,&sel,fault);
        assert(!r2_ci_prepared_connections_close(&p));
        assert(!r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding));
        unsigned restarted=expect_fault(&p,quota,&sel,fault);
        printf("{\"fault\":\"%s\",\"checks\":2,\"assessment_reads\":%u,\"restart_reads\":%u}\n",fault,first,restarted);
        assert(!r2_ci_prepared_connections_close(&p) && !close(dir));
        return 0;
    }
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
    printf("{\"count\":%u,\"version\":%" PRId64 ",\"head\":%" PRId64 ",\"selection_begin_units\":%u,"
           "\"done\":%" PRId64 ",\"deferred\":%" PRId64 ",\"next_ref\":%" PRId64 ",\"cpu_ns\":%" PRIu64 ",\"wall_ns\":%" PRIu64 "}\n",
           count,version,head,units,sel.extended.progress.done,sel.extended.progress.deferred,sel.extended.next.ref,cpu,wall);
    assert(!r2_ci_prepared_connections_close(&p) && !close(dir));
#ifdef G08_SELECTION_PROFILE
    g08_whole_dump();
#endif
    return 0;
}
