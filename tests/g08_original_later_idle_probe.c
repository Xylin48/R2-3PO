#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <time.h>
#include <inttypes.h>
#include <stdlib.h>
#include "r2_ci_prepared_open.h"
static uint64_t stamp(clockid_t clock) {
    struct timespec t;assert(clock_gettime(clock,&t)==0);
    return (uint64_t)t.tv_sec*UINT64_C(1000000000)+(uint64_t)t.tv_nsec;
}
static void open_owner(const char *path,sqlite3 **db) {
    assert(sqlite3_open_v2(path,db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_FULLMUTEX|SQLITE_OPEN_NOFOLLOW,NULL)==SQLITE_OK);
    assert(sqlite3_busy_timeout(*db,2000)==SQLITE_OK);
    assert(sqlite3_exec(*db,"PRAGMA foreign_keys=ON;PRAGMA recursive_triggers=ON;PRAGMA synchronous=FULL;",NULL,NULL,NULL)==SQLITE_OK);
}
int main(int argc,char **argv) {
    assert(argc==5);
    unsigned count=(unsigned)strtoul(argv[4],NULL,10);assert(count>0 && count<=10000);
    char buf[2048];FILE *f=fopen(argv[3],"rb");assert(f);size_t n=fread(buf,1,sizeof(buf),f);assert(feof(f)&&!ferror(f));assert(fclose(f)==0);
    R2CIPreparedManifest m={0};assert(!r2_ci_prepared_manifest_decode(buf,n,&m));
    sqlite3 *src=NULL,*dst=NULL;open_owner(argv[1],&src);open_owner(argv[2],&dst);
    R2CIPreparedCutProof p={0};
    uint64_t w=stamp(CLOCK_MONOTONIC),c=stamp(CLOCK_THREAD_CPUTIME_ID);
    assert(r2_ci_prepared_open_state_proof_checked(src,dst,&m,1,&p)==R2_CI_PREPARED_OPEN_CURRENT);
    uint64_t cold_c=stamp(CLOCK_THREAD_CPUTIME_ID)-c,cold_w=stamp(CLOCK_MONOTONIC)-w;
    assert(p.valid && p.fk_checked && !p.phase && p.head==9646);
    assert(r2_ci_prepared_open_state_proof_checked(src,dst,&m,0,&p)==R2_CI_PREPARED_OPEN_CURRENT);
    assert(p.valid && p.fk_checked && !p.phase && p.head==9646);
    sqlite3_int64 sc=sqlite3_total_changes64(src),dc=sqlite3_total_changes64(dst);
    R2CIPreparedCursor original=p.cursor;
#ifdef IDLE_PROFILE
    idle_measure=1;
#endif
    w=stamp(CLOCK_MONOTONIC);c=stamp(CLOCK_THREAD_CPUTIME_ID);
    for(unsigned i=0;i<count;i++) {
        assert(r2_ci_prepared_open_state_proof_checked(src,dst,&m,0,&p)==R2_CI_PREPARED_OPEN_CURRENT);
        assert(p.valid && p.fk_checked && !p.phase && p.head==9646);
        assert(r2_ci_prepared_cut_same_cursor(&original,&p.cursor)&&r2_ci_prepared_cut_same_cursor(&p.cursor,&p.target_cursor));
        assert(sqlite3_get_autocommit(src) && sqlite3_get_autocommit(dst));
        assert(!sqlite3_next_stmt(src,NULL) && !sqlite3_next_stmt(dst,NULL));
    }
    uint64_t warm_c=stamp(CLOCK_THREAD_CPUTIME_ID)-c,warm_w=stamp(CLOCK_MONOTONIC)-w;
#ifdef IDLE_PROFILE
    idle_measure=0;assert(!idle_bad_clock);
#endif
    assert(sqlite3_total_changes64(src)==sc && sqlite3_total_changes64(dst)==dc);
    R2CIPreparedCutProof end={0};assert(r2_ci_prepared_open_state_proof_checked(src,dst,&m,1,&end)==R2_CI_PREPARED_OPEN_CURRENT);
    assert(end.valid && end.fk_checked && end.head==9646 && r2_ci_prepared_cut_same_cursor(&original,&end.cursor));
    assert(sqlite3_close(src)==SQLITE_OK);assert(sqlite3_close(dst)==SQLITE_OK);
    printf("{\"count\":%u,\"head\":9646,\"cold_cpu_ns\":%" PRIu64 ",\"cold_wall_ns\":%" PRIu64 ",\"warm_cpu_ns\":%" PRIu64 ",\"warm_wall_ns\":%" PRIu64,count,cold_c,cold_w,warm_c,warm_w);
#ifdef IDLE_PROFILE
    printf(",\"roles\":[");
    for(int r=0;r<2;r++) {
        printf("%s{\"role\":%d,\"n\":%llu,\"cpu_ns\":%llu,\"wall_ns\":%llu,\"catalog_n\":%llu,\"catalog_cpu_ns\":%llu,\"catalog_wall_ns\":%llu}",r?",":"",r,idle_role_n[r],idle_role_cpu[r],idle_role_wall[r],idle_cat_n[r],idle_cat_cpu[r],idle_cat_wall[r]);
    }
    printf("]");
#endif
    puts("}");return 0;
}
