#define _GNU_SOURCE
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_scheduler.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>
typedef struct { R2CIPreparedConnections *p; sqlite3 *native; unsigned reads,begin,write; const char *work; int inject; int64_t thread,version; } Probe;
static int read_native(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out){
 Probe *v=ctx;v->reads++;assert(r2_ci_prepared_aux_connections(v->p) && sqlite3_get_autocommit(v->native));
 if(v->inject && v->reads==2){
  assert(sqlite3_get_autocommit(v->p->work) && sqlite3_get_autocommit(v->p->knowledge) && sqlite3_get_autocommit(v->p->episodic));
  sqlite3 *w=NULL; sqlite3_stmt *q=NULL;assert(sqlite3_open_v2(v->work,&w,SQLITE_OPEN_READWRITE,NULL)==SQLITE_OK);
  assert(sqlite3_prepare_v2(w,"UPDATE ci_thread SET note=note||' [fixture fork]' WHERE id=? AND version=?",-1,&q,NULL)==SQLITE_OK);
  assert(sqlite3_bind_int64(q,1,v->thread)==SQLITE_OK && sqlite3_bind_int64(q,2,v->version)==SQLITE_OK && sqlite3_step(q)==SQLITE_DONE && sqlite3_changes(w)==1 && sqlite3_finalize(q)==SQLITE_OK && sqlite3_close(w)==SQLITE_OK);
 }
 return r2_evidence_read_scoped_detail_sqlite(v->native,owner,after,through,limit,1,out);
}
static int trace(unsigned kind,void *ctx,void *stmt,void *detail){(void)detail;Probe *v=ctx;if(kind==SQLITE_TRACE_STMT){const char *q=sqlite3_sql(stmt);if(q && !sqlite3_stricmp(q,"BEGIN;")) v->begin++;if(q && !sqlite3_stricmp(q,"BEGIN IMMEDIATE;")) v->write++;}return 0;}
static void reset(Probe *f){f->reads=f->begin=f->write=0;assert(sqlite3_trace_v2(f->p->knowledge,SQLITE_TRACE_STMT,trace,f)==SQLITE_OK);}
static void result(Probe *f,const char *name,R2CIPreparedConceptStatus n){assert(sqlite3_trace_v2(f->p->knowledge,0,NULL,NULL)==SQLITE_OK);printf("%s status=%d native_reads=%u knowledge_read_begin=%u knowledge_write_begin=%u\n",name,n,f->reads,f->begin,f->write);fflush(stdout);}
int main(int argc,char **argv){
 assert(argc==15);int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);assert(dir>=0 && !flock(dir,LOCK_EX|LOCK_NB));const char *paths[]={argv[3],argv[4],argv[5],argv[6]};int64_t thread=strtoll(argv[8],NULL,10),version=strtoll(argv[9],NULL,10);size_t quota[5]={0};for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[10+i],NULL,10);
 R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};assert(!r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding));Probe f={.p=&p,.work=argv[3],.thread=thread,.version=version};assert(sqlite3_open_v2(argv[7],&f.native,SQLITE_OPEN_READONLY,NULL)==SQLITE_OK);R2CIConceptSelection *s=calloc(1,sizeof(*s));assert(s);unsigned tries=0;R2CIPreparedConceptStatus n;
 do{n=r2_ci_prepared_selection_begin(&p,quota,thread,version,NULL,NULL,s);assert(++tries<100);}while(n==R2_CI_PREPARED_CONCEPT_RETRY);assert(n==R2_CI_PREPARED_CONCEPT_PROGRESS);
 do{n=r2_ci_prepared_selection_step(&p,quota,s,read_native,&f,1,NULL,NULL);assert(++tries<R2_CI_CONCEPT_SOURCE_MAX+100);}while(n==R2_CI_PREPARED_CONCEPT_PROGRESS);assert(n==R2_CI_PREPARED_CONCEPT_COMPLETE && s->result==R2_CI_CONCEPT_REFRESH_COMPLETE);
 size_t pos=s->refresh.sources.count;for(size_t i=0;i<pos;i++){const R2CIConceptObservation *o=&s->refresh.observations[i];if(o->exact_observation && o->status==R2_CI_RESOLVED && s->refresh.sources.sources[i].key.owner==R2_EVIDENCE_LIFE_LOG){pos=i;break;}}assert(pos<s->refresh.sources.count);R2EvidenceKey key=s->refresh.sources.sources[pos].key;
 R2EvidenceScopedPage page={0};
 reset(&f);n=r2_ci_prepared_selection_payload(&p,quota,s,pos,read_native,&f,&page);result(&f,"normal",n);assert(n==R2_CI_PREPARED_CONCEPT_COMPLETE && page.page.count==1);unsigned char digest[32];assert(!r2_ci_digest_record(&key,page.page.records,digest) && !memcmp(digest,s->refresh.observations[pos].receipt.digest,32));r2_evidence_scoped_release(&page);
 reset(&f);f.inject=1;n=r2_ci_prepared_selection_payload(&p,quota,s,pos,read_native,&f,&page);result(&f,"same-version-fork-during-native-read",n);assert(n==R2_CI_PREPARED_CONCEPT_RETRY && f.reads==2 && !page.page.records && !page.page.count);
 assert(sqlite3_get_autocommit(p.work) && sqlite3_get_autocommit(p.knowledge) && sqlite3_get_autocommit(p.episodic));
 int64_t actual=0;assert(!r2_ci_scalar(p.work,"SELECT version FROM ci_thread;",&actual) && actual==version);r2_evidence_scoped_release(&page);
 free(s);assert(sqlite3_close(f.native)==SQLITE_OK && !r2_ci_prepared_connections_close(&p) && !close(dir));return 0;
}
