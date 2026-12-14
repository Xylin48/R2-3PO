#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_cue_repair.h"
typedef struct {R2CIPreparedConnections *p;sqlite3 *native;int reads,yields,invalid,commits;const char *mode;} Fixture;
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) || sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int yield(void *context)
{
    Fixture *f=context;f->yields++;
    if(!r2_ci_prepared_aux_connections(f->p)) f->invalid=1;
    return !strncmp(f->mode,"yield",5) && f->yields==atoi(f->mode+5);
}
static int deny(void *context) {(void)context;return 1;}
int main(int argc,char **argv)
{
    if(argc!=10) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={2,2,2,2,2};unsigned char witness[4][16];memcpy(witness,m.token,sizeof(witness));
    R2CIPreparedConnections p={0};
    if(r2_ci_prepared_connections_open(&p,paths,dir,&m,witness,quota)) return 2;
    sqlite3 *native=NULL;
    if(sqlite3_open_v2(argv[7],&native,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    Fixture ctx={.p=&p,.native=native,.mode=argv[8]};int64_t candidate=strtoll(argv[9],NULL,10);
    R2CIPreparedCueReport report={0};R2CIPreparedCueRepair repair={0};R2CIPreparedGroup group={0};int status=0;
    if(!strcmp(ctx.mode,"source-deny")) sqlite3_commit_hook(p.episodic,deny,NULL);
    if(!strcmp(ctx.mode,"project-deny")) sqlite3_commit_hook(p.knowledge,deny,NULL);
    if(!strcmp(ctx.mode,"recover")) status=r2_ci_prepared_recover_one(p.episodic,p.knowledge,&m,&group);
    else if(!strcmp(ctx.mode,"step")) status=r2_ci_prepared_cue_step_using(&p,reader,&ctx,yield,&ctx,&report,&repair);
    else status=r2_ci_prepared_cue_repair_one(&p,candidate,reader,&ctx,yield,&ctx,&repair);
    if(ctx.invalid || !r2_ci_prepared_aux_connections(&p) || !sqlite3_get_autocommit(native) || sqlite3_next_stmt(native,NULL)) return 2;
    printf("%d:%d:%" PRId64 ":%d:%" PRId64 ":%d:%d:%" PRId64 "\n",status,ctx.reads,repair.event.source.id,repair.resolution,repair.ref,report.selection_committed,report.application_committed,report.selected.candidate);
    if(sqlite3_close(native)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
