#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sqlite3.h>
static void sql(sqlite3*d,const char*s){assert(sqlite3_exec(d,s,0,0,0)==SQLITE_OK);}
static void unit(unsigned char*p,unsigned v,int le){p[le?0:1]=v&255;p[le?1:0]=v>>8;}
int main(void){
 printf("sqlite=%s source=%s\n",sqlite3_libversion(),sqlite3_sourceid());
 for(int le=0;le<2;le++){
 sqlite3*d=0;assert(sqlite3_open(":memory:",&d)==SQLITE_OK);
 sql(d,le?"PRAGMA encoding='UTF-16le';CREATE TABLE t(id INTEGER PRIMARY KEY,v TEXT);INSERT INTO t VALUES(1,'x');":"PRAGMA encoding='UTF-16be';CREATE TABLE t(id INTEGER PRIMARY KEY,v TEXT);INSERT INTO t VALUES(1,'x');");
 sqlite3_stmt*w=0,*r=0;assert(sqlite3_prepare_v2(d,"UPDATE t SET v=CAST(?1 AS TEXT) WHERE id=1",-1,&w,0)==SQLITE_OK);assert(sqlite3_prepare_v2(d,"SELECT v FROM t WHERE id=1",-1,&r,0)==SQLITE_OK);
 const unsigned units[]={0x41,0x07ff,0x0800,0xd83d,0xde00,0x5a};
 const unsigned char prefix[]={0x41,0xdf,0xbf,0xe0,0xa0,0x80,0xf0,0x9f,0x98,0x80,0x5a};
 unsigned char buf[14],raw[14];for(int i=0;i<6;i++)unit(buf+2*i,units[i],le);
 unsigned long count=0,storage_different=0,prefix_different=0;
 for(unsigned s=0;s<=65535;s++){
 unit(buf+12,s,le);assert(sqlite3_bind_blob(w,1,buf,sizeof(buf),SQLITE_STATIC)==SQLITE_OK);assert(sqlite3_step(w)==SQLITE_DONE);assert(sqlite3_reset(w)==SQLITE_OK);
 sqlite3_blob*b=0;assert(sqlite3_blob_open(d,"main","t","v",1,0,&b)==SQLITE_OK);int n=sqlite3_blob_bytes(b);if(n!=sizeof(buf))storage_different++;else{assert(sqlite3_blob_read(b,raw,n,0)==SQLITE_OK);if(memcmp(raw,buf,n))storage_different++;}assert(sqlite3_blob_close(b)==SQLITE_OK);
 assert(sqlite3_step(r)==SQLITE_ROW);assert(sqlite3_column_type(r,0)==SQLITE_TEXT);const unsigned char*v=sqlite3_column_text(r,0);int bytes=sqlite3_column_bytes(r,0);if(!v||bytes<(int)sizeof(prefix)||memcmp(v,prefix,sizeof(prefix)))prefix_different++;assert(sqlite3_step(r)==SQLITE_DONE);assert(sqlite3_reset(r)==SQLITE_OK);count++;
 }
 printf("%s cases=%lu storage_different=%lu prefix_different=%lu\n",le?"UTF-16le":"UTF-16be",count,storage_different,prefix_different);assert(sqlite3_finalize(w)==SQLITE_OK);assert(sqlite3_finalize(r)==SQLITE_OK);assert(sqlite3_close(d)==SQLITE_OK);
 }
 return 0;
}
