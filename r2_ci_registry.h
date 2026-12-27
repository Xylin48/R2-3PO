#ifndef R2_CI_REGISTRY_H
#define R2_CI_REGISTRY_H

#include "r2_ci_revision.h"

/* Capabilities of the compiled adapter, not authorization or an assertion
 * that its source is available. No owner path or executable SQL is stored. */
enum { R2_CI_CAP_EXACT=1, R2_CI_CAP_PAGE=2, R2_CI_CAP_REVISION=4,
    R2_CI_CAP_NATIVE_REFS=8, R2_CI_CAP_BOUNDS=16, R2_CI_CAP_BUNDLE=32 };
static inline unsigned r2_ci_registry_caps(R2EvidenceOwner owner)
{
    if (!r2_evidence_field_count(owner)) return 0;
    unsigned caps=R2_CI_CAP_EXACT|R2_CI_CAP_PAGE|R2_CI_CAP_REVISION|R2_CI_CAP_NATIVE_REFS;
    if (owner==R2_EVIDENCE_LIFE_LOG || owner==R2_EVIDENCE_LIFE_LINK || owner==R2_EVIDENCE_ACTIVITY) caps|=R2_CI_CAP_BOUNDS;
    if (owner==R2_EVIDENCE_LIFE_LINK || owner==R2_EVIDENCE_ACTIVITY) caps|=R2_CI_CAP_BUNDLE;
    return caps;
}

typedef struct {
    R2EvidenceOwner owner;
    int64_t observation;
    R2CIResolution status;
    R2EvidenceGeneration last_generation;
} R2CIRegistryOwner;

/* Additive catalog beside canonical source revision records. No competing
 * source identity registry. A probe failure retains the last known token. */
static inline int r2_ci_registry_init(sqlite3 *db)
{
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,"CREATE TABLE IF NOT EXISTS main.ci_owner_probe("
        "owner INTEGER PRIMARY KEY CHECK(owner BETWEEN 1 AND 7),"
        "observation INTEGER NOT NULL CHECK(observation>0),"
        "status INTEGER NOT NULL CHECK(status IN(1,3,5,6)),"
        "generation BLOB CHECK(generation IS NULL OR (typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16))),"
        "CHECK(status<>1 OR generation IS NOT NULL));",NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if (ok) ok=sqlite3_prepare_v2(db,"SELECT owner,observation,status,generation FROM main.ci_owner_probe LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if (sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(db,ok);
}

static inline int r2_ci_registry_read_tx(sqlite3 *db,R2EvidenceOwner owner,R2CIRegistryOwner *out)
{
    *out=(R2CIRegistryOwner){0};sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"SELECT observation,status,generation FROM main.ci_owner_probe WHERE owner=?1;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,owner);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;R2CIRegistryOwner v={.owner=owner};
    if (found) {
        v.observation=sqlite3_column_int64(st,0);
        sqlite3_int64 status=sqlite3_column_int64(st,1);
        int ok=sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,1)==SQLITE_INTEGER && v.observation>0 &&
            (status==R2_CI_RESOLVED || status==R2_CI_UNENROLLED || status==R2_CI_UNAVAILABLE || status==R2_CI_INVALID);
        if(ok) v.status=(R2CIResolution)status;
        if (sqlite3_column_type(st,2)!=SQLITE_NULL) {
            const void *g=sqlite3_column_type(st,2)==SQLITE_BLOB && sqlite3_column_bytes(st,2)==16?sqlite3_column_blob(st,2):NULL;
            if (g) memcpy(v.last_generation.bytes,g,16);else ok=0;
            ok=ok && r2_evidence_generation_valid(&v.last_generation);
        } else if (v.status==R2_CI_RESOLVED) ok=0;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if (sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if (found) *out=v;
    return found;
}

static inline int r2_ci_registry_read(sqlite3 *db,R2EvidenceOwner owner,R2CIRegistryOwner *out)
{
    if (!out) return -1;
    *out=(R2CIRegistryOwner){0};
    if (!db || !r2_ci_registry_caps(owner) || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db)) return -1;
    return r2_ci_registry_read_tx(db,owner,out);
}

/* Read an empty native range to check schema preparation and generation.
 * Never enroll, enumerate history, or hold a destination lock over owner
 * access. 0 recorded, 1 competing probe won, -1 error. Availability is
 * observed at probe time, not a promise of current source health. */
static inline int r2_ci_registry_read_using(sqlite3 *db,R2EvidenceOwner owner,R2CIIndexBinding layout,
    const void *layout_expected,R2CIRegistryOwner *out)
{
    if(!layout) return r2_ci_registry_read(db,owner,out);
    if(!out) return -1;
    *out=(R2CIRegistryOwner){0};
    if(!db || !r2_ci_registry_caps(owner) || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIRegistryOwner value={0};
    int found=layout(db,layout_expected)?r2_ci_registry_read_tx(db,owner,&value):-1;
    if(r2_ci_finish(db,found>=0)) return -1;
    if(found==1) *out=value;
    return found;
}

/* Publish the already validated observation inside the owner's transaction. */
static inline int r2_ci_registry_store_tx(sqlite3 *db,const R2CIRegistryOwner *next,R2CIRegistryOwner *receipt)
{
    if (!db || !next || !receipt || sqlite3_get_autocommit(db)) return -1;
    sqlite3_stmt *st=NULL;int rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_owner_probe VALUES(?1,?2,?3,?4) ON CONFLICT(owner) DO UPDATE SET observation=excluded.observation,status=excluded.status,generation=excluded.generation;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,1,next->owner);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,2,next->observation);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,3,next->status);
    if (rc==SQLITE_OK) rc=r2_evidence_generation_valid(&next->last_generation)?sqlite3_bind_blob(st,4,next->last_generation.bytes,16,SQLITE_TRANSIENT):sqlite3_bind_null(st,4);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if (ok) ok=r2_ci_registry_read_tx(db,next->owner,receipt)==1 && receipt->observation==next->observation && receipt->status==next->status && !memcmp(receipt->last_generation.bytes,next->last_generation.bytes,16);
    return ok?0:-1;
}

typedef struct {
    R2CIRegistryOwner prior,next;
    int found;
} R2CIRegistryPlan;

static inline int r2_ci_registry_prepare_using(sqlite3 *db,R2EvidenceOwner owner,R2CISourceReader read,void *ctx,
    R2CIIndexBinding layout,const void *layout_expected,R2CIRegistryPlan *plan)
{
    if(!plan) return -1;
    *plan=(R2CIRegistryPlan){0};
    R2CIRegistryOwner old={0};
    int found=r2_ci_registry_read_using(db,owner,layout,layout_expected,&old);
    if (found<0 || !read || old.observation==INT64_MAX) return -1;
    R2CIRegistryOwner next=old;next.owner=owner;next.observation++;
    R2EvidenceScopedPage p={0};int rc=read(ctx,owner,0,0,1,&p);
    if (rc==1) next.status=R2_CI_UNENROLLED;
    else if (rc) next.status=R2_CI_UNAVAILABLE;
    else if (!r2_evidence_generation_valid(&p.generation) || p.page.count || p.page.has_more || p.page.next_after_id) next.status=R2_CI_INVALID;
    else {next.status=R2_CI_RESOLVED;next.last_generation=p.generation;}
    r2_evidence_scoped_release(&p);
    *plan=(R2CIRegistryPlan){.prior=old,.next=next,.found=found};
    return 0;
}

static inline int r2_ci_registry_apply_tx(sqlite3 *db,const R2CIRegistryPlan *plan,R2CIIndexBinding layout,
    const void *layout_expected,R2CIIndexBinding bound,const void *expected,R2CIRegistryOwner *receipt)
{
    if(!db || !plan || !receipt || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE ||
        !r2_ci_registry_caps(plan->next.owner) ||
        (plan->found!=0 && plan->found!=1) || plan->prior.observation<0 || plan->prior.observation==INT64_MAX ||
        plan->next.observation!=plan->prior.observation+1 ||
        (plan->found && plan->prior.owner!=plan->next.owner)) return -1;
    R2CIRegistryOwner current={0};int now=r2_ci_registry_read_tx(db,plan->next.owner,&current);
    if(now<0 || (layout && !layout(db,layout_expected)) || (bound && !bound(db,expected))) return -1;
    const R2CIRegistryOwner *prior=&plan->prior;
    if(now!=plan->found || (now && (current.observation!=prior->observation || current.status!=prior->status ||
        memcmp(current.last_generation.bytes,prior->last_generation.bytes,16)))) return 1;
    return !r2_ci_registry_store_tx(db,&plan->next,receipt) &&
        (!layout || layout(db,layout_expected)) && (!bound || bound(db,expected))?0:-1;
}

static inline int r2_ci_registry_probe_using_mode(sqlite3 *db,R2EvidenceOwner owner,R2CISourceReader read,void *ctx,
    R2CIIndexBinding layout,const void *layout_expected,
    R2CIIndexBinding bound,const void *expected,int retry_unavailable,R2CIRegistryOwner *out)
{
    if(!out) return -1;
    *out=(R2CIRegistryOwner){0};
    R2CIRegistryPlan plan={0};
    if(r2_ci_registry_prepare_using(db,owner,read,ctx,layout,layout_expected,&plan)) return -1;
    if(retry_unavailable && plan.next.status==R2_CI_UNAVAILABLE) return 1;
    if(!sqlite3_get_autocommit(db) || sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIRegistryOwner receipt={0};
    int rc=r2_ci_registry_apply_tx(db,&plan,layout,layout_expected,bound,expected,&receipt);
    int finish=r2_ci_finish(db,rc==0);
    if(rc==0 && finish) return -1;
    if(!rc) *out=receipt;
    return rc;
}

static inline int r2_ci_registry_probe_using(sqlite3 *db,R2EvidenceOwner owner,R2CISourceReader read,void *ctx,
    R2CIIndexBinding layout,const void *layout_expected,
    R2CIIndexBinding bound,const void *expected,R2CIRegistryOwner *out)
{
    return r2_ci_registry_probe_using_mode(db,owner,read,ctx,layout,layout_expected,bound,expected,0,out);
}

static inline int r2_ci_registry_probe_bound(sqlite3 *db,R2EvidenceOwner owner,R2CISourceReader read,void *ctx,
    R2CIIndexBinding bound,const void *expected,R2CIRegistryOwner *out)
{
    return r2_ci_registry_probe_using(db,owner,read,ctx,NULL,NULL,bound,expected,out);
}

static inline int r2_ci_registry_probe(sqlite3 *db,R2EvidenceOwner owner,R2CISourceReader read,void *ctx,R2CIRegistryOwner *out)
{
    return r2_ci_registry_probe_bound(db,owner,read,ctx,NULL,NULL,out);
}

/* Compare a dependency receipt to the latest observed owner generation
 * and exact record revision. A catalog entry never substitutes for fresh
 * owner resolution. No mutation or new source identity. */
/* The optional rows must have been read in this same owned transaction,
 * with no owner/revision change between the read and dependency check.
 * Borrowed reads outside a transaction always use fresh SQL. */
static inline R2CIResolution r2_ci_registry_dependency_read_tx(sqlite3 *db,const R2CIRevision *expected,
    const R2CIRegistryOwner *owner_read,const R2CIRevision *revision_read)
{
    if (!expected || !r2_evidence_key_valid(&expected->key) || expected->status!=R2_CI_RESOLVED ||
        expected->known!=R2_CI_REV_PRESENT || expected->revision<=0 || expected->observation<expected->revision) return R2_CI_INVALID;
    if(!db) return R2_CI_INVALID;
    int owned=(owner_read || revision_read) && sqlite3_txn_state(db,"main")!=SQLITE_TXN_NONE && !sqlite3_get_autocommit(db);
    R2CIRegistryOwner owner={0};
    if(!owned || !owner_read || owner_read->owner!=expected->key.owner) {
        int n=r2_ci_registry_read_tx(db,expected->key.owner,&owner);
        if(n<0) return R2_CI_INVALID;
        if(!n) return R2_CI_NOT_REQUESTED;
        owner_read=&owner;
    }
    if(owner_read->status!=R2_CI_RESOLVED) return owner_read->status;
    if(memcmp(owner_read->last_generation.bytes,expected->key.generation.bytes,16)) return R2_CI_GENERATION_CHANGED;
    R2CIRevision current={0};
    if(!owned || !revision_read || !r2_evidence_key_equal(&revision_read->key,&expected->key)) {
        int n=r2_ci_revision_read_tx(db,&expected->key,&current);
        if(n<0) return R2_CI_INVALID;
        if(!n) return R2_CI_NOT_REQUESTED;
        revision_read=&current;
    }
    if(revision_read->status!=R2_CI_RESOLVED) return revision_read->status;
    return r2_ci_revision_matches(expected,revision_read) && expected->observation<=revision_read->observation?
        R2_CI_RESOLVED:R2_CI_INVALID;
}

static inline R2CIResolution r2_ci_registry_dependency_tx(sqlite3 *db,const R2CIRevision *expected)
{return r2_ci_registry_dependency_read_tx(db,expected,NULL,NULL);}

#define R2_CI_DEPENDENCY_MAX 64
/* One consistent index snapshot for a bounded group of dependencies.
 * Returns observed statuses only; fresh source reads remain mandatory. */
static inline int r2_ci_registry_dependencies_using(sqlite3 *db,const R2CIRevision *refs,size_t count,
    R2CIIndexBinding layout,const void *layout_expected,R2CIResolution *out)
{
    if (!out || count>R2_CI_DEPENDENCY_MAX) return -1;
    for (size_t i=0;i<count;i++) out[i]=R2_CI_NOT_REQUESTED;
    if (!db || !refs || !count || !sqlite3_get_autocommit(db) ||
        (!layout && !r2_ci_schema_ready(db)) || sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    if(layout && !layout(db,layout_expected)) return r2_ci_finish(db,0);
    R2CIResolution status[R2_CI_DEPENDENCY_MAX]={0};
    for (size_t i=0;i<count;i++) status[i]=r2_ci_registry_dependency_tx(db,&refs[i]);
    if (r2_ci_finish(db,1)) return -1;
    memcpy(out,status,count*sizeof(*out));return 0;
}

static inline int r2_ci_registry_dependencies(sqlite3 *db,const R2CIRevision *refs,size_t count,R2CIResolution *out)
{
    return r2_ci_registry_dependencies_using(db,refs,count,NULL,NULL,out);
}

#endif
