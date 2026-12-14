#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <sqlite3.h>
#include "r2_ci_prepared_reasoning_ack.h"

/* Deliberately unconstrained disposable columns exercise malformed stored
 * values independently of the production schema's CHECK constraints.
 * This tests the ACK readers, not the complete transaction adapter. */
static void sql(sqlite3 *db,const char *query)
{
    int rc=sqlite3_exec(db,query,NULL,NULL,NULL);
    if(rc!=SQLITE_OK) fprintf(stderr,"%s: %s\n",query,sqlite3_errmsg(db));
    assert(rc==SQLITE_OK);
}
int main(int argc,char **argv)
{
    assert(argc==3);
    const char *tables[]={"ci_concept_reasoning","ci_concept_knowledge_intent","ci_extended_decision_v1"};
    const char *columns[]={"status","state","state"};
    const struct {const char *value;int state;} states[]={
        {"1",1},{"2",2},{"3",3},{"0",0},{"4",0},{"-1",0},
        {"4294967297",0},{"4294967298",0},{"4294967299",0},
        {"-4294967295",0},{"-4294967294",0},{"-4294967293",0},
        {"9223372036854775807",0},{"-9223372036854775808",0},
        {"1.0",0},{"2.5",0},{"'1'",0},{"x'01'",0},{"NULL",0}
    };
    const struct {const char *value;int valid;int64_t serial;} epochs[]={
        {NULL,1,0},{"1",1,1},{"17",1,17},{"4294967297",1,INT64_C(4294967297)},
        {"9223372036854775807",1,INT64_MAX},{"0",0,0},{"-1",0,0},
        {"1.0",0,0},{"1.5",0,0},{"'1'",0,0},{"x'01'",0,0},{"NULL",0,0}
    };
    unsigned state_cases=0,epoch_cases=0;
    for(int journal=0;journal<2;journal++) {
        sqlite3 *db=NULL;char query[256];
        assert(sqlite3_open(argv[journal+1],&db)==SQLITE_OK);
        sql(db,journal?"PRAGMA journal_mode=WAL;":"PRAGMA journal_mode=DELETE;");
        sql(db,"CREATE TABLE ci_concept_reasoning(id INTEGER PRIMARY KEY,status);"
            "CREATE TABLE ci_concept_knowledge_intent(receipt INTEGER PRIMARY KEY,state);"
            "CREATE TABLE ci_extended_decision_v1(receipt INTEGER PRIMARY KEY,state);"
            "CREATE TABLE ci_extended_assessment(receipt INTEGER UNIQUE,thread INTEGER);"
            "CREATE TABLE ci_extended_synthesis(receipt INTEGER UNIQUE,thread INTEGER);"
            "CREATE TABLE ci_extended_deferred_v1(receipt INTEGER UNIQUE,thread INTEGER);"
            "CREATE TABLE ci_extended_audit_epoch(scope INTEGER PRIMARY KEY,serial);"
            "INSERT INTO ci_concept_reasoning VALUES(1,1);"
            "INSERT INTO ci_concept_knowledge_intent VALUES(1,1);"
            "INSERT INTO ci_extended_decision_v1 VALUES(1,1);"
            "INSERT INTO ci_extended_assessment VALUES(1,7);"
            "INSERT INTO ci_extended_synthesis VALUES(1,7);"
            "INSERT INTO ci_extended_deferred_v1 VALUES(1,7);");
        for(int kind=1;kind<=3;kind++) for(size_t i=0;i<sizeof(states)/sizeof(*states);i++) {
            sql(db,"BEGIN IMMEDIATE;");
            assert(snprintf(query,sizeof(query),"UPDATE %s SET %s=%s;",tables[kind-1],columns[kind-1],states[i].value)>0);
            sql(db,query);
            int state=-1;
            int rc=r2_ci_prepared_reason_ack_state_tx(db,(R2CIPreparedReasonAckKind)kind,1,&state);
            assert(rc==(states[i].state?0:-1) && state==states[i].state);
            assert(!sqlite3_get_autocommit(db) && !sqlite3_next_stmt(db,NULL));
            sql(db,"ROLLBACK;");state_cases++;
        }
        for(int kind=1;kind<=2;kind++) for(size_t i=0;i<sizeof(epochs)/sizeof(*epochs);i++) {
            sql(db,"BEGIN IMMEDIATE;");
            if(epochs[i].value) {
                assert(snprintf(query,sizeof(query),"INSERT INTO ci_extended_audit_epoch VALUES(7,%s);",epochs[i].value)>0);
                sql(db,query);
            }
            R2CIPreparedReasonAckAudit plan={0};
            int rc=r2_ci_prepared_reason_ack_audit_tx(db,(R2CIPreparedReasonAckKind)kind,1,&plan);
            assert(rc==(epochs[i].valid?0:-1));
            if(epochs[i].valid) {
                assert(plan.count==1 && plan.scope[0]==7 && plan.serial[0]==epochs[i].serial && plan.bumps[0]==4);
                assert(r2_ci_prepared_reason_ack_audit_valid(&plan,&plan,0,0,1));
                if(plan.serial[0]>INT64_MAX-4)
                    assert(!r2_ci_prepared_reason_ack_audit_valid(&plan,&plan,5,1,1));
            } else assert(plan.count==0);
            assert(!sqlite3_get_autocommit(db) && !sqlite3_next_stmt(db,NULL));
            sql(db,"ROLLBACK;");epoch_cases++;
        }
        assert(sqlite3_close(db)==SQLITE_OK);
    }
    printf("ACK value validation: %u state cases, %u epoch cases, %u/%u passed\n",
        state_cases,epoch_cases,state_cases+epoch_cases,state_cases+epoch_cases);
    return 0;
}
