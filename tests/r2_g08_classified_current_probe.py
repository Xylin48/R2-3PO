from pathlib import Path
import sys

probe, reference = map(Path, sys.argv[1:])
s=probe.read_text()
start="static int guard_fixture(void)"
assert s.count(start)==1
s=s.replace(start,'''
#include "r2_ci_prepared_read.h"
'''+reference.read_text()+r'''
static int count_reads(unsigned event,void *context,void *statement,void *unused)
{
    (void)statement;(void)unused;
    if(event==SQLITE_TRACE_STMT) (*(unsigned *)context)++;
    return 0;
}
static int see_cut(sqlite3 *index,void *context,const R2CIPreparedKnowledgeReadCut *cut)
{
    unsigned *visits=context;
    (*visits)++;
    return r2_ci_prepared_knowledge_read_bound(index,cut)?0:-1;
}
static int compare_classified(R2CIPreparedConnections *p)
{
    const int want=p->state==R2_CI_PREPARED_OPEN_CURRENT?0:R2_CI_PREPARED_READ_PENDING;
    unsigned warm=0;
    if(r2_ci_prepared_read_classified(p->episodic,p->knowledge,&p->manifest,&p->cut_proof,see_cut,&warm)!=want ||
        warm!=(unsigned)(want==0)) return -1;
    if(want==0 && (!p->cut_proof.valid || p->cut_proof.phase || !p->cut_proof.fk_checked)) return -1;
    R2CIPreparedCutProof before=p->cut_proof,after=before;
    unsigned calls[2]={0},queries[2]={0};
    for(unsigned arm=0;arm<2;arm++) {
        if(sqlite3_trace_v2(p->episodic,SQLITE_TRACE_STMT,count_reads,&queries[arm])!=SQLITE_OK ||
            sqlite3_trace_v2(p->knowledge,SQLITE_TRACE_STMT,count_reads,&queries[arm])!=SQLITE_OK) return -1;
        const int rc=arm==0?reference_read_current_mode(p->episodic,p->knowledge,&p->manifest,&before,NULL,see_cut,&calls[arm],1):
            r2_ci_prepared_read_classified(p->episodic,p->knowledge,&p->manifest,&after,see_cut,&calls[arm]);
        if(sqlite3_trace_v2(p->episodic,0,NULL,NULL)!=SQLITE_OK ||
            sqlite3_trace_v2(p->knowledge,0,NULL,NULL)!=SQLITE_OK) return -1;
        if(rc!=want || calls[arm]!=(unsigned)(want==0) || sqlite3_next_stmt(p->episodic,NULL) ||
            sqlite3_next_stmt(p->knowledge,NULL) || !sqlite3_get_autocommit(p->episodic) ||
            !sqlite3_get_autocommit(p->knowledge)) return -1;
    }
    if(want==0) {
        if(queries[1]>=queries[0]) return -1;
    } else if(queries[0]!=queries[1]) return -1;
    fprintf(stderr,"classified %d %u %u\n",want,queries[0],queries[1]);
    return 0;
}
'''+start)
old="        result=p.state;"
assert s.count(old)==1
probe.write_text(s.replace(old,old+"\n        if(compare_classified(&p)) return 2;"))
