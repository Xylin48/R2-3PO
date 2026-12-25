#!/usr/bin/env python3
"""Chosen media focus translates independently captured camera and display frames for Llama."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
core = (root / "r2.c").read_text(encoding="utf-8")
header = (root / "r2.h").read_text(encoding="utf-8")
shell = (root / "shell.c").read_text(encoding="utf-8")

for api in ("r2_vision_media_attention_status", "r2_vision_media_set_attention"):
    assert f"int {api}(" in core
    assert f"int {api}(" in header

assert "static atomic_int media_attention_selected = ATOMIC_VAR_INIT(0);" in core
focus = core[core.index("int r2_vision_media_attention_status(void)"):
             core.index("/* Capture and inference are separate workers.")]
assert "atomic_load(&media_attention_selected) != selected" in focus
assert focus.index("atomic_fetch_add(&media_attention_revision, 1)") < focus.index(
    "atomic_store(&media_attention_selected, selected)"
)
assert "!atomic_load(&eyes_auto_allowed)" in focus
assert "r2_log_sensory(\"media_attention_selected\"" in focus
assert "r2_log_sensory(\"media_attention_released\"" in focus
assert "r2_vision_media_status() ? 1 : 0;" in focus
media_stop = core[core.index("static int r2_vision_media_stop_locked(void)"):
                  core.index("int r2_vision_media_stop(void)")]
assert "r2_vision_media_end_capture();" in media_stop
assert "media_attention_source_lost" in core
assert "r2_eyes_close(media_eyes)" in media_stop
assert "r2_eyes_close(eyes)" not in media_stop

# Automatic discovery and continuous raw capture never choose R2's attention.
watch = shell[shell.index("static void *shell_watch_worker(void *unused)"):
              shell.index("static void shell_watch_start(void)")]
capture = core[core.index("static void *r2_media_capture_worker(void *unused)"):
               core.index("static int r2_vision_media_stop_locked(void)")]
assert "r2_vision_media_set_attention(" not in watch
assert "r2_vision_media_set_attention(" not in capture
assert "r2_visual_analyze_frame(" not in capture

# Deliberate current-turn focus is a separate action from a one-off frame look.
tool = core[core.index("/* R2 may choose to watch for subsequent model turns."):
            core.index("/* Deliberate hearing is an action")]
assert 'extract_marker(reply, "[MEDIA_FOCUS]"' in tool
assert "r2_process_media_focus_request(trim(request))" in tool
assert 'extract_marker(reply, "[MEDIA_SEE]"' in tool

media = core[core.index("static char *r2_vision_media_current_frame_base64(R2VisionRequestSource *captured_origin)\n{"):
             core.index("/* Capture and inference are separate workers.")]
assert "pthread_mutex_lock(&media_frame_lock)" in media
assert "memcpy(copy, frame.data, frame.size)" in media
assert "r2_vision_encode_snapshot(&frame, &origin)" in media
assert "r2_visual_analyze_frame(" not in media
assert "!r2_vision_media_attention_status()" in media

serializer = core[core.index("static int ollama_json_append_message("):
                  core.index("typedef struct {", core.index("static int ollama_json_append_message("))]
assert "const char *media_image_base64" in serializer
assert "const char *sources[2] = {image_base64, media_image_base64};" in serializer
assert 'json_object_object_add(message, "images", images) != 0' in serializer
assert "(media_image_base64 && *media_image_base64)" in serializer
assert "CURRENT IMAGE SOURCE MAP:" in serializer
assert "No camera frame is attached." in serializer

turn = core[core.index("size_t ordered_count = r2_order_inference_messages("):
            core.index("free(message_order);", core.index("size_t ordered_count = r2_order_inference_messages("))]
assert "owned_image = r2_vision_current_frame_base64(&camera)" in turn
assert "if (atomic_load(&media_attention_selected))" in turn
assert "owned_media_image = r2_vision_media_current_frame_base64(&media)" in turn
assert '"CAMERA", owned_image, camera_description, &camera' in turn
assert '"MEDIA DISPLAY", owned_media_image, media_description, &media' in turn
# The budgeted content length may change only when a verified archive
# duplicate is removed; both image arguments must still be absent.
assert "size_t content_length = limits[i];" in turn
assert "if (overlap && content == overlap->original_section &&" in turn
assert "content_length == strlen(content) &&" in turn
assert "!(bound_complete && i == bound_pair.cue)" in turn
assert "content = overlap->section_without_duplicate;" in turn
assert "arr, role, content, content_length, NULL, NULL);" in turn
assert 'r2_visual_describe_encoded_frame(' in core
assert "r2_vision_request_source_changed()" in core
assert "vision_request_source = origin;" in core
assert "vision_request_source = previous_origin;" in core
assert "CURRENT %s VISUAL INPUT: a frame was captured but visual interpretation" in core
assert "free(owned_media_image);" in turn and "free(owned_image);" in turn

diary_start = core.index("static void *autonomous_thinking(void *arg)\n{")
diary_end = core.index("ollama_autonomous_sensory_input = previous_sensory_input;", diary_start)
diary = core[diary_start:diary_end]
assert "r2_reflection_action(decision, &marker)" in diary
assert 'extract_marker(decision, marker, "\\n", &position)' in diary
assert 'else if (!strcmp(marker, "[MEDIA_FOCUS]"))' in diary
assert "r2_process_media_focus_request(trim(request))" in diary
assert "free(request);" in diary
assert diary.index("r2_reflection_try_claim(reflection_activity_ms)") < diary.index(
    "r2_process_media_focus_request(trim(request))"
)

assert core.count("[MEDIA_FOCUS]") >= 7
close_eyes = core[core.index("int r2_vision_close(void)"):core.index("int r2_eyes_start(void)")]
stop_eyes = core[core.index("int r2_eyes_stop(void)"):core.index("int r2_eyes_status(void)")]
close_sources = core[core.index("static int r2_eyes_stop_with_media(void)\n{"):
                     core.index("int r2_eyes_stop(void)")]
assert "r2_eyes_stop_with_media();" in close_eyes
assert "r2_eyes_stop_with_media();" in stop_eyes
assert "r2_vision_media_set_attention(0);" in close_sources
print("Autonomous media focus, camera/display source identity, Qwen-to-Llama evidence, and no forced background interpretation passed.")
