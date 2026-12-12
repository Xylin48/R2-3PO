#include "Log.h"
#include "r2_evidence_identity.h"
#include "SensoryJournal.h"
#include "Addiction.h"
#include "r2.h"
#include "r2_diary.h"

#include <sqlite3.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void r2_sj_index_event(int64_t event_id, const char *category,
                       const char *event_type, const char *source)
{
    (void)event_id; (void)category; (void)event_type; (void)source;
}

int r2_save_memory(const char *memory, const char *category)
{
    (void)memory; (void)category;
    return 0;
}

int r2_addiction_record_choice(const char *target, const char *target_type,
                               int enjoyment_0_100, const char *source,
                               const char *details)
{
    (void)target; (void)target_type; (void)enjoyment_0_100;
    (void)source; (void)details;
    return 0;
}

typedef struct {
    R2EvidenceGeneration generation;
    int64_t ids[2];
    size_t calls;
} ObservedCues;

static void capture_cue(void *opaque,size_t ordinal,const R2EvidenceGeneration *generation,
    const R2EvidenceRecord *record)
{
    ObservedCues *v=opaque;
    if(ordinal>=2 || ordinal!=v->calls || record->owner!=R2_EVIDENCE_LIFE_LOG ||
       !r2_evidence_record_valid(record)) return;
    v->generation=*generation;
    v->ids[ordinal]=record->id;
    ++v->calls;
}

/* Real database coverage: overlapping cues skip prior IDs before applying
 * the direct quota, but previously linked matches can still lead to new evidence. */
static int additional_retrieval_ok(void)
{
    int64_t ids[5];
    for (int i = 0; i < 5; ++i) {
        ids[i] = r2_log_event(R2_LOG_MEMORY, "additional_base",
            "ADDITIONAL-CUE-BASE", "distinct event with equal search text", "link-smoke");
        if (ids[i] <= 0) return 0;
    }
    R2LogRecordBatch batch = {0};
    int ok = r2_log_search_additional_records("ADDITIONAL-CUE-BASE", 2, 0,
        ids + 3, 2, &batch) == 0 && batch.count == 2 && batch.incomplete &&
        batch.records[0].event_id == ids[2] && batch.records[1].event_id == ids[1];
    r2_log_release_records(&batch);
    ok = ok && r2_log_search_additional_records("ADDITIONAL-CUE-BASE", 3, 1,
        ids + 3, 2, &batch) == 0 && batch.count == 3 && !batch.incomplete &&
        batch.records[2].event_id == ids[0];
    r2_log_release_records(&batch);
    ok = ok && r2_log_search_additional_records("ADDITIONAL-CUE-BASE", 2, 0,
        ids, 5, &batch) == 0 && !batch.count && !batch.incomplete &&
        strstr(batch.text, "No additional Life Log records selected");
    r2_log_release_records(&batch);

    /* The additive API leaves legacy rows and rendering byte-for-byte
       unchanged. Enrollment changes only the optional generation. */
    R2LogRecordBatch legacy_batch = {0}, scoped_batch = {0};
    R2EvidenceGeneration generation = {0}, observed = {0};
    ok = ok && r2_log_search_additional_records("ADDITIONAL-CUE-BASE", 2, 0,
        ids + 3, 2, &legacy_batch) == 0 &&
        r2_log_search_additional_records_scoped("ADDITIONAL-CUE-BASE", 2, 0,
            ids + 3, 2, &scoped_batch, &observed) == 0 &&
        legacy_batch.count == scoped_batch.count &&
        legacy_batch.incomplete == scoped_batch.incomplete &&
        !strcmp(legacy_batch.text, scoped_batch.text);
    r2_log_release_records(&scoped_batch);
    ok = ok && r2_log_evidence_enroll(&generation) == 0 &&
        r2_log_search_additional_records_scoped("ADDITIONAL-CUE-BASE", 2, 0,
            ids + 3, 2, &scoped_batch, &observed) == 0 &&
        r2_evidence_generation_valid(&observed) &&
        !memcmp(observed.bytes, generation.bytes, sizeof(generation.bytes)) &&
        scoped_batch.count == legacy_batch.count &&
        scoped_batch.incomplete == legacy_batch.incomplete &&
        !strcmp(scoped_batch.text, legacy_batch.text);
    for (size_t i = 0; ok && i < scoped_batch.count; ++i) {
        const R2LogRecordSpan *x = &scoped_batch.records[i], *y = &legacy_batch.records[i];
        ok = x->event_id == y->event_id && x->offset == y->offset && x->length == y->length &&
            x->details_offset == y->details_offset && x->details_length == y->details_length;
    }
    r2_log_release_records(&legacy_batch);
    r2_log_release_records(&scoped_batch);
    ObservedCues cues={0};
    ok = ok && r2_log_search_additional_records_observed("ADDITIONAL-CUE-BASE",3,0,
        ids+3,2,&scoped_batch,&observed,2,capture_cue,&cues)==0 &&
        scoped_batch.count==3 && cues.calls==2 && cues.ids[0]==scoped_batch.records[0].event_id &&
        cues.ids[1]==scoped_batch.records[1].event_id &&
        !memcmp(cues.generation.bytes,generation.bytes,sizeof(generation.bytes));
    r2_log_release_records(&scoped_batch);
    cues=(ObservedCues){0};
    ok = ok && r2_log_search_earlier_record_observed("ADDITIONAL-CUE-BASE",0,
        ids+2,3,&scoped_batch,&observed,capture_cue,&cues)==0 &&
        scoped_batch.count==1 && scoped_batch.incomplete && cues.calls==1 &&
        cues.ids[0]==ids[0] && scoped_batch.records[0].event_id==ids[0] &&
        !memcmp(cues.generation.bytes,generation.bytes,sizeof(generation.bytes));
    r2_log_release_records(&scoped_batch);
    cues=(ObservedCues){0};
    ok = ok && r2_log_search_additional_records_observed("ADDITIONAL-CUE-BASE",3,0,
        ids+3,2,&scoped_batch,NULL,2,capture_cue,&cues)==0 && scoped_batch.count==3 && !cues.calls;
    r2_log_release_records(&scoped_batch);
    ok = ok && r2_log_search_additional_records_scoped("NO-SUCH-SCOPED-CUE-FIXTURE", 2, 0,
        NULL, 0, &scoped_batch, &observed) == 0 && !scoped_batch.count &&
        !r2_evidence_generation_valid(&observed);
    r2_log_release_records(&scoped_batch);
    observed = generation;
    ok = ok && r2_log_search_additional_records_scoped(NULL, 2, 0, NULL, 0,
        &scoped_batch, &observed) == -1 && !r2_evidence_generation_valid(&observed);
    r2_log_release_records(&scoped_batch);

    int64_t anchor = r2_log_event(R2_LOG_MEMORY, "additional_anchor",
        "ADDITIONAL-RELATION-ANCHOR", "one already retained seed", "link-smoke");
    if (anchor <= 0) return 0;
    int64_t retained[5] = {anchor};
    int64_t target = 0;
    for (int i = 0; i < 5; ++i) {
        int64_t neighbor = r2_log_event(R2_LOG_MEMORY, "additional_neighbor",
            i == 0 ? "ADDITIONAL-REVERSE-SEED" : "additional related evidence",
            NULL, "link-smoke");
        if (neighbor <= 0 || r2_log_link(anchor, neighbor, "related_evidence", NULL) != 0)
            return 0;
        if (!i) target = neighbor;
        else retained[i] = neighbor;
    }
    /* Two relationship types for the same retained endpoint must not
       exhaust the edge scan before the older unselected neighbor. */
    if (r2_log_link(anchor, retained[4], "additional_edge", "same endpoint") != 0)
        return 0;
    char direction[128];
    snprintf(direction, sizeof(direction), "Relationship: event [%" PRId64 "] -> event [%" PRId64 "]",
        anchor, target);
    ok = ok && r2_log_search_additional_records("ADDITIONAL-RELATION-ANCHOR", 1, 0,
        retained, 5, &batch) == 0 && batch.count == 1 && !batch.incomplete &&
        batch.records[0].event_id == target && strstr(batch.text, "related_evidence") &&
        strstr(batch.text, direction);
    r2_log_release_records(&batch);

    cues=(ObservedCues){0};
    ok = ok && r2_log_search_additional_records_observed("ADDITIONAL-RELATION-ANCHOR",1,0,
        retained,5,&batch,&observed,2,capture_cue,&cues)==0 &&
        batch.count==1 && cues.calls==1 && cues.ids[0]==target &&
        !memcmp(cues.generation.bytes,generation.bytes,sizeof(generation.bytes));
    r2_log_release_records(&batch);

    /* Reverse traversal must report the stored edge direction, not
       accidentally reverse the relationship when the target is the seed. */
    ok = ok && r2_log_search_additional_records("ADDITIONAL-REVERSE-SEED", 1, 0,
        &target, 1, &batch) == 0 && batch.count == 1 && !batch.incomplete &&
        batch.records[0].event_id == anchor && strstr(batch.text, direction);
    r2_log_release_records(&batch);
    /* Legacy text search must keep its previous rendering. */
    char *legacy = r2_log_search("ADDITIONAL-RELATION-ANCHOR", 1);
    ok = ok && legacy && !strstr(legacy, "Relationship: event [");
    free(legacy);
    /* Legacy callers still receive the anchor and two most recent links. */
    ok = ok && r2_log_search_records("ADDITIONAL-RELATION-ANCHOR", 1, &batch) == 0 &&
        batch.count == 3 && batch.incomplete && batch.records[0].event_id == anchor &&
        batch.records[1].event_id == retained[4] && batch.records[2].event_id == retained[3];
    r2_log_release_records(&batch);
    return ok;
}

int main(void)
{
    if (r2_log_init() != 0) {
        fprintf(stderr, "Life Log initialization failed.\n");
        return 1;
    }

    int64_t other = r2_log_event(R2_LOG_MEMORY, "related_experience",
                                 "related prior experience",
                                 "context reachable through explicit relationship links",
                                 "link-smoke");
    int64_t linked = r2_log_event(R2_LOG_MEMORY, "identity_relation",
                                  "explicit current-user identity relationship",
                                  "subject=current_user; relation=mother_of; object=R2",
                                  "link-smoke");
    int64_t seed = r2_log_event(R2_LOG_MEMORY, "identity_seed",
                                "unique identity seed event",
                                "the user identity is linked from this event",
                                "link-smoke");
    char notes[70001];
    memset(notes, 'N', sizeof(notes) - 1);
    memcpy(notes + sizeof(notes) - sizeof("VISUAL-SOURCE-TAIL"),
           "VISUAL-SOURCE-TAIL", sizeof("VISUAL-SOURCE-TAIL"));
    if (seed <= 0 || linked <= 0 || other <= 0 ||
        r2_log_link(seed, linked, "identity_evidence",
                    "explicit statement stored as a durable relationship link") != 0 ||
        r2_log_link(linked, other, "relationship_context",
                    notes) != 0) {
        fprintf(stderr, "Could not create linked identity test records.\n");
        r2_log_shutdown();
        return 1;
    }

    sqlite3 *edges = NULL;
    int edge_ok = sqlite3_open(R2_DIARY_DATABASE, &edges) == SQLITE_OK &&
        sqlite3_exec(edges,
            "CREATE TRIGGER smoke_skip_edge BEFORE INSERT ON r2_log_links "
            "WHEN NEW.relationship='skipped_edge' BEGIN SELECT RAISE(IGNORE); END; "
            "CREATE TRIGGER smoke_remove_edge AFTER INSERT ON r2_log_links "
            "WHEN NEW.relationship='removed_edge' BEGIN DELETE FROM r2_log_links WHERE id=NEW.id; END;",
            NULL, NULL, NULL) == SQLITE_OK &&
        r2_log_link(seed, linked, "identity_evidence", "duplicate retry") == 0 &&
        r2_log_link(seed, linked, "skipped_edge", NULL) != 0 &&
        r2_log_link(seed, linked, "removed_edge", NULL) != 0 &&
        r2_log_link(seed, INT64_MAX, "missing_endpoint", NULL) != 0;
    sqlite3_stmt *edge_count = NULL;
    if (edge_ok)
        edge_ok = sqlite3_prepare_v2(edges,
            "SELECT COUNT(*) FROM r2_log_links WHERE relationship IN "
            "('identity_evidence','skipped_edge','removed_edge','missing_endpoint');",
            -1, &edge_count, NULL) == SQLITE_OK &&
            sqlite3_step(edge_count) == SQLITE_ROW && sqlite3_column_int(edge_count, 0) == 1;
    sqlite3_finalize(edge_count);
    sqlite3_close(edges);
    if (!edge_ok)
        fprintf(stderr, "Stored relationship verification failed.\n");

    /* Two selected neighbors cannot make a larger link set appear complete. */
    int link_bound_ok = additional_retrieval_ok();
    if (!link_bound_ok)
        fprintf(stderr, "Life Log overlapping cue or relationship allocation failed.\n");
    int64_t bounded_anchor = r2_log_event(R2_LOG_MEMORY, "bounded_anchor",
        "LIMITED-RELATION-ANCHOR", "one base event", "link-smoke");
    for (int i = 0; i < 5; ++i) {
        char marker[40];
        snprintf(marker, sizeof(marker), "LIMITED-LINK-%d", i);
        int64_t neighbor = r2_log_event(R2_LOG_MEMORY, "bounded_neighbor",
            marker, "related evidence", "link-smoke");
        if (bounded_anchor <= 0 || neighbor <= 0 ||
            r2_log_link(bounded_anchor, neighbor, "related_evidence", NULL) != 0)
            link_bound_ok = 0;
    }
    R2LogRecordBatch bounded = {0};
    if (r2_log_search_records("LIMITED-RELATION-ANCHOR", 1, &bounded) != 0)
        link_bound_ok = 0;
    else if (bounded.count != 3 || !bounded.incomplete ||
             !strstr(bounded.text, "LIMITED-LINK-4") ||
             !strstr(bounded.text, "LIMITED-LINK-3") ||
             strstr(bounded.text, "LIMITED-LINK-2"))
        link_bound_ok = 0;
    r2_log_release_records(&bounded);
    if (r2_log_search_records("unique identity seed event", 1, &bounded) != 0 ||
        bounded.incomplete) link_bound_ok = 0;
    r2_log_release_records(&bounded);
    for (int i = 0; i < 5; ++i) {
        int64_t base = r2_log_event(R2_LOG_MEMORY, "bounded_base",
            "LIMITED-MULTIBASE", "separate source event", "link-smoke");
        for (int j = 0; j < 2; ++j) {
            int64_t neighbor = r2_log_event(R2_LOG_MEMORY, "bounded_child",
                "another related event", "global link boundary", "link-smoke");
            if (base <= 0 || neighbor <= 0 ||
                r2_log_link(base, neighbor, "related_evidence", NULL) != 0)
                link_bound_ok = 0;
        }
    }
    if (r2_log_search_records("LIMITED-MULTIBASE", 5, &bounded) != 0 ||
        bounded.count != 13 || !bounded.incomplete) link_bound_ok = 0;
    r2_log_release_records(&bounded);
    if (!link_bound_ok)
        fprintf(stderr, "Bounded Life Log links hid retrieval incompleteness.\n");

    char *from_seed = r2_log_search("identity", 10);
    char *from_relation = r2_log_search("explicit current-user identity relationship", 10);
    int ok = from_seed && from_relation &&
             strstr(from_seed, "explicit current-user identity relationship") &&
             strstr(from_seed, "identity_evidence") &&
             strstr(from_seed, "subject=current_user; relation=mother_of; object=R2") &&
             strstr(from_seed, "related prior experience") &&
             strstr(from_seed, "relationship_context") &&
             strstr(from_seed, notes) &&
             strstr(from_relation, "unique identity seed event") &&
             strstr(from_relation, "identity_evidence") &&
             strstr(from_relation, "related prior experience");
    if (!ok) {
        fprintf(stderr, "Life Log search did not traverse explicit links in both directions.\n");
        if (from_seed) fprintf(stderr, "Seed search:\n%s\n", from_seed);
        if (from_relation) fprintf(stderr, "Relation search:\n%s\n", from_relation);
    }
    free(from_seed);
    free(from_relation);

    char archived_user[6001], archived_reply[6001];
    memset(archived_user, 'U', sizeof(archived_user) - 1);
    memset(archived_reply, 'A', sizeof(archived_reply) - 1);
    memcpy(archived_user + sizeof(archived_user) - sizeof("deep_archive%marker"),
           "deep_archive%marker", sizeof("deep_archive%marker"));
    memcpy(archived_reply + sizeof(archived_reply) - sizeof("assistant archive tail"),
           "assistant archive tail", sizeof("assistant archive tail"));
    int64_t archived = r2_log_conversation_turn(archived_user, archived_reply);
    char *current_match = r2_log_search("assistant archive tail", 10);
    int current_exact = current_match && strstr(current_match, archived_user) &&
        strstr(current_match, archived_reply) && !strstr(current_match, "Archived conversation [");
    free(current_match);

    /* Simulate a conversation saved before the event included the full pair. */
    sqlite3 *preview_db = NULL;
    sqlite3_stmt *preview = NULL;
    int preview_ok = sqlite3_open(R2_DIARY_DATABASE, &preview_db) == SQLITE_OK &&
        sqlite3_prepare_v2(preview_db,
            "UPDATE r2_log_events SET details='Legacy conversation preview', "
            "utc_time='1999-08-23T04:00:00Z', local_time='1999-08-23 00:00:00 -0400' WHERE id=?",
            -1, &preview, NULL) == SQLITE_OK &&
        sqlite3_bind_int64(preview, 1, archived) == SQLITE_OK &&
        sqlite3_step(preview) == SQLITE_DONE && sqlite3_changes(preview_db) == 1;
    sqlite3_finalize(preview);
    sqlite3_close(preview_db);

    int64_t anchor = r2_log_event(R2_LOG_MEMORY, "archive_anchor",
                                  "deep_archive%marker", "unique related pointer", "link-smoke");
    int64_t maintenance = r2_log_event(R2_LOG_CONTINUITY, "continuity_updated",
        "Startup maintenance deep_archive%marker", "Launch bookkeeping", "r2_init");
    R2LogRecordBatch records = {0};
    int archive_ok = current_exact && preview_ok && archived > 0 && anchor > archived &&
        maintenance > anchor &&
        r2_log_link(anchor, archived, "archive_evidence", NULL) == 0 &&
        r2_log_link(anchor, maintenance, "maintenance_related", NULL) == 0 &&
        r2_log_search_conversation_records("deep_archive%marker", 10, &records) == 0 &&
        records.count == 2 && strstr(records.text, archived_user) &&
        strstr(records.text, archived_reply) &&
        strstr(records.text, "    Recorded: 1999-08-23T04:00:00Z | 1999-08-23 00:00:00 -0400") &&
        !strstr(records.text, "Startup maintenance");
    r2_log_release_records(&records);
    archive_ok = archive_ok && r2_log_search_records("deep_archive%marker", 10, &records) == 0 &&
        records.count == 3 && strstr(records.text, "Startup maintenance");
    r2_log_release_records(&records);
    char *literal_miss = r2_log_search("deepXarchive%marker", 10);
    archive_ok = archive_ok && literal_miss &&
        strstr(literal_miss, "No Life Log events matched");
    free(literal_miss);
    char *reply_match = r2_log_search("assistant archive tail", 10);
    archive_ok = archive_ok && reply_match &&
        strstr(reply_match, archived_user) && strstr(reply_match, archived_reply);
    free(reply_match);
    char *linked_match = r2_log_search("unique related pointer", 10);
    archive_ok = archive_ok && linked_match && strstr(linked_match, "Linked event [") &&
        strstr(linked_match, archived_user) && strstr(linked_match, archived_reply);
    free(linked_match);
    char *preview_match = r2_log_search("Legacy conversation preview", 10);
    archive_ok = archive_ok && preview_match &&
        strstr(preview_match, archived_user) && strstr(preview_match, archived_reply);
    free(preview_match);
    char *recent = r2_log_recent(10);
    archive_ok = archive_ok && recent && strstr(recent, archived_user) && strstr(recent, archived_reply);
    free(recent);
    if (!archive_ok)
        fprintf(stderr, "Life Log did not return the complete original archived turn.\n");

    int64_t imagination_start = r2_log_event(R2_LOG_CONTINUITY, "continuity_updated",
        "Imagination startup bookkeeping", "Module registration", "Imagination.c");
    int64_t imagined_event = r2_log_event(R2_LOG_HYPOTHETICAL, "scenario_created",
        "Imagined scene about startup bookkeeping", "Copper sundial scenario", "Imagination.c");
    int registration_ok = imagination_start > 0 && imagined_event > imagination_start &&
        r2_log_link(imagined_event, imagination_start, "registration_related", "fixture") == 0 &&
        r2_log_search_conversation_records("startup bookkeeping", 10, &records) == 0 &&
        records.count == 1 && strstr(records.text, "Imagined scene") &&
        !strstr(records.text, "Imagination startup bookkeeping");
    r2_log_release_records(&records);
    registration_ok = registration_ok &&
        r2_log_search_conversation_records("Copper sundial scenario", 10, &records) == 0 &&
        records.count == 1 && !strstr(records.text, "registration_related");
    r2_log_release_records(&records);
    registration_ok = registration_ok &&
        r2_log_search_records("Copper sundial scenario", 10, &records) == 0 &&
        records.count == 2 && strstr(records.text, "Imagination startup bookkeeping");
    r2_log_release_records(&records);
    if (!registration_ok)
        fprintf(stderr, "Imagination registration reached conversational recall or vanished from diagnostics.\n");
    archive_ok = archive_ok && registration_ok;

    int64_t schema_start = r2_log_event(R2_LOG_LIFECYCLE, "life_log_initialized",
        "Store startup bookkeeping fixture", "Database is open.", "Log.c");
    int64_t schema_milestone = r2_log_event(R2_LOG_MILESTONE, "milestone",
        "Store initialization milestone fixture", "One-time schema registration.", "life_log_first_initialized");
    int64_t real_start = r2_log_event(R2_LOG_MILESTONE, "milestone",
        "R2's first successful startup fixture", "Physical robot startup.", "r2_first_successful_start");
    int bookkeeping_ok = schema_start > 0 && schema_milestone > 0 && real_start > 0 &&
        r2_log_link(real_start, schema_start, "fixture_schema_link", "fixture") == 0 &&
        r2_log_link(real_start, schema_milestone, "fixture_schema_link", "fixture") == 0;
    bookkeeping_ok = bookkeeping_ok &&
        r2_log_search_conversation_records("startup fixture", 10, &records) == 0 &&
        records.count == 1 && strstr(records.text, "Physical robot startup.") &&
        !strstr(records.text, "fixture_schema_link");
    r2_log_release_records(&records);
    bookkeeping_ok = bookkeeping_ok &&
        r2_log_search_conversation_records("Store initialization milestone fixture", 10, &records) == 0 &&
        records.count == 0;
    r2_log_release_records(&records);
    bookkeeping_ok = bookkeeping_ok &&
        r2_log_search_records("startup fixture", 10, &records) == 0 &&
        records.count == 3 && strstr(records.text, "One-time schema registration.");
    r2_log_release_records(&records);
    if (!bookkeeping_ok)
        fprintf(stderr, "Life Log initialization was presented as activity or lost from operational search.\n");
    archive_ok = archive_ok && bookkeeping_ok;

    int64_t first_experience = r2_log_world_event("Chisel", "secured",
        "Chisel returned to the cupboard", "Observed by the fixture.");
    int64_t recent_experience = r2_log_world_event("Pliers", "secured",
        "Pliers returned to the pegboard", "The pegboard slot is marked with an orange stripe.");
    int experiential_ok = first_experience > 0 && recent_experience > first_experience &&
        r2_log_event(R2_LOG_WORLD, "dream_reported", "Imagined a blue cabinet",
                     NULL, "Reality.c") > 0 &&
        r2_log_event(R2_LOG_SENSORY, "camera_visual_change_notice", "Camera availability only",
                     NULL, "fixture") > 0 &&
        r2_log_event(R2_LOG_WORLD, "autonomous_needs_action_rejected", "Unperformed repair",
                     NULL, "r2") > 0 &&
        r2_log_recent_experiences(1, &records) == 0 &&
        records.count == 1 && records.incomplete &&
        records.records[0].event_id == recent_experience &&
        strstr(records.text, "The pegboard slot is marked with an orange stripe.") &&
        !strstr(records.text, "Imagined a blue cabinet") &&
        !strstr(records.text, "Camera availability only") &&
        !strstr(records.text, "Unperformed repair");
    r2_log_release_records(&records);
    if (!experiential_ok)
        fprintf(stderr, "Recent experience selection lost a complete recorded action.\n");
    archive_ok = archive_ok && experiential_ok;

    /* Legacy rows can contain bytes that the text interface cannot render. */
    sqlite3 *legacy = NULL;
    int exact_ok = sqlite3_open(R2_DIARY_DATABASE, &legacy) == SQLITE_OK &&
        sqlite3_exec(legacy,
            "UPDATE r2_log_events SET details='prefix'||char(0)||'tail' "
            "WHERE event_type='related_experience';", NULL, NULL, NULL) == SQLITE_OK;
    if (legacy) sqlite3_close(legacy);
    if (exact_ok) {
        char *direct = r2_log_search("related prior experience", 10);
        char *indirect = r2_log_search("explicit current-user identity relationship", 10);
        exact_ok = !direct && !indirect;
        free(direct);
        free(indirect);

        exact_ok = exact_ok && r2_log_search_records("explicit current-user identity relationship", 1,
            &records) == 0 && records.incomplete && records.count == 2 &&
            records.records[0].event_id == linked && records.records[1].event_id == seed &&
            !strstr(records.text, "prefix");
        r2_log_release_records(&records);

        int64_t older = r2_log_event(R2_LOG_MEMORY, "structured_old", "STRUCTURED-ROW oldest",
                                     "old intact evidence", "link-smoke");
        int64_t bad = r2_log_event(R2_LOG_MEMORY, "structured_bad", "STRUCTURED-ROW damaged",
                                   "invalid evidence placeholder", "link-smoke");
        int64_t newer = r2_log_event(R2_LOG_MEMORY, "structured_new", "STRUCTURED-ROW newest",
                                     "recent intact evidence", "link-smoke");
        legacy = NULL;
        exact_ok = exact_ok && older > 0 && bad > older && newer > bad &&
            sqlite3_open(R2_DIARY_DATABASE, &legacy) == SQLITE_OK &&
            sqlite3_exec(legacy, "UPDATE r2_log_events SET details=CAST(x'c328' AS TEXT) "
                "WHERE event_type='structured_bad';", NULL, NULL, NULL) == SQLITE_OK;
        if (legacy) sqlite3_close(legacy);
        ObservedCues observed = {0};
        R2EvidenceGeneration generation = {0};
        exact_ok = exact_ok && r2_log_search_additional_records_observed("STRUCTURED-ROW", 2, 0,
            NULL, 0, &records, &generation, 2, capture_cue, &observed) == 0 &&
            records.incomplete && records.count == 2 && observed.calls == 2 &&
            records.records[0].event_id == newer && records.records[1].event_id == older &&
            observed.ids[0] == newer && observed.ids[1] == older &&
            !strstr(records.text, "STRUCTURED-ROW damaged");
        r2_log_release_records(&records);
        exact_ok = exact_ok && r2_log_search_records("STRUCTURED-ROW damaged", 2, &records) == 0 &&
            records.incomplete && !records.count && strstr(records.text, "No complete Life Log records");
        r2_log_release_records(&records);

        int64_t literal = r2_log_event(R2_LOG_MEMORY, "literal_match", "Archived phrase",
            "MiXeD%_NeEdLe and SCOPE ÄMARK", "link-smoke");
        int64_t decoy = r2_log_event(R2_LOG_MEMORY, "literal_decoy", "Archived phrase",
            "MiXeDXXNeEdLe and SCOPE ämark", "link-smoke");
        exact_ok = exact_ok && literal>0 && decoy>literal &&
            r2_log_search_records("mixed%_needle", 4, &records)==0 &&
            !records.incomplete && records.count==1 && records.records[0].event_id==literal;
        r2_log_release_records(&records);
        exact_ok = exact_ok && r2_log_search_records("Ämark", 4, &records)==0 &&
            !records.incomplete && records.count==1 && records.records[0].event_id==literal;
        r2_log_release_records(&records);

        legacy = NULL;
        exact_ok = exact_ok && sqlite3_open(R2_DIARY_DATABASE,&legacy)==SQLITE_OK &&
            sqlite3_exec(legacy,"UPDATE r2_log_events SET details='hidden'||char(0)||'CuE aFtEr NuL' "
                "WHERE event_type='literal_match';",NULL,NULL,NULL)==SQLITE_OK;
        if(legacy) sqlite3_close(legacy);
        exact_ok = exact_ok && r2_log_search_records("cue after nul", 4, &records)==0 &&
            records.incomplete && !records.count;
        r2_log_release_records(&records);
    }
    if (!exact_ok)
        fprintf(stderr, "Life Log returned shortened text for an unrepresentable record.\n");

    /* A memory_saved bookkeeping failure must be reported, not silently
       treated as a successful cross-database update. */
    int memory_update_ok = 1;
    sqlite3 *test_db = NULL;
    if (sqlite3_open(R2_DIARY_DATABASE, &test_db) != SQLITE_OK) {
        fprintf(stderr, "Could not open Life Log DB for memory_saved failure injection.\\n");
        memory_update_ok = 0;
    } else if (sqlite3_exec(test_db,
        "CREATE TRIGGER smoke_fail_memory_saved "
        "BEFORE UPDATE OF memory_saved ON r2_log_events "
        "BEGIN SELECT RAISE(ABORT,'intentional memory_saved failure'); END",
        NULL, NULL, NULL) != SQLITE_OK) {
        fprintf(stderr, "Could not install memory_saved failure trigger.\\n");
        memory_update_ok = 0;
    }
    if (test_db) sqlite3_close(test_db);

    int64_t event_id = -1;
    if (memory_update_ok) {
        event_id = r2_log_event_with_memory(
            R2_LOG_MEMORY, "memory_saved_failure_regression",
            "memory_saved bookkeeping failure test",
            "The Life Log event should remain authoritative after a pointer-update failure.",
            "log-linked-retrieval-smoke", 1);
        if (event_id <= 0) {
            fprintf(stderr, "Life Log event was lost during memory_saved failure injection.\\n");
            memory_update_ok = 0;
        }
    }

    test_db = NULL;
    sqlite3_stmt *statement = NULL;
    if (memory_update_ok &&
        (sqlite3_open(R2_DIARY_DATABASE, &test_db) != SQLITE_OK ||
         sqlite3_prepare_v2(test_db,
            "SELECT memory_saved FROM r2_log_events WHERE id=?",
            -1, &statement, NULL) != SQLITE_OK ||
         sqlite3_bind_int64(statement, 1, event_id) != SQLITE_OK ||
         sqlite3_step(statement) != SQLITE_ROW ||
         sqlite3_column_int(statement, 0) != 0)) {
        fprintf(stderr, "Life Log did not preserve the event after memory_saved update failure.\\n");
        memory_update_ok = 0;
    }
    if (statement) sqlite3_finalize(statement);
    if (test_db) {
        if (sqlite3_exec(test_db, "DROP TRIGGER IF EXISTS smoke_fail_memory_saved",
                         NULL, NULL, NULL) != SQLITE_OK) {
            fprintf(stderr, "Could not remove memory_saved failure trigger.\\n");
            memory_update_ok = 0;
        }
        sqlite3_close(test_db);
    }

    r2_log_shutdown();
    if (!ok || !memory_update_ok || !edge_ok || !exact_ok || !archive_ok || !link_bound_ok) return 1;
    puts("Life Log linked retrieval and failed memory_saved bookkeeping are handled correctly.");
    return 0;
}
