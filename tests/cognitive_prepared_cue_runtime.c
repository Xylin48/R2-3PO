#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_ci_prepared_cue.h"

typedef struct {R2CIPreparedConnections *p;const char *mode;int yields,invalid,commits,pending,older;int64_t id;} Fixture;
static int deny(void *context) {(void)context;return 1;}
static int deny_second(void *context) {Fixture *f=context;return ++f->commits==2;}
static int yield(void *context)
{
    Fixture *f=context;f->yields++;
    if(!r2_ci_prepared_formation_connections(f->p)) f->invalid=1;
    return !strncmp(f->mode,"yield",5) && f->yields==atoi(f->mode+5);
}
static int allocate(R2CIPreparedSourceWriter *writer,void *context)
{
    Fixture *f=context;R2EvidenceKey key={.owner=R2_EVIDENCE_LIFE_LOG,.id=f->id};int64_t ref=0;
    memset(key.generation.bytes,0x71,16);
    return r2_ci_ref(writer->db,&key,&ref);
}
static int coverage(sqlite3 *db,void *context)
{
    Fixture *f=context;
    return r2_ci_cue_coverage_tx(db,f->id,&f->pending,&f->older);
}
int main(int argc,char **argv)
{
    if(argc!=9) return 2;
    FILE *f=fopen(argv[1],"rb");char buf[1024];if(!f) return 2;
    size_t n=fread(buf,1,sizeof(buf),f);int ok=feof(f) && !ferror(f);
    if(fclose(f) || !ok) return 2;
    R2CIPreparedManifest m={0};if(r2_ci_prepared_manifest_decode(buf,n,&m)) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};size_t quota[]={2,2,2,2,2};unsigned char witness[4][16];memcpy(witness,m.token,sizeof(witness));
    R2CIPreparedConnections p={0};
    if(r2_ci_prepared_connections_open(&p,paths,dir,&m,witness,quota)) return 2;
    Fixture ctx={.p=&p,.mode=argv[7],.id=strtoll(argv[8],NULL,10)};
    R2CIPreparedCueReport report={0};R2CIPreparedGroup group={0};int status=0;
    if(!strcmp(ctx.mode,"select-deny")) sqlite3_commit_hook(p.knowledge,deny,NULL);
    if(!strcmp(ctx.mode,"apply-deny")) sqlite3_commit_hook(p.knowledge,deny_second,&ctx);
    if(!strcmp(ctx.mode,"allocate")) status=r2_ci_prepared_write_source(p.episodic,p.knowledge,&m,allocate,&ctx,&group);
    else if(!strcmp(ctx.mode,"recover")) status=r2_ci_prepared_recover_one(p.episodic,p.knowledge,&m,&group);
    else if(!strcmp(ctx.mode,"coverage")) status=r2_ci_prepared_read_current(p.episodic,p.knowledge,&m,coverage,&ctx);
    else status=r2_ci_prepared_cue_step(&p,yield,&ctx,&report);
    if(ctx.invalid || !r2_ci_prepared_formation_connections(&p)) return 2;
    if(!report.selection_committed && (report.selected.candidate || report.selected.bootstrap || report.selected.visited)) return 2;
    if(!report.application_committed && (report.applied.candidate || report.applied.visited || report.applied.after || report.applied.through)) return 2;
    printf("%d:%d:%d:%" PRId64 ":%d:%zu:%" PRId64 ":%" PRId64 ":%" PRId64 ":%zu:%d:%d\n",status,report.selection_committed,report.application_committed,report.selected.candidate,report.selected.bootstrap,report.selected.visited,report.applied.candidate,report.applied.after,report.applied.through,report.applied.visited,ctx.pending,ctx.older);
    if(r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
