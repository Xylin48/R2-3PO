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
static int count_owner_reads(unsigned event,void *context,void *statement,void *detail)
{
    (void)event;(void)detail;
    const char *sql=sqlite3_sql(statement);
    if(sql && strstr(sql,"SELECT observation,status,generation FROM main.ci_owner_probe"))
        (*(unsigned *)context)++;
    return 0;
}
static inline int reference_review(sqlite3 *db,int64_t candidate,R2CIConceptReview *out,
    R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{
    if(!out) return -1;
    *out=(R2CIConceptReview){0};
    if(!db || candidate<=0 || sqlite3_get_autocommit(db)) return -1;
    R2CIConceptReview v={.candidate=candidate};
    int found=r2_ci_meta_review_using_tx(db,candidate,&v.review,layout,expected);
    if(found!=1) return found;
    R2CIIndexTokens tokens={0};
    if(r2_ci_index_tokens_tx(db,layout,expected,projected,&tokens)) return -1;
    v.target=tokens.target;v.journal=tokens.journal;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    const char domain[]="R2-CI-concept-review-v1";
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,domain,sizeof(domain)-1) &&
        r2_ci_concept_hash_bytes(ctx,v.target.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,v.journal.bytes,16) &&
        r2_ci_digest_u64(ctx,(uint64_t)candidate);
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,"SELECT c.predicate,c.scope,a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id "
        "FROM main.ci_candidate c JOIN main.ci_ref a ON a.id=c.subject JOIN main.ci_ref b ON b.id=c.object WHERE c.id=?1;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    R2EvidenceKey a={0},b={0};
    if(rc==SQLITE_ROW && !r2_ci_relation_key(st,2,&a) && !r2_ci_relation_key(st,5,&b) &&
        sqlite3_column_type(st,0)==SQLITE_TEXT && sqlite3_column_type(st,1)==SQLITE_TEXT &&
        sqlite3_column_bytes(st,0)>0 && sqlite3_column_bytes(st,0)<=1024 &&
        sqlite3_column_bytes(st,1)>0 && sqlite3_column_bytes(st,1)<=2048 &&
        r2_ci_concept_hash_columns(ctx,st,0,2) &&
        r2_ci_concept_hash_source(db,ctx,&a) && r2_ci_concept_hash_source(db,ctx,&b))
        rc=sqlite3_step(st);
    else rc=SQLITE_ERROR;
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;st=NULL;
    rc=ok?sqlite3_prepare_v2(db,"SELECT e.id,e.polarity,e.basis,e.ev_rev,e.root_rev,e.ev_digest,e.root_digest,"
        "a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id "
        "FROM main.ci_candidate_evidence e JOIN main.ci_ref a ON a.id=e.evidence JOIN main.ci_ref b ON b.id=e.root "
        "WHERE e.candidate=?1 AND e.id>?2 AND e.id<=?3 ORDER BY e.id LIMIT 33;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,v.review.evidence.history_before);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,v.review.evidence.history_through);
    size_t n=0;int64_t prev=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t id=sqlite3_column_int64(st,0);
        if(++n>R2_CI_CANDIDATE_LIMIT || sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=prev ||
            r2_ci_relation_key(st,7,&a) || r2_ci_relation_key(st,10,&b) ||
            !r2_ci_concept_hash_columns(ctx,st,0,7) ||
            !r2_ci_concept_hash_source(db,ctx,&a) || !r2_ci_concept_hash_source(db,ctx,&b)) {
            rc=SQLITE_ERROR;break;
        }
        prev=id;
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && n==v.review.evidence.records;
    /* Preserve exact legacy review fingerprints when no formation origin
       exists. A recorded origin adds an explicitly tagged suffix. */
    if(ok) ok=r2_ci_digest_u64(ctx,n);
    if(ok && v.review.origin.state!=R2_CI_ORIGIN_NONE) {
        const R2CIOriginReview *o=&v.review.origin;
        const char tag[]="formation-origin-v1";
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
            r2_ci_concept_hash_bytes(ctx,o->queue.bytes,16) &&
            r2_ci_digest_u64(ctx,(uint64_t)o->offer) && r2_ci_digest_u64(ctx,o->state);
        for(size_t i=0;ok && i<2;i++) ok=r2_ci_digest_u64(ctx,(uint64_t)o->endpoints[i].revision) &&
            r2_ci_concept_hash_bytes(ctx,o->endpoints[i].digest,32) &&
            r2_ci_digest_u64(ctx,o->offset[i]) && r2_ci_digest_u64(ctx,o->length[i]);
    }
    /* The original formation stays in the fingerprint even after an
       explicit reaffirmation. The newest basis has a separate identity. */
    if(ok && v.review.basis.id) {
        const R2CIBasisReview *b=&v.review.basis;
        const char tag[]="proposal-basis-reaffirmation-v1";
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
            r2_ci_digest_u64(ctx,(uint64_t)b->id) &&
            r2_ci_concept_hash_bytes(ctx,b->workspace.bytes,16) &&
            r2_ci_digest_u64(ctx,(uint64_t)b->thread) &&
            r2_ci_digest_u64(ctx,(uint64_t)b->version) &&
            r2_ci_concept_hash_bytes(ctx,b->reviewed,32) &&
            r2_ci_digest_u64(ctx,b->state);
        for(size_t i=0;ok && i<2;i++) ok=r2_ci_digest_u64(ctx,(uint64_t)b->endpoints[i].revision) &&
            r2_ci_concept_hash_bytes(ctx,b->endpoints[i].digest,32) &&
            r2_ci_digest_u64(ctx,b->offset[i]) && r2_ci_digest_u64(ctx,b->length[i]);
    }
    R2CIComparisonCue cues[R2_CI_CUE_WINDOW]={0};
    if(ok) ok=!r2_ci_candidate_cues_tx(db,candidate,cues,&v.comparisons) &&
        !r2_ci_cue_coverage_tx(db,candidate,&v.comparison_pending,&v.comparison_older);
    if(ok && v.comparisons) {
        const char tag[]="comparison-window-v1";
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) && r2_ci_digest_u64(ctx,v.comparisons);
        for(size_t i=0;ok && i<v.comparisons;i++)
            ok=r2_ci_digest_u64(ctx,(uint64_t)cues[i].id) && r2_ci_concept_hash_source(db,ctx,&cues[i].key);
    }
    /* Coverage changes may wake a waiting thought even if the latest
       eight cue identities did not change. No suffix for the complete
       small inventory preserves its original digest encoding. */
    if(ok && (v.comparison_pending || v.comparison_older)) {
        const char tag[]="comparison-coverage-v1";
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
            r2_ci_digest_u64(ctx,(uint64_t)v.comparison_pending) &&
            r2_ci_digest_u64(ctx,(uint64_t)v.comparison_older);
    }
    if(ok && v.review.evidence.historical) {
        const char tag[]="classification-history-v1";
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
            r2_ci_digest_u64(ctx,v.review.evidence.historical);
    }
    if(ok && v.review.evidence.history_before) {
        const char tag[]="bounded-history-window-v1";
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
            r2_ci_digest_u64(ctx,(uint64_t)v.review.evidence.history_before) &&
            r2_ci_digest_u64(ctx,(uint64_t)v.review.evidence.history_through);
    }
    if(ok && v.review.whole_history.complete) {
        const R2CIHistoryReduction *w=&v.review.whole_history;
        const char tag[]="whole-observed-history-v1";
        const int64_t fields[]={w->epoch,w->through,w->visited,w->current,w->stale,w->unavailable,
            w->historical,w->supporting,w->contradicting,w->mixed,w->later_supporting};
        ok=r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1);
        for(size_t i=0;ok && i<sizeof(fields)/sizeof(fields[0]);i++)
            ok=r2_ci_digest_u64(ctx,(uint64_t)fields[i]);
        R2CIHistoryFocus focus={0};
        if(ok) ok=r2_ci_history_focus_read_tx(db,candidate,&focus)==1 &&
            focus.epoch==w->epoch && focus.through==w->through;
        /* No suffix for an empty selection. Old small-history receipts
           and unaffected whole-history receipts retain their encoding. */
        int any=0;
        for(size_t i=0;ok && i<R2_CI_HISTORY_FOCUS_MAX;i++) {
            int n=r2_ci_history_focus_row_tx(db,&focus,i,v.review.evidence.history_before,&v.history_focus[i]);
            ok=n>=0;any|=n==1;
        }
        if(ok && any) {
            const char focus_tag[]="older-classification-focus-v1";
            ok=r2_ci_concept_hash_bytes(ctx,focus_tag,sizeof(focus_tag)-1);
            for(size_t i=0;ok && i<R2_CI_HISTORY_FOCUS_MAX;i++) {
                const R2CIHistoryRow *row=&v.history_focus[i];
                ok=r2_ci_digest_u64(ctx,(uint64_t)row->id);
                if(ok && row->id) {
                    const R2CIRevision *a=&row->lineage.evidence,*b=&row->lineage.root;
                    ok=r2_ci_digest_u64(ctx,(uint64_t)(row->polarity+1)) &&
                        r2_ci_digest_u64(ctx,(uint64_t)row->lineage.basis) &&
                        r2_ci_digest_u64(ctx,(uint64_t)a->revision) &&
                        r2_ci_concept_hash_bytes(ctx,a->digest,32) &&
                        r2_ci_digest_u64(ctx,(uint64_t)b->revision) &&
                        r2_ci_concept_hash_bytes(ctx,b->digest,32) &&
                        r2_ci_concept_hash_source(db,ctx,&a->key) &&
                        r2_ci_concept_hash_source(db,ctx,&b->key);
                }
            }
        }
    }
    /* This tagged suffix appears only for completed extended inventories.
       Old indexes and small review fingerprints remain unchanged.
       Invalidated passes vanish from the receipt; a new completed epoch
       cannot be mistaken for the old full dependency set. */
    if(ok && (v.review.evidence.history_before || v.comparison_older)) {
        int n=r2_ci_inventory_observed_tx(db,candidate,&v.inventory);
        ok=n>=0;
        if(ok && n==1) {
            int native=r2_ci_inventory_native_observed_owned_tx(db,&v.inventory,&v.native_inventory,layout,expected,projected);
            ok=native>=0;
            const char tag[]="full-observed-inventory-v1";
            const R2CIInventoryState *i=&v.inventory;
            ok=ok && r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->boundary.epoch) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->boundary.classification_through) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->boundary.cue_through) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->classified) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->cues) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->sources) &&
                r2_ci_digest_u64(ctx,(uint64_t)i->roots) &&
                r2_ci_concept_hash_bytes(ctx,i->digest,32);
        }
    }
    unsigned int bytes=0;
    if(ok) ok=EVP_DigestFinal_ex(ctx,v.digest,&bytes)==1 && bytes==R2_CI_DIGEST_BYTES;
    EVP_MD_CTX_free(ctx);
    if(!ok) return -1;
    *out=v;return 1;
}
typedef struct {
    R2CIPreparedConnections *p;
    int64_t candidate;
    unsigned reads[2];
} ReviewProbe;

static int match_review(sqlite3 *index,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    ReviewProbe *probe=context;
    R2CIIndexTokens tokens=r2_ci_prepared_concept_tokens(&probe->p->manifest);
    R2CIConceptReview a={0},b={0};
    if(sqlite3_trace_v2(index,SQLITE_TRACE_STMT,count_owner_reads,&probe->reads[0])!=SQLITE_OK) return -1;
    int old=reference_review(index,probe->candidate,&a,r2_ci_prepared_knowledge_read_bound,cut,&tokens);
    if(sqlite3_trace_v2(index,SQLITE_TRACE_STMT,count_owner_reads,&probe->reads[1])!=SQLITE_OK) return -1;
    int new=r2_ci_concept_review_owned_tx(index,probe->candidate,&b,r2_ci_prepared_knowledge_read_bound,cut,&tokens);
    if(sqlite3_trace_v2(index,0,NULL,NULL)!=SQLITE_OK) return -1;
    if(old!=1 || new!=1 || !r2_ci_concept_same(&a,&b) ||
        memcmp(a.digest,b.digest,sizeof(a.digest)) || probe->reads[1]>=probe->reads[0]) return -1;
    return 0;
}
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
    R2CIPreparedConceptStatus select=R2_CI_PREPARED_CONCEPT_ERROR;
    do {
        select=r2_ci_prepared_selection_begin(&p,quota,id,before.version,
            !strcmp(mode,"yield")?deny:NULL,NULL,&sel);
        if(++units>100 || f.reads) return 2;
    } while(select==R2_CI_PREPARED_CONCEPT_RETRY);
    if(!strcmp(mode,"yield")) {
        if(select!=R2_CI_PREPARED_CONCEPT_YIELDED) return 2;
        status=R2_CI_PREPARED_REASON_SAVE_YIELDED;goto done;
    }
    if(select!=R2_CI_PREPARED_CONCEPT_PROGRESS) return 2;
    sel.base.thread_digest[0]^=1;
    if(r2_ci_prepared_selection_check(&p,quota,&sel,0,NULL)!=R2_CI_PREPARED_CONCEPT_RETRY || f.reads)
        return 2;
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
    ReviewProbe probe={.p=&p,.candidate=sel.refresh.sources.candidate};
    if(r2_ci_prepared_read_current_scoped(p.episodic,p.knowledge,&p.manifest,&p.cut_proof,match_review,&probe)) return 2;
    FILE *review_trace=fopen(getenv("R2_REVIEW_PROBE_TRACE"),"a");
    if(!review_trace) return 2;
    int compared=fprintf(review_trace,"%u %u\n",probe.reads[0],probe.reads[1]);
    if(fclose(review_trace) || compared<0) return 2;
    unsigned owner_reads=0;
    if(sqlite3_trace_v2(p.knowledge,SQLITE_TRACE_STMT,count_owner_reads,&owner_reads)!=SQLITE_OK) return 2;
    int ready=r2_ci_prepared_reasoning_input(&p,quota,&sel,reader,&f,NULL,NULL,&input);
    if(sqlite3_trace_v2(p.knowledge,0,NULL,NULL)!=SQLITE_OK || ready!=R2_CI_PREPARED_REASON_INPUT_READY ||
        !input.count || !input.json || input.thread!=id || input.version!=before.version) return 2;
    const char *trace_path=getenv("R2_REFRESH_OWNER_TRACE");
    if(!trace_path) return 2;
    FILE *trace=fopen(trace_path,"a");
    if(!trace) return 2;
    int logged=fprintf(trace,"%lld %zu %u\n",(long long)before.version,input.count,owner_reads);
    if(fclose(trace) || logged<0) return 2;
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
