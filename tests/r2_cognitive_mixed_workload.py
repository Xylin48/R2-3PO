#!/usr/bin/env python3
"""V40 partial: repeatable production loopback foreground/backfill workload.

Measures native turn progress, not semantic reconsideration or real model speed.
All writes target disposable workspaces. No live R2 installation is used.
"""
from __future__ import annotations

import argparse
from contextlib import closing
import json
import math
import os
from pathlib import Path
import sqlite3
import statistics
import subprocess
import tempfile
import time

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import await_condition, native_snapshot, ro, store_snapshot


def append_corpus(workspace: Path, cohort: str, first: int, count: int) -> set[int]:
    ids = set()
    with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db", timeout=10)) as db, db:
        for i in range(first, first + count):
            user = f"Mixed workload {cohort} observation {i:08d}."
            reply = "Recorded observation."
            details = f"USER SAID:\n{user}\nR2 REPLIED:\n{reply}"
            event = db.execute(
                "INSERT INTO r2_log_events(utc_time,local_time,monotonic_ms,category,event_type,summary,details,source) "
                "VALUES('2026-12-10 00:00:00','2026-12-10 00:00:00',1,'conversation','conversation_turn',"
                "'mixed workload fixture',?,'r2_talk');", (details,)
            ).lastrowid
            db.execute("INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) VALUES(?,?,?)",
                       (event, user, reply))
            ids.add(event)
    assert len(ids) == count
    return ids


def progress(workspace: Path, cohorts: dict[str, set[int]]) -> dict:
    """Count exact matching acknowledged job/receipt identities, not just cursor movement."""
    with closing(ro(workspace / "R2" / "r2_memory.db")) as native:
        generation = native.execute("SELECT generation FROM r2_ci_store_identity WHERE id=1").fetchone()[0]
    with closing(ro(workspace / "cognitive-queue.db")) as queue:
        queue.execute("BEGIN")
        token, target = queue.execute("SELECT token,target FROM ci_queue_meta WHERE id=1").fetchone()
        jobs = set(queue.execute("SELECT native_id,revision,digest,episode FROM ci_job "
                                 "WHERE generation=? AND owner=2 AND method=1 AND state=5", (generation,)))
        states = dict(queue.execute("SELECT state,count(*) FROM ci_job GROUP BY state"))
    with closing(ro(workspace / "cognitive-index.db")) as index:
        index.execute("BEGIN")
        assert index.execute("SELECT token FROM ci_consolidation_meta WHERE id=1").fetchone() == (target,)
        receipts = set(index.execute(
            "SELECT t.native_id,t.revision,t.digest,t.episode FROM ci_turn_receipt t "
            "JOIN ci_episode e ON e.id=t.episode JOIN ci_ref r ON r.id=e.anchor_ref "
            "JOIN ci_member m ON m.episode_id=e.id AND m.ref_id=r.id AND m.role=1 "
            "WHERE t.generation=? AND t.owner=2 AND t.method=1 AND e.kind='conversation_turn' "
            "AND r.generation=t.generation AND r.owner=t.owner AND r.native_id=t.native_id", (generation,)))
        cursor = index.execute("SELECT s.after_id,s.through_id FROM ci_turn_feed f "
                               "JOIN ci_turn_scan s ON s.id=f.scan_id "
                               "WHERE f.queue=? AND s.generation=?", (token, generation)).fetchone()
    done = {row[0] for row in jobs & receipts}
    return {"feed": cursor, "job_states": states,
            "cohorts": {name: {"total": len(ids), "acknowledged": len(ids & done),
                              "remaining": len(ids - done)} for name, ids in cohorts.items()}}


def resources(pid: int, workspace: Path) -> dict:
    fields = {}
    for line in Path(f"/proc/{pid}/status").read_text().splitlines():
        name, _, value = line.partition(":")
        if name in {"VmRSS", "VmHWM"}:
            fields[name + "_KiB"] = int(value.split()[0])
    stat = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
    fields["cpu_seconds"] = (int(stat[11]) + int(stat[12])) / os.sysconf("SC_CLK_TCK")
    fields["sqlite_bytes"] = 0
    for path in workspace.rglob("*.db*"):
        try:
            fields["sqlite_bytes"] += path.stat().st_size
        except FileNotFoundError:
            pass  # SQLite can remove an ephemeral WAL/SHM during sampling.
    return fields


def latency(values: list[float]) -> dict:
    assert values
    return {"samples": len(values), "p50_ms": statistics.median(values),
            "p95_ms": sorted(values)[math.ceil(len(values) * .95) - 1], "max_ms": max(values)}


def foreground_trace(marker: str) -> int:
    with fixture.LocalOllama.lock:
        requests = tuple(fixture.LocalOllama.requests)
    matches = [p for p in requests if p["messages"] and
               p["messages"][0]["content"].startswith(fixture.CONVERSATION_POLICIES) and
               next((m["content"] for m in reversed(p["messages"]) if m["role"] == "user"), None) == marker]
    assert len(matches) == 1, (marker, len(matches))
    return sum(len(m["content"].encode("utf-8")) for m in matches[0]["messages"])


def trial(base: Path, binary: Path, url: str, enabled: bool, args) -> dict:
    workspace = base / "workspace"
    os.environ["R2_TEST_COGNITIVE"] = "0"
    with (base / "init.log").open("w") as log:
        subprocess.run([str(binary)], cwd=workspace, env=fixture.runtime_environment(workspace, url, args.context),
                       input="exit\n", text=True, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=45)
    historical = append_corpus(workspace, "historical", 0, args.history)
    original, _ = native_snapshot(workspace)
    os.environ["R2_TEST_COGNITIVE"] = str(int(enabled))
    cohorts = {"historical": historical, "appended": set(), "foreground": set()}
    samples, prompt_bytes, checkpoints = [], [], []
    appended_original = {}
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.requests.clear()
    log_path = base / "trial.log"
    with log_path.open("w") as log:
        started = time.monotonic()
        process = subprocess.Popen([str(binary)], cwd=workspace, env=fixture.runtime_environment(workspace, url, args.context),
                                   stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True)
        try:
            await_condition(process, log_path, lambda: "R2-3PO ONLINE" in log_path.read_text(errors="replace"))
            startup_ms = (time.monotonic() - started) * 1000
            for i in range(args.turns):
                marker = f"Mixed foreground turn {i:08d}."
                assert process.stdin is not None
                before = log_path.read_text(errors="replace").count("R2-3PO: " + fixture.REPLY)
                sent = time.monotonic()
                process.stdin.write("talk " + marker + "\n")
                process.stdin.flush()
                await_condition(process, log_path, lambda: log_path.read_text(errors="replace").count(
                    "R2-3PO: " + fixture.REPLY) > before)
                samples.append((time.monotonic() - sent) * 1000)
                prompt_bytes.append(foreground_trace(marker))
                # Interleave an independent native transaction with the running core.
                if (i + 1) % args.batch == 0 or i + 1 == args.turns:
                    new_ids = append_corpus(workspace, "appended", i * args.batch, args.batch)
                    cohorts["appended"].update(new_ids)
                    current, _ = native_snapshot(workspace)
                    appended_original.update({k: current[k] for k in new_ids})
                    cohorts["foreground"] = {k for k, v in current.items() if v[-2].startswith("Mixed foreground turn ")}
                    checkpoints.append({"turn": i + 1, "resources": resources(process.pid, workspace),
                                        "progress": progress(workspace, cohorts) if enabled else None})
            expected = {f"Mixed foreground turn {i:08d}." for i in range(args.turns)}
            def recorded():
                current, _ = native_snapshot(workspace)
                actual = [(k, v) for k, v in current.items() if v[-2] in expected]
                assert len(actual) <= args.turns
                return actual if len(actual) == args.turns else None
            await_condition(process, log_path, recorded)
            actual = recorded()
            assert {v[-2] for _, v in actual} == expected and all(v[-1] == fixture.REPLY for _, v in actual)
            cohorts["foreground"] = {k for k, _ in actual}
            before_drain = progress(workspace, cohorts) if enabled else None
            deadline = time.monotonic() + args.drain_seconds
            if enabled:
                while process.poll() is None and time.monotonic() < deadline:
                    if all(c["remaining"] == 0 for c in progress(workspace, cohorts)["cohorts"].values()):
                        break
                    time.sleep(.25)
            final_resources = resources(process.pid, workspace)
            process.stdin.write("exit\n")
            process.stdin.flush()
            assert process.wait(timeout=30) == 0
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            if process.stdin is not None:
                process.stdin.close()
    log_text = log_path.read_text(errors="replace")
    assert "[R2-3PO shut down.]" in log_text
    assert ("Recurrent storage coordinator attached" in log_text) == enabled
    rows, _ = native_snapshot(workspace)
    assert all(rows.get(k) == v for k, v in (original | appended_original).items())
    assert all(rows.get(k) == v for k, v in actual)
    with closing(ro(workspace / "R2" / "r2_memory.db")) as native:
        assert native.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert not native.execute("PRAGMA foreign_key_check").fetchall()
    stores = store_snapshot(workspace)
    assert bool(stores) == enabled
    final = progress(workspace, cohorts) if enabled else None
    return {"enabled": enabled, "startup_ms": startup_ms, "latency": latency(samples),
            "input_bytes": {"median": statistics.median(prompt_bytes), "max": max(prompt_bytes)},
            "checkpoints": checkpoints, "before_drain": before_drain, "final_progress": final,
            "resources": final_resources,
            "drained": all(c["remaining"] == 0 for c in final["cohorts"].values()) if final else None}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--history", type=int, default=4096)
    parser.add_argument("--turns", type=int, default=32)
    parser.add_argument("--batch", type=int, default=4)
    parser.add_argument("--context", type=int, default=8192)
    parser.add_argument("--drain-seconds", type=float, default=60)
    args = parser.parse_args()
    if min(args.history, args.turns, args.batch, args.context) <= 0 or args.drain_seconds < 0:
        parser.error("positive workload sizes and nonnegative drain time required")
    with tempfile.TemporaryDirectory(prefix="r2-mixed-workload-") as tmp:
        root = Path(tmp)
        server, thread = fixture.serve()
        try:
            url = f"http://127.0.0.1:{server.server_port}"
            results = []
            for enabled in (False, True):
                base = root / ("enabled" if enabled else "disabled")
                base.mkdir()
                os.environ["R2_TEST_COGNITIVE"] = str(int(enabled))
                binary = fixture.compile_core(base)
                result = trial(base, binary, url, enabled, args)
                results.append(result)
            print(json.dumps({"scope": "partial V40, scripted model, polling latency, one trial per mode",
                              "configuration": vars(args), "results": results}, indent=2))
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=3)
    # A bounded observation period without full drain is explicitly incomplete.
    return 0 if results[-1]["drained"] else 2


if __name__ == "__main__":
    raise SystemExit(main())
