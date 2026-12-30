#define _GNU_SOURCE
#include <assert.h>
#include <inttypes.h>
#include <time.h>
#include "r2_ci_prepared_concept_selection.h"
static void hex(const unsigned char *b,size_t n){for(size_t i=0;i<n;i++)printf("%02x",b[i]);}
int main(int argc,char **argv){
 if(argc!=7)return 2;
 int fd=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);assert(fd>=0&&!flock(fd,LOCK_EX|LOCK_NB));
 const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={16,16,8,8,8};
 R2CIPreparedConnections p={0};R2CIPreparedAuxBinding b={0};assert(!r2_ci_prepared_connections_open_semantic_native(&p,paths,fd,argv[1],quota,&b));
 R2CIThread thread={0};assert(r2_ci_thread_load(p.work,1,&thread)==1);R2CIConceptSelection sel={0};int n=0;
 for(int i=0;i<100;i++){n=r2_ci_prepared_selection_begin(&p,quota,1,thread.version,NULL,NULL,&sel);if(n!=R2_CI_PREPARED_CONCEPT_RETRY)break;}
 assert(n==R2_CI_PREPARED_CONCEPT_PROGRESS&&sel.extended.progress.session.start>0);
 printf("version=%"PRId64" sources=%zu extended=%"PRId64" root=%"PRId64" roles=%u native=%"PRId64" seed=",thread.version,sel.refresh.sources.count,sel.extended.progress.session.start,sel.extended.next.ref,sel.extended.next.roles,sel.extended.next.key.id);hex(sel.extended.progress.session.seed,32);puts("");
 struct timespec a,finish;assert(!clock_gettime(CLOCK_MONOTONIC,&a));
 for(int i=0;i<241;i++)assert(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)==R2_CI_PREPARED_CONCEPT_PROGRESS);
 assert(!clock_gettime(CLOCK_MONOTONIC,&finish));
 printf("checks=241 elapsed_ns=%"PRIu64"\n",(uint64_t)((finish.tv_sec-a.tv_sec)*INT64_C(1000000000)+finish.tv_nsec-a.tv_nsec));
 sel.base.thread_digest[0]^=1;assert(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)==R2_CI_PREPARED_CONCEPT_RETRY);sel.base.thread_digest[0]^=1;
 sel.base.checkpoint.digest[0]^=1;assert(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)==R2_CI_PREPARED_CONCEPT_RETRY);sel.base.checkpoint.digest[0]^=1;
 assert(!r2_ci_prepared_connections_close(&p));close(fd);return 0;
}
