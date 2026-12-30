#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <inttypes.h>
#include <assert.h>
#include "r2_ci_registry.h"
#define COUNT 241
#define REPS 16
static uint64_t ns(void){struct timespec t;assert(!clock_gettime(CLOCK_MONOTONIC,&t));return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;}
static int trace(unsigned m,void *context,void *statement,void *unused){(void)unused;if(m==SQLITE_TRACE_STMT){const char *s=sqlite3_sql(statement);if(s && !strncmp(s,"SELECT observation,revision,status,known,format,digest FROM main.ci_source_revision",strlen("SELECT observation,revision,status,known,format,digest FROM main.ci_source_revision"))) (*(int*)context)++;}return 0;}
static void exec(sqlite3 *db,const char *s){char *e=NULL;int rc=sqlite3_exec(db,s,NULL,NULL,&e);if(rc){fprintf(stderr,"%s: %s\n",s,e?e:"?");exit(2);}sqlite3_free(e);}
int main(int argc,char **argv){
 assert(argc==3);FILE *f=fopen(argv[2],"r");assert(f);R2EvidenceKey keys[COUNT]={0};
 for(int i=0;i<COUNT;i++){char hex[33];int owner;long long id;assert(fscanf(f,"%32s %d %lld",hex,&owner,&id)==3);keys[i].owner=owner;keys[i].id=id;for(int n=0;n<16;n++){unsigned x;assert(sscanf(hex+2*n,"%2x",&x)==1);keys[i].generation.bytes[n]=(unsigned char)x;}assert(r2_evidence_key_valid(&keys[i]));}fclose(f);
 sqlite3 *db=NULL;assert(sqlite3_open_v2(argv[1],&db,SQLITE_OPEN_READWRITE,NULL)==SQLITE_OK);exec(db,"PRAGMA foreign_keys=ON;");
 for(int arm=0;arm<REPS;arm++){
   int reuse=(arm%4==1 || arm%4==2),reads=0;uint64_t dep_ns=0,full_ns=0;
   exec(db,"BEGIN IMMEDIATE;");exec(db,"INSERT INTO main.r2_ci_projection_open_group_v1(id,first) SELECT 1,max(sequence)+1 FROM main.r2_ci_projection_event_v1;");
   for(int i=0;i<COUNT;i++){
     uint64_t started=ns();R2CIRegistryOwner owner={0},written={0};R2CIRevision prior={0},receipt={0};
     assert(r2_ci_registry_read_tx(db,keys[i].owner,&owner)==1);owner.observation++;assert(!r2_ci_registry_store_tx(db,&owner,&written));
     assert(r2_ci_revision_read_tx(db,&keys[i],&prior)==1);assert(prior.status==R2_CI_RESOLVED);prior.observation++;assert(!r2_ci_revision_store_tx(db,&prior,&receipt));
     assert(sqlite3_txn_state(db,"main")==SQLITE_TXN_WRITE);
     sqlite3_trace_v2(db,SQLITE_TRACE_STMT,trace,&reads);
     uint64_t t=ns();R2CIResolution r=reuse?r2_ci_registry_dependency_read_tx(db,&receipt,NULL,&receipt):r2_ci_registry_dependency_tx(db,&receipt);dep_ns+=ns()-t;
     sqlite3_trace_v2(db,0,NULL,NULL);assert(r==R2_CI_RESOLVED);full_ns+=ns()-started;
   }
   exec(db,"ROLLBACK;");printf("%d,%d,%d,%" PRIu64 ",%" PRIu64 "\n",arm,reuse,reads,dep_ns,full_ns);
 }
 /* Verify fresh owner still rejects generation change and unavailable state.
  * This disposable mutation is rolled back; no claim of cross-write revision borrowing. */
 exec(db,"BEGIN IMMEDIATE;");exec(db,"INSERT INTO main.r2_ci_projection_open_group_v1(id,first) SELECT 1,max(sequence)+1 FROM main.r2_ci_projection_event_v1;");R2CIRevision r={0};assert(r2_ci_revision_read_tx(db,&keys[0],&r)==1);
 exec(db,"UPDATE ci_owner_probe SET status=5 WHERE owner=2;");assert(r2_ci_registry_dependency_tx(db,&r)==R2_CI_UNAVAILABLE);assert(r2_ci_registry_dependency_read_tx(db,&r,NULL,&r)==R2_CI_UNAVAILABLE);
 exec(db,"UPDATE ci_owner_probe SET status=1,generation=X'11111111111111111111111111111111' WHERE owner=2;");assert(r2_ci_registry_dependency_tx(db,&r)==R2_CI_GENERATION_CHANGED);assert(r2_ci_registry_dependency_read_tx(db,&r,NULL,&r)==R2_CI_GENERATION_CHANGED);exec(db,"ROLLBACK;");
 assert(sqlite3_close(db)==SQLITE_OK);return 0;
}
