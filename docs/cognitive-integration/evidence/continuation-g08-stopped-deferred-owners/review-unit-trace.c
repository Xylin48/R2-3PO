#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_extended_build.h"

/* Reopen the original completed 53-root synthesis BEFORE the audit.
 * The prepared owner must derive the entire audit and stage itself. */
static int deny(void *context) {(void)context;return 1;}
static int sql(sqlite3 *db,const char *statement)
{return sqlite3_exec(db,statement,NULL,NULL,NULL)==SQLITE_OK?0:-1;}
static int trace_pending(unsigned kind,void *context,void *stmt,void *detail)
{
    (void)detail;
    if(kind==SQLITE_TRACE_STMT) {
        const char *query=sqlite3_sql(stmt);
        if(query && strstr(query,"BETWEEN bounds.low AND bounds.high")) (*(int *)context)++;
    }
    return 0;
}
static int pending_ownership(void)
{
    sqlite3 *db=NULL;
    if(sqlite3_open(":memory:",&db)!=SQLITE_OK) return 2;
    int ok=!sql(db,
        "CREATE TABLE ci_concept_reasoning(id INTEGER PRIMARY KEY,thread INTEGER,version INTEGER,status INTEGER);"
        "CREATE TABLE ci_concept_knowledge_intent(receipt INTEGER PRIMARY KEY,state INTEGER);"
        "CREATE INDEX ci_concept_knowledge_pending ON ci_concept_knowledge_intent(state,receipt);"
        "CREATE TABLE ci_extended_decision_v1(receipt INTEGER PRIMARY KEY,workspace BLOB,state INTEGER);"
        "CREATE INDEX ci_extended_decision_pending_receipt_v1 ON ci_extended_decision_v1(receipt) WHERE state=1;"
        "INSERT INTO ci_concept_reasoning VALUES(1,8,1,0),(2,7,3,0),(10,8,2,0),"
        "(20,7,1,0),(30,8,3,0),(40,9,1,1);"
        "INSERT INTO ci_concept_knowledge_intent VALUES(1,1),(2,1),(10,1);"
        "INSERT INTO ci_extended_decision_v1 VALUES(20,x'02',1),(30,x'02',1);");
    for(int indexed=0;ok && indexed<2;indexed++) {
        if(indexed) ok=!sql(db,"CREATE INDEX ci_concept_reasoning_thread_receipt_v1 ON ci_concept_reasoning(thread,id);");
        int bounded_calls=0;
        ok=ok && sqlite3_trace_v2(db,SQLITE_TRACE_STMT,trace_pending,&bounded_calls)==SQLITE_OK &&
            !sql(db,"BEGIN;") &&
            r2_ci_decision_thread_pending_query(db,7)==1 &&
            r2_ci_decision_thread_pending_query(db,9)==1 &&
            r2_ci_decision_thread_pending_query(db,99)==0 &&
            !sql(db,"UPDATE ci_concept_knowledge_intent SET state=2 WHERE receipt=2;") &&
            r2_ci_decision_thread_pending_query(db,7)==1 &&
            !sql(db,"UPDATE ci_extended_decision_v1 SET state=3 WHERE receipt=20;") &&
            r2_ci_decision_thread_pending_query(db,7)==0 &&
            r2_ci_decision_thread_pending_query(db,8)==1 &&
            !sqlite3_next_stmt(db,NULL) && !sql(db,"ROLLBACK;") && bounded_calls==(indexed?6:0);
        if(sqlite3_trace_v2(db,0,NULL,NULL)!=SQLITE_OK) ok=0;
    }
    if(!ok) (void)r2_ci_prepared_rollback_owned(db);
    return sqlite3_close(db)==SQLITE_OK && ok?0:2;
}
static int count_owner_reservations(unsigned kind,void *context,void *statement,void *detail)
{
    (void)kind;(void)detail;
    const char *sql=sqlite3_sql(statement);
    if(sql && (strstr(sql,"FROM main.ci_candidate c JOIN main.ci_ref a") ||
               strstr(sql,"FROM main.ci_candidate_evidence")))
        (*(size_t*)context)++;
    return 0;
}

int main(int argc,char **argv)
{
    if(argc==2 && !strcmp(argv[1],"--pending-ownership")) return pending_ownership();
    if(argc!=15) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    const char *mode=argv[7];
    int64_t thread=strtoll(argv[8],NULL,10),version=strtoll(argv[9],NULL,10);
    size_t quota[5]={0};
    for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[10+i],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding)) return 2;
    if(!strcmp(mode,"deny")) sqlite3_commit_hook(p.work,deny,NULL);
    else if(strcmp(mode,"normal") && strcmp(mode,"yield") && strcmp(mode,"measure")) return 2;
    R2CIExtendedOffer offer={0};
    int measure=!strcmp(mode,"measure");
    size_t reserved=0,visits=0;
    const char *trace_path=getenv("R2_OFFER_REVIEW_TRACE");
    if(trace_path && sqlite3_trace_v2(p.knowledge,SQLITE_TRACE_STMT,count_owner_reservations,&reserved)!=SQLITE_OK) return 2;
    R2CIPreparedExtendedBuildStatus status=R2_CI_PREPARED_EXT_BUILD_WAIT;
    do {
        status=r2_ci_prepared_extended_build_step(&p,quota,thread,version,
            !strcmp(mode,"yield")?deny:NULL,NULL,&offer);
        visits++;
    } while(measure && visits<250 &&
        (status==R2_CI_PREPARED_EXT_BUILD_AUDIT || status==R2_CI_PREPARED_EXT_BUILD_STAGE));
    if(trace_path) {
        FILE *trace=fopen(trace_path,"a");
        if(!trace) return 2;
        fprintf(trace,"%d %zu\n",(int)status,reserved);
        if(fclose(trace)) return 2;
        if(sqlite3_trace_v2(p.knowledge,0,NULL,NULL)!=SQLITE_OK) return 2;
    }
    sqlite3_commit_hook(p.work,NULL,NULL);
    if(!r2_ci_prepared_aux_connections(&p)) return 2;
    if(status==R2_CI_PREPARED_EXT_BUILD_OFFER) {
        R2CIExtendedStage stage={0};R2CIExtendedManifestCursor cursor={0};int64_t pos=0;int verified=0;
        if(sqlite3_exec(p.work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return 2;
        int ok=r2_ci_stage_load(p.work,offer.manifest,&stage)==1 && stage.sealed &&
            !memcmp(stage.seal,offer.seal,32) && !r2_ci_stage_extent(p.work,&stage) &&
            !r2_ci_stage_verified_cursor(p.work,&stage,&pos,&cursor,&verified) && verified &&
            pos==stage.position && cursor.roots==53 && cursor.visited==53 &&
            !cursor.disputed && cursor.support==53 && cursor.later_support>0 &&
            r2_ci_extended_manifest_complete(&stage.header,&cursor);
        if(r2_ci_prepared_rollback_owned(p.work) || !ok) return 2;
    } else {
        unsigned char zero[32]={0};
        if(memcmp(offer.manifest,zero,32) || memcmp(offer.seal,zero,32)) return 2;
    }
    char mid[65],seal[65];
    r2_ci_extended_seal_text(offer.manifest,mid);r2_ci_extended_seal_text(offer.seal,seal);
    printf("%d:%s:%s\n",status,mid,seal);
    if(r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
