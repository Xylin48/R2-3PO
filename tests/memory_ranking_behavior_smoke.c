#define _GNU_SOURCE
#define main r2_program_main
#include "../r2.c"
#undef main

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef R2_ROOT
#error R2_ROOT must be set to an isolated test directory
#endif

static pthread_mutex_t scan_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t scan_cond = PTHREAD_COND_INITIALIZER;
static int scan_paused, scan_released, scan_finished;
static _Thread_local int pause_memory_scan;

int __real_sqlite3_step(sqlite3_stmt *);
int __wrap_sqlite3_step(sqlite3_stmt *statement)
{
    int rc = __real_sqlite3_step(statement);
    const char *sql = sqlite3_sql(statement);
    if (pause_memory_scan && rc == SQLITE_ROW && sql &&
        !strcmp(sql, "SELECT id,memory,category,updated_at,created_at FROM memories")) {
        pause_memory_scan = 0;
        pthread_mutex_lock(&scan_lock);
        scan_paused = 1;
        pthread_cond_signal(&scan_cond);
        while (!scan_released)
            pthread_cond_wait(&scan_cond, &scan_lock);
        pthread_mutex_unlock(&scan_lock);
    }
    return rc;
}

static void *scan_while_memory_is_saved(void *unused)
{
    (void)unused;
    pause_memory_scan = 1;
    char *result = get_relevant_memories("cobalt", 10, SIZE_MAX, NULL, 0);
    pthread_mutex_lock(&scan_lock);
    scan_finished = 1;
    pthread_cond_signal(&scan_cond);
    pthread_mutex_unlock(&scan_lock);
    return result;
}

static void check_recent_memory_admission(void)
{
    assert(db == NULL && sqlite3_open(":memory:", &db) == SQLITE_OK);
    assert(db_exec("CREATE TABLE memories(id INTEGER PRIMARY KEY,memory TEXT,category TEXT,"
                   "updated_at TEXT,created_at TEXT);"
                   "INSERT INTO memories VALUES"
                   "(1,'older','fact','2000',''),"
                   "(2,'small two','fact','2001',''),"
                   "(3,'small one','fact','2002',''),"
                   "(4,printf('%01000d',0),'fact','2003',''),"
                   "(5,printf('%01000d',0),'fact','2004','');") == 0);
    int partial = 0;
    char *result = get_relevant_memories("", 2, 34, &partial, 0);
    assert(result && !strcmp(result, "[fact] small one\n[fact] small two\n") &&
           partial == R2_MEMORY_BOUNDED);
    free(result);
    result = get_relevant_memories("", 2, 17, &partial, 0);
    assert(result && !strcmp(result, "[fact] small one\n") && partial == R2_MEMORY_BOUNDED);
    free(result);
    result = get_relevant_memories("", 2, 0, &partial, 0);
    assert(result && !*result && partial == R2_MEMORY_BOUNDED);
    free(result);
    /* The strict, SQL-limited window remains the original two newest rows. */
    result = get_relevant_memories("", 2, 34, NULL, 0);
    assert(result && !*result);
    free(result);
    assert(db_exec("DELETE FROM memories WHERE id>=4;"
                   "INSERT INTO memories VALUES"
                   "(6,'invalid'||char(0)||'tail','fact','2005','');") == 0);
    result = get_relevant_memories("", 2, 34, &partial, 0);
    assert(result && !strcmp(result, "[fact] small one\n[fact] small two\n") &&
           partial == (R2_MEMORY_BOUNDED | R2_MEMORY_INVALID_ROW));
    free(result);
    assert(db_exec("DELETE FROM memories WHERE id NOT IN (2,3);") == 0);
    result = get_relevant_memories("", 2, 34, &partial, 0);
    assert(result && !strcmp(result, "[fact] small one\n[fact] small two\n") && !partial);
    free(result);
    assert(sqlite3_close(db) == SQLITE_OK);
    db = NULL;
}

static void check_scan_releases_the_writer(void)
{
    assert(save_memory("cobalt memory before the scan", "fixture") == 0);
    pthread_t scan;
    assert(pthread_create(&scan, NULL, scan_while_memory_is_saved, NULL) == 0);
    pthread_mutex_lock(&scan_lock);
    while (!scan_paused && !scan_finished)
        pthread_cond_wait(&scan_cond, &scan_lock);
    assert(scan_paused);
    pthread_mutex_unlock(&scan_lock);

    int lock_status = pthread_mutex_trylock(&db_lock);
    int saved = -1;
    char *fresh = NULL;
    if (lock_status == 0) {
        pthread_mutex_unlock(&db_lock);
        saved = save_memory("cobalt memory saved during the scan", "fixture");
        if (saved == 0)
            fresh = get_relevant_memories("cobalt", 10, SIZE_MAX, NULL, 0);
    }

    pthread_mutex_lock(&scan_lock);
    scan_released = 1;
    pthread_cond_signal(&scan_cond);
    pthread_mutex_unlock(&scan_lock);
    void *snapshot = NULL;
    assert(pthread_join(scan, &snapshot) == 0);
    assert(lock_status == 0 && saved == 0);
    assert(snapshot && strstr(snapshot, "cobalt memory before the scan") &&
           !strstr(snapshot, "cobalt memory saved during the scan"));
    free(snapshot);

    assert(fresh && strstr(fresh, "cobalt memory saved during the scan"));
    free(fresh);
}

int main(void)
{
    if (mkdir(R2_ROOT, 0755) != 0 && errno != EEXIST) {
        perror("mkdir R2_ROOT");
        return 1;
    }
    if (mkdir(R2_HOME, 0755) != 0 && errno != EEXIST) {
        perror("mkdir R2_HOME");
        return 1;
    }

    check_recent_memory_admission();
    assert(init_db() == 0);
    assert(save_memory("nebula spaceship telescope satellite overview", "science") == 0);
    assert(save_memory("nebula spaceship telescope observation", "science") == 0);
    assert(save_memory("nebula telescope satellite observation", "science") == 0);
    assert(save_memory("nebula quiet", "science") == 0);

    /* Equal-scoring records must prefer the newer updated_at timestamp. */
    assert(db_exec(
        "UPDATE memories SET updated_at='2020-01-01T00:00:00' "
        "WHERE memory='nebula spaceship telescope observation';"
        "UPDATE memories SET updated_at='2030-01-01T00:00:00' "
        "WHERE memory='nebula telescope satellite observation';") == 0);

    int ranked_partial = 0;
    char *result = get_relevant_memories(
        "nebula spaceship telescope satellite", 3, SIZE_MAX, &ranked_partial, 0);
    assert(result != NULL && ranked_partial);

    const char *strongest = strstr(
        result, "nebula spaceship telescope satellite overview");
    const char *newer_tie = strstr(
        result, "nebula telescope satellite observation");
    const char *older_tie = strstr(
        result, "nebula spaceship telescope observation");
    assert(strongest != NULL);
    assert(newer_tie != NULL);
    assert(older_tie != NULL);
    assert(strongest < newer_tie);
    assert(newer_tie < older_tie);
    assert(strstr(result, "nebula quiet") == NULL);
    free(result);

    /* A full ranking window is incomplete when another matching row is
       omitted, even though the selected three are whole and correctly ranked. */
    ranked_partial = 0;
    result = get_relevant_memories("nebula", 4, SIZE_MAX, &ranked_partial, 0);
    assert(result && !ranked_partial);
    free(result);

    /* Equal timestamps also need a stable tie-break: newest durable ID first. */
    assert(db_exec(
        "UPDATE memories SET updated_at='2025-01-01T00:00:00' "
        "WHERE memory IN ('nebula spaceship telescope observation', "
        "'nebula telescope satellite observation');") == 0);
    result = get_relevant_memories(
        "nebula spaceship telescope satellite", 3, SIZE_MAX, NULL, 0);
    assert(result != NULL);
    const char *higher_id = strstr(
        result, "nebula telescope satellite observation");
    const char *lower_id = strstr(
        result, "nebula spaceship telescope observation");
    assert(higher_id != NULL && lower_id != NULL);
    assert(higher_id < lower_id);
    assert(strstr(result, "nebula quiet") == NULL);

    printf("PASS: bounded memory ranking orders by score, timestamp, and stable ID; excludes weaker matches.\n");
    free(result);

    assert(db_exec("UPDATE memories SET updated_at='2025-01-01T00:00:00';") == 0);
    ranked_partial = 0;
    result = get_relevant_memories("", 2, SIZE_MAX, &ranked_partial, 0);
    assert(result && ranked_partial && strstr(result, "nebula quiet"));
    const char *recent_first = strstr(result, "nebula quiet");
    const char *recent_second = strstr(result, "nebula telescope satellite observation");
    assert(recent_second && recent_first < recent_second &&
           !strstr(result, "nebula spaceship telescope observation"));
    free(result);
    ranked_partial = 0;
    result = get_relevant_memories("", 4, SIZE_MAX, &ranked_partial, 0);
    assert(result && !ranked_partial && strstr(result, "nebula spaceship telescope satellite overview"));
    free(result);

    char exact_cue[257];
    memset(exact_cue, 'q', sizeof(exact_cue) - 1);
    memcpy(exact_cue + 240, "exactIdentifier", sizeof("exactIdentifier"));
    char false_prefix[64];
    memcpy(false_prefix, exact_cue, sizeof(false_prefix) - 1);
    false_prefix[sizeof(false_prefix) - 1] = '\0';
    assert(save_memory(exact_cue, "exact cue") == 0);
    assert(save_memory(false_prefix, "former false match") == 0);
    result = get_relevant_memories(exact_cue, 3, SIZE_MAX, NULL, 0);
    assert(result && strstr(result, exact_cue) && !strstr(result, "former false match"));
    free(result);

    assert(setenv("R2_OLLAMA_NUM_CTX", "2048", 1) == 0);
    char large[22000];
    memset(large, 'x', sizeof(large));
    const char prefix[] = "rhodonite whole record ";
    const char tail[] = " exact end of oversized startup memory";
    memcpy(large, prefix, sizeof(prefix) - 1);
    memcpy(large + sizeof(large) - sizeof(tail), tail, sizeof(tail));
    assert(save_memory(large, "science") == 0);
    result = get_startup_memories(100);
    assert(result && strlen(result) < 2048 &&
           strstr(result, "nebula spaceship telescope satellite overview") &&
           strstr(result, "complete text remains available") &&
           !strstr(result, prefix) && !strstr(result, tail));
    free(result);
    result = get_relevant_memories("rhodonite", 1, SIZE_MAX, NULL, 0);
    assert(result && strstr(result, large));
    free(result);

    /* A focused input budget can omit an otherwise matching whole record.
       The empty selected text must not claim the search found no evidence. */
    int focused_partial = 0;
    result = get_relevant_memories("rhodonite", 1, 128, &focused_partial, 0);
    assert(result && !*result && focused_partial);
    free(result);
    focused_partial = 0;
    result = get_relevant_memories("nebula", 4, 80, &focused_partial, 0);
    assert(result && strstr(result, "nebula") && focused_partial);
    free(result);
    focused_partial = 0;
    result = get_relevant_memories("uniquartzabsent", 4, 128,
                                   &focused_partial, 0);
    assert(result && !*result && !focused_partial);
    free(result);

    check_scan_releases_the_writer();

    assert(db_exec("UPDATE memories SET memory='nebula prefix'||char(0)||'tail' "
                   "WHERE memory='nebula quiet';") == 0);
    assert(get_relevant_memories("nebula", 10, SIZE_MAX, NULL, 0) == NULL);
    assert(get_relevant_memories("", 10, SIZE_MAX, NULL, 0) == NULL);
    int partial = 0;
    result = get_relevant_memories("nebula", 10, SIZE_MAX, &partial, 0);
    assert(result && partial && strstr(result, "nebula spaceship telescope satellite overview"));
    free(result);
    result = get_startup_memories(10);
    assert(result && strstr(result, "contain embedded NUL bytes") &&
           strstr(result, "nebula spaceship telescope satellite overview"));
    free(result);
    /* The record budget includes one NUL, not an unconditional 256-byte
       notice reservation. Exact-size rows and real notices are independent. */
    const char boundary_category[] = "startup boundary";
    const char boundary_date[] = "2099-01-01T00:00:00";
    size_t row_text = 2048U - 1U - 7U -
        strlen(boundary_category) - strlen(boundary_date);
    char *boundary = malloc(row_text + 1U);
    assert(boundary);
    memset(boundary, 'b', row_text);
    boundary[row_text] = '\0';
    assert(save_memory(boundary, boundary_category) == 0);
    assert(db_exec("UPDATE memories SET updated_at='2099-01-01T00:00:00' "
                   "WHERE category='startup boundary';") == 0);
    result = get_startup_memories(1);
    assert(result && strlen(result) == 2047U && strstr(result, boundary));
    assert(!strstr(result, "exceeded the startup space"));
    free(result);

    assert(db_exec("UPDATE memories SET memory=memory||'z' "
                   "WHERE category='startup boundary';") == 0);
    result = get_startup_memories(1);
    assert(result && strstr(result, "1 recent records exceeded") &&
           !strstr(result, boundary));
    free(result);
    assert(db_exec("UPDATE memories SET memory=substr(memory,1,length(memory)-1) "
                   "WHERE category='startup boundary';"
                   "UPDATE memories SET updated_at='2098-01-01T00:00:00' "
                   "WHERE memory LIKE 'rhodonite whole record %';"
                   "UPDATE memories SET updated_at='2097-01-01T00:00:00' "
                   "WHERE memory='nebula prefix'||char(0)||'tail';") == 0);
    result = get_startup_memories(3);
    assert(result && strlen(result) > 2047U && strstr(result, boundary) &&
           strstr(result, "1 recent records exceeded") &&
           strstr(result, "1 recent records contain embedded NUL bytes"));
    char *wrapped = r2_format_startup_memory_context(result);
    assert(wrapped);
    const char begin[] = "----- BEGIN STARTUP PERSISTENT MEMORY -----\n";
    const char *body = strstr(wrapped, begin);
    assert(body);
    body += sizeof(begin) - 1U;
    assert(!memcmp(body, result, strlen(result)));
    assert(!strncmp(body + strlen(result), "----- END STARTUP PERSISTENT MEMORY -----",
                    sizeof("----- END STARTUP PERSISTENT MEMORY -----") - 1U));

    Message selected[] = {
        {.role = "system", .content = wrapped},
        {.role = "user", .content = "hello"}
    };
    unsigned char include[2] = {0, 1};
    size_t limits[2] = {0};
    size_t wire_bytes = strlen(wrapped) + strlen("hello") + 2U + strlen("policy");
    assert(r2_preserve_inference_units(selected, 2, include, limits, 1,
                    strlen("policy"), wire_bytes, 0, NULL) == 0);
    assert(include[0] && limits[0] == strlen(wrapped));
    assert(r2_preserve_inference_units(selected, 2, include, limits, 1,
                    strlen("policy"), wire_bytes - 1U, 0, NULL) == 0);
    assert(!include[0] && include[1] && limits[1] == strlen("hello"));
    free(wrapped);
    free(result);
    free(boundary);

    /* SQLite can store arbitrary bytes as TEXT or BLOB even in a TEXT
       column. Historical corruption must not enter the inference JSON,
       disappear without a partial-result notice, or be coerced to text. */
    const char valid_unicode[] = "r2encodingfixture caf\xc3\xa9";
    assert(save_memory(valid_unicode, "science") == 0);
    assert(save_memory("invalid \x80", "science") == -1);
    assert(save_memory("invalid category", "\x80") == -1);
    assert(db_exec(
        "UPDATE memories SET updated_at='2199-01-01T00:00:00' "
        "WHERE memory LIKE 'r2encodingfixture caf%';"
        "INSERT INTO memories(memory,category,updated_at) VALUES"
        "(CAST('r2encodingfixture blob payload' AS BLOB),'science','2199-01-02T00:00:00'),"
        "('r2encodingfixture malformed '||CAST(X'80' AS TEXT),'science','2199-01-03T00:00:00'),"
        "('r2encodingfixture invalid category',CAST(X'80' AS TEXT),'2199-01-04T00:00:00'),"
        "('r2encodingfixture invalid timestamp','science',CAST(X'ff' AS TEXT));") == 0);
    partial = 0;
    result = get_relevant_memories("r2encodingfixture", 10, SIZE_MAX, &partial, 0);
    assert(result && partial && r2_input_is_utf8(result) && strstr(result, valid_unicode) &&
           !strstr(result, "blob payload") && !strstr(result, "malformed") &&
           !strstr(result, "invalid category") && !strstr(result, "invalid timestamp"));
    free(result);
    assert(get_relevant_memories("r2encodingfixture", 10, SIZE_MAX, NULL, 0) == NULL);
    partial = 0;
    result = get_relevant_memories("", 5, SIZE_MAX, &partial, 0);
    assert(result && partial && r2_input_is_utf8(result) && strstr(result, valid_unicode) &&
           !strstr(result, "blob payload") && !strstr(result, "malformed") &&
           !strstr(result, "invalid category") && !strstr(result, "invalid timestamp"));
    free(result);
    result = get_relevant_memories("", 1, SIZE_MAX, &partial, 0);
    assert(result && partial == (R2_MEMORY_INVALID_ROW | R2_MEMORY_BOUNDED) &&
           strstr(result, valid_unicode) && !strstr(result, "invalid timestamp"));
    free(result);
    result = get_startup_memories(5);
    assert(result && r2_input_is_utf8(result) && strstr(result, valid_unicode) &&
           strstr(result, "4 recent records contain invalid UTF-8 or non-text fields") &&
           !strstr(result, "blob payload") && !strstr(result, "malformed"));
    free(result);

    /* A cue may match either complete field. Repetition across the two fields
       still counts once, and their original case survives serialization. */
    assert(save_memory("violet fixture only in the category", "COBALT") == 0);
    assert(save_memory("QuArTz, cObAlT violet fixture with both cues", "COBALT") == 0);
    assert(save_memory("xCOBALT violet fixture with misleading prefix", "COBALTHUE") == 0);
    assert(save_memory("Quartz, cobalt newer fixture with both cues", "fixture") == 0);
    assert(db_exec("UPDATE memories SET updated_at='2000-01-01T00:00:00' "
                   "WHERE memory LIKE 'QuArTz, cObAlT violet fixture%';") == 0);
    partial = 0;
    result = get_relevant_memories("cobalt quartz", 10, SIZE_MAX, &partial, 0);
    assert(result && partial == R2_MEMORY_INVALID_ROW);
    const char *both_fields = strstr(result, "[COBALT] QuArTz, cObAlT violet fixture with both cues");
    const char *category_only = strstr(result, "[COBALT] violet fixture only in the category");
    const char *newer = strstr(result, "Quartz, cobalt newer fixture with both cues");
    assert(newer && both_fields && category_only &&
           newer < both_fields && both_fields < category_only);
    assert(!strstr(result, "misleading prefix"));
    free(result);

    context_cache_invalidate();
    sqlite3_close(db);
    db = NULL;
    return 0;
}
