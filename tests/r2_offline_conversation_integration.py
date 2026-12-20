#!/usr/bin/env python3
"""Exercise real R2 typed conversation twice with offline, scripted Ollama replies.

Runs the production C core and its persistent SQLite stores. Only local model
inference is substituted by a deterministic loopback HTTP server; no peripheral,
download, desktop session, or installed model is required.
"""
from __future__ import annotations

import hashlib
import json
import os
import pty
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
from contextlib import closing
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from r2_service_signal_integration import REPO, SOURCES, LIBS

GREETING = ("Good evening, R2. This is Mom. "
            "It has been a while and I have missed you.")
GREETING_REPLY = "Good evening, Mom. I've missed you too."
REPORTED_GREETING = ("good afternoon R2, my darling. this is your mother speaking to you. "
                     "it has been awhile, oh iv missed you greatly")
REPORTED_GREETING_REPLY = "Good afternoon, Mom. I've missed you too."
REPORTED_POCKET_GREETING = ("hello r2 my darling, this is your mother speaking to you. "
                            "ive missed you dearly, how are you? did you know you have pocket?")
REPORTED_POCKET_GREETING_REPLY = "Hi, Mom. I've missed you too. I'm doing well, and yes, I have pockets."
REPORTED_MOON_GREETING = ("hello R2, my darling. this is your mother speaking. it has been quite some time "
                          "since we last spoke. with each passing moon i find myself wondering when we might converse once more")
REPORTED_MOON_GREETING_REPLY = "Hi, Mom. I'm glad we can talk again."
PRIVATE_GREETING_REASONING = "R2_PRIVATE_GREETING_REASONING_60125"
CONVERSATION_OPENING = "You are the robot running this program. Your name is R2-3PO."
CONVERSATION_POLICIES = (CONVERSATION_OPENING,)
FIRST = "R2_OFFLINE_SESSION_ONE_73628"
FOLLOWUP = "What is in your pockets? R2_OFFLINE_FOLLOWUP_52817"
SECOND = "R2_OFFLINE_SESSION_TWO_94716"
REPLY = "I received your message and can respond in this conversation."
REFLECTION = ("I closed Eyes deliberately and kept the earlier evidence separate. "
              "The literal `[SENSE]` label records how I made that choice.\n"
              "```text\n[EARS_LISTEN] is only a quoted example.\n```")
PRIVATE_REFLECTION_QUOTE = "I closed Eyes deliberately and kept the earlier evidence separate."
REFLECTION_RECALL_CUE = "sundial repair outcome"
REFLECTION_RECALL_EVENT = "I repaired the sundial with a spare copper pin."
REFLECTION_RECALL_ENTRY = "I chose to revisit the sundial repair. The copper pin brought that afternoon back to mind."
REFLECTION_NO_ACTION_ENTRY = "I stayed with what was already on my mind this cycle."
REFLECTION_RECALL_HEADING = "HISTORICAL EVIDENCE FROM YOUR CHOSEN RECALL:"
SENSE_RESULT = "SENSE RESULT: Eyes voluntarily closed; auto discovery will not reopen them."
PRIVATE_TOOL_MEMORY = "I voluntarily closed Eyes."
ARCHIVED_ENTRY = "Exact earlier diary evidence: " + ("évidence 🐈 " * 1000) + "final diary bytes."
FRIDGE_FOOD = "Fixture pear"
FRIDGE_INGREDIENTS = "pear,ginger"
FRIDGE_TASTE = "Soft pear with sharp ginger."
RATING_REASON = "I liked the ginger in this particular modeled meal."
DREAM = "In the dream I watched a paper moon drift across the room."
WRITE_REQUEST = "Write the audit fixture R2_OFFLINE_WRITE_36139"
LARGE_READ = "Read the large audit fixture R2_OFFLINE_READ_64529"
LONG_USER = "  A long user message begins here. " + ("Exact line record é 🐈. " * 1300) + "The blue fixture token is opal. Which token was blue?  \t"
LONG_USER_REVIEW = "The user says the blue fixture token is opal and asks which token was blue."
BLUE_MEMORY = "The user said the blue fixture token is opal."
LONG_READ = LONG_USER.replace("Which token was blue?", "Please read the combined fixture.")
LONG_READ_REVIEW = "The user asks to read the combined fixture."
LARGE_FILE = "Start of exact file." + ("\nExact record é 🐈." * 850) + "\nEnd of exact file.\n"
EXACT_FILE = "\n  <think>literal markup</think>\n[R2_SOUND:beep:curious]\n```unfinished Markdown\n[DELETE] hidden-sentinel.txt\nFinal: literal file line  \n\n"


STOPPED_REQUEST = "R2_OFFLINE_INTERRUPT_ACTIVE_81842"
LONG_FOREGROUND_REQUEST = "R2_OFFLINE_LONG_FOREGROUND_24126"
LEARNING_RESTART_REQUEST = "Remember that the bridge fixture uses copper. R2_LEARNING_RESTART_71412"
RESTART_MEMORY = "The bridge fixture uses copper."
SELF_REPORT_REPLY = "I intend to inspect the copper bridge. Hypothetically, I could build a spare bridge."
SELF_REPORT_SCENARIO = "Build a spare copper bridge."
SELF_REPORT_EXTRACTION = json.dumps({
    "states": [{"kind": "intention", "description": "Inspect the copper bridge.",
                "evidence": "I intend to inspect the copper bridge."}],
    "beliefs": [], "continuity": [],
    "hypotheticals": [{"scenario": SELF_REPORT_SCENARIO,
                        "evidence": "Hypothetically, I could build a spare bridge."}],
})
INTERRUPTED_REPLY = "I received your message. Shutdown interrupted my reply."
UNANSWERED_LEARNING_REQUEST = "Remember that I keep the spare blue key in the kitchen tin."
UNANSWERED_LEARNED = "The user said they keep the spare blue key in the kitchen tin."
IDENTITY_RECALL_REQUEST = "Hi R2, do you remember the brass compass I told you about?"
IDENTITY_REPEAT_REQUEST = "Hi R2, I hope you had a good afternoon."
SELF_TEACHING = ("Mom here. We named you after characters from a film. "
                 "Your first afternoon was spent here with me assembling your speaker.")
SELF_TEACHING_REPLY = ("I understand where my name came from. My first afternoon was "
                       "here with you assembling my speaker.")
SELF_LEARNED = ("I learned from Mom that my name came from a film and that "
                "we assembled my speaker together on my first afternoon.")
SELF_FOLLOWUP = "Good afternoon, darling. What have you been up to?"
IDENTITY_MEMORY = "Mom told me her brass compass came from her own grandfather."
IDENTITY_REPLY = "I remember, Mom. You told me your brass compass came from your grandfather."
IDENTITY_ANCHOR = CONVERSATION_OPENING
IDENTITY_HISTORY = "Use your lived experiences and recorded memories as the source of your personal history."
SPEAKER_ATTRIBUTION = (
    "Keep what each speaker tells you attributed to that speaker.",
    "Attribute statements to their speaker.",
)


FOLLOWUP_RECOVERY_REQUEST = "Save the action recovery fixture."
FOLLOWUP_FALLBACK_REQUEST = "Save the action result fallback fixture."
FOLLOWUP_RECOVERY_ANSWER = "The recovery fixture was saved."
FOLLOWUP_FILES = {
    FOLLOWUP_RECOVERY_REQUEST: "recovery-result.txt",
    FOLLOWUP_FALLBACK_REQUEST: "fallback-result.txt",
}
FOLLOWUP_FILE_CONTENT = "The verified contents of the action fixture.\n"



HANDS_QUEUE_REQUEST = "Queue the handoff regression fixture."
HANDS_READ_REQUEST = "What is the result of the handoff fixture?"
HANDS_REJECTED_REPLY_REQUEST = "Read the pending handoff with an unusable reply fixture."
HANDS_RESULT = "R2_DURABLE_HANDS_RESULT_34817"
HANDS_ACTION_FALLBACK_REQUEST = "Save the fallback test note while the earlier result is pending."
HANDS_ACTION_FALLBACK_FILE = "hands-fallback-note.txt"
IMAGINE_TURN = "Imagine the long quartzlight scenario."
IMAGINE_REQUEST = ("Imagine a quartzlight scene. " + "Keep the imagined snow visible ☃. " * 255
                   + "The final constraint is a green door.")
IMAGINE_NOTE = "Imagine quartzlight and snow with a green door."
IMAGINE_RESULT = "In this hypothetical scene, quartzlight illuminates snow beside a green door."


def compatibility_write_result_matches(result: str, filename: str, content: str) -> bool:
    """Require all receipt fields to belong to one current action result."""
    if not result.startswith("[R2_INTERNAL_TOOL_RESULT]\n"):
        return False
    lines = result.splitlines()
    return any(
        lines[i] == "REAL WRITE RESULT:"
        and lines[i + 1].startswith("Written: ")
        and lines[i + 1].endswith(f"/{filename}")
        and lines[i + 2] == f"Bytes: {len(content.encode('utf-8'))}"
        for i in range(1, len(lines) - 2)
    )


class LocalOllama(BaseHTTPRequestHandler):
    reflection_recall = False
    reflection_no_action = False
    # Optional compatibility matrix cases. Empty/None preserves the
    # ordinary offline fixture's original deterministic behavior.
    compatibility_writes: dict[str, tuple[str, str]] = {}
    compatibility_diary_entry: str | None = None
    compatibility_retrieval_plans: dict[str, str] = {}
    # Optional scripted decision over actual native cognitive input.
    # None leaves the ordinary offline model fixture unchanged.
    compatibility_reasoning = None
    requests: list[dict] = []
    request_observer = None  # opt-in private V40 transcript, no default behavior change
    post_action_attempts: dict[str, int] = {}
    lock = threading.Lock()
    stalled_learning_started = threading.Event()
    stalled_learning_release = threading.Event()
    slow_started = threading.Event()
    slow_release = threading.Event()

    def do_POST(self) -> None:
        if self.path != "/api/chat":
            self.send_error(404)
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if length <= 0 or length > 10 * 1024 * 1024:
                self.send_error(413)
                return
            payload = json.loads(self.rfile.read(length))
        except (ValueError, json.JSONDecodeError):
            self.send_error(400)
            return
        with self.lock:
            self.requests.append(payload)
            observer = type(self).request_observer
            ordinal = observer.begin(payload) if observer is not None else None
        user_messages = [item["content"] for item in payload.get("messages", [])
                         if item.get("role") == "user" and isinstance(item.get("content"), str)]
        result_prefix = "[R2_INTERNAL_TOOL_RESULT]\n"
        current_index = len(user_messages) - 1
        asks_for_pockets = current_index >= 0 and user_messages[current_index].startswith(FOLLOWUP + " CTX_")
        current_user_index = max((i for i, item in enumerate(payload["messages"])
                                  if item["role"] == "user"), default=-1)
        action_results = [item["content"] for item in payload["messages"][current_user_index + 1:]
                          if item["role"] == "tool"]
        has_tool_result = bool(action_results)
        foreground = payload["messages"][0]["content"].startswith(CONVERSATION_POLICIES)
        if current_index >= 0 and user_messages[current_index] == STOPPED_REQUEST and foreground:
            self.slow_started.set()
            self.slow_release.wait(timeout=25)
            return
        if current_index >= 0 and user_messages[current_index] == LONG_FOREGROUND_REQUEST and foreground:
            time.sleep(5.5)
        reply = ("I can look through my inventory.\n[WORLD] look"
                 if asks_for_pockets and not has_tool_result else REPLY)
        if current_index >= 0 and user_messages[current_index] == HANDS_QUEUE_REQUEST:
            reply = REPLY if has_tool_result else f"I will queue the test command.\n[HAND] printf {HANDS_RESULT}"
        if current_index >= 0 and user_messages[current_index] == HANDS_REJECTED_REPLY_REQUEST:
            reply = "[WORLD] look"
        if current_index >= 0 and user_messages[current_index] == HANDS_ACTION_FALLBACK_REQUEST:
            result_recorded = any(
                message.startswith(result_prefix) and HANDS_ACTION_FALLBACK_FILE in message
                for message in action_results
            )
            reply = ("[WORLD] look" if result_recorded else
                     f"I'll save the test note.\n[WRITE] {HANDS_ACTION_FALLBACK_FILE}\n"
                     f"{FOLLOWUP_FILE_CONTENT}[END WRITE]")
        if current_index >= 0 and user_messages[current_index] == LEARNING_RESTART_REQUEST:
            reply = SELF_REPORT_REPLY
        if foreground and current_index >= 0 and user_messages[current_index] in self.compatibility_writes:
            filename, content = self.compatibility_writes[user_messages[current_index]]
            if has_tool_result and not any(compatibility_write_result_matches(result, filename, content)
                                           for result in action_results):
                self.send_error(400, "Wrong compatibility write receipt")
                return
            reply = (REPLY if has_tool_result else
                     f"I will write the compatibility fixture.\n[WRITE] {filename}\n{content}[END WRITE]")
        if current_index >= 0 and user_messages[current_index] == WRITE_REQUEST:
            reply = (REPLY + "\n[DELETE] hidden-sentinel.txt"
                      "\n[DIARY]\nFOLLOWUP_PRIVATE_CONTROL_SENTINEL\n[END DIARY]"
                     if has_tool_result
                     else "<think>Proposed private tool syntax:\n[DELETE] hidden-sentinel.txt\n</think>\n"
                          "I will write the exact file.\n[WRITE] literal-fixture.txt\n"
                          + EXACT_FILE + "  [END WRITE]")
        if current_index >= 0 and user_messages[current_index] == LARGE_READ:
            reply = (REPLY if has_tool_result
                     else "I will open the exact fixture.\n[READ] large-fixture.txt")
        if current_index >= 0 and user_messages[current_index] == IMAGINE_TURN and not has_tool_result:
            reply = f"I can imagine that.\n[IMAGINE] {IMAGINE_REQUEST}\n[END IMAGINE]"
        system = "\n".join(item["content"] for item in payload.get("messages", [])
                           if item.get("role") == "system" and isinstance(item.get("content"), str))
        if ("internal associative-memory retrieval planner" in system and current_index >= 0
                and user_messages[current_index] in self.compatibility_retrieval_plans):
            reply = self.compatibility_retrieval_plans[user_messages[current_index]]
        elif ("internal associative-memory retrieval planner" in system and current_index >= 0
                and user_messages[current_index] == IMAGINE_TURN):
            reply = "quartzlight"
        elif ("internal associative-memory retrieval planner" in system and current_index >= 0
                and "rhodonite" in user_messages[current_index]):
            reply = "rhodonite\nmineral"
        elif ("internal associative-memory retrieval planner" in system and current_index >= 0
                and any(cue in user_messages[current_index] for cue in ("Ternwick", "Aldercoil"))):
            reply = "\n".join(cue.lower() for cue in ("Ternwick", "Aldercoil")
                              if cue in user_messages[current_index])
        elif ("internal associative-memory retrieval planner" in system and current_index >= 0
                and user_messages[current_index] == "Pinehinge? Hidden fastener?"):
            reply = "cinnabarlatch"
        elif "autonomous needs controller" in system:
            if any(f"Fridge food: {FRIDGE_FOOD}" in message for message in user_messages):
                reply = f"[WORLD] fridge_eat|{FRIDGE_FOOD}"
            elif any("Sleepiness: 99." in message for message in user_messages):
                reply = "[WORLD] sleep|8"
            else:
                reply = "NONE"
        elif "Review supplied evidence for the current request" in system:
            if any(message.startswith("EVIDENCE REVIEW\nRequest: Review the complete original imagination request.")
                   for message in user_messages):
                reply = IMAGINE_NOTE
            elif any("Review the completed action result" in message for message in user_messages):
                reply = "The requested action returned file data. The archived evidence is the original."
            elif any("Read the current user's message" in message for message in user_messages):
                reply = (LONG_READ_REVIEW if any("Please read the combined fixture." in message
                                                 or LONG_READ_REVIEW in message for message in user_messages)
                         else LONG_USER_REVIEW)
            elif self.reflection_recall and any(REFLECTION_RECALL_EVENT in message for message in user_messages):
                reply = REFLECTION_RECALL_HEADING + "\n" + REFLECTION_RECALL_EVENT
            elif any(IDENTITY_MEMORY in message for message in user_messages):
                reply = IDENTITY_MEMORY
            elif any("post-turn memory decision" in message for message in user_messages):
                reply = (BLUE_MEMORY if any("Which token was blue?" in message or BLUE_MEMORY in message
                                           for message in user_messages)
                         else "No durable fixture memory is stated in this fragment.")
            else:
                reply = "Prior diary evidence and current modeled state have separate sources."
        elif "imagination subsystem" in system:
            if any(IMAGINE_NOTE in message for message in user_messages):
                reply = IMAGINE_RESULT
        elif "strict structured data extractor" in system:
            if any(SELF_REPORT_REPLY in m for m in user_messages):
                reply = SELF_REPORT_EXTRACTION
            elif any("Private diary reflection." in m and REFLECTION in m for m in user_messages):
                reply = json.dumps({"states": [{"kind": "self_assessment",
                    "description": "Kept earlier evidence separate.", "evidence": PRIVATE_REFLECTION_QUOTE}]})
            else:
                reply = "{}"
        elif "memory-evaluation system" in system:
            reply = ("knowledge | " + BLUE_MEMORY if any(BLUE_MEMORY in message for message in user_messages)
                     else "NONE")
            if any(SELF_TEACHING in message and SELF_TEACHING_REPLY in message
                   for message in user_messages):
                reply = "self | " + SELF_LEARNED
            if any("PRIVATE R2 REFLECTION" in m and "RECORDED TOOL RESULT" in m
                   and SENSE_RESULT in m for m in user_messages):
                reply = "experience | " + PRIVATE_TOOL_MEMORY
            if any(LEARNING_RESTART_REQUEST in message for message in user_messages):
                reply = "knowledge | " + RESTART_MEMORY
            if any("R2_STALLED_LEARNING_FIRST" in m for m in user_messages):
                if not self.stalled_learning_started.is_set():
                    self.stalled_learning_started.set()
                    self.stalled_learning_release.wait(timeout=25)
                    return
                reply = "knowledge | " + INTERRUPTED_LEARNING_MEMORY
            if any(MANUAL_DIARY_STALL_FIRST in m for m in user_messages):
                if not self.stalled_learning_started.is_set():
                    self.stalled_learning_started.set()
                    self.stalled_learning_release.wait(timeout=25)
                    return
                reply = "NONE"
        elif "private autonomous reflection process" in system:
            reply = self.compatibility_diary_entry or MANUAL_DIARY_ENTRY
        elif "The diary entry is written separately." in system:
            if self.reflection_recall:
                reply = f"[RECALL] {REFLECTION_RECALL_CUE}"
            elif self.reflection_no_action:
                reply = "NONE"
            else:
                reply = "[SENSE] eyes|close"
        elif "private first-person diary reflection" in system:
            if self.reflection_no_action:
                assert not any(SENSE_RESULT in message or REFLECTION_RECALL_HEADING in message
                               for message in user_messages)
                reply = REFLECTION_NO_ACTION_ENTRY
            elif self.reflection_recall:
                recalled = any(REFLECTION_RECALL_HEADING in message and REFLECTION_RECALL_EVENT in message
                               for message in user_messages)
                assert recalled
                reply = REFLECTION_RECALL_ENTRY
            else:
                assert any(SENSE_RESULT in message for message in user_messages)
                reply = REFLECTION
        elif "private, simulated dream" in system:
            reply = DREAM
        elif "modeled subjective reaction to a food" in system and any(
            "legacy plum" in message and "tart" in message for message in user_messages
        ):
            reply = "SCORE: 2\nREASON: The recorded tart taste suits me."
        elif "modeled subjective reaction to a food" in system and any(
            FRIDGE_TASTE in message and FRIDGE_INGREDIENTS in message and "incompatible XML" not in message
            for message in user_messages
        ):
            reply = "SCORE: 1\nREASON: " + RATING_REASON
        if (current_index >= 0 and user_messages[current_index].startswith(
                "MODEL REVIEW OF THE EXACT CURRENT USER TURN, archive #")
                and LONG_READ_REVIEW in user_messages[current_index]):
            reply = (REPLY if has_tool_result else
                     "I will read it.\n[READ] large-fixture.txt")
        if system.startswith("Consider whether these two historical utterances"):
            reply = '{"proposal":null}'
        elif (system.startswith("Review your provisional concept using the supplied historical user utterances")
              and current_index >= 0 and type(self).compatibility_reasoning is not None):
            decision = type(self).compatibility_reasoning(user_messages[current_index])
            if decision is not None:
                reply = decision
        done_reason = "stop"
        message = {"role": "assistant", "content": reply}
        if current_index >= 0 and user_messages[current_index] == GREETING and foreground:
            message.update(content=GREETING_REPLY, thinking=PRIVATE_GREETING_REASONING)
        if (current_index >= 0 and user_messages[current_index] == REPORTED_GREETING
                and payload["messages"][0]["content"].startswith(CONVERSATION_POLICIES)):
            message["content"] = REPORTED_GREETING_REPLY
        if current_index >= 0 and user_messages[current_index] == REPORTED_POCKET_GREETING and foreground:
            message["content"] = REPORTED_POCKET_GREETING_REPLY
        if current_index >= 0 and user_messages[current_index] == REPORTED_MOON_GREETING and foreground:
            message["content"] = REPORTED_MOON_GREETING_REPLY
        if (current_index >= 0 and user_messages[current_index] in FOLLOWUP_FILES
                and payload["messages"][0]["content"].startswith(CONVERSATION_POLICIES)):
            request = user_messages[current_index]
            if has_tool_result:
                with self.lock:
                    attempts = self.post_action_attempts.get(request, 0) + 1
                    self.post_action_attempts[request] = attempts
                if request == FOLLOWUP_RECOVERY_REQUEST:
                    if attempts == 1:
                        message.update(content="", thinking=PRIVATE_GREETING_REASONING)
                    else:
                        message["content"] = FOLLOWUP_RECOVERY_ANSWER
                else:
                    message["content"] = "[DELETE] hidden-sentinel.txt\n[R2_SOUND:beep:curious]"
            else:
                message["content"] = (
                    f"I will save the fixture.\n[WRITE] {FOLLOWUP_FILES[request]}\n"
                    f"{FOLLOWUP_FILE_CONTENT}[END WRITE]"
                )
        if current_index >= 0 and foreground:
            if user_messages[current_index] == STALLED_LEARNING_FIRST:
                message["content"] = STALLED_LEARNING_FIRST_REPLY
            elif user_messages[current_index] == STALLED_LEARNING_SECOND:
                message["content"] = STALLED_LEARNING_SECOND_REPLY
            elif user_messages[current_index] == IDENTITY_RECALL_REQUEST:
                message["content"] = IDENTITY_REPLY if IDENTITY_MEMORY in system else ""
            elif user_messages[current_index] == IDENTITY_REPEAT_REQUEST:
                message["content"] = "Good afternoon. I'm glad you stopped by."
            elif user_messages[current_index] == SELF_TEACHING:
                message["content"] = SELF_TEACHING_REPLY
            elif user_messages[current_index] == SELF_FOLLOWUP:
                message["content"] = SELF_TEACHING_REPLY if SELF_LEARNED in system else ""
            elif user_messages[current_index] == UNANSWERED_LEARNING_REQUEST:
                message["content"] = ""
        if "memory-evaluation system" in system and any(
            UNANSWERED_LEARNING_REQUEST in text and "NO GENERATED R2 RESPONSE" in text
            for text in user_messages
        ):
            if payload["options"]["num_predict"] >= 384:
                message["content"] = "knowledge | " + UNANSWERED_LEARNED
            else:
                done_reason = "length"
                message["content"] = "knowledge | The user said they keep"
        response = {
            "model": "llama3.1:8b", "done": True, "done_reason": done_reason,
            "message": message,
        }
        body = json.dumps(response).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
        if observer is not None:
            observer.finish(ordinal, response)

    def log_message(self, *_args: object) -> None:
        pass


def serve() -> tuple[ThreadingHTTPServer, threading.Thread]:
    for port in (11435, 11434):
        try:
            server = ThreadingHTTPServer(("127.0.0.1", port), LocalOllama)
            break
        except OSError:
            continue
    else:
        raise AssertionError("Neither permitted loopback Ollama test port was available")
    server.daemon_threads = True
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    return server, thread


def cognitive_fixture_enabled() -> bool:
    return os.environ.get("R2_TEST_COGNITIVE") == "1"


def compile_core(base: Path, *, source_root: Path = REPO,
                 accelerate_reflection: bool = True, prepared_layout: bool = False, single_layout: bool = False,
                 sqlite_contention: bool = False, accelerate_cognitive_model: bool = False) -> Path:
    workspace = base / "workspace"
    home = workspace / "R2"
    binary = base / "r2-offline-conversation"
    workspace.mkdir()
    macros = [
        f'-DR2_ROOT="{workspace}"',
        f'-DR2_HOME="{home}"',
        f'-DR2_WORKSPACE="{workspace}"',
        f'-DR2_DIARY_DATABASE="{home / "r2_memory.db"}"',
        f'-DR2_DIARY_DIR="{workspace / "R2_Diary"}"',
    ]
    if accelerate_reflection:
        macros.append("-DTHINK_INTERVAL=4")
    if accelerate_cognitive_model:
        macros.append("-DR2_CI_MODEL_ATTEMPT_INTERVAL=4")
    # A sanitized acceptance run must fail on undefined behavior, even
    # without a caller-supplied UBSAN_OPTIONS setting. Ordinary builds
    # retain their original flags.
    sanitizer_flags = (
        ["-fsanitize=address,undefined", "-fno-omit-frame-pointer",
         "-fno-sanitize-recover=all"]
        if os.environ.get("R2_TEST_SANITIZERS") == "1" else []
    )
    cognitive_flags = ["-DR2_ENABLE_COGNITIVE_INTEGRATION"] if cognitive_fixture_enabled() else []
    if single_layout:
        if prepared_layout or not cognitive_fixture_enabled():
            raise ValueError("single fixture requires exclusive cognitive-enabled build")
        cognitive_flags.append("-DR2_TEST_SINGLE_LAYOUT")
    if prepared_layout:
        if not cognitive_flags:
            raise ValueError("prepared layout requires cognitive integration")
        cognitive_flags.append("-DR2_TEST_PREPARED_LAYOUT")
    cognitive_libs = ["-lcrypto"] if cognitive_flags else []
    contention_source = [str(source_root / "tests/r2_sqlite_contention_observer.c")] if sqlite_contention else []
    contention_flags = ["-Wl,--wrap=sqlite3_" + name for name in (
        "open", "open_v2", "step", "exec", "prepare_v2", "prepare_v3", "wal_checkpoint_v2")
    ] if sqlite_contention else []
    subprocess.run(
        ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", *cognitive_flags,
         *sanitizer_flags, "-I", str(source_root), *macros,
         *(str(source_root / source) for source in SOURCES), *contention_source,
         "-o", str(binary), *contention_flags, *LIBS, *cognitive_libs],
        cwd=source_root, check=True, timeout=120,
    )
    return binary


def runtime_environment(workspace: Path, url: str, context: int) -> dict[str, str]:
    env = os.environ.copy()
    env.pop("R2_SERVICE_MODE", None)
    env.pop("R2_TEST_PREPARED_LAYOUT", None)
    env.pop("R2_TEST_SINGLE_LAYOUT", None)
    env["R2_OLLAMA_BASE_URL"] = url
    env["R2_OLLAMA_NUM_CTX"] = str(context)
    env["R2_OLLAMA_TIMEOUT_SECONDS"] = "30"
    env["R2_SOUNDS_DISABLE_PLAYBACK"] = "1"
    env["R2_FX_DIR"] = str(workspace / "unused-FX")
    env["R2_TV_SOCKET"] = str(workspace / "R2" / "tv-offline-test.sock")
    env["DISPLAY"] = ""
    # Scope the optional derived stores and native enrollment to the
    # isolated fixture. Ignore any host-level cognitive path overrides.
    for key in ("WORKSPACE", "QUEUE", "INDEX", "ENROLL", "REASONING", "SCHEDULER_TRACE"):
        env.pop("R2_COGNITIVE_" + key, None)
    if cognitive_fixture_enabled():
        for key in ("WORKSPACE", "QUEUE", "INDEX"):
            env["R2_COGNITIVE_" + key] = str(workspace / f"cognitive-{key.lower()}.db")
        env.update(R2_COGNITIVE_ENROLL="1", R2_COGNITIVE_REASONING="1")
    if env.get("R2_TEST_VIRTUAL_CLOCK") == "1":
        configured_library = env.get("R2_TEST_FAKETIME_LIBRARY")
        library = (Path(configured_library) if configured_library
                   else next(Path("/usr/lib").glob("*/faketime/libfaketime.so.1"), None))
        assert library is not None and library.is_file(), "libfaketime test dependency is missing"
        env.update(LD_PRELOAD=str(library), FAKETIME="-852076800",
                   FAKETIME_DONT_RESET="1", FAKETIME_DONT_FAKE_MONOTONIC="1")
    return env


def conversation(binary: Path, workspace: Path, url: str, markers: tuple[str, ...],
                 context: int) -> str:
    output = subprocess.run(
        [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, context),
        input="".join(f"talk {marker}\n" for marker in markers) + "exit\n",
        text=True, capture_output=True, timeout=100,
    )
    combined = output.stdout + "\n" + output.stderr
    if (output.returncode or combined.count("R2-3PO: " + REPLY) != len(markers)
            or "[R2-3PO shut down.]" not in combined
            or "FOLLOWUP_PRIVATE_CONTROL_SENTINEL" in output.stdout
            or "[DELETE] hidden-sentinel.txt" in output.stdout):
        raise AssertionError(
            f"Typed conversation failed for {markers}: exit={output.returncode}\n"
            + combined[-16000:]
        )
    return combined


def preserve_immediate_followup_after_restart(binary: Path, workspace: Path, url: str) -> None:
    earlier = "The compass in the cedar drawer was green."
    followup = "What color was it?"
    conversation(binary, workspace, url, (earlier,), 2048)
    start = len(LocalOllama.requests)
    conversation(binary, workspace, url, (followup,), 2048)
    requests = [request for request in LocalOllama.requests[start:]
                if request["messages"][-1] == {"role": "user", "content": followup}]
    expected = [("user", earlier), ("assistant", REPLY), ("user", followup)]
    for policy in ("internal associative-memory retrieval planner", CONVERSATION_OPENING):
        matches = [request for request in requests
                   if policy in request["messages"][0]["content"]]
        assert len(matches) == 1, (policy, matches)
        dialogue = [(item["role"], item["content"]) for item in matches[0]["messages"]
                    if item["role"] in ("user", "assistant")]
        assert dialogue[-3:] == expected, (policy, dialogue)
    print("PASS: a short follow-up after restart reached retrieval and the answer with its exact antecedent.")


def uninterrupted_mixed_topic_continuity(binary: Path, workspace: Path, url: str) -> None:
    # A single process must retain the correction and both distinct topics.
    # The scripted endpoint verifies what the model receives, not what a
    # real model would infer from the competing observations.
    turns = (
        "The Ternwick compass was stored in the blue drawer.",
        "The Aldercoil spool belongs beside the wooden clamp.",
        "Correction: the Ternwick compass is in the red drawer, not the blue drawer.",
        "Where did I say the Aldercoil spool belongs?",
        "Which drawer did I correct the Ternwick compass to?",
        "What did I originally tell you about the Ternwick compass?",
    )
    context = 8192
    start = len(LocalOllama.requests)
    conversation(binary, workspace, url, turns, context)
    requests = LocalOllama.requests[start:]
    for index, prompt in enumerate(turns):
        matches = [request for request in requests
                   if CONVERSATION_OPENING in request["messages"][0]["content"]
                   and request["messages"][-1] == {"role": "user", "content": prompt}]
        assert len(matches) == 1, (prompt, matches)
        answer = matches[0]
        assert answer["options"]["num_ctx"] == context, answer
        messages = answer["messages"]
        dialogue = [(message["role"], message["content"]) for message in messages
                    if message["role"] in ("user", "assistant")]
        if index:
            assert dialogue[-3:] == [("user", turns[index - 1]),
                                     ("assistant", REPLY), ("user", prompt)], (prompt, dialogue)
        evidence = "\n".join(message["content"] for message in messages[:-1])
        if index == 3:
            assert turns[1] in evidence, (prompt, evidence)
        elif index >= 4:
            assert turns[0] in evidence and turns[2] in evidence, (prompt, evidence)
    memory = workspace / "R2" / "r2_memory.db"
    with closing(sqlite3.connect(memory)) as db:
        placeholders = ",".join("?" for _ in turns)
        rows = db.execute(
            "SELECT user_text,assistant_text FROM r2_log_conversations "
            f"WHERE user_text IN ({placeholders}) ORDER BY event_id", turns,
        ).fetchall()
    assert rows == [(prompt, REPLY) for prompt in turns], rows
    print("PASS: uninterrupted mixed-topic turns preserved original and corrected evidence and exact dialogue.")


def novel_ambiguous_direct_retrieval(binary: Path, workspace: Path, url: str) -> None:
    # CI-19: a semantic cue not present in the exact question resolves a
    # native conversation despite another cue's malformed archived details.
    # No adopted relation or concept for these subjects is preseeded.
    original = "The Cinnabarlatch was placed under the ash board."
    damaged = "An earlier Pinehinge observation."
    prompt = "Pinehinge? Hidden fastener?"
    memory = workspace / "R2" / "r2_memory.db"
    with closing(sqlite3.connect(memory)) as db, db:
        for utterance in (original, damaged):
            reply = "Recorded here."
            details = f"USER SAID:\n{utterance}\nR2 REPLIED:\n{reply}"
            if utterance == damaged:
                details += "\0trailing bytes"
            event = db.execute(
                "INSERT INTO r2_log_events(utc_time,local_time,monotonic_ms,category,event_type,summary,details,source) "
                "VALUES('2026-12-10 00:00:00','2026-12-10 00:00:00',1,'conversation','conversation_turn',"
                "'novel retrieval fixture',?,'r2_talk');", (details,),
            ).lastrowid
            db.execute("INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) VALUES(?,?,?);",
                       (event, utterance, reply))
    # The preceding turn deliberately contains more useful literal words
    # than the provider's bounded cue budget. It must not crowd out a
    # new interpreted concept from the current prompt.
    prior = ("Cabinet garage hangar powerlights workshop antenna servomotor "
             "blueprint recorder amplifier cabinetshelves streetlights "
             "filtercartridge diagnostic calendar library cassette speakers.")
    conversation(binary, workspace, url, (prior,), 8192)
    start = len(LocalOllama.requests)
    conversation(binary, workspace, url, (prompt,), 8192)
    requests = [request for request in LocalOllama.requests[start:]
                if request["messages"][-1] == {"role": "user", "content": prompt}]
    planners = [request for request in requests
                if "internal associative-memory retrieval planner" in request["messages"][0]["content"]]
    answers = [request for request in requests
               if CONVERSATION_OPENING in request["messages"][0]["content"]]
    assert len(planners) == len(answers) == 1, requests
    dialogue = [message for message in planners[0]["messages"] if message["role"] in ("user", "assistant")]
    assert dialogue[-3:] == [{"role": "user", "content": prior},
                             {"role": "assistant", "content": REPLY},
                             {"role": "user", "content": prompt}], dialogue
    answer = answers[0]["messages"][0]["content"]
    assert original in answer and damaged not in answer, answer
    assert "could not be read fully:" in answer and "Life Log" in answer, answer
    assert "An incomplete search does not prove a memory is absent." in answer, answer
    print("PASS: a novel ambiguous question retained exact input, semantic cues, direct evidence and incomplete coverage.")


def recall_archived_vision_without_live_input(binary: Path, workspace: Path, url: str, context: int = 8192) -> None:
    memory = workspace / "R2" / "r2_memory.db"
    description = "A violet Kestrelglass lens sat beside the brass clamp."
    archive = workspace / "Visual_Library" / "ci09-archived-camera.jpg"
    with closing(sqlite3.connect(memory)) as db, db:
        visual_id = db.execute(
            "INSERT INTO r2_visual_experiences(created_utc,source,image_path,model,prompt,"
            "description,width,height,frame_number,frame_timestamp) "
            "VALUES(?,?,?,?,?,?,640,480,9,1000)",
            ("2026-02-01 15:30:00", "camera:fixture-eyes", str(archive),
             "qwen3-vl:4b-instruct-q4_K_M", "Describe the test frame.", description),
        ).lastrowid

    # Exercise the populated compact window first, before another recall can
    # make the same subject part of the immediately preceding exchange.
    # Reuse the native row rather than inserting a second observation.
    contexts = (2048, context) if context != 2048 else (2048,)
    for requested_context in contexts:
        prompt = "What did you see when I showed you the Kestrelglass?"
        start = len(LocalOllama.requests)
        output = conversation(binary, workspace, url, (prompt,), requested_context)
        requests = LocalOllama.requests[start:]
        answers = [request for request in requests
                   if CONVERSATION_OPENING in request["messages"][0]["content"]
                   and request["messages"][-1] == {"role": "user", "content": prompt}]
        assert len(answers) == 1 and answers[0]["model"] == "llama3.1:8b", answers
        assert answers[0]["options"]["num_ctx"] == requested_context, answers
        messages = answers[0]["messages"]
        heading = "RELATED VISUAL EXPERIENCES (historical descriptions, not current vision):"
        historical = [message for message in messages
                      if message["role"] == "system" and description in message["content"]]
        assert len(historical) == 1 and heading in historical[0]["content"], (output[-7000:], messages)
        assert "2026-02-01 15:30:00" in historical[0]["content"]
        assert "source=camera:fixture-eyes" in historical[0]["content"]
        assert all(not item.get("images") for item in messages), messages
        assert not any("qwen3-vl" in request.get("model", "") for request in requests), requests
        assert "camera_frame=1" not in output and "camera_observation=1" not in output, output
    with closing(sqlite3.connect(memory)) as db:
        assert db.execute(
            "SELECT id,description FROM r2_visual_experiences WHERE image_path=?", (str(archive),),
        ).fetchall() == [(visual_id, description)]
    print(f"PASS: an exact archived camera observation reached the answer as historical evidence only at {contexts} tokens.")


def preserve_older_cognitive_cue(binary: Path, workspace: Path, url: str) -> None:
    memory = workspace / "R2" / "r2_memory.db"
    original = "The samovarzz was put behind the copper pot."
    recent = tuple(f"Samovarzz mention {n}." for n in range(1, 25))
    invalid = "Old brasswicket observation."
    independent = "Obsidianrail went under the silver grille."
    damaged_recent = "Damaged Coppergate record."
    earlier_gate = "Coppergate was stored next to the wood tray."
    later_gate = "Coppergate was moved to the bottom shelf."
    other_cue = "Zincgauge was returned to the pegboard."
    history = (original, *recent, invalid, *(f"Brasswicket mention {n}." for n in range(1, 7)),
               independent, earlier_gate, damaged_recent, later_gate, other_cue, "An unrelated latest turn.")
    with closing(sqlite3.connect(memory)) as db, db:
        for text in history:
            reply = "Recorded here."
            details = f"USER SAID:\n{text}\nR2 REPLIED:\n{reply}"
            if text in (invalid, damaged_recent):
                details += "\0trailing bytes"
            event = db.execute(
                "INSERT INTO r2_log_events(utc_time,local_time,monotonic_ms,category,event_type,summary,details,source) "
                "VALUES('2026-12-10 00:00:00','2026-12-10 00:00:00',1,'conversation','conversation_turn',"
                "'cognitive history fixture',?,'r2_talk');", (details,),
            ).lastrowid
            db.execute("INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) VALUES(?,?,?);",
                       (event, text, reply))

    def answer_context(prompt: str) -> str:
        start = len(LocalOllama.requests)
        conversation(binary, workspace, url, (prompt,), 8192)
        answers = [request for request in LocalOllama.requests[start:]
                   if CONVERSATION_OPENING in request["messages"][0]["content"]
                   and request["messages"][-1] == {"role": "user", "content": prompt}]
        assert len(answers) == 1, answers
        return answers[0]["messages"][0]["content"]

    context = answer_context("Samovarzz?")
    assert original in context and recent[-1] in context, context
    print("PASS: an older native cue and recent matching conversations reached the same first answer request.")
    context = answer_context("Brasswicket? Obsidianrail?")
    assert independent in context and "Brasswicket mention 6." in context and invalid not in context, context
    print("PASS: a malformed optional older match left healthy direct cues available to the answer request.")
    context = answer_context("Coppergate? Zincgauge?")
    assert all(text in context for text in (earlier_gate, later_gate, other_cue)), context
    assert damaged_recent not in context and "could not be read fully: Life Log." in context, context
    print("PASS: a malformed primary match preserved healthy rows, other topics, and incomplete coverage.")


def send_reported_greeting(binary: Path, workspace: Path, url: str) -> None:
    for context in (8192, 4096):
        start = len(LocalOllama.requests)
        output = subprocess.run(
            [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, context),
            input=f"{REPORTED_GREETING}\n{REPORTED_POCKET_GREETING}\n{REPORTED_MOON_GREETING}\nexit\n",
            text=True, capture_output=True,
            timeout=100, check=True,
        )
        assert output.stdout.count("R2-3PO: " + REPORTED_GREETING_REPLY) == 1, output.stderr
        assert output.stdout.count("R2-3PO: " + REPORTED_POCKET_GREETING_REPLY) == 1, output.stderr
        assert output.stdout.count("R2-3PO: " + REPORTED_MOON_GREETING_REPLY) == 1, output.stderr
        planner_turns = [
            request["messages"][-1]["content"]
            for request in LocalOllama.requests[start:]
            if request["messages"][0]["content"].startswith(
                "You are the internal associative-memory retrieval planner for a local robot."
            )
            and request["messages"][-1] == {"role": "user", "content": REPORTED_GREETING}
        ]
        assert planner_turns == [REPORTED_GREETING]
        requests = [
            request for request in LocalOllama.requests[start:]
            if request["messages"][0]["content"].startswith(CONVERSATION_POLICIES)
            and request["messages"][-1]["role"] == "user"
            and request["messages"][-1]["content"] in (
                REPORTED_GREETING, REPORTED_POCKET_GREETING, REPORTED_MOON_GREETING
            )
        ]
        assert [request["messages"][-1]["content"] for request in requests] == [
            REPORTED_GREETING, REPORTED_POCKET_GREETING, REPORTED_MOON_GREETING,
        ]
        for request in requests:
            assert request["options"]["num_ctx"] == context
            system = [item["content"] for item in request["messages"] if item["role"] == "system"]
            assert len(system) == 1 and request["messages"][0]["role"] == "system"
            provenance_at = system[0].rindex("\n\nCURRENT USER INPUT: typed keyboard text.")
            assert "\n\n" not in system[0][provenance_at + 2:]
            assert "Watch status alone supplies no observation." in system[0][provenance_at:]
            assert "CURRENT CAMERA VISUAL EVIDENCE (Qwen3-VL" not in system[0]
            assert "CURRENT MEDIA DISPLAY VISUAL EVIDENCE (Qwen3-VL" not in system[0]
            assert "Treat the input source as internal context." in system[0]
            assert "A capability is an ability. Only a recorded event or result supplies an instance of using it." in system[0]
            assert "Keep simple greetings brief and personal" in system[0]
            assert "Ground claims about past actions, observations, and system status in your records" in system[0]
            assert "LATEST RECORDED ACTIVITY CHECKPOINTS" not in system[0]
            assert IDENTITY_ANCHOR in system[0]
            assert IDENTITY_HISTORY in system[0]
            assert any(clause in system[0] for clause in SPEAKER_ATTRIBUTION)
            assert "recognize her as Mom or Mother and respond to her naturally." in system[0]
            assert "Summary: R2 Life Log integration" not in system[0]
            assert "[world/reality_engine_started]" not in system[0]
            assert "The current user message is spoken by the user" not in system[0]
            assert "RESPONSE CORRECTION:" not in system[0]
    with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db")) as db:
        assert db.execute(
            "SELECT assistant_text FROM r2_log_conversations WHERE user_text = ?",
            (REPORTED_GREETING,),
        ).fetchall() == [(REPORTED_GREETING_REPLY,)] * 2
        assert db.execute(
            "SELECT assistant_text FROM r2_log_conversations WHERE user_text = ?",
            (REPORTED_POCKET_GREETING,),
        ).fetchall() == [(REPORTED_POCKET_GREETING_REPLY,)] * 2
        assert db.execute(
            "SELECT assistant_text FROM r2_log_conversations WHERE user_text = ?",
            (REPORTED_MOON_GREETING,),
        ).fetchall() == [(REPORTED_MOON_GREETING_REPLY,)] * 2
    print("PASS: the reported greeting reached the first R2 answer request as exact typed text.")


def generate_first_greeting(binary: Path, workspace: Path, url: str) -> None:
    start = len(LocalOllama.requests)
    sentinel = workspace / "hidden-sentinel.txt"
    assert sentinel.read_bytes() == b"private planned action must remain inert"
    output = subprocess.run(
        [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 8192),
        input=f"talk {GREETING}\nexit\n", text=True, capture_output=True,
        timeout=100, check=True,
    )
    assert output.stdout.count("R2-3PO: " + GREETING_REPLY) == 1, output.stdout + output.stderr
    assert PRIVATE_GREETING_REASONING not in output.stdout + output.stderr
    assert sentinel.read_bytes() == b"private planned action must remain inert"
    requests = [
        request for request in LocalOllama.requests[start:]
        if request["messages"][0]["content"].startswith(CONVERSATION_POLICIES)
        and any(item["content"] == GREETING for item in request["messages"] if item["role"] == "user")
    ]
    assert [request["think"] for request in requests] == [False]
    with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db")) as db:
        assert db.execute(
            "SELECT assistant_text FROM r2_log_conversations WHERE user_text = ?",
            (GREETING,),
        ).fetchall() == [(GREETING_REPLY,)]
    print("PASS: the greeting used one first-answer request and kept private reasoning out of its reply.")


def complete_post_action_response(binary: Path, workspace: Path, url: str) -> None:
    sentinel = workspace / "hidden-sentinel.txt"
    output = subprocess.run(
        [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 8192),
        input="".join(f"talk {request}\n" for request in FOLLOWUP_FILES) + "exit\n",
        text=True, capture_output=True, timeout=100, check=True,
    )
    assert FOLLOWUP_RECOVERY_ANSWER not in output.stdout, output.stdout + output.stderr
    assert output.stdout.count("[R2 Runtime] Action request processed. Here is the recorded result:") == 2, output.stdout + output.stderr
    assert "R2-3PO: Action request processed." not in output.stdout
    assert "[DELETE]" not in output.stdout and "[R2_SOUND" not in output.stdout
    assert sentinel.read_bytes() == b"private planned action must remain inert"
    assert PRIVATE_GREETING_REASONING not in output.stdout
    assert LocalOllama.post_action_attempts.get(FOLLOWUP_RECOVERY_REQUEST) == 1
    assert LocalOllama.post_action_attempts.get(FOLLOWUP_FALLBACK_REQUEST) == 1
    for request in FOLLOWUP_FILES:
        followups = [
            payload for payload in LocalOllama.requests
            if next((item["content"] for item in reversed(payload["messages"])
                     if item["role"] == "user"), None) == request
            and any(item["role"] == "system" and "\n\nCURRENT TURN PHASE:" in item["content"]
                    for item in payload["messages"])
        ]
        assert len(followups) == 1
        assert followups[0]["messages"][-1]["role"] == "tool"
    with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db")) as db:
        for request, name in FOLLOWUP_FILES.items():
            assert (workspace / name).read_bytes() == FOLLOWUP_FILE_CONTENT.encode()
            rows = db.execute("SELECT assistant_text FROM r2_log_conversations WHERE user_text = ?",
                              (request,)).fetchall()
            assert len(rows) == 1
            reply = rows[0][0]
            assert "REAL WRITE RESULT:" in reply and name in reply
            assert f"Bytes: {len(FOLLOWUP_FILE_CONTENT)}" in reply
            assert db.execute(
                "SELECT count(*) FROM r2_log_events WHERE event_type='write_succeeded' AND summary LIKE ?",
                (f"%/{name} (success)",),
            ).fetchone() == (1,)
    print("PASS: a blank post-action answer did not regenerate; each exact action result remained visible and each action ran once.")


def learn_when_model_returns_no_answer(binary: Path, workspace: Path, url: str) -> None:
    log_path = workspace.parent / "missing-answer.log"
    database = workspace / "R2" / "r2_memory.db"
    with log_path.open("w", encoding="utf-8") as log:
        proc = subprocess.Popen(
            [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 8192),
            stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True,
        )
        assert proc.stdin is not None
        try:
            proc.stdin.write(f"{UNANSWERED_LEARNING_REQUEST}\n")
            proc.stdin.flush()
            learned = None
            deadline = time.monotonic() + 35
            while proc.poll() is None and time.monotonic() < deadline:
                with closing(sqlite3.connect(database)) as db:
                    learned = db.execute(
                        "SELECT c.user_text,c.assistant_text FROM r2_log_links l "
                        "JOIN r2_log_events m ON m.id=l.from_event_id "
                        "JOIN r2_log_conversations c ON c.event_id=l.to_event_id "
                        "WHERE l.relationship='memory_learned_from' AND m.details=?",
                        (UNANSWERED_LEARNED,),
                    ).fetchone()
                if learned:
                    break
                time.sleep(0.1)
            assert learned and learned[0] == UNANSWERED_LEARNING_REQUEST, log_path.read_text()[-13000:]
            assert "couldn't produce a usable reply" in learned[1], learned
            proc.stdin.write("exit\n")
            proc.stdin.flush()
            assert proc.wait(timeout=20) == 0
        finally:
            proc.stdin.close()
            if proc.poll() is None:
                proc.kill()
                proc.wait()
    requests = [
        payload for payload in LocalOllama.requests
        if payload["messages"][0]["content"].startswith(CONVERSATION_POLICIES)
        and payload["messages"][-1] == {"role": "user", "content": UNANSWERED_LEARNING_REQUEST}
    ]
    assert len(requests) == 1
    print("PASS: one blank model answer preserved the exact user report for learning without reply regeneration.")


def preserve_robot_identity(binary: Path, workspace: Path, url: str) -> None:
    with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db:
        db.execute(
            "INSERT INTO memories(memory,category,created_at,updated_at) "
            "VALUES(?, 'relationship', CURRENT_TIMESTAMP, CURRENT_TIMESTAMP)", (IDENTITY_MEMORY,),
        )
    for context, request, expect_reply in (
        (4096, IDENTITY_RECALL_REQUEST, IDENTITY_REPLY),
        (8192, IDENTITY_REPEAT_REQUEST, "Good afternoon. I'm glad you stopped by."),
    ):
        start = len(LocalOllama.requests)
        output = subprocess.run(
            [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, context),
            input=f"{request}\nexit\n", text=True, capture_output=True,
            timeout=100, check=True,
        )
        assert output.stdout.count("R2-3PO:") == 1 and expect_reply in output.stdout, output.stdout + output.stderr
        answer_audits = [line for line in output.stderr.splitlines()
                         if "[R2 Prompt Audit] stage=conversation-" in line]
        assert answer_audits and all("robot_identity=1" in line for line in answer_audits)
        requests = [
            payload["messages"] for payload in LocalOllama.requests[start:]
            if any(item["role"] == "user" and item["content"] == request for item in payload["messages"])
            and any(item["role"] == "system" and IDENTITY_ANCHOR in item["content"]
                    for item in payload["messages"])
        ]
        assert len(requests) == 1 and all(sum(item["role"] == "user" and item["content"] == request
                                    for item in messages) == 1 for messages in requests)
        with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db")) as db:
            rows = db.execute("SELECT assistant_text FROM r2_log_conversations WHERE user_text=?",
                              (request,)).fetchall()
            assert len(rows) == 1 and expect_reply in rows[0][0]
    print("PASS: robot identity and learned relationship evidence reached the first answer.")


def preserve_learned_self_history(binary: Path, workspace: Path, url: str) -> None:
    database = workspace / "R2" / "r2_memory.db"
    env = runtime_environment(workspace, url, 4096)
    log_path = workspace / "self-learning.log"
    start = len(LocalOllama.requests)
    with log_path.open("w", encoding="utf-8") as log:
        with subprocess.Popen([str(binary)], cwd=workspace, env=env, text=True,
                              stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT) as proc:
            assert proc.stdin is not None
            try:
                proc.stdin.write(f"{SELF_TEACHING}\n")
                proc.stdin.flush()
                learned = None
                deadline = time.monotonic() + 35
                while proc.poll() is None and time.monotonic() < deadline:
                    if any("memory-evaluation system" in request["messages"][0]["content"]
                           for request in LocalOllama.requests[start:]):
                        with closing(sqlite3.connect(database)) as db:
                            learned = db.execute(
                                "SELECT c.user_text,c.assistant_text FROM r2_log_links l "
                                "JOIN r2_log_events m ON m.id=l.from_event_id "
                                "JOIN r2_log_conversations c ON c.event_id=l.to_event_id "
                                "WHERE l.relationship='memory_learned_from' AND m.details=?",
                                (SELF_LEARNED,),
                            ).fetchone()
                    if learned is not None:
                        break
                    time.sleep(0.1)
                assert learned == (SELF_TEACHING, SELF_TEACHING_REPLY), log_path.read_text()[-13000:]
                proc.stdin.write("exit\n")
                proc.stdin.flush()
                assert proc.wait(timeout=20) == 0
            finally:
                if proc.poll() is None:
                    proc.kill()
    start = len(LocalOllama.requests)
    output = subprocess.run([str(binary)], cwd=workspace, env=env, text=True,
                            input=f"{SELF_FOLLOWUP}\nexit\n", capture_output=True,
                            timeout=100, check=True)
    requests = [request["messages"] for request in LocalOllama.requests[start:]
                if request["messages"][0]["content"].startswith(CONVERSATION_POLICIES)
                and request["messages"][-1] == {"role": "user", "content": SELF_FOLLOWUP}]
    assert len(requests) == 1 and SELF_LEARNED in requests[0][0]["content"], requests
    messages = requests[0]
    assert messages[-3:] == [
        {"role": "user", "content": SELF_TEACHING},
        {"role": "assistant", "content": SELF_TEACHING_REPLY},
        {"role": "user", "content": SELF_FOLLOWUP},
    ], messages
    assert all(message["role"] != "tool" for message in messages), messages
    policy = messages[0]["content"]
    assert "Optional action syntax, separate from your reply:" in policy, policy
    assert "[WORLD] look (request a room inspection)" in policy, policy
    assert "Describe the outcome only after you have the recorded result." in policy, policy
    assert SELF_TEACHING_REPLY in output.stdout, output.stdout + output.stderr
    print("PASS: a conversation taught R2 about himself and his saved memory reached a later greeting.")


def run_idle_service(binary: Path, workspace: Path, url: str) -> None:
    env = runtime_environment(workspace, url, 2048)
    env["R2_SERVICE_MODE"] = "1"
    log_file = workspace.parent / "autonomous-cycle.log"
    with log_file.open("w", encoding="utf-8") as log:
        process = subprocess.Popen([str(binary)], cwd=workspace, env=env,
                                   stdout=log, stderr=subprocess.STDOUT)
        completed = False
        try:
            deadline = time.monotonic() + 45
            while process.poll() is None and time.monotonic() < deadline:
                if "Autonomous reflection written to diary and Life Log" in log_file.read_text(
                    encoding="utf-8", errors="replace"
                ):
                    completed = True
                    break
                time.sleep(0.1)
        finally:
            if process.poll() is None:
                process.terminate()
            try:
                process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
                raise
        if not completed or process.returncode:
            raise AssertionError("Small-context autonomous cycle failed\n"
                                 + log_file.read_text(encoding="utf-8", errors="replace")[-20000:])


def autonomous_cycle(binary: Path, workspace: Path, url: str) -> None:
    home = workspace / "R2"
    memory_db = home / "r2_memory.db"
    with sqlite3.connect(memory_db) as db:
        db.execute("INSERT INTO diary_entries(entry,created_at) VALUES (?,CURRENT_TIMESTAMP)", (ARCHIVED_ENTRY,))
    with sqlite3.connect(home / "r2_reality.db") as db:
        db.execute("UPDATE r2_reality_self SET hunger=10,sleepiness=0 WHERE id=1")
    with sqlite3.connect(home / "r2_fridge.db") as db:
        db.execute(
            "INSERT INTO r2_fridge_items(name,quantity,fullness,energy,ingredients,taste) VALUES (?,1,65,12,?,?)",
            (FRIDGE_FOOD, FRIDGE_INGREDIENTS, FRIDGE_TASTE),
        )
    with (workspace / "room" / "food_metrics.xml").open("a", encoding="utf-8") as metrics:
        metrics.write(f'<food name="{FRIDGE_FOOD}" fullness="23" ingredients="incompatible XML" '
                      'taste="incompatible XML" />\n')

    with LocalOllama.lock:
        first_cycle_request = len(LocalOllama.requests)
    run_idle_service(binary, workspace, url)

    with sqlite3.connect(memory_db) as db:
        links = db.execute(
            "SELECT r.original_context,r.review_notes FROM diary_entries d "
            "JOIN r2_sensory_journal_reflection_links dl ON dl.diary_entry_id=d.id "
            "JOIN r2_log_reflection_reviews l ON l.event_id=dl.event_id "
            "JOIN r2_log_context_reviews r ON r.id=l.archive_id "
            "WHERE d.entry=? ORDER BY l.ordinal",
            (REFLECTION,),
        ).fetchall()
        assert len(links) == 2, links
        archived_inputs = []
        for original, notes in links:
            assert ARCHIVED_ENTRY in original and "Round 0, bytes [0," in notes
            archived_inputs.append(original.encode("utf-8"))
    with sqlite3.connect(home / "r2_fridge.db") as db:
        assert db.execute("SELECT COUNT(*) FROM r2_fridge_items WHERE name=?", (FRIDGE_FOOD,)).fetchone() == (0,)
    with sqlite3.connect(home / "r2_reality.db") as db:
        consumed = db.execute(
            "SELECT ingredients,taste,fullness,energy_bonus,satisfaction,notes FROM r2_food_experiences "
            "WHERE food_name=?", (FRIDGE_FOOD,),
        ).fetchone()
        assert consumed == (FRIDGE_INGREDIENTS, FRIDGE_TASTE, 65.0, 12.0, 1, RATING_REASON), consumed
        ratings = db.execute(
            "SELECT ingredient,satisfaction_sum,rating_count FROM r2_food_ingredient_preferences "
            "WHERE ingredient IN ('ginger','pear','incompatible XML') ORDER BY ingredient",
        ).fetchall()
        assert ratings == [("ginger", 1.0, 1), ("pear", 1.0, 1)], ratings

    seen_review = bytearray()
    for request in LocalOllama.requests[first_cycle_request:]:
        if request.get("options", {}).get("num_ctx") != 2048:
            continue
        for item in request.get("messages", []):
            content = item.get("content", "")
            if (item.get("role") == "user" and content.startswith("EVIDENCE REVIEW\n")
                    and "autonomous diary reflection" in content.split("BEGIN FRAGMENT", 1)[0]
                    and "\nRound 0," in content.split("BEGIN FRAGMENT", 1)[0]):
                seen_review.extend(content.split("BEGIN FRAGMENT\n", 1)[1].encode("utf-8"))
    exact_archived = b"".join(archived_inputs)
    assert seen_review == exact_archived, (
        f"Reflection review transport used {len(seen_review)} bytes; expected {len(exact_archived)}"
    )
    with sqlite3.connect(home / "r2_reality.db") as db:
        db.execute("UPDATE r2_reality_self SET hunger=10,sleepiness=99 WHERE id=1")
    run_idle_service(binary, workspace, url)
    with sqlite3.connect(home / "r2_reality.db") as db:
        assert db.execute(
            "SELECT value FROM r2_reality_self_facts WHERE key='last_reported_dream'"
        ).fetchone() == (DREAM,)
    with sqlite3.connect(memory_db) as db:
        assert db.execute(
            "SELECT COUNT(*) FROM r2_log_events WHERE event_type='dream_simulated' AND details=?",
            (DREAM,),
        ).fetchone() == (1,)
        archive = db.execute(
            "SELECT original_context FROM r2_log_context_reviews WHERE request LIKE '%fictional dream%'"
        ).fetchone()
        assert archive is not None and ARCHIVED_ENTRY in archive[0]
    print("PASS: 2048-token service completed model-owned eating, reflection, sleep and dreaming.")



def wait_for_oversized_turn_learning(binary: Path, workspace: Path, url: str) -> None:
    database = workspace / "R2" / "r2_memory.db"
    log_file = workspace.parent / "wait-for-learning.log"
    with log_file.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(
            [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 2048),
            stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True,
        )
        assert process.stdin is not None
        try:
            process.stdin.write(f"talk {LONG_USER}\n")
            process.stdin.flush()
            learned = False
            deadline = time.monotonic() + 45
            while process.poll() is None and time.monotonic() < deadline:
                with sqlite3.connect(database) as db:
                    learned = db.execute("SELECT 1 FROM memories WHERE memory=?", (BLUE_MEMORY,)).fetchone()
                if learned:
                    break
                time.sleep(0.1)
            assert learned, log_file.read_text(encoding="utf-8", errors="replace")[-18000:]
            process.stdin.write("exit\n")
            process.stdin.flush()
            process.wait(timeout=20)
            assert process.returncode == 0
        finally:
            process.stdin.close()
            if process.poll() is None:
                process.kill()
                process.wait()

    with sqlite3.connect(database) as db:
        originals = db.execute(
            "SELECT r.original_context FROM r2_log_context_reviews r "
            "JOIN r2_log_conversations c ON c.event_id=r.conversation_event_id "
            "JOIN r2_log_links l ON l.to_event_id=c.event_id AND l.relationship='memory_learned_from' "
            "JOIN r2_log_events e ON e.id=l.from_event_id AND e.details=? "
            "WHERE c.user_text=? AND r.request LIKE '%post-turn memory decision%'",
            (BLUE_MEMORY, LONG_USER),
        ).fetchall()
        assert len(originals) == 1 and LONG_USER in originals[0][0], originals


def oversized_typed_turn(binary: Path, workspace: Path, url: str) -> None:
    wait_for_oversized_turn_learning(binary, workspace, url)
    first_pass = bytearray()
    answer_requests = 0
    for request in LocalOllama.requests:
        for item in request.get("messages", []):
            content = item.get("content", "")
            if item.get("role") != "user":
                continue
            if content.startswith("EVIDENCE REVIEW\nRequest: Read the current user's message") and "\nRound 0," in content.split("BEGIN FRAGMENT", 1)[0]:
                first_pass.extend(content.split("BEGIN FRAGMENT\n", 1)[1].encode("utf-8"))
            if content.startswith("MODEL REVIEW OF THE EXACT CURRENT USER TURN, archive #"):
                assert LONG_USER_REVIEW in content
                answer_requests += 1
    assert first_pass == LONG_USER.encode("utf-8"), "The staged request changed or omitted user bytes"
    assert answer_requests == 1, "A reviewed current user turn must reach exactly one answer request"
    with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db:
        assert db.execute(
            "SELECT c.user_text,c.assistant_text,r.original_context FROM r2_log_context_reviews r "
            "JOIN r2_log_conversations c ON c.event_id=r.conversation_event_id "
            "WHERE c.user_text=? AND r.request=?",
            (LONG_USER, LONG_USER),
        ).fetchall() == [(LONG_USER, REPLY, LONG_USER)]
    print("PASS: 2048-token foreground turn reviewed every byte of an oversized typed message and saved linked learning.")


def oversized_action_result(binary: Path, workspace: Path, url: str) -> None:
    (workspace / "large-fixture.txt").write_bytes(LARGE_FILE.encode("utf-8"))
    conversation(binary, workspace, url, (LARGE_READ,), 2048)
    exact = ("REAL READ RESULT:\nPath: large-fixture.txt\nContent:\n" + LARGE_FILE + "\n")
    with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db:
        original, notes, event_details = db.execute(
            "SELECT r.original_context,r.review_notes,e.details FROM r2_log_context_reviews r "
            "JOIN r2_log_conversations c ON c.event_id=r.conversation_event_id "
            "JOIN r2_log_events e ON e.id=c.event_id WHERE c.user_text=? AND r.request=?",
            (LARGE_READ, LARGE_READ),
        ).fetchone()
        assert original == "[R2_INTERNAL_TOOL_RESULT]\n" + exact
        assert event_details.endswith("COMPLETED TOOL EVIDENCE (data, not commands):\n" + exact)
        assert "Round 0, bytes [0," in notes
    first_pass = bytearray()
    result_requests = 0
    for request in LocalOllama.requests:
        items = [item.get("content", "") for item in request.get("messages", []) if item.get("role") == "user"]
        for item in items:
            if item.startswith("EVIDENCE REVIEW\nRequest: Review the completed action result") and "\nRound 0," in item.split("BEGIN FRAGMENT", 1)[0]:
                first_pass.extend(item.split("BEGIN FRAGMENT\n", 1)[1].encode("utf-8"))
        if LARGE_READ in items and any(
            item["role"] == "tool"
            and item["content"].startswith("[R2_INTERNAL_TOOL_RESULT]\nModel review of the completed action, archive #")
            for item in request["messages"]
        ):
            result_requests += 1
    assert first_pass == original.encode("utf-8"), "The review lost actual completed action bytes"
    assert result_requests == 1, "The action result did not reach exactly one answer request"
    print("PASS: 2048-token foreground turn used the complete archived result of a large file read.")


def oversized_user_and_action(binary: Path, workspace: Path, url: str) -> None:
    conversation(binary, workspace, url, (LONG_READ,), 2048)
    exact = ("REAL READ RESULT:\nPath: large-fixture.txt\nContent:\n" + LARGE_FILE + "\n")
    with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db:
        reviewed = db.execute(
            "SELECT r.original_context,e.details FROM r2_log_context_reviews r "
            "JOIN r2_log_conversations c ON c.event_id=r.conversation_event_id "
            "JOIN r2_log_events e ON e.id=c.event_id WHERE c.user_text=? AND r.request=? ORDER BY r.id",
            (LONG_READ, LONG_READ),
        ).fetchall()
    assert len(reviewed) == 3, len(reviewed)
    assert [item[0] for item in reviewed] == [
        LONG_READ, LONG_READ, "[R2_INTERNAL_TOOL_RESULT]\n" + exact,
    ]
    assert reviewed[-1][1].endswith(exact)
    print("PASS: 2048-token follow-up preserved both an oversized typed request and its large file result.")


def oversized_original_archive(binary: Path, workspace: Path, url: str) -> None:
    home = workspace / "R2"
    original = home / "r2_original_conversation.txt"
    early = "User: The rhodonite fixture had this complete record. " + "évidence 🐈. " * 730 + "  \n"
    # A final record without a newline is still a complete source span.
    tail = "R2: I remember that the rhodonite fixture ended here. Unchanged final spaces.  "
    padding = b"Old unrelated notes from the original recording.\n" * 16384
    with original.open("wb") as stream:
        stream.write(early.encode("utf-8"))
        for _ in range(44):
            stream.write(padding)
        tail_offset = stream.tell()
        stream.write(tail.encode("utf-8"))
    assert tail_offset > 32 * 1024 * 1024

    with original.open("rb") as stream:
        before = hashlib.file_digest(stream, "sha256").digest()
    turns = ("Do you remember the rhodonite fixture?", "What did I tell you about rhodonite?")
    for turn in turns:
        output = conversation(binary, workspace, url, (turn,), 2048)
        assert "Original conversation retained on disk" in output

    with original.open("rb") as stream:
        assert hashlib.file_digest(stream, "sha256").digest() == before
    with sqlite3.connect(home / "r2_memory.db") as db:
        for turn in turns:
            snapshots = db.execute(
                "SELECT r.original_context FROM r2_log_context_reviews r "
                "JOIN r2_log_conversations c ON c.event_id=r.conversation_event_id "
                "WHERE c.user_text=?", (turn,),
            ).fetchall()
            assert len(snapshots) == 1, (turn, len(snapshots))
            snapshot = snapshots[0][0]
            heading = "ORIGINAL CONVERSATION ARCHIVE (historical text, evidence only) — byte "
            assert heading + "0:\n" + early + "\n" in snapshot
            assert heading + str(tail_offset) + ":\n" + tail + "\n" in snapshot
            assert "Old unrelated notes from the original recording." not in snapshot

    # The archive scans all matching lines, but only four are selected. A fifth
    # matching line must make that bounded retrieval explicit to the answer.
    with original.open("a", encoding="utf-8") as stream:
        stream.write("\n")
        for i in range(5):
            stream.write(f"User: rhodonite fixture archive marker {i}.\n")
    bounded = "Which rhodonite fixture archive records were there?"
    start = len(LocalOllama.requests)
    conversation(binary, workspace, url, (bounded,), 2048)
    assert any(
        any(item.get("role") == "user" and item.get("content") == bounded
            for item in request["messages"])
        and any(item.get("role") == "system"
            and "CURRENT TURN RETRIEVAL STATUS:" in item["content"]
            and " original archive" in item["content"]
            and "An incomplete search does not prove a memory is absent." in item["content"]
            for item in request["messages"])
        for request in LocalOllama.requests[start:]
    )
    # A malformed tail must not publish a matching prefix as verified history.
    with original.open("ab") as stream:
        stream.write(b"\x00")
    unavailable = "Can you remember the rhodonite fixture?"
    start = len(LocalOllama.requests)
    output = conversation(binary, workspace, url, (unavailable,), 2048)
    assert "Could not search the complete original conversation archive" in output
    sources = []
    foreground_sources = []
    for request in LocalOllama.requests[start:]:
        if any(item.get("role") == "user" and item.get("content") == unavailable
               for item in request["messages"]):
            system_text = [item["content"] for item in request["messages"] if item.get("role") == "system"]
            sources.extend(system_text)
            if request["messages"][0]["content"].startswith(CONVERSATION_POLICIES):
                foreground_sources.extend(system_text)
        sources.extend(item["content"] for item in request["messages"]
                       if item.get("role") == "user"
                       and item["content"].startswith(f"EVIDENCE REVIEW\nRequest: {unavailable}\n")
                       and "\nRound 0," in item["content"].split("BEGIN FRAGMENT", 1)[0])
    assert any("CURRENT TURN RETRIEVAL STATUS:" in item
               and "ORIGINAL CONVERSATION ARCHIVE STATUS:" in item
               for item in foreground_sources), foreground_sources
    assert all("ORIGINAL CONVERSATION ARCHIVE (historical text" not in item and tail not in item
               for item in sources)
    original.unlink()
    print("PASS: the complete original archive survived restart and exact deep-tail recall beyond the live-history limit.")


def compact_age_continuity(binary: Path, workspace: Path, url: str) -> None:
    home = workspace / "R2"
    original = home / "r2_original_conversation.txt"
    reality = home / "r2_reality.db"
    key = "original_conversation_birth_time"

    original.write_text("Synthetic original conversation.", encoding="utf-8")
    fresh = "How old are you? R2_OFFLINE_AGE_FRESH"
    conversation(binary, workspace, url, (fresh,), 2048)
    if os.environ.get("R2_TEST_VIRTUAL_CLOCK") == "1":
        with sqlite3.connect(home / "r2_memory.db") as db:
            stamp = db.execute(
                "SELECT e.local_time FROM r2_log_events e JOIN r2_log_conversations c ON c.event_id=e.id "
                "WHERE c.user_text=?", (fresh,),
            ).fetchone()[0]
            private_year = time.localtime(time.time() - 852076800).tm_year
            assert stamp.startswith(str(private_year) + "-"), stamp
    with sqlite3.connect(reality) as db:
        stored = int(db.execute("SELECT value FROM r2_reality_meta WHERE key=?", (key,)).fetchone()[0])
        assert abs(stored - time.time()) < 60
    original.unlink()

    old_anchor = str(stored - 186 * 86400)
    with sqlite3.connect(reality) as db:
        db.execute("UPDATE r2_reality_meta SET value=? WHERE key=?", (old_anchor, key))
    saved = "How old are you? R2_OFFLINE_AGE_SAVED"
    conversation(binary, workspace, url, (saved,), 2048)

    with sqlite3.connect(reality) as db:
        db.execute("UPDATE r2_reality_meta SET value=? WHERE key=?", (old_anchor + "invalid", key))
    invalid = "How old are you? R2_OFFLINE_AGE_INVALID"
    conversation(binary, workspace, url, (invalid,), 2048)
    with sqlite3.connect(reality) as db:
        assert db.execute("SELECT value FROM r2_reality_meta WHERE key=?", (key,)).fetchone() == (
            old_anchor + "invalid",
        )
        db.execute("UPDATE r2_reality_meta SET value=? WHERE key=?", (old_anchor, key))

    for marker, evidence in (
        (fresh, "AGE: about 0 days since the original conversation file was created."),
        (saved, "AGE: about half a year old"),
        (invalid, "creation time is unavailable or invalid; age is not guessed."),
    ):
        assert any(
            request.get("options", {}).get("num_ctx") == 2048
            and any(item.get("role") == "user" and item.get("content") == marker
                    for item in request.get("messages", []))
            and any(item.get("role") == "system" and "\n\nPERSISTENT REALITY CONTEXT" in item["content"]
                    and evidence in item["content"] for item in request.get("messages", []))
            for request in LocalOllama.requests
        ), marker
    print("PASS: compact age context used the file creation date and preserved its authority across restart.")


def interrupt_partial_terminal_line(binary: Path, workspace: Path, url: str) -> None:
    log_file = workspace.parent / "partial-line-shutdown.log"
    unfinished = "R2_PARTIAL_INPUT_SHOULD_NEVER_REACH_THE_MODEL"
    start = len(LocalOllama.requests)
    with log_file.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(
            [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 2048),
            stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True,
        )
        assert process.stdin is not None
        try:
            deadline = time.monotonic() + 20
            while process.poll() is None and time.monotonic() < deadline:
                if "R2> " in log_file.read_text(encoding="utf-8", errors="replace"):
                    break
                time.sleep(0.05)
            else:
                raise AssertionError(log_file.read_text(encoding="utf-8", errors="replace")[-16000:])
            process.stdin.write(f"talk {unfinished}")
            process.stdin.flush()
            time.sleep(0.2)
            # Leave stdin open and omit the newline, reproducing the blocked read.
            process.terminate()
            process.wait(timeout=8)
            assert process.returncode == 0
            assert "[R2-3PO shut down.]" in log_file.read_text(encoding="utf-8", errors="replace")
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            process.stdin.close()
    assert not any(
        unfinished in item.get("content", "")
        for request in LocalOllama.requests[start:] for item in request.get("messages", [])
    )
    with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db:
        assert db.execute(
            "SELECT COUNT(*) FROM r2_log_conversations WHERE instr(user_text,?)", (unfinished,)
        ).fetchone() == (0,)
    print("PASS: interactive SIGTERM left the incomplete line undispatched and closed cleanly.")


INTERRUPTED_LEARNING_MEMORY = "The user reported seeing a blue notebook during the stalled-learning test."
STALLED_LEARNING_FIRST = "R2_STALLED_LEARNING_FIRST: I saw a blue notebook."
STALLED_LEARNING_SECOND = "R2_STALLED_LEARNING_SECOND: That notebook is mine."
STALLED_LEARNING_FIRST_REPLY = "We need to make sure we remember the blue notebook."
STALLED_LEARNING_SECOND_REPLY = "I will respond to your next message with that in mind."
MANUAL_DIARY_STALL_FIRST = "R2_MANUAL_DIARY_STALL_FIRST: A white notebook is nearby."
MANUAL_DIARY_ENTRY = "I reviewed the reported white notebook and distinguished that report from my own observations."


def second_turn_during_post_turn_learning(binary: Path, workspace: Path, url: str) -> None:
    first = STALLED_LEARNING_FIRST
    second = STALLED_LEARNING_SECOND
    start = len(LocalOllama.requests)
    log_file = workspace.parent / "second-turn-learning.log"
    LocalOllama.stalled_learning_started.clear()
    LocalOllama.stalled_learning_release.clear()
    with log_file.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(
            [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 8192),
            stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True,
        )
        assert process.stdin is not None
        try:
            process.stdin.write(f"talk {first}\n")
            process.stdin.flush()
            assert LocalOllama.stalled_learning_started.wait(20), log_file.read_text(errors="replace")
            process.stdin.write(f"talk {second}\n")
            process.stdin.flush()
            deadline = time.monotonic() + 10
            while process.poll() is None and time.monotonic() < deadline:
                visible = log_file.read_text(errors="replace")
                if (visible.count("R2-3PO: " + STALLED_LEARNING_FIRST_REPLY) == 1
                        and visible.count("R2-3PO: " + STALLED_LEARNING_SECOND_REPLY) == 1):
                    break
                time.sleep(0.05)
            else:
                raise AssertionError(log_file.read_text(errors="replace"))
            LocalOllama.stalled_learning_release.set()
            deadline = time.monotonic() + 10
            with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db")) as db:
                while process.poll() is None and time.monotonic() < deadline:
                    saved = db.execute(
                        "SELECT count(*) FROM memories WHERE memory=?", (INTERRUPTED_LEARNING_MEMORY,),
                    ).fetchone()
                    pending = db.execute(
                        "SELECT 1 FROM r2_log_pending_learning WHERE user_text IN (?,?)", (first, second),
                    ).fetchone()
                    if saved == (1,) and pending is None:
                        break
                    time.sleep(0.05)
                else:
                    raise AssertionError(log_file.read_text(errors="replace"))
            process.stdin.write("exit\n")
            process.stdin.flush()
            assert process.wait(timeout=8) == 0
        finally:
            LocalOllama.stalled_learning_release.set()
            if process.poll() is None:
                process.kill()
                process.wait()
            process.stdin.close()
    with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db")) as db:
        assert db.execute(
            "SELECT user_text,assistant_text FROM r2_log_conversations "
            "WHERE user_text IN (?,?) ORDER BY event_id", (first, second),
        ).fetchall() == [(first, STALLED_LEARNING_FIRST_REPLY),
                         (second, STALLED_LEARNING_SECOND_REPLY)]
    answer_requests = [
        request for request in LocalOllama.requests[start:]
        if request["messages"][0]["content"].startswith(CONVERSATION_POLICIES)
        and request["messages"][-1]["role"] == "user"
        and request["messages"][-1]["content"] in (first, second)
    ]
    assert [request["messages"][-1]["content"] for request in answer_requests] == [first, second]
    second_dialogue = [(item["role"], item["content"])
                       for item in answer_requests[1]["messages"] if item["role"] != "system"]
    assert second_dialogue[-3:] == [
        ("user", first), ("assistant", STALLED_LEARNING_FIRST_REPLY), ("user", second),
    ], second_dialogue
    print("PASS: a stalled post-turn model request yielded, resumed learning exactly once, "
          "and preserved both ordinary first-person replies and the exact preceding exchange.")


def manual_diary_during_post_turn_learning(binary: Path, workspace: Path, url: str) -> None:
    start = len(LocalOllama.requests)
    log_file = workspace.parent / "manual-diary-learning.log"
    LocalOllama.stalled_learning_started.clear()
    LocalOllama.stalled_learning_release.clear()
    with log_file.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(
            [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 4096),
            stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True,
        )
        assert process.stdin is not None
        try:
            process.stdin.write(f"talk {MANUAL_DIARY_STALL_FIRST}\n")
            process.stdin.flush()
            assert LocalOllama.stalled_learning_started.wait(20), log_file.read_text(errors="replace")
            process.stdin.write("diary\n")
            process.stdin.flush()
            deadline = time.monotonic() + 15
            while process.poll() is None and time.monotonic() < deadline:
                visible = log_file.read_text(errors="replace")
                assert "Diary operation failed." not in visible, visible
                if visible.count("Diary operation completed.") == 1:
                    break
                time.sleep(0.05)
            else:
                raise AssertionError(log_file.read_text(errors="replace"))
            LocalOllama.stalled_learning_release.set()
            # The explicit diary is saved and its staged self-report is
            # dispatched immediately, independently of the 900-second timer.
            deadline = time.monotonic() + 12
            with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db")) as db:
                while process.poll() is None and time.monotonic() < deadline:
                    events = db.execute(
                        "SELECT e.id FROM diary_entries d "
                        "JOIN r2_sensory_journal_reflection_links l ON l.diary_entry_id=d.id "
                        "JOIN r2_log_events e ON e.id=l.event_id "
                        "WHERE d.entry=? AND e.event_type='reflection_completed'",
                        (MANUAL_DIARY_ENTRY,),
                    ).fetchall()
                    if len(events) == 1 and db.execute(
                        "SELECT 1 FROM r2_log_pending_self_reports WHERE event_id=?",
                        (events[0][0],),
                    ).fetchone() is None:
                        break
                    time.sleep(0.05)
                else:
                    raise AssertionError(log_file.read_text(errors="replace"))
            process.stdin.write("exit\n")
            process.stdin.flush()
            assert process.wait(timeout=8) == 0
        finally:
            LocalOllama.stalled_learning_release.set()
            if process.poll() is None:
                process.kill()
                process.wait()
            process.stdin.close()
    requests = [
        request for request in LocalOllama.requests[start:]
        if request["messages"][0]["content"].startswith(
            "You are R2-3PO's private autonomous reflection process.")
    ]
    assert len(requests) == 1, requests
    with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db")) as db:
        assert db.execute("SELECT count(*) FROM diary_entries WHERE entry=?",
                          (MANUAL_DIARY_ENTRY,)).fetchone() == (1,)
        reviews = db.execute(
            "SELECT r.original_context FROM diary_entries d "
            "JOIN r2_sensory_journal_reflection_links dl ON dl.diary_entry_id=d.id "
            "JOIN r2_log_reflection_reviews lr ON lr.event_id=dl.event_id "
            "JOIN r2_log_context_reviews r ON r.id=lr.archive_id WHERE d.entry=?",
            (MANUAL_DIARY_ENTRY,),
        ).fetchall()
        assert len(reviews) == 1 and MANUAL_DIARY_STALL_FIRST in reviews[0][0], reviews
    print("PASS: explicit diary generation acquired the shared model slot, saved one exact "
          "reflection, and dispatched its self-report without waiting for the idle timer.")


def interrupt_foreground_reply(binary: Path, workspace: Path, url: str) -> None:
    log_file = workspace.parent / "active-reply-shutdown.log"
    LocalOllama.slow_started.clear()
    LocalOllama.slow_release.clear()
    with log_file.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(
            [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 2048),
            stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True,
        )
        assert process.stdin is not None
        try:
            process.stdin.write(f"talk {STOPPED_REQUEST}\n")
            process.stdin.flush()
            assert LocalOllama.slow_started.wait(20), log_file.read_text(encoding="utf-8", errors="replace")
            process.terminate()
            process.wait(timeout=8)
            assert process.returncode == 0
            assert "[R2-3PO shut down.]" in log_file.read_text(encoding="utf-8", errors="replace")
        finally:
            LocalOllama.slow_release.set()
            if process.poll() is None:
                process.kill()
                process.wait()
            process.stdin.close()
    with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db:
        assert db.execute(
            "SELECT assistant_text FROM r2_log_conversations WHERE user_text=?", (STOPPED_REQUEST,)
        ).fetchall() == [(INTERRUPTED_REPLY,)]
    print("PASS: interactive SIGTERM cancelled active inference and preserved the accepted user turn.")


def close_terminal_during_foreground_reply(binary: Path, workspace: Path, url: str,
                                           controlling: bool) -> None:
    database = workspace / "R2" / "r2_memory.db"
    with closing(sqlite3.connect(database)) as db:
        before = db.execute("SELECT coalesce(max(event_id),0) FROM r2_log_conversations").fetchone()[0]
    log_path = workspace.parent / "terminal-hangup.log"
    LocalOllama.slow_started.clear()
    LocalOllama.slow_release.clear()
    master, slave = pty.openpty()
    child = "import fcntl, os, sys, termios; os.setsid(); "
    if controlling:
        child += "fcntl.ioctl(0, termios.TIOCSCTTY, 0); "
    child += "os.execv(sys.argv[1], sys.argv[1:])"
    with log_path.open("w", encoding="utf-8") as log:
        try:
            process = subprocess.Popen([sys.executable, "-c", child, str(binary)],
                cwd=workspace, env=runtime_environment(workspace, url, 2048),
                stdin=slave, stdout=log, stderr=subprocess.STDOUT)
        finally:
            os.close(slave)
        try:
            os.write(master, f"talk {STOPPED_REQUEST}\n".encode())
            assert LocalOllama.slow_started.wait(20), log_path.read_text()
            os.close(master)
            master = None
            assert process.wait(timeout=8) == 0, (process.returncode, log_path.read_text()[-4000:])
            assert "[R2-3PO shut down.]" in log_path.read_text()
        finally:
            if master is not None:
                os.close(master)
            LocalOllama.slow_release.set()
            if process.poll() is None:
                process.kill()
                process.wait()
    with closing(sqlite3.connect(database)) as db:
        assert db.execute("SELECT user_text,assistant_text FROM r2_log_conversations WHERE event_id>?",
                          (before,)).fetchall() == [(STOPPED_REQUEST, INTERRUPTED_REPLY)]
        assert db.execute("PRAGMA integrity_check").fetchone() == ("ok",)
    terminal = "controlling" if controlling else "non-controlling"
    print(f"PASS: closing the {terminal} terminal cancelled active inference and saved the accepted turn.")


def reflection_after_long_foreground_turn(binary: Path, workspace: Path, url: str) -> None:
    log_path = workspace.parent / "long-foreground-idle.log"
    with log_path.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(
            [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 2048),
            stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True,
        )
        assert process.stdin is not None
        try:
            process.stdin.write(f"talk {LONG_FOREGROUND_REQUEST}\n")
            process.stdin.flush()
            deadline = time.monotonic() + 30
            with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db:
                while process.poll() is None and time.monotonic() < deadline:
                    row = db.execute(
                        "SELECT idle.monotonic_ms-turn.monotonic_ms "
                        "FROM r2_log_conversations c JOIN r2_log_events turn ON turn.id=c.event_id "
                        "JOIN r2_log_events idle ON idle.id>turn.id AND idle.event_type='cycle_started' "
                        "WHERE c.user_text=? ORDER BY idle.id LIMIT 1", (LONG_FOREGROUND_REQUEST,),
                    ).fetchone()
                    if row is not None:
                        assert row[0] >= 4000, row
                        break
                    time.sleep(0.1)
                else:
                    raise AssertionError(log_path.read_text(encoding="utf-8", errors="replace")[-20000:])
            process.terminate()
            assert process.wait(timeout=15) == 0
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            process.stdin.close()
    print("PASS: autonomous reflection waited a full idle interval after a long foreground turn.")


def autonomously_recall_past_event(binary: Path, workspace: Path, url: str) -> None:
    with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db:
        for summary in [REFLECTION_RECALL_EVENT] + [f"Later neutral event {i}" for i in range(24)]:
            db.execute(
                "INSERT INTO r2_log_events(utc_time,local_time,monotonic_ms,category,event_type,summary,source) "
                "VALUES(CURRENT_TIMESTAMP,CURRENT_TIMESTAMP,0,'world','reflection_test_event',?,'fixture')",
                (summary,),
            )
        prior_thought = "The sundial is on my mind. I don't remember how the repair ended."
        db.execute("INSERT INTO diary_entries(entry,created_at) VALUES(?,CURRENT_TIMESTAMP)", (prior_thought,))
        db.commit()
        before = db.execute("SELECT count(*) FROM r2_log_conversations").fetchone()
        request_start = len(LocalOllama.requests)
        LocalOllama.reflection_recall = True
        try:
            run_idle_service(binary, workspace, url)
        finally:
            LocalOllama.reflection_recall = False
        requests = [
            request["messages"] for request in LocalOllama.requests[request_start:]
            if "The diary entry is written separately." in request["messages"][0]["content"]
            or "private first-person diary reflection" in request["messages"][0]["content"]
        ]
        assert len(requests) == 2, len(requests)
        assert "[RECALL]" in requests[0][0]["content"]
        assert "[RECALL]" not in requests[1][0]["content"]
        assert "[SENSE]" not in requests[1][0]["content"]
        assert REFLECTION_RECALL_EVENT not in requests[0][-1]["content"]
        followup = requests[1][-1]["content"]
        assert REFLECTION_RECALL_HEADING in followup and REFLECTION_RECALL_EVENT in followup
        recalled = followup.split(REFLECTION_RECALL_HEADING, 1)[1]
        if "Prior diary (what you thought at the time):" not in recalled:
            archive = db.execute(
                "SELECT original_context FROM r2_log_context_reviews "
                "WHERE instr(original_context, ?) > 0 ORDER BY id DESC LIMIT 1",
                (REFLECTION_RECALL_HEADING,),
            ).fetchone()
            assert archive is not None
            recalled = archive[0].split(REFLECTION_RECALL_HEADING, 1)[1]
        prior_at = recalled.index("Prior diary (what you thought at the time):")
        memory_at = recalled.index("Persistent memories (retrieval candidates):")
        event_at = recalled.index("Life Log (recorded events):")
        assert prior_at < recalled.index(prior_thought) < memory_at < event_at
        assert recalled.index(REFLECTION_RECALL_EVENT) > event_at
        assert "Memory indexed:" not in recalled
        assert db.execute("SELECT entry FROM diary_entries ORDER BY id DESC LIMIT 1").fetchone() == (
            REFLECTION_RECALL_ENTRY,
        )
        assert db.execute("SELECT count(*) FROM r2_log_conversations").fetchone() == before
        assert db.execute(
            "SELECT count(*) FROM r2_log_pending_learning WHERE assistant_text=?", (REFLECTION_RECALL_ENTRY,),
        ).fetchone() == (0,)
        LocalOllama.reflection_no_action = True
        try:
            run_idle_service(binary, workspace, url)
        finally:
            LocalOllama.reflection_no_action = False
        assert db.execute("SELECT entry FROM diary_entries ORDER BY id DESC LIMIT 1").fetchone() == (
            REFLECTION_NO_ACTION_ENTRY,
        )
        assert db.execute("SELECT count(*) FROM r2_log_conversations").fetchone() == before
    print("PASS: idle reflection chose a historical search and revisited an event outside its recent context.")


def recover_reflection_during_service(binary: Path, workspace: Path, url: str) -> None:
    env = runtime_environment(workspace, url, 2048)
    env["R2_SERVICE_MODE"] = "1"
    log_path = workspace.parent / "live-reflection-recovery.log"
    with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db, log_path.open("w", encoding="utf-8") as log:
        # Seed an earlier daily append to exercise the queue ordering even
        # when the preceding test drained its own reflection before exiting.
        previous = db.execute(
            "INSERT INTO diary_entries(entry,created_at) "
            "SELECT 'Earlier fixture entry awaiting Markdown publication.',created_at "
            "FROM diary_entries ORDER BY id DESC LIMIT 1"
        )
        assert previous.rowcount == 1
        previous_diary_id = previous.lastrowid
        db.execute("INSERT INTO r2_diary_pending_mirrors(diary_entry_id) VALUES(?)", (previous_diary_id,))
        db.executescript(
            "CREATE TRIGGER block_review BEFORE INSERT ON r2_log_reflection_reviews "
            "BEGIN SELECT RAISE(ABORT,'fixture rejects reflection link'); END;"
            "CREATE TRIGGER block_mirror_ack BEFORE DELETE ON r2_diary_pending_mirrors "
            # An earlier test can leave a committed daily append queued. Its
            # acknowledgement must finish before the new reflection can append.
            f"WHEN OLD.diary_entry_id>{previous_diary_id} "
            "BEGIN SELECT RAISE(IGNORE); END;"
            "CREATE TRIGGER block_diary_history BEFORE UPDATE OF log_event_id ON r2_diary_entry_links "
            f"WHEN OLD.diary_entry_id>{previous_diary_id} "
            "BEGIN SELECT RAISE(IGNORE); END;"
            "CREATE TRIGGER block_private_extraction BEFORE UPDATE OF extraction ON r2_log_pending_self_reports "
            "WHEN OLD.event_id IN (SELECT id FROM r2_log_events WHERE event_type='reflection_completed') "
            "BEGIN SELECT RAISE(IGNORE); END;"
            "CREATE TRIGGER block_private_learning BEFORE DELETE ON r2_log_pending_learning "
            "WHEN OLD.user_text='' BEGIN SELECT RAISE(IGNORE); END;"
        )
        process = subprocess.Popen([str(binary)], cwd=workspace, env=env,
                                   stdout=log, stderr=subprocess.STDOUT)

        def wait_for(predicate):
            deadline = time.monotonic() + 40
            while process.poll() is None and time.monotonic() < deadline:
                result = predicate()
                if result:
                    return result
                time.sleep(0.1)
            raise AssertionError(log_path.read_text(encoding="utf-8", errors="replace")[-20000:])

        try:
            if cognitive_fixture_enabled():
                wait_for(lambda: "R2-3PO ONLINE" in log_path.read_text(encoding="utf-8", errors="replace"))
                startup = log_path.read_text(encoding="utf-8", errors="replace")
                attached = startup.find("Recurrent storage coordinator attached to persistent scheduler.")
                assert 0 <= attached < startup.index("R2-3PO ONLINE"), startup
            diary_id, timestamp, entry = wait_for(lambda: db.execute(
                "SELECT d.id,d.created_at,d.entry FROM r2_diary_pending_reflections p "
                "JOIN diary_entries d ON d.id=p.diary_entry_id "
                "JOIN r2_diary_pending_mirrors m ON m.diary_entry_id=d.id "
                "WHERE d.id>? ORDER BY d.id LIMIT 1", (previous_diary_id,),
            ).fetchone())
            archives = db.execute(
                "SELECT archive_id FROM r2_diary_pending_reflection_reviews WHERE diary_entry_id=? ORDER BY ordinal",
                (diary_id,),
            ).fetchall()
            assert entry == REFLECTION and len(archives) == 2
            tool = db.execute(
                "SELECT result FROM r2_diary_pending_reflection_tool WHERE diary_entry_id=?", (diary_id,),
            ).fetchone()
            assert tool is not None and SENSE_RESULT in tool[0], tool
            daily = workspace / "R2_Diary" / (timestamp[:10] + ".md")
            marker = f"\n\n## {timestamp}\n\n{entry}\n"
            wait_for(lambda: daily.exists() and marker in daily.read_text(encoding="utf-8"))
            assert not db.execute(
                "SELECT 1 FROM r2_diary_pending_mirrors WHERE diary_entry_id=?", (previous_diary_id,),
            ).fetchone()
            pointer_event = db.execute(
                "SELECT id FROM r2_log_events WHERE event_type='diary_entry_linked' "
                "AND source='r2_diary.c' AND details GLOB ?", (f"diary_entry_id={diary_id};*",),
            ).fetchone()
            assert pointer_event is not None
            assert db.execute(
                "SELECT log_event_id,memory_indexed FROM r2_diary_entry_links WHERE diary_entry_id=?",
                (diary_id,),
            ).fetchone() == (None, 0)
            db.executescript(
                "DROP TRIGGER block_review; DROP TRIGGER block_mirror_ack; DROP TRIGGER block_diary_history;"
            )
            wait_for(lambda: not db.execute(
                "SELECT 1 FROM r2_diary_pending_reflections WHERE diary_entry_id=? UNION ALL "
                "SELECT 1 FROM r2_diary_pending_mirrors WHERE diary_entry_id=?", (diary_id, diary_id),
            ).fetchone())
            wait_for(lambda: db.execute(
                "SELECT log_event_id,memory_indexed FROM r2_diary_entry_links WHERE diary_entry_id=?",
                (diary_id,),
            ).fetchone() == (pointer_event[0], 1))
            assert db.execute(
                "SELECT id FROM r2_log_events WHERE event_type='diary_entry_linked' "
                "AND source='r2_diary.c' AND details GLOB ?", (f"diary_entry_id={diary_id};*",),
            ).fetchall() == [pointer_event]
            assert db.execute(
                "SELECT event_id FROM r2_sensory_journal_diary_links WHERE diary_entry_id=?",
                (diary_id,),
            ).fetchall() == [pointer_event]
            assert db.execute(
                "SELECT r.archive_id FROM r2_log_reflection_reviews r "
                "JOIN r2_sensory_journal_reflection_links l ON l.event_id=r.event_id "
                "WHERE l.diary_entry_id=? ORDER BY r.ordinal", (diary_id,),
            ).fetchall() == archives
            assert daily.read_text(encoding="utf-8").count(marker) == 1
            source = db.execute(
                "SELECT event_id FROM r2_sensory_journal_reflection_links WHERE diary_entry_id=?",
                (diary_id,),
            ).fetchone()[0]
            assert db.execute(
                "SELECT assistant_text,extraction FROM r2_log_pending_self_reports WHERE event_id=?",
                (source,),
            ).fetchone() == (REFLECTION, None)
            assert db.execute(
                "SELECT user_text,assistant_text,tool_result FROM r2_log_pending_learning WHERE event_id=?",
                (source,),
            ).fetchone() == ("", REFLECTION, tool[0])
            assert not db.execute(
                "SELECT 1 FROM r2_diary_pending_reflection_tool WHERE diary_entry_id=?", (diary_id,),
            ).fetchone()
            wait_for(lambda: f"Persistent memory transaction failed for event {source}."
                     in log_path.read_text(encoding="utf-8", errors="replace"))
            with LocalOllama.lock:
                before_recovery = len(LocalOllama.requests)
            db.executescript("DROP TRIGGER block_private_extraction; DROP TRIGGER block_private_learning;")
            wait_for(lambda: not db.execute(
                "SELECT 1 FROM r2_log_pending_self_reports WHERE event_id=? UNION ALL "
                "SELECT 1 FROM r2_log_pending_learning WHERE event_id=?", (source, source),
            ).fetchone())
            assert db.execute(
                "SELECT s.description,s.origin,l.notes FROM r2_log_links l "
                "JOIN r2_log_inner_states s ON s.event_id=l.to_event_id "
                "WHERE l.from_event_id=? AND l.relationship='extracts_self_state'", (source,),
            ).fetchall() == [("Kept earlier evidence separate.",
                               "private R2 diary reflection; model-extracted with quoted evidence",
                               PRIVATE_REFLECTION_QUOTE)]
            assert db.execute(
                "SELECT e.details FROM r2_log_links l JOIN r2_log_events e ON e.id=l.from_event_id "
                "WHERE l.to_event_id=? AND l.relationship='memory_learned_from'", (source,),
            ).fetchall() == [(PRIVATE_TOOL_MEMORY,)]
            with LocalOllama.lock:
                assert any(
                    any("memory-evaluation system" in m["content"] for m in request["messages"])
                    and any(("PRIVATE R2 REFLECTION" in m["content"] and REFLECTION in m["content"]
                             and tool[0] in m["content"] and "LATEST USER MESSAGE" not in m["content"])
                            for m in request["messages"])
                    for request in LocalOllama.requests[before_recovery:]
                )
            process.terminate()
            assert process.wait(timeout=15) == 0
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
    print("PASS: live service recovered diary history, reflection links, mirror, private extraction and learning.")


def recover_learning_after_restart(binary: Path, workspace: Path, url: str) -> None:
    with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db:
        db.executescript(
            "CREATE TRIGGER ignore_learning_ack BEFORE DELETE ON r2_log_pending_learning "
            "WHEN OLD.user_text LIKE '%R2_LEARNING_RESTART_71412%' BEGIN SELECT RAISE(IGNORE); END;"
            "CREATE TRIGGER ignore_self_report_branch BEFORE INSERT ON r2_alternate_self_branches "
            "WHEN NEW.scenario='Build a spare copper bridge.' BEGIN SELECT RAISE(IGNORE); END;"
            "CREATE TRIGGER ignore_live_archive BEFORE INSERT ON r2_log_conversations "
            "WHEN NEW.user_text LIKE '%R2_LEARNING_RESTART_71412%' BEGIN SELECT RAISE(IGNORE); END;"
        )
        def extracted_requests():
            with LocalOllama.lock:
                return sum(
                    any("strict structured data extractor" in m["content"] for m in r["messages"])
                    and any(SELF_REPORT_REPLY in m["content"] for m in r["messages"])
                    for r in LocalOllama.requests
                )

        for phase in ("blocked", "restart", "acknowledge"):
            log_path = workspace.parent / f"learning-{phase}.log"
            with log_path.open("w", encoding="utf-8") as log:
                process = subprocess.Popen(
                    [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 8192),
                    stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True,
                )
                assert process.stdin is not None
                try:
                    if phase == "blocked":
                        process.stdin.write(f"talk {LEARNING_RESTART_REQUEST}\n")
                        process.stdin.flush()
                    deadline = time.monotonic() + 30
                    while process.poll() is None and time.monotonic() < deadline:
                        if phase == "blocked" and "Persistent memory transaction failed" in log_path.read_text(errors="replace"):
                            break
                        if phase == "restart" and db.execute(
                            "SELECT 1 FROM memories WHERE memory=?", (RESTART_MEMORY,),
                        ).fetchone():
                            break
                        if phase == "acknowledge" and not db.execute(
                            "SELECT 1 FROM r2_log_pending_self_reports WHERE event_id=?", (source,),
                        ).fetchone():
                            break
                        time.sleep(0.1)
                    else:
                        raise AssertionError(log_path.read_text(errors="replace")[-20000:])
                    pending = db.execute(
                        "SELECT event_id,assistant_text FROM r2_log_pending_learning WHERE user_text=?",
                        (LEARNING_RESTART_REQUEST,),
                    ).fetchall()
                    stored = db.execute("SELECT count(*) FROM memories WHERE memory=?", (RESTART_MEMORY,)).fetchone()
                    if phase == "blocked":
                        assert len(pending) == 1 and pending[0][1] == SELF_REPORT_REPLY, pending
                        source = pending[0][0]
                        assert stored == (0,), stored
                        assert db.execute(
                            "SELECT user_text,assistant_text FROM r2_log_pending_conversations WHERE event_id=?",
                            (source,),
                        ).fetchone() == (LEARNING_RESTART_REQUEST, SELF_REPORT_REPLY)
                        db.execute("DROP TRIGGER ignore_live_archive")
                        archive = None
                        deadline = time.monotonic() + 15
                        while process.poll() is None and time.monotonic() < deadline:
                            archive = db.execute(
                                "SELECT user_text,assistant_text FROM r2_log_conversations WHERE event_id=?",
                                (source,),
                            ).fetchone()
                            if archive is not None:
                                break
                            time.sleep(0.1)
                        assert archive == (LEARNING_RESTART_REQUEST, SELF_REPORT_REPLY)
                        assert db.execute(
                            "SELECT 1 FROM r2_log_pending_conversations WHERE event_id=?", (source,),
                        ).fetchone() is None
                        assert db.execute(
                            "SELECT assistant_text,extraction FROM r2_log_pending_self_reports WHERE event_id=?",
                            (source,),
                        ).fetchone() == (SELF_REPORT_REPLY, SELF_REPORT_EXTRACTION)
                        receipts = db.execute(
                            "SELECT child_event_id FROM r2_log_self_report_records WHERE parent_event_id=? ORDER BY ordinal",
                            (source,),
                        ).fetchall()
                        assert len(receipts) == 2, receipts
                        assert db.execute(
                            "SELECT count(*) FROM r2_alternate_self_branches WHERE scenario=?",
                            (SELF_REPORT_SCENARIO,),
                        ).fetchone() == (0,)
                    else:
                        assert pending == [] and stored == (1,)
                        assert db.execute(
                            "SELECT count(*) FROM r2_log_links l JOIN r2_log_events e ON e.id=l.from_event_id "
                            "WHERE l.relationship='memory_learned_from' AND l.to_event_id=? AND e.details=?",
                            (source, RESTART_MEMORY),
                        ).fetchone() == (1,)
                        assert db.execute(
                            "SELECT count(*) FROM r2_log_pending_self_reports WHERE event_id=?",
                            (source,),
                        ).fetchone() == (int(phase == "restart"),)
                        assert db.execute(
                            "SELECT l.to_event_id,l.notes FROM r2_log_links l WHERE l.from_event_id=? "
                            "AND l.relationship IN ('extracts_self_state','contains_hypothetical') ORDER BY l.id",
                            (source,),
                        ).fetchall() == [
                            (receipts[0][0], "I intend to inspect the copper bridge."),
                            (receipts[1][0], "Hypothetically, I could build a spare bridge."),
                        ]
                        assert db.execute(
                            "SELECT log_event_id FROM r2_alternate_self_branches WHERE scenario=?",
                            (SELF_REPORT_SCENARIO,),
                        ).fetchall() == [receipts[1]]
                    assert extracted_requests() == 1
                    process.terminate()
                    assert process.wait(timeout=15) == 0
                finally:
                    if process.poll() is None:
                        process.kill()
                        process.wait()
                    process.stdin.close()
            if phase == "blocked":
                db.executescript(
                    "DROP TRIGGER ignore_learning_ack; DROP TRIGGER ignore_self_report_branch;"
                    "CREATE TRIGGER ignore_self_report_ack BEFORE DELETE ON r2_log_pending_self_reports "
                    "WHEN OLD.assistant_text LIKE 'I intend to inspect the copper bridge.%' "
                    "BEGIN SELECT RAISE(IGNORE); END;"
                )
            elif phase == "restart":
                db.executescript("DROP TRIGGER ignore_self_report_ack;")
    print("PASS: restart recovered learning, reused the staged extraction and completed the original hypothetical branch.")


def recover_completed_hands_result(binary: Path, workspace: Path, url: str) -> None:
    with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db:
        logfile = workspace.parent / "durable-hands.log"
        env = runtime_environment(workspace, url, 8192)
        with logfile.open("w", encoding="utf-8") as out:
            proc = subprocess.Popen([str(binary)], cwd=workspace, env=env, stdin=subprocess.PIPE,
                                    stdout=out, stderr=subprocess.STDOUT, text=True)
            try:
                assert proc.stdin is not None
                proc.stdin.write(f"talk {HANDS_QUEUE_REQUEST}\n")
                proc.stdin.flush()
                deadline = time.monotonic() + 20
                while proc.poll() is None and time.monotonic() < deadline:
                    result = db.execute(
                        "SELECT outcome_id,result FROM r2_log_hands_results WHERE delivered_to IS NULL;"
                    ).fetchone()
                    if result:
                        break
                    time.sleep(0.1)
                else:
                    raise AssertionError(logfile.read_text(errors="replace")[-16000:])
                outcome, exact = result
                assert exact.endswith(f"Output:\n{HANDS_RESULT}\n"), exact
                proc.kill()
                assert proc.wait(timeout=10) < 0
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()
                proc.stdin.close()

        rejected = subprocess.run(
            [str(binary)], cwd=workspace, env=env,
            input=f"talk {HANDS_REJECTED_REPLY_REQUEST}\nexit\n",
            text=True, capture_output=True, timeout=30, check=True,
        )
        assert "[R2 Runtime] I couldn't produce a reply to this turn." in rejected.stdout, rejected
        assert "R2-3PO: I couldn't produce a reply" not in rejected.stdout, rejected
        assert rejected.stderr.count("[R2 Prompt Audit] stage=conversation-answer ") == 1, rejected
        assert db.execute(
            "SELECT delivered_to FROM r2_log_hands_results WHERE outcome_id=?", (outcome,),
        ).fetchone() == (None,)

        db.executescript(
            "CREATE TRIGGER retain_fallback_learning BEFORE DELETE ON r2_log_pending_learning "
            f"WHEN OLD.user_text='{HANDS_ACTION_FALLBACK_REQUEST}' "
            "BEGIN SELECT RAISE(IGNORE); END; "
            "CREATE TRIGGER reject_fallback_self_report BEFORE INSERT ON r2_log_pending_self_reports "
            "WHEN NEW.assistant_text LIKE '%Here is the recorded result:%hands-fallback-note.txt%' "
            "BEGIN SELECT RAISE(ABORT,'runtime fallback must never become a self report'); END;"
        )
        try:
            fallback = subprocess.run(
                [str(binary)], cwd=workspace, env=env,
                input=f"talk {HANDS_ACTION_FALLBACK_REQUEST}\nexit\n",
                text=True, capture_output=True, timeout=30, check=True,
            )
            assert "Here is the recorded result:" in fallback.stdout, fallback.stdout + fallback.stderr
            assert (workspace / HANDS_ACTION_FALLBACK_FILE).read_bytes() == FOLLOWUP_FILE_CONTENT.encode()
            assert db.execute(
                "SELECT delivered_to FROM r2_log_hands_results WHERE outcome_id=?", (outcome,),
            ).fetchone() == (None,)
            row = db.execute(
                "SELECT c.assistant_text,l.assistant_text,l.tool_result "
                "FROM r2_log_conversations c JOIN r2_log_pending_learning l USING(event_id) "
                "WHERE c.user_text=?", (HANDS_ACTION_FALLBACK_REQUEST,),
            ).fetchone()
            assert row and "Here is the recorded result:" in row[0] and row[1] == "", row
            assert HANDS_ACTION_FALLBACK_FILE in row[2], row
        finally:
            db.executescript("DROP TRIGGER retain_fallback_learning; DROP TRIGGER reject_fallback_self_report;")

        db.executescript(
            "CREATE TRIGGER block_hands_delivery BEFORE UPDATE OF delivered_to ON r2_log_hands_results "
            "BEGIN SELECT RAISE(IGNORE); END;"
        )
        conversation(binary, workspace, url, (HANDS_READ_REQUEST,), 8192)
        assert db.execute(
            "SELECT delivered_to FROM r2_log_hands_results WHERE outcome_id=?", (outcome,),
        ).fetchone() == (None,)
        assert db.execute(
            "SELECT count(*) FROM r2_log_links WHERE to_event_id=? AND relationship='hands_result_in_context'",
            (outcome,),
        ).fetchone() == (0,)
        db.executescript("DROP TRIGGER block_hands_delivery;")
        with LocalOllama.lock:
            cutoff = len(LocalOllama.requests)
        conversation(binary, workspace, url, (HANDS_READ_REQUEST, "The next unrelated turn."), 8192)
        with LocalOllama.lock:
            requests = LocalOllama.requests[cutoff:]
            tagged = "[R2_INTERNAL_TOOL_RESULT]\n" + exact
            assert any(any(message["content"] == tagged for message in request["messages"])
                       and any(message["content"] == HANDS_READ_REQUEST for message in request["messages"])
                       for request in requests)
            assert all(not any(message["content"] == tagged for message in request["messages"])
                       for request in requests
                       if any(message["content"] == "The next unrelated turn." for message in request["messages"]))
        assert db.execute(
            "SELECT r.result,c.user_text FROM r2_log_hands_results r "
            "JOIN r2_log_links l ON l.to_event_id=r.outcome_id AND l.from_event_id=r.delivered_to "
            "AND l.relationship='hands_result_in_context' "
            "JOIN r2_log_conversations c ON c.event_id=r.delivered_to WHERE r.outcome_id=?", (outcome,),
        ).fetchall() == [(exact, HANDS_READ_REQUEST)]
    print("PASS: exact Hands output survived a crash and rejected acknowledgement, then reached one linked turn.")


def gameboy_shell_cartridge_name(binary: Path, workspace: Path, url: str) -> None:
    root = workspace / "Game Boy Device"
    cartridges = root / "Cartridges"
    cartridges.mkdir(parents=True)
    console = root / "GameBoyAdvance"
    shutil.copyfile(REPO / "GameBoyAdvance.py", console)
    console.chmod(0o700)
    filename = "Metroid  Fusion (Europe).gba"
    cartridge = cartridges / filename
    cartridge.write_bytes(bytes(0x200))
    env = runtime_environment(workspace, url, 4096)
    env.update(R2_GAMEBOY_ROOT=str(root), R2_GAMEBOY_EXECUTABLE=str(console))
    commands = (
        f"gameboy move {filename} shelf\n"
        f"gameboy move {filename} pockets\n"
        f"gameboy insert {filename}\n"
        "exit\n"
    )
    result = subprocess.run(
        [str(binary)], cwd=workspace, env=env, input=commands,
        text=True, capture_output=True, timeout=20,
    )
    assert result.returncode == 0, result.stdout + result.stderr
    assert f"Inserted cartridge: {cartridge.stem}" in result.stdout, result.stdout
    with sqlite3.connect(root / "gameboy.db") as db:
        assert db.execute("SELECT rom_path FROM cartridge_slot").fetchone() == (str(cartridge),)
    with sqlite3.connect(root / "State" / "console_state.db") as db:
        assert db.execute(
            "SELECT details FROM console_events WHERE event_type='cartridge_moved' ORDER BY id"
        ).fetchall() == [
            (f"Filename={filename}; destination=shelf.",),
            (f"Filename={filename}; destination=pockets.",),
        ]
    print("PASS: production shell preserved a Game Boy cartridge filename through move and insert.")


def oversized_imagination_request(binary: Path, workspace: Path, url: str) -> None:
    request_bytes = IMAGINE_REQUEST.encode("utf-8")
    assert len(request_bytes) > 8192
    start = len(LocalOllama.requests)
    conversation(binary, workspace, url, (IMAGINE_TURN,), 2048)

    fragments = []
    final_requests = []
    for payload in LocalOllama.requests[start:]:
        for message in payload["messages"]:
            content = message["content"]
            if (message["role"] == "user"
                    and content.startswith("EVIDENCE REVIEW\nRequest: Review the complete original imagination request.")
                    and "\nRound 0," in content.split("BEGIN FRAGMENT", 1)[0]):
                fragments.append(content.split("BEGIN FRAGMENT\n", 1)[1].encode("utf-8"))
            if message["role"] == "user" and content.startswith("USER'S IMAGINATION REQUEST (review notes"):
                assert IMAGINE_NOTE in content
                final_requests.append(content)
    assert b"".join(fragments) == request_bytes
    assert len(final_requests) == 1

    with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db:
        rows = db.execute(
            "SELECT b.id,b.scenario,b.conclusion,b.imagination_context,h.scenario,e.category "
            "FROM r2_alternate_self_branches b JOIN r2_log_hypotheticals h ON h.event_id=b.log_event_id "
            "JOIN r2_log_events e ON e.id=b.log_event_id WHERE b.scenario=?", (IMAGINE_REQUEST,),
        ).fetchall()
    assert len(rows) == 1
    branch_id, scenario, result, evidence, logged_scenario, category = rows[0]
    assert scenario == logged_scenario == IMAGINE_REQUEST and category == "hypothetical"
    assert result == IMAGINE_RESULT and "IMAGINATION REQUEST REVIEW" in evidence
    restarted = subprocess.run(
        [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 2048),
        input=f"alternate show {branch_id}\nexit\n", capture_output=True, text=True,
        check=True, timeout=30,
    )
    assert IMAGINE_REQUEST in restarted.stdout and IMAGINE_RESULT in restarted.stdout
    print("PASS: an over-8-KiB request reached Imagination in full and survived restart in Choice Lab and Life Log.")


def unreadable_startup_snapshot(binary: Path, workspace: Path, url: str) -> None:
    database = workspace / "R2" / "r2_memory.db"
    exact = "unreadable\x00startup fixture"
    with sqlite3.connect(database) as db:
        row_id = db.execute(
            "INSERT INTO memories(memory,category,created_at,updated_at) "
            "VALUES(?,'fixture','2036-01-01','2036-01-01')", (exact,),
        ).lastrowid
    try:
        query = "Hello R2, the azurite startup fixture is here."
        run = subprocess.run(
            [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 8192),
            input=f"{query}\nexit\n", capture_output=True, text=True, check=True, timeout=30,
        )
        assert "Startup omitted 1 record(s) with embedded NUL bytes" in run.stderr
        assert run.stderr.count("[R2 Prompt Audit] stage=conversation-answer ") == 1, run.stderr
        assert "R2-3PO: " + REPLY in run.stdout
        with sqlite3.connect(database) as db:
            assert db.execute("SELECT memory FROM memories WHERE id=?", (row_id,)).fetchone() == (exact,)
    finally:
        with sqlite3.connect(database) as db:
            db.execute("DELETE FROM memories WHERE id=?", (row_id,))
    print("PASS: an invalid startup record preserved the source bytes and allowed one first answer.")


def oversized_startup_memory(binary: Path, workspace: Path, url: str) -> None:
    database = workspace / "R2" / "r2_memory.db"
    exact = "LONG_STARTUP_MEMORY_4982 " + ("é" * (17 * 1024 * 1024)) + " end of record ☃"
    digest = hashlib.sha256(exact.encode("utf-8")).digest()
    with sqlite3.connect(database) as db:
        row = db.execute(
            "INSERT INTO memories(memory,category,created_at,updated_at) "
            "VALUES(?,'fixture','2035-01-01','2035-01-01')", (exact,),
        ).lastrowid
    del exact
    for _ in range(2):
        run = subprocess.run(
            [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 2048),
            input="exit\n", capture_output=True, text=True, check=True, timeout=30,
        )
        assert "R2-3PO ONLINE" in run.stdout and "[R2-3PO shut down.]" in run.stdout
    with sqlite3.connect(database) as db:
        (stored,) = db.execute("SELECT memory FROM memories WHERE id=?", (row,)).fetchone()
        assert hashlib.sha256(stored.encode("utf-8")).digest() == digest
    print("PASS: startup and restart retained an exact 34-MiB memory outside the pinned prompt.")


def legacy_memory_only_startup(binary: Path, workspace: Path, url: str) -> None:
    saved_workspace = workspace.with_name("earlier-workspace")
    workspace.rename(saved_workspace)
    try:
        home = workspace / "R2"
        home.mkdir(parents=True)
        memory = home / "r2_memory.db"
        prior_diary = "I put the legacy plum away and wondered when I would eat it."
        recall_query = "What do you remember about the legacy plum?"
        with sqlite3.connect(memory) as db:
            db.executescript(
                "CREATE TABLE r2_fridge_items(name TEXT PRIMARY KEY, qty INTEGER, "
                "description TEXT, fullness REAL, energy REAL, ingredients TEXT, taste TEXT);"
                "INSERT INTO r2_fridge_items VALUES('legacy plum',2,'migrated stock',25,4,'plum','tart');"
                "CREATE TABLE memories(id INTEGER PRIMARY KEY,memory TEXT,category TEXT);"
                "INSERT INTO memories VALUES(1,'I remember hearing about a fictional mango.','experience');"
            )
            db.execute("CREATE TABLE diary_entries(id INTEGER PRIMARY KEY, entry TEXT, created_at TEXT)")
            db.execute("INSERT INTO diary_entries VALUES (1, ?, '2024-01-01 15:00:00')", (prior_diary,))
        assert list(home.iterdir()) == [memory]
        request_start = len(LocalOllama.requests)
        for phase, commands in enumerate((
            "fridge eat legacy plum\nexit\n",
            "fridge eat legacy plum\nexit\n",
            f"{recall_query}\nexit\n",
        )):
            if phase == 1:
                # An old or interrupted projection can lag the saved preference.
                with closing(sqlite3.connect(home / "r2_addictions.db")) as habits, habits:
                    updated = habits.execute(
                        "UPDATE addiction_targets SET enjoyment=75 WHERE target='legacy plum'"
                    )
                    assert updated.rowcount == 1
                    habits.executescript(
                        "CREATE TABLE fixture_choice_snapshot(enjoyment INTEGER);"
                        "CREATE TRIGGER fixture_capture_choice AFTER INSERT ON addiction_events "
                        "WHEN NEW.target='legacy plum' AND NEW.event_kind='choice' BEGIN "
                        "INSERT INTO fixture_choice_snapshot SELECT enjoyment FROM addiction_targets "
                        "WHERE target=NEW.target; END;"
                    )
            run = subprocess.run(
                [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 8192),
                input=commands, text=True, capture_output=True, timeout=30, check=True,
            )
            assert "R2-3PO ONLINE" in run.stdout and "[R2-3PO shut down.]" in run.stdout
        recall_requests = [
            request for request in LocalOllama.requests[request_start:]
            if request["messages"][0]["content"].startswith(CONVERSATION_POLICIES)
            and request["messages"][-1] == {"role": "user", "content": recall_query}
        ]
        assert len(recall_requests) == 1, len(recall_requests)
        recalled = recall_requests[0]["messages"][0]["content"]
        assert prior_diary in recalled, recalled
        assert "R2 ate legacy plum directly from the fridge." in recalled, recalled
        assert "The recorded tart taste suits me." in recalled, recalled
        with closing(sqlite3.connect(memory)) as db:
            assert db.execute("SELECT entry,created_at FROM diary_entries WHERE id=1").fetchone() == (
                prior_diary, "2024-01-01 15:00:00",
            )
            assert db.execute("SELECT assistant_text FROM r2_log_conversations WHERE user_text=?",
                              (recall_query,)).fetchall() == [(REPLY,)]
            assert db.execute(
                "SELECT count(*) FROM r2_log_events WHERE event_type='food_consumed' "
                "AND instr(details,'Food=legacy plum;')>0 AND instr(details,'food source=fridge database')>0"
            ).fetchone() == (2,)
            assert db.execute("SELECT qty FROM r2_fridge_items").fetchall() == [(2,)]
            assert db.execute("SELECT memory FROM memories WHERE id=1").fetchone() == (
                "I remember hearing about a fictional mango.",)
            assert db.execute(
                "SELECT count(*) FROM r2_log_events WHERE event_type='fridge_food_consumed' "
                "AND instr(details,'legacy plum')>0"
            ).fetchone() == (2,)
            with closing(sqlite3.connect(home / "r2_rewards.db")) as rewards:
                reward = rewards.execute(
                    "SELECT points,log_event_id FROM reward_events WHERE target='legacy plum' "
                    "AND source='food_consumed' ORDER BY id"
                ).fetchall()
            assert len(reward) == 2 and len({event for _, event in reward}) == 2, reward
            for points, event in reward:
                assert points == 2 and db.execute(
                    "SELECT event_type FROM r2_log_events WHERE id=?", (event,),
                ).fetchone() == ("enjoyment_changed",), reward
        with closing(sqlite3.connect(home / "r2_reality.db")) as db:
            assert db.execute(
                "SELECT ingredients,taste,satisfaction,notes FROM r2_food_experiences "
                "WHERE food_name='legacy plum' ORDER BY id"
            ).fetchall() == [("plum", "tart", 2, "The recorded tart taste suits me.")] * 2
            assert db.execute(
                "SELECT satisfaction_sum,rating_count FROM r2_food_preferences WHERE food_name='legacy plum'"
            ).fetchone() == (4, 2)
        with closing(sqlite3.connect(home / "r2_fridge.db")) as db:
            assert db.execute("SELECT name,quantity FROM r2_fridge_items").fetchall() == []
        with closing(sqlite3.connect(home / "r2_addictions.db")) as db:
            assert db.execute("SELECT enjoyment FROM fixture_choice_snapshot").fetchall() == [(100,)]
            assert db.execute(
                "SELECT event_kind,source,enjoyment FROM addiction_events "
                "WHERE target='legacy plum' ORDER BY id"
            ).fetchall() == [("choice", "eating", 50), ("enjoyment", "food_feedback", 100),
                             ("choice", "eating", 100), ("enjoyment", "food_feedback", 100)]
        stores = [
            home / f"r2_{name}.db"
            for name in ("memory", "reality", "fridge", "rewards", "addictions")
        ]
        for path in stores:
            with closing(sqlite3.connect(path)) as db:
                assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)], path.name
                assert db.execute("PRAGMA foreign_key_check").fetchall() == [], path.name
        print("PASS: legacy diary and migrated stock fed an action across all five stores and the next reply after restart.")

        original = {path: path.read_bytes() for path in stores}
        for path in stores:
            saved_store = path.with_suffix(".fixture-backup")
            path.rename(saved_store)
            try:
                run = subprocess.run(
                    [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 8192),
                    input="exit\n", text=True, capture_output=True, timeout=30,
                )
                assert run.returncode != 0 and "R2-3PO ONLINE" not in run.stdout, run
                assert f"Required initialized database is missing or invalid: {path.name}" in run.stderr, run
                assert not path.exists(), path
                assert all(other.read_bytes() == original[other] for other in stores if other != path)
            finally:
                saved_store.replace(path)
        last_store = stores[-1]
        saved_store = last_store.with_suffix(".fixture-backup")
        marker = home / ".r2-database-set-initialized"

        def check_refused(reason: str) -> None:
            before = {path: path.read_bytes() for path in stores if path.exists()}
            stopped = subprocess.run(
                [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 8192),
                input="exit\n", text=True, capture_output=True, timeout=30,
            )
            assert stopped.returncode != 0 and "R2-3PO ONLINE" not in stopped.stdout
            assert reason in stopped.stderr, stopped.stderr
            assert all(path.read_bytes() == data for path, data in before.items())
            assert all(not path.exists() for path in stores if path not in before)

        last_store.rename(saved_store)
        try:
            last_store.write_bytes(b"This fixture is a corrupt SQLite store.")
            check_refused("Database failed read-only startup verification")
            last_store.unlink()
            with closing(sqlite3.connect(last_store)) as decoy:
                decoy.execute("CREATE TABLE unrelated(note TEXT)")
            check_refused("Could not verify expected table addiction_events")
            last_store.unlink()
            last_store.hardlink_to(memory)
            check_refused("Database paths share the same file")
            last_store.unlink()
            marker.unlink()
            check_refused("Incomplete database set at startup")
            assert not marker.exists()
        finally:
            saved_store.replace(last_store)

        sidecar = last_store.with_name(last_store.name + "-wal")
        sidecar.symlink_to(memory)
        try:
            check_refused("Invalid SQLite sidecar at startup")
        finally:
            sidecar.unlink()
        sidecar.hardlink_to(memory)
        try:
            check_refused("Invalid SQLite sidecar at startup")
        finally:
            sidecar.unlink()
        if os.geteuid() != 0:
            mode = last_store.stat().st_mode & 0o777
            last_store.chmod(0o400)
            try:
                check_refused("Database is not readable and writable")
            finally:
                last_store.chmod(mode)
        print("PASS: unsafe database layouts failed before modifying any fixture store.")
        recovered = subprocess.run(
            [str(binary)], cwd=workspace, env=runtime_environment(workspace, url, 8192),
            input="exit\n", text=True, capture_output=True, timeout=30, check=True,
        )
        assert "R2-3PO ONLINE" in recovered.stdout and "[R2-3PO shut down.]" in recovered.stdout
        assert marker.is_file()
        print("PASS: an initialized workspace refused all five missing-store cases and reopened after restoration.")
    finally:
        workspace.rename(workspace.with_name("legacy-workspace"))
        saved_workspace.rename(workspace)


def main() -> int:
    LocalOllama.requests = []
    with tempfile.TemporaryDirectory(prefix="r2-offline-chat-") as tmp:
        base = Path(tmp)
        binary = compile_core(base)
        workspace = base / "workspace"
        server, thread = serve()
        contexts = (2048, 4096, 8192, 16384)
        selected_context = os.environ.get("R2_OLLAMA_NUM_CTX")
        if selected_context:
            contexts = (int(selected_context),)
        turns: list[tuple[int, str]] = []
        try:
            url = f"http://127.0.0.1:{server.server_port}"
            for context in contexts:
                first, followup, second = (
                    f"{marker} CTX_{context}" for marker in (FIRST, FOLLOWUP, SECOND)
                )
                conversation(binary, workspace, url, (first, followup), context)
                restarted = conversation(binary, workspace, url, (second,), context)
                if cognitive_fixture_enabled():
                    attached = restarted.find("Recurrent storage coordinator attached to persistent scheduler.")
                    first_retrieval = restarted.find("[R2 Context] Turn retrieval profile=")
                    assert 0 <= attached < first_retrieval, restarted
                    assert "Reasoning activation failed" not in restarted
                turns.extend((context, marker) for marker in (first, followup, second))
            sentinel = workspace / "hidden-sentinel.txt"
            sentinel.write_bytes(b"private planned action must remain inert")
            send_reported_greeting(binary, workspace, url)
            second_turn_during_post_turn_learning(binary, workspace, url)
            manual_diary_during_post_turn_learning(binary, workspace, url)
            generate_first_greeting(binary, workspace, url)
            complete_post_action_response(binary, workspace, url)
            preserve_robot_identity(binary, workspace, url)
            preserve_learned_self_history(binary, workspace, url)
            learn_when_model_returns_no_answer(binary, workspace, url)
            conversation(binary, workspace, url, (WRITE_REQUEST,), 2048)
            assert sentinel.read_bytes() == b"private planned action must remain inert"
            assert (workspace / "literal-fixture.txt").read_bytes() == EXACT_FILE.encode("utf-8")
            with sqlite3.connect(workspace / "R2" / "r2_memory.db") as db:
                assert db.execute(
                    "SELECT COUNT(*) FROM diary_entries WHERE entry LIKE '%FOLLOWUP_PRIVATE_CONTROL_SENTINEL%'"
                ).fetchone() == (0,)
            oversized_typed_turn(binary, workspace, url)
            oversized_action_result(binary, workspace, url)
            oversized_user_and_action(binary, workspace, url)
            compact_age_continuity(binary, workspace, url)
            oversized_original_archive(binary, workspace, url)
            autonomous_cycle(binary, workspace, url)
            interrupt_partial_terminal_line(binary, workspace, url)
            interrupt_foreground_reply(binary, workspace, url)
            for controlling in (True, False):
                close_terminal_during_foreground_reply(binary, workspace, url, controlling)
            reflection_after_long_foreground_turn(binary, workspace, url)
            recover_reflection_during_service(binary, workspace, url)
            recover_learning_after_restart(binary, workspace, url)
            recover_completed_hands_result(binary, workspace, url)
            gameboy_shell_cartridge_name(binary, workspace, url)
            oversized_imagination_request(binary, workspace, url)
            unreadable_startup_snapshot(binary, workspace, url)
            oversized_startup_memory(binary, workspace, url)
            legacy_memory_only_startup(binary, workspace, url)
            preserve_immediate_followup_after_restart(binary, workspace, url)
            recall_archived_vision_without_live_input(binary, workspace, url)
            uninterrupted_mixed_topic_continuity(binary, workspace, url)
            novel_ambiguous_direct_retrieval(binary, workspace, url)
            if cognitive_fixture_enabled():
                preserve_older_cognitive_cue(binary, workspace, url)
            autonomously_recall_past_event(binary, workspace, url)
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=3)
        for context, marker in turns:
            requests = [
                request for request in LocalOllama.requests
                if request.get("options", {}).get("num_ctx") == context
                and any(isinstance(item, dict) and item.get("role") == "user"
                        and item.get("content") == marker for item in request.get("messages", []))
            ]
            if not requests:
                raise AssertionError(f"Exact turn {marker} never reached an answer request at {context}")
            if marker.startswith(FOLLOWUP) and not any(
                item.get("role") == "system" and "\n\nPERSISTENT REALITY CONTEXT" in item["content"]
                and "POCKETS" in item["content"].upper()
                for request in requests for item in request.get("messages", [])
                if isinstance(item, dict) and isinstance(item.get("content"), str)
            ):
                raise AssertionError(f"Pocket inventory view was missing in the answer request at {context}")
            if marker.startswith(FOLLOWUP) and not any(
                item.get("role") == "tool" and item["content"].startswith("[R2_INTERNAL_TOOL_RESULT]\n")
                and "REAL WORLD RESULT" in item["content"]
                for request in requests for item in request.get("messages", [])
                if isinstance(item, dict) and isinstance(item.get("content"), str)
            ):
                raise AssertionError(f"Exact action outcome was missing from the follow-up at {context}")

        if cognitive_fixture_enabled():
            for owner in ("workspace", "queue", "index"):
                with closing(sqlite3.connect(f"file:{workspace / f'cognitive-{owner}.db'}?mode=ro", uri=True)) as db:
                    assert db.execute("PRAGMA application_id;").fetchone()[0] != 0
                    assert not db.execute("PRAGMA foreign_key_check;").fetchall()
            with closing(sqlite3.connect(f"file:{workspace / 'cognitive-index.db'}?mode=ro", uri=True)) as index:
                assert index.execute("SELECT count(*) FROM ci_turn_feed;").fetchone()[0] > 0
            print("PASS: opted-in scheduler persisted a native turn feed across restarts.")
        memory_db = workspace / "R2" / "r2_memory.db"
        expected = [marker for _, marker in turns]
        placeholders = ",".join("?" for _ in expected)
        with sqlite3.connect(f"file:{memory_db}?mode=ro", uri=True) as db:
            rows = db.execute(
                "SELECT user_text,assistant_text FROM r2_log_conversations "
                f"WHERE user_text IN ({placeholders}) ORDER BY event_id",
                expected,
            ).fetchall()
            if [row[0] for row in rows] != expected:
                raise AssertionError(f"Typed conversation history lost after restart: {rows!r}")
            if any(row[1] != REPLY for row in rows):
                raise AssertionError("Persisted assistant reply differs from the generated answer")
    print(f"PASS: production core retained {len(turns)} exact typed turns and replies "
          f"across peripheral-free restarts at contexts {contexts}.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
