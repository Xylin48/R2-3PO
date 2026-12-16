#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_runtime.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Materialize the actual original initializer's output before publication.
 * Omitted roles are private in-memory handles, not synthetic schemas.
 * No native owner or runtime-set/native witness is opened by this seed. */
static void open_role(sqlite3 **db,const char *path,int persist)
{
    if(!persist) {assert(sqlite3_open(":memory:",db)==SQLITE_OK);return;}
    int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    assert(fd>=0 && !close(fd));
    assert(sqlite3_open_v2(path,db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_NOFOLLOW,NULL)==SQLITE_OK);
}

int main(int argc,char **argv)
{
    if(argc!=5 || strlen(argv[1])!=1 || argv[1][0]<'1' || argv[1][0]>'3') return 2;
    int count=argv[1][0]-'0';
    sqlite3 *work=NULL,*queue=NULL,*index=NULL;
    open_role(&index,argv[4],1);
    open_role(&queue,argv[3],count>=2);
    open_role(&work,argv[2],count>=3);
    const size_t quota[R2_CI_WORKSPACE_CLASSES]={16,16,8,8,8};
    R2CIRecurrent recurrent={0};
    assert(r2_ci_runtime_prepare(&recurrent,work,queue,index,quota)==R2_CI_PREPARE_OK);
    R2CICoordinator receipt={0};
    assert(r2_ci_runtime_set_read(index,&receipt)==0);
    assert(r2_ci_runtime_queue_history(index)==0);
    assert(!sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(index));
    printf("prepared unpublished persistent roles=%d\n",count);
    return 0;
}
