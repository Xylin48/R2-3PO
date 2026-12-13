#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_runtime.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int64_t scalar(sqlite3 *db,const char *query)
{
    int64_t value=-1;
    assert(!r2_ci_scalar(db,query,&value));
    return value;
}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static int relation_reader(void *ctx,int64_t id,R2EvidenceRelationBundle *out)
{return r2_evidence_read_relation_bundle_sqlite(ctx,id,out);}
typedef struct {sqlite3 *src,*changed;const char *sql;int fired,unavailable;} RefreshRace;
static int refresh_race(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{
    RefreshRace *r=ctx;int rc=reader(r->src,owner,after,through,limit,out);
    if(!rc && !r->fired) {
        sql(r->changed,r->sql);r->fired=1;
        if(r->unavailable) {r2_evidence_scoped_release(out);return -1;}
    }
    return rc;
}
static void restore_token(sqlite3 *db,const char *query,const R2EvidenceGeneration *token)
{
    sqlite3_stmt *st=NULL;assert(sqlite3_prepare_v2(db,query,-1,&st,NULL)==SQLITE_OK &&
        sqlite3_bind_blob(st,1,token->bytes,16,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_step(st)==SQLITE_DONE && sqlite3_changes(db)==1 && sqlite3_finalize(st)==SQLITE_OK);
}
static R2CIRevision refresh(sqlite3 *idx,sqlite3 *src,R2EvidenceKey key)
{
    R2CIRevision r={0};R2EvidenceScopedPage p={0};
    assert(!r2_ci_revision_refresh(idx,&key,reader,src,&r,&p));
    r2_evidence_scoped_release(&p);return r;
}
static void drain(R2CIRecurrent *r,sqlite3 *work,sqlite3 *queue,sqlite3 *idx,sqlite3 *src)
{
    for(int i=0;i<100;i++) {
        R2CITick tick={0};assert(!r2_ci_coordinator_tick(&r->maintenance,work,queue,idx,reader,src,8,NULL,NULL,&tick) && !tick.blocked);
        if(tick.idle==3) return;
    }
    assert(0 && "maintenance did not drain");
}
static int64_t hypothesis(sqlite3 *idx,sqlite3 *src,R2EvidenceKey a,R2EvidenceKey b,const char *scope)
{
    int64_t id=0;assert(!r2_ci_candidate_create(idx,&a,&b,"proposed_relation",scope,reader,src,&id) && id>0);return id;
}
typedef struct {size_t statements,schema_probes;} DiscoveryTrace;
static int discovery_trace(unsigned event,void *context,void *statement,void *unused)
{
    (void)unused;
    DiscoveryTrace *trace=context;
    if(event==SQLITE_TRACE_STMT) {
        trace->statements++;
        const char *query=sqlite3_sql(statement);
        if(query && strstr(query,"name='ci_candidate_cue'")) trace->schema_probes++;
    }
    return 0;
}
/* Compare the same bound and cue identities using single-key and batched
 * discovery. Include duplicate native keys, absent IDs, another generation
 * and the high cue bit. Results must not depend on SQL traversal order. */
static void check_discovery_batch(sqlite3 *idx,R2EvidenceKey a,R2EvidenceKey b,
    R2EvidenceKey c,R2EvidenceKey mirror,int64_t first)
{
    R2EvidenceKey missing=a,replaced=a;
    missing.id=INT64_MAX;
    replaced.generation.bytes[0]^=0x80;
    if(!r2_evidence_generation_valid(&replaced.generation)) replaced.generation.bytes[1]=1;
    const R2EvidenceKey choices[]={a,b,c,mirror,missing,replaced};
    R2EvidenceKey keys[R2_CI_WORKSPACE_MAX];
    uint64_t bits[R2_CI_WORKSPACE_MAX];
    for(size_t i=0;i<R2_CI_WORKSPACE_MAX;i++) {
        keys[i]=choices[i%(sizeof(choices)/sizeof(choices[0]))];
        bits[i]=UINT64_C(1)<<i;
    }
    const size_t counts[]={1,12,R2_CI_WORKSPACE_MAX};
    const size_t caps[]={1,2,4,8};
    const int64_t cursors[]={0,first};
    int writes=sqlite3_total_changes(idx);
    sql(idx,"BEGIN;");
    for(int kind=R2_CI_KNOWLEDGE_HYPOTHESIS;kind<=R2_CI_KNOWLEDGE_ASSOCIATION;kind++)
        for(size_t i=0;i<sizeof(counts)/sizeof(counts[0]);i++)
            for(size_t j=0;j<sizeof(caps)/sizeof(caps[0]);j++)
                for(size_t k=0;k<sizeof(cursors)/sizeof(cursors[0]);k++) {
                    R2CIKnowledgeItem single[8]={0},batch[8]={0};
                    size_t sn=0,bn=0;
                    DiscoveryTrace before={0},after={0};
                    assert(sqlite3_trace_v2(idx,SQLITE_TRACE_STMT,discovery_trace,&before)==SQLITE_OK);
                    for(size_t cue=0;cue<counts[i];cue++)
                        assert(!r2_ci_knowledge_collect_key(idx,kind,&keys[cue],
                            cursors[k],INT64_MAX,caps[j],bits[cue],single,&sn));
                    assert(sqlite3_trace_v2(idx,SQLITE_TRACE_STMT,discovery_trace,&after)==SQLITE_OK);
                    assert(!r2_ci_knowledge_collect_many(idx,kind,keys,bits,counts[i],
                        cursors[k],INT64_MAX,caps[j],batch,&bn));
                    assert(sqlite3_trace_v2(idx,0,NULL,NULL)==SQLITE_OK);
                    assert(sn==bn && bn<=caps[j]);
                    for(size_t item=0;item<sn;item++)
                        assert(single[item].id==batch[item].id && single[item].matched==batch[item].matched);
                    if(kind==R2_CI_KNOWLEDGE_HYPOTHESIS) {
                        assert(before.schema_probes==counts[i] && after.schema_probes==1);
                        assert(before.statements-after.statements==counts[i]-1);
                    } else assert(!before.schema_probes && !after.schema_probes &&
                        before.statements==after.statements);
                }
    R2CIKnowledgeItem empty[1]={0};size_t n=0;
    assert(!r2_ci_knowledge_collect_many(idx,R2_CI_KNOWLEDGE_HYPOTHESIS,
        NULL,NULL,0,0,INT64_MAX,1,empty,&n) && !n);
    keys[1].id=0;
    assert(r2_ci_knowledge_collect_many(idx,R2_CI_KNOWLEDGE_HYPOTHESIS,
        keys,bits,2,0,INT64_MAX,1,empty,&n)==-1 && !n);
    sql(idx,"COMMIT;");
    assert(sqlite3_total_changes(idx)==writes && sqlite3_get_autocommit(idx));
}
/* Repeatable native-store pressure regression. No timing threshold:
 * actual robot performance depends on hardware and source-owner load. */
static void pressure_open(const char *dir,const char *name,sqlite3 **db)
{
    char path[256];int n=snprintf(path,sizeof(path),"%s/%s",dir,name);
    assert(n>0 && n<(int)sizeof(path) && !sqlite3_open(path,db));
    sql(*db,"PRAGMA journal_mode=WAL;PRAGMA synchronous=NORMAL;");
}
static void pressure_remove(const char *dir,const char *name)
{
    char path[256];int n=snprintf(path,sizeof(path),"%s/%s",dir,name);
    assert(n>0 && n<(int)sizeof(path) && !unlink(path));
}
static void pressure_ack(sqlite3 *queue,sqlite3 *idx,sqlite3 *src,int64_t id)
{
    R2CIJob job={0};
    assert(!r2_ci_job_claim(queue,id,&job) &&
        !r2_ci_job_process(queue,idx,&job,reader,src));
    assert(r2_ci_job_read(queue,id,&job)==1 && job.state==R2_CI_JOB_ACKED);
}
static void native_pressure(void)
{
    enum {N=2000,ACTIVE=64,ROUNDS=8};
    sqlite3 *src=NULL,*idx=NULL,*queue=NULL,*work=NULL;
    char dir[]="/tmp/r2-ci-native-pressure-XXXXXX";assert(mkdtemp(dir));
    pressure_open(dir,"native.db",&src);pressure_open(dir,"index.db",&idx);
    pressure_open(dir,"queue.db",&queue);pressure_open(dir,"work.db",&work);
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<2000) "
        "INSERT INTO r2_log_events SELECT i,'a','a',i,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0 FROM n;"
        "INSERT INTO r2_log_pending_conversations SELECT id,printf('user observation %d',id),printf('assistant interpretation %d',id) FROM r2_log_events;");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t quota[5]={16,16,16,8,8};R2CIRecurrent r={0};
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quota)==R2_CI_PREPARE_OK);
    assert(!r2_ci_recurrent_enable_knowledge(&r,work,queue,idx));
    R2EvidenceBounds bounds={0};
    assert(!r2_evidence_read_bounds_sqlite(src,R2_EVIDENCE_LIFE_LOG,&bounds) && bounds.through==N);
    int64_t scan=0;assert(!r2_ci_turn_queue_scan_begin(queue,idx,&bounds,&scan));
    int sw=sqlite3_total_changes(src);
    for(int i=0;i<N;i++)
        assert(r2_ci_turn_queue_scan_step(queue,idx,scan,reader,src)==(i==N-1));
    assert(scalar(queue,"SELECT count(*) FROM ci_job;")==N && sqlite3_total_changes(src)==sw);
    for(int64_t id=1;id<=N;id++) pressure_ack(queue,idx,src,id);
    assert(scalar(idx,"SELECT count(*) FROM ci_episode;")==N &&
        scalar(queue,"SELECT count(*) FROM ci_job WHERE state=5;")==N);
    R2CIWorkspace w={0};assert(!r2_ci_workspace_load(work,&w));
    int64_t episodes[ACTIVE]={0};
    for(int i=0;i<ACTIVE;i++) {
        R2EvidenceKey key={g,R2_EVIDENCE_LIFE_LOG,i+1};R2CIRevision receipt={0};
        assert(r2_ci_revision_read(idx,&key,&receipt)==1 &&
            r2_ci_receipt_read(idx,&receipt,&episodes[i])==1 && episodes[i]>0);
        R2CIFocusClass priority=i<48?(R2CIFocusClass)(i/16+1):
            i<56?R2_CI_FOCUS_TASK:R2_CI_FOCUS_BACKGROUND;
        int64_t activation=0;
        assert(!r2_ci_workspace_activate(&w,idx,&receipt,priority,&activation) && activation==i+1);
    }
    assert(!r2_ci_workspace_checkpoint(work,&w) && w.count==ACTIVE);
    for(int round=0;round<ROUNDS;round++) {
        sql(src,"UPDATE r2_log_pending_conversations SET assistant_text=assistant_text||' corrected' WHERE event_id<=64;");
        sw=sqlite3_total_changes(src);
        for(int i=0;i<ACTIVE;i++) {
            r.next=R2_CI_RECURRENT_REFRESH;R2CIRecurrentStep step={0};
            assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&step) &&
                step.lane==R2_CI_RECURRENT_REFRESH && step.status==R2_CI_RECURRENT_PROGRESS &&
                step.sweep_complete==(i==ACTIVE-1));
            R2CICueRefresh *out=&step.page.refresh;
            assert(out->activation==i+1 && out->job>0 && out->latest.revision==round+2 &&
                out->observed==R2_CI_INVALID && !step.fault.id);
            pressure_ack(queue,idx,src,out->job);
            R2CIJob job={0};
            assert(r2_ci_job_read(queue,out->job,&job)==1 && job.episode==episodes[i]);
        }
        assert(sqlite3_total_changes(src)==sw && !r.refresh.after && !r.refresh.through &&
            sqlite3_get_autocommit(idx) && sqlite3_get_autocommit(queue) && sqlite3_get_autocommit(work));
    }
    assert(scalar(idx,"SELECT count(*) FROM ci_episode;")==N &&
        scalar(queue,"SELECT count(*) FROM ci_job WHERE state=5;")==N+ACTIVE*ROUNDS &&
        scalar(queue,"SELECT count(*) FROM ci_job;")==N+ACTIVE*ROUNDS);
    int qw=sqlite3_total_changes(queue);
    for(int i=0;i<ACTIVE;i++) {
        R2CICueRefresh out={0};R2CIJob job={0};
        assert(r2_ci_workspace_refresh_next(&r.maintenance,work,queue,idx,i,ACTIVE,reader,src,&out)==1 &&
            out.activation==i+1 && out.job>0 && r2_ci_job_read(queue,out.job,&job)==1 &&
            job.state==R2_CI_JOB_ACKED && job.episode==episodes[i]);
    }
    R2CIWorkspace saved={0};
    assert(sqlite3_total_changes(queue)==qw && sqlite3_total_changes(src)==sw &&
        scalar(queue,"SELECT count(*) FROM ci_job;")==N+ACTIVE*ROUNDS &&
        !r2_ci_workspace_load(work,&saved) && r2_ci_workspace_equal(&w,&saved));
    assert(!sqlite3_close(src) && !sqlite3_close(idx) && !sqlite3_close(queue) && !sqlite3_close(work));
    pressure_remove(dir,"native.db");pressure_remove(dir,"index.db");
    pressure_remove(dir,"queue.db");pressure_remove(dir,"work.db");assert(!rmdir(dir));
}
int main(void)
{
    sqlite3 *src=NULL,*idx=NULL,*queue=NULL,*work=NULL;
    char path[]="/tmp/r2-ci-knowledge-cache-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && !close(fd));
    assert(!sqlite3_open(":memory:",&src) && !sqlite3_open(":memory:",&idx) && !sqlite3_open(":memory:",&queue) && !sqlite3_open(path,&work));
    sql(src,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_sensory_journal(event_id INTEGER PRIMARY KEY,journal_kind TEXT,indexed_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_diary_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER,linked_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_reflection_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER);"
        "CREATE TABLE r2_log_links(id INTEGER PRIMARY KEY,from_event_id INTEGER,to_event_id INTEGER,relationship TEXT,notes TEXT,created_utc TEXT);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(2,'a','a',2,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),(3,'a','a',3,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'one','reply'),(2,'two','reply'),(3,'three','reply');"
        "INSERT INTO r2_sensory_journal VALUES(1,'conversation','a');"
        "INSERT INTO r2_log_links VALUES(1,1,2,'related','original','a'),(2,2,3,'related',NULL,'a');");
    R2EvidenceGeneration g={0};assert(!r2_evidence_generation_ensure(src,&g));
    size_t quotas[5]={2,2,2,2,2};R2CIRecurrent r={0};
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quotas)==R2_CI_PREPARE_OK);
    R2EvidenceKey a={g,R2_EVIDENCE_LIFE_LOG,1},b={g,R2_EVIDENCE_LIFE_LOG,2},c={g,R2_EVIDENCE_LIFE_LOG,3},mirror={g,R2_EVIDENCE_SENSORY_INDEX,1};
    R2CIRegistryOwner owner={0};assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_LIFE_LOG,reader,src,&owner));
    assert(!r2_ci_registry_probe(idx,R2_EVIDENCE_SENSORY_INDEX,reader,src,&owner));
    R2CIRevision ar=refresh(idx,src,a),br=refresh(idx,src,b),cr=refresh(idx,src,c);
    int64_t first=hypothesis(idx,src,a,b,"first scope"),second=hypothesis(idx,src,b,c,"second scope"),third=hypothesis(idx,src,c,b,"third scope");
    assert(!r2_ci_candidate_add(idx,first,&a,1,reader,src) && !r2_ci_candidate_add(idx,first,&mirror,1,reader,src));
    assert(!r2_ci_candidate_add(idx,first,&b,-1,reader,src));
    assert(!r2_ci_candidate_add(idx,third,&a,1,reader,src));
    R2CIWorkspace w={0};int64_t aid=0,bid=0,cid=0;
    assert(!r2_ci_workspace_load(work,&w));
    assert(!r2_ci_workspace_activate(&w,idx,&ar,R2_CI_FOCUS_REQUEST,&aid));
    assert(!r2_ci_workspace_activate(&w,idx,&br,R2_CI_FOCUS_BACKGROUND,&bid));
    assert(!r2_ci_workspace_activate(&w,idx,&cr,R2_CI_FOCUS_TASK,&cid));
    assert(!r2_ci_workspace_deactivate(&w,cid,0) && !r2_ci_workspace_checkpoint(work,&w));
    R2EvidenceRelationBundle bundle={0};int64_t edge=0,edge2=0;
    assert(!relation_reader(src,1,&bundle) && !r2_ci_ingest_relation_bundle(idx,&bundle,&edge));
    r2_evidence_relation_bundle_release(&bundle);
    assert(!relation_reader(src,2,&bundle) && !r2_ci_ingest_relation_bundle(idx,&bundle,&edge2));
    r2_evidence_relation_bundle_release(&bundle);
    R2CIAssociation assoc={0};assert(r2_ci_assoc_refresh(idx,edge,relation_reader,src,&assoc)==R2_CI_ASSOC_READY);
    check_discovery_batch(idx,a,b,c,mirror,first);
    R2CIKnowledgePage p={0};int sw=sqlite3_total_changes(src),iw=sqlite3_total_changes(idx),ww=sqlite3_total_changes(work);
    assert(!r2_ci_knowledge_page(work,idx,R2_CI_KNOWLEDGE_HYPOTHESIS,0,INT64_MAX,1,&p));
    assert(p.count==1 && p.has_more && p.next_after==first && p.items[0].matched==3 && p.items[0].current==3);
    assert(p.items[0].review.hypothesis.state==R2_CI_META_DISPUTED && p.items[0].review.hypothesis.evidence.supporting==1);
    assert(!r2_ci_knowledge_page(work,idx,R2_CI_KNOWLEDGE_HYPOTHESIS,first,INT64_MAX,8,&p));
    assert(p.count==2 && !p.has_more && p.items[0].id==second && p.items[0].matched==2 && p.items[1].id==third && p.items[1].matched==3);
    assert(!r2_ci_knowledge_page(work,idx,R2_CI_KNOWLEDGE_ASSOCIATION,0,INT64_MAX,8,&p) && p.count==2);
    assert(p.items[0].id==edge && p.items[0].review.association.materialized && p.items[0].matched==3);
    assert(p.items[1].id==edge2 && !p.items[1].review.association.materialized && p.items[1].matched==2);
    assert(sqlite3_total_changes(src)==sw && sqlite3_total_changes(idx)==iw && sqlite3_total_changes(work)==ww);
    /* A damaged hypothesis must not hide the earlier healthy prefix or
       the later hypothesis. Preserve exact discovery and ordinary page API. */
    sql(idx,"UPDATE ci_candidate SET scope=zeroblob(1) WHERE scope='second scope';");
    R2CIPageFault fault={0};
    assert(r2_ci_knowledge_page_observed(work,idx,R2_CI_KNOWLEDGE_HYPOTHESIS,0,third,8,&p,&fault)==-1 &&
        !p.count && fault.id==second && fault.before==1);
    assert(r2_ci_knowledge_page(work,idx,R2_CI_KNOWLEDGE_HYPOTHESIS,0,third,8,&p)==-1 && !p.count);
    assert(!r2_ci_recurrent_enable_knowledge(&r,work,queue,idx));
    R2CIRecurrentStep isolated={0};
    iw=sqlite3_total_changes(idx);ww=sqlite3_total_changes(work);
    for(int step=0;step<4;step++) {
        r.next=R2_CI_RECURRENT_KNOWLEDGE;r.knowledge_next=R2_CI_KNOWLEDGE_HYPOTHESIS;
        assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,8,NULL,NULL,&isolated));
        assert(isolated.knowledge_kind==R2_CI_KNOWLEDGE_HYPOTHESIS);
        if(step==0) assert(isolated.status==R2_CI_RECURRENT_BLOCKED &&
            isolated.fault.id==second && isolated.fault.before==1 && !r.hypotheses.after);
        if(step==1) assert(isolated.status==R2_CI_RECURRENT_PROGRESS &&
            isolated.page.knowledge.count==1 && isolated.page.knowledge.items[0].id==first);
        if(step==2) assert(isolated.status==R2_CI_RECURRENT_BLOCKED &&
            isolated.fault.id==second && !isolated.fault.before && r.hypotheses.after==second);
        if(step==3) assert(isolated.status==R2_CI_RECURRENT_PROGRESS &&
            isolated.page.knowledge.count==1 && isolated.page.knowledge.items[0].id==third &&
            !isolated.sweep_complete && !r.hypotheses.through);
    }
    assert(sqlite3_total_changes(idx)==iw && sqlite3_total_changes(work)==ww &&
        sqlite3_get_autocommit(idx) && sqlite3_get_autocommit(work));
    sql(idx,"UPDATE ci_candidate SET scope='second scope' WHERE typeof(scope)='blob';");
    r.next=R2_CI_RECURRENT_KNOWLEDGE;r.knowledge_next=R2_CI_KNOWLEDGE_HYPOTHESIS;
    assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,8,NULL,NULL,&isolated) &&
        isolated.status==R2_CI_RECURRENT_PROGRESS && isolated.page.knowledge.count==3 && isolated.sweep_complete);
    /* Association discovery has its own finite round. A bad materialized
       receipt must not suppress either intact neighbor, nor reset the
       unrelated hypothesis cursor. Repair must allow a clean later sweep. */
    sql(src,"INSERT INTO r2_log_links VALUES(3,1,3,'related','third','a');");
    int64_t edge3=0;
    assert(!relation_reader(src,3,&bundle) && !r2_ci_ingest_relation_bundle(idx,&bundle,&edge3));
    r2_evidence_relation_bundle_release(&bundle);
    R2CIAssociation second_assoc={0},third_assoc={0};
    assert(edge<edge2 && edge2<edge3 &&
        r2_ci_assoc_refresh(idx,edge2,relation_reader,src,&second_assoc)==R2_CI_ASSOC_READY &&
        r2_ci_assoc_refresh(idx,edge3,relation_reader,src,&third_assoc)==R2_CI_ASSOC_READY);
    sqlite3_stmt *bad=NULL;
    sql(idx,"PRAGMA ignore_check_constraints=ON;");
    assert(sqlite3_prepare_v2(idx,"UPDATE ci_association SET digest=zeroblob(1) WHERE edge_ref=?1;",-1,&bad,NULL)==SQLITE_OK &&
        sqlite3_bind_int64(bad,1,edge2)==SQLITE_OK && sqlite3_step(bad)==SQLITE_DONE &&
        sqlite3_changes(idx)==1 && sqlite3_finalize(bad)==SQLITE_OK);
    sql(idx,"PRAGMA ignore_check_constraints=OFF;");
    assert(r2_ci_knowledge_page_observed(work,idx,R2_CI_KNOWLEDGE_ASSOCIATION,0,edge3,8,&p,&fault)==-1 &&
        !p.count && fault.id==edge2 && fault.before==1);
    iw=sqlite3_total_changes(idx);ww=sqlite3_total_changes(work);
    R2CIRecurrentCursor hypothesis_cursor=r.hypotheses;
    for(int step=0;step<4;step++) {
        r.next=R2_CI_RECURRENT_KNOWLEDGE;r.knowledge_next=R2_CI_KNOWLEDGE_ASSOCIATION;
        assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,8,NULL,NULL,&isolated));
        assert(isolated.knowledge_kind==R2_CI_KNOWLEDGE_ASSOCIATION &&
            r.hypotheses.after==hypothesis_cursor.after && r.hypotheses.through==hypothesis_cursor.through);
        if(step==0) assert(isolated.status==R2_CI_RECURRENT_BLOCKED &&
            isolated.fault.id==edge2 && isolated.fault.before==1 && !r.associations.after);
        if(step==1) assert(isolated.status==R2_CI_RECURRENT_PROGRESS &&
            isolated.page.knowledge.count==1 && isolated.page.knowledge.items[0].id==edge);
        if(step==2) assert(isolated.status==R2_CI_RECURRENT_BLOCKED &&
            isolated.fault.id==edge2 && !isolated.fault.before && r.associations.after==edge2);
        if(step==3) assert(isolated.status==R2_CI_RECURRENT_PROGRESS &&
            isolated.page.knowledge.count==1 && isolated.page.knowledge.items[0].id==edge3 &&
            !isolated.sweep_complete && !r.associations.through);
    }
    assert(sqlite3_total_changes(idx)==iw && sqlite3_total_changes(work)==ww &&
        sqlite3_get_autocommit(idx) && sqlite3_get_autocommit(work));
    assert(sqlite3_prepare_v2(idx,"UPDATE ci_association SET digest=?1 WHERE edge_ref=?2;",-1,&bad,NULL)==SQLITE_OK &&
        sqlite3_bind_blob(bad,1,second_assoc.digest,32,SQLITE_TRANSIENT)==SQLITE_OK &&
        sqlite3_bind_int64(bad,2,edge2)==SQLITE_OK && sqlite3_step(bad)==SQLITE_DONE &&
        sqlite3_changes(idx)==1 && sqlite3_finalize(bad)==SQLITE_OK);
    r.next=R2_CI_RECURRENT_KNOWLEDGE;r.knowledge_next=R2_CI_KNOWLEDGE_ASSOCIATION;
    assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,8,NULL,NULL,&isolated) &&
        isolated.status==R2_CI_RECURRENT_PROGRESS && isolated.page.knowledge.count==3 && isolated.sweep_complete);
    /* Binding replacement during an unchanged or unavailable native
       read is global. It must not be mislabeled as a broken cue. */
    R2CICueRefresh refreshed={0};
    RefreshRace race={src,queue,"UPDATE ci_queue_meta SET token=randomblob(16);",0,0};
    assert(r2_ci_workspace_refresh_next_observed(&r.maintenance,work,queue,idx,0,cid,refresh_race,&race,&refreshed,&fault)==-1 &&
        race.fired && !fault.id && !refreshed.activation);
    restore_token(queue,"UPDATE ci_queue_meta SET token=?1;",&r.maintenance.queue);
    race=(RefreshRace){src,work,"UPDATE ci_workspace_meta SET store=randomblob(16);",0,0};
    assert(r2_ci_workspace_refresh_next_observed(&r.maintenance,work,queue,idx,0,cid,refresh_race,&race,&refreshed,&fault)==-1 &&
        race.fired && !fault.id && !refreshed.activation);
    restore_token(work,"UPDATE ci_workspace_meta SET store=?1;",&r.maintenance.workspace);
    race=(RefreshRace){src,idx,"UPDATE ci_change_meta SET token=randomblob(16);",0,1};
    r.next=R2_CI_RECURRENT_REFRESH;
    assert(!r2_ci_recurrent_step(&r,work,queue,idx,refresh_race,&race,100,2,NULL,NULL,&isolated) &&
        race.fired && isolated.status==R2_CI_RECURRENT_BLOCKED && !isolated.fault.id &&
        !r.refresh.after && r.refresh.through==cid && !isolated.sweep_complete);
    restore_token(idx,"UPDATE ci_change_meta SET token=?1;",&r.maintenance.journal);
    r.next=R2_CI_RECURRENT_REFRESH;
    assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&isolated) &&
        isolated.status==R2_CI_RECURRENT_PROGRESS && isolated.page.refresh.activation==aid);
    r.next=R2_CI_RECURRENT_REFRESH;
    assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&isolated) &&
        isolated.status==R2_CI_RECURRENT_PROGRESS && isolated.page.refresh.activation==bid);
    r.next=R2_CI_RECURRENT_REFRESH;
    assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&isolated) &&
        isolated.status==R2_CI_RECURRENT_IDLE && isolated.sweep_complete && !r.refresh.through);
    R2CITurnBridge original={0};
    assert(r2_ci_turn_publish(queue,idx,&a,reader,src,&original)==R2_CI_TURN_OK);
    drain(&r,work,queue,idx,src);
    R2CIJob prior={0};assert(r2_ci_job_read(queue,original.job,&prior)==1 && prior.state==R2_CI_JOB_ACKED);
    R2CIThread thread={0};assert(!r2_ci_thread_prepare(work,idx,&thread));
    thread.state=R2_CI_THREAD_ACTIVE;thread.deps[0]=ar;thread.count=1;strcpy(thread.note,"unfinished hypothesis comparison");
    assert(!r2_ci_thread_save(work,idx,&thread,reader,src));
    /* Old cache activation remains a discovery cue, not current evidence. */
    sql(src,"UPDATE r2_log_pending_conversations SET assistant_text='corrected' WHERE event_id=1;");
    assert(!r2_ci_recurrent_enable_knowledge(&r,work,queue,idx));
    /* A local admission failure after a native correction must not
       suppress a later active cue. The finite sweep is incomplete and
       a later round must admit the same corrected revision. */
    sql(queue,"CREATE TRIGGER block_refresh BEFORE INSERT ON ci_job WHEN NEW.native_id=1 BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    r.next=R2_CI_RECURRENT_REFRESH;
    assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&isolated) &&
        isolated.status==R2_CI_RECURRENT_BLOCKED && isolated.fault.id==aid &&
        r.refresh.after==aid && !isolated.sweep_complete);
    R2CIRevision failed_refresh={0};
    assert(r2_ci_revision_read(idx,&a,&failed_refresh)==1 && failed_refresh.revision>ar.revision);
    assert(sqlite3_get_autocommit(idx) && sqlite3_get_autocommit(queue) && sqlite3_get_autocommit(work));
    r.next=R2_CI_RECURRENT_REFRESH;
    assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&isolated) &&
        isolated.status==R2_CI_RECURRENT_PROGRESS && isolated.page.refresh.activation==bid &&
        !isolated.sweep_complete);
    r.next=R2_CI_RECURRENT_REFRESH;
    assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&isolated) &&
        isolated.status==R2_CI_RECURRENT_IDLE && !isolated.sweep_complete && !r.refresh.through);
    sql(queue,"DROP TRIGGER block_refresh;");
    r.next=R2_CI_RECURRENT_REFRESH;
    int correction_seen=0;int64_t corrected_job=0;
    for(int i=0;i<24 && !correction_seen;i++) {
        R2CIRecurrentStep step={0};
        assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&step));
        assert(step.status!=R2_CI_RECURRENT_BLOCKED);
        if(step.lane==R2_CI_RECURRENT_REFRESH && step.page.refresh.activation==aid) {
            assert(step.page.refresh.observed==R2_CI_INVALID && step.page.refresh.latest.revision>ar.revision);
            assert(r2_ci_revision_matches(&failed_refresh,&step.page.refresh.latest));
            ar=step.page.refresh.latest;corrected_job=step.page.refresh.job;
            assert(corrected_job>0 && corrected_job!=original.job);correction_seen=1;
        }
    }
    assert(correction_seen);
    assert(!r2_ci_knowledge_page(work,idx,R2_CI_KNOWLEDGE_HYPOTHESIS,0,INT64_MAX,8,&p));
    assert(p.cues[0].observed==R2_CI_INVALID && p.items[0].matched==3 && p.items[0].current==2);
    assert(p.items[0].review.hypothesis.incomplete && p.items[0].review.hypothesis.state==R2_CI_META_UNRESOLVED);
    drain(&r,work,queue,idx,src);
    R2CIJob corrected={0};assert(r2_ci_job_read(queue,corrected_job,&corrected)==1 && corrected.state==R2_CI_JOB_ACKED && corrected.episode==prior.episode);
    assert(r2_ci_thread_load(work,thread.id,&thread)==1 && thread.state==R2_CI_THREAD_WAITING && !strcmp(thread.note,"unfinished hypothesis comparison"));
    R2CITurnBridge recalled={0};assert(r2_ci_turn_reactivate(&r.maintenance,work,queue,idx,corrected_job,R2_CI_FOCUS_REQUEST,reader,src,&recalled)==R2_CI_TURN_OK && recalled.activation==aid);
    assert(!r2_ci_workspace_load(work,&w));
    assert(!r2_ci_knowledge_page(work,idx,R2_CI_KNOWLEDGE_HYPOTHESIS,0,INT64_MAX,8,&p));
    assert(p.items[0].current==3 && p.items[0].review.hypothesis.incomplete && p.items[0].review.hypothesis.state==R2_CI_META_UNRESOLVED);
    assert(p.items[0].review.hypothesis.evidence.stale==2); /* no automatic reclassification */
    assert(!sqlite3_close(work) && !sqlite3_open(path,&work));
    assert(r2_ci_runtime_prepare(&r,work,queue,idx,quotas)==R2_CI_PREPARE_OK);
    assert(!r2_ci_recurrent_enable_knowledge(&r,work,queue,idx));
    int seen_h=0,seen_a=0,seen_r=0;
    for(int i=0;i<24;i++) {
        R2CIRecurrentStep step={0};
        assert(!r2_ci_recurrent_step(&r,work,queue,idx,reader,src,100,2,NULL,NULL,&step));
        assert(step.status!=R2_CI_RECURRENT_BLOCKED);
        if(step.lane==R2_CI_RECURRENT_REFRESH && step.page.refresh.activation) seen_r++;
        if(step.lane==R2_CI_RECURRENT_KNOWLEDGE) {
            if(step.page.knowledge.kind==R2_CI_KNOWLEDGE_HYPOTHESIS) seen_h++;
            else if(step.page.knowledge.kind==R2_CI_KNOWLEDGE_ASSOCIATION) seen_a++;
        }
    }
    assert(seen_h && seen_a && seen_r);
    assert(!r2_ci_workspace_load(work,&w) && !r2_ci_workspace_deactivate(&w,aid,0) && !r2_ci_workspace_deactivate(&w,bid,0) && !r2_ci_workspace_checkpoint(work,&w));
    assert(!r2_ci_knowledge_page(work,idx,R2_CI_KNOWLEDGE_HYPOTHESIS,0,INT64_MAX,8,&p) && !p.count && !p.cue_count);
    assert(!sqlite3_close(work) && !sqlite3_close(queue) && !sqlite3_close(idx) && !sqlite3_close(src) && !unlink(path));
    native_pressure();
    puts("Cognitive cache-driven knowledge attention fixture passed.");return 0;
}
