#include <sqlite3.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stddef.h>
#include <assert.h>
/* Linux offline diagnostic: preserve original VFS and all I/O methods.
 * Only count elapsed calls; no changes to SQL, sync flags or return codes. */
static sqlite3_vfs diag_vfs,*diag_base;
static size_t diag_offset;
static const char *diag_roles[]={"source","knowledge","queue","workspace","native","other"};
static const char *diag_kinds[]={"main","journal","wal","other"};
typedef struct {const sqlite3_io_methods *original;sqlite3_io_methods methods;unsigned role,kind;} DiagFile;
static struct {uint64_t opens,closes,syncs,sync_ns,sync_max,normal,full,other_flags,writes,write_ns,bytes,errors;} io[6][4];
static uint64_t diag_now(void){struct timespec t;assert(!clock_gettime(CLOCK_MONOTONIC,&t));return (uint64_t)t.tv_sec*1000000000u+t.tv_nsec;}
static DiagFile *diag_file(sqlite3_file *f){return (DiagFile*)((unsigned char*)f+diag_offset);}
static unsigned diag_role(const char *z){if(!z)return 5;const char *p=strrchr(z,'/');p=p?p+1:z;if(!strncmp(p,"episodic.db",11))return 0;if(!strncmp(p,"knowledge.db",12))return 1;if(!strncmp(p,"cognitive-queue.db",18))return 2;if(!strncmp(p,"cognitive-workspace.db",22))return 3;if(!strncmp(p,"r2_memory.db",12))return 4;return 5;}
static int diag_sync(sqlite3_file *f,int flags){DiagFile *d=diag_file(f);uint64_t t=diag_now();int rc=d->original->xSync(f,flags);uint64_t n=diag_now()-t;unsigned r=d->role,k=d->kind;io[r][k].syncs++;io[r][k].sync_ns+=n;if(n>io[r][k].sync_max)io[r][k].sync_max=n;switch(flags&15){case SQLITE_SYNC_NORMAL:io[r][k].normal++;break;case SQLITE_SYNC_FULL:io[r][k].full++;break;default:io[r][k].other_flags++;}io[r][k].errors+=rc!=SQLITE_OK;return rc;}
static int diag_write(sqlite3_file *f,const void *p,int n,sqlite3_int64 off){DiagFile *d=diag_file(f);uint64_t t=diag_now();int rc=d->original->xWrite(f,p,n,off);unsigned r=d->role,k=d->kind;io[r][k].writes++;io[r][k].write_ns+=diag_now()-t;io[r][k].bytes+=(uint64_t)n;io[r][k].errors+=rc!=SQLITE_OK;return rc;}
static int diag_close(sqlite3_file *f){DiagFile *d=diag_file(f);const sqlite3_io_methods *m=d->original;unsigned r=d->role,k=d->kind;f->pMethods=m;int rc=m->xClose(f);io[r][k].closes++;io[r][k].errors+=rc!=SQLITE_OK;return rc;}
static int diag_open(sqlite3_vfs *v,const char *z,sqlite3_file *f,int flags,int *out){(void)v;int rc=diag_base->xOpen(diag_base,z,f,flags,out);if(f->pMethods){DiagFile *d=diag_file(f);memset(d,0,sizeof(*d));d->original=f->pMethods;d->methods=*f->pMethods;d->role=diag_role(z);d->kind=(flags&SQLITE_OPEN_MAIN_DB)?0:(flags&SQLITE_OPEN_MAIN_JOURNAL)?1:(flags&SQLITE_OPEN_WAL)?2:3;d->methods.xClose=diag_close;d->methods.xSync=diag_sync;d->methods.xWrite=diag_write;f->pMethods=&d->methods;io[d->role][d->kind].opens++;io[d->role][d->kind].errors+=rc!=SQLITE_OK;}return rc;}
static void diag_vfs_install(void){assert(sqlite3_initialize()==SQLITE_OK);diag_base=sqlite3_vfs_find(NULL);assert(diag_base&&diag_base->szOsFile>0);diag_offset=((size_t)diag_base->szOsFile+_Alignof(DiagFile)-1)/_Alignof(DiagFile)*_Alignof(DiagFile);diag_vfs=*diag_base;diag_vfs.zName="r2-private-io-count";diag_vfs.pNext=NULL;diag_vfs.szOsFile=(int)(diag_offset+sizeof(DiagFile));diag_vfs.xOpen=diag_open;assert(sqlite3_vfs_register(&diag_vfs,1)==SQLITE_OK);}
typedef struct {sqlite3 *db;sqlite3_int64 changes;uint64_t start;const int *acked;} QueueProbe;
static void queue_probe_begin(QueueProbe *p,sqlite3 *db,const int *ack){p->db=db;p->changes=db?sqlite3_total_changes64(db):0;p->start=diag_now();p->acked=ack;}
static void queue_probe_end(QueueProbe *p){if(!p->db)return;printf("QUEUE\t%lld\t%llu\t%d\t%d\n",(long long)(sqlite3_total_changes64(p->db)-p->changes),(unsigned long long)(diag_now()-p->start),p->acked?*p->acked:-1,sqlite3_get_autocommit(p->db));}
static void diag_vfs_emit(void){for(unsigned r=0;r<6;r++)for(unsigned k=0;k<4;k++)if(io[r][k].opens){printf("VFS\t%s\t%s\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\n",diag_roles[r],diag_kinds[k],(unsigned long long)io[r][k].opens,(unsigned long long)io[r][k].closes,(unsigned long long)io[r][k].syncs,(unsigned long long)io[r][k].sync_ns,(unsigned long long)io[r][k].sync_max,(unsigned long long)io[r][k].normal,(unsigned long long)io[r][k].full,(unsigned long long)io[r][k].other_flags,(unsigned long long)io[r][k].writes,(unsigned long long)io[r][k].write_ns,(unsigned long long)io[r][k].bytes,(unsigned long long)io[r][k].errors); }assert(sqlite3_vfs_unregister(&diag_vfs)==SQLITE_OK);fflush(stdout);}
