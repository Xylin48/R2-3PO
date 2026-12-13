#ifndef R2_CI_CUMULATIVE_MANIFEST_STORE_H
#define R2_CI_CUMULATIVE_MANIFEST_STORE_H
#include "r2_ci_cumulative_manifest.h"

/* The same immutable transfer format can live in the existing workspace
 * and index. The local row ID is not a cross-store identity. The actual
 * operation is the workspace generation plus reasoning receipt. Neither
 * table presence nor a stored manifest means an adoption was accepted. */
typedef struct {
    int64_t receipt;
    R2CICumulativeManifest manifest;
    char decision_note[1025];
    unsigned char digest[32];
} R2CIManifestOperation;

/* Bind the actual adoption decision, including its own reasoning note,
 * separately from the completed synthesis that it references. */
static inline int r2_ci_manifest_operation_hash(const R2CIManifestOperation *o,unsigned char out[32])
{
    unsigned char digest[32];
    if(!o || !out || r2_ci_manifest_hash(&o->manifest,digest) ||
        memcmp(digest,o->manifest.digest,32) || o->manifest.version>=INT64_MAX ||
        o->receipt<=o->manifest.page[o->manifest.pages-1].receipt ||
        !o->decision_note[0] || !memchr(o->decision_note,0,sizeof(o->decision_note)) ||
        !r2_input_is_utf8(o->decision_note)) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();if(!ctx) return -1;
    const char tag[]="R2-CI-cumulative-adoption-operation-v1";
    unsigned int n=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_digest_u64(ctx,(uint64_t)o->receipt) &&
        r2_ci_concept_hash_bytes(ctx,digest,32) &&
        r2_ci_concept_hash_bytes(ctx,o->decision_note,strlen(o->decision_note)) &&
        EVP_DigestFinal_ex(ctx,out,&n)==1 && n==32;
    EVP_MD_CTX_free(ctx);return ok?0:-1;
}
static inline int r2_ci_manifest_operation_valid(const R2CIManifestOperation *o)
{
    unsigned char digest[32];
    return !r2_ci_manifest_operation_hash(o,digest) && !memcmp(digest,o->digest,32);
}

static inline int r2_ci_manifest_store_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t identity_exists=0;
    int ok=!r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_cumulative_manifest_identity';",&identity_exists) &&
        (identity_exists==0 || identity_exists==1);
    if(ok) ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_cumulative_manifest("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "workspace BLOB NOT NULL CHECK(typeof(workspace)='blob' AND length(workspace)=16 AND workspace<>zeroblob(16)),"
        "receipt INTEGER NOT NULL CHECK(receipt>0),"
        "thread INTEGER NOT NULL CHECK(thread>0),version INTEGER NOT NULL CHECK(version>0),"
        "start_version INTEGER NOT NULL CHECK(start_version>0 AND start_version<version),"
        "candidate INTEGER NOT NULL CHECK(candidate>0),"
        "target BLOB NOT NULL CHECK(typeof(target)='blob' AND length(target)=16 AND target<>zeroblob(16)),"
        "journal BLOB NOT NULL CHECK(typeof(journal)='blob' AND length(journal)=16 AND journal<>zeroblob(16)),"
        "review BLOB NOT NULL CHECK(typeof(review)='blob' AND length(review)=32),"
        "inventory BLOB NOT NULL CHECK(typeof(inventory)='blob' AND length(inventory)=32),"
        "chain BLOB NOT NULL CHECK(typeof(chain)='blob' AND length(chain)=32),"
        "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),"
        "source_count INTEGER NOT NULL CHECK(source_count BETWEEN 4 AND 81),"
        "root_count INTEGER NOT NULL CHECK(root_count BETWEEN 4 AND 42 AND root_count<=source_count),"
        "page_count INTEGER NOT NULL CHECK(page_count=(root_count+1)/2),"
        "decision_note TEXT NOT NULL CHECK(length(CAST(decision_note AS BLOB)) BETWEEN 1 AND 1024),"
        "operation_digest BLOB NOT NULL CHECK(typeof(operation_digest)='blob' AND length(operation_digest)=32),"
        "UNIQUE(workspace,receipt),UNIQUE(workspace,thread,version));"
        "CREATE TABLE IF NOT EXISTS main.ci_cumulative_manifest_source("
        "manifest INTEGER NOT NULL REFERENCES ci_cumulative_manifest(id),"
        "ordinal INTEGER NOT NULL CHECK(ordinal BETWEEN 1 AND 81),"
        "generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "owner INTEGER NOT NULL CHECK(owner IN(2,5)),native_id INTEGER NOT NULL CHECK(native_id>0),"
        "roles INTEGER NOT NULL CHECK(roles BETWEEN 1 AND 31),"
        "observation INTEGER NOT NULL,revision INTEGER NOT NULL CHECK(revision>0 AND observation>=revision),"
        "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),"
        "assessment_receipt INTEGER,assessment_version INTEGER,assessment_slot INTEGER,kind INTEGER,note TEXT,rationale_digest BLOB,assessment_observation INTEGER,"
        "CHECK((owner=2 AND assessment_receipt IS NOT NULL AND assessment_receipt>0 AND assessment_version IS NOT NULL AND assessment_version>0 "
        "AND assessment_slot IS NOT NULL AND assessment_slot BETWEEN 1 AND 3 AND kind IS NOT NULL AND kind BETWEEN 1 AND 4 "
        "AND note IS NOT NULL AND length(CAST(note AS BLOB)) BETWEEN 1 AND 192 "
        "AND typeof(rationale_digest)='blob' AND length(rationale_digest)=32 "
        "AND assessment_observation IS NOT NULL AND assessment_observation>=revision AND assessment_observation<=observation) OR "
        "(owner=5 AND assessment_receipt IS NULL AND assessment_version IS NULL AND assessment_slot IS NULL AND kind IS NULL "
        "AND note IS NULL AND rationale_digest IS NULL AND assessment_observation IS NULL)),"
        "PRIMARY KEY(manifest,ordinal),UNIQUE(manifest,generation,owner,native_id),"
        "UNIQUE(manifest,assessment_receipt,assessment_slot));"
        "CREATE TABLE IF NOT EXISTS main.ci_cumulative_manifest_page("
        "manifest INTEGER NOT NULL REFERENCES ci_cumulative_manifest(id),"
        "ordinal INTEGER NOT NULL CHECK(ordinal BETWEEN 1 AND 21),"
        "receipt INTEGER NOT NULL CHECK(receipt>0),version INTEGER NOT NULL CHECK(version>0),"
        "from_count INTEGER NOT NULL CHECK(from_count BETWEEN 0 AND 41),"
        "through_count INTEGER NOT NULL CHECK(through_count>from_count AND through_count<=42 AND through_count-from_count<=2),"
        "prior_receipt INTEGER,prior_digest BLOB,"
        "note TEXT NOT NULL CHECK(length(CAST(note AS BLOB)) BETWEEN 1 AND 512),"
        "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),"
        "CHECK((from_count=0 AND prior_receipt IS NULL AND prior_digest IS NULL) OR "
        "(from_count>0 AND prior_receipt IS NOT NULL AND prior_receipt>0 AND typeof(prior_digest)='blob' AND length(prior_digest)=32)),"
        "PRIMARY KEY(manifest,ordinal),UNIQUE(manifest,receipt),UNIQUE(manifest,version));"
        /* Keep the original operation identity separately from the
           payload. No cascading FK: missing payload must remain visible. */
        "CREATE TABLE IF NOT EXISTS main.ci_cumulative_manifest_identity("
        "workspace BLOB NOT NULL CHECK(typeof(workspace)='blob' AND length(workspace)=16 AND workspace<>zeroblob(16)),"
        "receipt INTEGER NOT NULL CHECK(receipt>0),"
        "operation_digest BLOB NOT NULL CHECK(typeof(operation_digest)='blob' AND length(operation_digest)=32),"
        "PRIMARY KEY(workspace,receipt)) WITHOUT ROWID;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_cumulative_manifest_identity_capture AFTER INSERT ON ci_cumulative_manifest BEGIN "
        "INSERT INTO ci_cumulative_manifest_identity(workspace,receipt,operation_digest) "
        "VALUES(NEW.workspace,NEW.receipt,NEW.operation_digest) ON CONFLICT(workspace,receipt) DO NOTHING;"
        "SELECT CASE WHEN NOT EXISTS(SELECT 1 FROM ci_cumulative_manifest_identity WHERE workspace=NEW.workspace "
        "AND receipt=NEW.receipt AND operation_digest=NEW.operation_digest) THEN RAISE(ABORT,'manifest operation identity mismatch') END; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_cumulative_manifest_identity_update BEFORE UPDATE ON ci_cumulative_manifest_identity "
        "BEGIN SELECT RAISE(ABORT,'manifest operation identity is immutable'); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_cumulative_manifest_identity_delete BEFORE DELETE ON ci_cumulative_manifest_identity "
        "BEGIN SELECT RAISE(ABORT,'manifest operation identity is immutable'); END;",
        NULL,NULL,NULL)==SQLITE_OK;
    /* One additive migration for pre-identity stores, not a full scan at
       each restart. It preserves existing exact identities; it cannot
       reconstruct a manifest already lost before this migration. */
    if(ok && !identity_exists) ok=sqlite3_exec(db,
        "INSERT INTO main.ci_cumulative_manifest_identity(workspace,receipt,operation_digest) "
        "SELECT workspace,receipt,operation_digest FROM main.ci_cumulative_manifest;",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}
static inline int r2_ci_manifest_blob(sqlite3_stmt *st,int col,void *out,int bytes)
{
    if(sqlite3_column_type(st,col)!=SQLITE_BLOB || sqlite3_column_bytes(st,col)!=bytes) return -1;
    const void *p=sqlite3_column_blob(st,col);
    if(!p) return -1;
    memcpy(out,p,(size_t)bytes);return 0;
}
static inline int r2_ci_manifest_ints(sqlite3_stmt *st,const int *cols,size_t n)
{
    for(size_t i=0;i<n;i++) if(sqlite3_column_type(st,cols[i])!=SQLITE_INTEGER) return 0;
    return 1;
}

typedef enum {
    R2_CI_MANIFEST_NAMES_LEGACY,R2_CI_MANIFEST_NAMES_WORKSPACE,R2_CI_MANIFEST_NAMES_INDEX,
    R2_CI_MANIFEST_NAMES_COUNT
} R2CIManifestStoreNames;

static const struct {
    const char *present,*identity_exists,*identity,*header,*source,*page;
} r2_ci_manifest_read_sql[R2_CI_MANIFEST_NAMES_COUNT]={
#define R2_CI_MANIFEST_READ(P) { \
    "SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='" P "ci_cumulative_manifest';", \
    "SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='" P "ci_cumulative_manifest_identity';", \
    "SELECT operation_digest FROM main." P "ci_cumulative_manifest_identity WHERE workspace=?1 AND receipt=?2;", \
    "SELECT id,thread,version,start_version,candidate,target,journal,review,inventory,chain,digest,source_count,root_count,page_count,decision_note,operation_digest " \
    "FROM main." P "ci_cumulative_manifest WHERE workspace=?1 AND receipt=?2;", \
    "SELECT ordinal,generation,owner,native_id,roles,observation,revision,digest," \
    "assessment_receipt,assessment_version,assessment_slot,kind,note,rationale_digest,assessment_observation " \
    "FROM main." P "ci_cumulative_manifest_source WHERE manifest=?1 ORDER BY ordinal LIMIT 82;", \
    "SELECT ordinal,receipt,version,from_count,through_count,prior_receipt,prior_digest,note,digest " \
    "FROM main." P "ci_cumulative_manifest_page WHERE manifest=?1 ORDER BY ordinal LIMIT 22;" }
    [R2_CI_MANIFEST_NAMES_LEGACY]=R2_CI_MANIFEST_READ(""),
    [R2_CI_MANIFEST_NAMES_WORKSPACE]=R2_CI_MANIFEST_READ("r2w_"),
    [R2_CI_MANIFEST_NAMES_INDEX]=R2_CI_MANIFEST_READ("r2i_"),
#undef R2_CI_MANIFEST_READ
};

/* Exact operation identity in an upgraded store. Legacy read-only
 * indexes without this additive table retain their old read contract. */
static inline int r2_ci_manifest_identity_named_tx(sqlite3 *db,R2CIManifestStoreNames names,
    const R2EvidenceGeneration *workspace,
    int64_t receipt,int *installed,unsigned char digest[32])
{
    if(!installed || !digest) return -1;
    *installed=0;memset(digest,0,32);
    if(names<0 || names>=R2_CI_MANIFEST_NAMES_COUNT || !db || sqlite3_get_autocommit(db) || !r2_evidence_generation_valid(workspace) || receipt<=0) return -1;
    int64_t exists=0;
    if(r2_ci_scalar(db,r2_ci_manifest_read_sql[names].identity_exists,&exists) ||
        (exists!=0 && exists!=1)) return -1;
    if(!exists) return 0;
    *installed=1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,r2_ci_manifest_read_sql[names].identity,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,workspace->bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,receipt);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) rc=r2_ci_manifest_blob(st,0,digest,32)?SQLITE_ERROR:sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}

/* Read a complete copy and verify its canonical digest, independent of
 * the original workspace. Never deserialize native C struct padding. */
static inline int r2_ci_manifest_store_read_named_tx(sqlite3 *db,R2CIManifestStoreNames names,
    const R2EvidenceGeneration *workspace,
    int64_t receipt,R2CIManifestOperation *out,int64_t *local_id)
{
    if(!out || !local_id) return -1;
    *out=(R2CIManifestOperation){0};*local_id=0;
    if(names<0 || names>=R2_CI_MANIFEST_NAMES_COUNT || !db || sqlite3_get_autocommit(db) || !r2_evidence_generation_valid(workspace) || receipt<=0) return -1;
    int installed=0;unsigned char identity[32];
    int marked=r2_ci_manifest_identity_named_tx(db,names,workspace,receipt,&installed,identity);
    if(marked<0) return -1;
    R2CIManifestOperation *o=out;R2CICumulativeManifest *m=&o->manifest;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        r2_ci_manifest_read_sql[names].header,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,workspace->bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,receipt);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;int64_t id=0;
    if(found) {
        const int cols[]={0,1,2,3,4,11,12,13};
        id=sqlite3_column_int64(st,0);m->thread=sqlite3_column_int64(st,1);
        int64_t version=sqlite3_column_int64(st,2);m->start=sqlite3_column_int64(st,3);
        m->candidate=sqlite3_column_int64(st,4);
        int64_t count=sqlite3_column_int64(st,11),roots=sqlite3_column_int64(st,12),pages=sqlite3_column_int64(st,13);
        int ok=r2_ci_manifest_ints(st,cols,sizeof(cols)/sizeof(cols[0])) &&
            id>0 && version>1 && count>=4 && count<=R2_CI_CONCEPT_SOURCE_MAX &&
            roots>=4 && roots<=R2_CI_MANIFEST_ROOT_MAX && roots<=count &&
            pages==(roots+1)/2 && pages<=R2_CI_MANIFEST_PAGE_MAX &&
            !r2_ci_manifest_blob(st,5,m->target.bytes,16) && !r2_ci_manifest_blob(st,6,m->journal.bytes,16) &&
            !r2_ci_manifest_blob(st,7,m->review,32) && !r2_ci_manifest_blob(st,8,m->inventory,32) &&
            !r2_ci_manifest_blob(st,9,m->chain,32) && !r2_ci_manifest_blob(st,10,m->digest,32) &&
            !r2_ci_concept_text(st,14,o->decision_note,sizeof(o->decision_note)) &&
            !r2_ci_manifest_blob(st,15,o->digest,32);
        if(ok) {
            o->receipt=receipt;m->workspace=*workspace;m->version=version-1;
            m->count=(size_t)count;m->roots=(size_t)roots;m->pages=(size_t)pages;
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) goto fail;
    if(!found) return marked?-1:0;
    if(installed && (!marked || memcmp(identity,o->digest,32))) goto fail;
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        r2_ci_manifest_read_sql[names].source,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    size_t n=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(n>=m->count) {rc=SQLITE_ERROR;break;}
        R2CIManifestSource *s=&m->sources[n];R2CIRevision *r=&s->source;
        const int cols[]={0,2,3,4,5,6};
        int ok=r2_ci_manifest_ints(st,cols,sizeof(cols)/sizeof(cols[0])) &&
            sqlite3_column_int64(st,0)==(int64_t)n+1 &&
            !r2_ci_relation_key(st,1,&r->key) && !r2_ci_manifest_blob(st,7,r->digest,32);
        int64_t roles=sqlite3_column_int64(st,4);
        if(roles<1 || roles>31) ok=0;
        r->observation=sqlite3_column_int64(st,5);r->revision=sqlite3_column_int64(st,6);
        r->status=R2_CI_RESOLVED;r->known=R2_CI_REV_PRESENT;
        s->roles=(unsigned)roles;
        if(ok && r->key.owner==R2_EVIDENCE_LIFE_LOG) {
            R2CICumulativeRationale *a=&s->rationale;const int acols[]={8,9,10,11,14};
            int64_t slot=sqlite3_column_int64(st,10),kind=sqlite3_column_int64(st,11);
            ok=r2_ci_manifest_ints(st,acols,sizeof(acols)/sizeof(acols[0])) &&
                slot>=1 && slot<=3 && kind>=1 && kind<=4 &&
                !r2_ci_concept_text(st,12,a->assessment.note,sizeof(a->assessment.note)) &&
                !r2_ci_manifest_blob(st,13,a->ref.rationale_digest,32);
            if(ok) {
                a->key=r->key;a->ref.receipt=sqlite3_column_int64(st,8);
                a->ref.version=sqlite3_column_int64(st,9);a->ref.slot=(size_t)slot;
                a->assessment.kind=(R2CIAssessmentKind)kind;s->assessment_observation=sqlite3_column_int64(st,14);
            }
        } else if(ok) for(int col=8;col<=14;col++)
            if(sqlite3_column_type(st,col)!=SQLITE_NULL) ok=0;
        if(!ok) {rc=SQLITE_ERROR;break;}
        n++;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || n!=m->count) goto fail;
    st=NULL;
    rc=sqlite3_prepare_v2(db,
        r2_ci_manifest_read_sql[names].page,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
    n=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        if(n>=m->pages) {rc=SQLITE_ERROR;break;}
        R2CIManifestPage *p=&m->page[n];const int cols[]={0,1,2,3,4};
        int64_t from=sqlite3_column_int64(st,3),through=sqlite3_column_int64(st,4);
        int ok=r2_ci_manifest_ints(st,cols,sizeof(cols)/sizeof(cols[0])) &&
            sqlite3_column_int64(st,0)==(int64_t)n+1 && from>=0 && through>from &&
            through<=R2_CI_MANIFEST_ROOT_MAX &&
            !r2_ci_concept_text(st,7,p->note,sizeof(p->note)) && !r2_ci_manifest_blob(st,8,p->digest,32);
        p->receipt=sqlite3_column_int64(st,1);p->version=sqlite3_column_int64(st,2);
        if(from) {
            ok=ok && sqlite3_column_type(st,5)==SQLITE_INTEGER &&
                !r2_ci_manifest_blob(st,6,p->prior_digest,32);
            p->prior_receipt=sqlite3_column_int64(st,5);
        } else ok=ok && sqlite3_column_type(st,5)==SQLITE_NULL && sqlite3_column_type(st,6)==SQLITE_NULL;
        if(!ok) {rc=SQLITE_ERROR;break;}
        p->from=(size_t)from;p->through=(size_t)through;n++;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || n!=m->pages ||
        !r2_ci_manifest_operation_valid(o)) goto fail;
    *local_id=id;return 1;
fail:
    *out=(R2CIManifestOperation){0};return -1;
}

static inline int r2_ci_manifest_identity_tx(sqlite3 *db,const R2EvidenceGeneration *workspace,
    int64_t receipt,int *installed,unsigned char digest[32])
{return r2_ci_manifest_identity_named_tx(db,R2_CI_MANIFEST_NAMES_LEGACY,workspace,receipt,installed,digest);}

static inline int r2_ci_manifest_store_read_tx(sqlite3 *db,const R2EvidenceGeneration *workspace,
    int64_t receipt,R2CIManifestOperation *out,int64_t *local_id)
{return r2_ci_manifest_store_read_named_tx(db,R2_CI_MANIFEST_NAMES_LEGACY,workspace,receipt,out,local_id);}

/* Caller owns transaction; roll back on any failure. Readback checks the
 * exact transferred digest. A retry recognizes only the same operation,
 * not a matching candidate or a superficially similar final note. */
/* Fixed role-local statements preserve the legacy INSERT text. */
#define R2_CI_MANIFEST_WRITE(P) { \
    "INSERT INTO main." P "ci_cumulative_manifest(workspace,receipt,thread,version,start_version,candidate," \
    "target,journal,review,inventory,chain,digest,source_count,root_count,page_count,decision_note,operation_digest) " \
    "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17);", \
    "INSERT INTO main." P "ci_cumulative_manifest_source(manifest,ordinal,generation,owner,native_id,roles," \
    "observation,revision,digest,assessment_receipt,assessment_version,assessment_slot,kind,note,rationale_digest,assessment_observation) " \
    "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16);", \
    "INSERT INTO main." P "ci_cumulative_manifest_page(manifest,ordinal,receipt,version,from_count,through_count," \
    "prior_receipt,prior_digest,note,digest) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10);" }
static const char *const r2_ci_manifest_write_sql[R2_CI_MANIFEST_NAMES_COUNT][3]={
    [R2_CI_MANIFEST_NAMES_LEGACY]=R2_CI_MANIFEST_WRITE(""),
    [R2_CI_MANIFEST_NAMES_WORKSPACE]=R2_CI_MANIFEST_WRITE("r2w_"),
    [R2_CI_MANIFEST_NAMES_INDEX]=R2_CI_MANIFEST_WRITE("r2i_")
};
#undef R2_CI_MANIFEST_WRITE

static inline int r2_ci_manifest_store_put_named_tx(sqlite3 *db,R2CIManifestStoreNames names,const R2CIManifestOperation *o,int64_t *local_id)
{
    if(!local_id) return -1;
    *local_id=0;
    if((unsigned)names>=R2_CI_MANIFEST_NAMES_COUNT || !db || sqlite3_get_autocommit(db) || !r2_ci_manifest_operation_valid(o)) return -1;
    const R2CICumulativeManifest *m=&o->manifest;
    R2CIManifestOperation saved={0};int64_t id=0;
    int n=r2_ci_manifest_store_read_named_tx(db,names,&m->workspace,o->receipt,&saved,&id);
    if(n<0) return -1;
    if(n) {
        if(memcmp(saved.digest,o->digest,32)) return -1;
        *local_id=id;return 0;
    }
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,r2_ci_manifest_write_sql[names][0],-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,1,m->workspace.bytes,16,SQLITE_TRANSIENT);
    const int64_t ints[]={o->receipt,m->thread,m->version+1,m->start,m->candidate};
    for(int i=0;rc==SQLITE_OK && i<5;i++) rc=sqlite3_bind_int64(st,i+2,ints[i]);
    const void *blobs[]={m->target.bytes,m->journal.bytes,m->review,m->inventory,m->chain,m->digest};
    for(int i=0;rc==SQLITE_OK && i<6;i++) rc=sqlite3_bind_blob(st,i+7,blobs[i],i<2?16:32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,13,(int64_t)m->count);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,14,(int64_t)m->roots);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,15,(int64_t)m->pages);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,16,o->decision_note,-1,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,17,o->digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    id=sqlite3_last_insert_rowid(db);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(db)!=1 || id<=0) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(db,r2_ci_manifest_write_sql[names][1],-1,&st,NULL);
    for(size_t i=0;rc==SQLITE_OK && i<m->count;i++) {
        const R2CIManifestSource *s=&m->sources[i];const R2CIRevision *r=&s->source;
        const R2CICumulativeRationale *a=&s->rationale;
        rc=sqlite3_clear_bindings(st);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,(int64_t)i+1);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,r->key.generation.bytes,16,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,4,r->key.owner);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,r->key.id);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,s->roles);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,7,r->observation);
        if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,8,r->revision);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,9,r->digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK && r->key.owner==R2_EVIDENCE_LIFE_LOG) {
            rc=sqlite3_bind_int64(st,10,a->ref.receipt);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,11,a->ref.version);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,12,(int64_t)a->ref.slot);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int(st,13,a->assessment.kind);
            if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,14,a->assessment.note,-1,SQLITE_TRANSIENT);
            if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,15,a->ref.rationale_digest,32,SQLITE_TRANSIENT);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,16,s->assessment_observation);
        }
        if(rc==SQLITE_OK) rc=sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(db)==1?sqlite3_reset(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_OK) return -1;
    st=NULL;
    rc=sqlite3_prepare_v2(db,r2_ci_manifest_write_sql[names][2],-1,&st,NULL);
    for(size_t i=0;rc==SQLITE_OK && i<m->pages;i++) {
        const R2CIManifestPage *p=&m->page[i];
        const int64_t values[]={id,(int64_t)i+1,p->receipt,p->version,(int64_t)p->from,(int64_t)p->through};
        rc=sqlite3_clear_bindings(st);
        for(int j=0;rc==SQLITE_OK && j<6;j++) rc=sqlite3_bind_int64(st,j+1,values[j]);
        if(rc==SQLITE_OK && p->prior_receipt) rc=sqlite3_bind_int64(st,7,p->prior_receipt);
        if(rc==SQLITE_OK && p->prior_receipt) rc=sqlite3_bind_blob(st,8,p->prior_digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,9,p->note,-1,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,10,p->digest,32,SQLITE_TRANSIENT);
        if(rc==SQLITE_OK) rc=sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(db)==1?sqlite3_reset(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_OK) return -1;
    int64_t check=0;
    if(r2_ci_manifest_store_read_named_tx(db,names,&m->workspace,o->receipt,&saved,&check)!=1 ||
        check!=id || memcmp(saved.digest,o->digest,32)) return -1;
    *local_id=id;return 0;
}

static inline int r2_ci_manifest_store_put_tx(sqlite3 *db,const R2CIManifestOperation *o,int64_t *local_id)
{return r2_ci_manifest_store_put_named_tx(db,R2_CI_MANIFEST_NAMES_LEGACY,o,local_id);}
#endif
