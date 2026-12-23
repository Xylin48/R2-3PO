#define _GNU_SOURCE
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_scheduler.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>
typedef struct { R2CIPreparedConnections *p; sqlite3 *native; unsigned reads,begin,write; uint64_t statements,vm; } Probe;
static int read_native(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out){ Probe *v=ctx;v->reads++;assert(r2_ci_prepared_aux_connections(v->p) && sqlite3_get_autocommit(v->native));return r2_evidence_read_scoped_detail_sqlite(v->native,owner,after,through,limit,1,out); }
static int trace(unsigned kind,void *ctx,void *stmt,void *detail){(void)detail;Probe *v=ctx;if(kind==SQLITE_TRACE_PROFILE){v->statements++;v->vm+=(unsigned)sqlite3_stmt_status(stmt,SQLITE_STMTSTATUS_VM_STEP,1);}if(kind==SQLITE_TRACE_STMT){const char *q=sqlite3_sql(stmt);if(q && !sqlite3_stricmp(q,"BEGIN;")) v->begin++;if(q && !sqlite3_stricmp(q,"BEGIN IMMEDIATE;")) v->write++;}return 0;}
static void reset(Probe *f){f->reads=f->begin=f->write=0;f->statements=f->vm=0;assert(sqlite3_trace_v2(f->p->knowledge,SQLITE_TRACE_STMT|SQLITE_TRACE_PROFILE,trace,f)==SQLITE_OK && sqlite3_trace_v2(f->p->work,SQLITE_TRACE_PROFILE,trace,f)==SQLITE_OK);}
static void result(Probe *f,const char *name,int n){assert(sqlite3_trace_v2(f->p->knowledge,0,NULL,NULL)==SQLITE_OK && sqlite3_trace_v2(f->p->work,0,NULL,NULL)==SQLITE_OK);printf("%s status=%d native_reads=%u knowledge_read_begin=%u knowledge_write_begin=%u statements=%" PRIu64 " vm_steps=%" PRIu64 "\n",name,n,f->reads,f->begin,f->write,f->statements,f->vm);fflush(stdout);}
int main(int argc,char **argv){
 assert(argc==15);int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);assert(dir>=0 && !flock(dir,LOCK_EX|LOCK_NB));const char *paths[]={argv[3],argv[4],argv[5],argv[6]};int64_t thread=strtoll(argv[8],NULL,10),version=strtoll(argv[9],NULL,10);size_t quota[5]={0};for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[10+i],NULL,10);
 R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};assert(!r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding));Probe f={.p=&p};assert(sqlite3_open_v2(argv[7],&f.native,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);R2CIConceptSelection *s=calloc(1,sizeof(*s));assert(s);unsigned tries=0;R2CIPreparedConceptStatus n;
 do{n=r2_ci_prepared_selection_begin(&p,quota,thread,version,NULL,NULL,s);assert(++tries<100);}while(n==R2_CI_PREPARED_CONCEPT_RETRY);assert(n==R2_CI_PREPARED_CONCEPT_PROGRESS);
 do{n=r2_ci_prepared_selection_step(&p,quota,s,read_native,&f,1,NULL,NULL);assert(++tries<R2_CI_CONCEPT_SOURCE_MAX+100);}while(n==R2_CI_PREPARED_CONCEPT_PROGRESS);assert(n==R2_CI_PREPARED_CONCEPT_COMPLETE && s->result==R2_CI_CONCEPT_REFRESH_COMPLETE);
 R2CIReasoningInput input={0};
 reset(&f);R2CIPreparedReasonInputStatus rc=r2_ci_prepared_reasoning_input(&p,quota,s,read_native,&f,NULL,NULL,&input);result(&f,"input",rc);assert(rc==R2_CI_PREPARED_REASON_INPUT_READY && input.json && input.count);
 assert(input.extended.progress.session.total==53 && input.extended.progress.done==53 && input.extended_synthesis.last.through==36 && input.extended_synthesis.count==2);
 /* Same fixed scripted choice used by the original host review fixture.
  * This is a focused real owner save, not a new original matrix trial. */
 struct json_object *answer=json_tokener_parse("{\"wait\":false,\"note\":\"Integrate this page.\",\"classification\":null,\"extended_synthesis\":{\"note\":\"A revisable scoped pattern across the supplied preferences.\"}}");assert(answer);
 R2CIThread saved={0};reset(&f);R2CIPreparedReasonSaveStatus saved_rc=r2_ci_prepared_reasoning_accept(&p,quota,s,&input,answer,read_native,&f,NULL,NULL,&saved);result(&f,"save",saved_rc);
 assert(saved_rc==R2_CI_PREPARED_REASON_SAVE_COMMITTED && saved.id==thread && saved.version==version+1);
 int64_t through=0,pages=0,decisions=0;assert(!r2_ci_scalar(p.work,"SELECT max(through_count) FROM ci_extended_synthesis;",&through) && through==38 && !r2_ci_scalar(p.work,"SELECT count(*) FROM ci_extended_synthesis;",&pages) && pages==19 && !r2_ci_scalar(p.work,"SELECT count(*) FROM ci_extended_decision_v1;",&decisions) && !decisions);
 printf("saved thread=%" PRId64 " version=%" PRId64 " integrated=%" PRId64 " pages=%" PRId64 " decisions=%" PRId64 "\n",saved.id,saved.version,through,pages,decisions);
 sqlite3_int64 before=sqlite3_total_changes64(p.work);reset(&f);saved_rc=r2_ci_prepared_reasoning_accept(&p,quota,s,&input,answer,read_native,&f,NULL,NULL,&saved);result(&f,"replay",saved_rc);assert(saved_rc==R2_CI_PREPARED_REASON_SAVE_RETRY && !saved.id && !f.reads && sqlite3_total_changes64(p.work)==before);
 json_object_put(answer);r2_ci_reasoning_input_release(&input);assert(r2_ci_prepared_aux_connections(&p));
 free(s);assert(sqlite3_close(f.native)==SQLITE_OK && !r2_ci_prepared_connections_close(&p) && !close(dir));return 0;
}
