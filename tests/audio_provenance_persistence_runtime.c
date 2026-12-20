/* Actual capture/ASR/result/SQLite path; only audio devices and ASR are synthetic. */
#define main r2_program_main
#include "../r2.c"
#undef main
#include <assert.h>

/* Synthetic frames have exact, distinct payload markers. The production
 * Watch workers, focus checks and model-message assembly stay in the test. */
char *__wrap_r2_visual_frame_base64(const R2VisionFrame *frame)
{
    assert(frame && frame->size == 16U * 16U * 3U);
    for (size_t i = 1; i < frame->size; ++i) assert(frame->data[i] == frame->data[0]);
    switch (frame->data[0]) {
        case 17: return strdup("CAMERA");
        case 29: return strdup("MEDIA_A");
        case 41: return strdup("MEDIA_B");
        default: assert(!"unexpected fixture pixels"); return NULL;
    }
}

static void write_executable(const char *path, const char *contents)
{
    FILE *file = fopen(path, "wb");
    assert(file && fputs(contents, file) >= 0 && fclose(file) == 0 && chmod(path, 0700) == 0);
}

static void verify_model_images(const char *media, int has_camera)
{
    R2VisionRequestSource camera_origin = {0}, display_origin = {0};
    char *camera = r2_vision_current_frame_base64(&camera_origin);
    assert(has_camera ? camera && !strcmp(camera, "CAMERA") : !camera);
    char *display = NULL;
    for (int i = 0; media && !display && i < 400; ++i) {
        display = r2_vision_media_current_frame_base64(&display_origin);
        if (!display) {
            struct timespec pause = {0, 5000000L};
            nanosleep(&pause, NULL);
        }
    }
    if (media) assert(display && !strcmp(display, media));
    else assert(!r2_vision_media_current_frame_base64(&display_origin));

    if (camera) {
        assert(camera_origin.revision == &eyes_source_revision);
        assert(!camera_origin.expected_attention && !r2_vision_source_changed(&camera_origin));
    }
    if (display) {
        assert(display_origin.revision == &media_source_revision);
        assert(display_origin.expected_attention && !r2_vision_source_changed(&display_origin));
    }

    struct json_object *messages = json_object_new_array(), *images = NULL;
    assert(messages && ollama_json_append_message_with_image_sources(
        messages, "user", "What is here?", 13, camera, display) == 0);
    if (camera || display) {
        struct json_object *label = NULL;
        assert(json_object_object_get_ex(json_object_array_get_idx(messages, 0), "content", &label));
        assert(json_object_object_get_ex(json_object_array_get_idx(messages, 1), "images", &images));
        assert(json_object_array_length(images) == (camera && display ? 2U : 1U));
        if (camera)
            assert(!strcmp(json_object_get_string(json_object_array_get_idx(images, 0)), "CAMERA"));
        if (display) {
            assert(strstr(json_object_get_string(label), camera ? "Image 2" : "No camera frame"));
            assert(!strcmp(json_object_get_string(json_object_array_get_idx(images, camera ? 1 : 0)), media));
        }
    } else {
        assert(json_object_array_length(messages) == 1);
        assert(!json_object_object_get_ex(json_object_array_get_idx(messages, 0), "images", &images));
    }
    json_object_put(messages);
    free(camera);
    free(display);
}

static void verify_visual_sources(sqlite3 *connection)
{
    sqlite3_stmt *st = NULL;
    assert(sqlite3_prepare_v2(connection,
        "SELECT count(DISTINCT source) FROM r2_log_events WHERE event_type='vision_source_opened' "
        "AND source IN ('fixture-camera','fixture-media-a','fixture-media-b')",
        -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 3);
    sqlite3_finalize(st);
}

static char names[2][1024];
static int fixture_primary_open[2];
static R2Ears *fixture_extra_receiver;
int __real_r2_ears_is_open(R2Ears *receiver);
int __wrap_r2_ears_is_open(R2Ears *receiver)
{
    /* Only the explicitly seeded synthetic PCM receiver is open here. */
    if (receiver && receiver == fixture_extra_receiver) return 1;
    return __real_r2_ears_is_open(receiver);
}
static int reroute_on_exit, read_fault;
static const char *growing_file;
ssize_t __real_getdelim(char **line, size_t *capacity, int delimiter, FILE *stream);
ssize_t __wrap_getdelim(char **line, size_t *capacity, int delimiter, FILE *stream)
{
    if (read_fault == 2) { errno = EIO; return -1; }
    if (read_fault == 3 || read_fault == 6) {
        FILE *append = fopen(growing_file, "ab");
        assert(append && fputs("-GROWN-END", append) >= 0 && fclose(append) == 0);
    }
    ssize_t n = __real_getdelim(line, capacity, delimiter, stream);
    if (read_fault == 4) {
        FILE *append = fopen(growing_file, "ab");
        assert(append && fputs("-LATE-END", append) >= 0 && fclose(append) == 0);
    }
    if (read_fault == 5 || read_fault == 6) {
        int fd = open(growing_file, O_WRONLY | O_CLOEXEC);
        assert(fd >= 0 && pwrite(fd, read_fault == 5 ? "C" : "c", 1, 0) == 1);
        const struct timespec changed[] = {{0, UTIME_OMIT}, {1, 0}};
        assert(futimens(fd, changed) == 0 && close(fd) == 0);
    }
    if (read_fault == 1 && n > 1) { n /= 2; (*line)[n] = '\0'; }
    return n;
}
int __wrap_r2_ears_get_event(R2Ears *receiver, R2HearingEvent *event)
{
    assert(receiver == ears || receiver == ears_desktop);
    memset(event, 0, sizeof(*event));
    event->source_name = strdup(names[receiver == ears_desktop]);
    return event->source_name ? 0 : -1;
}
int __real_r2_ears_get_open_event(R2Ears *receiver, R2HearingEvent *event);
int __wrap_r2_ears_get_open_event(R2Ears *receiver, R2HearingEvent *event)
{
    if (receiver && (receiver == ears || receiver == ears_desktop) &&
        fixture_primary_open[receiver == ears_desktop])
        return __wrap_r2_ears_get_event(receiver, event);
    return __real_r2_ears_get_open_event(receiver, event);
}
pid_t __real_waitpid(pid_t child, int *status, int flags);
pid_t __wrap_waitpid(pid_t child, int *status, int flags)
{
    pid_t rc = __real_waitpid(child, status, flags);
    if (rc == child && reroute_on_exit)
        strcpy(names[reroute_on_exit - 1], "a.different.source.after.capture");
    return rc;
}
static void sql(sqlite3 *connection, const char *statement)
{
    char *error = NULL;
    int rc = sqlite3_exec(connection, statement, NULL, NULL, &error);
    if (rc != SQLITE_OK) fprintf(stderr, "SQL fixture: %s\n", error ? error : "unknown");
    sqlite3_free(error);
    assert(rc == SQLITE_OK);
}
static void verify_event(sqlite3 *connection, int64_t id, const char *source, const char *text)
{
    sqlite3_stmt *st = NULL;
    assert(sqlite3_prepare_v2(connection,
        "SELECT e.source,e.details,j.event_id FROM r2_log_events e "
        "JOIN r2_sensory_journal j ON j.event_id=e.id WHERE e.id=?", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 1, id) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(st, 0), source));
    assert(!strcmp((const char *)sqlite3_column_text(st, 1), text));
    sqlite3_finalize(st);
}
static void verify_turn(sqlite3 *connection, int64_t id, const char *user, const char *reply)
{
    sqlite3_stmt *st = NULL;
    assert(sqlite3_prepare_v2(connection,
        "SELECT c.user_text,c.assistant_text,e.details FROM r2_log_conversations c "
        "JOIN r2_log_events e ON e.id=c.event_id WHERE c.event_id=?", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 1, id) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(st, 0), user));
    assert(!strcmp((const char *)sqlite3_column_text(st, 1), reply));
    char *details = NULL;
    assert(asprintf(&details, "USER SAID:\n%s\nR2 REPLIED:\n%s", user, reply) > 0);
    assert(!strcmp((const char *)sqlite3_column_text(st, 2), details));
    free(details);
    sqlite3_finalize(st);
}
static void test_file_reads(void)
{
    char path[] = "/tmp/r2-complete-read-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && write(fd, "complete-original", 17) == 17 && close(fd) == 0);
    for (read_fault = 1; read_fault <= 2; ++read_fault) {
        errno = 0;
        assert(read_entire_open_file(fopen(path, "rb")) == NULL && errno == EIO);
    }
    read_fault = 3;
    growing_file = path;
    char *text = read_entire_open_file(fopen(path, "rb"));
    assert(text && !strcmp(text, "complete-original-GROWN-END"));
    free(text);
    read_fault = 4;
    errno = 0;
    assert(read_entire_open_file(fopen(path, "rb")) == NULL && errno == EIO);
    read_fault = 0;
    text = read_entire_open_file(fopen(path, "rb"));
    assert(text && !strcmp(text, "complete-original-GROWN-END-LATE-END"));
    free(text);
    read_fault = 5;
    errno = 0;
    assert(read_entire_open_file(fopen(path, "rb")) == NULL && errno == EIO);
    read_fault = 0;
    text = read_entire_open_file(fopen(path, "rb"));
    assert(text && !strcmp(text, "Complete-original-GROWN-END-LATE-END"));
    free(text);
    read_fault = 6;
    errno = 0;
    assert(read_entire_open_file(fopen(path, "rb")) == NULL && errno == EIO);
    read_fault = 0;
    text = read_entire_open_file(fopen(path, "rb"));
    assert(text && !strcmp(text, "complete-original-GROWN-END-LATE-END-GROWN-END"));
    free(text);
    FILE *stream = fopen(path, "wb");
    assert(stream && fwrite("abc\0hidden", 1, 10, stream) == 10 && fclose(stream) == 0);
    assert(read_entire_open_file(fopen(path, "rb")) == NULL);
    stream = fopen(path, "wb");
    const char invalid[] = "malformed \x80 tail";
    assert(stream && fwrite(invalid, 1, sizeof(invalid) - 1U, stream) == sizeof(invalid) - 1U &&
           fclose(stream) == 0);
    errno = 0;
    assert(read_entire_open_file(fopen(path, "rb")) == NULL && errno == EILSEQ);
    stream = fopen(path, "wb");
    const char unicode[] = "caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x99\x82";
    assert(stream && fwrite(unicode, 1, sizeof(unicode) - 1U, stream) == sizeof(unicode) - 1U &&
           fclose(stream) == 0);
    text = read_entire_open_file(fopen(path, "rb"));
    assert(text && !strcmp(text, unicode));
    free(text);
    stream = fopen(path, "wb");
    assert(stream && fclose(stream) == 0);
    text = read_entire_open_file(fopen(path, "rb"));
    assert(text && !*text);
    free(text);
    assert(unlink(path) == 0);
}

static void test_complete_workspace_listing(void)
{
    const char directory[] = R2_WORKSPACE "/list-fixture";
    assert(mkdir(directory, 0700) == 0);
    int dir = open(directory, O_RDONLY | O_DIRECTORY);
    assert(dir >= 0);
    for (int i = 0; i <= 10000; ++i) {
        char name[32];
        assert(snprintf(name, sizeof(name), "entry-%05d", i) > 0);
        int fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL, 0600);
        assert(fd >= 0 && close(fd) == 0);
    }
    assert(symlinkat("missing-target", dir, "z-link") == 0);
    char *listing = workspace_list("list-fixture");
    assert(listing && !strncmp(listing, "FILE entry-00000\n", strlen("FILE entry-00000\n")));
    assert(strstr(listing, "FILE entry-10000\nLINK z-link\n"));
    size_t lines = 0;
    for (const char *p = listing; *p; ++p) if (*p == '\n') ++lines;
    assert(lines == 10002);
    free(listing);
    assert(close(dir) == 0); /* The fixture root is removed by the workflow. */
}

static int sync_failure;
int __real_fsync(int fd);
int __wrap_fsync(int fd)
{
    if (sync_failure) {
        struct stat state;
        assert(fstat(fd, &state) == 0);
        if ((sync_failure == 1 && S_ISREG(state.st_mode)) ||
            (sync_failure == 2 && S_ISDIR(state.st_mode))) {
            sync_failure = 0;
            errno = EIO;
            return -1;
        }
    }
    return __real_fsync(fd);
}

static void test_workspace_replacement(void)
{
    const char target[] = R2_WORKSPACE "/write-fixture";
    char output[PATH_MAX];
    assert(workspace_write("write-fixture", "original", output) == WORKSPACE_WRITE_OK);
    assert(strcmp(target, output) == 0);
    assert(chmod(target, 0640) == 0);

    sync_failure = 1;
    assert(workspace_write("write-fixture", "failed replacement", output) == -1);
    assert(sync_failure == 0);
    char *text = workspace_read("write-fixture");
    assert(text && strcmp(text, "original") == 0);
    free(text);

    sync_failure = 2;
    assert(workspace_write("write-fixture", "new complete version", output) ==
           WORKSPACE_WRITE_SYNC_UNCONFIRMED);
    assert(sync_failure == 0);
    text = workspace_read("write-fixture");
    assert(text && strcmp(text, "new complete version") == 0);
    free(text);
    struct stat state;
    assert(stat(target, &state) == 0 && (state.st_mode & 0777) == 0640);
    assert(link(target, R2_WORKSPACE "/write-alias") == 0);
    assert(workspace_write("write-fixture", "cannot replace one hardlink", output) == -1);
    assert(unlink(R2_WORKSPACE "/write-alias") == 0);

    DIR *dir = opendir(R2_WORKSPACE);
    assert(dir);
    struct dirent *entry;
    while ((entry = readdir(dir))) assert(strncmp(entry->d_name, ".r2-write-", 10) != 0);
    assert(closedir(dir) == 0 && unlink(target) == 0);
}

int main(void)
{
    test_file_reads();
    assert(mkdir(R2_ROOT, 0700) == 0 || errno == EEXIST);
    assert(mkdir(R2_HOME, 0700) == 0 || errno == EEXIST);
    assert(r2_diary_init() == 0 && r2_log_init() == 0 && r2_sj_init() == 0);
    test_complete_workspace_listing();
    test_workspace_replacement();
    assert(r2_ears_init(&ears) == 0 && r2_ears_init(&ears_desktop) == 0);
    sqlite3 *connection = NULL;
    assert(sqlite3_open(R2_DIARY_DATABASE, &connection) == SQLITE_OK);
    char *expected = malloc(100001), *reply = malloc(130001);
    assert(expected && reply);
    memset(expected, 'u', 100000); strcpy(expected + 99990, "USER-END!");
    memset(reply, 'r', 130000); strcpy(reply + 129989, "REPLY-END!");
    char text_path[] = "/tmp/r2-provenance-text-XXXXXX";
    int text_fd = mkstemp(text_path);
    assert(text_fd >= 0 && write(text_fd, expected, strlen(expected)) == (ssize_t)strlen(expected));
    assert(close(text_fd) == 0);
    char cli_path[] = "/tmp/r2-provenance-cli-XXXXXX";
    int cli_fd = mkstemp(cli_path);
    assert(cli_fd >= 0);
    char script[1024];
    int n = snprintf(script, sizeof(script),
        "#!/bin/sh\nwhile [ \"$#\" -gt 0 ]; do\n"
        "if [ \"$1\" = -of ]; then shift; out=$1; fi\nshift\ndone\n"
        "cp '%s' \"$out.txt\"\n", text_path);
    assert(n > 0 && (size_t)n < sizeof(script) && write(cli_fd, script, (size_t)n) == n);
    assert(fchmod(cli_fd, 0700) == 0 && close(cli_fd) == 0);
    assert(setenv("R2_WHISPER_MODEL", text_path, 1) == 0);
    assert(setenv("R2_WHISPER_CLI", cli_path, 1) == 0);
    ears_recent_length = ears_recent_write_position = 192000;
    ears_desktop_recent_length = ears_desktop_recent_write_position = 192000;
    atomic_store(&ears_capture_running, 1);
    atomic_store(&ears_desktop_capture_running, 1);
    /* Both workers can be unwinding after a failed transport. Historical
     * PCM and source identity must not be mistaken for active listening. */
    for (int slot = 0; slot < 2; ++slot) {
        strcpy(names[slot], slot ? "retired.desktop" : "retired.microphone");
        r2_ears_desktop_requested = slot;
        r2_ears_recent_requested = 1;
        char *stale_source = (char *)(uintptr_t)1;
        int64_t stale_id = -1;
        long count = r2_sj_count();
        assert(!r2_ears_listen_source_cancelable(1, NULL, NULL, &stale_source, &stale_id));
        assert(!stale_source && stale_id == 0 && r2_sj_count() == count);
    }
    fixture_primary_open[0] = fixture_primary_open[1] = 1;
    int64_t speech_ids[3];
    char original_sources[3][1024];
    for (int mode = 0; mode < 3; ++mode) {
        int slot = mode != 0;
        memset(names[slot], mode ? 'd' : 'm', 900);
        names[slot][450] = '|';
        names[slot][900] = '\0';
        strcpy(original_sources[mode], names[slot]);
        char *wanted = strdup(names[slot]);
        assert(wanted);
        r2_ears_desktop_requested = slot;
        r2_ears_recent_requested = 1;
        r2_ears_extra_requested = mode == 2 ? wanted : NULL;
        reroute_on_exit = slot + 1;
        char *source = NULL;
        char *transcript = r2_ears_listen_source_cancelable(1, NULL, NULL, &source, &speech_ids[mode]);
        assert(transcript && source && speech_ids[mode] > 0);
        assert(!strcmp(transcript, expected) && !strcmp(source, wanted));
        assert(strcmp(source, names[slot])); /* Device changed during ASR. */
        verify_event(connection, speech_ids[mode], source, expected);
        free(transcript); free(source); free(wanted);
    }
    fixture_primary_open[0] = fixture_primary_open[1] = 0;
    /* Real separate capture workers consume deterministic RGB pipes while
     * the exact independent audio route is being transcribed and stored. */
    const char *prior_path = getenv("PATH");
    char *fixture_path = NULL;
    assert(asprintf(&fixture_path, "%s:%s", R2_ROOT, prior_path ? prior_path : "") > 0);
    assert(setenv("PATH", fixture_path, 1) == 0);
    free(fixture_path);
    write_executable(R2_ROOT "/ffprobe", "#!/bin/sh\nprintf '16x16\\n'\n");
    write_executable(R2_ROOT "/ffmpeg",
        "#!/usr/bin/python3\n"
        "import os, sys, time\n"
        "source = sys.argv[sys.argv.index('-i') + 1]\n"
        "value = {'fixture-camera': 17, 'fixture-media-a': 29, 'fixture-media-b': 41}[source]\n"
        "if 'framecrc' in sys.argv:\n"
        "    assert sys.argv[sys.argv.index('-map') + 1] == '0:v:0'\n"
        "    assert sys.argv[sys.argv.index('-frames:v') + 1] == '1'\n"
        "    print('#dimensions 0: 16x16')\n"
        "    print('0, 0, 0, 1, 768, 0x00000000')\n"
        "    sys.exit(0)\n"
        "while True:\n"
        "    os.write(1, bytes([value]) * (16 * 16 * 3))\n"
        "    time.sleep(.01)\n");
    assert(r2_visual_init(R2_DIARY_DATABASE, R2_ROOT "/visual") == 0);
    assert(r2_eyes_init(&eyes) == 0);
    r2_eyes_set_auxiliary(eyes, 1);
    core_initialized = 1;
    assert(r2_eyes_open_file(eyes, "fixture-camera") == 0);
    assert(r2_vision_watch_start() == 0);
    assert(r2_vision_open_file("fixture-media-a") == 0);
    verify_model_images(NULL, 1);
    assert(r2_vision_media_set_attention(1) == 0);
    verify_model_images("MEDIA_A", 1);

    /* A primary lifecycle update can stall independently. An already
     * published extra source must still reach ASR and persist its exact ID. */
    const char extra_name[] = "fixture.secondary|exact.monitor";
    assert(r2_ears_init(&fixture_extra_receiver) == 0);
    R2ExtraDesktop extra = {
        .monitor = (char *)extra_name,
        .receiver = fixture_extra_receiver,
        .running = ATOMIC_VAR_INIT(1),
        .history_lock = PTHREAD_MUTEX_INITIALIZER,
        .length = 192000,
        .position = 192000,
        .total_bytes = 192000,
        .generation = 1
    };
    extra.recent = calloc(1, R2_EARS_RECENT_CAPACITY);
    assert(extra.recent);
    extra_desktop_head = &extra;
    r2_ears_extra_requested = extra_name;
    int64_t independent_id;
    char *independent_source = NULL;
    pthread_mutex_lock(&ears_desktop_capture_lock);
    char *available = r2_ears_desktop_available_sources();
    /* This fixture supplies historical PCM through a synthetic event, but
     * has not opened the primary transport. Do not label it as available
     * just because its worker flag or lifecycle lock is set. */
    assert(available && strstr(available, "PRIMARY DESKTOP AUDIO SOURCE: (not active)") &&
           strstr(available, extra_name));
    free(available);
    char *independent_transcript = r2_ears_listen_source_cancelable(
        1, NULL, NULL, &independent_source, &independent_id);
    pthread_mutex_unlock(&ears_desktop_capture_lock);
    assert(independent_transcript && !strcmp(independent_transcript, expected));
    assert(independent_source && !strcmp(independent_source, extra_name) && independent_id > 0);
    verify_event(connection, independent_id, independent_source, expected);
    free(independent_transcript);
    free(independent_source);
    R2TurnSources extra_snapshot = r2_capture_turn_sources();
    assert(extra_snapshot.extra_desktop &&
           !strcmp(extra_snapshot.extra_desktop->monitor, extra_name) &&
           !extra_snapshot.extra_desktop->next);
    extra_desktop_head = NULL;
    r2_ears_extra_requested = NULL;
    pthread_mutex_destroy(&extra.history_lock);
    free(extra.recent);
    r2_ears_shutdown(fixture_extra_receiver);
    fixture_extra_receiver = NULL;

    /* Freeze the completion-boundary identities before the durable write.
       Changing display sources during publication must not relabel the turn. */
    R2TurnSources turn_sources = r2_capture_turn_sources();
    assert(turn_sources.visual_source && !strcmp(turn_sources.visual_source, "fixture-camera"));
    assert(turn_sources.visual_origin == R2_VISION_FILE);
    assert(turn_sources.display_source && !strcmp(turn_sources.display_source, "fixture-media-a"));
    assert(r2_vision_open_file("fixture-media-b") == 0);
    assert(!r2_vision_media_attention_status());
    verify_model_images(NULL, 1);
    assert(r2_vision_media_set_attention(1) == 0);
    verify_model_images("MEDIA_B", 1);
    /* Reject a display edge without losing the accepted turn or other sources. */
    sql(connection, "CREATE TRIGGER reject_display_association BEFORE INSERT ON r2_log_links "
                    "WHEN NEW.relationship='media_display_was_available' "
                    "BEGIN SELECT RAISE(IGNORE); END;");
    turn_sources.extra_desktop = extra_snapshot.extra_desktop;
    extra_snapshot.extra_desktop = NULL;
    r2_release_turn_sources(&extra_snapshot);
    int64_t associated_turn = r2_log_sampled_turn("Fixture source changed after completion.",
        "The source snapshot belongs to that turn.", NULL, 0, NULL, 0, NULL,
        &turn_sources, R2_LOG_TURN_ARCHIVE_ONLY);
    assert(associated_turn > 0);
    r2_release_turn_sources(&turn_sources);
    assert(!turn_sources.visual_source && !turn_sources.display_source);
    sqlite3_stmt *extra_edge = NULL;
    assert(sqlite3_prepare_v2(connection,
        "SELECT e.source,e.details,l.notes FROM r2_log_links l "
        "JOIN r2_log_events e ON e.id=l.to_event_id WHERE l.from_event_id=? "
        "AND l.relationship='conversation_occurred_during_audio'",
        -1, &extra_edge, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(extra_edge, 1, associated_turn) == SQLITE_OK);
    assert(sqlite3_step(extra_edge) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(extra_edge, 0), extra_name));
    assert(strstr((const char *)sqlite3_column_text(extra_edge, 1), "audio_origin=desktop_playback"));
    assert(strstr((const char *)sqlite3_column_text(extra_edge, 1), "audio_route=additional_desktop"));
    assert(!strcmp((const char *)sqlite3_column_text(extra_edge, 2), extra_name));
    assert(sqlite3_step(extra_edge) == SQLITE_DONE);
    sqlite3_finalize(extra_edge);
    /* The failed edge must leave the exact original identity pending even
       after the captured sources have been released. */
    sqlite3_stmt *rejected = NULL;
    assert(sqlite3_prepare_v2(connection,
        "SELECT count(*) FROM r2_log_events WHERE event_type='conversation_with_media_display_available'",
        -1, &rejected, NULL) == SQLITE_OK);
    assert(sqlite3_step(rejected) == SQLITE_ROW && sqlite3_column_int(rejected, 0) == 0);
    sqlite3_finalize(rejected);
    assert(sqlite3_prepare_v2(connection,
        "SELECT source FROM r2_log_pending_turn_sources WHERE event_id=?",
        -1, &rejected, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(rejected, 1, associated_turn) == SQLITE_OK);
    assert(sqlite3_step(rejected) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(rejected, 0), "fixture-media-a"));
    assert(sqlite3_step(rejected) == SQLITE_DONE);
    sqlite3_finalize(rejected);
    sql(connection, "DROP TRIGGER reject_display_association;");
    /* Failed queue ACK must roll back the child and edge together. */
    sql(connection, "CREATE TRIGGER reject_display_ack BEFORE DELETE ON r2_log_pending_turn_sources "
                    "WHEN OLD.kind=3 BEGIN SELECT RAISE(IGNORE); END;");
    assert(r2_log_replay_conversation_archives() == -1);
    assert(sqlite3_prepare_v2(connection,
        "SELECT COUNT(*) FROM r2_log_events WHERE event_type='conversation_with_media_display_available'",
        -1, &rejected, NULL) == SQLITE_OK);
    assert(sqlite3_step(rejected) == SQLITE_ROW && sqlite3_column_int(rejected, 0) == 0);
    sqlite3_finalize(rejected);
    sql(connection, "DROP TRIGGER reject_display_ack;");
    assert(r2_log_replay_conversation_archives() == 0);
    assert(r2_log_replay_conversation_archives() == 0);
    sqlite3_stmt *associated = NULL;
    assert(sqlite3_prepare_v2(connection,
        "SELECT e.source,e.details,l.relationship FROM r2_log_links l "
        "JOIN r2_log_events e ON e.id=l.to_event_id WHERE l.from_event_id=? "
        "AND l.relationship IN ('conversation_occurred_during_media','media_display_was_available') "
        "ORDER BY e.id", -1, &associated, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(associated, 1, associated_turn) == SQLITE_OK);
    assert(sqlite3_step(associated) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(associated, 0), "fixture-camera"));
    assert(strstr((const char *)sqlite3_column_text(associated, 1), "sampled_at=turn_finalization"));
    assert(!strcmp((const char *)sqlite3_column_text(associated, 2), "conversation_occurred_during_media"));
    assert(sqlite3_step(associated) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(associated, 0), "fixture-media-a"));
    assert(strstr((const char *)sqlite3_column_text(associated, 1), "attended=not_established"));
    assert(!strcmp((const char *)sqlite3_column_text(associated, 2), "media_display_was_available"));
    assert(sqlite3_step(associated) == SQLITE_DONE);
    sqlite3_finalize(associated);

    /* Preserve exact source identities across an ignored link and a missing
       parent. No unlinked event or Journal projection may be committed. */
    const char audio_type[] = "conversation_during_audio_input";
    const char audio_relation[] = "conversation_occurred_during_audio";
    const char audio_detail[] = "sampled_at=turn_finalization; exact fixture";
    assert(r2_log_conversation_source(INT64_MAX, audio_type, "Fixture source",
                                     audio_detail, names[0], audio_relation) < 0);
    sql(connection, "CREATE TRIGGER reject_audio_event BEFORE INSERT ON r2_log_events "
                    "WHEN NEW.event_type='conversation_during_audio_input' "
                    "BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    assert(r2_log_conversation_source(associated_turn, audio_type, "Fixture source",
                                     audio_detail, names[0], audio_relation) < 0);
    sql(connection, "DROP TRIGGER reject_audio_event;");
    int64_t audio_association = r2_log_conversation_source(associated_turn, audio_type,
        "Fixture source", audio_detail, names[0], audio_relation);
    assert(audio_association > 0);
    verify_event(connection, audio_association, names[0], audio_detail);
    assert(sqlite3_prepare_v2(connection,
        "SELECT count(*) FROM r2_log_events e JOIN r2_log_links l ON l.to_event_id=e.id "
        "WHERE e.event_type=? AND l.from_event_id=? AND l.relationship=? AND l.notes=e.source",
        -1, &associated, NULL) == SQLITE_OK);
    assert(sqlite3_bind_text(associated, 1, audio_type, -1, SQLITE_STATIC) == SQLITE_OK);
    assert(sqlite3_bind_int64(associated, 2, associated_turn) == SQLITE_OK);
    assert(sqlite3_bind_text(associated, 3, audio_relation, -1, SQLITE_STATIC) == SQLITE_OK);
    assert(sqlite3_step(associated) == SQLITE_ROW && sqlite3_column_int(associated, 0) == 2);
    sqlite3_finalize(associated);
    assert(sqlite3_prepare_v2(connection,
        "SELECT count(*) FROM r2_log_events WHERE event_type=?", -1, &associated, NULL) == SQLITE_OK);
    assert(sqlite3_bind_text(associated, 1, audio_type, -1, SQLITE_STATIC) == SQLITE_OK);
    assert(sqlite3_step(associated) == SQLITE_ROW && sqlite3_column_int(associated, 0) == 2);
    sqlite3_finalize(associated);
    assert(r2_vision_watch_stop() == 0);
    r2_eyes_shutdown(eyes);
    eyes = NULL;
    verify_model_images("MEDIA_B", 0);
    assert(r2_vision_media_set_attention(0) == 0);
    verify_model_images(NULL, 0);
    assert(r2_vision_media_stop() == 0);
    R2TurnSources stopped_sources = r2_capture_turn_sources();
    assert(!stopped_sources.visual_source && !stopped_sources.display_source);
    r2_release_turn_sources(&stopped_sources);
    r2_eyes_shutdown(media_eyes);
    media_eyes = NULL;
    r2_visual_shutdown();
    core_initialized = 0;
    verify_visual_sources(connection);

    /* Tool result must include captured identity, with no 8/16/32/64 KiB cut. */
    fixture_primary_open[1] = 1;
    memset(names[1], 'z', 900); names[1][900] = '\0';
    char *request = NULL;
    assert(asprintf(&request, "desktop_source_recent|%s|1", names[1]) > 0);
    R2AudioTurnEvidence evidence = {0};
    r2_audio_turn_evidence = &evidence;
    r2_audio_turn_record(speech_ids[0]);
    r2_audio_turn_record(speech_ids[0]); /* No duplicate association. */
    char *result = r2_process_ears_listen_request(request);
    assert(result && strstr(result, expected));
    assert(strstr(result, "source=zzzzzzzz") && evidence.count == 2);
    assert(strstr(result, "provenance=event_persisted_link_staged"));
    assert(!strstr(result, "source=a.different.source"));
    free(result); free(request);
    r2_ears_extra_requested = NULL;
    r2_ears_desktop_requested = r2_ears_recent_requested = 0;
    int64_t turn = r2_log_conversation_turn_with_links(expected, reply,
        evidence.events, evidence.count, NULL, 0);
    assert(turn > 0);
    r2_audio_turn_evidence = NULL;
    free(evidence.events);
    verify_turn(connection, turn, expected, reply);
    /* Valid ASR can succeed when native speech-event storage fails. Its
       exact tool evidence must remain available without inventing an ID. */
    sql(connection, "CREATE TRIGGER reject_selected_speech BEFORE INSERT ON r2_log_events "
                    "WHEN NEW.event_type='speech_transcribed' BEGIN SELECT RAISE(ABORT,'fixture'); END;");
    R2AudioTurnEvidence degraded = {0};
    r2_audio_turn_evidence = &degraded;
    request = NULL;
    assert(asprintf(&request, "desktop_source_recent|%s|1", names[1]) > 0);
    result = r2_process_ears_listen_request(request);
    assert(result && strstr(result, "source=zzzzzzzz") &&
           strstr(result, "provenance=source_event_not_persisted") &&
           strstr(result, "no durable speech event or link established"));
    const char *transcribed = strchr(result, '\n');
    assert(transcribed && !strcmp(transcribed + 1, expected));
    assert(!strstr(result, "speech_event_id=") && degraded.count == 0);
    sql(connection, "DROP TRIGGER reject_selected_speech;");
    int64_t degraded_turn = r2_log_conversation_turn_with_evidence(
        "Selected speech storage fixture", "The transcript is available with a storage notice.",
        degraded.events, degraded.count, NULL, 0, result);
    assert(degraded_turn > 0);
    sqlite3_stmt *degraded_st = NULL;
    assert(sqlite3_prepare_v2(connection,
        "SELECT substr(details,-length(?2))=?2,"
        "(SELECT count(*) FROM r2_log_links WHERE from_event_id=?1 "
        "AND relationship='speech_was_transcribed_for_turn') FROM r2_log_events WHERE id=?1",
        -1, &degraded_st, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(degraded_st, 1, degraded_turn) == SQLITE_OK);
    assert(sqlite3_bind_text(degraded_st, 2, result, -1, SQLITE_TRANSIENT) == SQLITE_OK);
    assert(sqlite3_step(degraded_st) == SQLITE_ROW &&
           sqlite3_column_int(degraded_st, 0) == 1 && sqlite3_column_int(degraded_st, 1) == 0);
    assert(sqlite3_finalize(degraded_st) == SQLITE_OK);
    r2_audio_turn_evidence = NULL;
    free(degraded.events); free(result); free(request);
    char *recalled = r2_log_search("USER-END!", 5);
    assert(recalled && strstr(recalled, expected) && strstr(recalled, reply));
    assert(strstr(recalled, "speech_was_transcribed_for_turn"));
    free(recalled);
    recalled = r2_log_search("REPLY-END!", 2);
    char *linked_needle = NULL;
    assert(asprintf(&linked_needle, "    Details: %s", expected) > 0);
    assert(recalled && strstr(recalled, linked_needle));
    free(linked_needle); free(recalled);
    /* Exact long source queries must not broaden to a shared 1024-byte prefix. */
    char query_a[1700], query_b[1700];
    memset(query_a, 'q', 1600); strcpy(query_a + 1600, "-A%_!");
    memset(query_b, 'q', 1600); strcpy(query_b + 1600, "-B%_!");
    assert(r2_log_sensory("long_query", "same summary", "same details", query_a) > 0);
    assert(r2_log_sensory("long_query", "same summary", "same details", query_b) > 0);
    recalled = r2_sj_search(query_a, 10);
    assert(recalled && strstr(recalled, query_a) && !strstr(recalled, query_b));
    free(recalled);
    char *large = malloc(2200001);
    assert(large);
    memset(large, 'b', 2200000);
    strcpy(large + 2199985, "MULTI-MIB-END!");
    int64_t large_id = r2_log_sensory("full_record_regression",
                                    "A complete large record", large, "full.source");
    assert(large_id > 0);
    recalled = r2_log_search("MULTI-MIB-END!", 1);
    assert(recalled && strstr(recalled, large));
    free(recalled);
    recalled = r2_sj_search("MULTI-MIB-END!", 1);
    assert(recalled && strstr(recalled, large));
    assert(!strstr(recalled, "output truncated"));
    free(recalled);
    free(large);

    /* Preserve the exact turn and queue the structured archive on failure. */
    sql(connection, "CREATE TRIGGER reject_archive BEFORE INSERT ON r2_log_conversations BEGIN SELECT RAISE(FAIL,'fixture'); END;");
    sql(connection, "CREATE TRIGGER reject_speech_link BEFORE INSERT ON r2_log_links "
                    "WHEN NEW.relationship='speech_was_transcribed_for_turn' BEGIN SELECT RAISE(IGNORE); END;");
    int64_t archive = r2_log_archive_context_review("request", "original", "notes");
    assert(archive > 0);
    const int64_t duplicate_speech[] = {speech_ids[0], speech_ids[0]};
    sql(connection, "CREATE TRIGGER reject_restart_display BEFORE INSERT ON r2_log_links "
                    "WHEN NEW.relationship='media_display_was_available' BEGIN SELECT RAISE(IGNORE); END;");
    const R2LogTurnSource restart_sources[] = {{R2_LOG_TURN_DISPLAY, "fixture-restart-display"}};
    sql(connection, "CREATE TRIGGER rewrite_sample BEFORE INSERT ON r2_log_pending_turn_sources "
                    "BEGIN SELECT RAISE(IGNORE); END;");
    assert(r2_log_conversation_turn_sampled("Rejected sampled turn", "Not accepted",
        NULL, 0, NULL, 0, NULL, restart_sources, 1, R2_LOG_TURN_ARCHIVE_ONLY) == -1);
    sql(connection, "DROP TRIGGER rewrite_sample;");
    int64_t fallback = r2_log_conversation_turn_sampled(expected, reply,
        duplicate_speech, 2, &archive, 1, NULL, restart_sources, 1, R2_LOG_TURN_ARCHIVE_ONLY);
    assert(fallback > 0);
    sqlite3_stmt *st = NULL;
    assert(sqlite3_prepare_v2(connection, "SELECT instr(details,'REPLY-END!') FROM r2_log_events WHERE id=?", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 1, fallback) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW);
    assert(sqlite3_column_int(st, 0) > 200000);
    sqlite3_finalize(st);
    assert(sqlite3_prepare_v2(connection, "SELECT COUNT(*) FROM r2_log_pending_conversations WHERE event_id=?", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 1, fallback) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW);
    assert(sqlite3_column_int(st, 0) == 1);
    sqlite3_finalize(st);
    assert(sqlite3_prepare_v2(connection, "SELECT COUNT(*) FROM r2_log_pending_turn_links WHERE event_id=?", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 1, fallback) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW);
    assert(sqlite3_column_int(st, 0) == 2);
    sqlite3_finalize(st);
    assert(sqlite3_prepare_v2(connection,
        "SELECT source FROM r2_log_pending_turn_sources WHERE event_id=?", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 1, fallback) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(st, 0), "fixture-restart-display"));
    assert(sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    sql(connection, "DROP TRIGGER reject_archive; DROP TRIGGER reject_speech_link; DROP TRIGGER reject_restart_display;");
    assert(sqlite3_close(connection) == SQLITE_OK);
    connection = NULL;
    r2_sj_shutdown(); r2_log_shutdown(); r2_diary_shutdown();
    assert(r2_diary_init() == 0 && r2_log_init() == 0 && r2_sj_init() == 0);
    assert(sqlite3_open(R2_DIARY_DATABASE, &connection) == SQLITE_OK);
    verify_turn(connection, turn, expected, reply);
    verify_turn(connection, fallback, expected, reply);
    assert(r2_log_replay_conversation_archives() == 0);
    assert(sqlite3_prepare_v2(connection,
        "SELECT e.source,e.details,e.utc_time IS p.utc_time,e.local_time IS p.local_time,"
        "e.monotonic_ms IS p.monotonic_ms,e.session_id IS p.session_id "
        "FROM r2_log_links l JOIN r2_log_events p ON p.id=l.from_event_id "
        "JOIN r2_log_events e ON e.id=l.to_event_id "
        "WHERE p.id=? AND l.relationship='media_display_was_available'", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 1, fallback) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW);
    assert(!strcmp((const char *)sqlite3_column_text(st, 0), "fixture-restart-display"));
    assert(strstr((const char *)sqlite3_column_text(st, 1), "media_display=fixture-restart-display"));
    for (int i = 2; i <= 5; ++i) assert(sqlite3_column_int(st, i) == 1);
    assert(sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    assert(sqlite3_prepare_v2(connection, "SELECT COUNT(*) FROM r2_log_pending_turn_sources",
        -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 0);
    sqlite3_finalize(st);
    assert(sqlite3_prepare_v2(connection,
        "SELECT c.conversation_event_id,(SELECT COUNT(*) FROM r2_log_links "
        "WHERE from_event_id=?1 AND to_event_id=?2 AND relationship='speech_was_transcribed_for_turn'),"
        "(SELECT COUNT(*) FROM r2_log_pending_turn_links) "
        "FROM r2_log_context_reviews c WHERE c.id=?3", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 1, fallback) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 2, speech_ids[0]) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 3, archive) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int64(st, 0) == fallback);
    assert(sqlite3_column_int(st, 1) == 1 && sqlite3_column_int(st, 2) == 0);
    sqlite3_finalize(st);
    assert(sqlite3_prepare_v2(connection, "SELECT COUNT(*) FROM r2_log_pending_conversations", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) == 0);
    sqlite3_finalize(st);
    for (int i = 0; i < 3; ++i) verify_event(connection, speech_ids[i], original_sources[i], expected);
    verify_event(connection, independent_id, extra_name, expected);
    verify_visual_sources(connection);
    assert(sqlite3_prepare_v2(connection, "SELECT count(*) FROM r2_log_links WHERE from_event_id=? AND relationship='speech_was_transcribed_for_turn'", -1, &st, NULL) == SQLITE_OK);
    assert(sqlite3_bind_int64(st, 1, turn) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW);
    assert(sqlite3_column_int(st, 0) == 2);
    sqlite3_finalize(st);
    r2_ears_desktop_requested = r2_ears_recent_requested = 1;
    for (int fault = 1; fault <= 2; ++fault) {
        char *source = (char *)(uintptr_t)1;
        int64_t id = -1;
        long count = r2_sj_count();
        read_fault = fault;
        assert(!r2_ears_listen_source_cancelable(1, NULL, NULL, &source, &id));
        read_fault = 0;
        assert(!source && id == 0 && r2_sj_count() == count);
    }
    FILE *bad = fopen(text_path, "wb");
    assert(bad && fwrite("bad\0hidden", 1, 10, bad) == 10 && fclose(bad) == 0);
    r2_ears_desktop_requested = r2_ears_recent_requested = 1;
    long prior_count = r2_sj_count();
    char *no_source = (char *)(uintptr_t)1;
    int64_t no_event = -99;
    assert(r2_ears_listen_source_cancelable(1, NULL, NULL, &no_source, &no_event) == NULL);
    assert(no_source == NULL && no_event == 0 && r2_sj_count() == prior_count);
    bad = fopen(text_path, "wb");
    assert(bad && fwrite("\xc0\xaf", 1, 2, bad) == 2 && fclose(bad) == 0);
    assert(!r2_ears_listen_source_cancelable(1, NULL, NULL, &no_source, &no_event));
    assert(!no_source && no_event == 0 && r2_sj_count() == prior_count);
    /* A successful recognizer exit with a FIFO instead of a regular
     * transcript must not block or publish any fabricated speech. */
    FILE *fifo_cli = fopen(cli_path, "wb");
    assert(fifo_cli);
    assert(fputs("#!/bin/sh\nwhile [ \"$#\" -gt 0 ]; do\n"
                 "if [ \"$1\" = -of ]; then shift; out=$1; fi\nshift\ndone\n"
                 "mkfifo \"$out.txt\"\n", fifo_cli) >= 0 && fclose(fifo_cli) == 0);
    assert(!r2_ears_listen_source_cancelable(1, NULL, NULL, &no_source, &no_event));
    assert(!no_source && no_event == 0 && r2_sj_count() == prior_count);
    fixture_primary_open[1] = 0;
    r2_ears_desktop_requested = r2_ears_recent_requested = 0;
    sqlite3_close(connection);
    atomic_store(&ears_capture_running, 0); atomic_store(&ears_desktop_capture_running, 0);
    r2_ears_shutdown(ears); r2_ears_shutdown(ears_desktop); ears = ears_desktop = NULL;
    r2_sj_shutdown(); r2_log_shutdown(); r2_diary_shutdown();
    assert(unlink(text_path) == 0 && unlink(cli_path) == 0);
    free(expected); free(reply);
    puts("Complete transcripts, captured source identities, exact event links and full conversation payloads survive restart; partial text reads fail.");
    return 0;
}
