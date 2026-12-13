/* Focused CI-18 experiment: compare exact bounded discovery over one
 * fixed synthetic index corpus. No model, owner mutation, or live store.
 * cc -O2 -std=c11 -Wall -Wextra -Werror -I. \
 *   tests/r2_cognitive_discovery_benchmark.c -o /tmp/r2-discovery \
 *   -lsqlite3 -lcrypto -ljson-c && /tmp/r2-discovery
 * Timing is exploratory; exact equality and prepare counts are assertions.
 */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <time.h>
#include <sqlite3.h>
static size_t prepares;
static int tracked_prepare(sqlite3 *db,const char *sql,int n,sqlite3_stmt **st,const char **tail)
{
    ++prepares;
    return sqlite3_prepare_v2(db,sql,n,st,tail);
}
#define sqlite3_prepare_v2 tracked_prepare
#include "r2_ci_knowledge_attention.h"
#undef sqlite3_prepare_v2

enum { CUES=12, ROUNDS=1200 };
static void sql(sqlite3 *db,const char *s)
{
    assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);
}
/* Only columns and covering indexes relevant to the tested queries.
 * This is not a substitute schema for R2 or an adopted concept fixture. */
static void seed(sqlite3 *db)
{
    sql(db,
        "CREATE TABLE ci_ref(id INTEGER PRIMARY KEY,generation BLOB NOT NULL,owner INTEGER NOT NULL,native_id INTEGER NOT NULL,UNIQUE(generation,owner,native_id));"
        "CREATE TABLE ci_candidate(id INTEGER PRIMARY KEY,subject INTEGER NOT NULL,object INTEGER NOT NULL,predicate TEXT,scope TEXT,UNIQUE(subject,object,predicate,scope));"
        "CREATE TABLE ci_candidate_evidence(id INTEGER PRIMARY KEY,candidate INTEGER NOT NULL,evidence INTEGER NOT NULL,root INTEGER NOT NULL,ev_rev INTEGER,root_rev INTEGER,ev_digest BLOB,root_digest BLOB,polarity INTEGER,basis INTEGER,UNIQUE(candidate,evidence,ev_rev,root_rev,ev_digest,root_digest,polarity));"
        "CREATE INDEX ci_candidate_subject ON ci_candidate(subject,id);"
        "CREATE INDEX ci_candidate_object ON ci_candidate(object,id);"
        "CREATE INDEX ci_candidate_evidence_cue ON ci_candidate_evidence(evidence,candidate);"
        "CREATE INDEX ci_candidate_root_cue ON ci_candidate_evidence(root,candidate);"
        "CREATE INDEX ci_candidate_history ON ci_candidate_evidence(candidate,id);"
        "CREATE TABLE ci_relation(edge_ref INTEGER PRIMARY KEY,from_ref INTEGER NOT NULL,to_ref INTEGER NOT NULL);"
        "CREATE INDEX ci_relation_from ON ci_relation(from_ref,edge_ref);"
        "CREATE INDEX ci_relation_to ON ci_relation(to_ref,edge_ref);"
        "CREATE TABLE ci_candidate_cue(id INTEGER PRIMARY KEY,candidate INTEGER NOT NULL,source INTEGER NOT NULL,anchor INTEGER NOT NULL,UNIQUE(candidate,source));"
        "CREATE INDEX ci_candidate_cue_recent ON ci_candidate_cue(candidate,id DESC);"
        "CREATE INDEX ci_candidate_cue_source ON ci_candidate_cue(source,candidate);"
        "BEGIN;"
        "WITH RECURSIVE n(i) AS(VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<4000) "
        "INSERT INTO ci_ref SELECT i,CASE WHEN i<=2000 THEN X'41414141414141414141414141414141' ELSE X'42424242424242424242424242424242' END,2,(i-1)%2000+1 FROM n;"
        "WITH RECURSIVE n(i) AS(VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<15000) "
        "INSERT INTO ci_candidate SELECT i,CASE i%3 WHEN 0 THEN 1 WHEN 1 THEN 2 ELSE (i*137)%4000+1 END,(i*83)%4000+1,'relation',printf('%d',i) FROM n;"
        "WITH RECURSIVE n(i) AS(VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<60000) "
        "INSERT INTO ci_candidate_evidence SELECT i,(i*29)%15000+1,CASE i%2 WHEN 0 THEN 1 ELSE (i*19)%4000+1 END,(i*37)%4000+1,i,1,zeroblob(32),zeroblob(32),1,1 FROM n;"
        "WITH RECURSIVE n(i) AS(VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<30000) "
        "INSERT OR IGNORE INTO ci_candidate_cue SELECT i,(i*53)%15000+1,CASE i%2 WHEN 0 THEN 1 ELSE (i*43)%4000+1 END,(i*47)%4000+1 FROM n;"
        "WITH RECURSIVE n(i) AS(VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<4000) "
        "INSERT INTO ci_relation SELECT i,(i*7)%4000+1,(i*11)%4000+1 FROM n;"
        "COMMIT;");
}
static void keys_for(R2EvidenceKey *keys,uint64_t *bits,int round)
{
    for(size_t i=0;i<CUES;i++) {
        memset(keys[i].generation.bytes,i%4==0?'B':i%5==0?'C':'A',16);
        keys[i].owner=R2_EVIDENCE_LIFE_LOG;
        keys[i].id=i<3?(int64_t)i+1:(int64_t)((i*197+(size_t)round*19)%2400)+1;
        bits[i]=UINT64_C(1)<<i;
    }
}
static int run(sqlite3 *db,int batch,R2CIKnowledgeKind kind,R2EvidenceKey *keys,
    uint64_t *bits,size_t cap,int64_t after,R2CIKnowledgeItem *items,size_t *n)
{
    *n=0;
    if(batch) return r2_ci_knowledge_collect_many(db,kind,keys,bits,CUES,after,15000,cap,items,n);
    for(size_t i=0;i<CUES;i++)
        if(r2_ci_knowledge_collect_key(db,kind,&keys[i],after,15000,cap,bits[i],items,n)) return -1;
    return 0;
}
static double now(void)
{
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC,&t));
    return (double)t.tv_sec+(double)t.tv_nsec/1e9;
}
int main(void)
{
    sqlite3 *db=NULL;
    assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    seed(db);
    R2EvidenceKey keys[CUES];
    uint64_t bits[CUES];
    R2CIKnowledgeItem a[R2_CI_THREAD_PAGE_MAX+1]={0},b[R2_CI_THREAD_PAGE_MAX+1]={0};
    size_t an=0,bn=0,checks=0;
    int writes=sqlite3_total_changes(db);
    const size_t caps[]={1,4,R2_CI_THREAD_PAGE_MAX+1};
    for(int legacy=0;legacy<2;legacy++) {
        sql(db,"BEGIN;");
        for(int kind=1;kind<=2;kind++)
            for(int round=0;round<16;round++) {
                keys_for(keys,bits,round);
                for(size_t i=0;i<sizeof(caps)/sizeof(caps[0]);i++)
                    for(int64_t after=0;after<=12000;after+=3000) {
                        assert(!run(db,0,kind,keys,bits,caps[i],after,a,&an));
                        assert(!run(db,1,kind,keys,bits,caps[i],after,b,&bn));
                        assert(an==bn);
                        for(size_t j=0;j<an;j++)
                            assert(a[j].id==b[j].id && a[j].matched==b[j].matched);
                        ++checks;
                    }
            }
        for(int kind=1;kind<=2;kind++) {
            size_t baseline=0;
            for(int rep=0;rep<4;rep++) {
                int batch=rep%2;
                prepares=0;
                double start=now();
                for(int i=0;i<ROUNDS;i++) {
                    keys_for(keys,bits,i%16);
                    assert(!run(db,batch,kind,keys,bits,4,0,a,&an));
                }
                double elapsed=(now()-start)*1000;
                if(!batch) baseline=prepares;
                else assert(baseline==CUES*prepares);
                printf("legacy=%d kind=%d batch=%d prepare=%zu elapsed=%.1f ms\n",
                    legacy,kind,batch,prepares,elapsed);
            }
        }
        sql(db,"COMMIT;");
        assert(sqlite3_total_changes(db)==writes);
        if(!legacy) sql(db,"DROP TABLE ci_candidate_cue;");
    }
    assert(checks==960 && sqlite3_close(db)==SQLITE_OK);
    printf("%zu exact bounded discovery comparisons passed\n",checks);
    return 0;
}
