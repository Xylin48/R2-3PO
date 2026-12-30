#ifndef R2_CI_EXTENDED_STATE_H
#define R2_CI_EXTENDED_STATE_H
#include "r2_ci_concept_thread.h"
#include "r2_ci_inventory_page.h"
#include "r2_input.h"

#define R2_CI_EXTENDED_NOTE 192

/* Extended semantic review is an optional continuation in the existing
 * workspace. One immutable assessment per distinct native root, ordered
 * by the catalog reference ID. No arbitrary-length array or copied user
 * utterance. A completed scan is not a completed semantic review. */
typedef struct {
    int64_t thread,start,candidate,epoch,total;
    R2EvidenceGeneration target,journal;
    unsigned char review[32],inventory[32],seed[32];
} R2CIExtendedSession;
typedef struct {
    int supported;
    int64_t basis_fence,version,receipt,prior_start,prior_done,prior_deferred;
} R2CIExtendedRetry;
typedef struct {
    R2CIExtendedSession session;
    R2CIExtendedRetry retry;
    int64_t done,after,last_receipt,last_version;
    int64_t gaps,traversed_after,gap_fence;
    int64_t deferred,deferred_after,deferred_fence;
    unsigned char chain[32];
} R2CIExtendedProgress;

/* A sparse index of review changes, derived from checkpoint order. The
 * marker at (0,0) authorizes its use. Unusual checkpoint edits clear it
 * before a later reader can mistake a stale gap for an unchanged run. */
static inline int r2_ci_extended_review_edges_present(sqlite3 *work,int64_t *objects)
{
    return r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE "
        "(type='table' AND name='ci_extended_review_edge_v1') OR (type='trigger' AND name IN("
        "'ci_extended_review_edge_order','ci_extended_review_edge_append',"
        "'ci_extended_review_edge_checkpoint_update','ci_extended_review_edge_checkpoint_delete',"
        "'ci_extended_review_edge_update','ci_extended_review_edge_delete'));",objects);
}

static inline int r2_ci_extended_review_edges_init_tx(sqlite3 *work)
{
    int64_t previous_objects=0;
    if(r2_ci_extended_review_edges_present(work,&previous_objects)) return -1;
    if(sqlite3_exec(work,
        "CREATE TABLE IF NOT EXISTS main.ci_extended_review_edge_v1("
        "thread INTEGER NOT NULL,version INTEGER NOT NULL,"
        "CHECK((thread=0 AND version=0) OR (thread>0 AND version>0)),"
        "PRIMARY KEY(thread,version)) WITHOUT ROWID;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_review_edge_order "
        "BEFORE INSERT ON ci_concept_checkpoint WHEN EXISTS(SELECT 1 FROM ci_concept_checkpoint "
        "WHERE thread=NEW.thread AND version>=NEW.version) BEGIN "
        "DELETE FROM ci_extended_review_edge_v1 WHERE thread=0 AND version=0; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_review_edge_append "
        "AFTER INSERT ON ci_concept_checkpoint WHEN EXISTS("
        "SELECT 1 FROM ci_extended_review_edge_v1 WHERE thread=0 AND version=0) BEGIN "
        "INSERT INTO ci_extended_review_edge_v1(thread,version) "
        "SELECT NEW.thread,NEW.version FROM (SELECT candidate,target,journal,digest "
        "FROM ci_concept_checkpoint WHERE thread=NEW.thread AND version<NEW.version "
        "ORDER BY version DESC LIMIT 1) AS previous "
        "WHERE previous.candidate IS NOT NEW.candidate OR previous.target IS NOT NEW.target "
        "OR previous.journal IS NOT NEW.journal OR previous.digest IS NOT NEW.digest; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_review_edge_checkpoint_update "
        "AFTER UPDATE ON ci_concept_checkpoint BEGIN "
        "DELETE FROM ci_extended_review_edge_v1 WHERE thread=0 AND version=0; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_review_edge_checkpoint_delete "
        "AFTER DELETE ON ci_concept_checkpoint BEGIN "
        "DELETE FROM ci_extended_review_edge_v1 WHERE thread=0 AND version=0; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_review_edge_update "
        "AFTER UPDATE ON ci_extended_review_edge_v1 BEGIN "
        "DELETE FROM ci_extended_review_edge_v1 WHERE thread=0 AND version=0; END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_review_edge_delete "
        "AFTER DELETE ON ci_extended_review_edge_v1 WHEN OLD.thread>0 BEGIN "
        "DELETE FROM ci_extended_review_edge_v1 WHERE thread=0 AND version=0; END;",
        NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int64_t ready=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.ci_extended_review_edge_v1 "
        "WHERE thread=0 AND version=0;",&ready)) return -1;
    if(ready && previous_objects==7) return 0;
    /* Migrate or rebuild once on initialization, without touching the
     * historical checkpoint rows or their audit epochs. */
    return sqlite3_exec(work,
        "DELETE FROM main.ci_extended_review_edge_v1;"
        "INSERT INTO main.ci_extended_review_edge_v1(thread,version) "
        "SELECT thread,version FROM (SELECT thread,version,candidate,target,journal,digest,"
        "lag(candidate) OVER chain AS old_candidate,lag(target) OVER chain AS old_target,"
        "lag(journal) OVER chain AS old_journal,lag(digest) OVER chain AS old_digest "
        "FROM main.ci_concept_checkpoint WINDOW chain AS (PARTITION BY thread ORDER BY version)) "
        "WHERE old_candidate IS NOT NULL AND (candidate IS NOT old_candidate OR target IS NOT old_target "
        "OR journal IS NOT old_journal OR digest IS NOT old_digest);"
        "INSERT INTO main.ci_extended_review_edge_v1(thread,version) VALUES(0,0);",
        NULL,NULL,NULL)==SQLITE_OK?0:-1;
}

/* SELECT metadata also works under the prepared owner's read
 * authorizer, which deliberately disallows general inspection PRAGMAs. */
static inline int r2_ci_extended_deferral_seal_flag(sqlite3 *work)
{
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,"SELECT * FROM main.ci_extended_deferred_v1 LIMIT 0;",-1,&st,NULL);
    int found=0;
    if(rc==SQLITE_OK) for(int i=0;i<sqlite3_column_count(st);i++) {
        const char *name=sqlite3_column_name(st,i);
        if(!name) {rc=SQLITE_ERROR;break;}
        if(!strcmp(name,"seal_required")) found=1;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_OK?found:-1;
}

static inline int r2_ci_extended_init(sqlite3 *work)
{
    if(!r2_ci_workspace_db_ready(work) || !sqlite3_get_autocommit(work) ||
        sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(work,
        "CREATE TABLE IF NOT EXISTS main.ci_extended_session("
        "thread INTEGER NOT NULL,start_version INTEGER NOT NULL CHECK(start_version>0),"
        "candidate INTEGER NOT NULL CHECK(candidate>0),epoch INTEGER NOT NULL CHECK(epoch>0),"
        "total INTEGER NOT NULL CHECK(total>0),"
        "target BLOB NOT NULL CHECK(typeof(target)='blob' AND length(target)=16 AND target<>zeroblob(16)),"
        "journal BLOB NOT NULL CHECK(typeof(journal)='blob' AND length(journal)=16 AND journal<>zeroblob(16)),"
        "review BLOB NOT NULL CHECK(typeof(review)='blob' AND length(review)=32),"
        "inventory BLOB NOT NULL CHECK(typeof(inventory)='blob' AND length(inventory)=32),"
        "seed BLOB NOT NULL CHECK(typeof(seed)='blob' AND length(seed)=32),"
        "PRIMARY KEY(thread,start_version),"
        "FOREIGN KEY(thread,start_version) REFERENCES ci_concept_checkpoint(thread,version));"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_assessment("
        "thread INTEGER NOT NULL,start_version INTEGER NOT NULL,ordinal INTEGER NOT NULL CHECK(ordinal>0),"
        "ref INTEGER NOT NULL CHECK(ref>0),receipt INTEGER NOT NULL,slot INTEGER NOT NULL CHECK(slot BETWEEN 1 AND 3),"
        "version INTEGER NOT NULL CHECK(version>=start_version),"
        "generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "native_id INTEGER NOT NULL CHECK(native_id>0),observation INTEGER NOT NULL,revision INTEGER NOT NULL CHECK(revision>0 AND observation>=revision),"
        "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),"
        "kind INTEGER NOT NULL CHECK(kind BETWEEN 1 AND 4),note TEXT NOT NULL CHECK(length(CAST(note AS BLOB)) BETWEEN 1 AND 192),"
        "prior BLOB NOT NULL CHECK(typeof(prior)='blob' AND length(prior)=32),"
        "chain BLOB NOT NULL CHECK(typeof(chain)='blob' AND length(chain)=32),"
        "PRIMARY KEY(thread,start_version,ordinal),UNIQUE(thread,start_version,ref),"
        "UNIQUE(thread,start_version,generation,native_id),UNIQUE(receipt),"
        "FOREIGN KEY(thread,start_version) REFERENCES ci_extended_session(thread,start_version),"
        "FOREIGN KEY(thread,version) REFERENCES ci_concept_checkpoint(thread,version),"
        "FOREIGN KEY(receipt,slot) REFERENCES ci_concept_reasoning_source(receipt,slot));"
        "CREATE TABLE IF NOT EXISTS main.ci_extended_gap("
        "thread INTEGER NOT NULL REFERENCES ci_thread(id),fence INTEGER NOT NULL CHECK(fence>=0),"
        "review BLOB NOT NULL CHECK(length(review)=32),"
        "ref INTEGER NOT NULL CHECK(ref>0),ordinal INTEGER NOT NULL CHECK(ordinal>0),"
        "version INTEGER NOT NULL CHECK(version>=fence),"
        "generation BLOB NOT NULL CHECK(length(generation)=16),native_id INTEGER NOT NULL CHECK(native_id>0),"
        "reason INTEGER NOT NULL CHECK(reason BETWEEN 1 AND 8),"
        "owner_observation INTEGER NOT NULL CHECK(owner_observation>0),"
        "owner_generation BLOB NOT NULL CHECK(length(owner_generation)=16),"
        "observation INTEGER,revision INTEGER,digest BLOB,"
        "CHECK((observation IS NULL AND revision IS NULL AND digest IS NULL) OR "
        "(observation IS NOT NULL AND revision IS NOT NULL AND digest IS NOT NULL "
        "AND observation>=revision AND revision>=0 AND length(digest)=32)),"
        "PRIMARY KEY(thread,review,fence,ref));"
        "CREATE INDEX IF NOT EXISTS main.ci_extended_gap_ordinal_v1 ON ci_extended_gap(thread,review,fence,ordinal);"
        "CREATE INDEX IF NOT EXISTS main.ci_extended_gap_native_v1 ON ci_extended_gap(thread,review,fence,generation,native_id);"
        /* A supplied root can be explicitly deferred without an assessment.
           Preserve the older assessment/gap schemas and ordinal meanings. */
        "CREATE TABLE IF NOT EXISTS main.ci_extended_deferred_v1("
        "thread INTEGER NOT NULL REFERENCES ci_thread(id),fence INTEGER NOT NULL CHECK(fence>=0),"
        "review BLOB NOT NULL CHECK(typeof(review)='blob' AND length(review)=32),"
        "ref INTEGER NOT NULL CHECK(ref>0),ordinal INTEGER NOT NULL CHECK(ordinal>0),"
        "version INTEGER NOT NULL CHECK(version>fence),receipt INTEGER NOT NULL UNIQUE,"
        "slot INTEGER NOT NULL CHECK(slot BETWEEN 1 AND 3),"
        "generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "native_id INTEGER NOT NULL CHECK(native_id>0),"
        "observation INTEGER NOT NULL,revision INTEGER NOT NULL CHECK(revision>0 AND observation>=revision),"
        "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32),"
        "note TEXT NOT NULL CHECK(length(CAST(note AS BLOB)) BETWEEN 1 AND 192),"
        "PRIMARY KEY(thread,review,fence,ref),UNIQUE(thread,review,fence,ordinal),"
        "UNIQUE(thread,review,fence,generation,native_id),"
        "FOREIGN KEY(thread,version) REFERENCES ci_concept_checkpoint(thread,version),"
        "FOREIGN KEY(receipt,slot) REFERENCES ci_concept_reasoning_source(receipt,slot));"
        /* Older deferrals have only receipt attribution. Seal new
           deferrals at creation without rewriting those historical rows. */
        "CREATE TABLE IF NOT EXISTS main.ci_extended_deferral_seal_v1("
        "receipt INTEGER PRIMARY KEY REFERENCES ci_extended_deferred_v1(receipt),"
        "seal BLOB NOT NULL CHECK(typeof(seal)='blob' AND length(seal)=32));"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_deferral_seal_immutable_u "
        "BEFORE UPDATE ON ci_extended_deferral_seal_v1 BEGIN SELECT RAISE(ABORT,'immutable deferral seal'); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_deferral_seal_immutable_d "
        "BEFORE DELETE ON ci_extended_deferral_seal_v1 BEGIN SELECT RAISE(ABORT,'immutable deferral seal'); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_deferral_seal_immutable_i "
        "BEFORE INSERT ON ci_extended_deferral_seal_v1 "
        "WHEN EXISTS(SELECT 1 FROM ci_extended_deferral_seal_v1 WHERE receipt=new.receipt) "
        "BEGIN SELECT RAISE(ABORT,'immutable deferral seal'); END;"
        /* An explicitly authorized second ordered pass has its own fence.
           Keep old sessions and deferrals. One retry per canonical basis. */
        "CREATE TABLE IF NOT EXISTS main.ci_extended_retry_v1("
        "thread INTEGER NOT NULL REFERENCES ci_thread(id),"
        "review BLOB NOT NULL CHECK(typeof(review)='blob' AND length(review)=32),"
        "basis_fence INTEGER NOT NULL CHECK(basis_fence>=0),"
        "version INTEGER NOT NULL CHECK(version>basis_fence),receipt INTEGER NOT NULL UNIQUE,"
        "prior_start INTEGER NOT NULL CHECK(prior_start>=0 AND prior_start<version),"
        "prior_done INTEGER NOT NULL CHECK(prior_done>=0),"
        "prior_deferred INTEGER NOT NULL CHECK(prior_deferred>0),"
        "CHECK((prior_start=0)=(prior_done=0)),"
        "CHECK(prior_start=0 OR prior_start>basis_fence),"
        "PRIMARY KEY(thread,review,basis_fence),"
        "FOREIGN KEY(thread,version) REFERENCES ci_concept_checkpoint(thread,version),"
        "FOREIGN KEY(receipt) REFERENCES ci_concept_reasoning(id));"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_retry_immutable_u BEFORE UPDATE ON ci_extended_retry_v1 "
        "BEGIN SELECT RAISE(ABORT,'immutable semantic retry receipt'); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_retry_immutable_d BEFORE DELETE ON ci_extended_retry_v1 "
        "BEGIN SELECT RAISE(ABORT,'immutable semantic retry receipt'); END;"
        "CREATE TRIGGER IF NOT EXISTS main.ci_extended_retry_immutable_i BEFORE INSERT ON ci_extended_retry_v1 "
        "WHEN EXISTS(SELECT 1 FROM ci_extended_retry_v1 WHERE thread=new.thread AND review=new.review AND basis_fence=new.basis_fence) "
        "OR EXISTS(SELECT 1 FROM ci_extended_retry_v1 WHERE receipt=new.receipt) "
        "BEGIN SELECT RAISE(ABORT,'immutable semantic retry receipt'); END;"
        "CREATE INDEX IF NOT EXISTS main.ci_concept_checkpoint_review_v1 ON ci_concept_checkpoint(thread,digest,version);",
        NULL,NULL,NULL)==SQLITE_OK;
    if(ok) {
        int flag=r2_ci_extended_deferral_seal_flag(work);
        ok=flag==1 || (flag==0 && sqlite3_exec(work,
            "ALTER TABLE main.ci_extended_deferred_v1 ADD COLUMN seal_required INTEGER "
            "NOT NULL DEFAULT 0 CHECK(seal_required IN(0,1));"
            "UPDATE main.ci_extended_deferred_v1 SET seal_required=1 WHERE EXISTS("
            "SELECT 1 FROM main.ci_extended_deferral_seal_v1 s "
            "WHERE s.receipt=ci_extended_deferred_v1.receipt);",
            NULL,NULL,NULL)==SQLITE_OK);
    }
    return r2_ci_finish(work,ok && !r2_ci_extended_review_edges_init_tx(work));
}
static inline int r2_ci_extended_blob(sqlite3_stmt *st,int col,void *out,int bytes)
{
    if(sqlite3_column_type(st,col)!=SQLITE_BLOB || sqlite3_column_bytes(st,col)!=bytes) return -1;
    const void *p=sqlite3_column_blob(st,col);
    if(!p) return -1;
    memcpy(out,p,(size_t)bytes);return 0;
}
static inline int r2_ci_extended_session_hash(const R2CIExtendedSession *s,unsigned char out[32])
{
    if(!s || !out || s->thread<=0 || s->start<=0 || s->candidate<=0 || s->epoch<=0 || s->total<=0 ||
        !r2_evidence_generation_valid(&s->target) || !r2_evidence_generation_valid(&s->journal)) return -1;
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();if(!ctx) return -1;
    const char tag[]="R2-CI-extended-semantic-session-v1";unsigned int n=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,sizeof(tag)-1) &&
        r2_ci_digest_u64(ctx,(uint64_t)s->thread) && r2_ci_digest_u64(ctx,(uint64_t)s->start) &&
        r2_ci_digest_u64(ctx,(uint64_t)s->candidate) && r2_ci_digest_u64(ctx,(uint64_t)s->epoch) &&
        r2_ci_digest_u64(ctx,(uint64_t)s->total) &&
        r2_ci_concept_hash_bytes(ctx,s->target.bytes,16) && r2_ci_concept_hash_bytes(ctx,s->journal.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,s->review,32) && r2_ci_concept_hash_bytes(ctx,s->inventory,32) &&
        EVP_DigestFinal_ex(ctx,out,&n)==1 && n==32;
    EVP_MD_CTX_free(ctx);return ok?0:-1;
}
static inline int r2_ci_extended_session_matches(const R2CIExtendedSession *s,const R2CIConceptReview *r)
{
    return s && r && r->inventory.complete && s->candidate==r->candidate &&
        s->epoch==r->inventory.boundary.epoch && s->total==r->inventory.roots &&
        !memcmp(s->target.bytes,r->target.bytes,16) && !memcmp(s->journal.bytes,r->journal.bytes,16) &&
        !memcmp(s->review,r->digest,32) && !memcmp(s->inventory,r->inventory.digest,32);
}
/* Exact historical sessions are independently readable. A later pass
 * never overwrites an earlier assessment chain. start=0 selects latest. */
static inline int r2_ci_extended_session_read_at_tx(sqlite3 *work,int64_t thread,int64_t start,
    R2CIExtendedSession *out)
{
    *out=(R2CIExtendedSession){0};
    if(!work || sqlite3_get_autocommit(work) || thread<=0 || start<0) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT s.start_version,s.candidate,s.epoch,s.total,s.target,s.journal,s.review,s.inventory,s.seed,"
        "c.candidate,c.target,c.journal,c.digest FROM main.ci_extended_session s "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=s.thread AND c.version=s.start_version "
        "WHERE s.thread=?1 AND s.start_version BETWEEN ?2 AND ?3 ORDER BY s.start_version DESC LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,start?start:1);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,start?start:INT64_MAX);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIExtendedSession s={.thread=thread};
    if(found) {
        s.start=sqlite3_column_int64(st,0);s.candidate=sqlite3_column_int64(st,1);
        s.epoch=sqlite3_column_int64(st,2);s.total=sqlite3_column_int64(st,3);
        unsigned char actual[32],target[16],journal[16],review[32];
        int ok=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER &&
            sqlite3_column_type(st,2)==SQLITE_INTEGER && sqlite3_column_type(st,3)==SQLITE_INTEGER &&
            !r2_ci_extended_blob(st,4,s.target.bytes,16) && !r2_ci_extended_blob(st,5,s.journal.bytes,16) &&
            !r2_ci_extended_blob(st,6,s.review,32) && !r2_ci_extended_blob(st,7,s.inventory,32) &&
            !r2_ci_extended_blob(st,8,s.seed,32) && !r2_ci_extended_session_hash(&s,actual) &&
            !memcmp(actual,s.seed,32) && sqlite3_column_type(st,9)==SQLITE_INTEGER &&
            sqlite3_column_int64(st,9)==s.candidate && !r2_ci_extended_blob(st,10,target,16) &&
            !r2_ci_extended_blob(st,11,journal,16) && !r2_ci_extended_blob(st,12,review,32) &&
            !memcmp(target,s.target.bytes,16) && !memcmp(journal,s.journal.bytes,16) && !memcmp(review,s.review,32);
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found && start && s.start!=start) return 0;
    if(found) *out=s;
    return found;
}
static inline int r2_ci_extended_session_read_tx(sqlite3 *work,int64_t thread,R2CIExtendedSession *out)
{
    return r2_ci_extended_session_read_at_tx(work,thread,0,out);
}
/* Check the persisted review lineage, including a review that left and
 * later returned to this basis. An exact first receipt plus no following
 * change point suffices. Both seeks share the caller's read snapshot.
 * Legacy or externally edited stores retain the canonical slow check. */
static inline int r2_ci_extended_intervening_review_tx(sqlite3 *work,
    const R2CIExtendedSession *s,int64_t version)
{
    int64_t objects=0,ready=0;
    if(r2_ci_extended_review_edges_present(work,&objects)) return -1;
    if(objects==7 && r2_ci_scalar(work,"SELECT count(*) FROM main.ci_extended_review_edge_v1 "
        "WHERE thread=0 AND version=0;",&ready)) return -1;
    const char *sql=ready?
        "SELECT 1 FROM (SELECT version,candidate,target,journal,digest FROM main.ci_concept_checkpoint "
        "WHERE thread=?1 AND version>?2 AND version<=?3 ORDER BY version LIMIT 1) AS first "
        "WHERE first.candidate IS NOT ?4 OR first.target IS NOT ?5 OR first.journal IS NOT ?6 OR first.digest IS NOT ?7 "
        "OR EXISTS(SELECT 1 FROM main.ci_extended_review_edge_v1 "
        "WHERE thread=?1 AND version>first.version AND version<=?3);":
        "SELECT 1 FROM main.ci_concept_checkpoint WHERE thread=?1 AND version>?2 AND version<=?3 "
        "AND (candidate<>?4 OR target<>?5 OR journal<>?6 OR digest<>?7) LIMIT 1;";
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,s->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,s->start);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,s->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,s->target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,s->journal.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,s->review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int changed=rc==SQLITE_ROW;
    if(sqlite3_finalize(st)!=SQLITE_OK || (!changed && rc!=SQLITE_DONE)) return -1;
    return changed;
}
/* The most recent persisted different review fences observational
 * traversal, including when a gap precedes the first model assessment. */
static inline int r2_ci_extended_gap_fence_tx(sqlite3 *work,const R2CIExtendedSession *s,
    int64_t version,int64_t *out)
{
    if(!work || !s || !out || version<0) return -1;
    *out=0;
    /* Most changed reviews have a recent fence. Bound that backward
       seek; for a long stable run, exclude the current digest using a
       covering range index. Legacy stores retain the original query. */
    int64_t lower=version>64?version-64:0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT version FROM main.ci_concept_checkpoint WHERE thread=?1 AND version<=?2 "
        "AND version>?4 AND digest<>?3 ORDER BY version DESC LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,s->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,s->review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,lower);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        *out=sqlite3_column_int64(st,0);
        rc=sqlite3_column_type(st,0)==SQLITE_INTEGER && *out>lower && *out<=version?
            sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(*out || !lower) return 0;
    int64_t indexed=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='index' "
        "AND name='ci_concept_checkpoint_review_v1' AND tbl_name='ci_concept_checkpoint';",&indexed)) return -1;
    const char *sql=indexed?
        "SELECT max(v) FROM (SELECT max(version) AS v FROM main.ci_concept_checkpoint "
        "INDEXED BY ci_concept_checkpoint_review_v1 WHERE thread=?1 AND digest<?3 AND version<=?2 "
        "UNION ALL SELECT max(version) AS v FROM main.ci_concept_checkpoint "
        "INDEXED BY ci_concept_checkpoint_review_v1 WHERE thread=?1 AND digest>?3 AND version<=?2);":
        "SELECT max(version) FROM main.ci_concept_checkpoint WHERE thread=?1 AND version<=?2 AND digest<>?3;";
    st=NULL;rc=sqlite3_prepare_v2(work,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,s->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,lower);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,s->review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW) {
        int type=sqlite3_column_type(st,0);
        *out=sqlite3_column_int64(st,0);
        rc=(type==SQLITE_NULL || (type==SQLITE_INTEGER && *out>0 && *out<=lower))?
            sqlite3_step(st):SQLITE_ERROR;
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE?0:-1;
}

/* Retry metadata is read independently of the active pass. A missing
 * table is the legacy, first-pass-only contract. Do not activate it
 * until a caller has explicitly saved a retry decision. */
static inline int r2_ci_extended_retry_read_tx(sqlite3 *work,const R2CIExtendedSession *s,
    int64_t version,int64_t basis_fence,R2CIExtendedRetry *out)
{
    *out=(R2CIExtendedRetry){0};
    if(!work || sqlite3_get_autocommit(work) || !s || s->thread<=0 ||
        version<=0 || basis_fence<0 || basis_fence>version || s->total<=0) return -1;
    int64_t installed=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_extended_retry_v1';",&installed)) return -1;
    if(!installed) return 0;
    out->supported=1;out->basis_fence=basis_fence;
    if(basis_fence==version) return 0;
    /* A newly upgraded workspace has no retry receipts. Avoid requiring
       optional disposition tables merely to discover that no retry exists. */
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT 1 FROM main.ci_extended_retry_v1 WHERE thread=?1 AND review=?2 "
        "AND basis_fence=?3 AND version<=?4;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,s->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,s->review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,basis_fence);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,version);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(found) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    st=NULL;
    rc=sqlite3_prepare_v2(work,
        "SELECT a.version,a.receipt,a.prior_start,a.prior_done,a.prior_deferred,"
        "r.thread=a.thread AND r.version=a.version AND r.wait=0 AND r.polarity=0 AND r.status=0 "
        "AND typeof(r.note)='text' AND length(CAST(r.note AS BLOB)) BETWEEN 1 AND 1024 AND instr(r.note,char(0))=0 "
        "AND c.candidate=?5 AND c.target=?6 AND c.journal=?7 AND c.digest=a.review "
        "AND EXISTS(SELECT 1 FROM main.ci_concept_reasoning_source x WHERE x.receipt=a.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_assessment b WHERE b.receipt=a.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_deferred_v1 b WHERE b.receipt=a.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_concept_knowledge_intent b WHERE b.receipt=a.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_cumulative_assessment b WHERE b.receipt=a.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_cumulative_synthesis b WHERE b.receipt=a.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_synthesis b WHERE b.receipt=a.receipt) "
        "FROM main.ci_extended_retry_v1 a LEFT JOIN main.ci_concept_reasoning r ON r.id=a.receipt "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=a.thread AND c.version=a.version "
        "WHERE a.thread=?1 AND a.review=?2 AND a.basis_fence=?3 AND a.version<=?4;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,s->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,s->review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,basis_fence);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,s->candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,s->target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,s->journal.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    found=rc==SQLITE_ROW;
    R2CIExtendedRetry a={.supported=1,.basis_fence=basis_fence};
    if(found) {
        a.version=sqlite3_column_int64(st,0);a.receipt=sqlite3_column_int64(st,1);
        a.prior_start=sqlite3_column_int64(st,2);a.prior_done=sqlite3_column_int64(st,3);
        a.prior_deferred=sqlite3_column_int64(st,4);
        int ok=a.version>basis_fence && a.version<=version && a.receipt>0 &&
            a.prior_done>=0 && a.prior_done<s->total &&
            a.prior_deferred==s->total-a.prior_done &&
            (a.prior_done?(a.prior_start>basis_fence && a.prior_start<a.version):!a.prior_start) &&
            sqlite3_column_type(st,5)==SQLITE_INTEGER && sqlite3_column_int(st,5)==1;
        for(int i=0;ok && i<5;i++) ok=sqlite3_column_type(st,i)==SQLITE_INTEGER;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) {
        int64_t decisions=0;
        if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' "
            "AND name='ci_extended_decision_v1';",&decisions)) return -1;
        if(decisions) {
            st=NULL;rc=sqlite3_prepare_v2(work,
                "SELECT 1 FROM main.ci_extended_decision_v1 WHERE receipt=?1;",-1,&st,NULL);
            if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,a.receipt);
            if(rc==SQLITE_OK) rc=sqlite3_step(st);
            if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
        }
        *out=a;
    }
    return found;
}

static inline int r2_ci_extended_retry_same(const R2CIExtendedRetry *a,const R2CIExtendedRetry *b)
{
    return a->supported==b->supported && a->basis_fence==b->basis_fence &&
        a->version==b->version && a->receipt==b->receipt && a->prior_start==b->prior_start &&
        a->prior_done==b->prior_done && a->prior_deferred==b->prior_deferred;
}

/* In the ordinary first pass, there is no retry receipt to resolve.
 * Seek the small retry ledger before scanning checkpoint history.
 * A future receipt must not change the historical pre-commit view. */
static inline int r2_ci_extended_retry_plan_tx(sqlite3 *work,const R2CIExtendedSession *s,
    int64_t version,R2CIExtendedRetry *out)
{
    *out=(R2CIExtendedRetry){0};
    int64_t installed=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_extended_retry_v1';",&installed)) return -1;
    if(!installed) return 0;
    out->supported=1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT 1 FROM main.ci_extended_retry_v1 WHERE thread=?1 AND review=?2 AND version<=?3 LIMIT 1;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,s->thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,s->review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,version);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(sqlite3_finalize(st)!=SQLITE_OK || (!found && rc!=SQLITE_DONE)) return -1;
    if(!found) return 0;
    int64_t basis=0;
    return r2_ci_extended_gap_fence_tx(work,s,version,&basis)?-1:
        r2_ci_extended_retry_read_tx(work,s,version,basis,out);
}

/* Reuse the marker already resolved in the same workspace snapshot.
 * The review digest is canonical; only the explicit retry checkpoint
 * changes the traversal fence. */
static inline int r2_ci_extended_pass_fence_tx(sqlite3 *work,const R2CIExtendedProgress *p,
    int64_t version,int64_t *out)
{
    if(p->retry.version) {
        if(p->retry.version>version) return -1;
        *out=p->retry.version;return 0;
    }
    return r2_ci_extended_gap_fence_tx(work,&p->session,version,out);
}

/* A checked append can validate one new ordinal rather than all prior
 * rows. The caller must independently pin the old aggregate and mutation
 * epoch. The same predicates serve cold and incremental reads. */
static inline int r2_ci_extended_gap_scan_range_tx(sqlite3 *work,int64_t version,
    R2CIExtendedProgress *p,int append,int64_t page)
{
    int64_t prefix=append?p->gaps:0;
    if(page<0 || page>R2_CI_INVENTORY_PAGE_MAX || (page && !append) ||
        prefix<0 || p->done<0 || p->done>p->session.total ||
        prefix>p->session.total-p->done || (append && prefix==p->session.total-p->done) ||
        page>p->session.total-p->done-prefix) return -1;
    /* Gaps may share a checkpoint version because no reasoning receipt
       is created. Require contiguous, strictly ordered root references
       and nondecreasing versions, not strictly increasing versions. */
    sqlite3_stmt *st=NULL;
    const char query[]=
        "SELECT count(*),count(DISTINCT g.ordinal),coalesce(max(g.ordinal),0),coalesce(max(g.ref),0),"
        "coalesce(sum(CASE WHEN g.ref>0 AND g.ordinal>0 AND g.version>=g.fence AND g.version<=?4 "
        "AND (g.ordinal=1 OR (prev.ref<g.ref AND prev.version<=g.version)) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_gap other WHERE other.thread=g.thread "
        "AND other.review=g.review AND other.fence=g.fence AND other.generation=g.generation "
        "AND other.native_id=g.native_id AND other.ref<>g.ref) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_assessment a WHERE a.thread=g.thread "
        "AND a.start_version=?5 AND a.ref=g.ref) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_assessment a WHERE a.thread=g.thread "
        "AND a.start_version=?5 AND a.generation=g.generation AND a.native_id=g.native_id) "
        "THEN 1 ELSE 0 END),0) FROM main.ci_extended_gap g "
        "LEFT JOIN main.ci_extended_gap prev ON prev.thread=g.thread AND prev.review=g.review "
        "AND prev.fence=g.fence AND prev.ordinal=g.ordinal-1 "
        "WHERE g.thread=?1 AND g.fence=?2 AND g.review=?3";
    char *sql=sqlite3_mprintf("%s%s",query,page?" AND g.ordinal BETWEEN ?6 AND ?7;":
        append?" AND g.ordinal>=?6;":";");
    if(!sql) return -1;
    int rc=sqlite3_prepare_v2(work,sql,-1,&st,NULL);
    sqlite3_free(sql);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,p->gap_fence);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,p->session.start);
    if(rc==SQLITE_OK && append) rc=sqlite3_bind_int64(st,6,prefix+1);
    if(rc==SQLITE_OK && page) rc=sqlite3_bind_int64(st,7,prefix+page);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t count=0,last=0;
    if(rc==SQLITE_ROW) {
        count=sqlite3_column_int64(st,0);last=sqlite3_column_int64(st,3);
        int ok=count>=0 && count<=p->session.total-p->done-prefix &&
            (!append || count==(page?page:1)) && count==sqlite3_column_int64(st,1) &&
            prefix+count==sqlite3_column_int64(st,2) && count==sqlite3_column_int64(st,4) &&
            (count?last>0:!last);
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    p->gaps=prefix+count;
    if(last>p->traversed_after) p->traversed_after=last;
    return 0;
}

static inline int r2_ci_extended_gap_scan_tx(sqlite3 *work,int64_t version,
    R2CIExtendedProgress *p,int append)
{
    return r2_ci_extended_gap_scan_range_tx(work,version,p,append,0);
}

static inline int r2_ci_extended_gap_progress_tx(sqlite3 *work,int64_t version,R2CIExtendedProgress *p)
{
    p->traversed_after=p->after;
    int64_t present=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_extended_gap';",&present)) return -1;
    if(!present) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT 1 FROM main.ci_extended_gap WHERE thread=?1 AND review=?2 LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(sqlite3_finalize(st)!=SQLITE_OK || (!found && rc!=SQLITE_DONE)) return -1;
    if(!found) return 0;
    if(r2_ci_extended_pass_fence_tx(work,p,version,&p->gap_fence)) return -1;
    return r2_ci_extended_gap_scan_tx(work,version,p,0);
}

/* A new row can invalidate earlier opposite dispositions even though
 * their own bytes did not change. Separate indexed ref and native-key
 * probes retain the original aggregate's exclusion in both directions. */
static inline int r2_ci_extended_disposition_conflict_tx(sqlite3 *work,const R2CIExtendedProgress *p,
    int64_t fence,const R2CIInventoryItem *item,int deferred,int64_t receipt)
{
    if(!item || item->ref<=0 || item->key.owner!=R2_EVIDENCE_LIFE_LOG ||
        !r2_evidence_key_valid(&item->key)) return -1;
    sqlite3_stmt *st=NULL;
    const char *query=deferred?
        "SELECT EXISTS(SELECT 1 FROM main.ci_extended_deferred_v1 WHERE thread=?1 AND review=?2 AND fence=?3 AND ref=?4) "
        "OR EXISTS(SELECT 1 FROM main.ci_extended_deferred_v1 WHERE thread=?1 AND review=?2 AND fence=?3 AND generation=?5 AND native_id=?6) "
        "OR (?7>0 AND EXISTS(SELECT 1 FROM main.ci_extended_deferred_v1 WHERE receipt=?7));":
        "SELECT EXISTS(SELECT 1 FROM main.ci_extended_gap WHERE thread=?1 AND review=?2 AND fence=?3 AND ref=?4) "
        "OR EXISTS(SELECT 1 FROM main.ci_extended_gap WHERE thread=?1 AND review=?2 AND fence=?3 AND generation=?5 AND native_id=?6);";
    int rc=sqlite3_prepare_v2(work,query,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,fence);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,item->ref);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,item->key.generation.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,6,item->key.id);
    if(rc==SQLITE_OK && deferred) rc=sqlite3_bind_int64(st,7,receipt);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=-1;
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {
        found=sqlite3_column_int(st,0);
        rc=sqlite3_step(st);
    }
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && (found==0 || found==1)?found:-1;
}

typedef struct {
    int64_t fence,ref,ordinal,version,receipt,slot;
} R2CIExtendedDeferral;

static inline int r2_ci_extended_deferral_hash(const R2CIExtendedSession *session,
    const R2CIExtendedDeferral *row,const R2CIRevision *source,const char *note,unsigned char seal[32])
{
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    const char domain[]="R2-CI-extended-deferral-v1";
    const int64_t numbers[]={session->thread,row->fence,row->ref,row->ordinal,row->version,
        row->receipt,row->slot,source->key.id,source->observation,source->revision};
    unsigned int bytes=0;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,domain,sizeof(domain)-1) &&
        r2_ci_concept_hash_bytes(ctx,session->target.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,session->journal.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,session->review,32) &&
        r2_ci_concept_hash_bytes(ctx,source->key.generation.bytes,16) &&
        r2_ci_concept_hash_bytes(ctx,source->digest,32);
    for(size_t i=0;ok && i<sizeof(numbers)/sizeof(numbers[0]);i++)
        ok=r2_ci_digest_u64(ctx,(uint64_t)numbers[i]);
    ok=ok && r2_ci_concept_hash_bytes(ctx,note,strlen(note)) &&
        EVP_DigestFinal_ex(ctx,seal,&bytes)==1 && bytes==32;
    EVP_MD_CTX_free(ctx);
    return ok?0:-1;
}

/* Older workspaces may have no seal table. Prepare one lookup for
 * a traversal, and keep the legacy result distinct from a match. */
static inline int r2_ci_extended_deferral_seal_prepare(sqlite3 *work,sqlite3_stmt **st)
{
    *st=NULL;
    int64_t present=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' "
        "AND name='ci_extended_deferral_seal_v1';",&present)) return -1;
    int flag=r2_ci_extended_deferral_seal_flag(work);
    if(flag<0) return -1;
    char *sql=sqlite3_mprintf("SELECT %s,%s FROM main.ci_extended_deferred_v1 d WHERE d.receipt=?1;",
        flag?"d.seal_required":"0",present?
        "(SELECT s.seal FROM main.ci_extended_deferral_seal_v1 s WHERE s.receipt=d.receipt)":"NULL");
    if(!sql) return -1;
    int rc=sqlite3_prepare_v2(work,sql,-1,st,NULL);
    sqlite3_free(sql);
    return rc==SQLITE_OK?0:-1;
}

static inline int r2_ci_extended_deferral_seal_check(sqlite3_stmt *st,int64_t receipt,
    const unsigned char expected[32])
{
    if(!st) return -1;
    int rc=sqlite3_bind_int64(st,1,receipt);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=-1;
    if(rc==SQLITE_ROW && sqlite3_column_type(st,0)==SQLITE_INTEGER) {
        sqlite3_int64 required=sqlite3_column_int64(st,0);
        if(required==0 && sqlite3_column_type(st,1)==SQLITE_NULL) found=0;
        else if(required==0 || required==1) {
            unsigned char seal[32];
            if(!r2_ci_extended_blob(st,1,seal,32) && !memcmp(seal,expected,32)) found=1;
        }
        rc=sqlite3_step(st);
    }
    return sqlite3_reset(st)==SQLITE_OK && rc==SQLITE_DONE?found:-1;
}

static inline int r2_ci_extended_deferral_seal_tx(sqlite3 *work,int64_t receipt,
    const unsigned char expected[32])
{
    sqlite3_stmt *st=NULL;
    int result=r2_ci_extended_deferral_seal_prepare(work,&st)?-1:
        r2_ci_extended_deferral_seal_check(st,receipt,expected);
    return sqlite3_finalize(st)==SQLITE_OK?result:-1;
}

/* Verify exact rationale bytes and their original seals for this validated
 * ordinal range. A cold cooperative rebuild advances only after this check.
 * Legacy/full readers call the same verifier on the whole observed prefix. */
static inline int r2_ci_extended_deferral_rationales_tx(sqlite3 *work,const R2CIExtendedProgress *p,
    int64_t prefix,int64_t count)
{
    if(!work || sqlite3_get_autocommit(work) || !p || prefix<0 || count<=0 ||
        count>INT64_MAX-prefix) return -1;
    sqlite3_stmt *st=NULL,*seals=NULL;
    if(r2_ci_extended_deferral_seal_prepare(work,&seals)) {
        sqlite3_finalize(seals);return -1;
    }
    int rc=sqlite3_prepare_v2(work,
        "SELECT ref,ordinal,version,receipt,slot,generation,native_id,observation,revision,digest,note "
        "FROM main.ci_extended_deferred_v1 WHERE thread=?1 AND review=?2 AND fence=?3 "
        "AND ordinal>?4 AND ordinal<=?5 ORDER BY ordinal;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,p->deferred_fence);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,prefix);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,prefix+count);
    int64_t seen=0;
    if(rc==SQLITE_OK) while((rc=sqlite3_step(st))==SQLITE_ROW) {
        R2CIExtendedDeferral row={.fence=p->deferred_fence,.ref=sqlite3_column_int64(st,0),
            .ordinal=sqlite3_column_int64(st,1),.version=sqlite3_column_int64(st,2),
            .receipt=sqlite3_column_int64(st,3),.slot=sqlite3_column_int64(st,4)};
        R2CIRevision source={.key={.owner=R2_EVIDENCE_LIFE_LOG,.id=sqlite3_column_int64(st,6)},
            .observation=sqlite3_column_int64(st,7),.revision=sqlite3_column_int64(st,8)};
        const char *note=sqlite3_column_type(st,10)==SQLITE_TEXT?(const char *)sqlite3_column_text(st,10):NULL;
        int length=sqlite3_column_bytes(st,10);
        unsigned char seal[32];
        int valid=seen<count && row.ordinal==prefix+seen+1 && row.ref>0 &&
            row.version>row.fence && row.receipt>0 && row.slot>=1 && row.slot<=3 &&
            source.revision>0 && source.observation>=source.revision &&
            !r2_ci_extended_blob(st,5,source.key.generation.bytes,16) && r2_evidence_key_valid(&source.key) &&
            !r2_ci_extended_blob(st,9,source.digest,32) && note && length>0 &&
            length<=R2_CI_EXTENDED_NOTE && !memchr(note,0,(size_t)length) && r2_input_is_utf8(note);
        const int columns[]={0,1,2,3,4,6,7,8};
        for(size_t i=0;valid && i<sizeof(columns)/sizeof(columns[0]);i++)
            valid=sqlite3_column_type(st,columns[i])==SQLITE_INTEGER;
        if(!valid || r2_ci_extended_deferral_hash(&p->session,&row,&source,note,seal) ||
            r2_ci_extended_deferral_seal_check(seals,row.receipt,seal)<0) {rc=SQLITE_ERROR;break;}
        seen++;
    }
    int seals_done=sqlite3_finalize(seals);
    return sqlite3_finalize(st)==SQLITE_OK && seals_done==SQLITE_OK &&
        rc==SQLITE_DONE && seen==count?0:-1;
}

/* The cold and one-row deferral scans use the same attribution,
 * predecessor and cross-ledger predicates. The checked prefix must
 * already have been validated under the caller's write transaction. */
static inline int r2_ci_extended_deferred_scan_range_tx(sqlite3 *work,int64_t version,
    R2CIExtendedProgress *p,int append,int64_t page)
{
    int64_t prefix=append?p->deferred:0;
    if(page<0 || page>R2_CI_INVENTORY_PAGE_MAX || (page && !append) ||
        p->done<0 || p->done>p->session.total || p->gaps<0 ||
        p->gaps>p->session.total-p->done || prefix<0 ||
        prefix>p->session.total-p->done-p->gaps ||
        (append && prefix==p->session.total-p->done-p->gaps) ||
        page>p->session.total-p->done-p->gaps-prefix) return -1;
    sqlite3_stmt *st=NULL;
    const char query[]=
        "SELECT count(*),coalesce(max(d.ordinal),0),coalesce(max(d.ref),0),coalesce(max(d.version),0),"
        "coalesce(sum(CASE WHEN r.thread=d.thread AND r.version=d.version AND r.polarity=0 AND r.status=0 "
        "AND x.generation=d.generation AND x.native_id=d.native_id AND x.observation=d.observation "
        "AND x.revision=d.revision AND x.digest=d.digest AND c.candidate=?4 AND c.target=?5 AND c.journal=?6 AND c.digest=d.review "
        "AND typeof(d.note)='text' AND length(CAST(d.note AS BLOB)) BETWEEN 1 AND 192 AND instr(d.note,char(0))=0 "
        "AND (d.ordinal=1 OR (prev.ref<d.ref AND prev.version<d.version AND prev.receipt<d.receipt)) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_assessment a WHERE a.receipt=d.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_assessment a WHERE a.thread=d.thread AND a.start_version=?7 AND a.ref=d.ref) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_assessment a WHERE a.thread=d.thread AND a.start_version=?7 "
        "AND a.generation=d.generation AND a.native_id=d.native_id) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_gap g WHERE g.thread=d.thread AND g.review=d.review "
        "AND g.fence=d.fence AND g.ref=d.ref) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_gap g WHERE g.thread=d.thread AND g.review=d.review "
        "AND g.fence=d.fence AND g.generation=d.generation AND g.native_id=d.native_id) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_concept_knowledge_intent k WHERE k.receipt=d.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_cumulative_assessment a WHERE a.receipt=d.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_cumulative_synthesis a WHERE a.receipt=d.receipt) "
        "AND NOT EXISTS(SELECT 1 FROM main.ci_extended_synthesis a WHERE a.receipt=d.receipt) "
        "THEN 1 ELSE 0 END),0) "
        "FROM main.ci_extended_deferred_v1 d LEFT JOIN main.ci_concept_reasoning r ON r.id=d.receipt "
        "LEFT JOIN main.ci_extended_deferred_v1 prev ON prev.thread=d.thread AND prev.review=d.review "
        "AND prev.fence=d.fence AND prev.ordinal=d.ordinal-1 "
        "LEFT JOIN main.ci_concept_reasoning_source x ON x.receipt=d.receipt AND x.slot=d.slot "
        "LEFT JOIN main.ci_concept_checkpoint c ON c.thread=d.thread AND c.version=d.version "
        "WHERE d.thread=?1 AND d.review=?2 AND d.fence=?3";
    char *sql=sqlite3_mprintf("%s%s",query,page?" AND d.ordinal BETWEEN ?8 AND ?9;":
        append?" AND d.ordinal>=?8;":";");
    if(!sql) return -1;
    int rc=sqlite3_prepare_v2(work,sql,-1,&st,NULL);
    sqlite3_free(sql);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,p->deferred_fence);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,p->session.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,5,p->session.target.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,p->session.journal.bytes,16,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,7,p->session.start);
    if(rc==SQLITE_OK && append) rc=sqlite3_bind_int64(st,8,prefix+1);
    if(rc==SQLITE_OK && page) rc=sqlite3_bind_int64(st,9,prefix+page);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int64_t count=0,last=0,last_version=0;
    if(rc==SQLITE_ROW) {
        count=sqlite3_column_int64(st,0);
        last=sqlite3_column_int64(st,2);last_version=sqlite3_column_int64(st,3);
        int ok=count>=0 && count<=p->session.total-p->done-p->gaps-prefix &&
            (!append || count==(page?page:1)) && prefix+count==sqlite3_column_int64(st,1) &&
            count==sqlite3_column_int64(st,4) &&
            (count?last>0 && last_version>p->deferred_fence && last_version<=version:!last && !last_version);
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!count) {p->deferred_fence=0;return 0;}
    st=NULL;
    rc=sqlite3_prepare_v2(work,
        "SELECT ref,version FROM main.ci_extended_deferred_v1 WHERE thread=?1 AND review=?2 AND fence=?3 AND ordinal=?4;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,p->deferred_fence);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,prefix+count);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(rc==SQLITE_ROW && sqlite3_column_int64(st,0)==last &&
        sqlite3_column_int64(st,1)==last_version) rc=sqlite3_step(st);
    else rc=SQLITE_ERROR;
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(r2_ci_extended_deferral_rationales_tx(work,p,prefix,count)) return -1;
    p->deferred=prefix+count;p->deferred_after=last;
    if(last>p->traversed_after) p->traversed_after=last;
    return 0;
}

static inline int r2_ci_extended_deferred_scan_tx(sqlite3 *work,int64_t version,
    R2CIExtendedProgress *p,int append)
{
    return r2_ci_extended_deferred_scan_range_tx(work,version,p,append,0);
}

/* A deferral is an attributed model choice, not a source gap or a vote.
 * Scope it to the same review fence as observational gaps, including
 * before the first semantic assessment. Legacy workspaces have no table.
 * Check every counted receipt against its independently recorded input
 * slot and checkpoint. Count distinct rows, not retries or a stored ordinal.
 * The ordinal index also permits a predecessor lookup for each row: a
 * valid tail alone cannot establish the order of earlier deferrals. */
static inline int r2_ci_extended_deferred_progress_tx(sqlite3 *work,int64_t version,R2CIExtendedProgress *p)
{
    int64_t present=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_extended_deferred_v1';",&present)) return -1;
    if(!present) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT 1 FROM main.ci_extended_deferred_v1 WHERE thread=?1 AND review=?2 LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,p->session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,p->session.review,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    if(sqlite3_finalize(st)!=SQLITE_OK || (!found && rc!=SQLITE_DONE)) return -1;
    if(!found) return 0;
    if(r2_ci_extended_pass_fence_tx(work,p,version,&p->deferred_fence)) return -1;
    return r2_ci_extended_deferred_scan_tx(work,version,p,0);
}
/* No previous session is resurrected after its observed basis changes.
 * Ordinary non-assessment checkpoints can intervene on the same basis.
 * A new session is only written on the first explicit assessment. */
static inline int r2_ci_extended_session_plan_with_retry_tx(sqlite3 *work,int64_t thread,int64_t version,
    const R2CIConceptReview *review,R2CIExtendedSession *out,R2CIExtendedRetry *retry)
{
    *out=(R2CIExtendedSession){0};*retry=(R2CIExtendedRetry){0};
    if(!work || sqlite3_get_autocommit(work) || thread<=0 || version<=0 || version==INT64_MAX || !review) return -1;
    if(!review->inventory.complete || !review->inventory.boundary.extended ||
        review->comparison_pending || review->inventory.roots<=0) return 0;
    int64_t present=0;
    if(r2_ci_scalar(work,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_extended_session';",&present)) return -1;
    if(!present) return 0; /* older workspace, no extended reasoning contract */
    R2CIExtendedSession fresh={.thread=thread,.start=version+1,.candidate=review->candidate,
        .epoch=review->inventory.boundary.epoch,.total=review->inventory.roots,
        .target=review->target,.journal=review->journal};
    memcpy(fresh.review,review->digest,32);memcpy(fresh.inventory,review->inventory.digest,32);
    if(r2_ci_extended_retry_plan_tx(work,&fresh,version,retry)<0) return -1;
    R2CIExtendedSession s={0};int n=r2_ci_extended_session_read_tx(work,thread,&s);
    if(n<0 || (n && s.start>version)) return -1;
    if(n && s.start>retry->version && r2_ci_extended_session_matches(&s,review)) {
        int changed=r2_ci_extended_intervening_review_tx(work,&s,version);
        if(changed<0) return -1;
        if(!changed) {*out=s;return 1;}
    }
    if(r2_ci_extended_session_hash(&fresh,fresh.seed)) return -1;
    *out=fresh;return 1;
}
static inline int r2_ci_extended_session_plan_tx(sqlite3 *work,int64_t thread,int64_t version,
    const R2CIConceptReview *review,R2CIExtendedSession *out)
{
    R2CIExtendedRetry retry={0};
    return r2_ci_extended_session_plan_with_retry_tx(work,thread,version,review,out,&retry);
}
static inline int r2_ci_extended_session_write_tx(sqlite3 *work,const R2CIExtendedSession *s)
{
    unsigned char actual[32];
    if(!work || sqlite3_get_autocommit(work) || r2_ci_extended_session_hash(s,actual) || memcmp(s->seed,actual,32)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_extended_session(thread,start_version,candidate,epoch,total,target,journal,review,inventory,seed) "
        "SELECT ?1,?2,?3,?4,?5,?6,?7,?8,?9,?10 FROM main.ci_concept_checkpoint "
        "WHERE thread=?1 AND version=?2 AND candidate=?3 AND target=?6 AND journal=?7 AND digest=?8;",-1,&st,NULL);
    const int64_t ints[]={s->thread,s->start,s->candidate,s->epoch,s->total};
    for(int i=0;rc==SQLITE_OK && i<5;i++) rc=sqlite3_bind_int64(st,i+1,ints[i]);
    const void *blobs[]={s->target.bytes,s->journal.bytes,s->review,s->inventory,s->seed};
    for(int i=0;rc==SQLITE_OK && i<5;i++) rc=sqlite3_bind_blob(st,i+6,blobs[i],i<2?16:32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE || sqlite3_changes(work)!=1) return -1;
    R2CIExtendedSession saved={0};
    return r2_ci_extended_session_read_tx(work,s->thread,&saved)==1 &&
        saved.start==s->start && !memcmp(saved.seed,s->seed,32)?0:-1;
}
/* Select the next distinct Life Log root in the current catalog.
 * Mirrors remain dependencies but are not independently assessed.
 * 1 item, 0 exhausted/invalidated, -1 malformed. No native read. */
static inline int r2_ci_extended_root_next_snapshot_tx(sqlite3 *index,const R2CIInventoryState *expected,
    int64_t after,R2CIInventoryItem *out,int observed_here)
{
    *out=(R2CIInventoryItem){0};
    if(!index || sqlite3_get_autocommit(index) || !expected || !expected->complete || after<0) return -1;
    R2CIInventoryState current={0};
    if(observed_here && sqlite3_txn_state(index,"main")==SQLITE_TXN_READ) current=*expected;
    else {int n=r2_ci_inventory_observed_tx(index,expected->boundary.candidate,&current);if(n!=1) return n;}
    if(!r2_ci_inventory_state_same(expected,&current)) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(index,
        "SELECT s.source,s.roles,r.generation,r.owner,r.native_id FROM main.ci_inventory_source s "
        "JOIN main.ci_ref r ON r.id=s.source WHERE s.candidate=?1 AND s.epoch=?2 AND s.source>?3 AND r.owner=2 "
        "ORDER BY s.source LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,current.boundary.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,current.boundary.epoch);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,after);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIInventoryItem v={0};
    if(found) {
        v.ref=sqlite3_column_int64(st,0);int64_t roles=sqlite3_column_int64(st,1);
        int ok=sqlite3_column_type(st,0)==SQLITE_INTEGER && v.ref>after &&
            sqlite3_column_type(st,1)==SQLITE_INTEGER && roles>0 && roles<=31 &&
            !r2_ci_relation_key(st,2,&v.key) && v.key.owner==R2_EVIDENCE_LIFE_LOG;
        v.roles=(unsigned)roles;rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(found) *out=v;
    return found;
}
static inline int r2_ci_extended_root_next_tx(sqlite3 *index,const R2CIInventoryState *expected,
    int64_t after,R2CIInventoryItem *out)
{return r2_ci_extended_root_next_snapshot_tx(index,expected,after,out,0);}
#endif
