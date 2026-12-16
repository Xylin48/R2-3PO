#include "r2_sqlite_profile.h"
#include <assert.h>
int main(void)
{
    sqlite3 *db=NULL;
    assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    R2SQLiteProfile p={0};R2SQLiteProfileReport v={0};
    r2_sqlite_profile_begin(&p,db,0);
    assert(!r2_sqlite_profile_finish(&p,&v));
    assert(sqlite3_exec(db,"CREATE TABLE evidence(id INTEGER PRIMARY KEY,value TEXT);"
        "INSERT INTO evidence VALUES(1,'a'),(2,'b'),(3,'c');",NULL,NULL,NULL)==SQLITE_OK);
    r2_sqlite_profile_begin(&p,db,1);
    sqlite3_stmt *st=NULL;
    assert(sqlite3_prepare_v2(db,"SELECT value FROM evidence ORDER BY value DESC;",-1,&st,NULL)==SQLITE_OK);
    for(int run=0;run<2;run++) {
        int rows=0,rc;
        while((rc=sqlite3_step(st))==SQLITE_ROW) rows++;
        assert(rows==3 && rc==SQLITE_DONE && sqlite3_reset(st)==SQLITE_OK);
    }
    assert(sqlite3_finalize(st)==SQLITE_OK);
    assert(sqlite3_exec(db,"UPDATE evidence SET value='d' WHERE id=3;",NULL,NULL,NULL)==SQLITE_OK);
    assert(r2_sqlite_profile_finish(&p,&v)==1 && v.valid && v.cache_valid);
    assert(v.statements==3 && v.readonly_statements==2 && v.vm_steps>0 && v.sorts==2);
    assert(v.fullscan_steps>=4 && v.cache_bytes>0 && v.readonly_rows==6);
    for(size_t i=0;i<4;i++) assert(v.cache[i]>=0);
    assert(!p.requested && !p.attached);
    r2_sqlite_profile_begin(&p,db,1);
    assert(sqlite3_exec(db,"SELECT 1;",NULL,NULL,NULL)==SQLITE_OK);
    assert(r2_sqlite_profile_finish(&p,&v)==1 && v.valid && v.statements==1 && v.readonly_statements==1 && v.readonly_rows==1);
    assert(sqlite3_close(db)==SQLITE_OK);
    puts("SQLite profile: disabled, repeated statement, cache deltas and independent interval passed.");
    return 0;
}
