#define _GNU_SOURCE
#include "r2_ci_prepared_concept_selection.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
static unsigned reads;
static int trace(unsigned flag,void *unused,void *stmt,void *sql)
{
    (void)unused;(void)stmt;
    if(flag==SQLITE_TRACE_STMT && (strstr(sql,"schema_version") || strstr(sql,"extended_audit_epoch WHERE"))) reads++;
    return 0;
}
static void print_hash(const unsigned char hash[32])
{
    for(size_t i=0;i<32;i++) printf("%02x",(unsigned)hash[i]);
    puts("");
}
static void sql(sqlite3 *db,const char *stmt)
{
    assert(sqlite3_exec(db,stmt,NULL,NULL,NULL)==SQLITE_OK);
}
static void check(sqlite3 *work,sqlite3 *index,const unsigned char *physical,R2CIExtendedProgress *p)
{
    unsigned char gap[32],deferred[32],assessed[32],rank[32];
    sql(work,"BEGIN;");
    if(work!=index) sql(index,"BEGIN;");
    reads=0;
#ifdef REUSE
    R2CIExtendedScopeInputs inputs;
    assert(!r2_ci_extended_scope_inputs(work,index,physical?R2_CI_STAGE_NAMES_LEGACY:R2_CI_STAGE_NAMES_INDEX,
        p->session.candidate,&inputs));
    assert(!r2_ci_extended_gap_scope_using(&inputs,physical,p,gap));
    assert(!r2_ci_extended_root_scope_using(&inputs,physical,p,R2_CI_ROOT_DEFERRED,deferred));
    assert(!r2_ci_extended_root_scope_using(&inputs,physical,p,R2_CI_ROOT_ASSESSED,assessed));
    assert(!r2_ci_extended_rank_scope_using(&inputs,physical,&p->session,rank));
    assert(reads==4);
#else
    assert(!r2_ci_extended_gap_scope_owned(work,index,physical,p,gap));
    assert(!r2_ci_extended_root_scope_owned(work,index,physical,p,R2_CI_ROOT_DEFERRED,deferred));
    assert(!r2_ci_extended_root_scope_owned(work,index,physical,p,R2_CI_ROOT_ASSESSED,assessed));
    assert(!r2_ci_extended_rank_scope_owned(work,index,physical,&p->session,rank));
    assert(reads==16);
#endif
    print_hash(gap);print_hash(deferred);print_hash(assessed);print_hash(rank);
    if(work!=index) sql(index,"ROLLBACK;");
    sql(work,"ROLLBACK;");
}
int main(void)
{
    sqlite3 *work=NULL,*index=NULL;
    assert(!sqlite3_open(":memory:",&work) && !sqlite3_open(":memory:",&index));
    sqlite3_trace_v2(work,SQLITE_TRACE_STMT,trace,NULL);
    sqlite3_trace_v2(index,SQLITE_TRACE_STMT,trace,NULL);
    sql(index,"CREATE TABLE ci_extended_audit_epoch(scope INTEGER PRIMARY KEY, serial);"
        "INSERT INTO ci_extended_audit_epoch VALUES(0,41),(7,101);");
    sql(work,"CREATE TABLE r2i_ci_extended_audit_epoch(scope INTEGER PRIMARY KEY, serial);"
        "INSERT INTO r2i_ci_extended_audit_epoch VALUES(0,24),(7,59);");
    const unsigned char placement[32]={119,4,203};
    R2CIExtendedProgress p={.session={.thread=66,.candidate=7,.epoch=101,.start=900,.review={7},.inventory={228}},
        .gap_fence=523,.deferred_fence=991};
    check(work,index,placement,&p);
    check(work,work,NULL,&p);
    sql(index,"UPDATE ci_extended_audit_epoch SET serial=serial+1 WHERE scope=7;");
    check(work,index,placement,&p);
    sql(work,"UPDATE r2i_ci_extended_audit_epoch SET serial=serial+1 WHERE scope=0;");
    check(work,work,NULL,&p);
    sql(work,"CREATE TABLE ddl_generation(x);");
    check(work,index,placement,&p);
    check(work,work,NULL,&p);
    assert(!sqlite3_close(index) && !sqlite3_close(work));
}
