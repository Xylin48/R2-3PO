#define _GNU_SOURCE
#include <stdlib.h>
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_formation_lane.h"
#include "r2_ci_formation_model.h"
#include "r2_ci_test_rollback.h"

typedef struct {R2CIPreparedConnections *p;sqlite3 *native;int reads,yields,invalid;const char *mode;int64_t unavailable;} Fixture;
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_formation_connections(f->p) || !sqlite3_get_autocommit(f->p->work) ||
        !sqlite3_get_autocommit(f->native)) {f->invalid=1;return -1;}
    if(f->unavailable && through==f->unavailable) {*out=(R2EvidenceScopedPage){0};return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
static int yield(void *context)
{
    Fixture *f=context;f->yields++;
    if(!r2_ci_prepared_formation_connections(f->p) || !sqlite3_get_autocommit(f->native)) f->invalid=1;
    return !strncmp(f->mode,"yield",5) && f->yields==atoi(f->mode+5);
}
static int deny(void *context) {(void)context;return 1;}
static R2CIFormationProbeResult capacity_probe(const R2CIFormationOffer *offer,
    R2CISourceReader read,void *source,int (*should_yield)(void *),void *yield_ctx,void *budget)
{return r2_ci_formation_probe_context(offer,read,source,should_yield,yield_ctx,*(size_t *)budget);}
int main(int argc,char **argv)
{
    if(argc!=12) return 2;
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
    Fixture ctx={.p=&p,.native=native,.mode=argv[8],.unavailable=strtoll(argv[11],NULL,10)};
    R2CIPreparedFormationCursor cursor={strtoll(argv[9],NULL,10),strtoll(argv[10],NULL,10)};
    R2CIPreparedFormationLaneReport report={0};R2CIFormationInput in={0};int status=0;
    if(!strcmp(ctx.mode,"queue-deny")) sqlite3_commit_hook(p.queue,deny,NULL);
    if(!strcmp(ctx.mode,"project-deny")) sqlite3_commit_hook(p.knowledge,deny,NULL);
    if(!strcmp(ctx.mode,"source-deny")) sqlite3_commit_hook(p.episodic,deny,NULL);
    if(!strncmp(ctx.mode,"terminal",8)) {
        R2CIFormationOffer offer={0};
        if(r2_ci_prepared_formation_offer_read(&p,cursor.after,&offer)!=1) return 2;
        offer.state=R2_CI_FORM_PENDING;offer.candidate=0;
        if(!strcmp(ctx.mode,"terminal-wrong")) offer.generation.bytes[0]^=1;
        if(!strcmp(ctx.mode,"terminal-deny")) sqlite3_commit_hook(p.queue,deny,NULL);
        R2CIFormationState requested=!strcmp(ctx.mode,"terminal-defer")?R2_CI_FORM_DEFERRED:R2_CI_FORM_OBSOLETE;
        if(!strcmp(ctx.mode,"terminal-stale-witness")) {
            R2CIPreparedFormationWitness witness={0};
            R2CIFormationInput unused={0};
            if(r2_ci_prepared_formation_prepare_observed(p.episodic,p.knowledge,&p.manifest,&offer,
                reader,&ctx,NULL,NULL,&unused,&witness)!=R2_CI_FORMATION_STALE || !witness.valid ||
                witness.observed.resolution!=R2_CI_MISSING || !witness.observed.has_revision) return 2;
            R2CIPreparedEvidence newer={0};R2EvidenceScopedPage page={0};
            R2CIPreparedEvidenceStatus observed=r2_ci_prepared_evidence_observe(p.episodic,p.knowledge,&p.manifest,
                &witness.key,reader,&ctx,1,&newer,&page);
            r2_evidence_scoped_release(&page);
            if(observed!=R2_CI_PREPARED_EVIDENCE_RECORDED || newer.resolution!=R2_CI_MISSING ||
                !newer.has_revision || newer.revision.observation<=witness.observed.revision.observation) return 2;
            status=r2_ci_prepared_formation_terminal_observed(&p,&offer,requested,&witness,&report.disposition,&report.replayed);
        } else status=r2_ci_prepared_formation_terminal(&p,&offer,requested,&report.disposition,&report.replayed);
    } else if(!strcmp(ctx.mode,"recover-select") || !strcmp(ctx.mode,"recover-read")) {
        R2CIPreparedFormationCursor saved=cursor;
        R2CITestRollbackFault fault={0};
        if(r2_ci_test_rollback_install(p.queue,&fault,!strcmp(ctx.mode,"recover-select")?1:2)) return 2;
        status=r2_ci_prepared_formation_next_mode(&p,&cursor,reader,&ctx,NULL,NULL,&in,&report);
        if(r2_ci_test_rollback_release(p.queue,&fault) || status!=R2_CI_PREPARED_LANE_RECOVERY_REQUIRED ||
            cursor.after!=saved.after || cursor.through!=saved.through || ctx.reads || in.offer.id) return 2;
    } else if(!strncmp(ctx.mode,"capacity-",9)) {
        char *end=NULL;
        unsigned long long parsed=strtoull(ctx.mode+9,&end,10);
        if(end==ctx.mode+9 || *end || parsed>2U*R2_CI_FORMATION_JSON_UPPER) return 2;
        size_t budget=(size_t)parsed;
        status=r2_ci_prepared_formation_next_probed(&p,&cursor,reader,&ctx,yield,&ctx,
            capacity_probe,&budget,&in,&report);
    } else status=r2_ci_prepared_formation_next_mode(&p,&cursor,reader,&ctx,yield,&ctx,&in,&report);
    if(ctx.invalid || !r2_ci_prepared_formation_connections(&p) || !sqlite3_get_autocommit(native) || sqlite3_next_stmt(native,NULL)) return 2;
    if(in.offer.id && (status!=R2_CI_PREPARED_LANE_INPUT || in.offer.id!=report.selected || !r2_ci_formation_input_valid(&in))) return 2;
    if(!in.offer.id && (in.lengths[0] || in.lengths[1] || in.receipts[0].observation || in.receipts[1].observation)) return 2;
    if(report.disposition!=R2_CI_FORM_DECIDED && (report.replayed.candidate || report.replayed.receipts[0].observation || report.replayed.receipts[1].observation)) return 2;
    printf("%d:%" PRId64 ":%" PRId64 ":%" PRId64 ":%d:%d:%d:%d:%" PRId64 ":%" PRId64 "\n",status,cursor.after,cursor.through,report.selected,report.visit,report.disposition,report.delivery,ctx.reads,in.offer.id,report.replayed.candidate);
    if(sqlite3_close(native)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
