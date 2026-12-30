#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <stdint.h>
#include <inttypes.h>
#include <assert.h>
static uint64_t ns(void){struct timespec t;assert(!clock_gettime(CLOCK_MONOTONIC,&t));return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;}
static uint64_t elapsed[8];
#include "r2_ci_prepared_concept_selection.h"
int main(int argc,char **argv){
 if(argc!=7)return 2;
 int fd=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);if(fd<0 || flock(fd,LOCK_EX|LOCK_NB))return 3;
 const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={16,16,8,8,8};
 R2CIPreparedConnections p={0}; R2CIPreparedAuxBinding b={0};
 if(r2_ci_prepared_connections_open_semantic_native(&p,paths,fd,argv[1],quota,&b)){fprintf(stderr,"open failed\n");return 4;}
 R2CIThread thread={0};assert(r2_ci_thread_load(p.work,1,&thread)==1);R2CIConceptSelection sel={0};int r=0;
 for(int i=0;i<100;i++){r=r2_ci_prepared_selection_begin(&p,quota,1,thread.version,NULL,NULL,&sel);if(r!=R2_CI_PREPARED_CONCEPT_RETRY)break;}
 fprintf(stderr,"begin=%d version=%"PRId64" sources=%zu extended=%"PRId64"\n",r,thread.version,sel.refresh.sources.count,sel.extended.progress.session.start);
 if(r!=R2_CI_PREPARED_CONCEPT_PROGRESS)return 5;
 for(int arm=0;arm<8;arm++){memset(elapsed,0,sizeof elapsed);uint64_t t=ns();for(int i=0;i<241;i++){assert(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)==R2_CI_PREPARED_CONCEPT_PROGRESS);}printf("%d,%"PRIu64,arm,ns()-t);for(int i=0;i<8;i++)printf(",%"PRIu64,elapsed[i]);puts("");fflush(stdout);}
 sel.base.thread_digest[0]^=1;assert(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)==R2_CI_PREPARED_CONCEPT_RETRY);sel.base.thread_digest[0]^=1;
 sel.base.checkpoint.digest[0]^=1;assert(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)==R2_CI_PREPARED_CONCEPT_RETRY);sel.base.checkpoint.digest[0]^=1;
 assert(r2_ci_prepared_connections_close(&p)==0);close(fd);return 0;
}
