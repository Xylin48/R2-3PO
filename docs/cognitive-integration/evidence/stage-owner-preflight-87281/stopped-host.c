#define main r2_synthetic_seed_fixture_main
#include "/mnt/data/r2-stage-source/candidate/tests/cognitive_prepared_host_build_path.c"
#undef main
/* Comparative stopped-image check only: a disposable exact archive copy. */
int main(int argc,char **argv)
{
    assert(argc==15);
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    assert(dir>=0 && !flock(dir,LOCK_EX|LOCK_NB));
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    int64_t thread=strtoll(argv[8],NULL,10),version=strtoll(argv[9],NULL,10);
    size_t quota[5]={0};for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[10+i],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    assert(!r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding));
    HostFixture f={.p=&p};assert(sqlite3_open_v2(argv[7],&f.native,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);
    R2CIPreparedScheduler *s=calloc(1,sizeof(*s));assert(s);
    assert(!r2_ci_prepared_scheduler_init_locked(&p,quota,dir,s));
    assert(scalar(p.work,"SELECT count(*) FROM ci_extended_assessment;")==53);
    assert(scalar(p.work,"SELECT count(*) FROM ci_extended_synthesis;")==27);
    assert(scalar(p.work,"SELECT position FROM ci_extended_manifest_v1 WHERE seal IS NULL;")==77);
    assert(scalar(p.work,"SELECT through_count FROM ci_extended_audit_cursor;")==53);
    unsigned projections=0;
    for(;;) {
        R2CIPreparedRecurrentReport out={0};
        R2CIPreparedTickStatus n=r2_ci_prepared_recurrent_projection(&p,NULL,NULL,&out);
        if(n==R2_CI_PREPARED_TICK_IDLE) break;
        assert(n==R2_CI_PREPARED_TICK_PROGRESS && ++projections<=4);
    }
    printf("recovered projection groups=%u\n",projections);fflush(stdout);
    choose(&p,s,&f,thread,version);
    R2CIReasoningInput no={0};sqlite3_int64 before=sqlite3_total_changes64(p.work);
    assert(r2_ci_prepared_scheduler_reasoning_input_mode(&p,s,native_read,&f,foreground,NULL,1,1,&no)==R2_CI_PREPARED_TICK_IDLE);
    assert(!no.json && sqlite3_total_changes64(p.work)==before);
    s->core.recurrent.selection.version++;
    host_step(&p,s,&f,"stale",0,R2_CI_PREPARED_TICK_IDLE,0);
    assert(!s->core.recurrent.selection.thread);
    assert(scalar(p.work,"SELECT position FROM ci_extended_manifest_v1;")==77);
    choose(&p,s,&f,thread,version);
    for(int i=78;i<=80;i++) {
        host_step(&p,s,&f,"stage-frame",0,R2_CI_PREPARED_TICK_PROGRESS,1);
        assert(scalar(p.work,"SELECT position FROM ci_extended_manifest_v1;")==i);
    }
    assert(scalar(p.work,"SELECT position FROM ci_extended_manifest_v1 WHERE seal IS NOT NULL;")==80);
    host_step(&p,s,&f,"verify-frame",0,R2_CI_PREPARED_TICK_PROGRESS,1);
    assert(scalar(p.work,"SELECT position FROM ci_extended_verify_v1;")==1);
    assert(!scalar(p.work,"SELECT count(*) FROM ci_extended_decision_v1;"));
    assert(!scalar(p.knowledge,"SELECT count(*) FROM ci_extended_result_v1;"));
    assert(scalar(p.work,"SELECT version FROM ci_thread;")==version);
    free(s);assert(sqlite3_close(f.native)==SQLITE_OK);
    assert(!r2_ci_prepared_connections_close(&p) && !close(dir));
    return 0;
}
