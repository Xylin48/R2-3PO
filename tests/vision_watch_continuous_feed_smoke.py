#!/usr/bin/env python3
"""Verify continuous raw Eyes input reaches the conversation brain without forced analysis."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
core = (ROOT / "r2.c").read_text(encoding="utf-8")
shell = (ROOT / "shell.c").read_text(encoding="utf-8")
visual = (ROOT / "Visual.c").read_text(encoding="utf-8")
visual_header = (ROOT / "Visual.h").read_text(encoding="utf-8")

# Eyes continuously captures and publishes a stable latest-frame snapshot.
capture_start = core.index("static void *vision_watch_capture_worker(void *unused)")
worker_start = core.index("static void *vision_watch_worker(void *unused)", capture_start)
start_start = core.index("static int r2_vision_watch_start_impl(", worker_start)
stop_start = core.index("static int r2_vision_watch_stop_locked(", start_start)
active_start = core.index("int r2_vision_watch_active(void)", stop_start)
capture = core[capture_start:worker_start]
worker = core[worker_start:start_start]
start = core[start_start:stop_start]
stop = core[stop_start:active_start]

assert "r2_eyes_capture_cancelable(eyes, r2_vision_capture_cancelled," in capture
assert "vision_watch_latest_frame_data" in capture
assert "memcpy(vision_watch_latest_frame_data, frame.data, frame.size)" in capture
assert "++vision_watch_frame_generation" in capture
assert "pthread_cond_broadcast(&vision_watch_frame_cond)" in capture
assert "vision_watch_capture_done = 1" in capture
assert '"vision_watch_frame_snapshot_failed"' in capture

# The observer tracks capture lifecycle only; it must not call a vision model,
# describe each frame, or persist an interpretation just because a frame arrived.
assert "r2_visual_analyze_frame(" not in worker
assert "Describe this newly captured video frame" not in worker
assert "vision_watch_observation" not in worker
assert "visual_input_available" in worker
assert "vision_watch_frame_generation == last_generation" in worker
assert "pthread_cond_wait(&vision_watch_frame_cond" in worker

# Raw images, not generated descriptions, are serialized with the active user turn.
serializer_start = core.index("static int ollama_json_append_message(")
serializer_end = core.index("\ntypedef struct {", serializer_start)
serializer = core[serializer_start:serializer_end]
assert '"images"' in serializer
assert "image_base64" in serializer
assert "i == current_user_index" in core
assert "strstr(content, ollama_authoritative_user_query)" in core
assert "ollama_autonomous_sensory_input" in core
assert "ollama_autonomous_sensory_input = 1;" in core
reflection_start = core.index("static void *autonomous_thinking(void *arg)\n{")
reflection = core[reflection_start:core.index("   MEMORY DECISION", reflection_start)]
decision = reflection.index("char *decision = generate_private_evidence_with_budget(")
entry = reflection.index("reflection = generate_with_private_evidence(")
assert reflection.index("ollama_autonomous_sensory_input = 0;") < decision
assert decision < reflection.index("ollama_autonomous_sensory_input = 1;") < entry
assert entry < reflection.index("ollama_autonomous_sensory_input = previous_sensory_input;")
review = core[core.index("static char *generate_private_evidence_with_budget("):
              core.index("static void record_conversation_activity(",
                         core.index("static char *generate_private_evidence_with_budget("))]
assert review.index("ollama_autonomous_sensory_input = 0;") < review.index("r2_review_context(")
assert review.index("r2_review_context(") < review.index(
    "ollama_autonomous_sensory_input = previous_sensory_input;"
)

# The live image comes from the latest owned frame snapshot (or a fresh frame
# from an explicitly open Eyes source), then undergoes encoding only.
helper_start = core.index("static char *r2_vision_current_frame_base64(R2VisionRequestSource *captured_origin)\n{")
helper_end = core.index("\nstatic void *vision_watch_worker(void *unused)", helper_start)
helper = core[helper_start:helper_end]
assert "r2_vision_copy_watched_frame(&frame, &source, &frame_copy)" in helper
assert "r2_eyes_capture_cancelable(eyes, r2_vision_direct_cancelled," in helper
snapshot = core[core.index("static int r2_vision_copy_watched_frame(R2VisionFrame *frame,\n"):
                core.index("static void *vision_watch_capture_worker(void *unused)")]
assert "vision_watch_latest_frame_data" in snapshot
assert "vision_watch_frame_generation == 0 && !vision_watch_capture_done" in snapshot
assert "pthread_cond_clockwait(&vision_watch_frame_cond" in snapshot
assert "session == vision_watch_session" in snapshot
assert "!vision_watch_capture_done && vision_watch_frame_generation > 0" in snapshot
assert "memcpy(copy, vision_watch_latest_frame_data," in snapshot
assert "r2_vision_encode_snapshot(&frame, &origin)" in helper
assert "r2_visual_analyze_frame(" not in helper
assert "r2_eyes_open_camera" not in helper

encoder_start = visual.index("char *r2_visual_frame_base64(")
encoder_end = visual.index("\nstatic int vision_progress(", encoder_start)
encoder = visual[encoder_start:encoder_end]
assert "encode_jpeg(frame" in encoder
assert "base64_encode(jpeg, jpeg_length)" in encoder
assert "call_vision_model(" not in encoder
assert "r2_visual_frame_base64" in visual_header

# Explicit inspection remains available as a deliberate brain-selected action.
assert "char *r2_vision_see(const char *question)" in core
assert "vision_analyze_current_frame(question, 1)" in core

assert "pthread_create(&vision_watch_capture_thread" in start
assert "pthread_create(&vision_watch_thread" in start
assert "pthread_join(vision_watch_thread, NULL)" in stop
assert "pthread_join(vision_watch_capture_thread, NULL)" in stop
assert "pthread_cond_broadcast(&vision_watch_frame_cond)" in stop
assert "No background image descriptions are generated" in shell

print("Continuous raw Eyes input, direct image-to-brain serialization, and deliberate-only visual analysis passed.")
