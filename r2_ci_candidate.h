#ifndef R2_CI_CANDIDATE_H
#define R2_CI_CANDIDATE_H

#include "r2_ci_relation_sqlite.h"
#include "r2_ci_registry.h"

#define R2_CI_CANDIDATE_LIMIT 32 /* active review window, not storage capacity */

typedef enum {R2_CI_LINEAGE_DIRECT=1,R2_CI_LINEAGE_JOURNAL=2} R2CILineageBasis;
typedef struct {
    R2CIRevision evidence,root;
    R2CILineageBasis basis;
} R2CILineage;

/* One proven lineage rule: the conversation journal indexes the same
 * native Life Log turn. Different roots are distinct recorded turns,
 * NOT proof of statistically independent observations or factual truth.
 * No diary/visual/reflection equivalence is inferred. */
static inline int r2_ci_turn_lineage(sqlite3 *db,const R2EvidenceKey *key,
    R2CISourceReader read,void *ctx,R2CILineage *out)
{
    if (!out) return -1;
    *out=(R2CILineage){0};
    if (!r2_evidence_key_valid(key) || !read ||
        (key->owner!=R2_EVIDENCE_LIFE_LOG && key->owner!=R2_EVIDENCE_SENSORY_INDEX)) return -1;
    R2CILineage v={0};R2EvidenceScopedPage p={0};
    int rc=r2_ci_revision_refresh(db,key,read,ctx,&v.evidence,&p);
    if (rc) return rc==1?1:-1;
    int ok=v.evidence.status==R2_CI_RESOLVED && (key->owner==R2_EVIDENCE_LIFE_LOG?
        r2_ci_turn_valid(p.page.records):r2_ci_field_text(&p.page.records->fields[R2_EVIDENCE_SENSORY_KIND],"conversation"));
    r2_evidence_scoped_release(&p);
    if (!ok) return 1;
    if (key->owner==R2_EVIDENCE_LIFE_LOG) {v.root=v.evidence;v.basis=R2_CI_LINEAGE_DIRECT;}
    else {
        R2EvidenceKey root={key->generation,R2_EVIDENCE_LIFE_LOG,key->id};
        rc=r2_ci_revision_refresh(db,&root,read,ctx,&v.root,&p);
        if (rc) return rc==1?1:-1;
        ok=v.root.status==R2_CI_RESOLVED && r2_ci_turn_valid(p.page.records);
        r2_evidence_scoped_release(&p);
        if (!ok) return 1;
        v.basis=R2_CI_LINEAGE_JOURNAL;
    }
    *out=v;return 0;
}

/* Caller-proposed scoped hypotheses, not authoritative domain beliefs.
 * Existing source refs identify endpoints and provenance; no payload copy.
 * Predicate/scope are proposal text, never parsed as instructions. */
static inline int r2_ci_candidate_init(sqlite3 *db)
{
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_candidate(id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "subject INTEGER NOT NULL REFERENCES ci_ref(id),object INTEGER NOT NULL REFERENCES ci_ref(id),"
        "predicate TEXT NOT NULL CHECK(length(predicate) BETWEEN 1 AND 256),"
        "scope TEXT NOT NULL CHECK(length(scope) BETWEEN 1 AND 512),UNIQUE(subject,object,predicate,scope));"
        "CREATE TABLE IF NOT EXISTS main.ci_candidate_evidence(id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "candidate INTEGER NOT NULL REFERENCES ci_candidate(id),evidence INTEGER NOT NULL REFERENCES ci_ref(id),"
        "root INTEGER NOT NULL REFERENCES ci_ref(id),ev_rev INTEGER NOT NULL CHECK(ev_rev>0),"
        "root_rev INTEGER NOT NULL CHECK(root_rev>0),ev_digest BLOB NOT NULL CHECK(typeof(ev_digest)='blob' AND length(ev_digest)=32),"
        "root_digest BLOB NOT NULL CHECK(typeof(root_digest)='blob' AND length(root_digest)=32),"
        "polarity INTEGER NOT NULL CHECK(polarity IN(-1,1)),basis INTEGER NOT NULL CHECK(basis IN(1,2)),"
        "UNIQUE(candidate,evidence,ev_rev,root_rev,ev_digest,root_digest,polarity));"
        "CREATE INDEX IF NOT EXISTS main.ci_candidate_subject ON ci_candidate(subject,id);"
        "CREATE INDEX IF NOT EXISTS main.ci_candidate_object ON ci_candidate(object,id);"
        "CREATE INDEX IF NOT EXISTS main.ci_candidate_evidence_cue ON ci_candidate_evidence(evidence,candidate);"
        "CREATE INDEX IF NOT EXISTS main.ci_candidate_root_cue ON ci_candidate_evidence(root,candidate);"
        "CREATE INDEX IF NOT EXISTS main.ci_candidate_history ON ci_candidate_evidence(candidate,id);",NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if (ok) ok=sqlite3_prepare_v2(db,"SELECT c.id,c.subject,c.object,c.predicate,c.scope,e.evidence,e.root,e.ev_rev,e.root_rev,e.ev_digest,e.root_digest,e.polarity,e.basis FROM main.ci_candidate c JOIN main.ci_candidate_evidence e ON e.candidate=c.id LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if (sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(db,ok);
}

/* Transaction-owned proposal insertion. A caller performing inference
 * must first resolve its exact native input receipts. No transaction
 * crosses an owner callback. Preserve the original idempotent identity. */
static inline int r2_ci_candidate_create_owned_tx(sqlite3 *db,R2CIIndexBinding layout,const void *expected,
    const R2EvidenceKey *subject,const R2EvidenceKey *object,const char *predicate,const char *scope,
    int projected,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if(!db || sqlite3_get_autocommit(db) || (projected && !layout) || (layout?(!layout(db,expected) || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE):!r2_ci_schema_ready(db)) ||
        !r2_evidence_key_valid(subject) || !r2_evidence_key_valid(object) ||
        subject->owner!=R2_EVIDENCE_LIFE_LOG || object->owner!=R2_EVIDENCE_LIFE_LOG ||
        !predicate || !scope || !*predicate || !*scope || strlen(predicate)>256 || strlen(scope)>512) return -1;
    int64_t a=0,b=0,id=0;
    int ok=projected?
        (r2_ci_ref_read_tx(db,subject,&a)==1 && r2_ci_ref_read_tx(db,object,&b)==1):
        (r2_ci_ref(db,subject,&a)==0 && r2_ci_ref(db,object,&b)==0);
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,"INSERT INTO main.ci_candidate(subject,object,predicate,scope) SELECT ?1,?2,?3,?4 WHERE NOT EXISTS(SELECT 1 FROM main.ci_candidate WHERE subject=?1 AND object=?2 AND predicate=?3 AND scope=?4);",-1,&st,NULL):SQLITE_ERROR;
    for(int pass=0;pass<2;pass++) {
        if (pass) rc=ok?sqlite3_prepare_v2(db,"SELECT id FROM main.ci_candidate WHERE subject=?1 AND object=?2 AND predicate=?3 AND scope=?4;",-1,&st,NULL):SQLITE_ERROR;
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,a);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,b);
        if (rc==SQLITE_OK) rc=sqlite3_bind_text(st,3,predicate,-1,SQLITE_TRANSIENT);
        if (rc==SQLITE_OK) rc=sqlite3_bind_text(st,4,scope,-1,SQLITE_TRANSIENT);
        if (rc==SQLITE_OK) rc=sqlite3_step(st);
        if (pass && rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {id=sqlite3_column_int64(st,0);rc=sqlite3_step(st);}
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;st=NULL;
    }
    if(!ok || id<=0 || (layout && !layout(db,expected))) return -1;
    *out=id;return 0;
}

static inline int r2_ci_candidate_create_using_tx(sqlite3 *db,R2CIIndexBinding layout,const void *expected,
    const R2EvidenceKey *subject,const R2EvidenceKey *object,const char *predicate,const char *scope,int64_t *out)
{
    return r2_ci_candidate_create_owned_tx(db,layout,expected,subject,object,predicate,scope,0,out);
}

/* Split callers supply a binding at the current projection cut and
 * resolve every key on the authoritative role before entering here. */
static inline int r2_ci_candidate_create_projected_tx(sqlite3 *db,R2CIIndexBinding layout,const void *expected,
    const R2EvidenceKey *subject,const R2EvidenceKey *object,const char *predicate,const char *scope,int64_t *out)
{
    return r2_ci_candidate_create_owned_tx(db,layout,expected,subject,object,predicate,scope,1,out);
}

static inline int r2_ci_candidate_create_tx(sqlite3 *db,const R2EvidenceKey *subject,const R2EvidenceKey *object,
    const char *predicate,const char *scope,int64_t *out)
{return r2_ci_candidate_create_using_tx(db,NULL,NULL,subject,object,predicate,scope,out);}

static inline int r2_ci_candidate_create(sqlite3 *db,const R2EvidenceKey *subject,const R2EvidenceKey *object,
    const char *predicate,const char *scope,R2CISourceReader read,void *ctx,int64_t *out)
{
    if(!out) return -1;
    *out=0;
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) || !read ||
        !r2_evidence_key_valid(subject) || !r2_evidence_key_valid(object) || subject->owner!=R2_EVIDENCE_LIFE_LOG || object->owner!=R2_EVIDENCE_LIFE_LOG ||
        !predicate || !scope || !*predicate || !*scope || strlen(predicate)>256 || strlen(scope)>512) return -1;
    R2EvidenceScopedPage p={0};
    int ok=r2_ci_resolve_key(read,ctx,subject,&p)==R2_CI_RESOLVED;
    r2_evidence_scoped_release(&p);
    if(!ok) return -1;
    ok=r2_ci_resolve_key(read,ctx,object,&p)==R2_CI_RESOLVED;
    r2_evidence_scoped_release(&p);
    if(!ok || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t id=0;
    if(r2_ci_finish(db,!r2_ci_candidate_create_tx(db,subject,object,predicate,scope,&id))) return -1;
    *out=id;return 0;
}

static inline int r2_ci_candidate_receipt_current_tx(sqlite3 *db,const R2CIRevision *r)
{
    R2CIRevision now={0};int rc=r2_ci_revision_read_tx(db,&r->key,&now);
    return rc<0?-1:rc==1 && r2_ci_revision_matches(r,&now);
}

/* Transaction-owned classification insertion. The caller must establish
 * native lineage before entering the transaction, and roll back on any
 * nonzero result. Never resolve a different current revision in place of
 * the one actually classified by a reasoning operation. */
static inline int r2_ci_candidate_add_lineage_using_tx(sqlite3 *db,R2CIIndexBinding projection,
    const void *expected,int64_t candidate,const R2CILineage *lineage,int polarity)
{
    if(!db || sqlite3_get_autocommit(db) || candidate<=0 || !lineage ||
        (polarity!=1 && polarity!=-1)) return -1;
    if(projection && (sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE || !projection(db,expected))) return -1;
    R2CILineage v=*lineage;
    if(!r2_evidence_key_valid(&v.evidence.key) || !r2_evidence_key_valid(&v.root.key) ||
        v.root.key.owner!=R2_EVIDENCE_LIFE_LOG || v.evidence.key.id!=v.root.key.id ||
        memcmp(v.evidence.key.generation.bytes,v.root.key.generation.bytes,16) ||
        !((v.basis==R2_CI_LINEAGE_DIRECT && v.evidence.key.owner==R2_EVIDENCE_LIFE_LOG &&
           r2_ci_revision_matches(&v.evidence,&v.root)) ||
          (v.basis==R2_CI_LINEAGE_JOURNAL && v.evidence.key.owner==R2_EVIDENCE_SENSORY_INDEX)))
        return -1;
    int64_t a=0,b=0;
    int ok=1;
    if(projection) {
        if(r2_ci_registry_dependency_tx(db,&v.evidence)!=R2_CI_RESOLVED ||
           r2_ci_registry_dependency_tx(db,&v.root)!=R2_CI_RESOLVED) return 1;
        int ev=r2_ci_ref_read_tx(db,&v.evidence.key,&a),root=r2_ci_ref_read_tx(db,&v.root.key,&b);
        if(ev!=1 || root!=1) return ev<0 || root<0?-1:1;
    } else {
        int ev=r2_ci_candidate_receipt_current_tx(db,&v.evidence),root=r2_ci_candidate_receipt_current_tx(db,&v.root);
        if(ev!=1 || root!=1) return ev<0 || root<0?-1:1;
        ok=r2_ci_ref(db,&v.evidence.key,&a)==0 && r2_ci_ref(db,&v.root.key,&b)==0;
    }
    sqlite3_stmt *st=NULL;
    int rc=ok?sqlite3_prepare_v2(db,"SELECT EXISTS(SELECT 1 FROM main.ci_candidate WHERE id=?1),"
        "0,"
        "EXISTS(SELECT 1 FROM main.ci_candidate_evidence WHERE candidate=?1 AND evidence=?2 AND root=?3 AND ev_rev=?4 AND root_rev=?5 AND ev_digest=?6 AND root_digest=?7 AND polarity=?8 AND basis=?9);",-1,&st,NULL):SQLITE_ERROR;
    int duplicate=0;
    for (int pass=0;pass<3;pass++) {
        if (pass==1) {
            if (!ok || duplicate) break;
            rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_candidate_evidence(candidate,evidence,root,ev_rev,root_rev,ev_digest,root_digest,polarity,basis) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9);",-1,&st,NULL);
        }
        if (pass==2) {
            if (!ok) break;
            rc=sqlite3_prepare_v2(db,"SELECT 1 FROM main.ci_candidate_evidence WHERE candidate=?1 AND evidence=?2 AND root=?3 AND ev_rev=?4 AND root_rev=?5 AND ev_digest=?6 AND root_digest=?7 AND polarity=?8 AND basis=?9;",-1,&st,NULL);
        }
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,a);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,b);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,v.evidence.revision);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,v.root.revision);
        if (rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,v.evidence.digest,32,SQLITE_TRANSIENT);
        if (rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,v.root.digest,32,SQLITE_TRANSIENT);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,8,polarity);
        if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,9,v.basis);
        if (rc==SQLITE_OK) rc=sqlite3_step(st);
        if (!pass) {
            if (rc==SQLITE_ROW && sqlite3_column_int(st,0)==1) {duplicate=sqlite3_column_int(st,2);rc=sqlite3_step(st);}
            else rc=SQLITE_ERROR;
        }
        if (pass==2) rc=rc==SQLITE_ROW?sqlite3_step(st):SQLITE_ERROR;
        ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && (pass!=1 || sqlite3_changes(db)==1);st=NULL;
    }
    return ok && (!projection || projection(db,expected))?0:-1;
}

static inline int r2_ci_candidate_add_lineage_tx(sqlite3 *db,int64_t candidate,
    const R2CILineage *lineage,int polarity)
{return r2_ci_candidate_add_lineage_using_tx(db,NULL,NULL,candidate,lineage,polarity);}

/* Preserve the original source-resolving public API and return values. */
static inline int r2_ci_candidate_add(sqlite3 *db,int64_t candidate,const R2EvidenceKey *key,
    int polarity,R2CISourceReader read,void *ctx)
{
    if(!db || candidate<=0 || (polarity!=1 && polarity!=-1)) return -1;
    R2CILineage v={0};int result=r2_ci_turn_lineage(db,key,read,ctx,&v);
    if(result) return result;
    if(sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    result=r2_ci_candidate_add_lineage_tx(db,candidate,&v,polarity);
    if(result) {r2_ci_finish(db,0);return result;}
    return r2_ci_finish(db,1);
}

typedef struct {
    size_t records,stale,unavailable,supporting,contradicting,mixed;
    size_t historical,later_supporting;
    int64_t history_before,history_through; /* older rows end at before, newest at through */
} R2CICandidateReview;

typedef struct {
    R2EvidenceKey evidence;
    int64_t root,ev_revision,root_revision;
    unsigned status; /* 1 current, 2 stale, 3 unavailable */
} R2CICandidateReviewedRow;

/* Only an explicitly classified CURRENT revision can supersede old
 * classifications of that canonical root. Changed evidence by itself
 * does not erase a classification or resolve its uncertainty. If the
 * root advanced, a current classification of its exact new revision
 * makes an older root revision historical, even for an old mirror.
 * If only a mirror changed, require a new classification of the same
 * mirror and root. Both current polarities remain disputed. */
static inline int r2_ci_candidate_historical(const R2CICandidateReviewedRow *old,
    const R2CICandidateReviewedRow *rows,size_t count)
{
    if(old->status==1) return 0;
    for(size_t i=0;i<count;i++) {
        const R2CICandidateReviewedRow *now=&rows[i];
        if(now->status!=1 || now->root!=old->root) continue;
        if(now->root_revision>old->root_revision) return 1;
        if(now->root_revision==old->root_revision &&
            now->ev_revision>old->ev_revision &&
            r2_evidence_key_equal(&now->evidence,&old->evidence)) return 1;
    }
    return 0;
}

/* Read at most one lookahead row beyond the active review window.
 * The composite (candidate,id) index keeps admission and this lookup
 * independent of the lifetime history count. No history is removed.
 * 0 success; before=0 means this window includes every stored row.
 * In the caller's transaction, (before,through] is the exact active
 * range, even if IDs belonging to other candidates are interleaved. */
static inline int r2_ci_candidate_window_tx(sqlite3 *db,int64_t candidate,
    int64_t *before,int64_t *through)
{
    if(!before || !through) return -1;
    *before=0;*through=0;
    if(!db || candidate<=0 || sqlite3_get_autocommit(db)) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,
        "SELECT id FROM main.ci_candidate_evidence WHERE candidate=?1 ORDER BY id DESC LIMIT ?2;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,2,R2_CI_CANDIDATE_LIMIT+1);
    int64_t first=0,last=0,older=0;size_t n=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        int64_t id=sqlite3_column_int64(st,0);
        if(sqlite3_column_type(st,0)!=SQLITE_INTEGER || id<=0 ||
            (n && id>=last) || ++n>R2_CI_CANDIDATE_LIMIT+1) {rc=SQLITE_ERROR;break;}
        if(n==1) first=id;
        if(n==R2_CI_CANDIDATE_LIMIT+1) older=id;
        last=id;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    *before=older;*through=first;return 0;
}

/* One call's authenticated main read snapshot only. The observed row
 * may be shared by the classification and fingerprint calculations,
 * while each persisted receipt still gets its own comparisons. */
typedef struct {
    sqlite3 *db;
    size_t count;
    struct {R2EvidenceKey key;R2CIRevision value;int found;} rows[2*R2_CI_CANDIDATE_LIMIT];
} R2CICandidateRevisionRead;

static inline int r2_ci_candidate_revision_read_tx(sqlite3 *db,sqlite3_stmt *st,
    R2CICandidateRevisionRead *observed,const R2EvidenceKey *key,R2CIRevision *out)
{
    if(observed && (observed->db!=db || sqlite3_txn_state(db,"main")!=SQLITE_TXN_READ)) return -1;
    if(observed) for(size_t i=0;i<observed->count;i++) {
        if(!r2_evidence_key_equal(&observed->rows[i].key,key)) continue;
        *out=observed->rows[i].value;return observed->rows[i].found;
    }
    int found=st?r2_ci_revision_read_again(st,key,out):r2_ci_revision_read_tx(db,key,out);
    if(observed && found>=0 && observed->count<sizeof(observed->rows)/sizeof(observed->rows[0])) {
        size_t at=observed->count++;
        observed->rows[at].key=*key;
        observed->rows[at].value=*out;
        observed->rows[at].found=found;
    }
    return found;
}

/* Compare persisted classifications to latest OBSERVED receipts. No
 * confidence estimate, fresh source assertion or automatic promotion.
 * All original rows remain in the index and review fingerprint.
 * Historical rows are not current corroboration, and an unresolved
 * old revision remains stale/unavailable until explicitly reconsidered. */
static inline int r2_ci_candidate_review_observed_tx(sqlite3 *db,int64_t candidate,int registry,
    R2CICandidateReview *out,R2CICandidateRevisionRead *observed)
{
    if (!out) return -1;
    *out=(R2CICandidateReview){0};
    if (!db || candidate<=0 || sqlite3_get_autocommit(db)) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"SELECT subject,object FROM main.ci_candidate WHERE id=?1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;int64_t subject=0,object=0;
    if(found) {
        subject=sqlite3_column_int64(st,0);object=sqlite3_column_int64(st,1);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER &&
            subject>0 && object>0?sqlite3_step(st):SQLITE_ERROR;
    }
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if (!ok || !found) return ok?0:-1;
    R2CICandidateReview v={0};
    if(r2_ci_candidate_window_tx(db,candidate,&v.history_before,&v.history_through)) return -1;
    st=NULL;rc=sqlite3_prepare_v2(db,"SELECT e.root,e.polarity,e.basis,e.ev_rev,e.root_rev,e.ev_digest,e.root_digest,"
        "a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id "
        "FROM main.ci_candidate_evidence e LEFT JOIN main.ci_ref a ON a.id=e.evidence LEFT JOIN main.ci_ref b ON b.id=e.root "
        "WHERE e.candidate=?1 AND e.id>?2 AND e.id<=?3 ORDER BY e.id LIMIT 33;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,v.history_before);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,v.history_through);
   int64_t roots[R2_CI_CANDIDATE_LIMIT]={0};unsigned masks[R2_CI_CANDIDATE_LIMIT]={0};size_t n=0;
    R2CICandidateReviewedRow rows[R2_CI_CANDIDATE_LIMIT]={0};
    sqlite3_stmt *revision=NULL;
    const int read_snapshot=sqlite3_txn_state(db,"main")==SQLITE_TXN_READ;
    /* Both permitted lineage owners are fixed by the validated evidence
     * key below. These rows live only in this one read transaction. */
    R2CIRegistryOwner observed_owners[2]={0};
    int observed_found[2]={0};
    if (rc==SQLITE_OK) while ((rc=sqlite3_step(st))==SQLITE_ROW) {
        if (v.records>=R2_CI_CANDIDATE_LIMIT) {rc=SQLITE_ERROR;break;}
        R2CIRevision a={.status=R2_CI_RESOLVED,.known=R2_CI_REV_PRESENT},b=a;
        a.revision=sqlite3_column_int64(st,3);b.revision=sqlite3_column_int64(st,4);
        sqlite3_int64 polarity=sqlite3_column_int64(st,1),basis=sqlite3_column_int64(st,2);
        int64_t rootid=sqlite3_column_int64(st,0);
        const void *ad=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==32?sqlite3_column_blob(st,5):NULL;
        const void *bd=sqlite3_column_type(st,6)==SQLITE_BLOB && sqlite3_column_bytes(st,6)==32?sqlite3_column_blob(st,6):NULL;
        if (!ad || !bd || sqlite3_column_type(st,0)!=SQLITE_INTEGER ||
            sqlite3_column_type(st,1)!=SQLITE_INTEGER || sqlite3_column_type(st,2)!=SQLITE_INTEGER ||
            sqlite3_column_type(st,3)!=SQLITE_INTEGER || sqlite3_column_type(st,4)!=SQLITE_INTEGER ||
            a.revision<=0 || b.revision<=0 || rootid<=0 || (polarity!=1 && polarity!=-1) ||
            r2_ci_relation_key(st,7,&a.key) || r2_ci_relation_key(st,10,&b.key) || b.key.owner!=R2_EVIDENCE_LIFE_LOG ||
            a.key.id!=b.key.id || memcmp(a.key.generation.bytes,b.key.generation.bytes,16) ||
            !((basis==R2_CI_LINEAGE_DIRECT && a.key.owner==R2_EVIDENCE_LIFE_LOG) || (basis==R2_CI_LINEAGE_JOURNAL && a.key.owner==R2_EVIDENCE_SENSORY_INDEX))) {rc=SQLITE_ERROR;break;}
        memcpy(a.digest,ad,32);memcpy(b.digest,bd,32);
        R2CICandidateReviewedRow *row=&rows[v.records++];
        *row=(R2CICandidateReviewedRow){.evidence=a.key,.root=rootid,.ev_revision=a.revision,.root_revision=b.revision};
        if(read_snapshot && !revision && r2_ci_revision_read_prepare(db,&revision)!=SQLITE_OK) {
            rc=SQLITE_ERROR;break;
        }
        R2CIRevision nowa={0},nowb={0};
        const int x=r2_ci_candidate_revision_read_tx(db,revision,observed,&a.key,&nowa);
        int y;
        /* A direct classification names the same exact revision row
         * twice. Keep both persisted receipt comparisons; only read the
         * identical current key once within the pinned read snapshot. */
        if(read_snapshot && r2_evidence_key_equal(&a.key,&b.key)) {nowb=nowa;y=x;}
        else y=r2_ci_candidate_revision_read_tx(db,revision,observed,&b.key,&nowb);
        if (x<0 || y<0) {rc=SQLITE_ERROR;break;}
        if (!x || !y || nowa.status!=R2_CI_RESOLVED || nowb.status!=R2_CI_RESOLVED) {row->status=3;continue;}
        if (!r2_ci_revision_matches(&a,&nowa) || !r2_ci_revision_matches(&b,&nowb)) {row->status=2;continue;}
        /* Both exact revision rows were read from this same guarded
         * read snapshot. Still authenticate each dependency's owner. */
        if(registry) {
            const R2CIRevision *deps[]={&nowa,&nowb};
            int available=1;
            for(size_t j=0;available && j<2;j++) {
                const R2CIRegistryOwner *borrowed=NULL;
                if(read_snapshot) {
                    size_t slot=deps[j]->key.owner==R2_EVIDENCE_LIFE_LOG?0u:1u;
                    if(!observed_found[slot]) {
                        int found=r2_ci_registry_read_tx(db,deps[j]->key.owner,&observed_owners[slot]);
                        if(found!=1) {available=0;break;}
                        observed_found[slot]=1;
                    }
                    borrowed=&observed_owners[slot];
                }
                available=r2_ci_registry_dependency_read_tx(db,deps[j],borrowed,
                    read_snapshot?deps[j]:NULL)==R2_CI_RESOLVED;
            }
            if(!available) {row->status=3;continue;}
        }
        row->status=1;
        size_t i=0;while(i<n && roots[i]!=rootid)i++;
        if(i==n) roots[n++]=rootid;
        masks[i]|=polarity==1?1u:2u;
    }
    ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE;
    if(sqlite3_finalize(revision)!=SQLITE_OK || !ok) return -1;
    for(size_t i=0;i<v.records;i++) {
        /* Keep the legacy observed-only API's original stale counts. */
        if(registry && r2_ci_candidate_historical(&rows[i],rows,v.records)) v.historical++;
        else if(rows[i].status==2) v.stale++;
        else if(rows[i].status==3) v.unavailable++;
    }
    for(size_t i=0;i<n;i++) {
        if(masks[i]==1) {
            v.supporting++;
            if(roots[i]!=subject && roots[i]!=object) v.later_supporting++;
        } else if(masks[i]==2) v.contradicting++;
        else v.mixed++;
    }
    *out=v;return 1;
}

static inline int r2_ci_candidate_review_tx(sqlite3 *db,int64_t candidate,int registry,R2CICandidateReview *out)
{return r2_ci_candidate_review_observed_tx(db,candidate,registry,out,NULL);}

/* Preserve the original observed-record-only review for small histories.
 * For extended histories return a bounded window with explicit coverage.
 * Callers must not treat its counts as global when history_before!=0. */
static inline int r2_ci_candidate_review(sqlite3 *db,int64_t candidate,R2CICandidateReview *out)
{
    if(!out) return -1;
    *out=(R2CICandidateReview){0};
    if(!db || candidate<=0 || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CICandidateReview v={0};int rc=r2_ci_candidate_review_tx(db,candidate,0,&v);
    if(r2_ci_finish(db,rc>=0)) return -1;
    if(rc==1) *out=v;
    return rc;
}
#endif
