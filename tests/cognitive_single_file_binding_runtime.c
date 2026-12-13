#define _POSIX_C_SOURCE 200809L
#include "r2_ci_single_file_binding_experiment.h"
#include <stdio.h>

/* Read-only binding probe. All expected values come from the detached
 * assembly report; never read expectations from the file under test.
 * Does not run R2, call a source owner or enroll the scheduler. */
static int digit(int c)
{
    if(c>='0' && c<='9') return c-'0';
    if(c>='a' && c<='f') return c-'a'+10;
    if(c>='A' && c<='F') return c-'A'+10;
    return -1;
}
static int hex(const char *s,unsigned char *out,size_t n)
{
    if(strlen(s)!=2*n) return -1;
    for(size_t i=0;i<n;i++) {
        int hi=digit((unsigned char)s[2*i]),lo=digit((unsigned char)s[2*i+1]);
        if(hi<0 || lo<0) return -1;
        out[i]=(unsigned char)((hi<<4)|lo);
    }
    return 0;
}

int main(int argc,char **argv)
{
    if(argc!=11) {
        fprintf(stderr,"usage: %s FILE MANIFEST_SHA CATALOG_SHA WORK_SCHEMA QUEUE_SCHEMA INDEX_SCHEMA WORK QUEUE TARGET JOURNAL\n",argv[0]);
        return 2;
    }
    R2CISingleFileExpected expected={0};
    if(hex(argv[2],expected.source_manifest,32) || hex(argv[3],expected.catalog,32)) return 2;
    for(int i=0;i<3;i++) if(hex(argv[4+i],expected.source_schema[i],32)) return 2;
    R2EvidenceGeneration *tokens[]={&expected.lineage.workspace,&expected.lineage.queue,
        &expected.lineage.target,&expected.lineage.journal};
    for(int i=0;i<4;i++)
        if(hex(argv[7+i],tokens[i]->bytes,16) || !r2_evidence_generation_valid(tokens[i])) return 2;
    sqlite3 *db=NULL;
    if(sqlite3_open_v2(argv[1],&db,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW|SQLITE_OPEN_FULLMUTEX,NULL)!=SQLITE_OK) {
        if(db) sqlite3_close(db);
        return 1;
    }
    R2CICoordinator actual={0};R2CIWorkspace snapshot={0};
    R2EvidenceGeneration q={0},target={0};
    int ok=sqlite3_exec(db,"PRAGMA foreign_keys=ON; PRAGMA query_only=ON;",NULL,NULL,NULL)==SQLITE_OK &&
        !r2_ci_single_file_binding_snapshot(db,&expected,&actual,&snapshot) &&
        r2_ci_coordinator_same(&actual,&expected.lineage) &&
        !r2_ci_workspace_db_ready(db) && !r2_ci_schema_ready(db) &&
        r2_ci_queue_token(db,&q,&target)==-1;
    if(ok) {
        /* An externally supplied wrong catalog must fail closed without
         * leaving a read transaction or a partially returned binding. */
        R2CISingleFileExpected wrong=expected;
        wrong.catalog[0]^=1;
        R2CICoordinator rejected=actual;
        R2CIWorkspace rejected_workspace=snapshot;
        ok=r2_ci_single_file_binding_snapshot(db,&wrong,&rejected,&rejected_workspace)==-1 &&
            sqlite3_get_autocommit(db) &&
            !r2_evidence_generation_valid(&rejected.workspace) &&
            !r2_evidence_generation_valid(&rejected_workspace.store);
    }
    if(sqlite3_close(db)!=SQLITE_OK) ok=0;
    if(ok) puts("Detached single-file role binding verified; legacy readiness rejected.");
    else fputs("Detached single-file role binding failed.\n",stderr);
    return ok?0:1;
}
