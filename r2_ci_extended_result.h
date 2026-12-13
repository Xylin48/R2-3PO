#ifndef R2_CI_EXTENDED_RESULT_H
#define R2_CI_EXTENDED_RESULT_H
#include "r2_ci_extended_observation.h"
#include "r2_ci_extended_link_schema.h"

typedef struct {
    int64_t receipt,thread,version;
    unsigned char manifest[32],seal[32],operation[32];
    char note[R2_CI_THREAD_NOTE+1];
    size_t count;
    R2CIRevision sources[3];
} R2CIExtendedResultReceipt;

static inline int r2_ci_extended_result_init(sqlite3 *db)
{
    return r2_ci_extended_result_schema(db,R2_CI_STAGE_NAMES_LEGACY);
}
static inline int r2_ci_extended_slots(R2CIExtendedWire *w,R2CIExtendedResultReceipt *r)
{
    int64_t count=(int64_t)r->count;
    if(r2_ci_wire_number(w,&count) || count<1 || count>3) return -1;
    r->count=(size_t)count;
    for(size_t i=0;i<r->count;i++)
        if(r2_ci_wire_revision(w,&r->sources[i])) return -1;
    return 0;
}

/* Read the independently verified destination together with the original
 * decision and input slots. Works with no workspace connection. */
static inline int r2_ci_extended_result_read_named_tx(sqlite3 *db,R2CIStageNames names,
    const R2EvidenceGeneration *workspace,
    int64_t receipt,int64_t candidate,R2CIExtendedResultReceipt *out,R2CIExtendedStage *stage,
    R2CIExtendedManifestCursor *cursor,int64_t *result)
{
    if(names!=R2_CI_STAGE_NAMES_LEGACY && names!=R2_CI_STAGE_NAMES_INDEX) return -1;
    int64_t installed=0;
    if(r2_ci_scalar(db,"SELECT count(*) FROM main.sqlite_schema WHERE type='table' AND "
        "name='ci_extended_result_v1';",&installed)) return -1;
    if(!installed) return 0;
    sqlite3_stmt *st=NULL;
    const char *sql=workspace?
        "SELECT id,candidate,workspace,receipt,thread,version,manifest,seal,operation,note,slots "
        "FROM main.ci_extended_result_v1 WHERE workspace=?1 AND receipt=?2;":
        "SELECT id,candidate,workspace,receipt,thread,version,manifest,seal,operation,note,slots "
        "FROM main.ci_extended_result_v1 WHERE candidate=?1 ORDER BY id DESC LIMIT 1;";
    int rc=sqlite3_prepare_v2(db,sql,-1,&st,NULL);
    if(rc==SQLITE_OK) rc=workspace?sqlite3_bind_blob(st,1,workspace->bytes,16,SQLITE_STATIC):
        sqlite3_bind_int64(st,1,candidate);
    if(rc==SQLITE_OK && workspace) rc=sqlite3_bind_int64(st,2,receipt);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    int found=rc==SQLITE_ROW;
    R2CIExtendedResultReceipt r={0};R2EvidenceGeneration generation={0};
    int64_t id=0;
    if(found) {
        /* INTEGER/TEXT affinity does not enforce a stored type. Check
           before coercion, or a fractional identity can hash as its
           truncated original and authorize an invalid result replay. */
        int types=sqlite3_column_type(st,0)==SQLITE_INTEGER &&
            sqlite3_column_type(st,1)==SQLITE_INTEGER && sqlite3_column_type(st,3)==SQLITE_INTEGER &&
            sqlite3_column_type(st,4)==SQLITE_INTEGER && sqlite3_column_type(st,5)==SQLITE_INTEGER &&
            sqlite3_column_type(st,9)==SQLITE_TEXT;
        id=sqlite3_column_int64(st,0);r.receipt=sqlite3_column_int64(st,3);
        r.thread=sqlite3_column_int64(st,4);r.version=sqlite3_column_int64(st,5);
        const unsigned char *note=sqlite3_column_text(st,9);
        int n=sqlite3_column_bytes(st,9);
        R2CIExtendedWire slots={0};
        int ok=types && id>0 && sqlite3_column_int64(st,1)==candidate && note && n>0 &&
            (size_t)n<sizeof(r.note) && !memchr(note,0,(size_t)n) &&
            !r2_ci_extended_blob(st,2,generation.bytes,16) &&
            !r2_ci_extended_blob(st,6,r.manifest,32) && !r2_ci_extended_blob(st,7,r.seal,32) &&
            !r2_ci_extended_blob(st,8,r.operation,32) && !r2_ci_stage_wire_column(st,10,&slots) &&
            !r2_ci_extended_slots(&slots,&r) && slots.at==slots.limit;
        if(ok) memcpy(r.note,note,(size_t)n);
        rc=ok?sqlite3_step(st):SQLITE_ERROR;
    }
    if(sqlite3_finalize(st)!=SQLITE_OK || rc!=SQLITE_DONE) return -1;
    if(!found) return 0;
    int64_t position=0;int verified=0;
    unsigned char hash[32];
    if(r2_ci_stage_load_named(db,names,r.manifest,stage)!=1 || !stage->sealed || r2_ci_stage_extent_named(db,names,stage) ||
        r2_ci_stage_verified_cursor_named(db,names,stage,&position,cursor,&verified) || !verified ||
        !r2_input_is_utf8(r.note) || memcmp(generation.bytes,stage->header.workspace.bytes,16) ||
        stage->header.assessment.session.candidate!=candidate || stage->header.assessment.session.thread!=r.thread ||
        r.receipt<=stage->header.synthesis_receipt || r.version<=stage->header.synthesis_version ||
        memcmp(stage->seal,r.seal,32) ||
        r2_ci_extended_operation_hash(&generation,r.receipt,r.version,r.seal,r.note,r.sources,r.count,hash) ||
        memcmp(hash,r.operation,32) ||
        r2_ci_extended_delivery_check_tx(db,r.manifest,r.operation,stage->header.sources)) return -1;
    *result=id;*out=r;
    return 1;
}

/* The existing runtime always reads its original index namespace. */
static inline int r2_ci_extended_result_read_tx(sqlite3 *db,const R2EvidenceGeneration *workspace,
    int64_t receipt,int64_t candidate,R2CIExtendedResultReceipt *out,R2CIExtendedStage *stage,
    R2CIExtendedManifestCursor *cursor,int64_t *result)
{
    return r2_ci_extended_result_read_named_tx(db,R2_CI_STAGE_NAMES_LEGACY,
        workspace,receipt,candidate,out,stage,cursor,result);
}

static inline int r2_ci_extended_result_insert_tx(sqlite3 *db,const R2CIExtendedStage *s,
    const R2CIExtendedResultReceipt *receipt)
{
    R2CIExtendedResultReceipt r=*receipt;
    R2CIExtendedWire slots={.limit=sizeof(slots.bytes)};
    if(sqlite3_get_autocommit(db) || r2_ci_extended_slots(&slots,&r)) return -1;
    sqlite3_stmt *st=NULL;
    int rc=sqlite3_prepare_v2(db,"INSERT INTO main.ci_extended_result_v1("
        "candidate,workspace,receipt,thread,version,manifest,seal,operation,note,slots) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10);",-1,&st,NULL);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,1,s->header.assessment.session.candidate);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,2,s->header.workspace.bytes,16,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,3,r.receipt);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,4,r.thread);
    if(rc==SQLITE_OK) rc=sqlite3_bind_int64(st,5,r.version);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,6,r.manifest,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,7,r.seal,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,8,r.operation,32,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_text(st,9,r.note,-1,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_bind_blob(st,10,slots.bytes,(int)slots.at,SQLITE_STATIC);
    if(rc==SQLITE_OK) rc=sqlite3_step(st);
    return sqlite3_finalize(st)==SQLITE_OK && rc==SQLITE_DONE && sqlite3_changes(db)==1?0:-1;
}
#endif
