#define _POSIX_C_SOURCE 200809L
#include "r2_evidence_identity_sqlite.h"
#include "r2_ci_metacognition.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
static void sql(sqlite3 *db,const char *s){assert(sqlite3_exec(db,s,NULL,NULL,NULL)==SQLITE_OK);}
static int reader(void *ctx,R2EvidenceOwner owner,int64_t after,int64_t through,size_t limit,R2EvidenceScopedPage *out)
{return r2_evidence_read_scoped_sqlite(ctx,owner,after,through,limit,out);}
static int64_t scalar(sqlite3 *db,const char *s){int64_t n=-1;assert(r2_ci_scalar(db,s,&n)==0);return n;}
int main(void)
{
    sqlite3 *source=NULL,*db=NULL;
    char path[]="/tmp/r2-ci-candidate-XXXXXX";int fd=mkstemp(path);assert(fd>=0 && close(fd)==0);
    assert(sqlite3_open(":memory:",&source)==SQLITE_OK);
    sql(source,"CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id INTEGER,category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,related_event_id INTEGER,memory_saved INTEGER);"
        "CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,user_text TEXT,assistant_text TEXT);"
        "CREATE TABLE r2_sensory_journal(event_id INTEGER PRIMARY KEY,journal_kind TEXT,indexed_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_diary_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER,linked_utc TEXT);"
        "CREATE TABLE r2_sensory_journal_reflection_links(event_id INTEGER PRIMARY KEY,diary_entry_id INTEGER);"
        "INSERT INTO r2_log_events VALUES(1,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0),"
        "(2,'a','a',1,1,'conversation','conversation_turn','turn',NULL,'r2_talk',NULL,0);"
        "INSERT INTO r2_log_pending_conversations VALUES(1,'same','reply'),(2,'same','reply');"
        "INSERT INTO r2_sensory_journal VALUES(1,'conversation','a'),(2,'conversation','a'),(9,'conversation','a');");
    R2EvidenceGeneration g={0};assert(r2_evidence_generation_ensure(source,&g)==0);
    assert(sqlite3_open(path,&db)==SQLITE_OK && r2_ci_init(db)==0 && r2_ci_revision_init(db)==0 && r2_ci_candidate_init(db)==0);
    R2EvidenceKey one={g,R2_EVIDENCE_LIFE_LOG,1},two={g,R2_EVIDENCE_LIFE_LOG,2},mirror={g,R2_EVIDENCE_SENSORY_INDEX,1},missing={g,R2_EVIDENCE_SENSORY_INDEX,9};
    R2CILineage l={0};assert(r2_ci_turn_lineage(db,&mirror,reader,source,&l)==0 && l.basis==R2_CI_LINEAGE_JOURNAL && r2_evidence_key_equal(&l.root.key,&one));
    assert(r2_ci_turn_lineage(db,&missing,reader,source,&l)==1 && !l.basis);
    int64_t id=0,again=0,other=0;int writes=sqlite3_total_changes(source);
    assert(r2_ci_candidate_create(db,&one,&two,"proposed_relation","fixture scope",reader,source,&id)==0 && id>0);
    assert(r2_ci_candidate_create(db,&one,&two,"proposed_relation","fixture scope",reader,source,&again)==0 && again==id);
    assert(r2_ci_candidate_create(db,&one,&two,"proposed_relation","different scope",reader,source,&other)==0 && other!=id);
    R2CICandidateReview v={0};assert(r2_ci_candidate_review(db,id,&v)==1 && !v.records);
    assert(r2_ci_candidate_add(db,id,&one,1,reader,source)==0);
    assert(r2_ci_candidate_add(db,id,&mirror,1,reader,source)==0);
    assert(r2_ci_candidate_add(db,id,&mirror,1,reader,source)==0);
    assert(r2_ci_candidate_review(db,id,&v)==1 && v.records==2 && v.supporting==1 && !v.mixed);
    assert(r2_ci_candidate_add(db,id,&two,1,reader,source)==0);
    assert(r2_ci_candidate_review(db,id,&v)==1 && v.records==3 && v.supporting==2);
    assert(r2_ci_candidate_add(db,id,&mirror,-1,reader,source)==0);
    assert(r2_ci_candidate_review(db,id,&v)==1 && v.records==4 && v.supporting==1 && v.mixed==1);
    assert(sqlite3_total_changes(source)==writes);
    R2CIMetaReview meta={0};R2CIRegistryOwner owner={0};
    assert(!r2_ci_registry_init(db));
    assert(r2_ci_meta_review(db,id,&meta)==1 && meta.incomplete && meta.state==R2_CI_META_UNRESOLVED && meta.evidence.unavailable==4);
    assert(!r2_ci_registry_probe(db,R2_EVIDENCE_LIFE_LOG,reader,source,&owner));
    assert(!r2_ci_registry_probe(db,R2_EVIDENCE_SENSORY_INDEX,reader,source,&owner));
    int unchanged=sqlite3_total_changes(db);
    assert(r2_ci_meta_review(db,id,&meta)==1 && !meta.incomplete && meta.state==R2_CI_META_DISPUTED && meta.evidence.mixed==1 && meta.evidence.supporting==1);
    assert(r2_ci_meta_review(db,other,&meta)==1 && !meta.incomplete && meta.state==R2_CI_META_UNRESOLVED);
    assert(r2_ci_meta_review(db,INT64_MAX,&meta)==0);
    assert(sqlite3_total_changes(db)==unchanged);
    assert(!r2_ci_candidate_add(db,other,&one,1,reader,source));
    assert(r2_ci_meta_review(db,other,&meta)==1 && !meta.incomplete && meta.state==R2_CI_META_SUPPORT_ONLY);
    assert(!r2_ci_registry_probe(db,R2_EVIDENCE_LIFE_LOG,reader,NULL,&owner));
    assert(r2_ci_meta_review(db,other,&meta)==1 && meta.incomplete && meta.state==R2_CI_META_UNRESOLVED && meta.evidence.unavailable==1);
    assert(!r2_ci_registry_probe(db,R2_EVIDENCE_LIFE_LOG,reader,source,&owner));
    assert(r2_ci_meta_review(db,other,&meta)==1 && meta.state==R2_CI_META_SUPPORT_ONLY);
    sql(db,"DELETE FROM ci_candidate_evidence WHERE candidate=2;");
    assert(sqlite3_close(db)==SQLITE_OK && sqlite3_open(path,&db)==SQLITE_OK && r2_ci_init(db)==0 && r2_ci_candidate_init(db)==0);
    assert(r2_ci_candidate_review(db,id,&v)==1 && v.records==4 && v.mixed==1);
    sql(source,"UPDATE r2_log_pending_conversations SET assistant_text='corrected' WHERE event_id=1;");
    assert(r2_ci_turn_lineage(db,&mirror,reader,source,&l)==0 && l.root.revision==2);
    assert(r2_ci_candidate_review(db,id,&v)==1 && v.stale==3 && v.supporting==1 && !v.mixed);
    assert(r2_ci_meta_review(db,id,&meta)==1 && meta.incomplete && meta.state==R2_CI_META_UNRESOLVED && meta.evidence.stale==3);
    sql(db,"CREATE TRIGGER flip_classification AFTER INSERT ON ci_candidate_evidence BEGIN UPDATE ci_candidate_evidence SET polarity=-new.polarity WHERE id=new.id; END;");
    assert(r2_ci_candidate_add(db,id,&one,-1,reader,source)==-1 && scalar(db,"SELECT count(*) FROM ci_candidate_evidence;")==4);
    sql(db,"DROP TRIGGER flip_classification;");
    assert(r2_ci_candidate_add(db,id,&one,-1,reader,source)==0);
    assert(r2_ci_candidate_review(db,id,&v)==1 && v.records==5 && v.stale==3 && v.supporting==1 && v.contradicting==1);
    assert(r2_ci_meta_review(db,id,&meta)==1 && !meta.incomplete && meta.state==R2_CI_META_DISPUTED && meta.evidence.historical==3);
    assert(r2_ci_turn_lineage(db,&two,reader,NULL,&l)==1);
    assert(r2_ci_candidate_review(db,id,&v)==1 && v.unavailable==1 && !v.supporting && v.contradicting==1);
    assert(r2_ci_candidate_review(db,other,&v)==1 && !v.records);
    for (int i=0;i<31;i++) {
        char update[128];snprintf(update,sizeof(update),"UPDATE r2_log_pending_conversations SET assistant_text='revision %d' WHERE event_id=1;",i);sql(source,update);
        assert(r2_ci_candidate_add(db,other,&one,1,reader,source)==0);
    }
    sql(source,"UPDATE r2_log_pending_conversations SET assistant_text='last' WHERE event_id=1;");
    assert(r2_ci_candidate_add(db,other,&one,1,reader,source)==0 && r2_ci_candidate_add(db,other,&one,1,reader,source)==0);
    assert(r2_ci_candidate_review(db,other,&v)==1 && v.records==32 && v.stale==31 && v.supporting==1);
    assert(!v.history_before);
    assert(r2_ci_candidate_add(db,other,&one,-1,reader,source)==0);
    assert(r2_ci_candidate_review(db,other,&v)==1 && v.records==32 && v.history_before>0 && v.mixed==1 && v.stale==30);
    assert(r2_ci_meta_review(db,other,&meta)==1 && meta.incomplete && meta.evidence.history_before>0 && meta.state==R2_CI_META_DISPUTED);
    assert(sqlite3_close(db)==SQLITE_OK && sqlite3_close(source)==SQLITE_OK && unlink(path)==0);
    puts("Cognitive provisional candidate and lineage fixture passed.");return 0;
}
