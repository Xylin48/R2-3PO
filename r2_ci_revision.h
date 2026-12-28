#ifndef R2_CI_REVISION_H
#define R2_CI_REVISION_H

#include "r2_ci_resolve.h"
#include <float.h>
#include <openssl/evp.h>

#define R2_CI_DIGEST_BYTES 32
#define R2_CI_DIGEST_FORMAT 1

/* Versioned canonical encoding: unsigned big-endian 64-bit scalars,
 * explicit type tags and lengths, exact selected field bytes. No struct
 * padding, native byte order, timestamp-only comparison or raw prose copy.
 * SHA-256 equality is a fingerprint, not proof of occurrence identity.
 * The adapter field order is part of this format; bump on incompatible changes. */
static inline int r2_ci_digest_u64(EVP_MD_CTX *ctx,uint64_t n)
{
    unsigned char b[8];
    for (size_t i=0;i<8;i++) b[7-i]=(unsigned char)(n>>(i*8));
    return EVP_DigestUpdate(ctx,b,sizeof(b))==1;
}

static inline int r2_ci_digest_record(const R2EvidenceKey *key,const R2EvidenceRecord *r,
    unsigned char out[R2_CI_DIGEST_BYTES])
{
    if (!out) return -1;
    memset(out,0,R2_CI_DIGEST_BYTES);
    if (!r2_evidence_key_valid(key) || !r2_evidence_record_valid(r) ||
        key->owner!=r->owner || key->id!=r->id) return -1;
    _Static_assert(sizeof(double)==8 && DBL_MANT_DIG==53 && DBL_MAX_EXP==1024,
                   "revision format requires binary64 doubles");
    EVP_MD_CTX *ctx=EVP_MD_CTX_new();
    if (!ctx) return -1;
    int ok=EVP_DigestInit_ex(ctx,EVP_sha256(),NULL)==1 &&
        r2_ci_digest_u64(ctx,R2_CI_DIGEST_FORMAT) &&
        EVP_DigestUpdate(ctx,key->generation.bytes,R2_EVIDENCE_GENERATION_BYTES)==1 &&
        r2_ci_digest_u64(ctx,key->owner) && r2_ci_digest_u64(ctx,(uint64_t)key->id) &&
        r2_ci_digest_u64(ctx,r->field_count);
    for (size_t i=0;ok && i<r->field_count;i++) {
        const R2EvidenceField *f=&r->fields[i];
        ok=r2_ci_digest_u64(ctx,f->type);
        if (!ok) break;
        switch (f->type) {
            case R2_EVIDENCE_NULL:break;
            case R2_EVIDENCE_INTEGER:ok=r2_ci_digest_u64(ctx,(uint64_t)f->integer);break;
            case R2_EVIDENCE_REAL:{uint64_t bits;memcpy(&bits,&f->real,sizeof(bits));ok=r2_ci_digest_u64(ctx,bits);break;}
            case R2_EVIDENCE_TEXT:
            case R2_EVIDENCE_BLOB:
                ok=r2_ci_digest_u64(ctx,f->length) && EVP_DigestUpdate(ctx,f->bytes,f->length)==1;break;
            default:ok=0;break;
        }
    }
    unsigned int n=0;
    if (ok) ok=EVP_DigestFinal_ex(ctx,out,&n)==1 && n==R2_CI_DIGEST_BYTES;
    EVP_MD_CTX_free(ctx);
    if (!ok) memset(out,0,R2_CI_DIGEST_BYTES);
    return ok?0:-1;
}

typedef enum {R2_CI_REV_UNKNOWN=0,R2_CI_REV_PRESENT=1,R2_CI_REV_MISSING=2} R2CIRevisionState;
typedef struct {
    R2EvidenceKey key;
    int64_t observation,revision;
    R2CIResolution status;
    R2CIRevisionState known;
    unsigned char digest[R2_CI_DIGEST_BYTES];
} R2CIRevision;

/* Independent registry permits activity anchors without migrating ci_ref's
 * original owner constraints. Retain latest known fingerprint only. A missing
 * source is not an authorized deletion; retention/purge policy is separate. */
static inline int r2_ci_revision_init(sqlite3 *db)
{
    if (!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_source_revision("
        "generation BLOB NOT NULL CHECK(typeof(generation)='blob' AND length(generation)=16 AND generation<>zeroblob(16)),"
        "owner INTEGER NOT NULL CHECK(owner BETWEEN 1 AND 7),native_id INTEGER NOT NULL CHECK(native_id>0),"
        "observation INTEGER NOT NULL CHECK(observation>0),revision INTEGER NOT NULL CHECK(revision>=0 AND revision<=observation),"
        "status INTEGER NOT NULL CHECK(status BETWEEN 1 AND 6),known INTEGER NOT NULL CHECK(known IN(0,1,2)),"
        "format INTEGER NOT NULL CHECK(format=1),digest BLOB,"
        "CHECK((known=0 AND revision=0) OR (known<>0 AND revision>0)),"
        "CHECK((known=1 AND typeof(digest)='blob' AND length(digest)=32) OR (known<>1 AND digest IS NULL)),"
        "CHECK((status<>1 OR known=1) AND (status<>2 OR known=2)),"
        "PRIMARY KEY(generation,owner,native_id));",NULL,NULL,NULL)==SQLITE_OK;
    sqlite3_stmt *st=NULL;
    if (ok) ok=sqlite3_prepare_v2(db,"SELECT observation,revision,status,known,format,digest FROM main.ci_source_revision LIMIT 0;",-1,&st,NULL)==SQLITE_OK;
    if (sqlite3_finalize(st)!=SQLITE_OK) ok=0;
    return r2_ci_finish(db,ok);
}

static inline int r2_ci_revision_read_prepare(sqlite3 *db,sqlite3_stmt **st)
{
    return sqlite3_prepare_v2(db,"SELECT observation,revision,status,known,format,digest FROM main.ci_source_revision WHERE generation=?1 AND owner=?2 AND native_id=?3;",-1,st,NULL);
}

static inline int r2_ci_revision_read_statement(sqlite3_stmt *st,const R2EvidenceKey *key,R2CIRevision *out)
{
    *out=(R2CIRevision){0};
    int rc=r2_ci_bind_key(st,key);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    R2CIRevision v={.key=*key};
    if (found) {
        int ok=1;
        for (int i=0;i<5;i++) if (sqlite3_column_type(st,i)!=SQLITE_INTEGER) ok=0;
        v.observation=sqlite3_column_int64(st,0);v.revision=sqlite3_column_int64(st,1);
        sqlite3_int64 status=sqlite3_column_int64(st,2),known=sqlite3_column_int64(st,3);
        ok=ok && status>=R2_CI_RESOLVED && status<=R2_CI_INVALID &&
            known>=R2_CI_REV_UNKNOWN && known<=R2_CI_REV_MISSING;
        if(ok) {v.status=(R2CIResolution)status;v.known=(R2CIRevisionState)known;}
        ok=ok && v.observation>0 && v.revision>=0 && v.revision<=v.observation &&
            ((v.known==R2_CI_REV_UNKNOWN)==(v.revision==0)) &&
            (v.status!=R2_CI_RESOLVED || v.known==R2_CI_REV_PRESENT) &&
            (v.status!=R2_CI_MISSING || v.known==R2_CI_REV_MISSING) && sqlite3_column_int64(st,4)==R2_CI_DIGEST_FORMAT;
        if (v.known==R2_CI_REV_PRESENT) {
            const void *b=sqlite3_column_type(st,5)==SQLITE_BLOB && sqlite3_column_bytes(st,5)==R2_CI_DIGEST_BYTES?sqlite3_column_blob(st,5):NULL;
            if (b) memcpy(v.digest,b,sizeof(v.digest));else ok=0;
        } else if (sqlite3_column_type(st,5)!=SQLITE_NULL) ok=0;
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if (rc!=SQLITE_DONE) return -1;
    if (found) *out=v;
    return found;
}

/* The statement belongs to the caller's current snapshot and is
 * re-bound for every exact key. No result is retained between visits. */
static inline int r2_ci_revision_read_again(sqlite3_stmt *st,const R2EvidenceKey *key,R2CIRevision *out)
{
    const int found=r2_ci_revision_read_statement(st,key,out);
    const int reset=sqlite3_reset(st),clear=sqlite3_clear_bindings(st);
    if(reset!=SQLITE_OK || clear!=SQLITE_OK) {
        *out=(R2CIRevision){0};
        return -1;
    }
    return found;
}

static inline int r2_ci_revision_read_tx(sqlite3 *db,const R2EvidenceKey *key,R2CIRevision *out)
{
    *out=(R2CIRevision){0};
    sqlite3_stmt *st=NULL;
    int found=r2_ci_revision_read_prepare(db,&st)==SQLITE_OK?
        r2_ci_revision_read_statement(st,key,out):-1;
    if(sqlite3_finalize(st)!=SQLITE_OK) {
        *out=(R2CIRevision){0};
        return -1;
    }
    return found;
}

static inline int r2_ci_revision_read(sqlite3 *db,const R2EvidenceKey *key,R2CIRevision *out)
{
    if (!out) return -1;
    *out=(R2CIRevision){0};
    if (!db || !r2_evidence_key_valid(key) || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db)) return -1;
    return r2_ci_revision_read_tx(db,key,out);
}

/* 0 recorded observation, 1 concurrent refresh won (retry from source),
 * -1 failure. No destination transaction is held while reading an owner.
 * Only resolved/missing observations change the content revision. Temporary
 * unavailability, malformed data or another generation do not erase it.
 * Return the exact payload associated with a committed resolved receipt.
 * This detects competing refreshes, not unobserved source changes or restores. */

/* A nonlegacy layout predicate must validate the actual role inside the
 * same SQLite snapshot as the read. NULL keeps the original physical
 * readiness path. The predicate must not open or finish transactions. */
static inline int r2_ci_revision_read_using(sqlite3 *db,const R2EvidenceKey *key,
    R2CIIndexBinding layout,const void *layout_expected,R2CIRevision *out)
{
    if(!layout) return r2_ci_revision_read(db,key,out);
    if(!out) return -1;
    *out=(R2CIRevision){0};
    if(!db || !r2_evidence_key_valid(key) || !sqlite3_get_autocommit(db) ||
        sqlite3_exec(db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    R2CIRevision value={0};
    int found=layout(db,layout_expected)?r2_ci_revision_read_tx(db,key,&value):-1;
    if(r2_ci_finish(db,found>=0)) return -1;
    if(found==1) *out=value;
    return found;
}

/* Publish the already validated revision inside the owner's transaction. */
static inline int r2_ci_revision_store_tx(sqlite3 *db,const R2CIRevision *next,R2CIRevision *receipt)
{
    if (!db || !next || !receipt || sqlite3_get_autocommit(db)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_source_revision(generation,owner,native_id,observation,revision,status,known,format,digest) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,1,?8) ON CONFLICT(generation,owner,native_id) DO UPDATE SET "
        "observation=excluded.observation,revision=excluded.revision,status=excluded.status,known=excluded.known,digest=excluded.digest;",-1,&st,NULL);
    if (rc==SQLITE_OK) rc=r2_ci_bind_key(st,&next->key);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,next->observation);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,next->revision);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,6,next->status);
    if (rc==SQLITE_OK) rc=sqlite3_bind_int(st,7,next->known);
    if (rc==SQLITE_OK) rc=next->known==R2_CI_REV_PRESENT?sqlite3_bind_blob(st,8,next->digest,sizeof(next->digest),SQLITE_TRANSIENT):sqlite3_bind_null(st,8);
    if (rc==SQLITE_OK) rc=sqlite3_step(st);
    int ok=sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1;
    if (ok) ok=r2_ci_revision_read_tx(db,&next->key,receipt)==1 && receipt->observation==next->observation &&
        receipt->revision==next->revision && receipt->status==next->status && receipt->known==next->known && !memcmp(receipt->digest,next->digest,sizeof(next->digest));
    return ok?0:-1;
}

typedef struct {
    R2CIRevision prior,next;
    int found;
} R2CIRevisionPlan;

/* Read the native owner before opening the authoritative write. The
 * returned page belongs to the caller until the proposal is used or discarded. */
static inline int r2_ci_revision_prepare_using(sqlite3 *db,const R2EvidenceKey *key,
    R2CISourceReader read,void *context,R2CIIndexBinding layout,const void *layout_expected,
    R2CIRevisionPlan *plan,R2EvidenceScopedPage *payload)
{
    if(!plan || !payload) return -1;
    *plan=(R2CIRevisionPlan){0};*payload=(R2EvidenceScopedPage){0};
    R2CIRevision old={0};
    int found=r2_ci_revision_read_using(db,key,layout,layout_expected,&old);
    if (found<0 || !read || old.observation==INT64_MAX) return -1;
    R2CIRevision next=old;
    next.key=*key;
    next.observation++;
    next.status=r2_ci_resolve_key(read,context,key,payload);
    int changed=0;
    if (next.status==R2_CI_RESOLVED) {
        unsigned char digest[R2_CI_DIGEST_BYTES];
        if (r2_ci_digest_record(key,payload->page.records,digest)) goto fail;
        changed=old.known!=R2_CI_REV_PRESENT || memcmp(old.digest,digest,sizeof(digest));
        next.known=R2_CI_REV_PRESENT;memcpy(next.digest,digest,sizeof(digest));
    } else if (next.status==R2_CI_MISSING) {
        changed=old.known!=R2_CI_REV_MISSING;
        next.known=R2_CI_REV_MISSING;memset(next.digest,0,sizeof(next.digest));
    }
    if (changed) {if (next.revision==INT64_MAX) goto fail;next.revision++;}
    *plan=(R2CIRevisionPlan){.prior=old,.next=next,.found=found};
    return 0;
fail:
    r2_evidence_scoped_release(payload);return -1;
}

/* A competing publication invalidates the observed baseline. Do not
 * install the old read over a newer source receipt. */
static inline int r2_ci_revision_apply_tx(sqlite3 *db,const R2CIRevisionPlan *plan,
    R2CIIndexBinding layout,const void *layout_expected,R2CIIndexBinding bound,
    const void *expected,R2CIRevision *receipt)
{
    if(!db || !plan || !receipt || sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE ||
        !r2_evidence_key_valid(&plan->next.key) ||
        (plan->found!=0 && plan->found!=1) || plan->prior.observation<0 || plan->prior.observation==INT64_MAX ||
        plan->next.observation!=plan->prior.observation+1 ||
        (plan->found && !r2_evidence_key_equal(&plan->prior.key,&plan->next.key))) return -1;
    R2CIRevision current={0};int now=r2_ci_revision_read_tx(db,&plan->next.key,&current);
    if(now<0 || (layout && !layout(db,layout_expected)) || (bound && !bound(db,expected))) return -1;
    const R2CIRevision *prior=&plan->prior;
    if(now!=plan->found || (now && (current.observation!=prior->observation ||
        current.revision!=prior->revision || current.status!=prior->status || current.known!=prior->known ||
        memcmp(current.digest,prior->digest,sizeof(current.digest))))) return 1;
    return !r2_ci_revision_store_tx(db,&plan->next,receipt) &&
        (!layout || layout(db,layout_expected)) && (!bound || bound(db,expected))?0:-1;
}

static inline int r2_ci_revision_refresh_using_mode(sqlite3 *db,const R2EvidenceKey *key,
    R2CISourceReader read,void *context,R2CIIndexBinding layout,const void *layout_expected,
    R2CIIndexBinding bound,const void *expected,int retry_unavailable,R2CIRevision *out,R2EvidenceScopedPage *payload)
{
    if(!out || !payload) return -1;
    *out=(R2CIRevision){0};
    R2CIRevisionPlan plan={0};
    if(r2_ci_revision_prepare_using(db,key,read,context,layout,layout_expected,&plan,payload)) return -1;
    if(retry_unavailable && plan.next.status==R2_CI_UNAVAILABLE) {
        r2_evidence_scoped_release(payload);
        return 1;
    }
    int rc=-1;
    R2CIRevision receipt={0};
    if(sqlite3_get_autocommit(db) && sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)==SQLITE_OK) {
        rc=r2_ci_revision_apply_tx(db,&plan,layout,layout_expected,bound,expected,&receipt);
        int finish=r2_ci_finish(db,rc==0);
        if(rc==0 && finish) rc=-1;
    }
    if(rc) r2_evidence_scoped_release(payload);
    else *out=receipt;
    return rc;
}

static inline int r2_ci_revision_refresh_using(sqlite3 *db,const R2EvidenceKey *key,
    R2CISourceReader read,void *context,R2CIIndexBinding layout,const void *layout_expected,
    R2CIIndexBinding bound,const void *expected,R2CIRevision *out,R2EvidenceScopedPage *payload)
{
    return r2_ci_revision_refresh_using_mode(db,key,read,context,layout,layout_expected,bound,expected,0,out,payload);
}

static inline int r2_ci_revision_refresh_bound(sqlite3 *db,const R2EvidenceKey *key,
    R2CISourceReader read,void *context,R2CIIndexBinding bound,
    const void *expected,R2CIRevision *out,R2EvidenceScopedPage *payload)
{
    return r2_ci_revision_refresh_using(db,key,read,context,NULL,NULL,bound,expected,out,payload);
}

static inline int r2_ci_revision_refresh(sqlite3 *db,const R2EvidenceKey *key,
    R2CISourceReader read,void *context,R2CIRevision *out,R2EvidenceScopedPage *payload)
{
    return r2_ci_revision_refresh_bound(db,key,read,context,NULL,NULL,out,payload);
}

/* Match an observed content revision, not current physical world state.
 * A new source read is required before treating the receipt as fresh. */
static inline int r2_ci_revision_matches(const R2CIRevision *a,const R2CIRevision *b)
{
    return a && b && a->status==R2_CI_RESOLVED && b->status==R2_CI_RESOLVED &&
        a->known==R2_CI_REV_PRESENT && b->known==R2_CI_REV_PRESENT && a->revision>0 &&
        a->revision==b->revision && r2_evidence_key_equal(&a->key,&b->key) && !memcmp(a->digest,b->digest,sizeof(a->digest));
}


/* A later resolved receipt for the same key must preserve content
 * revision order as well as observation order. Each observation can
 * advance the revision at most once. This detects known regressions
 * and equal-revision forks, not arbitrary divergent higher revisions. */
static inline int r2_ci_revision_continues(const R2CIRevision *saved,const R2CIRevision *current)
{
    if(!saved || !current || saved->status!=R2_CI_RESOLVED || current->status!=R2_CI_RESOLVED ||
        saved->known!=R2_CI_REV_PRESENT || current->known!=R2_CI_REV_PRESENT ||
        saved->revision<=0 || saved->observation<saved->revision ||
        current->revision<saved->revision || current->observation<saved->observation ||
        !r2_evidence_key_valid(&saved->key) || !r2_evidence_key_equal(&saved->key,&current->key)) return 0;
    if(current->revision==saved->revision) return r2_ci_revision_matches(saved,current);
    return current->revision-saved->revision<=current->observation-saved->observation;
}

#endif
