#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "r2_ci_prepared_reasoning_ack.h"
/* Narrow SQL boundary fixture: the UPDATE trigger bodies are the same
 * receipt UNION and deferral upserts installed by r2_ci_audit_epoch.h.
 * Other table columns and full semantic owners are outside this test. */
#define RECEIPT(ROW) \
    "INSERT INTO ci_extended_audit_epoch(scope,serial) SELECT thread,1 FROM (" \
    "SELECT thread FROM ci_extended_assessment WHERE receipt=" ROW \
    " UNION SELECT thread FROM ci_extended_synthesis WHERE receipt=" ROW ") WHERE 1 " \
    "ON CONFLICT(scope) DO UPDATE SET serial=serial+1;"
#define DEFERRED(ROW) \
    "INSERT INTO ci_extended_audit_epoch(scope,serial) SELECT thread,1 " \
    "FROM ci_extended_deferred_v1 WHERE receipt=" ROW " " \
    "ON CONFLICT(scope) DO UPDATE SET serial=serial+1;"
#define TRIGGERS(T,K) \
    "CREATE TRIGGER " T "_audit_u AFTER UPDATE ON " T " BEGIN " \
    RECEIPT("old." K) RECEIPT("new." K) " END;" \
    "CREATE TRIGGER " T "_deferred_audit_u AFTER UPDATE ON " T " BEGIN " \
    DEFERRED("old." K) DEFERRED("new." K) " END;"
static void sql(sqlite3 *db,const char *q){int rc=sqlite3_exec(db,q,NULL,NULL,NULL);if(rc!=SQLITE_OK)fprintf(stderr,"SQL: %s: %s\n",q,sqlite3_errmsg(db));assert(rc==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *q){sqlite3_stmt *st=NULL;assert(sqlite3_prepare_v2(db,q,-1,&st,NULL)==SQLITE_OK);assert(sqlite3_step(st)==SQLITE_ROW);int64_t n=sqlite3_column_int64(st,0);assert(sqlite3_step(st)==SQLITE_DONE);assert(sqlite3_finalize(st)==SQLITE_OK);return n;}
int main(void)
{
    char root[]="/tmp/r2-ack-audit-XXXXXX";assert(mkdtemp(root));unsigned accepted=0,rejected=0,replayed=0,denied=0;
    const char *tables[]={"ci_concept_reasoning","ci_concept_knowledge_intent","ci_extended_decision_v1"};
    const char *keys[]={"id","receipt","receipt"};const char *cols[]={"status","state","state"};
    const char *members[]={"ci_extended_assessment","ci_extended_synthesis","ci_extended_deferred_v1"};
    for(int journal=0;journal<2;journal++) {
        char path[256],query[512];assert(snprintf(path,sizeof(path),"%s/%d.db",root,journal)>0);
        sqlite3 *db=NULL;assert(sqlite3_open(path,&db)==SQLITE_OK);sql(db,journal?"PRAGMA journal_mode=WAL;":"PRAGMA journal_mode=DELETE;");
        sql(db,"PRAGMA recursive_triggers=ON;"
            "CREATE TABLE ci_concept_reasoning(id INTEGER PRIMARY KEY,status INTEGER,note TEXT);"
            "CREATE TABLE ci_concept_knowledge_intent(receipt INTEGER PRIMARY KEY,state INTEGER);"
            "CREATE TABLE ci_extended_decision_v1(receipt INTEGER PRIMARY KEY,state INTEGER) WITHOUT ROWID;"
            "CREATE TABLE ci_extended_assessment(receipt INTEGER UNIQUE,thread INTEGER);"
            "CREATE TABLE ci_extended_synthesis(receipt INTEGER UNIQUE,thread INTEGER);"
            "CREATE TABLE ci_extended_deferred_v1(receipt INTEGER UNIQUE,thread INTEGER);"
            "CREATE TABLE ci_extended_audit_epoch(scope INTEGER PRIMARY KEY,serial INTEGER NOT NULL CHECK(typeof(serial)='integer' AND serial>0));"
            TRIGGERS("ci_concept_reasoning","id") TRIGGERS("ci_concept_knowledge_intent","receipt")
            "INSERT INTO ci_concept_reasoning VALUES(1,1,'receipt'),(2,1,'other');"
            "INSERT INTO ci_concept_knowledge_intent VALUES(1,1),(2,1);"
            "INSERT INTO ci_extended_decision_v1 VALUES(1,1),(2,1);");
        for(int kind=1;kind<=3;kind++)for(int mask=0;mask<27;mask++)for(int initial=0;initial<2;initial++)for(int state=2;state<=3;state++) {
            sql(db,"BEGIN IMMEDIATE;");int v=mask,thread[3];
            for(int i=0;i<3;i++){thread[i]=v%3;v/=3;if(thread[i]){assert(snprintf(query,sizeof(query),"INSERT INTO %s VALUES(1,%d);",members[i],thread[i])>0);sql(db,query);}}
            if(initial)sql(db,"INSERT INTO ci_extended_audit_epoch VALUES(1,17),(2,19);");
            R2CIPreparedReasonAckAudit before={0},after={0};int old=0,now=0;
            assert(!r2_ci_prepared_reason_ack_state_tx(db,kind,1,&old)&&old==1);
            assert(!r2_ci_prepared_reason_ack_audit_tx(db,kind,1,&before));
            R2CIPreparedReasonAckGuard guard={.kind=kind};assert(sqlite3_set_authorizer(db,r2_ci_prepared_reason_ack_authorize,&guard)==SQLITE_OK);
            sqlite3_int64 base=sqlite3_total_changes64(db);
            assert(snprintf(query,sizeof(query),"UPDATE %s SET %s=%d WHERE %s=1;",tables[kind-1],cols[kind-1],state,keys[kind-1])>0);sql(db,query);
            sqlite3_int64 direct=sqlite3_changes64(db),changed=sqlite3_total_changes64(db)-base;
            assert(sqlite3_set_authorizer(db,NULL,NULL)==SQLITE_OK&&!guard.denied);
            assert(!r2_ci_prepared_reason_ack_audit_tx(db,kind,1,&after));assert(!r2_ci_prepared_reason_ack_state_tx(db,kind,1,&now)&&now==state);
            int expected=1;
            for(int scope=1;scope<=2;scope++){
                int bump=kind==3?0:2*((thread[0]==scope||thread[1]==scope)+(thread[2]==scope));expected+=bump;
                assert(snprintf(query,sizeof(query),"SELECT COALESCE((SELECT serial FROM ci_extended_audit_epoch WHERE scope=%d),0);",scope)>0);
                assert(scalar(db,query)==(initial?(scope==1?17:19):0)+bump);
            }
            assert(changed==expected&&r2_ci_prepared_reason_ack_audit_valid(&before,&after,changed,direct,1)&&r2_ci_prepared_reason_ack_state_valid(old,now,changed,1));accepted++;
            assert(!r2_ci_prepared_reason_ack_audit_valid(&before,&after,changed+1,direct,1));rejected++;
            assert(!r2_ci_prepared_reason_ack_audit_valid(&before,&after,changed,2,1));rejected++;
            assert(!r2_ci_prepared_reason_ack_state_valid(1,1,changed,1));rejected++;
            assert(r2_ci_prepared_reason_ack_audit_valid(&after,&after,0,direct,1));
            assert(r2_ci_prepared_reason_ack_state_valid(now,now,0,1)==(state==2));replayed++;
            guard.denied=0;assert(sqlite3_set_authorizer(db,r2_ci_prepared_reason_ack_authorize,&guard)==SQLITE_OK);
            assert(sqlite3_exec(db,"INSERT INTO ci_extended_audit_epoch VALUES(7,1);",NULL,NULL,NULL)==SQLITE_AUTH&&guard.denied);denied++;
            guard.denied=0;assert(sqlite3_exec(db,"UPDATE ci_concept_reasoning SET note='changed';",NULL,NULL,NULL)==SQLITE_AUTH&&guard.denied);denied++;
            assert(sqlite3_set_authorizer(db,NULL,NULL)==SQLITE_OK);sql(db,"ROLLBACK;");
        }
        assert(sqlite3_close(db)==SQLITE_OK);assert(unlink(path)==0);
    }
    assert(rmdir(root)==0);printf("ack policy: %u valid updates, %u rejected inconsistent counts/states, %u replay checks, %u denied unrelated writes; %u/%u passed\n",accepted,rejected,replayed,denied,accepted+rejected+replayed+denied,accepted+rejected+replayed+denied);return 0;
}
