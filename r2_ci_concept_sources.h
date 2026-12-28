#ifndef R2_CI_CONCEPT_SOURCES_H
#define R2_CI_CONCEPT_SOURCES_H
#include "r2_ci_concept_review.h"

/* A selected concept's source inventory includes its endpoints and all
 * classified evidence/canonical roots in its active window, including inactive cache keys.
 * Keep classification lineage separate from source identity. No source
 * payload is copied into the associative index or continuation store. */
#define R2_CI_CONCEPT_SOURCE_MAX (4+2*R2_CI_CANDIDATE_LIMIT+R2_CI_CUE_WINDOW+2*R2_CI_HISTORY_FOCUS_MAX)
enum {R2_CI_CONCEPT_SUBJECT=1u,R2_CI_CONCEPT_OBJECT=2u,
    R2_CI_CONCEPT_EVIDENCE=4u,R2_CI_CONCEPT_ROOT=8u,R2_CI_CONCEPT_COMPARISON=16u,
    R2_CI_CONCEPT_OLDER_EVIDENCE=32u,R2_CI_CONCEPT_OLDER_ROOT=64u,R2_CI_CONCEPT_ROTATING_COMPARISON=128u,R2_CI_CONCEPT_EXTENDED_ROOT=256u};
typedef struct {
    R2EvidenceKey key;
    unsigned roles;
} R2CIConceptSource;
typedef struct {
    int64_t id,ev_revision,root_revision;
    size_t evidence,root;
    int polarity,basis;
    unsigned char ev_digest[R2_CI_DIGEST_BYTES],root_digest[R2_CI_DIGEST_BYTES];
} R2CIConceptClassification;
typedef struct {
    R2EvidenceGeneration target,journal;
    int64_t candidate;
    char predicate[1025],scope[2049];
    size_t count,classifications;
    int64_t history_before,history_through;
    int comparison_pending,comparison_older,comparison_requested;
    int64_t comparison_after;
    R2CIComparisonCue comparison_selected;
    int64_t focus_ids[R2_CI_HISTORY_FOCUS_MAX];
    int64_t rotation_after[R2_CI_HISTORY_FOCUS_MAX],rotation_roots[R2_CI_HISTORY_FOCUS_MAX];
    int64_t rotation_epoch,rotation_through;
    int rotation_requested;
    R2CIHistoryRow focus_rows[R2_CI_HISTORY_FOCUS_MAX];
    R2CIConceptSource sources[R2_CI_CONCEPT_SOURCE_MAX];
    R2CIConceptClassification classification[R2_CI_CANDIDATE_LIMIT];
} R2CIConceptSources;
static inline int r2_ci_concept_source_add(R2CIConceptSources *s,const R2EvidenceKey *key,
    unsigned role,size_t *position)
{
    if(!r2_evidence_key_valid(key)) return -1;
    for(size_t i=0;i<s->count;i++) if(r2_evidence_key_equal(&s->sources[i].key,key)) {
        s->sources[i].roles|=role;*position=i;return 0;
    }
    if(s->count>=R2_CI_CONCEPT_SOURCE_MAX) return -1;
    *position=s->count;s->sources[s->count++]=(R2CIConceptSource){.key=*key,.roles=role};return 0;
}
static inline int r2_ci_concept_text(sqlite3_stmt *st,int col,char *out,size_t cap)
{
    if(sqlite3_column_type(st,col)!=SQLITE_TEXT) return -1;
    const unsigned char *p=sqlite3_column_text(st,col);int n=sqlite3_column_bytes(st,col);
    if(!p || n<=0 || (size_t)n>=cap || memchr(p,0,(size_t)n)) return -1;
    memcpy(out,p,(size_t)n);out[n]=0;return 0;
}
/* Internal query after authenticating the review in this same snapshot. */
static inline int r2_ci_concept_sources_from_review_tx(sqlite3 *db,int64_t candidate,
    const int64_t *after,int64_t comparison_after,const R2CIConceptReview *authenticated,
    R2CIConceptSources *out)
{
    if(!db || !out || !authenticated || authenticated->candidate!=candidate ||
        sqlite3_get_autocommit(db)) return -1;
    *out=(R2CIConceptSources){0};
    R2CIConceptReview v=*authenticated;
    R2CIConceptSources s={.candidate=candidate,.target=v.target,.journal=v.journal,
        .history_before=v.review.evidence.history_before,.history_through=v.review.evidence.history_through,
        .comparison_pending=v.comparison_pending,.comparison_older=v.comparison_older};
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,
        "SELECT c.predicate,c.scope,a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id "
        "FROM main.ci_candidate c JOIN main.ci_ref a ON a.id=c.subject JOIN main.ci_ref b ON b.id=c.object WHERE c.id=?1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    R2EvidenceKey a={0},b={0};size_t pos=0;
    if(rc==SQLITE_ROW && !r2_ci_concept_text(st,0,s.predicate,sizeof(s.predicate)) &&
        !r2_ci_concept_text(st,1,s.scope,sizeof(s.scope)) &&
        !r2_ci_relation_key(st,2,&a) && !r2_ci_relation_key(st,5,&b) &&
        !r2_ci_concept_source_add(&s,&a,R2_CI_CONCEPT_SUBJECT,&pos) &&
        !r2_ci_concept_source_add(&s,&b,R2_CI_CONCEPT_OBJECT,&pos)) rc=sqlite3_step(st);
    else rc=SQLITE_ERROR;
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;st=NULL;
    rc=ok?sqlite3_prepare_v2(db,"SELECT e.id,e.polarity,e.basis,e.ev_rev,e.root_rev,e.ev_digest,e.root_digest,"
        "a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id "
        "FROM main.ci_candidate_evidence e JOIN main.ci_ref a ON a.id=e.evidence JOIN main.ci_ref b ON b.id=e.root "
        "WHERE e.candidate=?1 AND e.id>?2 AND e.id<=?3 ORDER BY e.id LIMIT 33;",-1,&st,NULL):SQLITE_ERROR;
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,s.history_before);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,s.history_through);
    int64_t prev=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(s.classifications>=R2_CI_CANDIDATE_LIMIT) {rc=SQLITE_ERROR;break;}
        R2CIConceptClassification *c=&s.classification[s.classifications];
        sqlite3_int64 polarity=sqlite3_column_int64(st,1),basis=sqlite3_column_int64(st,2);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || sqlite3_column_type(st,1)!=SQLITE_INTEGER ||
            sqlite3_column_type(st,2)!=SQLITE_INTEGER || sqlite3_column_type(st,3)!=SQLITE_INTEGER ||
            sqlite3_column_type(st,4)!=SQLITE_INTEGER || (polarity!=1 && polarity!=-1) ||
            (basis!=R2_CI_LINEAGE_DIRECT && basis!=R2_CI_LINEAGE_JOURNAL)) {rc=SQLITE_ERROR;break;}
        c->id=sqlite3_column_int64(st,0);c->polarity=(int)polarity;c->basis=(int)basis;
        c->ev_revision=sqlite3_column_int64(st,3);c->root_revision=sqlite3_column_int64(st,4);
        const void *ad=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==32?sqlite3_column_blob(st,5):NULL;
        const void *bd=sqlite3_column_type(st,6)==SQLITE_BLOB && sqlite3_column_bytes(st,6)==32?sqlite3_column_blob(st,6):NULL;
        if(!ad || !bd || c->id<=prev || c->ev_revision<=0 || c->root_revision<=0 ||
            (c->polarity!=1 && c->polarity!=-1) || (c->basis!=1 && c->basis!=2) ||
            r2_ci_relation_key(st,7,&a) || r2_ci_relation_key(st,10,&b) ||
            r2_ci_concept_source_add(&s,&a,R2_CI_CONCEPT_EVIDENCE,&c->evidence) ||
            r2_ci_concept_source_add(&s,&b,R2_CI_CONCEPT_ROOT,&c->root)) {rc=SQLITE_ERROR;break;}
        memcpy(c->ev_digest,ad,32);memcpy(c->root_digest,bd,32);
        prev=c->id;s.classifications++;
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && s.classifications==v.review.evidence.records;
    if(!ok) return -1;
    R2CIComparisonCue cues[R2_CI_CUE_WINDOW]={0};size_t nc=0;
    if(r2_ci_candidate_cues_tx(db,candidate,cues,&nc) || nc!=v.comparisons) return -1;
    for(size_t i=0;i<nc;i++)
        if(r2_ci_concept_source_add(&s,&cues[i].key,R2_CI_CONCEPT_COMPARISON,&pos)) return -1;
    if(comparison_after>=0) {
        s.comparison_requested=1;s.comparison_after=comparison_after;
        int n=r2_ci_candidate_cue_seek_tx(db,candidate,comparison_after,&s.comparison_selected);
        if(n<0 || (n==0 && nc)) return -1;
        if(n && r2_ci_concept_source_add(&s,&s.comparison_selected.key,
            R2_CI_CONCEPT_COMPARISON|R2_CI_CONCEPT_ROTATING_COMPARISON,&pos)) return -1;
    }
    /* The global review digest remains canonical and independent of
       the thread's bounded attention choice. Pin the scoped rows separately. */
    if(after) {
        s.rotation_requested=1;
        for(size_t i=0;i<R2_CI_HISTORY_FOCUS_MAX;i++) {
            if(after[i]<0) return -1;
            s.rotation_after[i]=after[i];
        }
        const R2CIHistoryReduction *w=&v.review.whole_history;
        if(w->complete) {
            int ready=r2_ci_history_rotation_match_tx(db,candidate,w->epoch,w->through,w->root,w->row,w->visited,w->complete);
            if(ready<0) return -1;
            if(ready) {s.rotation_epoch=w->epoch;s.rotation_through=w->through;}
        }
    }
    for(size_t i=0;i<R2_CI_HISTORY_FOCUS_MAX;i++) {
        if(s.rotation_epoch) {
            int n=r2_ci_history_reduce_rotation_tx(db,candidate,i,s.rotation_after[i],&s.rotation_roots[i],&s.focus_rows[i]);
            if(n<0 || (!n && v.history_focus[i].id)) return -1;
        } else s.focus_rows[i]=v.history_focus[i];
        const R2CIHistoryRow *row=&s.focus_rows[i];
        if(!row->id) continue;
        s.focus_ids[i]=row->id;
        if(r2_ci_concept_source_add(&s,&row->lineage.evidence.key,R2_CI_CONCEPT_OLDER_EVIDENCE,&pos) ||
            r2_ci_concept_source_add(&s,&row->lineage.root.key,R2_CI_CONCEPT_OLDER_ROOT,&pos)) return -1;
    }
    *out=s;return 1;
}
/* Read canonical inputs in the same index snapshot as their review. */
static inline int r2_ci_concept_sources_attention_owned_tx(sqlite3 *db,int64_t candidate,
    const int64_t *after,int64_t comparison_after,R2CIConceptSources *out,R2CIConceptReview *review,
    R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected)
{
    if(!out || !review) return -1;
    *out=(R2CIConceptSources){0};*review=(R2CIConceptReview){0};
    R2CIConceptReview v={0};
    int found=r2_ci_concept_review_owned_tx(db,candidate,&v,layout,expected,projected);
    if(found!=1) return found;
    found=r2_ci_concept_sources_from_review_tx(db,candidate,after,comparison_after,&v,out);
    if(found==1) *review=v;
    return found;
}
/* The original single-index and single-file callers retain their
 * existing token resolution. Prepared consumers supply bound tokens
 * from the independently verified current role pair. */
static inline int r2_ci_concept_sources_attention_using_tx(sqlite3 *db,int64_t candidate,
    const int64_t *after,int64_t comparison_after,R2CIConceptSources *out,R2CIConceptReview *review,
    R2CIIndexBinding layout,const void *expected)
{return r2_ci_concept_sources_attention_owned_tx(db,candidate,after,comparison_after,out,review,layout,expected,NULL);}

static inline int r2_ci_concept_sources_attention_tx(sqlite3 *db,int64_t candidate,
    const int64_t *after,int64_t comparison_after,R2CIConceptSources *out,R2CIConceptReview *review)
{return r2_ci_concept_sources_attention_using_tx(db,candidate,after,comparison_after,out,review,NULL,NULL);}

static inline int r2_ci_concept_sources_scoped_tx(sqlite3 *db,int64_t candidate,const int64_t *after,
    R2CIConceptSources *out,R2CIConceptReview *review)
{
    return r2_ci_concept_sources_attention_tx(db,candidate,after,-1,out,review);
}
static inline int r2_ci_concept_sources_tx(sqlite3 *db,int64_t candidate,R2CIConceptSources *out,
    R2CIConceptReview *review)
{
    return r2_ci_concept_sources_scoped_tx(db,candidate,NULL,out,review);
}
static inline int r2_ci_concept_sources_attention(sqlite3 *db,int64_t candidate,const int64_t *after,
    int64_t comparison_after,R2CIConceptSources *out,R2CIConceptReview *review)
{
    if(!out || !review) return -1;
    *out=(R2CIConceptSources){0};*review=(R2CIConceptReview){0};
    if(!db || candidate<=0 || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIConceptSources s={0};R2CIConceptReview v={0};
    int rc=r2_ci_concept_sources_attention_tx(db,candidate,after,comparison_after,&s,&v);
    if(r2_ci_finish(db,rc>=0)) return -1;
    if(rc==1) {*out=s;*review=v;}
    return rc;
}
static inline int r2_ci_concept_sources_scoped(sqlite3 *db,int64_t candidate,const int64_t *after,
    R2CIConceptSources *out,R2CIConceptReview *review)
{
    return r2_ci_concept_sources_attention(db,candidate,after,-1,out,review);
}
static inline int r2_ci_concept_sources(sqlite3 *db,int64_t candidate,R2CIConceptSources *out,
    R2CIConceptReview *review)
{
    return r2_ci_concept_sources_scoped(db,candidate,NULL,out,review);
}
/* Compare immutable classification identity and content, not changing
 * observation counters. A new classification invalidates this inventory. */
static inline int r2_ci_concept_sources_same(const R2CIConceptSources *a,const R2CIConceptSources *b)
{
    if(!a || !b || a->candidate<=0 || a->candidate!=b->candidate ||
        a->count!=b->count || a->count>R2_CI_CONCEPT_SOURCE_MAX ||
        a->classifications!=b->classifications || a->classifications>R2_CI_CANDIDATE_LIMIT ||
        a->history_before!=b->history_before || a->history_through!=b->history_through ||
        a->comparison_pending!=b->comparison_pending || a->comparison_older!=b->comparison_older ||
        a->comparison_requested!=b->comparison_requested || a->comparison_after!=b->comparison_after ||
        a->comparison_selected.id!=b->comparison_selected.id ||
        (a->comparison_selected.id && !r2_evidence_key_equal(&a->comparison_selected.key,&b->comparison_selected.key)) ||
        memcmp(a->focus_ids,b->focus_ids,sizeof(a->focus_ids)) ||
        a->rotation_requested!=b->rotation_requested || a->rotation_epoch!=b->rotation_epoch ||
        a->rotation_through!=b->rotation_through ||
        memcmp(a->rotation_after,b->rotation_after,sizeof(a->rotation_after)) ||
        memcmp(a->rotation_roots,b->rotation_roots,sizeof(a->rotation_roots)) ||
        memcmp(a->target.bytes,b->target.bytes,16) || memcmp(a->journal.bytes,b->journal.bytes,16) ||
        strcmp(a->predicate,b->predicate) || strcmp(a->scope,b->scope)) return 0;
    for(size_t i=0;i<R2_CI_HISTORY_FOCUS_MAX;i++) {
        const R2CIHistoryRow *x=&a->focus_rows[i],*y=&b->focus_rows[i];
        if(x->id!=y->id || x->polarity!=y->polarity || x->lineage.basis!=y->lineage.basis ||
            (x->id && (!r2_ci_revision_matches(&x->lineage.evidence,&y->lineage.evidence) ||
                !r2_ci_revision_matches(&x->lineage.root,&y->lineage.root)))) return 0;
    }
    for(size_t i=0;i<a->count;i++) if(a->sources[i].roles!=b->sources[i].roles ||
        !r2_evidence_key_equal(&a->sources[i].key,&b->sources[i].key)) return 0;
    for(size_t i=0;i<a->classifications;i++) {
        const R2CIConceptClassification *x=&a->classification[i],*y=&b->classification[i];
        if(x->id!=y->id || x->ev_revision!=y->ev_revision || x->root_revision!=y->root_revision ||
            x->evidence!=y->evidence || x->root!=y->root || x->polarity!=y->polarity || x->basis!=y->basis ||
            memcmp(x->ev_digest,y->ev_digest,32) || memcmp(x->root_digest,y->root_digest,32)) return 0;
    }
    return 1;
}
#endif
