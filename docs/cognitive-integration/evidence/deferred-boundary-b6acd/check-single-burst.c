#define _POSIX_C_SOURCE 200809L
#include "tests/r2_ci_single_file_scheduler_experiment.h"
#include "r2_evidence_identity_sqlite.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
static int unused_read(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{ (void)ctx;(void)owner;(void)after;(void)through;(void)limit;(void)out;assert(0 && "blocked recent bounds must not read native payload");return -1; }
static int fail_bounds(void *ctx,R2EvidenceBounds *out){ (void)out; ++*(int*)ctx;return -1; }
int main(int argc,char **argv){
 assert(argc==3); unsigned char b[232]; FILE *fp=fopen(argv[2],"rb");assert(fp && fread(b,1,sizeof(b),fp)==sizeof(b) && fgetc(fp)==EOF && !fclose(fp) && !memcmp(b,"R2SINGL1",8));
 R2CISingleFileExpected ex={0};memcpy(ex.source_manifest,b+8,32);memcpy(ex.catalog,b+40,32);memcpy(ex.source_schema,b+72,96);memcpy(ex.lineage.workspace.bytes,b+168,16);memcpy(ex.lineage.queue.bytes,b+184,16);memcpy(ex.lineage.target.bytes,b+200,16);memcpy(ex.lineage.journal.bytes,b+216,16);
 sqlite3 *db=NULL;assert(sqlite3_open_v2(argv[1],&db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_NOFOLLOW,NULL)==SQLITE_OK);assert(sqlite3_exec(db,"PRAGMA foreign_keys=ON;",NULL,NULL,NULL)==SQLITE_OK);
 int64_t thread=0,version=0;assert(!r2_ci_scalar(db,"SELECT id FROM ci_thread;",&thread) && !r2_ci_scalar(db,"SELECT version FROM ci_thread;",&version));
 R2CISingleScheduler *s=calloc(1,sizeof(*s));R2CISingleSelection *v=calloc(1,sizeof(*v));assert(s&&v);R2EvidenceGeneration owner={0};owner.bytes[0]=8;assert(!r2_ci_single_file_scheduler_init(s,db,&ex,&owner));
 R2CIConceptRefreshResult n;unsigned tries=0;do {n=r2_ci_single_file_selection_begin(db,&ex,thread,version,v);assert(++tries<100);}while(n==R2_CI_CONCEPT_REFRESH_RETRY);assert(n==R2_CI_CONCEPT_REFRESH_PROGRESS && r2_ci_concept_source_pending(&v->selection));
 R2CITurnScan durable={0};int manual=0;assert(r2_ci_single_file_feed_snapshot(db,&ex,0,&durable,&manual)==1);assert(!r2_ci_turn_recent_anchor(&s->recent,0,&durable,manual,&s->recent));s->recent_manual=manual;s->host_recent=1;s->recent_due=1;s->next=R2_CI_SINGLE_LANE_ATTENTION;
 s->host_source_due=1;s->host_burst_due=1;R2CISingleSchedulerReport out={0};int calls=0;sqlite3_int64 before=sqlite3_total_changes64(db);
 assert(!r2_ci_single_file_scheduler_step_mode(s,v,unused_read,NULL,fail_bounds,&calls,0,1,NULL,NULL,&out));
 assert(out.lane==R2_CI_SINGLE_LANE_RECENT && out.status==R2_CI_RECURRENT_BLOCKED && calls==1);
 assert(s->host_source_due==1 && s->host_burst_due==0 && s->next==R2_CI_SINGLE_LANE_ATTENTION && r2_ci_concept_source_pending(&v->selection));assert(sqlite3_total_changes64(db)==before && sqlite3_get_autocommit(db));
 printf("blocked recent visit: ordinary=%d burst=%d cursor=%d native_reads=0 changes=0 selected_thread=%lld version=%lld\n",s->host_source_due,s->host_burst_due,s->next,(long long)thread,(long long)version);
 free(v);free(s);assert(sqlite3_close(db)==SQLITE_OK);return 0;
}
