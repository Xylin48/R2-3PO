/* Exercise the production C reference statements on the caller's actual
 * SQLite transaction. Load only into a disposable split fixture. */
#include <sqlite3ext.h>
SQLITE_EXTENSION_INIT1
#include "r2_ci_formation_result.h"
#include "r2_ci_reasoning_pending.h"
#include "r2_evidence_identity_sqlite.h"

static int ref_key(sqlite3_context *context,sqlite3_value **values,R2EvidenceKey *key)
{
    if (sqlite3_value_type(values[0]) != SQLITE_BLOB ||
            sqlite3_value_bytes(values[0]) != R2_EVIDENCE_GENERATION_BYTES ||
            sqlite3_value_type(values[1]) != SQLITE_INTEGER ||
            sqlite3_value_type(values[2]) != SQLITE_INTEGER) {
        sqlite3_result_error(context,"invalid reference arguments",-1);
        return 0;
    }
    memcpy(key->generation.bytes,sqlite3_value_blob(values[0]),R2_EVIDENCE_GENERATION_BYTES);
    int64_t owner = sqlite3_value_int64(values[1]);
    if (owner < R2_EVIDENCE_MEMORY || owner > R2_EVIDENCE_ACTIVITY) {
        sqlite3_result_error(context,"invalid reference owner",-1);
        return 0;
    }
    key->owner = (R2EvidenceOwner)owner;
    key->id = sqlite3_value_int64(values[2]);
    return 1;
}

static void reference_read(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    R2EvidenceKey key = {0};
    if (!ref_key(context,values,&key)) return;
    int64_t ref = 0;
    int result = r2_ci_ref_read_tx(sqlite3_context_db_handle(context),&key,&ref);
    if (result == 1) sqlite3_result_int64(context,ref);
    else if (result == 0) sqlite3_result_null(context);
    else sqlite3_result_error(context,"reference lookup failed",-1);
}

static void reference_allocate(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    R2EvidenceKey key = {0};
    if (!ref_key(context,values,&key)) return;
    int64_t ref = 0;
    if (r2_ci_ref(sqlite3_context_db_handle(context),&key,&ref) == 0)
        sqlite3_result_int64(context,ref);
    else sqlite3_result_error(context,"reference allocation failed",-1);
}

static void owner_observe(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    int64_t owner = sqlite3_value_int64(values[0]);
    sqlite3 *db = sqlite3_context_db_handle(context);
    R2CIRegistryOwner next = {0},receipt = {0};
    if (sqlite3_value_type(values[0]) == SQLITE_INTEGER && owner >= R2_EVIDENCE_MEMORY &&
            owner <= R2_EVIDENCE_ACTIVITY &&
            r2_ci_registry_read_tx(db,(R2EvidenceOwner)owner,&next) == 1 && next.observation < INT64_MAX) {
        next.observation++;
        if (r2_ci_registry_store_tx(db,&next,&receipt) == 0) {
            sqlite3_result_int64(context,receipt.observation);
            return;
        }
    }
    sqlite3_result_error(context,"owner observation failed",-1);
}

static void revision_observe(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    R2EvidenceKey key = {0};
    if (!ref_key(context,values,&key)) return;
    sqlite3 *db = sqlite3_context_db_handle(context);
    R2CIRevision next = {0},receipt = {0};
    if (r2_ci_revision_read_tx(db,&key,&next) == 1 && next.known == R2_CI_REV_PRESENT &&
            next.observation < INT64_MAX && next.revision < INT64_MAX) {
        next.observation++;
        next.revision++;
        next.digest[0] ^= 1;
        if (r2_ci_revision_store_tx(db,&next,&receipt) == 0) {
            sqlite3_result_int64(context,receipt.revision);
            return;
        }
    }
    sqlite3_result_error(context,"source revision observation failed",-1);
}

static int knowledge_layout(sqlite3 *db,const void *expected)
{
    (void)expected;
    int64_t found = 0;
    return r2_ci_scalar(db,"SELECT count(*) FROM main.r2_ci_split_role_v1 WHERE id=1 AND role='knowledge';",
        &found) == 0 && found == 1;
}

static void candidate_create(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    R2EvidenceKey subject = {0},object = {0};
    if (!ref_key(context,values,&subject) || !ref_key(context,values+3,&object)) return;
    int64_t candidate = 0;
    if (r2_ci_candidate_create_projected_tx(sqlite3_context_db_handle(context),knowledge_layout,NULL,
            &subject,&object,"projected reference fixture","prepared C split",&candidate) == 0)
        sqlite3_result_int64(context,candidate);
    else sqlite3_result_error(context,"projected candidate failed",-1);
}

static void add_lineage(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    R2CILineage lineage = {.basis=R2_CI_LINEAGE_DIRECT};
    if (!ref_key(context,values+1,&lineage.evidence.key)) return;
    if (sqlite3_value_type(values[6]) != SQLITE_BLOB ||
            sqlite3_value_bytes(values[6]) != R2_CI_DIGEST_BYTES) {
        sqlite3_result_error(context,"invalid classification receipt",-1);
        return;
    }
    lineage.evidence.status=R2_CI_RESOLVED;
    lineage.evidence.known=R2_CI_REV_PRESENT;
    lineage.evidence.observation=sqlite3_value_int64(values[4]);
    lineage.evidence.revision=sqlite3_value_int64(values[5]);
    memcpy(lineage.evidence.digest,sqlite3_value_blob(values[6]),R2_CI_DIGEST_BYTES);
    lineage.root=lineage.evidence;
    int rc=r2_ci_candidate_add_lineage_using_tx(sqlite3_context_db_handle(context),knowledge_layout,NULL,
        sqlite3_value_int64(values[0]),&lineage,sqlite3_value_int(values[7]));
    if (rc>=0) sqlite3_result_int(context,rc);
    else sqlite3_result_error(context,"projected classification failed",-1);
}

static void formation_publish(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    sqlite3 *db=sqlite3_context_db_handle(context);
    R2CIFormationInput current={0};
    R2EvidenceGeneration *tokens[]={&current.offer.queue,&current.offer.target,&current.offer.generation};
    for(size_t i=0;i<3;i++) {
        if(sqlite3_value_type(values[i])!=SQLITE_BLOB || sqlite3_value_bytes(values[i])!=16) {
            sqlite3_result_error(context,"invalid fixture offer identity",-1);
            return;
        }
        memcpy(tokens[i]->bytes,sqlite3_value_blob(values[i]),16);
    }
    current.offer.id=sqlite3_value_int64(values[3]);
    current.offer.prior=sqlite3_value_int64(values[4]);
    current.offer.turn=sqlite3_value_int64(values[5]);
    current.offer.state=R2_CI_FORM_PENDING;
    for(size_t i=0;i<2;i++) {
        R2EvidenceKey key={current.offer.generation,R2_EVIDENCE_LIFE_LOG,i?current.offer.turn:current.offer.prior};
        if(r2_ci_revision_read_tx(db,&key,&current.receipts[i])!=1) {
            sqlite3_result_error(context,"missing fixture offer revision",-1);
            return;
        }
        memcpy(current.user[i],"fixture text",sizeof("fixture text"));
        current.lengths[i]=sizeof("fixture text")-1;
    }
    R2CIFormationInput retained=current;
    if(retained.receipts[0].observation>retained.receipts[0].revision)
        retained.receipts[0].observation--;
    R2CIFormationDecision decision={0};
    if(sqlite3_value_int(values[6])) {
        decision=(R2CIFormationDecision){.propose=1,.predicate="formed across split",
            .scope="prepared cue fixture",.length={7,7}};
    }
    R2CIFormationResult result={0};
    int rc=r2_ci_formation_publish_owned_tx(db,&retained,&decision,&current,knowledge_layout,NULL,
        &current.offer.target,&result);
    if(rc==1) sqlite3_result_int64(context,-1);
    else if(rc==0) sqlite3_result_int64(context,result.candidate);
    else sqlite3_result_error(context,"projected formation failed",-1);
}

static void cue_select(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;(void)values;
    sqlite3 *db=sqlite3_context_db_handle(context);
    R2CICueReconcile result={0};
    if(knowledge_layout(db,NULL) && r2_ci_cue_reconcile_select_tx(db,&result)>=0)
        sqlite3_result_int64(context,result.bootstrap?-1:result.candidate);
    else sqlite3_result_error(context,"cue candidate selection failed",-1);
}

static void cue_apply(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    sqlite3 *db=sqlite3_context_db_handle(context);
    R2CICueReconcile result={0};
    int rc=knowledge_layout(db,NULL)?
        r2_ci_cue_reconcile_apply_tx(db,sqlite3_value_int64(values[0]),1,&result):-1;
    if(!rc) sqlite3_result_int64(context,(int64_t)result.visited);
    else if(rc==1) sqlite3_result_error(context,"cue reference pending",-1);
    else sqlite3_result_error(context,"cue materialization failed",-1);
}

static void queue_admit(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    sqlite3 *queue=sqlite3_context_db_handle(context);
    R2EvidenceGeneration q={0},target={0},generation={0};
    int64_t id=0;
    if(sqlite3_value_type(values[0])==SQLITE_BLOB && sqlite3_value_bytes(values[0])==16) {
        memcpy(generation.bytes,sqlite3_value_blob(values[0]),16);
        if(!r2_ci_queue_token(queue,&q,&target) &&
           !r2_ci_formation_offer_add_using_tx(queue,r2_ci_queue_legacy_identity,NULL,&q,&target,
                &generation,sqlite3_value_int64(values[1]),sqlite3_value_int64(values[2]),&id)) {
            sqlite3_result_int64(context,id);
            return;
        }
    }
    sqlite3_result_error(context,"fixture queue admission failed",-1);
}

static void queue_ack(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    sqlite3 *knowledge=sqlite3_context_db_handle(context),*queue=NULL;
    R2CIFormationOffer offer={.state=R2_CI_FORM_PENDING};
    R2EvidenceGeneration *tokens[]={&offer.queue,&offer.target,&offer.generation};
    for(size_t i=0;i<3;i++) {
        if(sqlite3_value_type(values[i+1])!=SQLITE_BLOB || sqlite3_value_bytes(values[i+1])!=16) {
            sqlite3_result_error(context,"invalid fixture queue identity",-1);
            return;
        }
        memcpy(tokens[i]->bytes,sqlite3_value_blob(values[i+1]),16);
    }
    offer.id=sqlite3_value_int64(values[4]);offer.prior=sqlite3_value_int64(values[5]);offer.turn=sqlite3_value_int64(values[6]);
    const char *path=(const char *)sqlite3_value_text(values[0]);
    R2CIFormationResult result={0};
    int n=-1;
    if(path && sqlite3_open_v2(path,&queue,SQLITE_OPEN_READWRITE|SQLITE_OPEN_NOFOLLOW,NULL)==SQLITE_OK &&
       sqlite3_exec(queue,"PRAGMA foreign_keys=ON; BEGIN IMMEDIATE;",NULL,NULL,NULL)==SQLITE_OK) {
        n=r2_ci_formation_ack_projected_tx(queue,knowledge,&offer,knowledge_layout,NULL,&offer.target,&result);
        if(r2_ci_finish(queue,n>=0)) n=-1;
    }
    if(queue && sqlite3_close(queue)!=SQLITE_OK) n=-1;
    if(n==1) sqlite3_result_int64(context,result.candidate);
    else if(!n) sqlite3_result_null(context);
    else sqlite3_result_error(context,"projected formation acknowledgement failed",-1);
}

typedef struct {
    R2CIRegistryPlan owner;
    R2CIRevisionPlan revision;
    int ready;
} ObservationFixture;
typedef struct {sqlite3 *derived,*native;} ObservationReader;

static int observation_reader(void *context,R2EvidenceOwner owner,int64_t after,int64_t through,
    size_t limit,R2EvidenceScopedPage *out)
{
    ObservationReader *reader=context;
    if(!sqlite3_get_autocommit(reader->derived)) return -1;
    return r2_evidence_read_scoped_sqlite(reader->native,owner,after,through,limit,out);
}

static void observe_source(sqlite3_context *context,int count,sqlite3_value **values)
{
    ObservationFixture *f=sqlite3_user_data(context);
    sqlite3 *db=sqlite3_context_db_handle(context);
    if(!count) {
        R2CIRevision revision={0};R2CIRegistryOwner owner={0};
        if(!f->ready) {sqlite3_result_error(context,"no prepared observation",-1);return;}
        f->ready=0;
        int rc=r2_ci_registry_apply_tx(db,&f->owner,NULL,NULL,NULL,NULL,&owner);
        if(!rc) rc=r2_ci_revision_apply_tx(db,&f->revision,NULL,NULL,NULL,NULL,&revision);
        if(!rc) sqlite3_result_int64(context,revision.observation);
        else if(rc==1) sqlite3_result_error(context,"prepared observation changed",-1);
        else sqlite3_result_error(context,"prepared observation failed",-1);
        return;
    }
    f->ready=0;
    if(count!=4) {sqlite3_result_error(context,"invalid observation arguments",-1);return;}
    R2EvidenceKey key={0};
    if(!ref_key(context,values+1,&key)) return;
    const char *path=(const char *)sqlite3_value_text(values[0]);
    ObservationReader reader={.derived=db};
    if(!path || sqlite3_open_v2(path,&reader.native,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOFOLLOW,NULL)!=SQLITE_OK) {
        if(reader.native) sqlite3_close(reader.native);
        sqlite3_result_error(context,"native fixture unavailable",-1);return;
    }
    R2EvidenceScopedPage page={0};
    int ok=!r2_ci_registry_prepare_using(db,key.owner,observation_reader,&reader,NULL,NULL,&f->owner) &&
        !r2_ci_revision_prepare_using(db,&key,observation_reader,&reader,NULL,NULL,&f->revision,&page) &&
        f->owner.next.status==R2_CI_RESOLVED && f->revision.next.status==R2_CI_RESOLVED;
    r2_evidence_scoped_release(&page);
    if(sqlite3_close(reader.native)!=SQLITE_OK) ok=0;
    if(ok) {f->ready=1;sqlite3_result_int64(context,f->revision.next.observation);}
    else sqlite3_result_error(context,"native observation preparation failed",-1);
}

static void review_digest(sqlite3_context *context,int count,sqlite3_value **values)
{
    sqlite3 *db=sqlite3_context_db_handle(context);
    R2CIConceptReview review={0};
    int64_t candidate=sqlite3_value_int64(values[0]);
    int rc=-1;
    if(count==1) rc=r2_ci_concept_review_tx(db,candidate,&review);
    else if(count==3 && sqlite3_value_type(values[1])==SQLITE_BLOB && sqlite3_value_bytes(values[1])==16 &&
            sqlite3_value_type(values[2])==SQLITE_BLOB && sqlite3_value_bytes(values[2])==16) {
        R2CIIndexTokens tokens={0};
        memcpy(tokens.target.bytes,sqlite3_value_blob(values[1]),16);
        memcpy(tokens.journal.bytes,sqlite3_value_blob(values[2]),16);
        rc=r2_ci_concept_review_owned_tx(db,candidate,&review,knowledge_layout,NULL,&tokens);
    }
    if(rc==1) sqlite3_result_blob(context,review.digest,sizeof(review.digest),SQLITE_TRANSIENT);
    else sqlite3_result_error(context,"concept review failed",-1);
}

static void reasoning_delivery(sqlite3_context *context,int count,sqlite3_value **values)
{
    (void)count;
    sqlite3 *knowledge=sqlite3_context_db_handle(context),*work=NULL;
    R2CIIndexTokens tokens={0};R2EvidenceGeneration workspace={0};
    R2EvidenceGeneration *fields[]={&workspace,&tokens.target,&tokens.journal};
    for(size_t i=0;i<3;i++) {
        if(sqlite3_value_type(values[i+3])!=SQLITE_BLOB || sqlite3_value_bytes(values[i+3])!=16) {
            sqlite3_result_error(context,"invalid fixture reasoning identity",-1);return;
        }
        memcpy(fields[i]->bytes,sqlite3_value_blob(values[i+3]),16);
    }
    const char *path=(const char *)sqlite3_value_text(values[0]);
    int64_t id=sqlite3_value_int64(values[1]);int ack=sqlite3_value_int(values[2])!=0,rc=-1;
    if(path && id>0 && sqlite3_open_v2(path,&work,(ack?SQLITE_OPEN_READWRITE:SQLITE_OPEN_READONLY)|SQLITE_OPEN_NOFOLLOW,NULL)==SQLITE_OK &&
       sqlite3_exec(work,ack?"PRAGMA foreign_keys=ON; BEGIN IMMEDIATE;":"PRAGMA foreign_keys=ON; BEGIN;",NULL,NULL,NULL)==SQLITE_OK) {
        R2CIReasoningReceipt receipt={0};
        int n=r2_ci_reasoning_receipt_read_tx(work,id-1,id,R2_CI_REASON_PENDING,&receipt);
        if(!n && ack) n=r2_ci_reasoning_receipt_read_tx(work,id-1,id,R2_CI_REASON_APPLIED,&receipt);
        if(n==1 && r2_ci_workspace_db_ready(work)) {
            if(ack) {
                receipt.state=R2_CI_REASON_PENDING;
                rc=r2_ci_reasoning_ack_projected_tx(work,knowledge,&receipt,&workspace,knowledge_layout,NULL,&tokens);
            } else {
                R2CIRevision observed[R2_CI_REASON_INPUT_MAX]={0};
                int ready=1;
                for(size_t i=0;ready && i<receipt.decision.considered_count;i++)
                    ready=r2_ci_revision_read_tx(knowledge,&receipt.decision.considered[i].key,&observed[i])==1;
                if(ready) rc=r2_ci_reasoning_apply_observed_tx(knowledge,&receipt,observed,knowledge_layout,NULL,&tokens);
            }
        }
        if(r2_ci_finish(work,rc>=0)) rc=-1;
    }
    if(work && sqlite3_close(work)!=SQLITE_OK) rc=-1;
    if(rc>=0) sqlite3_result_int(context,rc);
    else sqlite3_result_error(context,"projected reasoning delivery failed",-1);
}

int sqlite3_extension_init(sqlite3 *db,char **error,const sqlite3_api_routines *api)
{
    (void)error;
    SQLITE_EXTENSION_INIT2(api);
    int rc = sqlite3_create_function(db,"r2_fixture_reference_read",3,SQLITE_UTF8|SQLITE_DIRECTONLY,
        NULL,reference_read,NULL,NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_create_function(db,"r2_fixture_reference_allocate",3,SQLITE_UTF8|SQLITE_DIRECTONLY,
            NULL,reference_allocate,NULL,NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_create_function(db,"r2_fixture_owner_observe",1,SQLITE_UTF8|SQLITE_DIRECTONLY,
            NULL,owner_observe,NULL,NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_create_function(db,"r2_fixture_revision_observe",3,SQLITE_UTF8|SQLITE_DIRECTONLY,
            NULL,revision_observe,NULL,NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_create_function(db,"r2_fixture_candidate_create",6,SQLITE_UTF8|SQLITE_DIRECTONLY,
            NULL,candidate_create,NULL,NULL);
    if (rc == SQLITE_OK)
        rc = sqlite3_create_function(db,"r2_fixture_add_lineage",8,SQLITE_UTF8|SQLITE_DIRECTONLY,
            NULL,add_lineage,NULL,NULL);
    if(rc == SQLITE_OK)
        rc=sqlite3_create_function(db,"r2_fixture_formation_publish",7,SQLITE_UTF8|SQLITE_DIRECTONLY,
            NULL,formation_publish,NULL,NULL);
    if(rc == SQLITE_OK)
        rc=sqlite3_create_function(db,"r2_fixture_cue_select",0,SQLITE_UTF8|SQLITE_DIRECTONLY,NULL,cue_select,NULL,NULL);
    if(rc == SQLITE_OK)
        rc=sqlite3_create_function(db,"r2_fixture_cue_apply",1,SQLITE_UTF8|SQLITE_DIRECTONLY,NULL,cue_apply,NULL,NULL);
    if(rc == SQLITE_OK)
        rc=sqlite3_create_function(db,"r2_fixture_queue_admit",3,SQLITE_UTF8|SQLITE_DIRECTONLY,NULL,queue_admit,NULL,NULL);
    if(rc == SQLITE_OK)
        rc=sqlite3_create_function(db,"r2_fixture_queue_ack",7,SQLITE_UTF8|SQLITE_DIRECTONLY,NULL,queue_ack,NULL,NULL);
    if(rc==SQLITE_OK) {
        ObservationFixture *f=sqlite3_malloc(sizeof(*f));
        if(!f) return SQLITE_NOMEM;
        *f=(ObservationFixture){0};
        rc=sqlite3_create_function_v2(db,"r2_fixture_observe_source",-1,SQLITE_UTF8|SQLITE_DIRECTONLY,
            f,observe_source,NULL,NULL,sqlite3_free);
    }
    if(rc==SQLITE_OK)
        rc=sqlite3_create_function(db,"r2_fixture_review_digest",-1,SQLITE_UTF8|SQLITE_DIRECTONLY,
            NULL,review_digest,NULL,NULL);
    if(rc==SQLITE_OK)
        rc=sqlite3_create_function(db,"r2_fixture_reasoning_delivery",6,SQLITE_UTF8|SQLITE_DIRECTONLY,
            NULL,reasoning_delivery,NULL,NULL);
    return rc;
}
