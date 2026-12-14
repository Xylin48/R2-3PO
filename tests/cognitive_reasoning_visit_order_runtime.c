#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "r2_ci_reasoning_visit.h"

/* Identity-only selector test. No formation, model, publication, or
 * native runtime is simulated. The original selector is compiled with
 * SQLite and compared with an independent finite-set oracle. */
static void sql(sqlite3 *db,const char *query)
{assert(sqlite3_exec(db,query,NULL,NULL,NULL)==SQLITE_OK);}
static int has(const int64_t ids[4],int64_t value)
{for(unsigned i=0;i<4;i++) if(ids[i]==value) return 1;return 0;}
int main(void)
{
    char directory[]="/tmp/r2-reason-visit-XXXXXX";
    assert(mkdtemp(directory));
    unsigned order=0,queries=0;
    for(unsigned mask=0;mask<625;mask++) {
        unsigned v=mask;int64_t ids[4];int duplicate=0;
        for(unsigned i=0;i<4;i++) {ids[i]=v%5;v/=5;if(ids[i]) for(unsigned j=0;j<i;j++) if(ids[j]==ids[i]) duplicate=1;}
        for(unsigned next=0;next<5;next++) {
            unsigned a=99,f=99,expected_a=4,expected_f=4;
            int rc=r2_ci_reasoning_flight_order(ids,next,&a,&f);
            if(duplicate || next==4) assert(rc==-1 && a==4 && f==4);
            else {
                for(unsigned i=0;i<4;i++) {unsigned slot=(next+i)%4;if(ids[slot] && expected_a==4) expected_a=slot;if(!ids[slot] && expected_f==4) expected_f=slot;}
                assert(rc==0 && a==expected_a && f==expected_f);
            }
            order++;
        }
    }
    int64_t negative[4]={0,-1,0,0};unsigned a=0,f=0;
    assert(r2_ci_reasoning_flight_order(negative,0,&a,&f)==-1);order++;
    assert(r2_ci_reasoning_flight_order(NULL,0,&a,&f)==-1);order++;
    assert(r2_ci_reasoning_flight_order(negative,0,&a,&a)==-1);order++;
    for(unsigned journal=0;journal<2;journal++) {
        char path[128];int npath=snprintf(path,sizeof(path),"%s/visit-%u.db",directory,journal);
        assert(npath>0 && (size_t)npath<sizeof(path));
        sqlite3 *db=NULL;assert(sqlite3_open(path,&db)==SQLITE_OK);
        sql(db,journal?"PRAGMA journal_mode=WAL;":"PRAGMA journal_mode=DELETE;");
        sql(db,"CREATE TABLE ci_concept_reasoning(id INTEGER PRIMARY KEY,status INTEGER);"
            "CREATE TABLE ci_concept_knowledge_intent(receipt INTEGER PRIMARY KEY,state INTEGER);"
            "CREATE TABLE ci_extended_decision_v1(receipt INTEGER PRIMARY KEY,workspace BLOB,state INTEGER);"
            "INSERT INTO ci_concept_reasoning VALUES(1,1),(2,2),(3,1),(4,1),(5,1),(6,1),(7,2),(8,1);"
            "INSERT INTO ci_concept_knowledge_intent VALUES(1,2),(2,1),(4,1),(6,2);"
            "INSERT INTO ci_extended_decision_v1 VALUES(1,x'01000000000000000000000000000000',1),(2,x'02000000000000000000000000000000',1),"
            "(3,x'01000000000000000000000000000000',1),(4,x'01000000000000000000000000000000',2),"
            "(5,x'02000000000000000000000000000000',1),(6,x'01000000000000000000000000000000',1),"
            "(7,x'01000000000000000000000000000000',1),(8,x'02000000000000000000000000000000',2);");
        const R2EvidenceGeneration workspaces[2]={{{1}},{{2}}};
        const int64_t pending[2][4]={{1,3,6,7},{2,5,0,0}};
        for(unsigned w=0;w<2;w++) for(unsigned mask=0;mask<256;mask++) {
            int64_t excluded[4]={0};unsigned n=0;
            for(unsigned i=0;i<8;i++) if(mask&(1u<<i)) {if(n==4) {n++;break;}excluded[n++]=i+1;}
            if(n>4) continue;
            for(int64_t bound=0;bound<=8;bound++) for(int64_t after=0;after<=(bound?bound:0);after++) {
                int64_t start=after,through=bound,receipt=99,expected=0,high=bound?bound:8;
                for(unsigned i=0;i<4;i++) if(pending[w][i]>after && pending[w][i]<=high && !has(excluded,pending[w][i])) {expected=pending[w][i];break;}
                int rc=r2_ci_reasoning_visit_query_excluding(db,R2_CI_REASON_VISIT_EXTENDED,&workspaces[w],excluded,&start,&through,&receipt);
                assert(rc==(expected!=0) && receipt==expected && start==expected && through==(expected?high:0));
                assert(sqlite3_get_autocommit(db) && !sqlite3_next_stmt(db,NULL));queries++;
            }
        }
        int64_t after=0,through=0,receipt=0;
        assert(r2_ci_reasoning_visit_query(db,R2_CI_REASON_VISIT_CLASSIFICATION,&after,&through,&receipt)==1 && receipt==1 && through==8);queries++;
        sql(db,"INSERT INTO ci_concept_reasoning VALUES(9,1);INSERT INTO ci_extended_decision_v1 VALUES(9,x'01000000000000000000000000000000',1);");
        const int64_t expected[]={3,4,5,6,8,0,1};
        for(unsigned i=0;i<7;i++) {assert(r2_ci_reasoning_visit_query(db,R2_CI_REASON_VISIT_CLASSIFICATION,&after,&through,&receipt)==(expected[i]!=0) && receipt==expected[i] && through==(i<5?8:i==5?0:9));queries++;}
        after=through=0;
        assert(r2_ci_reasoning_visit_query(db,R2_CI_REASON_VISIT_KNOWLEDGE,&after,&through,&receipt)==1 && receipt==2);queries++;
        assert(r2_ci_reasoning_visit_query(db,R2_CI_REASON_VISIT_KNOWLEDGE,&after,&through,&receipt)==1 && receipt==4);queries++;
        assert(r2_ci_reasoning_visit_query(db,R2_CI_REASON_VISIT_KNOWLEDGE,&after,&through,&receipt)==0 && !after && !through && !receipt);queries++;
        assert(r2_ci_reasoning_visit_query(db,R2_CI_REASON_VISIT_EXTENDED,&after,&through,&receipt)==-1 && !receipt);queries++;
        int64_t duplicate[4]={1,1,0,0};R2EvidenceGeneration zero={0};
        assert(r2_ci_reasoning_visit_query_excluding(db,R2_CI_REASON_VISIT_EXTENDED,&workspaces[0],duplicate,&after,&through,&receipt)==-1 && !receipt);queries++;
        assert(r2_ci_reasoning_visit_query_excluding(db,R2_CI_REASON_VISIT_EXTENDED,&zero,NULL,&after,&through,&receipt)==-1 && !receipt);queries++;
        assert(r2_ci_reasoning_visit_query_excluding(db,R2_CI_REASON_VISIT_CLASSIFICATION,&workspaces[0],NULL,&after,&through,&receipt)==-1 && !receipt);queries++;
        assert(sqlite3_close(db)==SQLITE_OK);
        assert(remove(path)==0);
    }
    assert(rmdir(directory)==0);
    printf("flight ordering: %u; SQLite selector: %u; total: %u\n",order,queries,order+queries);
    return 0;
}
