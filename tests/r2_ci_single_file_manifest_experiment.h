#ifndef R2_CI_SINGLE_FILE_MANIFEST_EXPERIMENT_H
#define R2_CI_SINGLE_FILE_MANIFEST_EXPERIMENT_H
#include "r2_ci_single_file_selection_experiment.h"
#include "r2_ci_extended_stage.h"

/* Experiment: the two owners below authenticate the complete
 * binding before entering their own write transaction's read prefix.
 * No native callback, schema write or transaction control occurs in
 * that prefix. Retain full predicates after any observed mutation.
 * In particular do not replace a caller's SQLite authorizer.
 * This is not a durable or cross-transaction catalog cache. */
typedef struct {
    sqlite3 *db;
    const R2CISingleFileExpected *expected;
    sqlite3_int64 changes;
    int64_t schema;
} R2CISinglePredecisionPrefix;

static inline int r2_ci_single_file_predecision_prefix(sqlite3 *db,const void *context)
{
    const R2CISinglePredecisionPrefix *cut=context;
    if(!cut || !cut->expected || !db || db!=cut->db || sqlite3_get_autocommit(db) ||
        sqlite3_txn_state(db,"main")!=SQLITE_TXN_WRITE) return 0;
    int64_t schema=0;
    if(r2_ci_scalar(db,"PRAGMA main.schema_version;",&schema)) return 0;
    if(schema==cut->schema && sqlite3_total_changes64(db)==cut->changes) return 1;
    return r2_ci_single_file_current_tx(db,cut->expected);
}

/* Explicit detached audit of a completed reasoning chain. One unit per
 * visit; no native source reader, inference, or adoption is invoked. */
static inline R2CIExtendedAuditResult r2_ci_single_file_audit_step(sqlite3 *db,
    const R2CISingleFileExpected *expected,int64_t thread,int64_t version,int *advanced)
{
    if(!advanced) return R2_CI_EXT_AUDIT_ERROR;
    *advanced=0;
    if(thread<=0 || version<=0 || r2_ci_single_file_begin_write(db,expected))
        return R2_CI_EXT_AUDIT_ERROR;
    R2CISinglePredecisionPrefix cut={db,expected,sqlite3_total_changes64(db),0};
    if(r2_ci_scalar(db,"PRAGMA main.schema_version;",&cut.schema)) {
        (void)r2_ci_single_file_finish_write(db,expected,0);
        return R2_CI_EXT_AUDIT_ERROR;
    }
    int unit=0;
    R2CIExtendedAuditResult n=r2_ci_extended_audit_durable_shared_tx(db,&expected->lineage,
        thread,version,r2_ci_single_file_predecision_prefix,&cut,&unit);
    if(r2_ci_single_file_finish_write(db,expected,n!=R2_CI_EXT_AUDIT_ERROR))
        return R2_CI_EXT_AUDIT_ERROR;
    *advanced=unit;return n;
}

/* A newly checked shared proof may have a different manifest identity
 * from a migrated legacy stage. Keep those historical stages intact.
 * This operation stages evidence, not a decision to publish knowledge. */
static inline int r2_ci_single_file_stage_build(sqlite3 *db,const R2CISingleFileExpected *expected,
    int64_t thread,int64_t version,unsigned char manifest[32])
{
    if(!manifest) return -1;
    memset(manifest,0,32);
    if(thread<=0 || version<=0 || r2_ci_single_file_begin_write(db,expected)) return -1;
    R2CISinglePredecisionPrefix cut={db,expected,sqlite3_total_changes64(db),0};
    if(r2_ci_scalar(db,"PRAGMA main.schema_version;",&cut.schema)) {
        (void)r2_ci_single_file_finish_write(db,expected,0);
        return -1;
    }
    R2CIExtendedManifestExport e={0};
    int n=r2_ci_extended_manifest_export_shared_tx(db,&expected->lineage,thread,version,
        r2_ci_single_file_predecision_prefix,&cut,&e);
    if(n==1) {
        R2CIExtendedStage s={0};
        int found=r2_ci_stage_load_named(db,R2_CI_STAGE_NAMES_WORKSPACE,e.header.digest,&s);
        if(found<0) n=-1;
        else if(!found) n=r2_ci_stage_begin_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,&e.header)?-1:1;
        else if(r2_ci_stage_extent_named(db,R2_CI_STAGE_NAMES_WORKSPACE,&s)) n=-1;
        else if(s.sealed) n=r2_ci_stage_verify_durable_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,e.header.digest);
        else {
            e.cursor=s.cursor;
            e.scan.cursor=(R2CIInventoryCursor){.after=s.cursor.ref,.visited=s.cursor.visited};
            e.scan.assessed=s.cursor.roots;e.scan.mirrors=s.cursor.visited-s.cursor.roots;
            e.scan.assessment=s.cursor.assessment;e.scan.page=s.cursor.page;
            R2CIExtendedFrame frame={0};
            n=s.position==INT64_MAX || r2_ci_extended_manifest_export_next_shared_tx(db,&e,&frame)!=1?-1:
                r2_ci_stage_append_expected_named_tx(db,R2_CI_STAGE_NAMES_WORKSPACE,e.header.digest,
                    s.position+1,&frame,NULL);
        }
        /* Even a stage trigger may not replace the reviewed ledger or
         * audit cursor while this operation commits its frame. */
        if(n>=0) {
            R2CIExtendedManifestExport current={0};
            if(r2_ci_extended_manifest_export_shared_tx(db,&expected->lineage,thread,version,
                    r2_ci_single_file_index_layout,expected,&current)!=1 ||
                memcmp(current.header.digest,e.header.digest,32)) n=-1;
        }
    }
    if(r2_ci_single_file_finish_write(db,expected,n>=0)) return -1;
    if(e.scan.shared_layout) memcpy(manifest,e.header.digest,32);
    return n;
}

/* Only an explicitly completed current selection can expose a proposed
 * extended offer. No receipt, intent, or learned relation is written.
 * This does not itself permit inference or a subsequent decision save. */
static inline int r2_ci_single_file_selection_offer(const R2CISingleSelection *v,R2CIExtendedOffer *out)
{
    if(!out) return -1;
    *out=(R2CIExtendedOffer){0};
    if(!v || !v->db || v->selection.result!=R2_CI_CONCEPT_REFRESH_COMPLETE ||
        !sqlite3_get_autocommit(v->db) ||
        sqlite3_exec(v->db,"BEGIN;",NULL,NULL,NULL)!=SQLITE_OK) return -1;
    const R2CIConceptSelection *s=&v->selection;
    R2CIConceptRefreshResult status=r2_ci_single_file_selection_current_tx(v->db,v);
    R2CIExtendedOffer offer={0};
    int n=status==R2_CI_CONCEPT_REFRESH_ERROR?-1:0;
    if(status==R2_CI_CONCEPT_REFRESH_PROGRESS) {
        R2CIConceptReview current={0};
        /* Full selection authentication just succeeded in this read
         * snapshot. Reuse the existing private read-only witness for
         * repeated binding callbacks, not the review or offer proof.
         * The witness never leaves this transaction. */
        R2CISingleSelectionRead cut={v->db,sqlite3_total_changes64(v->db),0};
        R2CIIndexBinding layout=r2_ci_single_file_selection_layout;
        const void *expected=v;
        int pinned=!sqlite3_next_stmt(v->db,NULL) &&
            r2_ci_single_file_selection_read_bound(v->db,&cut) &&
            !r2_ci_scalar(v->db,"PRAGMA main.schema_version;",&cut.schema);
        if(pinned) {layout=r2_ci_single_file_selection_read_bound;expected=&cut;}
        status=r2_ci_concept_refresh_finish_using_tx(v->db,&s->refresh,
            layout,expected,&current);
        if(status==R2_CI_CONCEPT_REFRESH_ERROR) n=-1;
        else if(status==R2_CI_CONCEPT_REFRESH_COMPLETE && r2_ci_concept_same(&s->review,&current)) {
            n=r2_ci_extended_offer_shared_tx(v->db,&v->expected.lineage,s->thread,s->version,
                &current,layout,expected,&offer);
        }
        if(pinned) {
            int64_t schema=0;
            if(!r2_ci_single_file_selection_read_bound(v->db,&cut) || sqlite3_next_stmt(v->db,NULL) ||
                r2_ci_scalar(v->db,"PRAGMA main.schema_version;",&schema) || schema!=cut.schema) n=-1;
        }
    }
    if(r2_ci_finish(v->db,n>=0)) return -1;
    if(n==1) *out=offer;
    return n;
}
#endif
