/* Complete recall boundaries and exact reflection provenance, with real SQLite. */
#define main r2_program_main
#include "../r2.c"
#undef main
#include <assert.h>

static int failed_context;
char *__wrap_r2_reality_context(void) { return failed_context == 1 ? NULL : strdup("REALITY-STATE"); }
char *__wrap_r2_reward_context(void) { return failed_context == 2 ? NULL : strdup("REWARD-STATE"); }
char *__wrap_r2_addiction_report(void) { return failed_context == 3 ? NULL : strdup("INTEREST-STATE"); }

static void check_reflection_context(void)
{
    assert(!append_reality_context(NULL));
    for (failed_context = 1; failed_context <= 3; ++failed_context)
        assert(!append_reality_context(strdup("DIARY-CONTEXT")));
    failed_context = 0;
    char *complete = append_reality_context(strdup("DIARY-CONTEXT"));
    assert(complete && !strcmp(complete,
        "DIARY-CONTEXT\n\nREALITY-STATE\n\nREWARD-STATE\n\nINTEREST-STATE"));
    free(complete);
}

static int64_t scalar(sqlite3 *db, const char *sql, int64_t id)
{
    sqlite3_stmt *st = NULL;
    assert(sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK);
    if (id) assert(sqlite3_bind_int64(st, 1, id) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW);
    int64_t value = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return value;
}

static void check_allocator(const char *record)
{
    char *retrieval = NULL;
    assert(asprintf(&retrieval, "CURRENT TURN RETRIEVED CONTEXT\n%s", record) > 0);
    char *optional = malloc(60001);
    assert(optional); memset(optional, 'h', 60000); optional[60000] = '\0';
    Message messages[] = {
        {"system", "============================================================\nIDENTITY AND PERSISTENT MEMORY\nComplete instructions.", 1, 0},
        {"system", retrieval, 0, 0},
        {"assistant", optional, 0, 0},
        {"user", "ACTUAL USER QUERY", 0, 0},
        {"assistant", "[R2_INTERNAL_TOOL_REQUEST]\ncompleted", 0, 0},
        {"user", "[R2_INTERNAL_TOOL_RESULT]\nCOMPLETE ACTION EVIDENCE", 0, 1},
        {"system", "HELPER CONTRACT without a conversation heading: preserve every instruction.", 0, 0}
    };
    unsigned char include[] = {1, 1, 1, 1, 1, 1, 1};
    size_t lengths[] = {10, 100, 500, 2, 5, 7, 1};
    size_t required = 0;
    assert(r2_preserve_inference_units(messages, 7, include, lengths, 3,
                                       200, 40000, 0, &required) == 0);
    assert(required > 20000 && !include[2] && lengths[2] == 0);
    struct json_object *array = json_object_new_array();
    assert(array);
    size_t out_index = 0;
    for (size_t i = 0; i < 7; ++i) {
        if (!include[i]) continue;
        assert(lengths[i] == strlen(messages[i].content));
        assert(ollama_json_append_message(array, messages[i].role, messages[i].content,
                                           lengths[i], NULL, NULL) == 0);
        struct json_object *entry = json_object_array_get_idx(array, out_index++), *text = NULL;
        assert(json_object_object_get_ex(entry, "content", &text));
        assert(!strcmp(json_object_get_string(text), messages[i].content));
    }
    json_object_put(array);
    /* A genuinely insufficient configured window must not send a prefix. */
    unsigned char old_include[7]; size_t old_lengths[7];
    memcpy(old_include, include, sizeof(include)); memcpy(old_lengths, lengths, sizeof(lengths));
    assert(r2_preserve_inference_units(messages, 7, include, lengths, 3,
                                       200, 1000, 0, &required) == -1 && errno == E2BIG);
    assert(!memcmp(include, old_include, sizeof(include)));
    assert(!memcmp(lengths, old_lengths, sizeof(lengths)));
    assert(strstr(retrieval, "PAYLOAD-END"));
    /* A helper's otherwise unrecognized system contract is required even
       when the user text alone would fit the window. */
    Message helper[] = {{"system", optional, 0, 0}, {"user", "helper task", 0, 0}};
    unsigned char helper_include[] = {1, 1}; size_t helper_lengths[] = {10, 11};
    assert(r2_preserve_inference_units(helper, 2, helper_include, helper_lengths,
                                       1, 0, 1000, 0, &required) == -1 && errno == E2BIG);
    assert(required > 60000 && helper_include[0] && helper_lengths[0] == 10);
    free(optional); free(retrieval);
}

int main(void)
{
    check_reflection_context();
    assert(mkdir(R2_ROOT, 0700) == 0 || errno == EEXIST);
    assert(mkdir(R2_HOME, 0700) == 0 || errno == EEXIST);
    assert(r2_diary_init() == 0 && r2_log_init() == 0 && r2_sj_init() == 0);
    int64_t second = r2_log_sensory("boundary_search", "BOUNDARY-SEARCH second", "ACTUAL-SECOND-EVENT", "second source");
    assert(second > 0);
    char *large = malloc(24001); assert(large);
    memset(large, 'p', 24000); large[24000] = '\0';
    char *payload = NULL;
    assert(asprintf(&payload,
        "BOUNDARY-SEARCH\n\nparagraph two\n\n[%lld] fabricated quoted header\n"
        "This is still the SAME event.\n\n%s\nPAYLOAD-END", (long long)second, large) > 0);
    free(large);
    int64_t first = r2_log_sensory("boundary_search", "BOUNDARY-SEARCH first", payload, "first source");
    assert(first > 0);
    R2LogRecordBatch batch = {0};
    assert(r2_log_search_records("BOUNDARY-SEARCH", 10, &batch) == 0);
    assert(batch.count == 2 && batch.records[0].event_id == first && batch.records[1].event_id == second);
    R2HistorySelection history = {0};
    assert(r2_history_append_unique_records(&history, &batch) == 0);
    assert(history.count == 2 && strstr(history.text, payload) && strstr(history.text, "ACTUAL-SECOND-EVENT"));
    size_t original_length = history.length;
    assert(r2_history_append_unique_records(&history, &batch) == 0);
    assert(history.count == 2 && history.length == original_length);
    check_allocator(history.text);
    /* A native batch that fails after a valid first span must not leave
       that span or a stale overlap offset in the prior selection. */
    R2HistorySelection rollback = {0};
    assert(r2_history_append_unique_row(&rollback, second,
        batch.text + batch.records[1].offset, batch.records[1].length) == 0);
    size_t retained = rollback.length;
    char *retained_text = strdup(rollback.text);
    assert(retained_text);
    rollback.duplicate_offset = 1;
    rollback.duplicate_length = 2;
    R2LogRecordSpan corrupted[] = {batch.records[0], batch.records[1]};
    corrupted[1].offset = strlen(batch.text) + 1;
    R2LogRecordBatch malformed = batch;
    malformed.records = corrupted;
    assert(r2_history_append_unique_records(&rollback, &malformed) == -1 &&
        rollback.count == 1 && rollback.ids[0] == second &&
        rollback.length == retained && !strcmp(rollback.text, retained_text) &&
        rollback.duplicate_offset == 1 && rollback.duplicate_length == 2);
    assert(r2_history_append_unique_records(&rollback, &batch) == 0 &&
        rollback.count == 2 && rollback.ids[1] == first && strstr(rollback.text, payload));
    free(retained_text);
    r2_history_release(&rollback);
    r2_log_release_records(&batch); r2_history_release(&history); free(payload);

    /* A one-row search must report the other matching source record without
       returning a fragment of it or changing the selected newest record. */
    assert(r2_log_search_records("BOUNDARY-SEARCH", 1, &batch) == 0);
    assert(batch.count == 1 && batch.records[0].event_id == first && batch.incomplete);
    assert(strstr(batch.text, "PAYLOAD-END") && !strstr(batch.text, "ACTUAL-SECOND-EVENT"));
    r2_log_release_records(&batch);
    assert(r2_log_search_records("BOUNDARY-SEARCH", 2, &batch) == 0);
    assert(batch.count == 2 && !batch.incomplete);
    r2_log_release_records(&batch);

    int64_t activity = r2_log_sensory("staging_note", "TRANSPORT-EVIDENCE valid experience", NULL, "staging");
    int64_t failure = r2_log_event(R2_LOG_ERROR, "ollama_transport_failure",
        "TRANSPORT-EVIDENCE planner timed out", "PRIVATE-TRANSPORT-DIAGNOSTIC", "llama3.1:8b");
    int64_t http_failure = r2_log_event(R2_LOG_ERROR, "ollama_http_failure",
        "TRANSPORT-EVIDENCE planner HTTP error", "PRIVATE-HTTP-DIAGNOSTIC", "llama3.1:8b");
    assert(activity > 0 && failure > activity && http_failure > failure);
    assert(r2_log_link(activity, failure, "fixture_diagnostic", NULL) == 0);
    assert(r2_log_link(activity, http_failure, "fixture_diagnostic", NULL) == 0);
    assert(r2_log_search_conversation_records("TRANSPORT-EVIDENCE", 1, &batch) == 0);
    assert(batch.count == 1 && batch.records[0].event_id == activity && !batch.incomplete);
    assert(!strstr(batch.text, "PRIVATE-TRANSPORT-DIAGNOSTIC") && !strstr(batch.text, "PRIVATE-HTTP-DIAGNOSTIC"));
    r2_log_release_records(&batch);
    char *diagnostics = r2_log_search("TRANSPORT-EVIDENCE", 10);
    assert(diagnostics && strstr(diagnostics, "PRIVATE-TRANSPORT-DIAGNOSTIC") &&
           strstr(diagnostics, "PRIVATE-HTTP-DIAGNOSTIC"));
    free(diagnostics);

    int64_t speech[] = {
        r2_log_sensory("speech_transcribed", "Actual first recognized clip", "same recognized words", "physical mic"),
        r2_log_sensory("speech_transcribed", "Actual second recognized clip", "same recognized words", "movie monitor")
    };
    assert(speech[0] > 0 && speech[1] > 0);
    int64_t reflections[2], diary_ids[2];
    sqlite3 *connection = NULL;
    assert(sqlite3_open(R2_DIARY_DATABASE, &connection) == SQLITE_OK);
    int64_t invalid_id = -1;
    assert(r2_diary_stage_reflection("REFLECTION_WITH_NON_SPEECH_EVIDENCE", &second, 1, &invalid_id) == -1);
    assert(invalid_id == 0);
    assert(scalar(connection,
        "SELECT COUNT(*) FROM diary_entries WHERE entry='REFLECTION_WITH_NON_SPEECH_EVIDENCE'", 0) == 0);
    /* An apparently successful write can rewrite diary content or its
       evidence receipt. Reject the whole staging transaction in either case. */
    const char *staging_mutations[] = {
        "CREATE TRIGGER rewrite_stage AFTER INSERT ON diary_entries "
        "WHEN NEW.entry='REWRITTEN_STAGE' BEGIN UPDATE diary_entries SET entry='different' WHERE id=NEW.id; END;",
        "CREATE TRIGGER rewrite_stage AFTER INSERT ON r2_diary_pending_reflections "
        "BEGIN UPDATE r2_diary_pending_reflections SET speech_count=NEW.speech_count+1 WHERE diary_entry_id=NEW.diary_entry_id; END;",
        "CREATE TRIGGER rewrite_stage AFTER INSERT ON r2_diary_pending_reflection_speech "
        "BEGIN UPDATE r2_diary_pending_reflection_speech SET speech_event_id="
        "(SELECT MAX(id) FROM r2_log_events WHERE event_type='speech_transcribed') "
        "WHERE diary_entry_id=NEW.diary_entry_id AND ordinal=NEW.ordinal; END;",
        "CREATE TRIGGER rewrite_stage AFTER INSERT ON r2_diary_pending_mirrors "
        "BEGIN UPDATE r2_diary_pending_mirrors SET start_offset=1 WHERE diary_entry_id=NEW.diary_entry_id; END;"
    };
    for (size_t i = 0; i < sizeof(staging_mutations) / sizeof(staging_mutations[0]); ++i) {
        int64_t rejected = -1;
        assert(sqlite3_exec(connection, staging_mutations[i], NULL, NULL, NULL) == SQLITE_OK);
        assert(r2_diary_stage_reflection("REWRITTEN_STAGE", &speech[0], 1, &rejected) == -1);
        assert(rejected == 0);
        assert(scalar(connection,
            "SELECT COUNT(*) FROM diary_entries WHERE entry IN ('REWRITTEN_STAGE','different')", 0) == 0);
        assert(scalar(connection, "SELECT COUNT(*) FROM r2_diary_pending_reflections", 0) == 0);
        assert(sqlite3_exec(connection, "DROP TRIGGER rewrite_stage;", NULL, NULL, NULL) == SQLITE_OK);
    }

    for (int i = 0; i < 2; ++i) {
        R2AudioTurnEvidence evidence = {.events = &speech[i], .count = 1};
        assert(r2_store_reflection("DUPLICATE_REFLECTION_TEXT", &evidence, NULL, NULL, &reflections[i]) == 0);
        assert(reflections[i] > 0);
        diary_ids[i] = scalar(connection,
            "SELECT diary_entry_id FROM r2_sensory_journal_reflection_links WHERE event_id=?", reflections[i]);
        assert(diary_ids[i] > 0);
        assert(scalar(connection,
            "SELECT to_event_id FROM r2_log_links WHERE from_event_id=? AND relationship='speech_was_transcribed_for_reflection'",
            reflections[i]) == speech[i]);
        assert(r2_sj_link_reflection(speech[i], diary_ids[i]) == -1);
    }
    /* An exact existing link cannot be redirected to another diary row
       with identical text. */
    assert(r2_sj_link_reflection(reflections[0], diary_ids[1]) == -1);

    /* Failure on the second speech edge must roll back completion, the
       diary association and the first edge. The diary itself still exists. */
    assert(sqlite3_exec(connection,
        "CREATE TRIGGER fail_reflection_edge BEFORE INSERT ON r2_log_links "
        "WHEN NEW.relationship='speech_was_transcribed_for_reflection' "
        "AND NEW.to_event_id=(SELECT MAX(id) FROM r2_log_events WHERE event_type='speech_transcribed') "
        "BEGIN SELECT RAISE(FAIL,'reflection evidence fixture'); END;",
        NULL, NULL, NULL) == SQLITE_OK);
    R2AudioTurnEvidence both = {.events = speech, .count = 2};
    int64_t incomplete = -1;
    int64_t review_id = r2_log_archive_context_review("fixture question", "exact original", "review trace");
    assert(review_id > 0);
    const int64_t reviews[] = {0, review_id};
    assert(r2_store_reflection("REFLECTION_WITH_FAILED_EDGE", &both, reviews, NULL, &incomplete) == 0);
    assert(incomplete == 0);
    assert(scalar(connection, "SELECT COUNT(*) FROM diary_entries WHERE entry='REFLECTION_WITH_FAILED_EDGE'", 0) == 1);
    assert(scalar(connection, "SELECT COUNT(*) FROM r2_log_events WHERE event_type='reflection_completed'", 0) == 2);
    assert(scalar(connection, "SELECT COUNT(*) FROM r2_sensory_journal_reflection_links", 0) == 2);
    assert(scalar(connection, "SELECT COUNT(*) FROM r2_log_links WHERE relationship='speech_was_transcribed_for_reflection'", 0) == 2);
    int64_t pending_diary = scalar(connection,
        "SELECT id FROM diary_entries WHERE entry='REFLECTION_WITH_FAILED_EDGE'", 0);
    assert(scalar(connection,
        "SELECT COUNT(*) FROM r2_diary_pending_reflections WHERE diary_entry_id=? AND speech_count=2",
        pending_diary) == 1);
    assert(scalar(connection,
        "SELECT COUNT(*) FROM r2_diary_pending_reflection_speech WHERE diary_entry_id=?", pending_diary) == 2);
    assert(scalar(connection,
        "SELECT archive_id FROM r2_diary_pending_reflection_reviews WHERE diary_entry_id=? AND ordinal=1",
        pending_diary) == review_id);
    assert(scalar(connection, "SELECT COUNT(*) FROM r2_log_reflection_reviews", 0) == 0);
    char *review_report = r2_log_read_context_review(review_id);
    assert(review_report && !strstr(review_report, "Reflection event ID:"));
    free(review_report);
    int64_t no_speech_pending = 0;
    assert(r2_diary_stage_reflection("REFLECTION_PENDING_WITHOUT_AUDIO", NULL, 0, &no_speech_pending) == 0);
    assert(r2_log_replay_reflections() == -1);
    assert(scalar(connection,
        "SELECT COUNT(*) FROM r2_sensory_journal_reflection_links WHERE diary_entry_id=?", no_speech_pending) == 1);
    assert(sqlite3_exec(connection, "DROP TRIGGER fail_reflection_edge;", NULL, NULL, NULL) == SQLITE_OK);

    /* Journal projection can be offline. Completion and its exact diary
       association must commit anyway and be discoverable after backfill. */
    r2_sj_shutdown();
    int64_t offline_reflection = 0;
    assert(r2_store_reflection("DUPLICATE_REFLECTION_TEXT", NULL, NULL, NULL, &offline_reflection) == 0);
    assert(offline_reflection > 0);
    int64_t offline_diary = scalar(connection,
        "SELECT diary_entry_id FROM r2_sensory_journal_reflection_links WHERE event_id=?", offline_reflection);
    assert(offline_diary > 0 && offline_diary != diary_ids[0] && offline_diary != diary_ids[1]);
    assert(scalar(connection, "SELECT COUNT(*) FROM r2_sensory_journal WHERE event_id=?", offline_reflection) == 0);
    assert(diary_ids[0] != diary_ids[1]);
    int64_t absent = -1;
    assert(r2_diary_write_with_id(" \n\t", &absent) == -1 && absent == 0);
    assert(sqlite3_close(connection) == SQLITE_OK);
    r2_sj_shutdown(); r2_log_shutdown(); r2_diary_shutdown();
    assert(r2_diary_init() == 0 && r2_log_init() == 0 && r2_sj_init() == 0);
    assert(sqlite3_open(R2_DIARY_DATABASE, &connection) == SQLITE_OK);
    assert(r2_log_replay_reflections() == 0);
    assert(r2_log_replay_reflections() == 0);
    assert(r2_log_complete_reflection(pending_diary) == 0);
    int64_t recovered = scalar(connection,
        "SELECT event_id FROM r2_sensory_journal_reflection_links WHERE diary_entry_id=?", pending_diary);
    assert(recovered > 0);
    char reflection_label[128];
    snprintf(reflection_label, sizeof(reflection_label), "Reflection event ID: %lld (diary entry #%lld)",
             (long long)recovered, (long long)pending_diary);
    review_report = r2_log_read_context_review(review_id);
    assert(review_report && strstr(review_report, reflection_label) &&
           strstr(review_report, "exact original") && strstr(review_report, "review trace"));
    free(review_report);
    assert(scalar(connection,
        "SELECT archive_id FROM r2_log_reflection_reviews WHERE event_id=? AND ordinal=1",
        recovered) == review_id);
    assert(scalar(connection, "SELECT COUNT(*) FROM r2_diary_pending_reflection_reviews", 0) == 0);
    assert(scalar(connection,
        "SELECT COUNT(*) FROM r2_sensory_journal_reflection_links WHERE diary_entry_id=?", pending_diary) == 1);
    assert(scalar(connection,
        "SELECT COUNT(*) FROM r2_log_links WHERE from_event_id=? AND relationship='speech_was_transcribed_for_reflection'",
        recovered) == 2);
    for (int i = 0; i < 2; ++i) {
        sqlite3_stmt *edge = NULL;
        assert(sqlite3_prepare_v2(connection,
            "SELECT 1 FROM r2_log_links WHERE from_event_id=? AND to_event_id=? "
            "AND relationship='speech_was_transcribed_for_reflection';", -1, &edge, NULL) == SQLITE_OK);
        assert(sqlite3_bind_int64(edge, 1, recovered) == SQLITE_OK);
        assert(sqlite3_bind_int64(edge, 2, speech[i]) == SQLITE_OK);
        assert(sqlite3_step(edge) == SQLITE_ROW);
        sqlite3_finalize(edge);
    }
    assert(scalar(connection, "SELECT COUNT(*) FROM r2_diary_pending_reflections", 0) == 0);
    assert(scalar(connection, "SELECT COUNT(*) FROM r2_diary_pending_reflection_speech", 0) == 0);
    assert(scalar(connection, "SELECT COUNT(*) FROM r2_sensory_journal WHERE event_id=?", recovered) == 1);
    assert(scalar(connection, "SELECT COUNT(*) FROM r2_sensory_journal WHERE event_id=?", offline_reflection) == 1);
    assert(scalar(connection,
        "SELECT diary_entry_id FROM r2_sensory_journal_reflection_links WHERE event_id=?", offline_reflection) == offline_diary);
    for (int i = 0; i < 2; ++i) {
        assert(scalar(connection,
            "SELECT diary_entry_id FROM r2_sensory_journal_reflection_links WHERE event_id=?", reflections[i]) == diary_ids[i]);
        assert(scalar(connection,
            "SELECT to_event_id FROM r2_log_links WHERE from_event_id=? AND relationship='speech_was_transcribed_for_reflection'",
            reflections[i]) == speech[i]);
        char needle[80]; snprintf(needle, sizeof(needle), "Diary link: %lld", (long long)diary_ids[i]);
        char *result = r2_sj_search("DUPLICATE_REFLECTION_TEXT", 10);
        assert(result && strstr(result, needle)); free(result);
    }
    /* Publication must preserve the staged diary/review identity and remove
       the pending receipt, not merely report the expected change count. */
    int64_t another_review = r2_log_archive_context_review("another question", "another source", "another review");
    assert(another_review > review_id);
    const int64_t exact_reviews[] = {0, review_id};
    int64_t receipt_diary = 0;
    assert(r2_diary_stage_reflection_with_tool("EXACT_COMPLETION_RECEIPT", &speech[0], 1,
                                               exact_reviews, "exact tool evidence", &receipt_diary) == 0);
    assert(receipt_diary > 0);
    const char *publication_mutations[] = {
        "CREATE TRIGGER rewrite_completion AFTER INSERT ON r2_sensory_journal_reflection_links "
        "BEGIN UPDATE r2_sensory_journal_reflection_links SET diary_entry_id="
        "(SELECT MIN(id) FROM diary_entries) WHERE event_id=NEW.event_id; END;",
        "CREATE TRIGGER rewrite_completion AFTER INSERT ON r2_log_reflection_reviews "
        "BEGIN UPDATE r2_log_reflection_reviews SET archive_id="
        "(SELECT MAX(id) FROM r2_log_context_reviews) WHERE event_id=NEW.event_id AND ordinal=NEW.ordinal; END;",
        "CREATE TRIGGER rewrite_completion AFTER DELETE ON r2_diary_pending_reflections "
        "BEGIN INSERT INTO r2_diary_pending_reflections VALUES(OLD.diary_entry_id,OLD.speech_count); END;",
        "CREATE TRIGGER rewrite_completion AFTER DELETE ON r2_diary_pending_reflection_speech "
        "BEGIN DELETE FROM r2_log_links WHERE relationship='speech_was_transcribed_for_reflection' "
        "AND to_event_id=OLD.speech_event_id AND from_event_id=(SELECT MAX(id) FROM r2_log_events); END;",
        "CREATE TRIGGER rewrite_completion AFTER DELETE ON r2_diary_pending_reflection_reviews "
        "BEGIN UPDATE r2_log_reflection_reviews SET archive_id=(SELECT MAX(id) FROM r2_log_context_reviews) "
        "WHERE event_id=(SELECT MAX(id) FROM r2_log_events) AND ordinal=OLD.ordinal; END;"
    };
    for (size_t i = 0; i < sizeof(publication_mutations) / sizeof(publication_mutations[0]); ++i) {
        assert(sqlite3_exec(connection, publication_mutations[i], NULL, NULL, NULL) == SQLITE_OK);
        assert(r2_log_complete_reflection(receipt_diary) == -1);
        assert(scalar(connection, "SELECT COUNT(*) FROM r2_diary_pending_reflections WHERE diary_entry_id=?", receipt_diary) == 1);
        assert(scalar(connection, "SELECT COUNT(*) FROM r2_diary_pending_reflection_speech WHERE diary_entry_id=?", receipt_diary) == 1);
        assert(scalar(connection, "SELECT archive_id FROM r2_diary_pending_reflection_reviews WHERE diary_entry_id=?", receipt_diary) == review_id);
        assert(scalar(connection, "SELECT COUNT(*) FROM r2_sensory_journal_reflection_links WHERE diary_entry_id=?", receipt_diary) == 0);
        assert(scalar(connection, "SELECT COUNT(*) FROM r2_log_events WHERE event_type='reflection_completed' AND details='EXACT_COMPLETION_RECEIPT'", 0) == 0);
        assert(sqlite3_exec(connection, "DROP TRIGGER rewrite_completion;", NULL, NULL, NULL) == SQLITE_OK);
    }
    int64_t completed_receipt = r2_log_complete_reflection(receipt_diary);
    assert(completed_receipt > 0);
    char completed_label[128];
    snprintf(completed_label, sizeof(completed_label), "Reflection event ID: %lld (diary entry #%lld)",
             (long long)completed_receipt, (long long)receipt_diary);
    review_report = r2_log_read_context_review(review_id);
    assert(review_report && strstr(review_report, reflection_label) && strstr(review_report, completed_label));
    free(review_report);
    assert(r2_log_complete_reflection(receipt_diary) == 0);
    assert(scalar(connection, "SELECT diary_entry_id FROM r2_sensory_journal_reflection_links WHERE event_id=?", completed_receipt) == receipt_diary);
    assert(scalar(connection, "SELECT archive_id FROM r2_log_reflection_reviews WHERE event_id=? AND ordinal=1", completed_receipt) == review_id);
    assert(scalar(connection, "SELECT COUNT(*) FROM r2_log_pending_learning WHERE event_id=? AND tool_result='exact tool evidence'", completed_receipt) == 1);
    assert(scalar(connection, "SELECT COUNT(*) FROM r2_diary_pending_reflections WHERE diary_entry_id=?", receipt_diary) == 0);
    assert(sqlite3_close(connection) == SQLITE_OK);
    r2_sj_shutdown(); r2_log_shutdown(); r2_diary_shutdown();
    puts("Structured recall preserves blank lines/quoted IDs; complete inference units and exact speech/reflection/diary links survive restart.");
    return 0;
}
