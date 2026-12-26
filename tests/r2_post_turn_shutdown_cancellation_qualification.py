#!/usr/bin/env python3
"""Independent actual-host shutdown cancellation diagnostic; not V40 acceptance."""
from contextlib import closing
from hashlib import file_digest
from io import BytesIO
import json
import os
from pathlib import Path
import re
import shutil
import sqlite3
import subprocess
import sys
import time

import r2_offline_conversation_integration as fixture
from r2_cognitive_model_observation import ModelObservation, read_model_transcript

def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()

def readback(workspace, event=None, *, marker=fixture.STALLED_LEARNING_FIRST,
             reply=fixture.STALLED_LEARNING_FIRST_REPLY):
    with closing(sqlite3.connect(workspace / "R2/r2_memory.db")) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert db.execute("PRAGMA foreign_key_check").fetchall() == []
        rows = db.execute(
            "SELECT event_id,user_text,assistant_text FROM r2_log_conversations WHERE user_text=?",
            (marker,)).fetchall()
        assert len(rows) == 1 and rows[0][1:] == (marker, reply), rows
        if event is not None:
            assert rows[0][0] == event
        event = rows[0][0]
        pending = db.execute(
            "SELECT event_id,user_text,assistant_text,tool_result FROM r2_log_pending_learning WHERE event_id=?",
            (event,)).fetchall()
        failure = db.execute(
            "SELECT id,event_type,summary,details FROM r2_log_events WHERE event_type='post_turn_memory_decision_failed' "
            "AND details=?", (f"source_event_id={event}; memory decision returned no result.",)).fetchall()
        saved = db.execute("SELECT count(*) FROM memories WHERE memory=?",
                           (fixture.INTERRUPTED_LEARNING_MEMORY,)).fetchone()[0]
        links = db.execute(
            "SELECT e.id FROM r2_log_links l JOIN r2_log_events e ON e.id=l.from_event_id "
            "WHERE l.relationship='memory_learned_from' AND l.to_event_id=? AND e.details=?",
            (event, fixture.INTERRUPTED_LEARNING_MEMORY)).fetchall()
        return dict(event=event, native=rows, pending=pending, failure=failure, saved=saved, links=links)

INVALID_REQUEST = "R2_INVALID_MEMORY_DECISION: I saw a white notebook."
INVALID_DECISION = "R2_INVALID_MEMORY_DECISION_OUTPUT"


def is_memory_request(payload, marker):
    messages = payload["messages"]
    return ("memory-evaluation system" in messages[0]["content"]
            and any(message["role"] == "user"
                    and message["content"].startswith(f"LATEST USER MESSAGE:\n{marker}\n")
                    for message in messages))


def memory_records(records, marker):
    return [record for record in records if is_memory_request(record["request"], marker)]


class InvalidDecisionOllama(fixture.LocalOllama):
    def do_POST(self):
        if self.path != "/api/chat":
            return super().do_POST()
        stream = self.rfile
        raw = stream.read(int(self.headers["Content-Length"]))
        payload = json.loads(raw)
        if not is_memory_request(payload, INVALID_REQUEST):
            self.rfile = BytesIO(raw)
            try:
                return super().do_POST()
            finally:
                self.rfile = stream

        observer = type(self).request_observer
        ordinal = observer.begin(payload)
        response = {
            "model": "llama3.1:8b", "done": True, "done_reason": "stop",
            "message": {"role": "assistant", "content": INVALID_DECISION},
        }
        body = json.dumps(response).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
        observer.finish(ordinal, response)


def new_observer(handler):
    observer = ModelObservation(fixture.CONVERSATION_OPENING)
    observer.set_phase("initial_process")
    handler.request_observer = observer
    return observer


def retain_observation(base, observer):
    receipt = observer.retain(base / "model-transcript.json")
    records, _ = read_model_transcript(base, receipt, fixture.CONVERSATION_OPENING)
    return records, receipt


def foreground_regression(base, url):
    base.mkdir()
    binary = fixture.compile_core(base, accelerate_reflection=False)
    workspace = base / "workspace"
    observer = new_observer(fixture.LocalOllama)
    try:
        fixture.second_turn_during_post_turn_learning(binary, workspace, url)
    finally:
        fixture.LocalOllama.request_observer = None
        records, receipt = retain_observation(base, observer)
    memory = memory_records(records, fixture.STALLED_LEARNING_FIRST)
    assert len(memory) == 2 and memory[0]["response"] is None, memory
    assert memory[1]["response"]["message"]["content"] == "knowledge | " + fixture.INTERRUPTED_LEARNING_MEMORY
    state = readback(workspace)
    assert state["failure"] == [] and state["pending"] == []
    assert state["saved"] == 1 and len(state["links"]) == 1
    log = (base / "second-turn-learning.log").read_text(errors="replace")
    assert re.search(r"stage=post-turn-memory inference=background .*curl=42\b", log), log[-12000:]
    return dict(binary=digest(binary), transport=receipt, native=state)


def invalid_decision_regression(base, server, url):
    base.mkdir()
    binary = fixture.compile_core(base, accelerate_reflection=False)
    workspace = base / "workspace"
    observer = new_observer(InvalidDecisionOllama)
    original_handler = server.RequestHandlerClass
    server.RequestHandlerClass = InvalidDecisionOllama
    try:
        with (base / "invalid-decision.log").open("w") as log:
            with subprocess.Popen([str(binary)], cwd=workspace,
                    env=fixture.runtime_environment(workspace, url, 8192),
                    stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True) as process:
                try:
                    process.stdin.write(f"talk {INVALID_REQUEST}\n")
                    process.stdin.flush()
                    deadline = time.monotonic() + 25
                    log_path = base / "invalid-decision.log"
                    while process.poll() is None and time.monotonic() < deadline:
                        if "Memory decision failed; no new persistent memory was saved" in log_path.read_text(errors="replace"):
                            break
                        time.sleep(.05)
                    else:
                        raise AssertionError(log_path.read_text(errors="replace"))
                    process.stdin.write("exit\n")
                    process.stdin.flush()
                    assert process.wait(timeout=15) == 0
                finally:
                    if process.poll() is None:
                        process.kill()
                        process.wait()
    finally:
        server.RequestHandlerClass = original_handler
        InvalidDecisionOllama.request_observer = None
        records, receipt = retain_observation(base, observer)

    memory = memory_records(records, INVALID_REQUEST)
    assert len(memory) == 1 and memory[0]["response"]["message"]["content"] == INVALID_DECISION, memory
    state = readback(workspace, marker=INVALID_REQUEST, reply=fixture.REPLY)
    assert len(state["pending"]) == 1 and state["pending"][0][:3] == tuple(state["native"][0])
    assert len(state["failure"]) == 1 and state["saved"] == 0 and state["links"] == []
    with closing(sqlite3.connect(workspace / "R2/r2_memory.db")) as db:
        invalid = db.execute(
            "SELECT e.id,e.details,l.to_event_id FROM r2_log_events e "
            "JOIN r2_log_links l ON l.from_event_id=e.id "
            "WHERE e.event_type='post_turn_memory_invalid_output' "
            "AND l.relationship='memory_evaluation_failed_from' AND l.to_event_id=?",
            (state["event"],)).fetchall()
        assert len(invalid) == 1 and invalid[0][1] == INVALID_DECISION, invalid
        assert db.execute("SELECT count(*) FROM memories WHERE instr(memory,?)",
                          (INVALID_DECISION,)).fetchone() == (0,)
    return dict(binary=digest(binary), transport=receipt, native=state, invalid=invalid)


def main():
    root = Path(sys.argv[1]).resolve()
    expected_failure = sys.argv[2] == "control"
    assert sys.argv[2] in ("control", "repair")
    root.mkdir(parents=True, exist_ok=False)
    os.environ["R2_TEST_COGNITIVE"] = "0"
    if sys.argv[3:] == ["--invalid-only"]:
        server, thread = fixture.serve()
        url = f"http://127.0.0.1:{server.server_port}"
        try:
            receipt = invalid_decision_regression(root / "invalid-decision", server, url)
            result = dict(mode=sys.argv[2], invalid_decision_regression=receipt)
            (root / "readback.json").write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")
            print("PASS: invalid model decision retained one failure, its native link, and pending learning.")
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=3)
        return 0
    assert len(sys.argv) == 3
    # Normal reflection/model interval; use the original full host compiler and model fixture.
    base = root / "shutdown"
    base.mkdir()
    binary = fixture.compile_core(base, accelerate_reflection=False)
    workspace = base / "workspace"
    fixture.LocalOllama.requests = []
    observer = new_observer(fixture.LocalOllama)
    fixture.LocalOllama.stalled_learning_started.clear()
    fixture.LocalOllama.stalled_learning_release.clear()
    server, thread = fixture.serve()
    url = f"http://127.0.0.1:{server.server_port}"
    result = dict(mode=sys.argv[2], binary=digest(binary), stopped=None, restarted=None,
                  errors=[], transport=None, source=None)
    process = None
    try:
        with (base / "initial.log").open("w") as log:
            process = subprocess.Popen([str(binary)], cwd=workspace,
                env=fixture.runtime_environment(workspace, url, 8192),
                stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True)
            process.stdin.write(f"talk {fixture.STALLED_LEARNING_FIRST}\n")
            process.stdin.flush()
            assert fixture.LocalOllama.stalled_learning_started.wait(25), "memory request did not reach actual fixture"
            # The server has the request and intentionally sends no response; do not release it
            # until the actual host has exited. Cancellation is from SIGTERM, not foreground.
            process.terminate()
            code = process.wait(timeout=20)
            assert code == 0, code
            process.stdin.close()
            process = None
        initial = (base / "initial.log").read_text(errors="replace")
        assert "[R2-3PO shut down.]" in initial
        assert re.search(r"stage=post-turn-memory inference=background .*curl=42\b", initial), initial[-12000:]
        before = readback(workspace)
        result["stopped"] = before
        assert len(before["pending"]) == 1 and before["pending"][0][:3] == tuple(before["native"][0])
        assert before["saved"] == 0 and before["links"] == []
        result["failure_count_expected"] = int(expected_failure)
        shutil.copytree(workspace, base / "stopped-before-restart")
        # Retain the actual native error/pending state even when it contradicts the expected classification.
        if len(before["failure"]) != int(expected_failure):
            result["errors"].append("wrong shutdown cancellation classification")
        fixture.LocalOllama.stalled_learning_release.set()
        observer.set_phase("restart_process")
        with (base / "restart.log").open("w") as log:
            process = subprocess.Popen([str(binary)], cwd=workspace,
                env=fixture.runtime_environment(workspace, url, 8192),
                stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True)
            deadline = time.monotonic() + 30
            with closing(sqlite3.connect(workspace / "R2/r2_memory.db")) as db:
                while process.poll() is None and time.monotonic() < deadline:
                    saved = db.execute("SELECT count(*) FROM memories WHERE memory=?",
                                       (fixture.INTERRUPTED_LEARNING_MEMORY,)).fetchone()[0]
                    pending = db.execute("SELECT 1 FROM r2_log_pending_learning WHERE event_id=?",
                                         (before["event"],)).fetchone()
                    if saved == 1 and pending is None:
                        break
                    time.sleep(.05)
                else:
                    raise AssertionError("original pending learning did not replay")
            process.stdin.write("exit\n")
            process.stdin.flush()
            assert process.wait(timeout=15) == 0
            process.stdin.close()
            process = None
        after = readback(workspace, before["event"])
        result["restarted"] = after
        assert after["pending"] == [] and after["saved"] == 1 and len(after["links"]) == 1
        assert after["native"] == before["native"] and after["failure"] == before["failure"]
        # Preserve the actual completed and canceled transport records, not a synthesized answer.
        records, result["transport"] = retain_observation(base, observer)
        memory = memory_records(records, fixture.STALLED_LEARNING_FIRST)
        assert len(memory) == 2 and memory[0]["phase"] == "initial_process", memory
        assert memory[0]["response"] is None and memory[1]["phase"] == "restart_process"
        assert memory[1]["response"]["message"]["content"] == "knowledge | " + fixture.INTERRUPTED_LEARNING_MEMORY
        result["memory_transport"] = memory
        fixture.LocalOllama.request_observer = None
        result["original_foreground_regression"] = foreground_regression(root / "original-foreground", url)
        result["invalid_decision_regression"] = invalid_decision_regression(root / "invalid-decision", server, url)
        result["source"] = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    except BaseException as exc:
        result["errors"].append(repr(exc))
        raise
    finally:
        fixture.LocalOllama.stalled_learning_release.set()
        if process is not None:
            if process.poll() is None:
                process.kill()
                process.wait()
            if process.stdin is not None:
                process.stdin.close()
        server.shutdown()
        server.server_close()
        thread.join(timeout=3)
        if not (base / "model-transcript.json").exists():
            result["transport"] = observer.retain(base / "model-transcript.json")
        fixture.LocalOllama.request_observer = None
        (root / "readback.json").write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")
    assert not result["errors"], result["errors"]
    print("Actual shutdown cancellation and same-native-event replay independently checked:", result["mode"])
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
