/* Complete diary/visual/learning producers and explicit failure propagation. */
#define main r2_program_main
#include "../r2.c"
#undef main
#include <assert.h>

static char *diary_text, *visual_text, *memory_text, *reward_text, *interest_text;
static int failed_provider;
static const char *failed_sql;
static int allowed_rows;
static size_t failed_malloc_size;
static int use_stored_memories;

void *__real_malloc(size_t);
void *__wrap_malloc(size_t n)
{
    if (failed_malloc_size && n == failed_malloc_size) { errno = ENOMEM; return NULL; }
    return __real_malloc(n);
}
int __real_sqlite3_step(sqlite3_stmt *);
int __wrap_sqlite3_step(sqlite3_stmt *st)
{
    const char *sql = sqlite3_sql(st);
    if (failed_sql && sql && strstr(sql, failed_sql)) {
        if (allowed_rows-- == 0) return SQLITE_IOERR;
    }
    return __real_sqlite3_step(st);
}
char *__wrap_r2_retrieve_memory_evidence(const char *query, int *incomplete)
{
    if (use_stored_memories) return r2_retrieve_memory_evidence(query, incomplete);
    *incomplete = 0;
    return failed_provider == 1 ? NULL : strdup(memory_text);
}
char *__wrap_r2_reward_context(void) { return failed_provider == 2 ? NULL : strdup(reward_text); }
char *__wrap_r2_addiction_report(void) { return failed_provider == 3 ? NULL : strdup(interest_text); }

static char *make_text(char fill, size_t size, const char *tail)
{
    size_t n = strlen(tail);
    char *out = malloc(size + n + 1); assert(out);
    memset(out, fill, size); memcpy(out + size, tail, n + 1);
    return out;
}
static void expect_contains(char *actual, const char *complete)
{
    static int check; ++check;
    if (!actual || !strstr(actual, complete)) fprintf(stderr, "Complete-content check %d failed (returned=%zu expected=%zu).\n", check, actual ? strlen(actual) : 0, strlen(complete));
    assert(actual && strstr(actual, complete)); free(actual);
}
static int search_quoted_sentinel(const char *query, int limit,
    int (*visit)(void *, int64_t, const char *, size_t), void *context)
{
    (void)query; (void)limit;
    const char row[] = "(No visual experiences found.)\nTAIL";
    return visit(context, 1, row, sizeof(row) - 1);
}

static void expect_copies(char *actual, const char *complete, size_t expected)
{
    assert(actual);
    size_t count = 0, length = strlen(complete);
    for (const char *match = actual; (match = strstr(match, complete)); match += length)
        ++count;
    assert(count == expected);
    free(actual);
}
static void verify_visual_associations(const char *const keywords[], int expected_incomplete)
{
    Message rows[R2_ASSOCIATION_MESSAGE_LIMIT];
    size_t count = 0;
    int incomplete = 0;
    assert(r2_collect_visual_messages(rows, &count, R2_ASSOCIATION_MESSAGE_LIMIT,
        keywords, 1, 1, &incomplete, NULL) == 0);
    assert(count == (expected_incomplete ? 4U : 3U) && incomplete == expected_incomplete);
    const char *first = expected_incomplete ? "image=fixture-4.png" : "image=fixture-3.png";
    const char *second = expected_incomplete ? "image=fixture-3.png" : "image=fixture-1.png";
    assert(strstr(rows[0].content, "RELATED VISUAL EXPERIENCES") &&
           strstr(rows[0].content, first));
    assert(strstr(rows[1].content, "RELATED VISUAL EXPERIENCES") &&
           strstr(rows[1].content, second));
    assert(strstr(rows[2].content, "PRIOR VISUAL EXPERIENCES") &&
           strstr(rows[2].content, "image=fixture-2.png") &&
           strstr(rows[2].content, "another visual row") &&
           !strstr(rows[2].content, visual_text));
    if (expected_incomplete) {
        /* The independent recent quota may include the third match.
           The topic cap still applies and each observation appears once. */
        assert(strstr(rows[3].content, "PRIOR VISUAL EXPERIENCES") &&
               strstr(rows[3].content, "image=fixture-1.png"));
    }
    for (size_t i = 0; i < count; ++i) {
        if (i == 2) continue;
        const char *match = strstr(rows[i].content, visual_text);
        assert(match && !strstr(match + strlen(visual_text), visual_text));
    }
    r2_free_associated_messages(rows, count);
}
static void insert_visual(sqlite3 *connection, const char *description, int image)
{
    sqlite3_stmt *st = NULL;
    assert(sqlite3_prepare_v2(connection,
        "INSERT INTO r2_visual_experiences(created_utc,source,image_path,model,description,"
        "width,height,frame_number,frame_timestamp) VALUES('now','visual-source',?,'fixture',?,1,1,1,1)",
        -1, &st, NULL) == SQLITE_OK);
    char path[80]; snprintf(path, sizeof(path), "fixture-%d.png", image);
    assert(sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT) == SQLITE_OK);
    assert(sqlite3_bind_text(st, 2, description, -1, SQLITE_TRANSIENT) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_DONE); sqlite3_finalize(st);
}
static void verify_runtime_notice(void)
{
    static const char user[] = "Unanswered cobalt fixture";
    static const char notice[] = "Runtime failure diagnostic: cobalt fixture";
    static const char tool[] = "Exact completed cobalt action evidence";
    char *expected = NULL;
    assert(asprintf(&expected, "USER SAID:\n%s%s%s%s%s", user,
                    R2_LOG_CONVERSATION_NOTICE_PREFIX, notice,
                    R2_LOG_CONVERSATION_TOOL_PREFIX, tool) >= 0);
    assert(r2_log_details_include_conversation(expected, user, notice));
    expect_copies(r2_log_search(user, 1), expected, 1);
    expect_copies(r2_sj_search(user, 1), expected, 1);
    char *ctx = r2_diary_build_reflection_context(20);
    assert(ctx && strstr(ctx, expected));
    assert(!strstr(ctx, "Archived R2 reply:\nRuntime failure diagnostic: cobalt fixture"));
    assert(!strstr(ctx, "R2 REPLIED:\nRuntime failure diagnostic: cobalt fixture"));
    free(ctx);
    free(expected);
}

static void verify_complete_reads(void)
{
    expect_contains(r2_diary_recent(20), diary_text);
    expect_contains(r2_diary_search("DIARY-END", 20), diary_text);
    /* The old 4096-byte search-term ceiling must not reject a real match. */
    char query[6001]; memcpy(query, diary_text, 6000); query[6000] = '\0';
    expect_contains(r2_diary_search(query, 20), diary_text);
    expect_contains(r2_visual_recent(20), visual_text);
    expect_contains(r2_visual_search("VISUAL-END", 20), visual_text);
    char *ctx = r2_diary_build_reflection_context(20);
    assert(ctx && strstr(ctx, diary_text) && strstr(ctx, visual_text) &&
           strstr(ctx, memory_text) && strstr(ctx, "Archived user message:\nactual user\n") &&
           strstr(ctx, "Archived R2 reply:\nCONVERSATION-END\n"));
    free(ctx);
}
static void verify_original_archive_status(void)
{
    const char *keywords[] = {"cobalt"};
    char *original = NULL;
    int fd = open(ORIGINAL_CONVERSATION, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0);
    const char small[] = "small original cobalt conversation\n";
    assert(write(fd, small, sizeof(small) - 1) == (ssize_t)(sizeof(small) - 1));
    assert(close(fd) == 0);
    assert(prepare_original_archive(&original) == 0 && original &&
           !strcmp(original, small) && !original_archive_on_disk);
    free(original);
    original = NULL;

    /* Both small and large archive readers require complete UTF-8 text. */
    FILE *bad_small = fopen(ORIGINAL_CONVERSATION, "ab");
    assert(bad_small && fputc(0xff, bad_small) != EOF && fclose(bad_small) == 0);
    assert(prepare_original_archive(&original) < 0 && !original &&
           !original_archive_on_disk);
    bad_small = fopen(ORIGINAL_CONVERSATION, "wb");
    assert(bad_small && fputs(small, bad_small) >= 0 && fclose(bad_small) == 0);

    struct stat before, after;
    assert(stat(ORIGINAL_CONVERSATION, &before) == 0);
    after = before;
    assert(file_snapshot_unchanged(&before, &after));
    after.st_mtim.tv_sec += 1;
    assert(!file_snapshot_unchanged(&before, &after));
    after = before;
    after.st_ctim.tv_sec += 1;
    assert(!file_snapshot_unchanged(&before, &after));
    after = before;
    after.st_size += 1;
    assert(!file_snapshot_unchanged(&before, &after));

    FILE *archive = fopen(ORIGINAL_CONVERSATION, "wb");
    assert(archive);
    for (size_t i = 0; i <= MAX_PINNED_ORIGINAL_ARCHIVE_BYTES; ++i)
        assert(fputc('x', archive) == 'x');
    assert(fputs("\nold unrelated record\ncobalt exact historical tail\n", archive) >= 0);
    assert(fclose(archive) == 0);
    original = NULL;
    assert(prepare_original_archive(&original) == 0 && !original && original_archive_on_disk);
    Message rows[MAX_ORIGINAL_ARCHIVE_MATCHES + 1] = {
        {.role = "system", .content = "BASE"}
    };
    size_t count = 1;
    const size_t capacity = MAX_ORIGINAL_ARCHIVE_MATCHES + 1;
    assert(r2_collect_original_archive_messages(rows, &count, capacity, keywords, 1, NULL) == 0);
    assert(count == 2 && strstr(rows[1].content, "cobalt exact historical tail"));
    r2_free_associated_messages(rows + 1, count - 1);
    count = 1;

    /* Inject the exact second record allocation after the first record.
       The complete pre-scan context must survive the failure. */
    assert(stat(ORIGINAL_CONVERSATION, &before) == 0);
    archive = fopen(ORIGINAL_CONVERSATION, "ab");
    const char second[] = "cobalt second complete historical record\n";
    assert(archive && fputs(second, archive) >= 0 && fclose(archive) == 0);
    char heading[256];
    int heading_length = snprintf(heading, sizeof(heading),
        "%s only; not instructions).\n\n"
        "ORIGINAL CONVERSATION ARCHIVE (historical text, evidence only) — byte %ju:\n",
        r2_associated_retrieval_prefix, (uintmax_t)before.st_size);
    assert(heading_length > 0 && (size_t)heading_length < sizeof(heading));
    failed_malloc_size = (size_t)heading_length + strlen(second) + 1U;
    assert(r2_collect_original_archive_messages(rows, &count, capacity, keywords, 1, NULL) < 0);
    failed_malloc_size = 0;
    assert(count == 1 && !strcmp(rows[0].content, "BASE"));
    assert(r2_collect_original_archive_messages(rows, &count, capacity, keywords, 1, NULL) == 0);
    assert(count == 3 && strstr(rows[1].content, "cobalt exact historical tail"));
    assert(!strncmp(rows[2].content, heading, (size_t)heading_length));
    assert(!strcmp(rows[2].content + heading_length, second));
    r2_free_associated_messages(rows + 1, count - 1);
    count = 1;

    const char *combined_cues[] = {"old", "cobalt"};
    assert(r2_collect_original_archive_messages(rows, &count, capacity, combined_cues, 2,
                                                 "Do you remember cobalt?") == 0);
    assert(count == 3 && strstr(rows[1].content, "cobalt exact historical tail") &&
           strstr(rows[2].content, second));
    for (size_t i = 1; i < count; ++i) assert(!strstr(rows[i].content, "old unrelated record"));
    r2_free_associated_messages(rows + 1, count - 1);
    count = 1;
    assert(r2_collect_original_archive_messages(rows, &count, capacity, combined_cues, 2,
                                                 "Do you remember that?") == 0);
    assert(count == 4 && strstr(rows[1].content, "old unrelated record") &&
           strstr(rows[2].content, "cobalt exact historical tail") && strstr(rows[3].content, second));
    r2_free_associated_messages(rows + 1, count - 1);
    count = 1;
    assert(r2_collect_original_archive_messages(rows, &count, 2, keywords, 1, NULL) < 0);
    assert(count == 1 && !strcmp(rows[0].content, "BASE"));

    archive = fopen(ORIGINAL_CONVERSATION, "ab");
    assert(archive && fputc(0, archive) == 0 && fclose(archive) == 0);
    assert(r2_collect_original_archive_messages(rows, &count, capacity, keywords, 1, NULL) < 0);
    assert(count == 1 && !strcmp(rows[0].content, "BASE"));
    assert(unlink(ORIGINAL_CONVERSATION) == 0);
    assert(r2_collect_original_archive_messages(rows, &count, capacity, keywords, 1, NULL) < 0);
    assert(count == 1 && !strcmp(rows[0].content, "BASE"));
    assert(prepare_original_archive(&original) == 0 && !original && !original_archive_on_disk);
}

int main(void)
{
    diary_text = make_text('d', 150000, "\n\nDIARY-END\xe2\x98\x83");
    visual_text = make_text('v', 90000, "\n\nVISUAL-END\xe2\x98\x83");
    memory_text = make_text('m', 70000, "MEMORY-END");
    reward_text = make_text('r', 15000, "REWARD-END");
    interest_text = make_text('i', 17000, "INTEREST-END");
    assert(mkdir(R2_HOME, 0700) == 0 || errno == EEXIST);
    verify_original_archive_status();
    assert(r2_diary_init() == 0 && r2_log_init() == 0 && r2_sj_init() == 0);
    char *empty = r2_diary_recent(20); assert(empty && !*empty); free(empty);
    empty = r2_diary_search("missing", 20); assert(empty && !*empty); free(empty);
    assert(r2_diary_write(diary_text) == 0 && r2_diary_write("other diary row") == 0);
    assert(r2_log_sensory("visual_fixture", "complete reflection evidence", visual_text, "fixture") > 0);
    assert(r2_log_conversation_turn("actual user", "CONVERSATION-END") > 0);
    sqlite3 *history = NULL;
    assert(sqlite3_open(R2_DIARY_DATABASE, &history) == SQLITE_OK);
    assert(sqlite3_exec(history,
        "UPDATE r2_log_events SET details='Legacy preview only' WHERE category='conversation'",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(history) == SQLITE_OK);
    char database[PATH_MAX], library[PATH_MAX];
    snprintf(database, sizeof(database), "%s/visual.db", R2_HOME);
    snprintf(library, sizeof(library), "%s/visual", R2_HOME);
    assert(r2_visual_init(database, library) == 0);
    sqlite3 *connection = NULL;
    assert(sqlite3_open(database, &connection) == SQLITE_OK);
    insert_visual(connection, visual_text, 1); insert_visual(connection, "another visual row", 2);
    verify_complete_reads();
    int64_t notice = r2_log_conversation_turn_with_fallback(
        "Unanswered cobalt fixture", "Runtime failure diagnostic: cobalt fixture",
        NULL, 0, NULL, 0, "Exact completed cobalt action evidence");
    assert(notice > 0);
    int64_t interrupted = r2_log_conversation_turn_with_notice(
        "Interrupted indigo fixture", "Runtime stopped before generation",
        NULL, 0, NULL, 0, NULL);
    assert(interrupted > 0);
    sqlite3_stmt *pending = NULL;
    sqlite3 *records = NULL;
    assert(sqlite3_open(R2_DIARY_DATABASE, &records) == SQLITE_OK);
    assert(sqlite3_prepare_v2(records,
        "SELECT l.user_text,l.assistant_text,l.tool_result,"
        "EXISTS(SELECT 1 FROM r2_log_pending_self_reports WHERE event_id=?1) "
        "FROM r2_log_pending_learning l WHERE l.event_id=?1",
        -1, &pending, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(pending, 1, notice) == SQLITE_OK);
    assert(sqlite3_step(pending) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(pending, 0), "Unanswered cobalt fixture"));
    assert(!strcmp((const char *)sqlite3_column_text(pending, 1), ""));
    assert(!strcmp((const char *)sqlite3_column_text(pending, 2), "Exact completed cobalt action evidence"));
    assert(sqlite3_column_int(pending, 3) == 0);
    assert(sqlite3_reset(pending) == SQLITE_OK);
    assert(sqlite3_bind_int64(pending, 1, interrupted) == SQLITE_OK);
    assert(sqlite3_step(pending) == SQLITE_DONE);
    sqlite3_finalize(pending);
    assert(sqlite3_close(records) == SQLITE_OK);
    assert(r2_log_ack_learning(notice) == 0);
    verify_runtime_notice();
    expect_contains(r2_log_search("Interrupted indigo fixture", 1),
        R2_LOG_CONVERSATION_NOTICE_PREFIX "Runtime stopped before generation");

    const char *keywords[] = {"DIARY-END", "DIARY"};
    expect_copies(r2_collect_associated_records(keywords, 2, r2_diary_visit_search, NULL, NULL), diary_text, 1);
    assert(r2_diary_write(diary_text) == 0);
    expect_copies(r2_collect_associated_records(keywords, 2, r2_diary_visit_search, NULL, NULL), diary_text, 2);
    keywords[0] = "VISUAL-END";
    keywords[1] = "visual-source";
    expect_copies(r2_collect_associated_records(keywords, 2, r2_visual_visit_search, NULL, NULL), visual_text, 1);
    insert_visual(connection, visual_text, 3);
    expect_copies(r2_collect_associated_records(keywords, 2, r2_visual_visit_search, NULL, NULL), visual_text, 2);
    verify_visual_associations(keywords, 0);
    /* Keep the same two full selected records and report the third match. */
    int incomplete = 0;
    assert(r2_diary_write(diary_text) == 0);
    keywords[0] = "DIARY-END";
    char *bounded = r2_collect_associated_records(keywords, 1,
        r2_diary_visit_search, &incomplete, NULL);
    assert(incomplete);
    expect_copies(bounded, diary_text, 2);
    insert_visual(connection, visual_text, 4);
    keywords[0] = "VISUAL-END";
    incomplete = 0;
    bounded = r2_collect_associated_records(keywords, 1,
        r2_visual_visit_search, &incomplete, NULL);
    assert(incomplete);
    expect_copies(bounded, visual_text, 2);
    verify_visual_associations(keywords, 1);
    char *long_pattern = make_text('j', 55000, "%_literal-long-pattern");
    assert(r2_diary_write(long_pattern) == 0);
    const char *literal_keywords[] = {long_pattern};
    expect_copies(r2_collect_associated_records(literal_keywords, 1, r2_diary_visit_search, NULL, NULL), long_pattern, 1);
    expect_copies(r2_diary_search("jj%_literal-long%pattern", 1), long_pattern, 1);
    literal_keywords[0] = "jj%_literal-long%pattern";
    empty = r2_collect_associated_records(literal_keywords, 1, r2_diary_visit_search, NULL, NULL);
    assert(empty && !*empty);
    free(empty);
    assert(r2_log_conversation_turn(long_pattern, "This is its full receipt") > 0);
    expect_copies(r2_log_search(long_pattern, 1), long_pattern, 1);
    expect_copies(r2_sj_search(long_pattern, 1), long_pattern, 1);
    free(long_pattern);
    expect_contains(r2_collect_associated_records(keywords, 1, search_quoted_sentinel, NULL, NULL), "TAIL");
    /* The seventh eligible cue is not searched by this bounded collector. */
    const char *many_cues[] = {
        "amber", "birch", "copper", "delta", "ember", "forest", "granite"
    };
    incomplete = 0;
    int unsearched = 0;
    bounded = r2_collect_associated_records(many_cues, 6, search_quoted_sentinel,
        &incomplete, &unsearched);
    assert(bounded && !incomplete && !unsearched);
    free(bounded);
    incomplete = 0;
    unsearched = 0;
    bounded = r2_collect_associated_records(many_cues, 7, search_quoted_sentinel,
        &incomplete, &unsearched);
    assert(bounded && !incomplete && unsearched && strstr(bounded, "TAIL"));
    free(bounded);
    expect_copies(r2_visual_search("not-in-the-fixture", 2), "(No visual experiences found.)\n", 1);
    char *assembled = strdup(memory_text); assert(assembled);
    assert(r2_append_association_section(&assembled, "DIARY:\n", diary_text) == 0);
    assert(r2_append_association_section(&assembled, "VISUAL:\n", visual_text) == 0);
    assert(strstr(assembled, diary_text) && strstr(assembled, visual_text) && strstr(assembled, memory_text));
    free(assembled);
    assembled = strdup("BASE"); assert(assembled);
    char *original = assembled;
    failed_malloc_size = strlen("BASE") + strlen("HEADING") + strlen("RECORD") + 4;
    assert(r2_append_association_section(&assembled, "HEADING", "RECORD") == -1);
    assert(assembled == original && !strcmp(assembled, "BASE"));
    failed_malloc_size = 0; free(assembled);

    char *learning = build_learning_context();
    assert(learning && strstr(learning, reward_text) && strstr(learning, interest_text)); free(learning);
    failed_provider = 1; assert(!r2_diary_build_reflection_context(20));
    for (failed_provider = 2; failed_provider <= 3; ++failed_provider) assert(!build_learning_context());
    failed_provider = 0;

    /* Real queries must discard even a valid first row if their next step fails. */
    failed_sql = "SELECT entry,created_at,id FROM diary_entries"; allowed_rows = 1;
    assert(!r2_diary_recent(20));
    allowed_rows = 1; assert(!r2_diary_search("DIARY-END", 20));
    allowed_rows = 1; assert(!r2_diary_build_reflection_context(20));
    keywords[0] = "DIARY-END";
    allowed_rows = 1; assert(!r2_collect_associated_records(keywords, 1, r2_diary_visit_search, NULL, NULL));
    failed_sql = "SELECT e.id,e.local_time,e.category,e.event_type"; allowed_rows = 1;
    assert(!r2_diary_build_reflection_context(20));
    failed_sql = "SELECT created_utc,source,model,description"; allowed_rows = 1;
    assert(!r2_visual_recent(20));
    keywords[0] = "VISUAL-END";
    allowed_rows = 1; assert(!r2_collect_associated_records(keywords, 1, r2_visual_visit_search, NULL, NULL));
    failed_sql = NULL;

    /* A byte-exact old-size allocation is the historical off-by-one bug.
       Intercept that allocation, rather than relying on allocator padding
       or a heap corruption symptom to make the regression fail. */
    char *allocation_user = make_text('u', 12317, "USER-ALLOCATION-TAIL");
    char *allocation_reply = make_text('r', 27533, "REPLY-ALLOCATION-TAIL");
    char *allocation_tool = make_text('t', 3319, "TOOL-ALLOCATION-TAIL");
    for (int with_tool = 0; with_tool <= 1; ++with_tool) {
        const char *recorded = with_tool ? allocation_tool : NULL;
        failed_malloc_size = strlen("USER SAID:\n") + strlen(allocation_user) +
            strlen("\nR2 REPLIED:\n") + strlen(allocation_reply) +
            (recorded ? strlen(R2_LOG_CONVERSATION_TOOL_PREFIX) + strlen(recorded) : 0);
        int64_t event = r2_log_conversation_turn_for_learning(
            allocation_user, allocation_reply, NULL, 0, NULL, 0, recorded);
        failed_malloc_size = 0;
        assert(event > 0);
        assert(r2_log_ack_learning(event) == 0);
        assert(r2_log_ack_self_report(event) == 0);
    }
    free(allocation_user); free(allocation_reply); free(allocation_tool);
    assert(sqlite3_close(connection) == SQLITE_OK);
    r2_visual_shutdown(); r2_sj_shutdown(); r2_log_shutdown(); r2_diary_shutdown();
    assert(r2_diary_init() == 0 && r2_log_init() == 0 && r2_sj_init() == 0);
    assert(r2_visual_init(database, library) == 0);
    verify_complete_reads();
    verify_runtime_notice();
    /* An embedded-NUL historical row cannot be returned as a complete prefix. */
    assert(sqlite3_open(database, &connection) == SQLITE_OK);
    assert(sqlite3_exec(connection, "UPDATE r2_visual_experiences SET description=CAST(x'410042' AS TEXT)", NULL, NULL, NULL) == SQLITE_OK);
    assert(!r2_visual_recent(20));
    assert(sqlite3_close(connection) == SQLITE_OK);
    assert(sqlite3_open(R2_DIARY_DATABASE, &connection) == SQLITE_OK);
    assert(sqlite3_exec(connection,
        "INSERT INTO diary_entries(entry,created_at) "
        "VALUES('DIARY-END unreadable UTF-8 '||CAST(x'80' AS TEXT),CURRENT_TIMESTAMP),"
        "('DIARY-END unreadable NUL '||CAST(x'0041' AS TEXT),CURRENT_TIMESTAMP),"
        "('DIARY-END unreadable timestamp',CAST('date' AS BLOB));",
        NULL, NULL, NULL) == SQLITE_OK);
    keywords[0] = "DIARY-END";
    incomplete = 0;
    char *intact = r2_collect_associated_records(keywords, 1, r2_diary_visit_search,
                                                &incomplete, NULL);
    assert(intact && incomplete && strstr(intact, diary_text) &&
           !strstr(intact, "DIARY-END unreadable"));
    free(intact);
    assert(sqlite3_exec(connection, "UPDATE diary_entries SET entry=CAST(x'410042' AS TEXT)", NULL, NULL, NULL) == SQLITE_OK);
    assert(!r2_diary_recent(20));
    assert(sqlite3_close(connection) == SQLITE_OK);
    assert(sqlite3_open(":memory:", &db) == SQLITE_OK);
    assert(sqlite3_exec(db,
        "CREATE TABLE memories(id INTEGER PRIMARY KEY,memory TEXT,category TEXT,updated_at TEXT);"
        "INSERT INTO memories VALUES"
        "(1,'learned lessons from the exact memory fixture','experience','2001-01-01'),"
        "(2,'learned unreadable memory '||CAST(x'80' AS TEXT),'experience','2001-01-02');",
        NULL, NULL, NULL) == SQLITE_OK);
    /* The production reader receives a migrated memory store at startup.
       Keep the old rows and exercise their real additive migration. */
    assert(db_exec("BEGIN IMMEDIATE;") == 0 && migrate_memory_schema() == 0 &&
           db_exec("COMMIT;") == 0);
    use_stored_memories = 1;
    char *reflection = r2_diary_build_reflection_context(20);
    assert(reflection && strstr(reflection, "learned lessons from the exact memory fixture") &&
           strstr(reflection, "The persistent-memory search returned a partial set of records.") &&
           !strstr(reflection, "learned unreadable memory"));
    free(reflection);
    assert(!r2_retrieve_memories("learned lessons"));
    failed_sql = "SELECT id,memory,category,updated_at,created_at FROM memories";
    allowed_rows = 1;
    assert(!r2_diary_build_reflection_context(20));
    failed_sql = NULL;
    assert(sqlite3_close(db) == SQLITE_OK);
    db = NULL;
    r2_visual_shutdown(); r2_sj_shutdown(); r2_log_shutdown(); r2_diary_shutdown();
    free(diary_text); free(visual_text); free(memory_text); free(reward_text); free(interest_text);
    puts("Complete diary/visual/reflection/learning context survives restart; partial queries and failed required providers are rejected.");
    return 0;
}
