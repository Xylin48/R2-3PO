#define _GNU_SOURCE
#include "r2_ci_single_file_operations_experiment.h"
#include "r2_ci_prepared_native_open.h"
#include "r2_ci_prepared_knowledge_delivery.h"
#include "r2_ci_prepared_read.h"
#include <assert.h>
#include <stdio.h>
#include <time.h>
#include <inttypes.h>

/* Diagnostic only. Construct a validation input from the stopped
 * canonical observations, not from new native calls. Compare the original
 * review and completed-sweep validation contract, never save reasoning. */
typedef struct {
    uint64_t calls,vm,elapsed;
    int active;
} Profile;
static Profile profile;
static uint64_t clock_ns(void)
{
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC,&t));
    return (uint64_t)t.tv_sec*UINT64_C(1000000000)+(uint64_t)t.tv_nsec;
}
static int trace(unsigned kind,void *ctx,void *stmt,void *detail)
{
    (void)ctx;
    if(kind==SQLITE_TRACE_PROFILE && profile.active) {
        profile.calls++;
        profile.vm+=(uint64_t)sqlite3_stmt_status(stmt,SQLITE_STMTSTATUS_VM_STEP,1);
        profile.elapsed+=(uint64_t)*(sqlite3_int64 *)detail;
    }
    return 0;
}
static sqlite3 *open_db(const char *p)
{
    sqlite3 *db=NULL;
    assert(sqlite3_open_v2(p,&db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_FULLMUTEX|SQLITE_OPEN_NOFOLLOW,NULL)==SQLITE_OK);
    assert(sqlite3_busy_timeout(db,2000)==SQLITE_OK);
    assert(sqlite3_exec(db,"PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;PRAGMA synchronous=FULL;",NULL,NULL,NULL)==SQLITE_OK);
    return db;
}
static int expected_read(const char *path,R2CISingleFileExpected *e)
{
    unsigned char b[232];
    FILE *f=fopen(path,"rb");
    if(!f) return -1;
    int ok=fread(b,1,sizeof(b),f)==sizeof(b) && fgetc(f)==EOF && !ferror(f) && !memcmp(b,"R2SINGL1",8);
    if(fclose(f) || !ok) return -1;
    *e=(R2CISingleFileExpected){0};
    memcpy(e->source_manifest,b+8,32);memcpy(e->catalog,b+40,32);memcpy(e->source_schema,b+72,96);
    memcpy(e->lineage.workspace.bytes,b+168,16);memcpy(e->lineage.queue.bytes,b+184,16);
    memcpy(e->lineage.target.bytes,b+200,16);memcpy(e->lineage.journal.bytes,b+216,16);
    return 0;
}
static void hex(const unsigned char *b,size_t n)
{for(size_t i=0;i<n;i++) printf("%02x",b[i]);}
static void emit_review(const R2CIConceptReview *r,const R2CIConceptSources *s)
{
    printf("review\t%" PRId64 "\t",r->candidate);hex(r->digest,32);
    printf("\t%d\t%d\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%" PRId64 "\t%" PRId64 "\t%zu\t%zu\n",
        (int)r->review.state,r->review.incomplete,r->review.evidence.records,r->review.evidence.stale,
        r->review.evidence.unavailable,r->review.evidence.supporting,r->review.evidence.contradicting,
        r->review.evidence.mixed,r->review.evidence.historical,r->review.evidence.later_supporting,
        r->review.evidence.history_before,r->review.evidence.history_through,s->count,s->classifications);
    for(size_t i=0;i<s->count;i++) {
        printf("key\t%zu\t%d\t%" PRId64 "\t%u\t",i,(int)s->sources[i].key.owner,s->sources[i].key.id,s->sources[i].roles);
        hex(s->sources[i].key.generation.bytes,16);puts("");
    }
}
typedef struct {
    int64_t candidate;
    int iterations,mode;
    R2CIPreparedManifest manifest;
} Probe;
static int probe_owned(sqlite3 *db,Probe *p,R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *tokens)
{
    R2CIConceptRefresh *r=calloc(1,sizeof(*r));
    assert(r);
    R2CIConceptReview base={0},again={0};
    assert(r2_ci_concept_sources_attention_owned_tx(db,p->candidate,NULL,-1,&r->sources,&base,layout,expected,tokens)==1);
    assert(r->sources.count>0);
    for(size_t i=0;i<r->sources.count;i++) {
        R2CIConceptObservation *o=&r->observations[i];
        const R2EvidenceKey *k=&r->sources.sources[i].key;
        assert(r2_ci_registry_read_tx(db,k->owner,&o->owner)==1);
        o->status=o->owner.status;
        if(o->owner.status==R2_CI_RESOLVED && !memcmp(o->owner.last_generation.bytes,k->generation.bytes,16)) {
            int n=r2_ci_revision_read_tx(db,k,&o->receipt);
            assert(n>=0);
            if(n==1) {o->exact_observation=1;o->status=o->receipt.status;}
        }
        r->next++;
    }
    emit_review(&base,&r->sources);
    R2CIConceptRefreshResult first=r2_ci_concept_refresh_finish_owned_tx(db,r,layout,expected,tokens,&again);
    assert(first==R2_CI_CONCEPT_REFRESH_COMPLETE && r2_ci_concept_same(&base,&again));
    size_t exact=0;
    for(size_t i=0;i<r->next;i++) if(r->observations[i].exact_observation) exact++;
    assert(exact);
    printf("exact\t%zu\n",exact);
    /* Each measured call uses only the original validation routines.
     * Nothing leaves the read transaction as a reusable receipt. */
    for(int mode=0;mode<2;mode++) {
        profile=(Profile){0};
        uint64_t begin=clock_ns();
        profile.active=p->mode;
        for(int i=0;i<p->iterations;i++) {
            if(!mode) {
                assert(r2_ci_concept_review_owned_tx(db,p->candidate,&again,layout,expected,tokens)==1);
                assert(r2_ci_concept_same(&base,&again));
            } else {
                assert(r2_ci_concept_refresh_finish_owned_tx(db,r,layout,expected,tokens,&again)==R2_CI_CONCEPT_REFRESH_COMPLETE);
                assert(r2_ci_concept_same(&base,&again));
            }
        }
        profile.active=0;
        printf("metric\t%d\t%d\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\n",
            mode,p->iterations,clock_ns()-begin,profile.calls,profile.vm,profile.elapsed);
    }
    /* An old sweep must not accept changed owner generation, content
       digest, or future observation. These inputs are private copies. */
    R2CIConceptObservation old=r->observations[0];
    r->observations[0].owner.last_generation.bytes[0]^=1;
    assert(r2_ci_concept_refresh_finish_owned_tx(db,r,layout,expected,tokens,&again)==R2_CI_CONCEPT_REFRESH_RETRY);
    r->observations[0]=old;
    for(size_t i=0;i<r->next;i++) if(r->observations[i].exact_observation) {
        r->observations[i].receipt.digest[0]^=1;
        assert(r2_ci_concept_refresh_finish_owned_tx(db,r,layout,expected,tokens,&again)==R2_CI_CONCEPT_REFRESH_RETRY);
        r->observations[i].receipt.digest[0]^=1;
        r->observations[i].receipt.observation=INT64_MAX;
        assert(r2_ci_concept_refresh_finish_owned_tx(db,r,layout,expected,tokens,&again)==R2_CI_CONCEPT_REFRESH_RETRY);
        break;
    }
    puts("negative\tgeneration,digest,observation");
    free(r);
    return 0;
}
static int projected(sqlite3 *db,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    Probe *p=context;
    R2CIIndexTokens tokens=r2_ci_prepared_knowledge_tokens(&p->manifest);
    return probe_owned(db,p,r2_ci_prepared_knowledge_read_bound,cut,&tokens);
}
int main(int argc,char **argv)
{
    if(argc!=8) return 2;
    const char *layout=argv[1];
    Probe p={.candidate=strtoll(argv[5],NULL,10),.iterations=atoi(argv[6]),.mode=atoi(argv[7])};
    assert(p.candidate>0 && p.iterations>0 && p.iterations<=1000 && (p.mode==0 || p.mode==1));
    sqlite3 *db=open_db(argv[2]);
    if(p.mode) assert(!sqlite3_trace_v2(db,SQLITE_TRACE_PROFILE,trace,NULL));
    if(!strcmp(layout,"four-file")) {
        sqlite3 *source=open_db(argv[3]);
        assert(!r2_ci_prepared_manifest_read_file(argv[4],&p.manifest));
        R2CIPreparedCutProof proof={0};
        assert(r2_ci_prepared_read_classified(source,db,&p.manifest,&proof,projected,&p)==0);
        assert(sqlite3_get_autocommit(source) && !sqlite3_next_stmt(source,NULL) && sqlite3_close(source)==SQLITE_OK);
    } else {
        R2CISingleFileExpected e={0};
        int single=!strcmp(layout,"one-file");
        assert(single || !strcmp(layout,"three-file"));
        if(single) assert(!expected_read(argv[3],&e));
        assert(sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)==SQLITE_OK);
        assert(!probe_owned(db,&p,single?r2_ci_single_file_index_layout:NULL,single?&e:NULL,NULL));
        assert(sqlite3_exec(db,"ROLLBACK;",NULL,NULL,NULL)==SQLITE_OK);
    }
    assert(sqlite3_get_autocommit(db) && !sqlite3_next_stmt(db,NULL) && sqlite3_close(db)==SQLITE_OK);
    return 0;
}
