#define main original_fixture_main
#include "tests/cognitive_prepared_evidence_runtime.c"
#undef main
#include <time.h>

typedef struct { uint64_t statements, steps, seal_reads; } Profile;

static int profile_statement(unsigned mask,void *context,void *statement,void *detail)
{
    (void)detail;
    if(mask!=SQLITE_TRACE_PROFILE) return 0;
    Profile *profile=context;
    sqlite3_stmt *query=statement;
    const char *sql=sqlite3_sql(query);
    profile->statements++;
    profile->steps+=(uint64_t)sqlite3_stmt_status(query,SQLITE_STMTSTATUS_VM_STEP,1);
    if(sql && !strcmp(sql,"SELECT last,digest FROM main.r2_ci_projection_group_v1 WHERE first=?;"))
        profile->seal_reads++;
    return 0;
}

static uint64_t ns(clockid_t clock)
{
    struct timespec now={0};
    if(clock_gettime(clock,&now)) exit(2);
    return (uint64_t)now.tv_sec*UINT64_C(1000000000)+(uint64_t)now.tv_nsec;
}

int main(int argc,char **argv)
{
    if(argc==3) return original_fixture_main(argc,argv);
    if(argc!=6) return 2;
    FILE *file=fopen(argv[1],"rb");
    if(!file) return 2;
    char manifest_bytes[1024];
    size_t size=fread(manifest_bytes,1,sizeof(manifest_bytes),file);
    int complete=feof(file) && !ferror(file);
    if(fclose(file) || !complete) return 2;
    R2CIPreparedManifest manifest={0};
    if(r2_ci_prepared_manifest_decode(manifest_bytes,size,&manifest)) return 2;
    sqlite3 *source=NULL,*target=NULL;
    if(sqlite3_open_v2(argv[2],&source,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK ||
        sqlite3_open_v2(argv[3],&target,SQLITE_OPEN_READWRITE,NULL)!=SQLITE_OK) return 2;
    const char *settings="PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;";
    if(execute(source,settings) || execute(target,settings)) return 2;
    R2CIPreparedCutProof proof={0};
    if(r2_ci_prepared_open_state_proof_checked(source,target,&manifest,1,&proof)!=R2_CI_PREPARED_OPEN_CURRENT)
        return 2;
    Fixture ctx={.source=source,.target=target,.manifest=&manifest,.mode="normal"};
    memset(ctx.generation.bytes,0x71,16);
    R2EvidenceKey key={ctx.generation,2,9};
    Profile profiles[2]={{0}};
    if(atoi(argv[5]) &&
        (sqlite3_trace_v2(source,SQLITE_TRACE_PROFILE,profile_statement,&profiles[0])!=SQLITE_OK ||
         sqlite3_trace_v2(target,SQLITE_TRACE_PROFILE,profile_statement,&profiles[1])!=SQLITE_OK)) return 2;
    int units=atoi(argv[4]);
    uint64_t wall_start=ns(CLOCK_MONOTONIC),cpu_start=ns(CLOCK_PROCESS_CPUTIME_ID);
    for(int i=1;i<=units;i++) {
        R2CIPreparedEvidence receipt={0};
        R2EvidenceScopedPage payload={0};
        int status=r2_ci_prepared_evidence_observe_proof(source,target,&manifest,&proof,
            &key,fixture_reader,&ctx,0,&receipt,&payload);
        if(status!=R2_CI_PREPARED_EVIDENCE_RECORDED || ctx.lock_error ||
            receipt.owner.observation!=i || receipt.revision.observation!=i ||
            receipt.revision.revision!=1 || payload.page.count!=1) return 2;
        r2_evidence_scoped_release(&payload);
    }
    uint64_t cpu=ns(CLOCK_PROCESS_CPUTIME_ID)-cpu_start,wall=ns(CLOCK_MONOTONIC)-wall_start;
    if(ctx.reads!=2*units || sqlite3_next_stmt(source,NULL) || sqlite3_next_stmt(target,NULL) ||
        !sqlite3_get_autocommit(source) || !sqlite3_get_autocommit(target) ||
        sqlite3_close(source)!=SQLITE_OK || sqlite3_close(target)!=SQLITE_OK) return 2;
    printf("{\"wall_ns\":%" PRIu64 ",\"cpu_ns\":%" PRIu64 ",\"reads\":%d,"
        "\"source_statements\":%" PRIu64 ",\"target_statements\":%" PRIu64 ","
        "\"source_steps\":%" PRIu64 ",\"target_steps\":%" PRIu64 ","
        "\"source_seal_reads\":%" PRIu64 "}\n",wall,cpu,ctx.reads,
        profiles[0].statements,profiles[1].statements,profiles[0].steps,profiles[1].steps,profiles[0].seal_reads);
    return 0;
}
