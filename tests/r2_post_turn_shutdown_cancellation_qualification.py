#!/usr/bin/env python3
"""Independent actual-host shutdown cancellation diagnostic; not V40 acceptance."""
from contextlib import closing
from hashlib import file_digest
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
from r2_cognitive_model_observation import ModelObservation

def digest(path):
    with path.open("rb") as stream:
        return file_digest(stream, "sha256").hexdigest()

def readback(workspace, event=None):
    with closing(sqlite3.connect(workspace / "R2/r2_memory.db")) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert db.execute("PRAGMA foreign_key_check").fetchall() == []
        marker = fixture.STALLED_LEARNING_FIRST
        rows = db.execute(
            "SELECT event_id,user_text,assistant_text FROM r2_log_conversations WHERE user_text=?",
            (marker,)).fetchall()
        assert len(rows) == 1 and rows[0][1:] == (marker, fixture.STALLED_LEARNING_FIRST_REPLY), rows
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

def main():
    root = Path(sys.argv[1]).resolve()
    expected_failure = sys.argv[2] == "control"
    assert sys.argv[2] in ("control", "repair")
    root.mkdir(parents=True, exist_ok=False)
    os.environ["R2_TEST_COGNITIVE"] = "0"
    # Normal reflection/model interval; use the original full host compiler and model fixture.
    base = root / "shutdown"
    base.mkdir()
    binary = fixture.compile_core(base, accelerate_reflection=False)
    workspace = base / "workspace"
    observer = ModelObservation(fixture.CONVERSATION_POLICIES)
    fixture.LocalOllama.requests = []
    fixture.LocalOllama.request_observer = observer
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
        with observer.lock:
            memory = [r for r in observer.records
                      if "memory-evaluation system" in r["request"]["messages"][0]["content"]
                      and any(fixture.STALLED_LEARNING_FIRST in m["content"]
                              for m in r["request"]["messages"] if m["role"] == "user")]
        assert len(memory) == 2 and memory[0]["phase"] == "initial_process"
        assert memory[0]["response"] is None and memory[1]["phase"] == "restart_process"
        assert memory[1]["response"]["message"]["content"] == "knowledge | " + fixture.INTERRUPTED_LEARNING_MEMORY
        result["memory_transport"] = memory
        result["transport"] = observer.retain(base / "model-transcript.json")
        fixture.LocalOllama.request_observer = None
        # The existing foreground-priority regression remains separate and unchanged.
        foreground_base = root / "original-foreground"
        foreground_base.mkdir()
        foreground_binary = fixture.compile_core(foreground_base, accelerate_reflection=False)
        fixture.second_turn_during_post_turn_learning(foreground_binary, foreground_base / "workspace", url)
        result["original_foreground_regression"] = dict(binary=digest(foreground_binary), passed=True)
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
