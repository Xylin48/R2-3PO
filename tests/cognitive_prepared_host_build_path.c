#define _GNU_SOURCE
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_scheduler.h"
#include <assert.h>
#include <inttypes.h>
#include <stdlib.h>

/* Comparative fixture, not a replacement for the original build/host
 * matrix. Real boundary-5 seed, real selected native refresh, real
 * audit/staging owner, no live inference or automatic adoption. */
typedef struct {
    R2CIPreparedConnections *p;
    sqlite3 *native;
    unsigned reads,read_begin,write_begin;
} HostFixture;
static int native_read(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    HostFixture *f=context;f->reads++;
    assert(r2_ci_prepared_aux_connections(f->p) && sqlite3_get_autocommit(f->native));
    assert(!sqlite3_next_stmt(f->native,NULL));
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int foreground(void *context) {(void)context;return 1;}
static int trace_begin(unsigned kind,void *context,void *stmt,void *detail)
{
    (void)detail;
    HostFixture *f=context;
    if(kind==SQLITE_TRACE_STMT) {
        const char *q=sqlite3_sql(stmt);
        if(q && !sqlite3_stricmp(q,"BEGIN;")) f->read_begin++;
        if(q && !sqlite3_stricmp(q,"BEGIN IMMEDIATE;")) f->write_begin++;
    }
    return 0;
}
static int64_t scalar(sqlite3 *db,const char *q)
{
    int64_t n=0;assert(!r2_ci_scalar(db,q,&n));return n;
}
static void choose(R2CIPreparedConnections *p,R2CIPreparedScheduler *s,HostFixture *f,int64_t thread,int64_t version)
{
    r2_ci_recurrent_release_concept(&s->core.recurrent);
    R2CIConceptSelection *v=&s->core.recurrent.selection;
    R2CIPreparedConceptStatus n;
    unsigned attempts=0;
    do {
        n=r2_ci_prepared_selection_begin(p,s->core.quota,thread,version,NULL,NULL,v);
        assert(++attempts<=100);
    } while(n==R2_CI_PREPARED_CONCEPT_RETRY);
    assert(n==R2_CI_PREPARED_CONCEPT_PROGRESS);
    do {
        n=r2_ci_prepared_selection_step(p,s->core.quota,v,native_read,f,1,NULL,NULL);
        assert(++attempts<=R2_CI_CONCEPT_SOURCE_MAX+100);
    } while(n==R2_CI_PREPARED_CONCEPT_PROGRESS);
    assert(n==R2_CI_PREPARED_CONCEPT_COMPLETE && v->result==R2_CI_CONCEPT_REFRESH_COMPLETE);
    assert(v->extended.progress.session.start && v->extended.progress.done==53 &&
        v->extended.progress.session.total==53 && !v->extended.next.ref &&
        !v->extended.progress.gaps && !v->extended.progress.deferred);
}
static void host_step(R2CIPreparedConnections *p,R2CIPreparedScheduler *s,HostFixture *f,
    const char *name,int model_due,R2CIPreparedTickStatus expected,int progress)
{
    R2CIReasoningInput in={0};
    f->read_begin=f->write_begin=0;
    sqlite3_int64 before=sqlite3_total_changes64(p->work);
    assert(sqlite3_trace_v2(p->work,SQLITE_TRACE_STMT,trace_begin,f)==SQLITE_OK);
    R2CIPreparedTickStatus n=r2_ci_prepared_scheduler_reasoning_input_mode(p,s,native_read,f,NULL,NULL,1,model_due,&in);
    assert(sqlite3_trace_v2(p->work,0,NULL,NULL)==SQLITE_OK);
    sqlite3_int64 changes=sqlite3_total_changes64(p->work)-before;
    if(n!=expected) fprintf(stderr,"%s actual=%d expected=%d\n",name,n,expected);
    assert(n==expected && r2_ci_prepared_aux_connections(p));
    if(progress) assert(changes>0 && changes<=8 && !in.json);
    else assert(changes==0);
    if(expected==R2_CI_PREPARED_TICK_INPUT)
        assert(in.json && in.extended_adopt_allowed && in.extended_synthesis.last.through==53);
    else assert(!in.json && !in.count);
    printf("%s read-begin=%u write-begin=%u changes=%" PRId64 "\n",name,f->read_begin,f->write_begin,(int64_t)changes);
    r2_ci_reasoning_input_release(&in);
}
static void direct(R2CIPreparedConnections *p,R2CIPreparedScheduler *s,int64_t thread,int64_t version,
    R2CIPreparedExtendedBuildStatus expected,unsigned count)
{
    for(unsigned i=0;i<count;i++) {
        R2CIExtendedOffer offer={0};
        assert(r2_ci_prepared_extended_build_step(p,s->core.quota,thread,version,NULL,NULL,&offer)==expected);
        assert(r2_ci_prepared_aux_connections(p));
    }
}
int main(int argc,char **argv)
{
    assert(argc==15);
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    assert(dir>=0 && !flock(dir,LOCK_EX|LOCK_NB));
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    int64_t thread=strtoll(argv[8],NULL,10),version=strtoll(argv[9],NULL,10);
    size_t quota[5]={0};
    for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[10+i],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    assert(!r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding));
    HostFixture f={.p=&p};
    assert(sqlite3_open_v2(argv[7],&f.native,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);
    R2CIPreparedScheduler *s=calloc(1,sizeof(*s));assert(s);
    assert(!r2_ci_prepared_scheduler_init_locked(&p,quota,dir,s));
    assert(scalar(p.work,"SELECT count(*) FROM ci_extended_assessment;")==53);
    assert(scalar(p.work,"SELECT count(*) FROM ci_extended_synthesis;")==27);
    assert(!scalar(p.work,"SELECT count(*) FROM ci_extended_audit_cursor;"));
    choose(&p,s,&f,thread,version);
    R2CIReasoningInput no={0};sqlite3_int64 before=sqlite3_total_changes64(p.work);
    assert(r2_ci_prepared_scheduler_reasoning_input_mode(&p,s,native_read,&f,foreground,NULL,1,1,&no)==R2_CI_PREPARED_TICK_IDLE);
    assert(!no.json && sqlite3_total_changes64(p.work)==before);
    s->core.recurrent.selection.version++;
    host_step(&p,s,&f,"stale",0,R2_CI_PREPARED_TICK_IDLE,0);
    assert(!s->core.recurrent.selection.thread && !scalar(p.work,"SELECT count(*) FROM ci_extended_audit_cursor;"));
    choose(&p,s,&f,thread,version);
    host_step(&p,s,&f,"audit",0,R2_CI_PREPARED_TICK_PROGRESS,1);
    assert(scalar(p.work,"SELECT visited FROM ci_extended_audit_cursor;")==1);
    direct(&p,s,thread,version,R2_CI_PREPARED_EXT_BUILD_AUDIT,79);
    assert(scalar(p.work,"SELECT through_count FROM ci_extended_audit_cursor;")==53);
    choose(&p,s,&f,thread,version);
    host_step(&p,s,&f,"stage-begin",0,R2_CI_PREPARED_TICK_PROGRESS,1);
    assert(scalar(p.work,"SELECT position FROM ci_extended_manifest_v1;")==0);
    host_step(&p,s,&f,"stage-frame",0,R2_CI_PREPARED_TICK_PROGRESS,1);
    assert(scalar(p.work,"SELECT position FROM ci_extended_manifest_v1;")==1);
    direct(&p,s,thread,version,R2_CI_PREPARED_EXT_BUILD_STAGE,79);
    assert(scalar(p.work,"SELECT position FROM ci_extended_manifest_v1 WHERE seal IS NOT NULL;")==80);
    choose(&p,s,&f,thread,version);
    host_step(&p,s,&f,"verify-frame",0,R2_CI_PREPARED_TICK_PROGRESS,1);
    assert(scalar(p.work,"SELECT position FROM ci_extended_verify_v1;")==1);
    direct(&p,s,thread,version,R2_CI_PREPARED_EXT_BUILD_STAGE,79);
    assert(scalar(p.work,"SELECT position FROM ci_extended_verify_v1 WHERE verified=1;")==80);
    choose(&p,s,&f,thread,version);
    host_step(&p,s,&f,"cooldown",0,R2_CI_PREPARED_TICK_IDLE,0);
    host_step(&p,s,&f,"actual-offer",1,R2_CI_PREPARED_TICK_INPUT,0);
    assert(!scalar(p.work,"SELECT count(*) FROM ci_extended_decision_v1;"));
    assert(!scalar(p.knowledge,"SELECT count(*) FROM ci_extended_result_v1;"));
    assert(scalar(p.work,"SELECT version FROM ci_thread;")==version);
    free(s);assert(sqlite3_close(f.native)==SQLITE_OK);
    assert(!r2_ci_prepared_connections_close(&p) && !close(dir));
    return 0;
}
