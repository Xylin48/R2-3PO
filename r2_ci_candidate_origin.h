#ifndef R2_CI_CANDIDATE_ORIGIN_H
#define R2_CI_CANDIDATE_ORIGIN_H
#include "r2_ci_candidate.h"

/* Original formation receipts are historical provenance, not support
 * counts. Older candidates have no recorded formation basis. Do not
 * invent one by treating the latest endpoint observation as its origin.
 * A candidate can be reached by more than one formation receipt after
 * a queue replacement. Select one deterministic recorded basis, not
 * an asserted chronological first or an additional independent vote. */
typedef enum {
    R2_CI_ORIGIN_NONE=0,R2_CI_ORIGIN_CURRENT,
    R2_CI_ORIGIN_CHANGED,R2_CI_ORIGIN_UNAVAILABLE
} R2CIOriginState;
typedef struct {
    R2CIOriginState state;
    R2EvidenceGeneration queue;
    int64_t offer;
    R2CIRevision endpoints[2];
    size_t offset[2],length[2];
} R2CIOriginReview;

static inline int r2_ci_candidate_origin_tx(sqlite3 *db,int64_t candidate,
    const R2EvidenceKey *a,const R2EvidenceKey *b,R2CIOriginReview *out)
{
    if(!out) return -1;
    *out=(R2CIOriginReview){0};
    if(!db || sqlite3_get_autocommit(db) || candidate<=0 ||
        !r2_evidence_key_valid(a) || !r2_evidence_key_valid(b)) return -1;
    int64_t exists=0;
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND name='ci_formation_result';",&exists)) return -1;
    if(!exists) return 0;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,
        "SELECT queue,offer,generation,prior_id,turn_id,prior_observation,prior_revision,prior_digest,"
        "turn_observation,turn_revision,turn_digest,prior_offset,prior_length,turn_offset,turn_length "
        "FROM main.ci_formation_result WHERE candidate=?1 ORDER BY queue,offer LIMIT 1;",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    R2CIOriginReview v={.state=R2_CI_ORIGIN_CURRENT};
    if(found) {
        const void *q=sqlite3_column_type(st,0)==SQLITE_BLOB && sqlite3_column_bytes(st,0)==16?sqlite3_column_blob(st,0):NULL;
        const void *g=sqlite3_column_type(st,2)==SQLITE_BLOB && sqlite3_column_bytes(st,2)==16?sqlite3_column_blob(st,2):NULL;
        v.offer=sqlite3_column_int64(st,1);
        int ok=q && g && sqlite3_column_type(st,1)==SQLITE_INTEGER && v.offer>0 &&
            a->owner==R2_EVIDENCE_LIFE_LOG && b->owner==R2_EVIDENCE_LIFE_LOG &&
            a->id<b->id && !memcmp(g,a->generation.bytes,16) && !memcmp(g,b->generation.bytes,16) &&
            sqlite3_column_type(st,3)==SQLITE_INTEGER && sqlite3_column_int64(st,3)==a->id &&
            sqlite3_column_type(st,4)==SQLITE_INTEGER && sqlite3_column_int64(st,4)==b->id;
        if(ok) {memcpy(v.queue.bytes,q,16);ok=r2_evidence_generation_valid(&v.queue);}
        for(size_t i=0;ok && i<2;i++) {
            int start=5+(int)i*3,span=11+(int)i*2;
            const void *digest=sqlite3_column_type(st,start+2)==SQLITE_BLOB && sqlite3_column_bytes(st,start+2)==32?sqlite3_column_blob(st,start+2):NULL;
            R2CIRevision *r=&v.endpoints[i];r->key=i?*b:*a;
            r->observation=sqlite3_column_int64(st,start);r->revision=sqlite3_column_int64(st,start+1);
            r->status=R2_CI_RESOLVED;r->known=R2_CI_REV_PRESENT;
            int64_t off=sqlite3_column_int64(st,span),len=sqlite3_column_int64(st,span+1);
            ok=digest && sqlite3_column_type(st,start)==SQLITE_INTEGER && sqlite3_column_type(st,start+1)==SQLITE_INTEGER &&
                r->revision>0 && r->observation>=r->revision &&
                sqlite3_column_type(st,span)==SQLITE_INTEGER && sqlite3_column_type(st,span+1)==SQLITE_INTEGER &&
                off>=0 && off<=1536 && len>0 && len<=512 && len<=1536-off;
            if(ok) {memcpy(r->digest,digest,32);v.offset[i]=(size_t)off;v.length[i]=(size_t)len;}
        }
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    for(size_t i=0;i<2;i++) {
        const R2CIRevision *r=&v.endpoints[i];
        R2CIRevision current={0};int n=r2_ci_revision_read_tx(db,&r->key,&current);
        if(n<0) return -1;
        R2CIResolution status=n?r2_ci_registry_dependency_tx(db,&current):R2_CI_NOT_REQUESTED;
        if(n && current.known!=R2_CI_REV_UNKNOWN &&
            (current.revision!=r->revision || current.known!=R2_CI_REV_PRESENT || memcmp(current.digest,r->digest,32)))
            v.state=R2_CI_ORIGIN_CHANGED;
        else if(status!=R2_CI_RESOLVED && v.state!=R2_CI_ORIGIN_CHANGED)
            v.state=R2_CI_ORIGIN_UNAVAILABLE;
    }
    *out=v;return 0;
}
#endif
