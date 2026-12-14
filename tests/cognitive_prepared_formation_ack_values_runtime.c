#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sqlite3.h>
#include "r2_ci_prepared_queue_ack.h"

/* Use the original offer reader with its explicit layout callback. The
 * disposable fixture has intentionally unconstrained state/candidate
 * columns; the complete role binding and owner are tested separately. */
static int identity(sqlite3 *db,const void *context,R2EvidenceGeneration *queue,R2EvidenceGeneration *target)
{
    (void)context;
    if(sqlite3_get_autocommit(db)) return -1;
    memset(queue->bytes,0x51,16);memset(target->bytes,0x54,16);return 0;
}
static void sql(sqlite3 *db,const char *query)
{
    int rc=sqlite3_exec(db,query,NULL,NULL,NULL);
    if(rc!=SQLITE_OK) fprintf(stderr,"%s: %s\n",query,sqlite3_errmsg(db));
    assert(rc==SQLITE_OK);
}
static R2CIFormationOffer offer(sqlite3 *db,int64_t id)
{
    R2CIFormationOffer o={0};
    assert(r2_ci_formation_offer_read_using_tx(db,id,0,identity,NULL,&o)==1);
    return o;
}
int main(int argc,char **argv)
{
    assert(argc==3);
    const char *valid[]={"1,NULL","2,NULL","2,7","3,NULL","4,NULL"};
    const char *invalid[]={"0,NULL","5,NULL","4294967297,NULL","4294967298,NULL",
        "4294967299,NULL","4294967300,NULL","-4294967295,NULL","-4294967294,NULL",
        "9223372036854775807,NULL","-9223372036854775808,NULL","1.0,NULL","'1',NULL",
        "NULL,NULL","1,7","2,0","2,-1","2,7.0","2,'7'","3,7","4,7"};
    unsigned readers=0,transitions=0;
    for(int journal=0;journal<2;journal++) {
        sqlite3 *db=NULL;char q[256];
        assert(sqlite3_open(argv[journal+1],&db)==SQLITE_OK);
        sql(db,journal?"PRAGMA journal_mode=WAL;":"PRAGMA journal_mode=DELETE;");
        sql(db,"CREATE TABLE ci_formation_offer(id INTEGER PRIMARY KEY,generation BLOB,prior_id INTEGER,turn_id INTEGER,state,candidate);"
            "INSERT INTO ci_formation_offer VALUES(1,x'71717171717171717171717171717171',3,9,1,NULL),(2,x'71717171717171717171717171717171',9,12,1,NULL);");
        for(size_t i=0;i<sizeof(invalid)/sizeof(*invalid);i++) {
            sql(db,"BEGIN IMMEDIATE;");
            assert(snprintf(q,sizeof(q),"UPDATE ci_formation_offer SET (state,candidate)=(%s) WHERE id=1;",invalid[i])>0);sql(db,q);
            R2CIFormationOffer out={0};
            assert(r2_ci_formation_offer_read_using_tx(db,1,0,identity,NULL,&out)==-1 && !out.id);
            assert(!sqlite3_next_stmt(db,NULL));sql(db,"ROLLBACK;");readers++;
        }
        for(size_t i=0;i<sizeof(valid)/sizeof(*valid);i++) {
            for(size_t j=0;j<sizeof(valid)/sizeof(*valid);j++) for(int accepted=0;accepted<=1;accepted++) {
                sql(db,"BEGIN IMMEDIATE;");
                assert(snprintf(q,sizeof(q),"UPDATE ci_formation_offer SET (state,candidate)=(%s) WHERE id=1;",valid[i])>0);sql(db,q);
                R2CIFormationOffer before=offer(db,1);sqlite3_int64 base=sqlite3_total_changes64(db);
                assert(snprintf(q,sizeof(q),"UPDATE ci_formation_offer SET (state,candidate)=(%s) WHERE id=1;",valid[j])>0);sql(db,q);
                R2CIFormationOffer after=offer(db,1);sqlite3_int64 modified=sqlite3_total_changes64(db)-base;
                assert(r2_ci_prepared_formation_disposition_valid(&before,&after,modified,sqlite3_changes64(db),accepted)==(accepted && i==0 && j!=0));
                assert(!sqlite3_next_stmt(db,NULL));sql(db,"ROLLBACK;");transitions++;
            }
            sql(db,"BEGIN IMMEDIATE;");
            assert(snprintf(q,sizeof(q),"UPDATE ci_formation_offer SET (state,candidate)=(%s) WHERE id=1;",valid[i])>0);sql(db,q);
            R2CIFormationOffer before=offer(db,1),other=offer(db,2);
            assert(r2_ci_prepared_formation_disposition_valid(&before,&before,0,1,1)==(i!=0));
            assert(r2_ci_prepared_formation_disposition_valid(&before,&before,0,1,0)==(i==0));
            assert(!r2_ci_prepared_formation_disposition_valid(&before,&other,0,0,1));
            transitions+=3;sql(db,"ROLLBACK;");
        }
        sql(db,"BEGIN IMMEDIATE;");R2CIFormationOffer before=offer(db,1);
        sqlite3_int64 base=sqlite3_total_changes64(db);
        sql(db,"UPDATE ci_formation_offer SET state=2,candidate=7 WHERE id=2;");
        R2CIFormationOffer after=offer(db,1);
        assert(!r2_ci_prepared_formation_disposition_valid(&before,&after,sqlite3_total_changes64(db)-base,sqlite3_changes64(db),1));
        base=sqlite3_total_changes64(db);
        sql(db,"UPDATE ci_formation_offer SET state=2,candidate=7;");after=offer(db,1);
        assert(!r2_ci_prepared_formation_disposition_valid(&before,&after,sqlite3_total_changes64(db)-base,sqlite3_changes64(db),1));
        transitions+=2;sql(db,"ROLLBACK;");
        assert(sqlite3_close(db)==SQLITE_OK);
    }
    printf("Formation ACK: %u malformed read cases, %u disposition cases, %u/%u passed\n",readers,transitions,readers+transitions,readers+transitions);
    return 0;
}
