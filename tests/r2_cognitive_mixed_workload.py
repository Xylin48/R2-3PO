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
from r2_cognitive_workload_progress import progress, recent_priority_witness
from r2_cognitive_model_observation import ModelObservation
from r2_cognitive_native_writer import NativeWrite, append_native, summarize_writes
from r2_cognitive_workload_receipts import corpus_receipt, foreground_request
from r2_cognitive_workload_scenarios import (HISTORICAL, historical_sources,
    scenario_plan, scenario_receipt, restart_source)
from r2_cognitive_workload_execution import trial_plan, execute_workload
from r2_cognitive_drain_observation import observe_live_drain
from r2_cognitive_resource_observation import resources, resource_delta, storage_snapshot
from r2_cognitive_sqlite_profile import summarize_sqlite_profiles
from r2_cognitive_compatibility import (await_condition, durable_history, native_snapshot,
                                      preserve_history, ro, store_snapshot)


def append_corpus(workspace: Path, cohort: str, first: int, count: int) -> set[int]:
    return set(append_native(workspace, cohort, first, count).ids)

def latency(values: list[float]) -> dict:
    assert values
    return {"samples": len(values), "p50_ms": statistics.median(values),
            "p95_ms": sorted(values)[math.ceil(len(values) * .95) - 1], "max_ms": max(values)}


def foreground_trace(marker: str, plan=None, index=None, sources=None) -> dict:
    with fixture.LocalOllama.lock:
        requests = tuple(fixture.LocalOllama.requests)
    matches = [p for p in requests if p["messages"] and
               p["messages"][0]["content"].startswith(fixture.CONVERSATION_POLICIES) and
               next((m["content"] for m in reversed(p["messages"]) if m["role"] == "user"), None) == marker]
    assert len(matches) == 1, (marker, len(matches))
    receipt = foreground_request(matches[0], marker)
    if plan is not None:
        receipt["scenario"] = scenario_receipt(matches[0]["messages"], plan, index,
                                               sources, fixture.REPLY)
    return receipt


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


def timed_append(workspace: Path, first: int, count: int) -> NativeWrite:
    return append_native(workspace, "appended", first, count)


def collect_appends(futures: deque[Future[NativeWrite]],
                    cohorts: dict[str, set[int]], writes: list[NativeWrite],
                    wait: bool = False) -> set[int]:
    new_ids = set()
    while futures and (wait or futures[0].done()):
        write = futures.popleft().result()
        assert not new_ids.intersection(write.ids) and not cohorts["appended"].intersection(write.ids)
        new_ids.update(write.ids)
        writes.append(write)
    cohorts["appended"].update(new_ids)
    return new_ids


SCHEDULER_KEYS = set(("units slices fast_slices work_ms foreground_skips optional blocked yielded "
                      "feed recent recent_offers delivery acknowledged deferred superseded "
                      "maintenance attention prospective historical knowledge refresh concept "
                      "concept_source").split())


EXPERIMENTAL_SCHEDULER_KEYS = set(("units progress blocked yielded optional model_attempts work_ms "
                                  "foreground_reads foreground_offers recent recent_offers "
                                  "slices fast_slices foreground_skips").split())


def scheduler_metrics(log: str, enabled: bool, layout=None) -> dict | None:
    label = {"one-file": "Single", "four-file": "Prepared"}.get(layout, "Cognitive")
    lines = re.findall(r"\[R2 " + label + r" Scheduler\] ([^\r\n]+)", log)
    if not enabled:
        assert not lines, lines
        return None
    assert len(lines) == 1, lines
    pairs = [word.split("=", 1) for word in lines[0].split()]
    result = {key: int(value) for key, value in pairs}
    fields = SCHEDULER_KEYS if label == "Cognitive" else EXPERIMENTAL_SCHEDULER_KEYS
    assert len(pairs) == len(result) and result.keys() == fields
    assert all(value >= 0 for value in result.values())
    assert result["recent_offers"] <= result["recent"]
    assert result["fast_slices"] <= result["slices"]
    return result


def stop_trial(process: subprocess.Popen) -> None:
    assert process.stdin is not None and process.poll() is None
    process.stdin.write("exit\n")
    process.stdin.flush()
    assert process.wait(timeout=30) == 0
    process.stdin.close()


def validate_shutdown_log(log_text, enabled):
    assert "[R2-3PO shut down.]" in log_text
    assert ("Recurrent storage coordinator attached" in log_text) == enabled
    assert "Derived store preparation failed" not in log_text
    assert "Prepared fixture close failed" not in log_text and "Single fixture close failed" not in log_text


def restart_foreground_probe(process, log_path, workspace, plan, offset, sources,
                             prior_rows, generation, enabled, process_started):
    """Observe actual post-restart messages, native archival and model inputs.

    The first process-cold turn and subsequent warm turns remain separate
    from initial-process latency and concurrent writer measurements.
    """
    samples, observations, topics, requests, rows = [], [], [], [], []
    timings = {}
    assert process.stdin is not None
    for index in range(offset, len(plan)):
        marker = plan[index][1]
        visible_reply = "R2-3PO: " + fixture.REPLY
        prior_log = log_path.read_text(errors="replace")
        before = prior_log.count(visible_reply)
        sent = time.monotonic()
        process.stdin.write("talk " + marker + "\n")
        process.stdin.flush()
        await_condition(process, log_path, lambda: log_path.read_text(errors="replace").count(
            visible_reply) > before)
        answered = time.monotonic()
        samples.append((answered - sent) * 1000)
        turn_log = log_path.read_text(errors="replace")[len(prior_log):].split(visible_reply, 1)[0]
        event, archive_ms, model = measured_turn(turn_log)
        timings[marker] = (event, archive_ms, model)
        topics.append(measured_topic(turn_log, enabled))
        def recorded():
            current, current_generation = native_snapshot(workspace)
            assert current_generation == generation
            assert all(current.get(key) == value for key, value in prior_rows.items())
            assert all(current.get(key) == value for key, value in rows)
            found = [(key, value) for key, value in current.items() if value[-2] == marker]
            assert len(found) <= 1
            return found[0] if found else None
        await_condition(process, log_path, recorded)
        key, row = recorded()
        assert key == event and key not in prior_rows and row[-1] == fixture.REPLY
        rows.append((key, row))
        receipt = foreground_trace(marker, plan, index, sources)
        receipt["phase"] = "restart_process"
        requests.append(receipt)
        observations.append({"marker": marker, "event": event,
                             "sent_ms": (sent - process_started) * 1000,
                             "reply_observed_ms": (answered - process_started) * 1000,
                             "archive_ms": archive_ms})
        assert process.poll() is None, "Process exited during post-restart foreground"
    assert len(samples) == 3
    return {"latency": latency(samples), "first_reply_ms": samples[0],
            "subsequent_latency": latency(samples[1:]),
            "native_timing": summarize_native_timing(timings),
            "topic_timing": summarize_topic(topics), "observations": observations}, requests, rows


def trial(base: Path, binary: Path, url: str, enabled: bool, args, observer_mode="poll",
          *, layout=None, template=None) -> dict:
    # One observer per private trial. Late responses retain the original
    # observer; a failed trial also keeps its available transcript.
    observer = ModelObservation(fixture.CONVERSATION_OPENING)
    with fixture.LocalOllama.lock:
        if fixture.LocalOllama.request_observer is not None:
            raise RuntimeError("model observation already attached")
        fixture.LocalOllama.request_observer = observer
    failure = None
    try:
        result = _trial(base, binary, url, enabled, args, observer_mode,
                        layout=layout, template=template, model_observer=observer)
    except BaseException as error:
        failure = error
        raise
    finally:
        with fixture.LocalOllama.lock:
            fixture.LocalOllama.request_observer = None
        try:
            receipt = observer.retain(base / "model-transcript.json")
        except Exception as error:
            if failure is None:
                raise
            failure.add_note("Model transcript retention failed: " + str(error))
    result["model_observation"] = receipt
    return result


def _trial(base: Path, binary: Path, url: str, enabled: bool, args, observer_mode,
           *, layout, template, model_observer) -> dict:
    assert observer_mode in ("poll", "endpoints")
    layout = layout or ("three-file" if enabled else "disabled")
    assert enabled == (layout != "disabled")
    workspace = base / "workspace"
    flags = {"prepared_layout": False, "single_layout": False}
    paths = None
    installed = None
    if template is not None:
        from r2_cognitive_mixed_layout import install_trial, verify_template
        from r2_cognitive_layout_fixture import layout_flags, physical_paths, activate_environment, projection_receipt
        from r2_cognitive_native_installation_receipt import native_installation_receipt, preserve_native_installation
        from r2_cognitive_native_conversation_receipt import native_conversation_receipt, preserve_conversation_receipt
        from r2_cognitive_compatibility import store_bytes, native_owner_history
        flags, paths = layout_flags(layout), physical_paths(layout)
        installed = install_trial(base, template, layout)
        initial_derived_bytes = store_bytes(workspace)
    else:
        assert layout in ("three-file", "disabled")
        os.environ["R2_TEST_COGNITIVE"] = "0"
        with (base / "init.log").open("w") as log:
            subprocess.run([str(binary)], cwd=workspace, env=fixture.runtime_environment(workspace, url, args.context),
                           input="exit\n", text=True, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=45)
    initial_rows, initial_generation = native_snapshot(workspace)
    def sample_resources(pid):
        return resources(pid, workspace, cognitive_paths=paths)
    def sample_storage():
        return storage_snapshot(workspace, cognitive_paths=paths)
    def observed_progress(cohorts):
        trace = ("foreground", "appended") if template is not None else ("foreground",)
        result = progress(workspace, cohorts, trace_cohorts=trace, **flags)
        if template is not None:
            result["recent_priority_witness"] = recent_priority_witness(
                result, cohorts["historical"], cohorts["appended"])
        return result
    def observed_stores():
        return store_snapshot(workspace, **flags)
    def observed_history():
        return durable_history(workspace, **flags)
    scenario_mix = getattr(args, "scenario_mix", False)
    restart_foreground = getattr(args, "restart_foreground", False)
    if restart_foreground and not args.restart_before_drain:
        raise ValueError("post-restart foreground requires process restart")
    plan = scenario_plan(args.turns, scenario_mix, restart=restart_foreground)
    expected = {marker for _, marker in plan[:args.turns]}
    historical = set(append_native(workspace, "historical", 0, args.history,
                                   overrides=HISTORICAL if scenario_mix else None).ids)
    original, seeded_generation = native_snapshot(workspace)
    assert seeded_generation == initial_generation
    seeded_identity = hashlib.sha256(json.dumps(
        [seeded_generation.hex() if seeded_generation else None, sorted(original.items())],
        ensure_ascii=True, separators=(",", ":"), allow_nan=False).encode("ascii")).hexdigest()
    sources = historical_sources(original, historical) if scenario_mix else None
    assert all(original.get(k) == v for k, v in initial_rows.items())
    assert not set(initial_rows).intersection(historical)
    initial_storage = sample_storage()
    os.environ["R2_TEST_COGNITIVE"] = str(int(enabled))
    runtime_env = fixture.runtime_environment(workspace, url, args.context)
    if template is not None:
        activate_environment(runtime_env, layout)
    sqlite_profile = getattr(args,"sqlite_profile",False)
    runtime_env.pop("R2_SQLITE_PROFILE",None)
    if sqlite_profile:
        runtime_env["R2_SQLITE_PROFILE"]="1"
    if enabled:
        runtime_env["R2_COGNITIVE_SCHEDULER_TRACE"] = "1"
    cohorts = {"historical": historical, "appended": set(), "foreground": set()}
    initial_cohort = set(initial_rows)
    if template is not None:
        cohorts["initial_pending"] = set(template["pending"])
        assert cohorts["initial_pending"] <= initial_cohort
        initial_cohort -= cohorts["initial_pending"]
    samples, prompt_bytes, checkpoints = [], [], []
    foreground_observations = []
    foreground_requests = []
    appended_original = {}
    native_turns = {}
    topic_samples = []
    foreground_windows, write_windows = [], []
    writes: deque[Future[NativeWrite]] = deque()
    restart = None
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.requests.clear()
    model_observer.set_phase("initial_process")
    log_path = base / "trial.log"
    with log_path.open("w") as log, ThreadPoolExecutor(max_workers=1) as writer:
        process_started = time.monotonic()
        process = subprocess.Popen([str(binary)], cwd=workspace, env=runtime_env,
                                   stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True)
        try:
            await_condition(process, log_path, lambda: "R2-3PO ONLINE" in log_path.read_text(errors="replace"))
            startup_ms = (time.monotonic() - process_started) * 1000
            ready_resources = sample_resources(process.pid)
            foreground_started = time.monotonic()
            for i in range(args.turns):
                marker = plan[i][1]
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
                receipt = foreground_trace(marker, plan, i, sources) if scenario_mix else foreground_trace(marker)
                foreground_requests.append(receipt)
                prompt_bytes.append(receipt["input_bytes"])
                if (i + 1) % args.batch == 0 or i + 1 == args.turns:
                    if args.concurrent_writes:
                        new_ids = collect_appends(writes, cohorts, write_windows)
                    else:
                        # Retain the original interleaved comparison.
                        write = timed_append(workspace, i * args.batch, args.batch)
                        new_ids = write.ids
                        assert not cohorts["appended"].intersection(new_ids)
                        cohorts["appended"].update(new_ids)
                        write_windows.append(write)
                    current, _ = native_snapshot(workspace)
                    appended_original.update({k: current[k] for k in new_ids})
                    cohorts["foreground"] = {k for k, v in current.items() if v[-2] in expected}
                    sample_started = time.monotonic()
                    checkpoint = {"turn": i + 1, "resources": sample_resources(process.pid),
                                  "progress": observed_progress(cohorts) if enabled else None}
                    checkpoint.update(sample_started_ms=(sample_started - process_started) * 1000,
                                      sample_completed_ms=(time.monotonic() - process_started) * 1000)
                    assert process.poll() is None, "Process exited during foreground checkpoint"
                    checkpoints.append(checkpoint)
            if args.concurrent_writes:
                new_ids = collect_appends(writes, cohorts, write_windows, wait=True)
                current, _ = native_snapshot(workspace)
                appended_original.update({key: current[key] for key in new_ids})
                assert len(cohorts["appended"]) == args.turns * args.batch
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
            before_drain = observed_progress(cohorts) if enabled else None
            assert process.poll() is None, "Process exited before drain"
            foreground_resources = sample_resources(process.pid)
            foreground_resource_elapsed_ms = (time.monotonic() - foreground_started) * 1000
            foreground_resource_delta = resource_delta(ready_resources, foreground_resources)
            if args.restart_before_drain:
                restart_resources = foreground_resources
                restart_shutdown_started = time.monotonic()
                stop_trial(process)
                restart_shutdown_ms = (time.monotonic() - restart_shutdown_started) * 1000
                restart_closed_storage = sample_storage()
                previous_log = log_path.read_text(errors="replace")
                validate_shutdown_log(previous_log, enabled)
                previous_scheduler = scheduler_metrics(previous_log, enabled, layout)
                old_stores = observed_stores()
                old_history = observed_history()
                old_rows, old_generation = native_snapshot(workspace)
                model_observer.set_phase("restart_process")
                log_path = base / "restart.log"
                started = time.monotonic()
                with log_path.open("w") as restart_log:
                    process = subprocess.Popen(
                        [str(binary)], cwd=workspace,
                        env=runtime_env,
                        stdin=subprocess.PIPE, stdout=restart_log, stderr=subprocess.STDOUT, text=True)
                await_condition(process, log_path, lambda: "R2-3PO ONLINE" in log_path.read_text(errors="replace"))
                restart_ms = (time.monotonic() - started) * 1000
                restart_ready_resources = sample_resources(process.pid)
                new_rows, new_generation = native_snapshot(workspace)
                assert new_generation == old_generation
                assert all(new_rows.get(key) == value for key, value in old_rows.items())
                assert observed_stores() == old_stores
                preserve_history(old_history, observed_history(), "mixed-workload/restart")
                restart = {"startup_ms": restart_ms, "previous_process_resources": restart_resources,
                           "previous_shutdown_ms": restart_shutdown_ms,
                           "previous_closed_storage": restart_closed_storage,
                           "ready_resources": restart_ready_resources,
                           "previous_scheduler": previous_scheduler,
                           "previous_sqlite_profiles": summarize_sqlite_profiles(previous_log,sqlite_profile),
                           "progress": observed_progress(cohorts) if enabled else None}
                assert process.poll() is None, "Process exited during restart checkpoint"
                if restart_foreground:
                    sources[2] = restart_source(new_rows, plan[1][1], fixture.REPLY)
                    assert sources[2]["event"] in cohorts["foreground"]
                    probe_started = time.monotonic()
                    probe, requests, post_rows = restart_foreground_probe(
                        process, log_path, workspace, plan, args.turns, sources,
                        new_rows, new_generation, enabled, started)
                    probe_resources = sample_resources(process.pid)
                    probe.update(resource_elapsed_ms=(time.monotonic() - probe_started) * 1000,
                                 resources=probe_resources,
                                 resource_delta=resource_delta(restart_ready_resources, probe_resources))
                    actual.extend(post_rows)
                    cohorts["foreground"].update(key for key, _ in post_rows)
                    foreground_requests.extend(requests)
                    probe["progress"] = observed_progress(cohorts) if enabled else None
                    restart["foreground"] = probe
            # Keep all foreground checkpoints and the corpus identical.
            # Only the live drain observation policy differs between the
            # paired trials; endpoints performs no intervening SQL polls.
            interval = (getattr(args, "drain_interval", .25) if observer_mode == "poll" else None)
            fixed_window = observer_mode == "endpoints" or getattr(args, "drain_observer", "poll") == "paired"
            live_drain = (observe_live_drain(
                args.drain_seconds,
                lambda: (observed_progress(cohorts),
                         sample_resources(process.pid)),
                lambda: process.poll() is None,
                interval_seconds=interval, fixed_window=fixed_window) if enabled else None)
            baseline_window = None
            if not enabled and getattr(args, "resource_baseline_window", False):
                # Match the requested wall interval, without polling any
                # SQLite table. This is idle native activity, not backfill.
                idle_started = time.monotonic()
                idle_first = sample_resources(process.pid)
                remaining = max(0, args.drain_seconds - (time.monotonic() - idle_started))
                try:
                    process.wait(timeout=remaining)
                except subprocess.TimeoutExpired:
                    pass
                else:
                    raise AssertionError("disabled baseline exited during idle resource window")
                idle_last = sample_resources(process.pid)
                baseline_window = {"requested_duration_ms": args.drain_seconds * 1000,
                                   "elapsed_ms": (time.monotonic() - idle_started) * 1000,
                                   "first": idle_first, "last": idle_last,
                                   **resource_delta(idle_first, idle_last)}
            final_resources = sample_resources(process.pid)
            shutdown_started = time.monotonic()
            stop_trial(process)
            shutdown_ms = (time.monotonic() - shutdown_started) * 1000
            closed_storage = sample_storage()
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            if process.stdin is not None:
                process.stdin.close()
    log_text = log_path.read_text(errors="replace")
    validate_shutdown_log(log_text, enabled)
    rows, generation = native_snapshot(workspace)
    assert all(rows.get(k) == v for k, v in (original | appended_original).items())
    assert all(rows.get(k) == v for k, v in actual)
    # The initialization archive is part of the observed workload, but
    # remains separate from the three explicitly scheduled drain cohorts.
    # Any other conversation rows must be retained as unassigned evidence.
    corpus = corpus_receipt(rows, {**cohorts, "initial": initial_cohort}, generation)
    with binary.open("rb") as stream:
        binary_sha256 = hashlib.file_digest(stream, "sha256").hexdigest()
    with closing(ro(workspace / "R2" / "r2_memory.db")) as native:
        assert native.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert not native.execute("PRAGMA foreign_key_check").fetchall()
    stores = observed_stores()
    assert bool(stores) == enabled
    template_evidence = {}
    if template is not None:
        assert generation == template["generation"]
        final_installation = native_installation_receipt(workspace)
        final_conversations = native_conversation_receipt(workspace)
        preserve_native_installation(installed, final_installation, "mixed-layout")
        preserve_conversation_receipt(template["receipt"]["native_conversations"], final_conversations, "mixed-layout")
        preserve_history(template["owners"], native_owner_history(workspace), "mixed-layout")
        if enabled:
            assert stores == template["stores"]
            preserve_history(template["history"], observed_history(), "mixed-layout")
        else:
            assert store_bytes(workspace) == initial_derived_bytes
        verify_template(template)
        template_evidence = {"template_manifest_sha256": template["receipt"]["manifest_sha256"],
                             "seeded_native_identity": seeded_identity,
                             "native_installation": final_installation, "native_conversations": final_conversations,
                             "common_source_preserved": True}
        if layout == "four-file":
            cut = projection_receipt(workspace, verify_current_rows=True)
            template_evidence["closed_projection"] = {**cut, "current": cut["acknowledged"] == cut["applied"] == cut["head"]}
    if template is not None and enabled:
        # Never credit the stopped final snapshot as live priority evidence.
        witness_samples = [(f"foreground-{item['turn']}", item["progress"]) for item in checkpoints]
        witness_samples.append(("before-drain", before_drain))
        if restart:
            witness_samples.append(("restart", restart["progress"]))
            if restart_foreground:
                witness_samples.append(("restart-foreground", restart["foreground"]["progress"]))
        witness_samples.append(("live-drain", live_drain))
        witnesses = [{"phase": phase, "witness": observation["recent_priority_witness"]}
                     for phase, observation in witness_samples
                     if observation and observation.get("recent_priority_witness") is not None]
        template_evidence["recent_priority"] = {
            "status": "observed" if witnesses else "not_observed",
            "witnesses": witnesses,
            "scope": "sampled independently appended admission beyond unfinished historical scan; not continuous fairness"}
    final = observed_progress(cohorts) if enabled else None
    writer = summarize_writes(write_windows, foreground_windows, process_started)
    assert writer["rows"] == len(cohorts["appended"])
    return {"enabled": enabled, "drain_observer": observer_mode if enabled else "none",
            "physical_layout": layout, **template_evidence,
            "binary_sha256": binary_sha256, "corpus": corpus,
            "foreground_requests": foreground_requests,
            "startup_ms": startup_ms, "latency": latency(samples),
            "native_timing": native_timing, "foreground_observations": foreground_observations,
            "scheduler": scheduler_metrics(log_text, enabled, layout),
            "sqlite_profiles": summarize_sqlite_profiles(log_text,sqlite_profile),
            "topic_timing": summarize_topic(topic_samples),
            "native_writer": writer,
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


def main() -> int:
    if not __debug__:
        raise RuntimeError("mixed workload acceptance requires Python assertions")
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
    parser.add_argument("--restart-foreground", action="store_true",
                        help="Exercise three matched foreground probes after restart, before drain")
    parser.add_argument("--scenario-mix", action="store_true",
                        help="Exercise six kinds of conversation and retain actual model-input evidence")
    parser.add_argument("--layout-matrix", action="store_true",
                        help="compare disabled, one-, three- and four-file hosts from a common initialized snapshot")
    parser.add_argument("--output-dir",
                        help="Existing empty private directory for exact trials, logs, stores and progress evidence")
    args = parser.parse_args()
    if args.restart_foreground and not (args.restart_before_drain and args.scenario_mix):
        parser.error("--restart-foreground requires --restart-before-drain and --scenario-mix")
    if args.scenario_mix and (args.history < len(HISTORICAL) or args.turns < 6):
        parser.error("scenario mix requires at least two historical rows and six foreground turns")
    if args.resource_baseline_window and args.drain_observer not in ("paired", "endpoints"):
        parser.error("--resource-baseline-window requires a fixed-window observer")
    if (min(args.history, args.turns, args.batch, args.context, args.repeat) <= 0 or
            not math.isfinite(args.drain_seconds) or args.drain_seconds < 0 or
            not math.isfinite(args.drain_interval) or args.drain_interval <= 0):
        parser.error("positive workload sizes/observer interval and nonnegative drain time required")
    prepare_template = None
    if args.layout_matrix:
        from r2_cognitive_mixed_layout import prepare_template
    if args.output_dir is not None:
        output = Path(args.output_dir).absolute()
        if (not output.is_dir() or any(p.is_symlink() for p in (output, *output.parents))
                or any(output.iterdir())):
            parser.error("--output-dir requires an existing empty regular directory")
        report, status = execute_workload(output, args, fixture.serve, fixture.compile_core, trial,
                                          retain=True, prepare_template=prepare_template)
    else:
        with tempfile.TemporaryDirectory(prefix="r2-mixed-workload-") as tmp:
            report, status = execute_workload(Path(tmp), args, fixture.serve, fixture.compile_core, trial,
                                              prepare_template=prepare_template)
    print(json.dumps(report, indent=2, allow_nan=False))
    return status


if __name__ == "__main__":
    raise SystemExit(main())
