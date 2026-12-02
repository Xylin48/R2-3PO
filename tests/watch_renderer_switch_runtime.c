/* Exercise the real Watch reconciliation function at the device API boundary. */
#include "../shell.c"
#include <assert.h>

static uint64_t active_token, next_token = 1;
static unsigned long active_window, vlc_window, pid_window;
static int failed_visual_probe;
static unsigned opens, stops;
static int active_vlc, eyes_allowed = 1, manual_active;
static unsigned long publish_on_open;

int r2_is_shutting_down(void) { return 0; }
int r2_sense_auto_allowed(int which) { return which == 1 ? eyes_allowed : 1; }
int r2_vision_available(void) { return 1; }
int r2_vision_media_status(void) { return active_token || manual_active; }
int r2_vision_window_available_cancelable(unsigned long window,
                                          int (*cancelled)(void *), void *userdata)
{
    return !cancelled(userdata) && window != 0;
}
int r2_vision_select_playback_window(const long *producers, size_t count,
                                    long *pid, unsigned long *window,
                                    int (*cancelled)(void *), void *userdata)
{
    assert(cancelled && !cancelled(userdata));
    if (failed_visual_probe) return -1;
    if (*pid > 1) assert(*pid == 4321 && *window == pid_window);
    *pid = -1;
    *window = vlc_window;
    for (size_t i = 0; i < count; ++i)
        if (producers[i] == 4321) {
            *pid = producers[i];
            *window = pid_window;
        }
    return 0;
}
int r2_vision_media_watch_owns(uint64_t token) { return token && token == active_token; }

static uint64_t open_window(unsigned long window, int vlc)
{
    assert(!r2_vision_media_status() && window);
    active_window = window;
    active_vlc = vlc;
    ++opens;
    if (publish_on_open) tv_publish_video_window(publish_on_open, NULL);
    return active_token = next_token++;
}

uint64_t r2_vision_media_open_x11_for_watch_cancelable(unsigned long window, int vlc,
                                                       int (*cancelled)(void *), void *userdata)
{
    return cancelled(userdata) ? 0 : open_window(window, vlc);
}

int r2_vision_media_stop_if_watch_owned(uint64_t token)
{
    if (r2_vision_media_watch_owns(token)) {
        active_token = 0;
        active_window = 0;
        ++stops;
    }
    return 0;
}

int64_t r2_log_event(R2LogCategory category, const char *type, const char *summary,
                     const char *details, const char *source)
{
    (void)category;
    assert(type && summary && details && source);
    return 1;
}

static int input_busy[2];
static uint64_t input_owner[2];
static const char *input_source[2];

int r2_ears_watch_input_snapshot(int desktop, R2EarsWatchInput *input)
{
    *input = (R2EarsWatchInput){0};
    if (input_busy[desktop]) { errno = EBUSY; return -1; }
    input->owner = input_owner[desktop];
    input->active = input_source[desktop] != NULL;
    input->source = input->active ? strdup(input_source[desktop]) : NULL;
    assert(!input->active || input->source);
    return 0;
}

static uint64_t open_input(int desktop, const char *source,
                           int (*cancelled)(void *), void *userdata)
{
    assert(!input_busy[desktop] && !input_source[desktop] && !cancelled(userdata));
    input_source[desktop] = source;
    return input_owner[desktop] = next_token++;
}

uint64_t r2_ears_start_desktop_for_watch_cancelable(const char *monitor,
                                                   int (*cancelled)(void *), void *userdata)
{
    return open_input(1, monitor, cancelled, userdata);
}

uint64_t r2_ears_start_for_watch_cancelable(const char *source,
                                           int (*cancelled)(void *), void *userdata)
{
    return open_input(0, source, cancelled, userdata);
}

static int stop_input(int desktop, uint64_t token)
{
    assert(!input_busy[desktop] && token && token == input_owner[desktop]);
    input_owner[desktop] = 0;
    input_source[desktop] = NULL;
    return 0;
}

int r2_ears_stop_desktop_if_watch_owned(uint64_t token) { return stop_input(1, token); }
int r2_ears_stop_if_watch_owned(uint64_t token) { return stop_input(0, token); }

/* Camera ownership is distinct from the optional replacement worker token. */
static uint64_t camera_owner, capture_owner;
static int camera_open, capture_running;
static int camera_poll_count, camera_opens, camera_releases, capture_restarts;
static int camera_probes, camera_present = 1;

int r2_vision_camera_available(void)
{
    ++camera_probes;
    return camera_present && !camera_open; /* Active capture owns the device. */
}
int r2_eyes_status(void) { return camera_open; }
int r2_vision_watch_active(void) { return capture_running; }
int r2_eyes_watch_owns(uint64_t token) { return token && token == camera_owner; }
int r2_vision_watch_owns(uint64_t token) { return token && token == capture_owner; }

uint64_t r2_eyes_start_for_watch(void)
{
    assert(!camera_open);
    ++camera_opens;
    camera_open = capture_running = 1;
    return camera_owner = next_token++;
}

int r2_eyes_release_if_watch_owned(uint64_t token)
{
    if (r2_eyes_watch_owns(token)) {
        ++camera_releases;
        camera_open = capture_running = 0;
        camera_owner = capture_owner = 0;
    }
    return 0;
}

uint64_t r2_vision_watch_start_for_watch(void)
{
    assert(camera_open && camera_owner && !capture_running);
    ++capture_restarts;
    capture_running = 1;
    return capture_owner = next_token++;
}

int r2_vision_watch_stop_if_watch_owned(uint64_t token)
{
    if (r2_vision_watch_owns(token)) {
        capture_running = 0;
        capture_owner = 0;
    }
    return 0;
}

int r2_audio_discover_cancelable(R2AudioDiscovery *audio,
                                 int (*cancelled)(void *), void *userdata)
{
    (void)audio;
    assert(!cancelled(userdata));
    ++camera_poll_count;
    if (camera_poll_count == 2) {
        assert(camera_open && camera_owner && capture_running);
        /* Frame publication failed and the core worker exited. The same
         * physical camera is still open and owned by Watch. */
        capture_running = 0;
    } else if (camera_poll_count == 3) {
        assert(camera_open && camera_owner && capture_running && capture_owner);
        assert(camera_opens == 1 && camera_releases == 0 && capture_restarts == 1);
        camera_open = capture_running = 0; /* Capture observed EOF and closed Eyes. */
        camera_present = 0;
    } else if (camera_poll_count == 4) {
        assert(!camera_open && !camera_owner && camera_releases == 1);
        camera_present = 1;
    } else if (camera_poll_count == 5) {
        assert(camera_open && capture_running && camera_opens == 2);
        atomic_store(&shell_watch_stop_requested, 1);
    }
    return -1; /* Audio discovery is independent of this camera recovery. */
}

void r2_audio_discovery_free(R2AudioDiscovery *audio)
{
    (void)audio;
    assert(!"failed discovery must not be freed as a successful snapshot");
}

int r2_ears_extra_reconcile_cancelable(const R2AudioDiscovery *audio, const char *source,
                                      int (*cancelled)(void *), void *userdata)
{
    (void)audio;
    (void)source;
    (void)cancelled;
    (void)userdata;
    assert(!"audio reconciliation requires a successful snapshot");
    return -1;
}

void r2_ears_extra_stop_all(void) {}

static const char *expected_media_path;
int64_t r2_log_media_event(const char *action, const char *media_type,
                           const char *path, const char *details)
{
    assert(action && media_type && details);
    assert(expected_media_path && !strcmp(path, expected_media_path));
    return 1;
}

int main(void)
{
    ShellWatchMedia managed = {0};
    long producers[] = {7777, 4321};
    R2AudioDiscovery playback = {.desktop_playing = 1};
    R2AudioDiscovery idle = {0};
    atomic_store(&shell_watch_stop_requested, 0);
    vlc_window = 101;
    shell_watch_media_poll(&managed, 1, &playback);
    assert(managed.token && active_vlc && active_window == 101 && opens == 1);

    vlc_window = 102;
    uint64_t previous = managed.token;
    shell_watch_media_poll(&managed, 1, &playback);
    assert(managed.token && managed.token != previous && active_vlc && active_window == 102);
    shell_watch_media_poll(&managed, 1, &playback);
    assert(opens == 2 && stops == 1);

    /* Higher priority CRT publication and its explicit withdrawal do not
     * depend on the success of PulseAudio discovery. */
    tv_publish_video_window(201, NULL);
    shell_watch_media_poll(&managed, 1, NULL);
    assert(managed.token && !active_vlc && active_window == 201);
    tv_publish_video_window(0, NULL);
    shell_watch_media_poll(&managed, 1, NULL);
    assert(!managed.token && !active_token && stops == 3);

    /* If the publication changes while FFmpeg opens, abandon our old token. */
    tv_publish_video_window(202, NULL);
    publish_on_open = 203;
    shell_watch_media_poll(&managed, 1, NULL);
    assert(!managed.token && !active_token && stops == 4);
    publish_on_open = 0;
    shell_watch_media_poll(&managed, 1, NULL);
    assert(managed.token && active_window == 203);

    /* A manual takeover revokes Watch's token and survives a new candidate. */
    active_token = 0;
    manual_active = 1;
    tv_publish_video_window(204, NULL);
    shell_watch_media_poll(&managed, 1, &playback);
    assert(!managed.token && manual_active && opens == 5 && stops == 4);
    manual_active = 0;

    /* Producer window priority and a transient audio discovery failure. */
    tv_publish_video_window(0, NULL);
    pid_window = 301;
    playback.playback_producers = producers;
    playback.playback_producer_count = 2;
    shell_watch_media_poll(&managed, 1, &playback);
    assert(managed.token && !active_vlc && active_window == 301);
    shell_watch_media_poll(&managed, 1, NULL);
    assert(managed.token && active_window == 301);
    previous = managed.token;
    shell_watch_media_poll(&managed, 1, &playback);
    assert(managed.token == previous);
    failed_visual_probe = 1;
    shell_watch_media_poll(&managed, 1, &playback);
    assert(managed.token == previous && active_window == 301);
    failed_visual_probe = 0;
    eyes_allowed = 0;
    shell_watch_media_poll(&managed, 0, &playback);
    assert(!managed.token && !active_token);
    eyes_allowed = 1;
    char legacy[] = "vcr_playback_started|/tmp/old.mp4|x11=401";
    expected_media_path = "/tmp/old.mp4";
    assert(!strncmp(tv_control_media_event(legacy, 1), "OK", 2));
    assert((uint32_t)atomic_load(&tv_live_renderer) == 401);
    char render[] = "401|/tmp/tape|x11=literal.mp4";
    assert(!strncmp(tv_control_renderer(render), "OK", 2));
    uint64_t publication = atomic_load(&tv_live_renderer);
    char repeat[] = "401|/tmp/tape|x11=literal.mp4";
    assert(!strncmp(tv_control_renderer(repeat), "OK", 2));
    assert(atomic_load(&tv_live_renderer) == publication);
    shell_watch_media_poll(&managed, 1, &idle);
    assert(active_window == 401 && managed.token);
    previous = managed.token;
    char next_tape[] = "401|/tmp/next.mp4";
    assert(!strncmp(tv_control_renderer(next_tape), "OK", 2));
    assert(atomic_load(&tv_live_renderer) != publication);
    shell_watch_media_poll(&managed, 1, &idle);
    assert(active_window == 401 && managed.token && managed.token != previous);

    /* Exact-path events can contain legacy-looking text and do not claim a window. */
    publication = atomic_load(&tv_live_renderer);
    char exact[] = "vcr_playback_stopped|/tmp/tape|x11=literal.mp4";
    expected_media_path = "/tmp/tape|x11=literal.mp4";
    assert(!strncmp(tv_control_media_event(exact, 0), "OK", 2));
    assert(atomic_load(&tv_live_renderer) == publication);
    char invalid[] = "4294967296|/tmp/tape.mp4";
    assert(!strncmp(tv_control_renderer(invalid), "ERROR", 5));
    assert(atomic_load(&tv_live_renderer) == publication);
    char withdraw[] = "0";
    assert(!strncmp(tv_control_renderer(withdraw), "OK", 2));
    shell_watch_media_poll(&managed, 1, NULL);
    assert(!managed.token && !active_token);
    /* A changing renderer and desktop monitor must proceed with a busy mic.
     * Uncertain discovery preserves the established exact desktop receiver. */
    uint64_t mic = 0, desktop = 0;
    R2EarsWatchInput input;
    input_busy[0] = 1;
    assert(shell_watch_audio_input(&mic, 0, 1, "mic", NULL, &input) == -1);
    assert(!mic && !input.source);
    vlc_window = 501;
    playback.playback_producer_count = 0;
    shell_watch_media_poll(&managed, 1, &playback);
    assert(active_window == 501);
    assert(shell_watch_audio_input(&desktop, 1, 1, "monitor.a", NULL, &input) == 0);
    assert(input.active && desktop && !strcmp(input.source, "monitor.a"));
    free(input.source);
    previous = desktop;
    assert(shell_watch_audio_input(&desktop, 1, 0, NULL, NULL, &input) == 0);
    assert(desktop == previous && !strcmp(input.source, "monitor.a"));
    free(input.source);
    /* Reordering the same two live sinks must not interrupt the primary.
       A real disappearance still switches to the remaining sink. */
    R2AudioPlaybackOutput routes[] = {
        {.monitor = "monitor.b", .sink_index = 10},
        {.monitor = "monitor.a", .sink_index = 11},
    };
    R2AudioDiscovery reordered = {
        .desktop_playing = 1, .desktop_monitor = "monitor.b",
        .playback_outputs = routes, .playback_output_count = 2,
    };
    assert(shell_watch_audio_input(&desktop, 1, 1, reordered.desktop_monitor,
                                   &reordered, &input) == 0);
    assert(desktop == previous && !strcmp(input.source, "monitor.a"));
    free(input.source);
    reordered.playback_output_count = 1;

    vlc_window = 502;
    shell_watch_media_poll(&managed, 1, &playback);
    assert(active_window == 502);
    assert(shell_watch_audio_input(&desktop, 1, 1, reordered.desktop_monitor,
                                   &reordered, &input) == 0);
    assert(desktop != previous && !strcmp(input.source, "monitor.b"));
    free(input.source);
    input_owner[1] = 0; /* manual takeover */
    assert(shell_watch_audio_input(&desktop, 1, 1, "monitor.c", NULL, &input) == 0);
    assert(!desktop && !strcmp(input.source, "monitor.b"));
    free(input.source);
    input_busy[0] = 0;
    assert(shell_watch_audio_input(&mic, 0, 1, "mic", NULL, &input) == 0);
    assert(mic && !strcmp(input.source, "mic"));
    free(input.source);
    assert(shell_watch_worker(NULL) == NULL);
    assert(camera_poll_count == 5 && camera_releases == 2 && camera_probes == 3);
    assert(!camera_open && !capture_running && !camera_owner && !capture_owner);
    puts("Watch switches exact renderers, preserves manual custody, and restarts capture on an open camera.");
    return 0;
}
