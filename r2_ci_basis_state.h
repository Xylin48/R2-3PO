#ifndef R2_CI_BASIS_STATE_H
#define R2_CI_BASIS_STATE_H
#include "r2_ci_candidate_origin.h"

/* A reaffirmation is a new attributed decision about an existing
 * proposal. The original formation receipt is never rewritten.
 * No support vote or native Life Log edge is created here. */
typedef struct {
    int64_t id;
    R2CIOriginState state;
    R2EvidenceGeneration workspace;
    int64_t thread,version;
    unsigned char reviewed[32];
    R2CIRevision endpoints[2];
    size_t offset[2],length[2];
} R2CIBasisReview;

static inline int r2_ci_basis_init(sqlite3 *db)
{
    if(!db || !sqlite3_get_autocommit(db) || !r2_ci_schema_ready(db) ||
        sqlite3_exec(db,"BEGIN IMMEDIATE;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    int ok=sqlite3_exec(db,
        "CREATE TABLE IF NOT EXISTS main.ci_basis_reaffirmation("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,candidate INTEGER NOT NULL REFERENCES ci_candidate(id),"
        "workspace BLOB NOT NULL CHECK(typeof(workspace)='blob' AND length(workspace)=16 AND workspace<>zeroblob(16)),"
        "thread INTEGER NOT NULL CHECK(thread>0),version INTEGER NOT NULL CHECK(version>0),"
        "reviewed BLOB NOT NULL CHECK(typeof(reviewed)='blob' AND length(reviewed)=32),"
        "subject INTEGER NOT NULL REFERENCES ci_ref(id),object INTEGER NOT NULL REFERENCES ci_ref(id),"
        "subject_observation INTEGER NOT NULL,subject_revision INTEGER NOT NULL CHECK(subject_revision>0 AND subject_observation>=subject_revision),"
        "subject_digest BLOB NOT NULL CHECK(typeof(subject_digest)='blob' AND length(subject_digest)=32),"
        "subject_offset INTEGER NOT NULL CHECK(subject_offset BETWEEN 0 AND 1535),"
        "subject_length INTEGER NOT NULL CHECK(subject_length BETWEEN 1 AND 512 AND subject_length<=1536-subject_offset),"
        "object_observation INTEGER NOT NULL,object_revision INTEGER NOT NULL CHECK(object_revision>0 AND object_observation>=object_revision),"
        "object_digest BLOB NOT NULL CHECK(typeof(object_digest)='blob' AND length(object_digest)=32),"
        "object_offset INTEGER NOT NULL CHECK(object_offset BETWEEN 0 AND 1535),"
        "object_length INTEGER NOT NULL CHECK(object_length BETWEEN 1 AND 512 AND object_length<=1536-object_offset),"
        "UNIQUE(workspace,thread,version),CHECK(subject<>object));"
        "CREATE INDEX IF NOT EXISTS main.ci_basis_candidate ON ci_basis_reaffirmation(candidate,id DESC);",
        NULL,NULL,NULL)==SQLITE_OK;
    return r2_ci_finish(db,ok);
}

/* Read the latest explicit basis, not the latest currently convenient
 * basis. A changed latest receipt cannot silently revive an old one. */
static inline int r2_ci_basis_read_tx(sqlite3 *db,int64_t candidate,
    const R2EvidenceKey *a,const R2EvidenceKey *b,R2CIBasisReview *out)
{
    if(!out) return -1;
    *out=(R2CIBasisReview){0};
    if(!db || sqlite3_get_autocommit(db) || candidate<=0 ||
        !r2_evidence_key_valid(a) || !r2_evidence_key_valid(b)) return -1;
    int64_t exists=0;
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_basis_reaffirmation';",&exists)) return -1;
    if(!exists) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT r.id,r.workspace,r.thread,r.version,r.reviewed,"
        "a.generation,a.owner,a.native_id,b.generation,b.owner,b.native_id,"
        "r.subject_observation,r.subject_revision,r.subject_digest,r.subject_offset,r.subject_length,"
        "r.object_observation,r.object_revision,r.object_digest,r.object_offset,r.object_length "
        "FROM main.ci_basis_reaffirmation r LEFT JOIN main.ci_ref a ON a.id=r.subject "
        "LEFT JOIN main.ci_ref b ON b.id=r.object WHERE r.candidate=?1 ORDER BY r.id DESC LIMIT 1;",
        -1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    R2CIBasisReview v={.state=R2_CI_ORIGIN_CURRENT};
    if(found) {
        R2EvidenceKey x={0},y={0};
        const void *w=sqlite3_column_type(st,1)==SQLITE_BLOB && sqlite3_column_bytes(st,1)==16?sqlite3_column_blob(st,1):NULL;
        const void *d=sqlite3_column_type(st,4)==SQLITE_BLOB && sqlite3_column_bytes(st,4)==32?sqlite3_column_blob(st,4):NULL;
        v.id=sqlite3_column_int64(st,0);v.thread=sqlite3_column_int64(st,2);v.version=sqlite3_column_int64(st,3);
        int ok=w && d && sqlite3_column_type(st,0)==SQLITE_INTEGER && sqlite3_column_type(st,2)==SQLITE_INTEGER &&
            sqlite3_column_type(st,3)==SQLITE_INTEGER && v.id>0 && v.thread>0 && v.version>0 &&
            !r2_ci_relation_key(st,5,&x) && !r2_ci_relation_key(st,8,&y) &&
            r2_evidence_key_equal(a,&x) && r2_evidence_key_equal(b,&y);
        if(ok) {
            memcpy(v.workspace.bytes,w,16);memcpy(v.reviewed,d,32);
            ok=r2_evidence_generation_valid(&v.workspace);
        }
        for(size_t i=0;ok && i<2;i++) {
            int col=11+(int)i*5;
            R2CIRevision *r=&v.endpoints[i];r->key=i?*b:*a;
            r->observation=sqlite3_column_int64(st,col);r->revision=sqlite3_column_int64(st,col+1);
            r->status=R2_CI_RESOLVED;r->known=R2_CI_REV_PRESENT;
            const void *digest=sqlite3_column_type(st,col+2)==SQLITE_BLOB && sqlite3_column_bytes(st,col+2)==32?sqlite3_column_blob(st,col+2):NULL;
            int64_t off=sqlite3_column_int64(st,col+3),len=sqlite3_column_int64(st,col+4);
            ok=digest && sqlite3_column_type(st,col)==SQLITE_INTEGER && sqlite3_column_type(st,col+1)==SQLITE_INTEGER &&
                sqlite3_column_type(st,col+3)==SQLITE_INTEGER && sqlite3_column_type(st,col+4)==SQLITE_INTEGER &&
                r->revision>0 && r->observation>=r->revision && off>=0 && off<1536 && len>0 && len<=512 && len<=1536-off;
            if(ok) {memcpy(r->digest,digest,32);v.offset[i]=(size_t)off;v.length[i]=(size_t)len;}
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    for(size_t i=0;i<2;i++) {
        R2CIRevision current={0};const R2CIRevision *r=&v.endpoints[i];
        int n=r2_ci_revision_read_tx(db,&r->key,&current);
        if(n<0) return -1;
        if(n && current.known!=R2_CI_REV_UNKNOWN &&
            (current.revision!=r->revision || current.known!=R2_CI_REV_PRESENT || memcmp(current.digest,r->digest,32)))
            v.state=R2_CI_ORIGIN_CHANGED;
        else if((!n || current.status!=R2_CI_RESOLVED ||
            r2_ci_registry_dependency_tx(db,&current)!=R2_CI_RESOLVED) && v.state!=R2_CI_ORIGIN_CHANGED)
            v.state=R2_CI_ORIGIN_UNAVAILABLE;
    }
    *out=v;return 1;
}
#endif
