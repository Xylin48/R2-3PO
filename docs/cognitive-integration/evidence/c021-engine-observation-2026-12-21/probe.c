#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sqlite3.h>
#include <time.h>
#define R2_EVIDENCE_STORAGE_UNSUPPORTED (-3)
/* Extract of r2_evidence_sqlite.h at 0ec36dc3, lines 408 onward. */
static inline int r2_evidence_utf16_cost(sqlite3_blob *blob,int bytes,int little_endian,
    int compare_turn,int *length,int *turn)
{
    if(bytes%2) return R2_EVIDENCE_STORAGE_UNSUPPORTED;
    static const char tag[]="conversation_turn";
    int matches=compare_turn && bytes==2*((int)sizeof(tag)-1);
    unsigned high_surrogate=0;
    int64_t utf8_bytes=0;
    unsigned char buf[4096];
    for(int offset=0;offset<bytes;) {
        int take=bytes-offset<(int)sizeof(buf)?bytes-offset:(int)sizeof(buf);
        if(sqlite3_blob_read(blob,buf,take,offset)!=SQLITE_OK) return -1;
        for(int i=0;i<take;i+=2) {
            unsigned scalar=buf[i+(little_endian?0:1)] | ((unsigned)buf[i+(little_endian?1:0)]<<8);
            if(matches && scalar!=(unsigned char)tag[(offset+i)/2]) matches=0;
            if(high_surrogate) {
                if(scalar<0xdc00 || scalar>0xdfff) return R2_EVIDENCE_STORAGE_UNSUPPORTED;
                scalar=0x10000+((high_surrogate-0xd800)<<10)+(scalar-0xdc00);
                high_surrogate=0;
            } else if(scalar>=0xd800 && scalar<=0xdfff) {
                if(scalar>=0xdc00) return R2_EVIDENCE_STORAGE_UNSUPPORTED;
                high_surrogate=scalar;
                continue;
            }
            if(!scalar || scalar==0xfeff || (scalar>=0xfdd0 && scalar<=0xfdef) ||
                (scalar&0xffff)>=0xfffe) return R2_EVIDENCE_STORAGE_UNSUPPORTED;
            utf8_bytes+=scalar<0x80?1:scalar<0x800?2:scalar<0x10000?3:4;
        }
        offset+=take;
    }
    if(high_surrogate || utf8_bytes>INT_MAX) return R2_EVIDENCE_STORAGE_UNSUPPORTED;
    *length=(int)utf8_bytes;
    if(compare_turn) *turn=matches;
    return 0;
}
static int64_t now(void){struct timespec ts;assert(clock_gettime(CLOCK_MONOTONIC,&ts)==0);return (int64_t)ts.tv_sec*1000000000+ts.tv_nsec;}
static void sql(sqlite3*d,const char*s){char*e=NULL;int rc=sqlite3_exec(d,s,NULL,NULL,&e);if(rc!=SQLITE_OK){fprintf(stderr,"SQL rc=%d %s\n",rc,e?e:"");abort();}sqlite3_free(e);}
static sqlite3_int64 before;
static int64_t start;
static void begin(void){sqlite3_int64 u,h;assert(!sqlite3_status64(SQLITE_STATUS_MEMORY_USED,&before,&u,1));assert(!sqlite3_status64(SQLITE_STATUS_MALLOC_SIZE,&u,&h,1));start=now();}
static void finish(const char*mode,int bytes,int amb,const char*enc){int64_t elapsed=now()-start;sqlite3_int64 cur,peak,u,largest;assert(!sqlite3_status64(SQLITE_STATUS_MEMORY_USED,&cur,&peak,0));assert(!sqlite3_status64(SQLITE_STATUS_MALLOC_SIZE,&u,&largest,0));printf("%s,%d,%d,%s,%"PRId64",%lld,%lld,%lld,%lld\n",enc,bytes,amb,mode,elapsed,(long long)before,(long long)peak,(long long)(peak-before),(long long)largest);fflush(stdout);}
int main(int argc,char**argv){assert(argc==4);const char*enc=argv[1];int mib=atoi(argv[2]),amb=atoi(argv[3]);int bytes=mib*1024*1024;int utf8=!strcmp(enc,"UTF-8");assert(!sqlite3_config(SQLITE_CONFIG_MEMSTATUS,1));sqlite3*d=NULL;assert(!sqlite3_open_v2("probe.db",&d,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE,NULL));char*ddl=sqlite3_mprintf("PRAGMA encoding=%Q;CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY AUTOINCREMENT);CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY AUTOINCREMENT,event_id INTEGER NOT NULL UNIQUE,user_text TEXT NOT NULL,assistant_text TEXT NOT NULL,FOREIGN KEY(event_id) REFERENCES r2_log_events(id));INSERT INTO r2_log_events DEFAULT VALUES;INSERT INTO r2_log_conversations(event_id,user_text,assistant_text)VALUES(1,'c021 archive','reply');",enc);sql(d,ddl);sqlite3_free(ddl);
const char*update=amb?"UPDATE main.r2_log_conversations SET user_text=replace(hex(zeroblob(?1)),'0','a')||char(0) WHERE event_id=?2;":"UPDATE main.r2_log_conversations SET user_text=replace(hex(zeroblob(?1)),'0','a') WHERE event_id=?2;";sqlite3_stmt*st=NULL;assert(!sqlite3_prepare_v2(d,update,-1,&st,NULL));assert(!sqlite3_bind_int64(st,1,bytes/2));assert(!sqlite3_bind_int64(st,2,1));assert(sqlite3_step(st)==SQLITE_DONE);assert(!sqlite3_finalize(st));
/* Drop the connection's cache state before each visit, but not OS cache. */
for(int mode=0;mode<2;mode++){assert(!sqlite3_close(d));assert(!sqlite3_open_v2("probe.db",&d,SQLITE_OPEN_READWRITE,NULL));begin();if(mode==0){sqlite3_blob*b=NULL;assert(!sqlite3_blob_open(d,"main","r2_log_conversations","user_text",1,0,&b));int stored=sqlite3_blob_bytes(b),n=stored,t=0,rc=0;if(!utf8)rc=r2_evidence_utf16_cost(b,stored,!strcmp(enc,"UTF-16le"),0,&n,&t);assert(!sqlite3_blob_close(b));assert(rc==(amb&&!utf8?R2_EVIDENCE_STORAGE_UNSUPPORTED:0));if(!rc)assert(n==bytes+amb);finish(rc?"incremental_then_requires_exact":"incremental",bytes,amb,enc);}else{assert(!sqlite3_prepare_v2(d,"SELECT \"user_text\" FROM main.\"r2_log_conversations\" WHERE _rowid_=?1;",-1,&st,NULL));assert(!sqlite3_bind_int64(st,1,1));assert(sqlite3_step(st)==SQLITE_ROW);assert(sqlite3_column_type(st,0)==SQLITE_TEXT);const unsigned char*v=sqlite3_column_text(st,0);assert(v&&sqlite3_column_bytes(st,0)==bytes+amb);assert(v[0]=='a'&&v[bytes-1]=='a');if(amb)assert(v[bytes]==0);assert(sqlite3_step(st)==SQLITE_DONE);assert(!sqlite3_finalize(st));finish("exact_single_field",bytes,amb,enc);}}
/* Independently check full native value after the measured visits. */
assert(!sqlite3_prepare_v2(d,"SELECT user_text FROM main.r2_log_conversations WHERE event_id=1;",-1,&st,NULL));assert(sqlite3_step(st)==SQLITE_ROW);const unsigned char*v=sqlite3_column_text(st,0);assert(v&&sqlite3_column_bytes(st,0)==bytes+amb);for(int i=0;i<bytes;i++)assert(v[i]=='a');if(amb)assert(v[bytes]==0);assert(sqlite3_step(st)==SQLITE_DONE);assert(!sqlite3_finalize(st));assert(!sqlite3_close(d));return 0;}
