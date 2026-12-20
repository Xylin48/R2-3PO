/* Real core workers, pipes, cancellation, and child reaping; synthetic pixels. */
#define main r2_program_main
#include "../r2.c"
#undef main
#include <assert.h>

int __wrap_r2_visual_is_initialized(void) { return 1; }

static const char *expected_source;
static atomic_int analysis_waiting = ATOMIC_VAR_INIT(0);
static atomic_int analysis_may_finish = ATOMIC_VAR_INIT(0);

char *__wrap_r2_visual_analyze_frame(const R2VisionFrame *frame, const char *source,
                                    const char *question)
{
    assert(expected_source && source && strcmp(source, expected_source) == 0);
    assert(frame->size == 12 && frame->data[11] == 11);
    if (question && strcmp(question, "source lifetime during analysis") == 0) {
        atomic_store(&analysis_waiting, 1);
        while (!atomic_load(&analysis_may_finish)) {
            struct timespec pause = {0, 1000000L};
            nanosleep(&pause, NULL);
        }
        if (r2_ollama_vision_request_should_abort()) return NULL;
    }
    return strdup("visual fixture result");
}

static double monotonic_seconds(void)
{
    struct timespec now;
    assert(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    return now.tv_sec + now.tv_nsec / 1000000000.0;
}

static void write_executable(const char *path, const char *text)
{
    FILE *file = fopen(path, "w");
    assert(file && fputs(text, file) >= 0);
    assert(fclose(file) == 0 && chmod(path, 0700) == 0);
}

static pid_t wait_for_child(const char *path)
{
    for (int i = 0; i < 2000; ++i) {
        FILE *file = fopen(path, "r");
        long pid = -1;
        if (file) {
            int got = fscanf(file, "%ld", &pid);
            fclose(file);
            if (got == 1 && pid > 1) return (pid_t)pid;
        }
        struct timespec pause = {0, 1000000L};
        nanosleep(&pause, NULL);
    }
    assert(!"decoder never reached its blocked state");
    return -1;
}

static void *direct_look(void *unused)
{
    (void)unused;
    return r2_vision_see("direct close");
}

static void *analyze_in_flight(void *use_media)
{
    const char *question = "source lifetime during analysis";
    return use_media ? r2_vision_media_see(question) : r2_vision_see(question);
}

static void wait_for_analysis(void)
{
    double deadline = monotonic_seconds() + 2.0;
    while (!atomic_load(&analysis_waiting)) {
        assert(monotonic_seconds() < deadline);
        struct timespec pause = {0, 1000000L};
        nanosleep(&pause, NULL);
    }
}

static void assert_reaped(pid_t child)
{
    int status;
    errno = 0;
    assert(waitpid(child, &status, WNOHANG) == -1 && errno == ECHILD);
    errno = 0;
    assert(kill(child, 0) == -1 && errno == ESRCH);
}

static int cancel_after_partial_read(void *userdata)
{
    int *checks = userdata;
    /* Before poll, after poll, then after the only available five bytes. */
    return ++*checks >= 3;
}

static void assert_no_complete_frame(R2Eyes *receiver)
{
    R2VisionFrame frame = {0};
    unsigned char output[12];
    memset(output, 0xE7, sizeof(output));
    assert(r2_eyes_get_frame(receiver, &frame) == -1);
    assert(r2_eyes_copy_frame(receiver, output, sizeof(output)) == -1);
    for (size_t i = 0; i < sizeof(output); ++i) assert(output[i] == 0xE7);
}

static int cancel_when_probe_started(void *path)
{
    return access(path, F_OK) == 0;
}

static atomic_int frame_waiting = ATOMIC_VAR_INIT(0);
static atomic_int media_frame_waiting = ATOMIC_VAR_INIT(0);
static atomic_int force_frame_timeout = ATOMIC_VAR_INIT(0);
int __real_pthread_cond_clockwait(pthread_cond_t *, pthread_mutex_t *, clockid_t,
                                  const struct timespec *);
int __wrap_pthread_cond_clockwait(pthread_cond_t *cond, pthread_mutex_t *lock,
                                 clockid_t clock_id, const struct timespec *deadline)
{
    assert(clock_id == CLOCK_MONOTONIC);
    if (cond == &media_frame_cond) {
        atomic_store(&media_frame_waiting, 1);
    } else {
        assert(cond == &vision_watch_frame_cond);
        atomic_store(&frame_waiting, 1);
        if (atomic_load(&force_frame_timeout)) return ETIMEDOUT;
    }
    return __real_pthread_cond_clockwait(cond, lock, clock_id, deadline);
}

static void *inspect_first_media_frame(void *unused)
{
    (void)unused;
    return r2_vision_media_see("Inspect the first display frame.");
}

static void wait_for_media_inspection(void)
{
    double deadline = monotonic_seconds() + 2.0;
    while (!atomic_load(&media_frame_waiting)) {
        assert(monotonic_seconds() < deadline);
        struct timespec pause = {0, 1000000L};
        nanosleep(&pause, NULL);
    }
}

static void *wait_for_first_frame(void *unused)
{
    (void)unused;
    R2VisionFrame frame;
    char *source = NULL;
    unsigned char *pixels = NULL;
    assert(r2_vision_copy_watched_frame(&frame, &source, &pixels) == -1);
    assert(!source && !pixels);
    return NULL;
}

static void check_first_frame_lifecycle(void)
{
    atomic_store(&vision_watch_running, 1);
    pthread_t waiter;
    assert(pthread_create(&waiter, NULL, wait_for_first_frame, NULL) == 0);
    while (!atomic_load(&frame_waiting)) sched_yield();
    pthread_mutex_lock(&vision_watch_frame_lock);
    ++vision_watch_session; /* replacement publishes before the old waiter runs */
    vision_watch_frame_generation = 1;
    unsigned char data = 42;
    vision_watch_latest_frame = (R2VisionFrame){.data = &data, .size = 1};
    vision_watch_latest_frame_data = &data;
    vision_watch_latest_source = "replacement";
    pthread_cond_broadcast(&vision_watch_frame_cond);
    pthread_mutex_unlock(&vision_watch_frame_lock);
    assert(pthread_join(waiter, NULL) == 0);
    vision_watch_frame_generation = 0;
    vision_watch_latest_frame = (R2VisionFrame){0};
    vision_watch_latest_frame_data = NULL;
    vision_watch_latest_source = NULL;

    atomic_store(&frame_waiting, 0);
    assert(pthread_create(&waiter, NULL, wait_for_first_frame, NULL) == 0);
    while (!atomic_load(&frame_waiting)) sched_yield();
    r2_request_shutdown();
    assert(pthread_join(waiter, NULL) == 0);
    shutting_down = 0;
    atomic_store(&force_frame_timeout, 1);
    wait_for_first_frame(NULL);
    assert(errno == ETIMEDOUT);
    atomic_store(&force_frame_timeout, 0);
    atomic_store(&vision_watch_running, 0);
}

int main(void)
{
    check_first_frame_lifecycle();
    char root[] = "/tmp/r2-visual-lifecycle-XXXXXX";
    assert(mkdtemp(root));
    char probe[PATH_MAX], decoder[PATH_MAX], ready[PATH_MAX], release[PATH_MAX];
    char xdotool[PATH_MAX], path[PATH_MAX * 2];
    assert(snprintf(probe, sizeof(probe), "%s/ffprobe", root) < (int)sizeof(probe));
    assert(snprintf(decoder, sizeof(decoder), "%s/ffmpeg", root) < (int)sizeof(decoder));
    assert(snprintf(ready, sizeof(ready), "%s/ready", root) < (int)sizeof(ready));
    assert(snprintf(release, sizeof(release), "%s/release", root) < (int)sizeof(release));
    assert(snprintf(xdotool, sizeof(xdotool), "%s/xdotool", root) < (int)sizeof(xdotool));
    write_executable(xdotool,
        "#!/bin/sh\n"
        "case \"$1\" in\n"
        "  search) echo 123 ;;\n"
        "  getwindowgeometry) printf 'WIDTH=2\\nHEIGHT=2\\n' ;;\n"
        "  getwindowname) if [ \"$2\" = 999 ]; then exec ffprobe probe-stalled; fi;\n"
        "    printf '%s\\n' \"$R2_TEST_VLC_TITLE\" ;;\n"
        "  *) exit 1 ;;\n"
        "esac\n");
    write_executable(probe,
        "#!/usr/bin/python3\n"
        "import os, signal, sys\n"
        "if sys.argv[-1] == 'probe-stalled':\n"
        "    signal.signal(signal.SIGTERM, signal.SIG_IGN)\n"
        "    with open(os.environ['R2_EYES_TEST_PID_FILE'], 'w') as f:\n"
        "        f.write(str(os.getpid()))\n"
        "    while True: signal.pause()\n"
        "print('2x2')\n"
        "if sys.argv[-1] == 'probe-failed': sys.exit(7)\n");
    write_executable(decoder,
        "#!/usr/bin/python3\n"
        "import os, signal, sys, time\n"
        "mode = sys.argv[sys.argv.index('-i') + 1]\n"
        "if '-re' in sys.argv or 'framecrc' in sys.argv:\n"
        "    assert sys.argv[sys.argv.index('-map') + 1] == '0:v:0'\n"
        "    assert sys.argv[sys.argv.index('-vf') + 1] == 'fps=10,format=rgb24'\n"
        "    assert sys.argv[sys.argv.index('-c:v') + 1] == 'rawvideo'\n"
        "if 'framecrc' in sys.argv:\n"
        "    assert '-re' not in sys.argv and sys.argv[sys.argv.index('-frames:v') + 1] == '1'\n"
        "    if mode == 'probe-stalled':\n"
        "        signal.signal(signal.SIGTERM, signal.SIG_IGN)\n"
        "        with open(os.environ['R2_EYES_TEST_PID_FILE'], 'w') as f: f.write(str(os.getpid()))\n"
        "        while True: signal.pause()\n"
        "    print('#dimensions 0: 3x2' if mode == 'rotated' else '#dimensions 0: 2x2')\n"
        "    if mode != 'probe-no-frame':\n"
        "        size = 18 if mode == 'rotated' else (13 if mode == 'probe-wrong-size' else 12)\n"
        "        print(f'0, 0, 0, 1, {size}, 0x00000000')\n"
        "    sys.exit(7 if mode == 'probe-failed' else 0)\n"
        "if '-window_id' in sys.argv:\n"
        "    assert sys.argv[sys.argv.index('-video_size') + 1] == '2x2'\n"
        "    window = sys.argv[sys.argv.index('-window_id') + 1]\n"
        "    assert window == os.getenv('R2_TEST_EXPECTED_WINDOW', '123')\n"
        "if 'v4l2' in sys.argv:\n"
        "    assert '-video_size' not in sys.argv and '-framerate' not in sys.argv\n"
        "    assert sys.argv[sys.argv.index('-vf') + 1] == 'fps=10,format=rgb24'\n"
        "    assert sys.argv[sys.argv.index('-c:v') + 1] == 'ppm' and 'image2pipe' in sys.argv\n"
        "    if mode == 'camera-invalid':\n"
        "        os.write(1, b'P6\\n4294967295 4294967295\\n255\\n'); sys.exit(0)\n"
        "    if mode == 'camera-truncated':\n"
        "        os.write(1, b'P6\\n4 2\\n255\\n' + bytes(range(5))); sys.exit(0)\n"
        "    if mode == 'camera-native':\n"
        "        os.write(1, b'P6\\n4 2\\n255\\n' + bytes(range(24)) + b'P6\\n3 2\\n255\\n' + bytes(range(18))); sys.exit(0)\n"
        "    if mode == 'camera-resume':\n"
        "        os.write(1, b'P6\\n4 2\\n255\\n' + bytes(range(24)) + b'P6\\n3')\n"
        "        with open(os.environ['R2_EYES_TEST_PID_FILE'], 'w') as f: f.write(str(os.getpid()))\n"
        "        while not os.path.exists(os.environ['R2_EYES_TEST_RELEASE']): time.sleep(.001)\n"
        "        os.write(1, b' 2\\n255\\n' + bytes(range(18))); sys.exit(0)\n"
        "    if mode == 'stalled-partial': os.write(1, b'P6\\n4 2\\n255\\n')\n"
        "if mode == 'finite':\n"
        "    os.write(1, bytes(range(24)))\n"
        "elif mode == 'rotated':\n"
        "    os.write(1, bytes(range(36)))\n"
        "elif mode == 'partial':\n"
        "    os.write(1, b'12345')\n"
        "elif mode == 'failed':\n"
        "    sys.exit(7)\n"
        "elif mode in ('resumable', 'resumable-after-frame'):\n"
        "    split = 5 if mode == 'resumable' else 17\n"
        "    end = 24 if mode == 'resumable' else 36\n"
        "    os.write(1, bytes(range(split)))\n"
        "    with open(os.environ['R2_EYES_TEST_PID_FILE'], 'w') as f:\n"
        "        f.write(str(os.getpid()))\n"
        "    while not os.path.exists(os.environ['R2_EYES_TEST_RELEASE']): time.sleep(.001)\n"
        "    os.write(1, bytes(range(split, end)))\n"
        "else:\n"
        "    signal.signal(signal.SIGTERM, signal.SIG_IGN)\n"
        "    if mode in ('stalled-partial', ':test-stall'): os.write(1, b'12345')\n"
        "    if mode.startswith('long-frame:') or mode == ':test-display': os.write(1, bytes(range(12)))\n"
        "    with open(os.environ['R2_EYES_TEST_PID_FILE'], 'w') as f:\n"
        "        f.write(str(os.getpid()))\n"
        "    if mode == 'wait-for-first-frame':\n"
        "        while not os.path.exists(os.environ['R2_EYES_TEST_RELEASE']): time.sleep(.001)\n"
        "        os.write(1, bytes(range(12)))\n"
        "    while True: signal.pause()\n");
    const char *original = getenv("PATH");
    assert(snprintf(path, sizeof(path), "%s:%s", root,
                    original ? original : "/usr/bin") < (int)sizeof(path));
    assert(setenv("PATH", path, 1) == 0);
    assert(setenv("R2_EYES_TEST_PID_FILE", ready, 1) == 0);
    assert(setenv("R2_EYES_TEST_RELEASE", release, 1) == 0);
    assert(unsetenv("DISPLAY") == 0);
    core_initialized = 1;
    shutting_down = 0;
    assert(r2_eyes_init(&eyes) == 0);

    /* Opening has a bounded metadata budget even before a capture worker can
     * exist. An exit error cannot legitimize plausible dimensions either. */
    double start = monotonic_seconds();
    assert(r2_eyes_open_file(eyes, "probe-stalled") == -1);
    assert(monotonic_seconds() - start < 7.0 && !r2_eyes_is_open(eyes));
    pid_t child = wait_for_child(ready);
    assert_reaped(child);
    assert(unlink(ready) == 0);
    assert(r2_eyes_open_file(eyes, "probe-failed") == -1);
    assert(r2_eyes_open_file(eyes, "probe-no-frame") == -1);
    assert(r2_eyes_open_file(eyes, "probe-wrong-size") == -1);

    /* The actual decoded geometry can differ from coded metadata. */
    assert(r2_eyes_open_file(eyes, "rotated") == 0);
    R2VideoFormat rotated_format = {0};
    assert(r2_eyes_get_format(eyes, &rotated_format) == 0);
    assert(rotated_format.width == 3 && rotated_format.height == 2 &&
           rotated_format.stride == 9);
    for (size_t i = 0; i < 2; ++i) {
        R2VisionFrame rotated_frame = {0};
        assert(r2_eyes_capture(eyes) == 1);
        assert(r2_eyes_get_frame(eyes, &rotated_frame) == 0 &&
               rotated_frame.size == 18 && rotated_frame.format.width == 3);
        for (size_t j = 0; j < 18; ++j)
            assert(rotated_frame.data[j] == i * 18 + j);
    }
    assert(r2_eyes_capture(eyes) == 0 && !r2_eyes_is_open(eyes));

    /* Closing Eyes also cancels a deliberate direct read with no Watch worker. */
    assert(r2_eyes_open_file(eyes, "stalled") == 0);
    child = wait_for_child(ready);
    pthread_t look;
    assert(pthread_create(&look, NULL, direct_look, NULL) == 0);
    double lock_deadline = monotonic_seconds() + 2.0;
    for (;;) {
        int rc = pthread_mutex_trylock(&visual_capture_lock);
        if (rc == EBUSY) break;
        assert(rc == 0 && monotonic_seconds() < lock_deadline);
        pthread_mutex_unlock(&visual_capture_lock);
        struct timespec pause = {0, 1000000L};
        nanosleep(&pause, NULL);
    }
    start = monotonic_seconds();
    assert(r2_vision_close() == 0 && monotonic_seconds() - start < 2.0);
    void *look_result = NULL;
    assert(pthread_join(look, &look_result) == 0 && !look_result);
    assert_reaped(child);
    assert(!r2_sense_auto_allowed(1) && !r2_eyes_status());
    assert(r2_eyes_start_for_watch() == 0);
    assert(unlink(ready) == 0);
    r2_sense_set_auto_allowed(1, 1);

    /* Stop must wake a worker blocked before its first complete frame. */
    assert(r2_eyes_open_file(eyes, "stalled") == 0);
    assert(r2_vision_watch_start() == 0);
    child = wait_for_child(ready);
    start = monotonic_seconds();
    assert(r2_vision_watch_stop() == 0);
    assert(monotonic_seconds() - start < 2.0);
    assert(!r2_vision_watch_active() && r2_eyes_is_open(eyes));
    assert(kill(child, 0) == 0); /* Worker stop alone preserves the source owner. */
    assert(r2_eyes_release_source() == 0);
    assert(!r2_eyes_is_open(eyes));
    assert_reaped(child);
    assert(unlink(ready) == 0);

    /* Cancellation must preserve the manually owned stream and the incomplete
     * frame, so resuming cannot shift all subsequent RGB pixels by five bytes. */
    assert(r2_eyes_open_file(eyes, "resumable") == 0);
    child = wait_for_child(ready);
    assert_no_complete_frame(eyes);
    int checks = 0;
    assert(r2_eyes_capture_cancelable(eyes, cancel_after_partial_read, &checks) == -1);
    assert(errno == ECANCELED && r2_eyes_is_open(eyes));
    assert_no_complete_frame(eyes);
    FILE *release_file = fopen(release, "w");
    assert(release_file && fclose(release_file) == 0);
    for (unsigned frame_index = 0; frame_index < 2; ++frame_index) {
        assert(r2_eyes_capture(eyes) == 1);
        R2VisionFrame frame = {0};
        assert(r2_eyes_get_frame(eyes, &frame) == 0 && frame.size == 12);
        for (size_t i = 0; i < frame.size; ++i)
            assert(frame.data[i] == frame_index * 12 + i);
    }
    assert(r2_eyes_capture(eyes) == 0 && !r2_eyes_is_open(eyes));
    assert_reaped(child);
    assert(unlink(ready) == 0 && unlink(release) == 0);

    /* A partial next frame must not be exposed with the previous frame's
     * valid metadata after it overwrites part of the shared pixel buffer. */
    assert(r2_eyes_open_file(eyes, "resumable-after-frame") == 0);
    child = wait_for_child(ready);
    assert(r2_eyes_capture(eyes) == 1);
    R2VisionFrame prior = {0};
    assert(r2_eyes_get_frame(eyes, &prior) == 0 && prior.frame_number == 1);
    checks = 0;
    assert(r2_eyes_capture_cancelable(eyes, cancel_after_partial_read, &checks) == -1);
    assert(errno == ECANCELED && r2_eyes_is_open(eyes));
    assert_no_complete_frame(eyes);
    release_file = fopen(release, "w");
    assert(release_file && fclose(release_file) == 0);
    for (unsigned frame_index = 1; frame_index < 3; ++frame_index) {
        assert(r2_eyes_capture(eyes) == 1);
        R2VisionFrame frame = {0};
        assert(r2_eyes_get_frame(eyes, &frame) == 0 && frame.size == 12);
        assert(frame.frame_number == frame_index + 1);
        for (size_t i = 0; i < frame.size; ++i)
            assert(frame.data[i] == frame_index * 12 + i);
    }
    assert(r2_eyes_capture(eyes) == 0 && !r2_eyes_is_open(eyes));
    assert_reaped(child);
    assert(unlink(ready) == 0 && unlink(release) == 0);

    /* Discovery can attach to a pre-opened camera, but a manual start adopts
     * the worker and revokes its claim without replacing or stopping it. */
    assert(r2_eyes_open_file(eyes, "stalled") == 0);
    uint64_t old_token = r2_vision_watch_start_for_watch();
    assert(old_token && r2_vision_watch_owns(old_token));
    child = wait_for_child(ready);
    assert(r2_vision_watch_start() == 0);
    assert(!r2_vision_watch_owns(old_token));
    assert(r2_vision_watch_start_for_watch() == 0);
    assert(r2_vision_watch_stop_if_watch_owned(old_token) == 0);
    assert(r2_vision_watch_active() && kill(child, 0) == 0);
    assert(r2_vision_watch_stop() == 0);
    assert(r2_eyes_is_open(eyes));
    assert(r2_eyes_release_source() == 0);
    assert_reaped(child);
    assert(unlink(ready) == 0);

    /* A stale cleanup also cannot stop the next independently opened worker. */
    assert(r2_eyes_open_file(eyes, "stalled") == 0);
    uint64_t new_token = r2_vision_watch_start_for_watch();
    assert(new_token && new_token != old_token && r2_vision_watch_owns(new_token));
    child = wait_for_child(ready);
    assert(r2_vision_watch_stop_if_watch_owned(old_token) == 0);
    assert(r2_vision_watch_active() && kill(child, 0) == 0);
    assert(r2_vision_watch_stop_if_watch_owned(new_token) == 0);
    assert(!r2_vision_watch_active() && !r2_vision_watch_owns(new_token));
    assert(r2_eyes_is_open(eyes));
    assert(r2_eyes_release_source() == 0);
    assert_reaped(child);
    assert(unlink(ready) == 0);

    /* Separate media has the same contract, including a partial frame. */
    assert(r2_vision_open_file("stalled-partial") == 0);
    child = wait_for_child(ready);
    assert(r2_vision_media_set_attention(1) == 0);
    assert(pthread_create(&look, NULL, inspect_first_media_frame, NULL) == 0);
    wait_for_media_inspection();
    start = monotonic_seconds();
    assert(r2_vision_media_stop() == 0);
    assert(pthread_join(look, &look_result) == 0 && !look_result);
    assert(monotonic_seconds() - start < 2.0);
    assert(!r2_vision_media_status() && !r2_vision_media_attention_status());
    assert_reaped(child);
    assert(unlink(ready) == 0);

    /* A single deliberate inspection can wait for a complete first frame. */
    expected_source = "wait-for-first-frame";
    atomic_store(&media_frame_waiting, 0);
    assert(r2_vision_open_file(expected_source) == 0);
    child = wait_for_child(ready);
    assert(pthread_create(&look, NULL, inspect_first_media_frame, NULL) == 0);
    wait_for_media_inspection();
    release_file = fopen(release, "w");
    assert(release_file && fclose(release_file) == 0);
    assert(pthread_join(look, &look_result) == 0 && look_result);
    assert(!strcmp(look_result, "visual fixture result"));
    free(look_result);
    assert(!r2_vision_media_attention_status());
    assert(r2_vision_media_stop() == 0);
    assert_reaped(child);
    assert(unlink(ready) == 0 && unlink(release) == 0);

    /* Restart yields exact complete frames, then clean EOF, without stale data. */
    assert(r2_eyes_open_file(eyes, "finite") == 0);
    for (unsigned frame_index = 0; frame_index < 2; ++frame_index) {
        assert(r2_eyes_capture(eyes) == 1);
        R2VisionFrame frame = {0};
        assert(r2_eyes_get_frame(eyes, &frame) == 0 && frame.size == 12);
        for (size_t i = 0; i < frame.size; ++i)
            assert(frame.data[i] == frame_index * 12 + i);
    }
    assert(r2_eyes_capture(eyes) == 0 && !r2_eyes_is_open(eyes));
    assert(r2_eyes_open_file(eyes, "partial") == 0);
    assert(r2_eyes_capture(eyes) == -1 && !r2_eyes_is_open(eyes));
    assert(r2_eyes_open_file(eyes, "failed") == 0);
    assert(r2_eyes_capture(eyes) == -1 && !r2_eyes_is_open(eyes));

    /* Use the public capture and attention paths with names sharing a long
     * prefix. The matching source must accompany the actual copied pixels. */
    char camera_source[1700], media_source[1700];
    memset(camera_source, 's', sizeof(camera_source));
    memcpy(camera_source, "long-frame:", 11);
    memcpy(camera_source + sizeof(camera_source) - sizeof(" camera"), " camera", sizeof(" camera"));
    memcpy(media_source, camera_source, sizeof(media_source));
    memcpy(media_source + sizeof(media_source) - sizeof(" media\n"), " media\n", sizeof(" media\n"));

    assert(r2_eyes_open_file(eyes, camera_source) == 0);
    R2VisionEvent legacy = {0};
    assert(r2_eyes_get_event(eyes, &legacy) == -1 && errno == EOVERFLOW);
    char *saved_source = r2_eyes_copy_source(eyes);
    assert(saved_source && strcmp(saved_source, camera_source) == 0);
    expected_source = camera_source;
    char *observation = r2_vision_see("direct source");
    assert(observation);
    free(observation);
    child = wait_for_child(ready);
    assert(r2_eyes_release_source() == 0);
    assert_reaped(child);
    assert(unlink(ready) == 0);
    assert(strcmp(saved_source, camera_source) == 0);
    free(saved_source);

    assert(r2_eyes_open_file(eyes, camera_source) == 0);
    child = wait_for_child(ready);
    assert(pthread_create(&look, NULL, analyze_in_flight, NULL) == 0);
    wait_for_analysis();
    assert(r2_eyes_release_source() == 0);
    atomic_store(&analysis_may_finish, 1);
    assert(pthread_join(look, &look_result) == 0 && !look_result);
    assert_reaped(child);
    assert(unlink(ready) == 0);

    assert(r2_eyes_open_file(eyes, camera_source) == 0);
    assert(r2_vision_watch_start() == 0);
    child = wait_for_child(ready);
    observation = r2_vision_see("watched source");
    assert(observation);
    free(observation);
    assert(r2_eyes_release_source() == 0);
    assert_reaped(child);
    assert(unlink(ready) == 0);

    assert(setenv("DISPLAY", ":test-display", 1) == 0);
    assert(setenv("R2_TEST_VLC_TITLE", media_source, 1) == 0);
    assert(setenv("R2_TEST_EXPECTED_WINDOW", "456", 1) == 0);
    assert(r2_vision_media_open_x11_for_watch_cancelable(999, 1,
                                                        cancel_when_probe_started, ready) == 0);
    assert(!r2_vision_media_status() && !r2_vision_media_attention_status());
    child = wait_for_child(ready);
    assert_reaped(child);
    assert(unlink(ready) == 0);
    uint64_t vlc_token = r2_vision_media_open_vlc_window_for_watch(456);
    assert(vlc_token && r2_vision_media_watch_owns(vlc_token));
    child = wait_for_child(ready);
    expected_source = media_source;
    observation = NULL;
    for (int i = 0; i < 2000 && !observation; ++i) {
        observation = r2_vision_media_see("long VLC source");
        if (!observation) {
            struct timespec pause = {0, 1000000L};
            nanosleep(&pause, NULL);
        }
    }
    assert(observation);
    free(observation);
    int media_flag = 1;
    atomic_store(&analysis_waiting, 0);
    atomic_store(&analysis_may_finish, 0);
    assert(pthread_create(&look, NULL, analyze_in_flight, &media_flag) == 0);
    wait_for_analysis();
    assert(r2_eyes_release_source() == 0);
    atomic_store(&analysis_may_finish, 1);
    assert(pthread_join(look, &look_result) == 0 && look_result);
    free(look_result);
    atomic_store(&analysis_waiting, 0);
    atomic_store(&analysis_may_finish, 0);
    assert(pthread_create(&look, NULL, analyze_in_flight, &media_flag) == 0);
    wait_for_analysis();
    assert(r2_vision_media_stop() == 0);
    atomic_store(&analysis_may_finish, 1);
    assert(pthread_join(look, &look_result) == 0 && !look_result);
    assert_reaped(child);
    assert(unlink(ready) == 0);
    assert(unsetenv("DISPLAY") == 0);
    assert(unsetenv("R2_TEST_EXPECTED_WINDOW") == 0);

    /* A manual file can end before Watch discovers a separate display.
     * Its ended worker must be joined and its old focus must expire. */
    assert(r2_vision_open_file("resumable-after-frame") == 0);
    child = wait_for_child(ready);
    assert(r2_vision_media_set_attention(1) == 0);
    release_file = fopen(release, "w");
    assert(release_file && fclose(release_file) == 0);
    for (int i = 0; i < 2000 && r2_vision_media_status(); ++i) {
        struct timespec pause = {0, 1000000L};
        nanosleep(&pause, NULL);
    }
    assert(!r2_vision_media_status());
    assert(!atomic_load(&media_attention_selected));
    assert(r2_vision_media_set_attention(1) == -1);
    assert_reaped(child);
    assert(unlink(ready) == 0 && unlink(release) == 0);
    assert(setenv("DISPLAY", ":test-display", 1) == 0);
    uint64_t replacement = r2_vision_media_open_window_for_watch(123);
    assert(replacement && r2_vision_media_watch_owns(replacement));
    child = wait_for_child(ready);
    assert(r2_vision_media_status() && !r2_vision_media_attention_status());
    assert(r2_vision_media_stop_if_watch_owned(replacement) == 0);
    assert_reaped(child);
    assert(unlink(ready) == 0 && unsetenv("DISPLAY") == 0);

    /* A live window can remain discoverable while FFmpeg stops writing.
     * Do not publish incomplete pixels or carry its focus into recovery. */
    assert(setenv("DISPLAY", ":test-stall", 1) == 0);
    uint64_t stalled = r2_vision_media_open_window_for_watch(123);
    assert(stalled && stalled != replacement);
    child = wait_for_child(ready);
    assert(r2_vision_media_set_attention(1) == 0);
    start = monotonic_seconds();
    while (r2_vision_media_status() && monotonic_seconds() - start < 7.0) {
        struct timespec pause = {0, 1000000L};
        nanosleep(&pause, NULL);
    }
    assert(!r2_vision_media_status());
    assert(r2_vision_media_stop_if_watch_owned(stalled) == 0);
    assert(!atomic_load(&media_attention_selected));
    assert_no_complete_frame(media_eyes);
    assert_reaped(child);
    assert(unlink(ready) == 0);

    assert(setenv("DISPLAY", ":test-display", 1) == 0);
    replacement = r2_vision_media_open_window_for_watch(123);
    assert(replacement && replacement != stalled);
    child = wait_for_child(ready);
    assert(r2_vision_media_stop_if_watch_owned(stalled) == 0);
    assert(r2_vision_media_watch_owns(replacement) && !r2_vision_media_attention_status());
    expected_source = "video rendering window 123";
    observation = NULL;
    start = monotonic_seconds();
    while (!observation && monotonic_seconds() - start < 2.0) {
        observation = r2_vision_media_see("recovered window");
        if (!observation) {
            struct timespec pause = {0, 1000000L};
            nanosleep(&pause, NULL);
        }
    }
    assert(observation);
    free(observation);
    assert(r2_vision_media_stop_if_watch_owned(replacement) == 0);
    assert_reaped(child);
    assert(unlink(ready) == 0 && unsetenv("DISPLAY") == 0);

    /* Camera geometry and frame boundaries come from the same decoder.
       Do not assume a 640x480 raw stream or a fixed device frame rate. */
    assert(r2_eyes_open_device(eyes, "camera-invalid") == -1 && !r2_eyes_is_open(eyes));
    assert(r2_eyes_open_device(eyes, "camera-truncated") == 0);
    assert(r2_eyes_capture(eyes) == -1 && errno == EPROTO && !r2_eyes_is_open(eyes));
    assert_no_complete_frame(eyes);
    assert(r2_eyes_open_device(eyes, "camera-native") == 0);
    R2VideoFormat camera_format = {0};
    assert(r2_eyes_get_format(eyes, &camera_format) == 0 && camera_format.width == 4 &&
           camera_format.height == 2 && camera_format.stride == 12);
    assert_no_complete_frame(eyes);
    for (unsigned i = 0; i < 2; ++i) {
        R2VisionFrame frame = {0};
        assert(r2_eyes_capture(eyes) == 1 && r2_eyes_get_frame(eyes, &frame) == 0);
        assert(frame.format.width == 4-i && frame.format.height == 2 &&
               frame.size == (4-i)*6 && frame.frame_number == i+1);
        for (size_t j = 0; j < frame.size; ++j) assert(frame.data[j] == j);
    }
    assert(r2_eyes_capture(eyes) == 0 && !r2_eyes_is_open(eyes));

    assert(r2_eyes_open_device(eyes, "camera-resume") == 0);
    child = wait_for_child(ready);
    assert(r2_eyes_capture(eyes) == 1);
    checks = 0;
    assert(r2_eyes_capture_cancelable(eyes, cancel_after_partial_read, &checks) == -1);
    assert(errno == ECANCELED && r2_eyes_is_open(eyes));
    assert_no_complete_frame(eyes);
    release_file = fopen(release, "w");
    assert(release_file && fclose(release_file) == 0);
    R2VisionFrame resumed_camera = {0};
    assert(r2_eyes_capture(eyes) == 1 && r2_eyes_get_frame(eyes, &resumed_camera) == 0);
    assert(resumed_camera.size == 18 && resumed_camera.format.width == 3);
    for (size_t j = 0; j < resumed_camera.size; ++j) assert(resumed_camera.data[j] == j);
    assert(r2_eyes_capture(eyes) == 0 && !r2_eyes_is_open(eyes));
    assert_reaped(child);
    assert(unlink(ready) == 0 && unlink(release) == 0);

    /* A synchronous reader uses the same live recovery and error contract. */
    assert(r2_eyes_open_device(eyes, "stalled-partial") == 0);
    child = wait_for_child(ready);
    start = monotonic_seconds();
    assert(r2_eyes_capture(eyes) == -1 && errno == ETIMEDOUT);
    assert(monotonic_seconds() - start < 7.0 && !r2_eyes_is_open(eyes));
    assert_no_complete_frame(eyes);
    assert_reaped(child);
    assert(unlink(ready) == 0);

    r2_eyes_shutdown(media_eyes);
    media_eyes = NULL;
    r2_eyes_shutdown(eyes);
    eyes = NULL;
    core_initialized = 0;
    assert(unlink(probe) == 0 && unlink(decoder) == 0 && unlink(xdotool) == 0 && rmdir(root) == 0);
    puts("Visual cancellation, live stall recovery, exact worker ownership, complete frames, child reaping and full source identity passed.");
    return 0;
}
