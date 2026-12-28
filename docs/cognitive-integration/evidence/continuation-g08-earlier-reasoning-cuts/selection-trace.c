#define _GNU_SOURCE
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_prepared_reasoning_save.h"
#include <stdlib.h>

/* Original initial 53-root saved concept. No pre-seeded assessment,
 * synthesis, audit, stage, or decision. Fixture chooses explicit
 * responses; actual prepared input/JSON/parser and original append
 * own every semantic transition. This is not a model-quality test. */
typedef struct {
    R2CIPreparedConnections *p;
    sqlite3 *native;
    int reads,invalid;
} Fixture;
static int reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    Fixture *f=context;f->reads++;
    if(!r2_ci_prepared_aux_connections(f->p) || !sqlite3_get_autocommit(f->native) ||
        sqlite3_next_stmt(f->native,NULL)) {f->invalid=1;return -1;}
    return r2_evidence_read_scoped_detail_sqlite(f->native,owner,after,through,limit,1,out);
}
typedef struct {
    R2CIPreparedConnections *p;
    R2CIPreparedKnowledgeReadCut observed;
    unsigned calls;
} ReadCutTest;
static int exercise_read_cut(sqlite3 *index,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    ReadCutTest *test=context;
    if(index!=test->p->knowledge || cut->manifest!=&test->p->manifest ||
        !r2_ci_prepared_knowledge_read_bound(index,cut) ||
        r2_ci_prepared_knowledge_read_bound(test->p->episodic,cut) ||
        r2_ci_prepared_knowledge_read_bound(test->p->work,cut)) return -1;
    R2CIPreparedKnowledgeReadCut wrong=*cut;wrong.knowledge_changes++;
    if(r2_ci_prepared_knowledge_read_bound(index,&wrong)) return -1;
    test->observed=*cut;test->calls++;
    return 0;
}
static int deny(void *context) {(void)context;return 1;}
static int edit_native(sqlite3 *db,int64_t id)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"UPDATE r2_log_pending_conversations SET user_text='corrected fixture report' WHERE event_id=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1?0:-1;
}
static int reservation_trace(unsigned kind,void *context,void *stmt,void *detail)
{
    (void)kind;(void)detail;
    const char *sql=sqlite3_sql(stmt);
    if(sql && !strncmp(sql,"BEGIN IMMEDIATE",15)) (*(unsigned *)context)++;
    return 0;
}

int main(int argc,char **argv)
{
    if(argc!=15) return 2;
    int dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0 || flock(dir,LOCK_EX|LOCK_NB)) return 2;
    const char *paths[]={argv[3],argv[4],argv[5],argv[6]};
    const char *mode=argv[8];int64_t id=strtoll(argv[9],NULL,10);
    size_t quota[5]={0};
    for(size_t i=0;i<5;i++) quota[i]=(size_t)strtoul(argv[10+i],NULL,10);
    R2CIPreparedConnections p={0};R2CIPreparedAuxBinding binding={0};
    if(r2_ci_prepared_connections_open_semantic_native(&p,paths,dir,argv[1],quota,&binding)) return 2;
    sqlite3 *native=NULL;
    if(sqlite3_open_v2(argv[7],&native,!strcmp(mode,"stale")?SQLITE_OPEN_READWRITE:SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK) return 2;
    Fixture f={.p=&p,.native=native};
    ReadCutTest check={.p=&p};
    if(r2_ci_prepared_read_current_scoped(p.episodic,p.knowledge,&p.manifest,&p.cut_proof,
            exercise_read_cut,&check) || check.calls!=1 ||
        r2_ci_prepared_knowledge_read_bound(p.knowledge,&check.observed) ||
        !r2_ci_prepared_aux_connections(&p)) return 2;
    R2CIPreparedManifest wrong=p.manifest;wrong.catalog[R2_CI_PREPARED_KNOWLEDGE][0]^=1;
    if(r2_ci_prepared_read_current_scoped(p.episodic,p.knowledge,&wrong,NULL,
            exercise_read_cut,&check)!=-1 || check.calls!=1 ||
        !r2_ci_prepared_aux_connections(&p)) return 2;
    R2CIThread before={0},saved={0},after={0};
    if(r2_ci_thread_load(p.work,id,&before)!=1) return 2;
    const char *trace_path=getenv("R2_PREFLIGHT_TRACE");
    if(trace_path) {
        unsigned attempts=0;
        if(sqlite3_trace_v2(p.episodic,SQLITE_TRACE_STMT,reservation_trace,&attempts)!=SQLITE_OK) return 2;
        R2CIConceptContinuation current={0},stale_version={0};
        R2CIPreparedReasonInputStatus ready=r2_ci_prepared_reasoning_preflight(&p,quota,id,before.version,&current);
        R2CIPreparedReasonInputStatus stale=r2_ci_prepared_reasoning_preflight(&p,quota,id,before.version+1,&stale_version);
        if(sqlite3_trace_v2(p.episodic,0,NULL,NULL)!=SQLITE_OK || !r2_ci_prepared_aux_connections(&p) ||
            ready!=R2_CI_PREPARED_REASON_INPUT_READY || current.thread.version!=before.version ||
            stale!=R2_CI_PREPARED_REASON_INPUT_RETRY || stale_version.thread.id || f.reads) return 2;
        FILE *trace=fopen(trace_path,"a");
        if(!trace) return 2;
        fprintf(trace,"%d %d %u\n",(int)ready,(int)stale,attempts);
        if(fclose(trace)) return 2;
    }
    R2CIConceptSelection sel={0};
    R2CIReasoningInput input={0};
    int status=0,phase=0,units=0;
    int64_t root=0;
    R2CIExtendedOffer offer={0};
    if(!strcmp(mode,"build")) {
        R2CIPreparedExtendedBuildStatus b=R2_CI_PREPARED_EXT_BUILD_ERROR;
        do {
            b=r2_ci_prepared_extended_build_step(&p,quota,id,before.version,NULL,NULL,&offer);
            if(++units>250) return 2;
        } while(b==R2_CI_PREPARED_EXT_BUILD_AUDIT || b==R2_CI_PREPARED_EXT_BUILD_STAGE);
        if(b!=R2_CI_PREPARED_EXT_BUILD_OFFER || f.reads) return 2;
        status=b;phase=4;
        goto done;
    }
    if(strcmp(mode,"normal") && strcmp(mode,"preview") && strcmp(mode,"deny") &&
        strcmp(mode,"yield") && strcmp(mode,"stale") && strcmp(mode,"bad-quote")) return 2;
    unsigned selection_reservations=0;
    const char *selection_trace=getenv("R2_SELECTION_TRACE");
    if(selection_trace && sqlite3_trace_v2(p.episodic,SQLITE_TRACE_STMT,reservation_trace,&selection_reservations)!=SQLITE_OK) return 2;
    R2CIPreparedConceptStatus select=R2_CI_PREPARED_CONCEPT_ERROR;
    do {
        select=r2_ci_prepared_selection_begin(&p,quota,id,before.version,
            !strcmp(mode,"yield")?deny:NULL,NULL,&sel);
        if(++units>100 || f.reads) return 2;
    } while(select==R2_CI_PREPARED_CONCEPT_RETRY);
    if(selection_trace) {
        FILE *trace=fopen(selection_trace,"a");
        if(!trace) return 2;
        fprintf(trace,"begin %d %d %u\n",(int)select,units,selection_reservations);
        if(fclose(trace)) return 2;
        selection_reservations=0;
    }
    if(!strcmp(mode,"yield")) {
        if(select!=R2_CI_PREPARED_CONCEPT_YIELDED) return 2;
        status=R2_CI_PREPARED_REASON_SAVE_YIELDED;goto done;
    }
    if(select!=R2_CI_PREPARED_CONCEPT_PROGRESS) return 2;
    sel.base.thread_digest[0]^=1;
    if(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)!=R2_CI_PREPARED_CONCEPT_RETRY || f.reads)
        return 2;
    if(selection_trace) {
        FILE *trace=fopen(selection_trace,"a");
        if(!trace) return 2;
        fprintf(trace,"stale %d 1 %u\n",(int)R2_CI_PREPARED_CONCEPT_RETRY,selection_reservations);
        if(fclose(trace) || sqlite3_trace_v2(p.episodic,0,NULL,NULL)!=SQLITE_OK) return 2;
    }
    sel.base.thread_digest[0]^=1;
    sel.base.checkpoint.digest[0]^=1;
    if(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)!=R2_CI_PREPARED_CONCEPT_RETRY || f.reads)
        return 2;
    sel.base.checkpoint.digest[0]^=1;
    do {
        int prior=f.reads;
        select=r2_ci_prepared_selection_step(&p,quota,&sel,reader,&f,0,NULL,NULL);
        if(f.reads-prior>2 || ++units>R2_CI_CONCEPT_SOURCE_MAX+100) return 2;
    } while(select==R2_CI_PREPARED_CONCEPT_PROGRESS);
    if(select!=R2_CI_PREPARED_CONCEPT_COMPLETE || sel.result!=R2_CI_CONCEPT_REFRESH_COMPLETE) return 2;
    if(r2_ci_prepared_reasoning_input(&p,quota,&sel,reader,&f,NULL,NULL,&input)!=R2_CI_PREPARED_REASON_INPUT_READY ||
        !input.count || !input.json || input.thread!=id || input.version!=before.version) return 2;
    char response[512];
    if(input.extended_slot) {
        if(input.extended_slot!=1 || input.extended.next.ref<=0 ||
            !r2_evidence_key_equal(&input.extended.next.key,&input.items[0].receipt.key)) return 2;
        root=input.extended.next.key.id;phase=1;
        if(snprintf(response,sizeof(response),
            "{\"wait\":false,\"note\":\"Read this root.\",\"classification\":null,\"extended_review\":"
            "{\"slot\":1,\"kind\":\"support\",\"note\":\"The original reported preference supports this scope.\"}}")<=0) return 2;
    } else if(input.extended_synthesis_available) {
        if(!input.extended_synthesis.count || input.extended.next.ref) return 2;
        phase=2;
        if(snprintf(response,sizeof(response),
            "{\"wait\":false,\"note\":\"Integrate this page.\",\"classification\":null,\"extended_synthesis\":"
            "{\"note\":\"A revisable scoped pattern across the supplied preferences.\"}}")<=0) return 2;
    } else if(input.extended_adopt_allowed) {
        if(input.extended_synthesis.last.through!=53 || input.extended_synthesis.count) return 2;
        offer=input.extended_offer;phase=3;
        char seal[65];r2_ci_extended_seal_text(offer.seal,seal);
        if(!strstr(input.json,seal) || snprintf(response,sizeof(response),
            "{\"wait\":true,\"note\":\"Accept the scoped pattern as revisable.\",\"classification\":null,"
            "\"knowledge\":{\"kind\":\"adopt_extended\",\"seal\":\"%s\"}}",seal)<=0) return 2;
    } else return 2;
    if(!strcmp(mode,"preview")) {
        status=0;goto done;
    }
    if(!strcmp(mode,"bad-quote"))
        strcpy(response,"{\"wait\":false,\"note\":\"Wrong quote.\",\"classification\":{\"slot\":1,\"polarity\":1,\"quote\":\"absent fixture wording\"}}");
    if(!strcmp(mode,"stale") && edit_native(native,input.items[0].receipt.key.id)) return 2;
    if(!strcmp(mode,"deny")) sqlite3_commit_hook(p.work,deny,NULL);
    struct json_object *obj=json_tokener_parse(response);
    if(!obj) return 2;
    int prior_reads=f.reads;
    input.base.thread_digest[0]^=1;
    if(r2_ci_prepared_reasoning_accept(&p,quota,&sel,&input,obj,reader,&f,NULL,NULL,&saved)!=
        R2_CI_PREPARED_REASON_SAVE_RETRY || saved.id || f.reads!=prior_reads) return 2;
    input.base.thread_digest[0]^=1;
    status=r2_ci_prepared_reasoning_accept(&p,quota,&sel,&input,obj,reader,&f,NULL,NULL,&saved);
    json_object_put(obj);sqlite3_commit_hook(p.work,NULL,NULL);
    if(!strcmp(mode,"normal") && (status!=R2_CI_PREPARED_REASON_SAVE_COMMITTED || saved.version!=before.version+1))
        return 2;
    if((!strcmp(mode,"deny") || !strcmp(mode,"bad-quote")) &&
        (status!=R2_CI_PREPARED_REASON_SAVE_ERROR || saved.id)) return 2;
    if(!strcmp(mode,"stale") && (status!=R2_CI_PREPARED_REASON_SAVE_RETRY || saved.id)) return 2;
done:
    if(r2_ci_thread_load(p.work,id,&after)!=1 || f.invalid || !r2_ci_prepared_aux_connections(&p) ||
        !sqlite3_get_autocommit(native) || sqlite3_next_stmt(native,NULL)) return 2;
    if(!strcmp(mode,"normal")) {
        if(!r2_ci_thread_equal(&saved,&after)) return 2;
    } else if(!r2_ci_thread_equal(&before,&after)) return 2;
    char manifest[65],seal[65];
    r2_ci_extended_seal_text(offer.manifest,manifest);r2_ci_extended_seal_text(offer.seal,seal);
    printf("%d:%d:%" PRId64 ":%" PRId64 ":%d:%s:%s\n",status,phase,after.version,root,f.reads,manifest,seal);
    r2_ci_reasoning_input_release(&input);
    if(sqlite3_close(native)!=SQLITE_OK || r2_ci_prepared_connections_close(&p) || close(dir)) return 2;
    return 0;
}
