#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sqlite3.h>
#include "r2_ci_candidate_history.h"

/* Actual shared decoders; disposable rows deliberately omit CHECK
 * constraints to exercise invalid values before they are narrowed. */
static void sql(sqlite3 *db,const char *q)
{
    int rc=sqlite3_exec(db,q,NULL,NULL,NULL);
    if(rc!=SQLITE_OK) fprintf(stderr,"%s: %s\n",q,sqlite3_errmsg(db));
    assert(rc==SQLITE_OK);
}

static void journal_mode(sqlite3 *db,int wal)
{
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(db,"PRAGMA journal_mode;",-1,&st,NULL)==SQLITE_OK && sqlite3_step(st)==SQLITE_ROW);
    const unsigned char *mode=sqlite3_column_text(st,0);
    assert(mode && !sqlite3_stricmp((const char *)mode,wal?"wal":"delete"));
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
}
static void relation(sqlite3 *db,const char *owner,int expected)
{
    char q[256];sqlite3_stmt *st=NULL;R2EvidenceKey key={0};
    assert(snprintf(q,sizeof(q),"SELECT x'71717171717171717171717171717171',%s,9223372036854775807;",owner)>0);
    assert(sqlite3_prepare_v2(db,q,-1,&st,NULL)==SQLITE_OK && sqlite3_step(st)==SQLITE_ROW);
    assert(r2_ci_relation_key(st,0,&key)==(expected?0:-1));
    if(expected) assert((int)key.owner==expected && key.id==INT64_MAX);
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
}
static void history(sqlite3 *db,const char *polarity,const char *basis,const char *owner,const char *root,int valid,int p,int b)
{
    char q[512];sqlite3_stmt *st=NULL;R2CIHistoryRow row={0};
    assert(snprintf(q,sizeof(q),"SELECT 7,%s,%s,9223372036854775807,9223372036854775807,zeroblob(32),zeroblob(32),"
        "x'71717171717171717171717171717171',%s,9,x'71717171717171717171717171717171',%s,9;",polarity,basis,owner,root)>0);
    assert(sqlite3_prepare_v2(db,q,-1,&st,NULL)==SQLITE_OK && sqlite3_step(st)==SQLITE_ROW);
    assert(r2_ci_history_row_read(st,&row)==(valid?0:-1));
    if(valid) assert(row.id==7 && row.polarity==p && (int)row.lineage.basis==b &&
        row.lineage.evidence.key.owner==(b==1?R2_EVIDENCE_LIFE_LOG:R2_EVIDENCE_SENSORY_INDEX) &&
        row.lineage.root.key.owner==R2_EVIDENCE_LIFE_LOG && row.lineage.root.revision==INT64_MAX && !row.lineage.root.observation);
    else assert(!row.id && !row.polarity && !row.lineage.basis);
    assert(sqlite3_step(st)==SQLITE_DONE && sqlite3_finalize(st)==SQLITE_OK);
}
static void episode(sqlite3 *db,int expected,int sensory)
{
    R2CITurnEpisode out={0};
    assert(r2_ci_read_turn_snapshot(db,1,&out)==expected);
    if(expected==1) assert(out.id==1 && out.revision==INT64_MAX && out.anchor.owner==R2_EVIDENCE_LIFE_LOG &&
        out.anchor.id==9 && out.has_sensory==sensory && (!sensory || out.sensory.owner==R2_EVIDENCE_SENSORY_INDEX));
    else assert(!out.id && !out.revision && !out.anchor.id && !out.has_sensory);
    assert(!sqlite3_next_stmt(db,NULL));
}
static void put(sqlite3 *db,int is_role,int member,const char *value)
{
    char q[256];
    assert(snprintf(q,sizeof(q),"UPDATE %s SET %s=%s WHERE %s=%d;",
        is_role?"ci_member":"ci_ref",is_role?"role":"owner",value,is_role?"ref_id":"id",member)>0);
    sql(db,q);
}
static const char *number(char out[32],int64_t n)
{
    assert(snprintf(out,32,"%" PRId64,n)>0);return out;
}
int main(int argc,char **argv)
{
    assert(argc==3);
    const int64_t wrap=INT64_C(4294967296);
    const char *types[]={"NULL","1.0","'1'","x'01'"};
    unsigned keys=0,rows=0,episodes=0;
    for(int journal=0;journal<2;journal++) {
        sqlite3 *db=NULL;char n[32],p[32],b[32];
        assert(sqlite3_open(argv[journal+1],&db)==SQLITE_OK);
        sql(db,journal?"PRAGMA journal_mode=WAL;":"PRAGMA journal_mode=DELETE;");journal_mode(db,journal);
        sql(db,"CREATE TABLE ci_ref(id INTEGER PRIMARY KEY,generation,owner,native_id);"
            "CREATE TABLE ci_episode(id INTEGER PRIMARY KEY,revision,anchor_ref,kind);"
            "CREATE TABLE ci_member(episode_id,ref_id,role);"
            "INSERT INTO ci_ref VALUES(1,x'71717171717171717171717171717171',2,9),(2,x'71717171717171717171717171717171',5,9);"
            "INSERT INTO ci_episode VALUES(1,9223372036854775807,1,'conversation_turn');"
            "INSERT INTO ci_member VALUES(1,1,1),(1,2,2);");
        for(int owner=0;owner<=8;owner++) for(int alias=-1;alias<=1;alias++) {
            relation(db,number(n,owner+alias*wrap),!alias && owner>=1 && owner<=7?owner:0);keys++;
        }
        for(size_t i=0;i<sizeof(types)/sizeof(*types);i++) {relation(db,types[i],0);keys++;}
        for(int polarity=-1;polarity<=1;polarity+=2) for(int basis=1;basis<=2;basis++) {
            const char *owner=basis==1?"2":"5";
            number(p,polarity);number(b,basis);
            history(db,p,b,owner,"2",1,polarity,basis);rows++;
            for(int alias=-1;alias<=1;alias+=2) {
                history(db,number(n,polarity+alias*wrap),b,owner,"2",0,0,0);rows++;
                history(db,p,number(n,basis+alias*wrap),owner,"2",0,0,0);rows++;
                history(db,p,b,number(n,(basis==1?2:5)+alias*wrap),"2",0,0,0);rows++;
                history(db,p,b,owner,number(n,2+alias*wrap),0,0,0);rows++;
            }
            for(size_t i=0;i<sizeof(types)/sizeof(*types);i++) {
                history(db,types[i],b,owner,"2",0,0,0);rows++;
                history(db,p,types[i],owner,"2",0,0,0);rows++;
            }
        }
        episode(db,1,1);episodes++;
        sql(db,"BEGIN IMMEDIATE;DELETE FROM ci_member WHERE ref_id=2;");
        episode(db,1,0);episodes++;sql(db,"ROLLBACK;");
        for(int member=1;member<=2;member++) for(int role=0;role<=1;role++) {
            int valid=role?member:member==1?2:5;
            for(int alias=-1;alias<=1;alias+=2) {
                sql(db,"BEGIN IMMEDIATE;");put(db,role,member,number(n,valid+alias*wrap));
                episode(db,-1,0);episodes++;sql(db,"ROLLBACK;");
            }
            for(size_t i=0;i<sizeof(types)/sizeof(*types);i++) {
                sql(db,"BEGIN IMMEDIATE;");put(db,role,member,types[i]);
                episode(db,-1,0);episodes++;sql(db,"ROLLBACK;");
            }
        }
        assert(sqlite3_close(db)==SQLITE_OK);
    }
    printf("Lineage values: %u reference, %u history, %u episode checks; %u/%u passed\n",
        keys,rows,episodes,keys+rows+episodes,keys+rows+episodes);
    return 0;
}
