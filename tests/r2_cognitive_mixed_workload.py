#!/usr/bin/env python3
"""V40 partial: repeatable production loopback foreground/backfill workload.

Measures native turn progress, not semantic reconsideration or real model speed.
All writes target disposable workspaces. No live R2 installation is used.
"""
from __future__ import annotations

import argparse
from collections import deque
from concurrent.futures import Future, ThreadPoolExecutor
from contextlib import closing
import hashlib
import json
import math
import os
from pathlib import Path
import re
import sqlite3
import statistics
import subprocess
import tempfile
import time

import r2_offline_conversation_integration as fixture
from r2_cognitive_workload_progress import progress
from r2_cognitive_workload_receipts import corpus_receipt, foreground_request, comparison_evidence
from r2_cognitive_drain_observation import observe_live_drain
from r2_cognitive_resource_observation import resources, resource_delta, storage_snapshot
from r2_cognitive_sqlite_profile import summarize_sqlite_profiles
from r2_cognitive_compatibility import (await_condition, durable_history, native_snapshot,
                                      preserve_history, ro, store_snapshot)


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


def latency(values: list[float]) -> dict:
    assert values
    return {"samples": len(values), "p50_ms": statistics.median(values),
            "p95_ms": sorted(values)[math.ceil(len(values) * .95) - 1], "max_ms": max(values)}


def foreground_trace(marker: str) -> dict:
    with fixture.LocalOllama.lock:
        requests = tuple(fixture.LocalOllama.requests)
    matches = [p for p in requests if p["messages"] and
               p["messages"][0]["content"].startswith(fixture.CONVERSATION_POLICIES) and
               next((m["content"] for m in reversed(p["messages"]) if m["role"] == "user"), None) == marker]
    assert len(matches) == 1, (marker, len(matches))
    return foreground_request(matches[0], marker)


MODEL_TIMING = re.compile(
    r"^\[R2 Ollama Timing\] stage=(\S+) inference=foreground gate_ms=(\d+) transport_ms=(\d+) curl=(\d+)$",
    re.MULTILINE,
)
ARCHIVE_TIMING = re.compile(
    r"^\[R2 Turn Timing\] life_log_event=(\d+) archive_ms=(\d+) generated_reply=1$",
    re.MULTILINE,
)


def measured_turn(log: str) -> tuple[int, int, list[tuple[str, int, int, int]]]:
    archives = ARCHIVE_TIMING.findall(log)
    assert len(archives) == 1, archives
    event_id, archive_ms = map(int, archives[0])
    model = [(stage, int(gate), int(transport), int(status))
             for stage, gate, transport, status in MODEL_TIMING.findall(log)]
    assert sum(stage == "conversation-answer" and status == 0
               for stage, _, _, status in model) == 1, model
    return event_id, archive_ms, model


def summarize_native_timing(turns: dict) -> dict:
    stages: dict[str, list[tuple[int, int, int]]] = {}
    for _, _, model in turns.values():
        for stage, gate, transport, status in model:
            stages.setdefault(stage, []).append((gate, transport, status))
    return {
        "archive": latency([timing[1] for timing in turns.values()]),
        "model_stages": {
            stage: {"gate": latency([gate for gate, _, _ in values]),
                    "transport": latency([transport for _, transport, _ in values]),
                    "curl_errors": sum(status != 0 for _, _, status in values)}
            for stage, values in sorted(stages.items())
        },
    }


TOPIC_TIMING = re.compile(
    r"^\[R2 Topic Timing\] rows=(\d+) observed=(\d+) late=(\d+) native_ms=(\d+) relation_ms=(\d+) rendered=([01])$",
    re.MULTILINE,
)


def measured_topic(log: str, enabled: bool) -> dict:
    samples = TOPIC_TIMING.findall(log)
    assert len(samples) == 1, samples
    rows, observed, late, native_ms, relation_ms, rendered = map(int, samples[0])
    assert 0 <= late <= min(18, observed) and observed <= min(30, rows), samples
    assert observed - late <= 12 and (not rendered or observed > 0), samples
    if not enabled:
        assert not (observed or late or relation_ms or rendered), samples
    return {"rows": rows, "observed": observed, "late": late,
            "native_ms": native_ms, "relation_ms": relation_ms, "rendered": rendered}


def summarize_topic(samples: list[dict]) -> dict:
    assert samples
    return {
        "native_selection": latency([sample["native_ms"] for sample in samples]),
        "relation_lookup": latency([sample["relation_ms"] for sample in samples]),
        "native_rows": {"median": statistics.median(sample["rows"] for sample in samples),
                        "max": max(sample["rows"] for sample in samples)},
        "observed_cues": {"median": statistics.median(sample["observed"] for sample in samples),
                          "max": max(sample["observed"] for sample in samples)},
        "late_observations": {"turns": sum(sample["late"] > 0 for sample in samples),
                              "max": max(sample["late"] for sample in samples)},
        "rendered_relations": sum(sample["rendered"] for sample in samples),
    }


def timed_append(workspace: Path, first: int, count: int) -> tuple[set[int], float, float]:
    started = time.monotonic()
    ids = append_corpus(workspace, "appended", first, count)
    return ids, started, time.monotonic()


def collect_appends(futures: deque[Future[tuple[set[int], float, float]]],
                    cohorts: dict[str, set[int]], writes: list[tuple[float, float]],
                    wait: bool = False) -> set[int]:
    new_ids = set()
    while futures and (wait or futures[0].done()):
        ids, started, finished = futures.popleft().result()
        assert not new_ids.intersection(ids) and not cohorts["appended"].intersection(ids)
        new_ids.update(ids)
        writes.append((started, finished))
    cohorts["appended"].update(new_ids)
    return new_ids


SCHEDULER_KEYS = set(("units slices fast_slices work_ms foreground_skips optional blocked yielded "
                      "feed recent recent_offers delivery acknowledged deferred superseded "
                      "maintenance attention prospective historical knowledge refresh concept "
                      "concept_source").split())


def scheduler_metrics(log: str, enabled: bool) -> dict | None:
    lines = re.findall(r"\[R2 Cognitive Scheduler\] ([^\r\n]+)", log)
    if not enabled:
        assert not lines, lines
        return None
    assert len(lines) == 1, lines
    pairs = [word.split("=", 1) for word in lines[0].split()]
    result = {key: int(value) for key, value in pairs}
    assert len(pairs) == len(result) and result.keys() == SCHEDULER_KEYS
    assert all(value >= 0 for value in result.values())
    assert result["fast_slices"] <= result["slices"] and result["recent_offers"] <= result["recent"]
    return result


def stop_trial(process: subprocess.Popen) -> None:
    assert process.stdin is not None and process.poll() is None
    process.stdin.write("exit\n")
    process.stdin.flush()
    assert process.wait(timeout=30) == 0
    process.stdin.close()


def trial(base: Path, binary: Path, url: str, enabled: bool, args, observer_mode="poll") -> dict:
    assert observer_mode in ("poll", "endpoints")
    workspace = base / "workspace"
    os.environ["R2_TEST_COGNITIVE"] = "0"
    with (base / "init.log").open("w") as log:
        subprocess.run([str(binary)], cwd=workspace, env=fixture.runtime_environment(workspace, url, args.context),
                       input="exit\n", text=True, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=45)
    initial_rows, _ = native_snapshot(workspace)
    historical = append_corpus(workspace, "historical", 0, args.history)
    original, _ = native_snapshot(workspace)
    assert all(original.get(k) == v for k, v in initial_rows.items())
    assert not set(initial_rows).intersection(historical)
    initial_storage = storage_snapshot(workspace)
    os.environ["R2_TEST_COGNITIVE"] = str(int(enabled))
    runtime_env = fixture.runtime_environment(workspace, url, args.context)
    sqlite_profile = getattr(args,"sqlite_profile",False)
    runtime_env.pop("R2_SQLITE_PROFILE",None)
    if sqlite_profile:
        runtime_env["R2_SQLITE_PROFILE"]="1"
    if enabled:
        runtime_env["R2_COGNITIVE_SCHEDULER_TRACE"] = "1"
    cohorts = {"historical": historical, "appended": set(), "foreground": set()}
    samples, prompt_bytes, checkpoints = [], [], []
    foreground_observations = []
    foreground_requests = []
    appended_original = {}
    native_turns = {}
    topic_samples = []
    foreground_windows, write_windows = [], []
    writes: deque[Future[tuple[set[int], float, float]]] = deque()
    restart = None
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.requests.clear()
    log_path = base / "trial.log"
    with log_path.open("w") as log, ThreadPoolExecutor(max_workers=1) as writer:
        process_started = time.monotonic()
        process = subprocess.Popen([str(binary)], cwd=workspace, env=runtime_env,
                                   stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True)
        try:
            await_condition(process, log_path, lambda: "R2-3PO ONLINE" in log_path.read_text(errors="replace"))
            startup_ms = (time.monotonic() - process_started) * 1000
            ready_resources = resources(process.pid, workspace)
            foreground_started = time.monotonic()
            for i in range(args.turns):
                marker = f"Mixed foreground turn {i:08d}."
                assert process.stdin is not None
                visible_reply = "R2-3PO: " + fixture.REPLY
                prior_log = log_path.read_text(errors="replace")
                before = prior_log.count(visible_reply)
                sent = time.monotonic()
                process.stdin.write("talk " + marker + "\n")
                process.stdin.flush()
                if args.concurrent_writes:
                    # Keep the writer independent of the foreground wait. One
                    # transaction is offered for each turn in either mode.
                    writes.append(writer.submit(timed_append, workspace, i * args.batch, args.batch))
                await_condition(process, log_path, lambda: log_path.read_text(errors="replace").count(
                    visible_reply) > before)
                answered = time.monotonic()
                foreground_windows.append((sent, answered))
                samples.append((answered - sent) * 1000)
                new_log = log_path.read_text(errors="replace")[len(prior_log):]
                turn_log = new_log.split(visible_reply, 1)[0]
                native_turns[marker] = measured_turn(turn_log)
                foreground_observations.append({"marker": marker, "event": native_turns[marker][0],
                    "sent_ms": (sent - process_started) * 1000,
                    "reply_observed_ms": (answered - process_started) * 1000,
                    "archive_ms": native_turns[marker][1]})
                topic_samples.append(measured_topic(turn_log, enabled))
                receipt = foreground_trace(marker)
                foreground_requests.append(receipt)
                prompt_bytes.append(receipt["input_bytes"])
                if (i + 1) % args.batch == 0 or i + 1 == args.turns:
                    if args.concurrent_writes:
                        new_ids = collect_appends(writes, cohorts, write_windows)
                    else:
                        # Retain the original interleaved comparison.
                        new_ids, started, finished = timed_append(workspace, i * args.batch, args.batch)
                        cohorts["appended"].update(new_ids)
                        write_windows.append((started, finished))
                    current, _ = native_snapshot(workspace)
                    appended_original.update({k: current[k] for k in new_ids})
                    cohorts["foreground"] = {k for k, v in current.items() if v[-2].startswith("Mixed foreground turn ")}
                    sample_started = time.monotonic()
                    checkpoint = {"turn": i + 1, "resources": resources(process.pid, workspace),
                                  "progress": progress(workspace, cohorts, trace_cohorts=("foreground",)) if enabled else None}
                    checkpoint.update(sample_started_ms=(sample_started - process_started) * 1000,
                                      sample_completed_ms=(time.monotonic() - process_started) * 1000)
                    checkpoints.append(checkpoint)
            if args.concurrent_writes:
                new_ids = collect_appends(writes, cohorts, write_windows, wait=True)
                current, _ = native_snapshot(workspace)
                appended_original.update({key: current[key] for key in new_ids})
                assert len(cohorts["appended"]) == args.turns * args.batch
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
            assert all(native_turns[row[-2]][0] == key for key, row in actual)
            native_timing = summarize_native_timing(native_turns)
            before_drain = progress(workspace, cohorts, trace_cohorts=("foreground",)) if enabled else None
            foreground_resources = resources(process.pid, workspace)
            foreground_resource_elapsed_ms = (time.monotonic() - foreground_started) * 1000
            foreground_resource_delta = resource_delta(ready_resources, foreground_resources)
            if args.restart_before_drain:
                restart_resources = foreground_resources
                restart_shutdown_started = time.monotonic()
                stop_trial(process)
                restart_shutdown_ms = (time.monotonic() - restart_shutdown_started) * 1000
                restart_closed_storage = storage_snapshot(workspace)
                previous_log = log_path.read_text(errors="replace")
                assert "[R2-3PO shut down.]" in previous_log
                previous_scheduler = scheduler_metrics(previous_log, enabled)
                old_stores = store_snapshot(workspace)
                old_history = durable_history(workspace)
                old_rows, old_generation = native_snapshot(workspace)
                log_path = base / "restart.log"
                started = time.monotonic()
                with log_path.open("w") as restart_log:
                    process = subprocess.Popen(
                        [str(binary)], cwd=workspace,
                        env=runtime_env,
                        stdin=subprocess.PIPE, stdout=restart_log, stderr=subprocess.STDOUT, text=True)
                await_condition(process, log_path, lambda: "R2-3PO ONLINE" in log_path.read_text(errors="replace"))
                restart_ms = (time.monotonic() - started) * 1000
                restart_ready_resources = resources(process.pid, workspace)
                new_rows, new_generation = native_snapshot(workspace)
                assert new_generation == old_generation
                assert all(new_rows.get(key) == value for key, value in old_rows.items())
                assert store_snapshot(workspace) == old_stores
                preserve_history(old_history, durable_history(workspace), "mixed-workload/restart")
                restart = {"startup_ms": restart_ms, "previous_process_resources": restart_resources,
                           "previous_shutdown_ms": restart_shutdown_ms,
                           "previous_closed_storage": restart_closed_storage,
                           "ready_resources": restart_ready_resources,
                           "previous_scheduler": previous_scheduler,
                           "previous_sqlite_profiles": summarize_sqlite_profiles(previous_log,sqlite_profile),
                           "progress": progress(workspace, cohorts, trace_cohorts=("foreground",)) if enabled else None}
            # Keep all foreground checkpoints and the corpus identical.
            # Only the live drain observation policy differs between the
            # paired trials; endpoints performs no intervening SQL polls.
            interval = (getattr(args, "drain_interval", .25) if observer_mode == "poll" else None)
            fixed_window = observer_mode == "endpoints" or getattr(args, "drain_observer", "poll") == "paired"
            live_drain = (observe_live_drain(
                args.drain_seconds,
                lambda: (progress(workspace, cohorts, trace_cohorts=("foreground",)),
                         resources(process.pid, workspace)),
                lambda: process.poll() is None,
                interval_seconds=interval, fixed_window=fixed_window) if enabled else None)
            baseline_window = None
            if not enabled and getattr(args, "resource_baseline_window", False):
                # Match the requested wall interval, without polling any
                # SQLite table. This is idle native activity, not backfill.
                idle_started = time.monotonic()
                idle_first = resources(process.pid, workspace)
                remaining = max(0, args.drain_seconds - (time.monotonic() - idle_started))
                try:
                    process.wait(timeout=remaining)
                except subprocess.TimeoutExpired:
                    pass
                else:
                    raise AssertionError("disabled baseline exited during idle resource window")
                idle_last = resources(process.pid, workspace)
                baseline_window = {"requested_duration_ms": args.drain_seconds * 1000,
                                   "elapsed_ms": (time.monotonic() - idle_started) * 1000,
                                   "first": idle_first, "last": idle_last,
                                   **resource_delta(idle_first, idle_last)}
            final_resources = resources(process.pid, workspace)
            shutdown_started = time.monotonic()
            stop_trial(process)
            shutdown_ms = (time.monotonic() - shutdown_started) * 1000
            closed_storage = storage_snapshot(workspace)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            if process.stdin is not None:
                process.stdin.close()
    log_text = log_path.read_text(errors="replace")
    assert "[R2-3PO shut down.]" in log_text
    assert ("Recurrent storage coordinator attached" in log_text) == enabled
    rows, generation = native_snapshot(workspace)
    assert all(rows.get(k) == v for k, v in (original | appended_original).items())
    assert all(rows.get(k) == v for k, v in actual)
    # The initialization archive is part of the observed workload, but
    # remains separate from the three explicitly scheduled drain cohorts.
    # Any other conversation rows must be retained as unassigned evidence.
    corpus = corpus_receipt(rows, {**cohorts, "initial": set(initial_rows)}, generation)
    with binary.open("rb") as stream:
        binary_sha256 = hashlib.file_digest(stream, "sha256").hexdigest()
    with closing(ro(workspace / "R2" / "r2_memory.db")) as native:
        assert native.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert not native.execute("PRAGMA foreign_key_check").fetchall()
    stores = store_snapshot(workspace)
    assert bool(stores) == enabled
    final = progress(workspace, cohorts, trace_cohorts=("foreground",)) if enabled else None
    overlapping = sum(any(start < reply and finish > sent for sent, reply in foreground_windows)
                      for start, finish in write_windows)
    return {"enabled": enabled, "drain_observer": observer_mode if enabled else "none",
            "physical_layout": "three-file" if enabled else "disabled",
            "binary_sha256": binary_sha256, "corpus": corpus,
            "foreground_requests": foreground_requests,
            "startup_ms": startup_ms, "latency": latency(samples),
            "native_timing": native_timing, "foreground_observations": foreground_observations,
            "scheduler": scheduler_metrics(log_text, enabled),
            "sqlite_profiles": summarize_sqlite_profiles(log_text,sqlite_profile),
            "topic_timing": summarize_topic(topic_samples),
            "native_writer": {"transactions": len(write_windows), "rows": len(cohorts["appended"]),
                              "transactions_overlapping_foreground": overlapping},
            "input_bytes": {"median": statistics.median(prompt_bytes), "max": max(prompt_bytes)},
            "checkpoints": checkpoints, "before_drain": before_drain,
            "restart": restart, "final_progress": final, "live_drain": live_drain,
            "resources": final_resources, "shutdown_ms": shutdown_ms,
            "resource_scope": "named native/derived/device roles; core PID only; sampled Linux counters; no GPU or SQLite cache-hit counts",
            "initial_storage": initial_storage, "ready_resources": ready_resources,
            "foreground_resources": foreground_resources,
            "foreground_resource_elapsed_ms": foreground_resource_elapsed_ms,
            "foreground_resource_delta": foreground_resource_delta,
            "disabled_idle_window": baseline_window, "closed_storage": closed_storage,
            "drained": all(c["remaining"] == 0 for c in final["cohorts"].values()) if final else None,
            "drained_at_last_live_sample": live_drain["complete_at_last_sample"] if live_drain else None}


def trial_plan(repetition: int, observer_mode: str):
    """Alternate order to reduce systematic warmup and host-load bias."""
    assert repetition > 0 and observer_mode in ("poll", "endpoints", "paired")
    modes = ((False, "poll"), (True, "poll"), (True, "endpoints")) if observer_mode == "paired" else (
        (False, "poll"), (True, observer_mode))
    return modes if repetition % 2 else tuple(reversed(modes))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--history", type=int, default=4096)
    parser.add_argument("--turns", type=int, default=32)
    parser.add_argument("--batch", type=int, default=4)
    parser.add_argument("--context", type=int, default=8192)
    parser.add_argument("--drain-seconds", type=float, default=60)
    parser.add_argument("--drain-observer", choices=("poll", "endpoints", "paired"), default="poll",
                        help="Paired: compare frequent vs endpoint-only reads in equal fixed drain windows")
    parser.add_argument("--drain-interval", type=float, default=.25,
                        help="Seconds between frequent drain samples; endpoints performs only boundary reads")
    parser.add_argument("--concurrent-writes", action="store_true",
                        help="Offer a separate native write transaction during each foreground turn")
    parser.add_argument("--repeat", type=int, default=1, help="Number of isolated trials per mode")
    parser.add_argument("--sqlite-profile", action="store_true",
                        help="instrument selected SQLite connections in both builds; measure separately from uninstrumented latency trials")
    parser.add_argument("--resource-baseline-window", action="store_true",
                        help="observe disabled idle process over the same requested drain duration; use paired fixed windows for comparison")
    parser.add_argument("--restart-before-drain", action="store_true",
                        help="Restart the executable between the foreground workload and backlog drain")
    args = parser.parse_args()
    if args.resource_baseline_window and args.drain_observer not in ("paired", "endpoints"):
        parser.error("--resource-baseline-window requires a fixed-window observer")
    if (min(args.history, args.turns, args.batch, args.context, args.repeat) <= 0 or
            not math.isfinite(args.drain_seconds) or args.drain_seconds < 0 or
            not math.isfinite(args.drain_interval) or args.drain_interval <= 0):
        parser.error("positive workload sizes/observer interval and nonnegative drain time required")
    with tempfile.TemporaryDirectory(prefix="r2-mixed-workload-") as tmp:
        root = Path(tmp)
        server, thread = fixture.serve()
        try:
            url = f"http://127.0.0.1:{server.server_port}"
            results = []
            for repetition in range(1, args.repeat + 1):
                for enabled, observer_mode in trial_plan(repetition, args.drain_observer):
                    base = root / str(repetition) / (("enabled-" + observer_mode) if enabled else "disabled")
                    base.mkdir(parents=True)
                    os.environ["R2_TEST_COGNITIVE"] = str(int(enabled))
                    binary = fixture.compile_core(base, accelerate_reflection=False)
                    result = trial(base, binary, url, enabled, args, observer_mode)
                    results.append({"trial": repetition, **result})
            comparison = comparison_evidence(results)
            print(json.dumps({"scope": "partial V40, scripted model, polling latency",
                              "configuration": vars(args), "results": results,
                              "comparison": comparison}, indent=2, allow_nan=False))
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=3)
    # A bounded observation period without full drain is explicitly incomplete.
    if args.concurrent_writes and any(not result["native_writer"]["transactions_overlapping_foreground"]
                                      for result in results):
        return 2
    if not comparison["matched_corpus_and_foreground_controls"]:
        return 2
    # Completion observed only after shutdown is not live-drain acceptance.
    return 0 if all(result["drained"] and result["drained_at_last_live_sample"]
                    for result in results if result["enabled"]) else 2


if __name__ == "__main__":
    raise SystemExit(main())
