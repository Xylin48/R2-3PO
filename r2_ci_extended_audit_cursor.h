#ifndef R2_CI_EXTENDED_AUDIT_CURSOR_H
#define R2_CI_EXTENDED_AUDIT_CURSOR_H
#include "r2_ci_audit_epoch.h"
#include "r2_ci_extended_audit.h"

typedef struct {
    int64_t work,index,identity;
} R2CIExtendedAuditEpoch;

static inline int r2_ci_extended_audit_epochs(sqlite3 *work,sqlite3 *index,
    const R2CIExtendedAudit *audit,R2CIExtendedAuditEpoch *out)
{
    if(!out || !audit || !work || !index || (audit->shared_layout &&
        ((audit->shared_layout==R2_CI_EXT_AUDIT_SHARED?work!=index:
          audit->shared_layout==R2_CI_EXT_AUDIT_PREPARED?work==index:1) ||
         audit->work.db!=work || audit->index.db!=index || sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index)))) return -1;
    R2CIStageNames w=audit->shared_layout==R2_CI_EXT_AUDIT_SHARED?R2_CI_STAGE_NAMES_WORKSPACE:R2_CI_STAGE_NAMES_LEGACY;
    R2CIStageNames i=audit->shared_layout==R2_CI_EXT_AUDIT_SHARED?R2_CI_STAGE_NAMES_INDEX:R2_CI_STAGE_NAMES_LEGACY;
    return r2_ci_audit_epoch_named(work,w,audit->expected.session.thread,&out->work) ||
        r2_ci_audit_epoch_named(index,i,audit->catalog.boundary.candidate,&out->index) ||
        r2_ci_audit_epoch_named(index,i,0,&out->identity)?-1:0;
}

/* A row refers to the original synthesis checkpoint by its terminal
 * chain. Ordinary later checkpoints can reuse it only when the current
 * continuation still resolves this exact session and synthesis tail. */
static inline int r2_ci_extended_audit_bind_cursor(sqlite3_stmt *st,
    const R2CIExtendedAudit *audit,const R2CIExtendedAuditEpoch *epoch)
{
    unsigned char seed[32];
    const unsigned char *key=audit->expected.session.seed;
    /* The imported legacy cursor must be a miss, not a matching row
       with an incompatible proof. Do not alter the semantic session seed. */
    if(audit->shared_layout) {
        const char *tag=audit->shared_layout==R2_CI_EXT_AUDIT_SHARED?
            "R2-CI-shared-audit-key-v1":"R2-CI-prepared-audit-key-v1";
        if(r2_ci_extended_progress_cache_hash(tag,key,audit->shared_layout==R2_CI_EXT_AUDIT_PREPARED?audit->placement:NULL,NULL,0,seed))
            return SQLITE_ERROR;
        key=seed;
    }
    int rc=sqlite3_bind_int64(st,1,audit->expected.session.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,key,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,3,audit->tail.chain,32,SQLITE_TRANSIENT);
    const int64_t fields[]={epoch->work,epoch->index,epoch->identity,
        audit->work.schema_version,audit->index.schema_version};
    for(int i=0;rc==SQLITE_OK && i<5;i++) rc=sqlite3_bind_int64(st,i+4,fields[i]);
    return rc;
}

/* Protect the durable cursor against inconsistent progress data. This
 * checksum supplements the mutation epochs, alongside SQLite integrity
 * checks. It is not a signature against a writer of the whole store. */
static inline int r2_ci_extended_audit_cursor_hash(const R2CIExtendedAudit *audit,
    const R2CIExtendedAuditEpoch *epoch,unsigned char out[32])
{
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if(!ctx) return -1;
    unsigned int size=0;
    const char *tag=audit->shared_layout==R2_CI_EXT_AUDIT_SHARED?"R2-CI-shared-extended-audit-cursor-v1":
        audit->shared_layout==R2_CI_EXT_AUDIT_PREPARED?"R2-CI-prepared-extended-audit-cursor-v1":"R2-CI-extended-audit-cursor-v1";
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_concept_hash_bytes(ctx,tag,strlen(tag)) &&
        (audit->shared_layout!=R2_CI_EXT_AUDIT_PREPARED || r2_ci_concept_hash_bytes(ctx,audit->placement,32)) &&
        r2_ci_concept_hash_bytes(ctx,audit->expected.session.seed,32) &&
        r2_ci_concept_hash_bytes(ctx,audit->tail.chain,32) &&
        r2_ci_concept_hash_bytes(ctx,audit->assessment.chain,32) &&
        r2_ci_concept_hash_bytes(ctx,audit->page.chain,32);
    const int64_t fields[]={epoch->work,epoch->index,epoch->identity,audit->work.schema_version,
        audit->index.schema_version,audit->cursor.after,audit->cursor.visited,audit->assessed,audit->page.through};
    for(size_t i=0;ok && i<sizeof(fields)/sizeof(fields[0]);i++) ok=r2_ci_digest_u64(ctx,(uint64_t)fields[i]);
    ok=ok && EVP_DigestFinal_ex(ctx,out,&size)==1 && size==32;
    EVP_MD_CTX_free(ctx);
    return ok?0:-1;
}

static inline int r2_ci_extended_audit_resume_tx(sqlite3 *work,R2CIExtendedAudit *audit,
    const R2CIExtendedAuditEpoch *epoch)
{
    if(!work || !audit || !epoch || (audit->shared_layout &&
        (audit->work.db!=work || !audit->index.db ||
         (audit->shared_layout==R2_CI_EXT_AUDIT_SHARED?audit->index.db!=work:
          audit->shared_layout==R2_CI_EXT_AUDIT_PREPARED?audit->index.db==work:1) ||
         sqlite3_get_autocommit(work) || sqlite3_get_autocommit(audit->index.db)))) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "SELECT catalog_after,visited,assessed,through_count,progress FROM main.ci_extended_audit_cursor "
        "WHERE thread=?1 AND seed=?2 AND synthesis=?3 AND work_epoch=?4 AND index_epoch=?5 "
        "AND identity_epoch=?6 AND work_schema=?7 AND index_schema=?8;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=r2_ci_extended_audit_bind_cursor(st,audit,epoch);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;int64_t through=0;unsigned char saved[32];
    if(found) {
        for(int i=0;i<4;i++) if(sqlite3_column_type(st,i)!=SQLITE_INTEGER) {
            sqlite3_finalize(st);return -1;
        }
        audit->cursor.after=sqlite3_column_int64(st,0);
        audit->cursor.visited=sqlite3_column_int64(st,1);
        audit->assessed=sqlite3_column_int64(st,2);
        through=sqlite3_column_int64(st,3);
        rc=r2_ci_extended_blob(st,4,saved,32)?SQLITE_ERROR:sqlite3_step(st);
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    audit->mirrors=audit->cursor.visited-audit->assessed;
    if(audit->cursor.after<=0 || audit->cursor.visited<=0 || audit->cursor.visited>audit->catalog.sources ||
        audit->assessed<0 || audit->assessed>audit->expected.done || audit->mirrors<0 ||
        audit->mirrors>audit->catalog.sources-audit->catalog.roots ||
        through<0 || through>audit->assessed || (through && audit->cursor.visited!=audit->catalog.sources))
        return -1;
    if(audit->assessed &&
        (r2_ci_extended_assessment_read_tx(work,&audit->expected.session,audit->assessed,&audit->assessment)!=1 ||
         audit->assessment.ref>audit->cursor.after)) return -1;
    if(through && r2_ci_extended_synthesis_read_tx(work,&audit->expected,through,&audit->page)!=1) return -1;
    unsigned char digest[32];
    if(r2_ci_extended_audit_cursor_hash(audit,epoch,digest) || memcmp(saved,digest,32)) return -1;
    if(through==audit->expected.done) {
        if(audit->page.receipt!=audit->tail.receipt || memcmp(audit->page.chain,audit->tail.chain,32)) return -1;
        audit->result=R2_CI_EXT_AUDIT_COMPLETE;
    }
    return 1;
}

static inline int r2_ci_extended_audit_save_tx(sqlite3 *work,const R2CIExtendedAudit *audit,
    const R2CIExtendedAuditEpoch *epoch)
{
    if(!work || !audit || !epoch || (audit->shared_layout &&
        (audit->work.db!=work || !audit->index.db ||
         (audit->shared_layout==R2_CI_EXT_AUDIT_SHARED?audit->index.db!=work:
          audit->shared_layout==R2_CI_EXT_AUDIT_PREPARED?audit->index.db==work:1) ||
         sqlite3_get_autocommit(work) || sqlite3_get_autocommit(audit->index.db) ||
         sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE))) return -1;
    unsigned char digest[32];
    if(r2_ci_extended_audit_cursor_hash(audit,epoch,digest)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(work,
        "INSERT INTO main.ci_extended_audit_cursor(thread,seed,synthesis,work_epoch,index_epoch,identity_epoch,"
        "work_schema,index_schema,catalog_after,visited,assessed,through_count,progress) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13) ON CONFLICT(thread) DO UPDATE SET "
        "seed=excluded.seed,synthesis=excluded.synthesis,work_epoch=excluded.work_epoch,index_epoch=excluded.index_epoch,"
        "identity_epoch=excluded.identity_epoch,work_schema=excluded.work_schema,index_schema=excluded.index_schema,"
        "catalog_after=excluded.catalog_after,visited=excluded.visited,assessed=excluded.assessed,"
        "through_count=excluded.through_count,progress=excluded.progress;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=r2_ci_extended_audit_bind_cursor(st,audit,epoch);
    const int64_t fields[]={audit->cursor.after,audit->cursor.visited,audit->assessed,audit->page.through};
    for(int i=0;rc==SQLITE_OK && i<4;i++) rc=sqlite3_bind_int64(st,i+9,fields[i]);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,13,digest,32,SQLITE_TRANSIENT);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(work)==1?0:-1;
}

/* Opens only short, sequential transactions and advances one unit. The
 * recurrent coordinator serializes derived-store work. A foreground yield
 * belongs before invocation. No owner reads or inference occur here. */
static inline R2CIExtendedAuditResult r2_ci_extended_audit_durable_step(
    const R2CICoordinator *binding,sqlite3 *work,sqlite3 *queue,sqlite3 *index,
    int64_t thread,int64_t version,int *advanced)
{
    if(!advanced) return R2_CI_EXT_AUDIT_ERROR;
    *advanced=0;
    R2CIExtendedAudit audit={0};
    R2CIExtendedAuditResult result=r2_ci_extended_audit_begin(binding,work,queue,index,thread,version,&audit);
    if(result!=R2_CI_EXT_AUDIT_PROGRESS) return result;
    R2CIExtendedAuditEpoch epoch={0};
    if(r2_ci_extended_audit_epochs(work,index,&audit,&epoch) ||
        sqlite3_exec(work,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_EXT_AUDIT_ERROR;
    int n=r2_ci_extended_audit_resume_tx(work,&audit,&epoch);
    if(r2_ci_finish(work,n>=0)) return R2_CI_EXT_AUDIT_ERROR;
    if(audit.result==R2_CI_EXT_AUDIT_COMPLETE) return r2_ci_extended_audit_current(work,index,&audit);
    result=r2_ci_extended_audit_step(work,index,&audit);
    if(result!=R2_CI_EXT_AUDIT_PROGRESS && result!=R2_CI_EXT_AUDIT_COMPLETE) return result;
    if(r2_ci_extended_audit_current(work,index,&audit)!=result) return R2_CI_EXT_AUDIT_STALE;
    if(sqlite3_exec(work,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return R2_CI_EXT_AUDIT_ERROR;
    int64_t current=0;
    int ok=!r2_ci_audit_epoch(work,thread,&current) && current==epoch.work &&
        !r2_ci_extended_audit_save_tx(work,&audit,&epoch);
    if(r2_ci_finish(work,ok)) return R2_CI_EXT_AUDIT_ERROR;
    *advanced=1;
    return result;
}

/* One durable audit unit. The externally validated owner holds one
 * write snapshot over both role ledgers. Save/readback and epoch checks
 * are part of that unit. Caller commits only non-error results. */
static inline R2CIExtendedAuditResult r2_ci_extended_audit_durable_owned_snapshot_tx(
    sqlite3 *work,sqlite3 *index,const R2CICoordinator *binding,int64_t thread,int64_t version,
    R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected,const unsigned char *placement,int mode,int *advanced,
    R2CIExtendedAudit *completed,R2CIExtendedAuditEpoch *completed_epoch)
{
    if(completed) *completed=(R2CIExtendedAudit){0};
    if(completed_epoch) *completed_epoch=(R2CIExtendedAuditEpoch){0};
    if((completed==NULL)!=(completed_epoch==NULL)) return R2_CI_EXT_AUDIT_ERROR;
    if(!advanced) return R2_CI_EXT_AUDIT_ERROR;
    *advanced=0;
    if(!work || !index || sqlite3_get_autocommit(work) || sqlite3_get_autocommit(index) ||
        sqlite3_txn_state(work,"main")!=SQLITE_TXN_WRITE)
        return R2_CI_EXT_AUDIT_ERROR;
    R2CIExtendedAudit audit={0};
    R2CIExtendedAuditResult result=r2_ci_extended_audit_begin_owned_tx(work,index,binding,thread,version,
        layout,expected,projected,placement,mode,&audit);
    if(result!=R2_CI_EXT_AUDIT_PROGRESS) return result;
    R2CIExtendedAuditEpoch epoch={0},after={0};
    if(r2_ci_extended_audit_epochs(work,index,&audit,&epoch) ||
        r2_ci_extended_audit_resume_tx(work,&audit,&epoch)<0) return R2_CI_EXT_AUDIT_ERROR;
    if(audit.result==R2_CI_EXT_AUDIT_COMPLETE) {
        /* Only the unchanged, already completed owned cut may export a
         * disposable snapshot. An advancing audit always returns no witness. */
        if(completed) {
            audit.work.changes=sqlite3_total_changes64(work);
            audit.index.changes=sqlite3_total_changes64(index);
            *completed=audit;*completed_epoch=epoch;
        }
        return R2_CI_EXT_AUDIT_COMPLETE;
    }
    audit.result=audit.cursor.visited<audit.catalog.sources?
        r2_ci_extended_audit_dependency_mode(work,index,&audit,mode):r2_ci_extended_audit_synthesis_mode(work,&audit,mode);
    if(audit.result!=R2_CI_EXT_AUDIT_PROGRESS && audit.result!=R2_CI_EXT_AUDIT_COMPLETE)
        return audit.result;
    if(r2_ci_extended_audit_save_tx(work,&audit,&epoch)) return R2_CI_EXT_AUDIT_ERROR;
    R2CIExtendedAudit saved={0};
    result=r2_ci_extended_audit_begin_owned_tx(work,index,binding,thread,version,layout,expected,projected,placement,mode,&saved);
    if(result!=R2_CI_EXT_AUDIT_PROGRESS ||
        r2_ci_extended_audit_epochs(work,index,&saved,&after) ||
        epoch.work!=after.work || epoch.index!=after.index || epoch.identity!=after.identity ||
        r2_ci_extended_audit_resume_tx(work,&saved,&after)!=1 || saved.result!=audit.result ||
        !r2_ci_extended_progress_same(&saved.expected,&audit.expected) ||
        !r2_ci_inventory_state_same(&saved.catalog,&audit.catalog) ||
        memcmp(saved.tail.chain,audit.tail.chain,32)) return R2_CI_EXT_AUDIT_ERROR;
    unsigned char a[32],b[32];
    if(r2_ci_extended_audit_cursor_hash(&audit,&epoch,a) ||
        r2_ci_extended_audit_cursor_hash(&saved,&after,b) || memcmp(a,b,32) ||
        !layout(index,expected)) return R2_CI_EXT_AUDIT_ERROR;
    *advanced=1;return audit.result;
}
static inline R2CIExtendedAuditResult r2_ci_extended_audit_durable_owned_tx(
    sqlite3 *work,sqlite3 *index,const R2CICoordinator *binding,int64_t thread,int64_t version,
    R2CIIndexBinding layout,const void *expected,const R2CIIndexTokens *projected,const unsigned char *placement,int mode,int *advanced)
{return r2_ci_extended_audit_durable_owned_snapshot_tx(work,index,binding,thread,version,
    layout,expected,projected,placement,mode,advanced,NULL,NULL);}
static inline R2CIExtendedAuditResult r2_ci_extended_audit_durable_shared_tx(
    sqlite3 *db,const R2CICoordinator *binding,int64_t thread,int64_t version,
    R2CIIndexBinding layout,const void *expected,int *advanced)
{return r2_ci_extended_audit_durable_owned_tx(db,db,binding,thread,version,layout,expected,NULL,NULL,R2_CI_EXT_AUDIT_SHARED,advanced);}
#endif
