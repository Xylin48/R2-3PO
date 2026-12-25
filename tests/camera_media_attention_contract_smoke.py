#!/usr/bin/env python3
"""R2's camera is his eyesight; a playing video is an auxiliary observed display."""
from pathlib import Path
p = Path(__file__).resolve().parents[1]
core = (p / "r2.c").read_text()
eyes = (p / "Eyes.c").read_text()
shell = (p / "shell.c").read_text()
header = (p / "r2.h").read_text()
log = (p / "Log.c").read_text()
for api in ("r2_vision_media_open_window", "r2_vision_media_stop",
            "r2_vision_media_see", "r2_vision_media_status",
            "r2_eyes_release_source", "r2_sense_auto_allowed",
            "r2_sense_set_auto_allowed"):
    assert api in core and api in header, api
assert "static R2Eyes *eyes = NULL;" in core
assert "static R2Eyes *media_eyes = NULL;" in core
assert "static void *r2_media_capture_worker(void *unused)" in core
media = core[core.index("static void *r2_media_capture_worker("):
             core.index("/* Capture and inference are separate workers.")]
assert "r2_eyes_capture_cancelable(media_eyes, r2_vision_capture_cancelled," in media
assert "media_latest_frame" in media and "media_latest_source" in media
assert "r2_vision_analyze_snapshot" in media[media.index("char *r2_vision_media_see("):]
assert "r2_vision_analyze_snapshot" not in media[:media.index("char *r2_vision_media_see(")]
assert "media_visual_change_notice" in media
assert "r2_eyes_set_auxiliary(media_eyes, 1)" in media
assert "int auxiliary_display;" in eyes
capture = eyes[eyes.index("int r2_eyes_capture("):eyes.index("   FRAME ACCESS")]
assert (
    "if (!eyes->auxiliary_display && eyes->preview_session &&\n"
    "        eyes->preview_session == r2_eyes_preview_session()) {\n"
    "        r2_vwebcam_publish_frame(eyes);"
) in capture
assert "if (!eyes->auxiliary_display) r2_vwebcam_stop_viewer()" in eyes

camera = core[core.index("static void *vision_watch_capture_worker("):
              core.index("static char *r2_vision_current_frame_base64(R2VisionRequestSource *captured_origin)", core.index("static void *vision_watch_capture_worker("))]
assert "r2_eyes_capture_cancelable(eyes, r2_vision_capture_cancelled," in camera
assert "camera_visual_change_notice" in camera
assert "r2_vision_analyze_snapshot" not in camera
current_frame = core[core.index("static char *r2_vision_current_frame_base64(R2VisionRequestSource *captured_origin)\n{"):
                     core.index("static void *vision_watch_worker(")]
assert "r2_eyes_capture_cancelable(eyes, r2_vision_direct_cancelled," in current_frame
assert "r2_eyes_capture_cancelable(media_eyes, r2_vision_capture_cancelled," not in current_frame

worker = shell[shell.index("static void shell_watch_media_poll("):
               shell.index("static void shell_watch_start(void)")]
assert "uint64_t managed_camera = 0;" in worker
assert "ShellWatchMedia managed_media = {0};" in worker
assert "r2_eyes_start_for_watch()" in worker
assert "r2_vision_media_open_x11_for_watch_cancelable(" in worker
assert "r2_vision_media_stop_if_watch_owned(managed_media.token)" in worker
assert "r2_eyes_release_if_watch_owned(managed_camera)" in worker
assert "r2_eyes_stop()" not in worker, "auto source loss cannot imply chosen closure"
assert "r2_sense_auto_allowed(1)" in worker
assert "r2_sense_auto_allowed(desktop ? 3 : 2)" in worker
# A visual question cannot undo R2's explicit decision to close Eyes.
assert "(query_requested_live_sources(query) & R2_LIVE_CAMERA) && atomic_load(&eyes_auto_allowed)" in core
camera_analysis = core[core.index("static char *vision_analyze_current_frame(const char *question, int open_camera)\n{"):
                       core.index("char *r2_vision_see(const char *question)")]
assert "!atomic_load(&eyes_auto_allowed)" in camera_analysis
assert "r2_eyes_open_window(eyes," not in core, "media must not replace camera"
assert "r2_eyes_open_vlc(eyes)" not in core
assert "r2_eyes_open_file(eyes," not in core

# A deliberate camera look shares the continuous worker's published frame.
# It cannot steal an extra frame from the same FFmpeg pipe while Watch reads.
explicit_look = core[core.index("static char *vision_analyze_current_frame(const char *question, int open_camera)\n{"):
                     core.index("char *r2_vision_see(const char *question)")]
assert "if (atomic_load(&vision_watch_running))" in explicit_look
assert "r2_vision_copy_watched_frame(&frame, &source, &frame_copy)" in explicit_look
assert explicit_look.index("r2_eyes_capture_cancelable(eyes, r2_vision_direct_cancelled,") > explicit_look.index("} else {")  # direct fallback only
snapshot = core[core.index("static int r2_vision_copy_watched_frame(R2VisionFrame *frame,\n"):
                core.index("static void *vision_watch_capture_worker(void *unused)")]
assert "pthread_mutex_lock(&vision_watch_frame_lock)" in snapshot
assert "memcpy(copy, vision_watch_latest_frame_data," in snapshot
assert "r2_eyes_open_x11_cancelable(media_eyes, window, kind == 2," in media

tool = core[core.index("/* Decisions to open/close sensors override Watch discovery. */"):
            core.index("/* Deliberate hearing is an action")]
assert 'extract_marker(reply, "[SENSE]"' in tool
assert 'extract_marker(reply, "[MEDIA_SEE]"' in tool
assert "r2_process_media_see_request" in tool
diary_start = core.index("static void *autonomous_thinking(void *arg)\n{")
diary_end = core.index("ollama_autonomous_sensory_input = previous_sensory_input;", diary_start)
diary = core[diary_start:diary_end]
for name in ("[SENSE]", "[MEDIA_SEE]", "[EARS_LISTEN]"):
    assert name in diary
assert "r2_process_sense_request" in diary
assert "r2_process_media_see_request" in diary
shutdown = core[core.index("void r2_shutdown(void)"): ]
assert "r2_vision_media_stop();" in shutdown
assert "r2_eyes_shutdown(media_eyes);" in shutdown
assert "r2_eyes_shutdown(eyes);" in shutdown
# E041 moves the durable source association into the Life Log owner.
# Check the original source capture, handoff and event/edge semantics.
sampled = core[core.index("static R2TurnSources r2_capture_turn_sources(void)"):
               core.index("static void r2_release_turn_sources(")]
assert "pthread_mutex_lock(&media_frame_lock);" in sampled
assert "atomic_load(&media_capture_running) && media_latest_frame.data &&" in sampled
assert "media_latest_frame.size && media_latest_source" in sampled
assert "sources.display_source = strdup(media_latest_source);" in sampled
assert sampled.index("pthread_mutex_lock(&media_frame_lock);") < sampled.index(
    "sources.display_source = strdup(media_latest_source);") < sampled.index(
    "pthread_mutex_unlock(&media_frame_lock);")
submit = core[core.index("static int64_t r2_log_sampled_turn("):
              core.index("static char *r2_talk_impl(", core.index("static int64_t r2_log_sampled_turn("))]
assert "sources->display_source && *sources->display_source" in submit
assert "(R2LogTurnSource){R2_LOG_TURN_DISPLAY, sources->display_source}" in submit
assert "r2_log_conversation_turn_sampled(user, reply" in submit
assert "snapshots, count, disposition" in submit
assert core.index("R2TurnSources turn_sources = r2_capture_turn_sources();") < core.index(
    "int64_t turn_event_id = r2_log_sampled_turn(message, reply_text,") < core.index(
    "r2_release_turn_sources(&turn_sources);")
display = log[log.index("if (d->kind == R2_LOG_TURN_DISPLAY) {"):
              log.index("const char *origin, *route, *availability;")]
assert '*type = "conversation_with_media_display_available";' in display
assert '*relationship = "media_display_was_available";' in display
assert '"sampled_at=turn_finalization\\n"' in display
assert "display_available=1; attended=not_established; interpreted=not_established" in display
assert "turn, d->source" in display
assert "closed senses remain closed" in core.lower()
print("Primary Eyes, auxiliary video, raw change awareness and voluntary sensor decisions passed.")
