#!/usr/bin/env python3
"""R2 may deliberately inspect real audio; raw Ears capture never auto-transcribes."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
core = (ROOT / "r2.c").read_text(encoding="utf-8")
prompt = core[core.index("static const char *SYSTEM_PROMPT ="):core.index("static const char r2_conversation_system_prompt[] =")]
helper_start = core.index("static char *r2_process_ears_listen_request(const char *request)")
helper_end = core.index("static char *process_tools_with_status(", helper_start)
ears_helper = core[helper_start:helper_end]
tools_start = core.index("/* Deliberate hearing is an action chosen by the brain")
tools_end = core.index("/* Persistent room, object, inventory and self-continuity actions.", tools_start)
tool = core[tools_start:tools_end]
watch = (ROOT / "shell.c").read_text(encoding="utf-8")
worker_start = watch.index("static void *shell_watch_worker(void *unused)")
worker_end = watch.index("static void shell_watch_start(void)", worker_start)
worker = watch[worker_start:worker_end]

for source in ("recent", "live", "desktop_recent", "desktop_live"):
    assert f"[EARS_LISTEN] {source}|seconds" in prompt, source
assert "do not use them for hypothetical situations" in prompt.lower()
assert 'extract_marker(reply, "[EARS_LISTEN]", "\\n", &ears_listen_pos)' in tool
assert "strtoul(seconds_text, &end, 10)" in ears_helper
assert "seconds >= 1UL && seconds <= R2_EARS_MAX_WAV_SECONDS" in ears_helper
assert "r2_ears_listen_source_cancelable(" in ears_helper and "r2_ears_action_cancelled, &sense" in ears_helper
assert "r2_ears_recent_requested = recent;" in ears_helper
assert "r2_ears_write_buffered_audio(total_bytes, wav)" in core
assert "r2_ears_write_recent_audio(total_bytes, start_total, generation, wav, cancelled, userdata)" in core
assert "!desktop && r2_ears_status() > 0 && !atomic_load(&ears_capture_running)" in ears_helper
assert "r2_ears_desktop_requested = desktop;" in ears_helper
assert "r2_ears_desktop_requested = 0;" in ears_helper
assert 'desktop_source_recent' in ears_helper and 'desktop_source_live' in ears_helper
assert 'r2_ears_extra_requested = extra_monitor;' in ears_helper
assert 'r2_ears_extra_requested = NULL;' in ears_helper
assert 'r2_ears_extra_write_pcm(' in core
assert '[EARS_SOURCES]' in prompt
assert 'r2_ears_desktop_available_sources()' in core
assert 'extract_marker(reply, "[EARS_SOURCES]"' in core
assert "r2_ears_status_desktop()" in core
assert "That source was left untouched" in ears_helper
assert "Do not infer what was said." in ears_helper
assert "r2_sense_auto_allowed(sense)" in ears_helper
assert "r2_process_ears_listen_request(request)" in tool
assert "r2_process_ears_listen_request(request)" in core
reflection = core[core.index("static void *autonomous_thinking(void *arg)"):
                  core.index("   MEMORY DECISION")]
assert "r2_diary_build_reflection_context(10)" in reflection
assert "r2_reflection_entry_prompt, review_task, ctx, followup, &followup_archive" in reflection
assert "RESULT OF YOUR DELIBERATE EARS LISTEN ACTION:" in core
assert 'extract_marker(decision, marker, "\\n", &position)' in reflection
assert 'else if (!strcmp(marker, "[EARS_SOURCES]"))' in reflection
assert 'RESULT OF YOUR READ-ONLY AUDIO SOURCE DISCOVERY:' in core
assert 'action_result = r2_ears_desktop_available_sources();' in core
assert "reflection_action_in_entry" in reflection

# Continuous capture liveness must be based on actual PCM worker state, not
# an orphaned open Pulse source left behind when the worker reaches EOF/error.
status = core[core.index("int r2_ears_status(void)") : core.index("int r2_watch_active(void)")]
assert "ears_capture_thread_started" in status
assert "atomic_load(&ears_capture_running) && r2_ears_is_open(ears)" in status
capture = core[core.index("static void *r2_ears_capture_worker(void *unused)") :
               core.index("static int r2_ears_write_buffered_audio(")]
assert "audio_capture_ended" in capture
assert "atomic_store(&ears_capture_running, 0);" in capture
assert capture.index("atomic_exchange(&ears_capture_running, 0)") < capture.index('"audio_capture_ended"')
assert "atomic_load(&entry->running) && r2_ears_is_open(entry->receiver)" in core

# Watch only maintains raw capture and must not turn incoming speech into chat.
assert "r2_ears_listen_cancelable(" not in worker
assert "shell_talk_watch(" not in worker
assert "no automatic transcription or image descriptions are generated." in watch
print("Deliberate Ears listening tool and no-auto-transcription Watch behavior passed.")
