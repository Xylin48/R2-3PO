#!/usr/bin/env python3
"""Exercise seeded extended adoption in the real R2 process under mixed native load."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing, contextmanager
import json
import os
from pathlib import Path
import re
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import await_condition, durable_history, native_snapshot, preserve_history, ro
from r2_cognitive_mixed_workload import append_corpus, measured_topic, progress, stop_trial, timed_append
from r2_cognitive_pending_compatibility import compile_fixture

PENDING, APPLIED, OBSOLETE = 1, 2, 3


def adoption_state(workspace: Path) -> int:
    with closing(ro(workspace / "cognitive-workspace.db")) as db:
        ((state,),) = db.execute("SELECT state FROM ci_extended_decision_v1").fetchall()
    return state


def extended_status(workspace: Path) -> tuple[int, int, int]:
    state = adoption_state(workspace)
    with closing(ro(workspace / "cognitive-index.db")) as db, db:
        db.execute("BEGIN")
        (published,) = db.execute("SELECT count(*) FROM ci_extended_result_v1").fetchone()
        (observations,) = db.execute("SELECT count(*) FROM ci_extended_delivery_source_v1").fetchone()
    return state, published, observations


def seed(base: Path, binary: Path, url: str, boundary: int) -> Path:
    workspace = base / "workspace"
    native = workspace / "R2" / "r2_memory.db"
    os.environ["R2_TEST_COGNITIVE"] = "0"
    with (base / "bootstrap.log").open("w") as log:
        subprocess.run([str(binary)], cwd=workspace, env=fixture.runtime_environment(workspace, url, 8192),
                       input="exit\n", text=True, stdout=log, stderr=subprocess.STDOUT,
                       check=True, timeout=45)
    seeded = base / "seeded"
    seeded.mkdir()
    cloned_native = seeded / "native.db"
    # Clone the schema produced by this executable; do not seed a
    # second approximation of the Life Log tables.
    with closing(ro(native)) as source, closing(sqlite3.connect(cloned_native)) as target:
        for (sql,) in source.execute("SELECT sql FROM sqlite_schema WHERE sql IS NOT NULL "
                                     "AND name NOT LIKE 'sqlite_%' ORDER BY rowid"):
            target.execute(sql)
        target.commit()
    seeder = base / "seed-semantic"
    compile_fixture(fixture.REPO / "tests/cognitive_extended_semantic_runtime.c",
                    fixture.REPO, seeder, sanitize=False)
    subprocess.run([str(seeder), "--seed-executable", str(seeded), str(boundary)], check=True, timeout=240)
    cloned_native.replace(native)
    for filename, owner in (("work", "workspace"), ("queue", "queue"), ("index", "index")):
        (seeded / filename).replace(workspace / f"cognitive-{owner}.db")
    return workspace


def talk_while_appending(process, log_path: Path, workspace: Path,
                         cohorts: dict[str, set[int]], markers: set[str], phase: int,
                         turns: int, interval: float) -> int:
    overlaps = 0
    assert process.stdin is not None
    with ThreadPoolExecutor(max_workers=1) as writer:
        for turn in range(turns):
            if turn and interval:
                time.sleep(interval)
            marker = f"Mixed adoption fixture pass {phase} turn {turn}"
            markers.add(marker)
            sent = time.monotonic()
            process.stdin.write("talk " + marker + "\n")
            process.stdin.flush()
            native_write = writer.submit(timed_append, workspace, len(cohorts["appended"]), 1)
            await_condition(process, log_path, lambda: log_path.read_text(errors="replace").count(
                "R2-3PO: " + fixture.REPLY) > turn)
            answered = time.monotonic()
            ids, started, finished = native_write.result()
            assert not (ids & cohorts["appended"])
            cohorts["appended"].update(ids)
            overlaps += started < answered and finished > sent
    assert overlaps
    return overlaps


def refresh_foreground(workspace: Path, markers: set[str], cohorts: dict[str, set[int]]) -> None:
    rows, _ = native_snapshot(workspace)
    turns = {key: row for key, row in rows.items() if row[-2] in markers}
    assert len(turns) == len(markers) and {row[-2] for row in turns.values()} == markers
    assert all(row[-1] == fixture.REPLY for row in turns.values())
    cohorts["foreground"] = set(turns)


RECALL_QUERY = "What did we learn across the reported preferences?"
PRESSURE_CUES = ("copperplate", "amberwheel", "spindlecase", "filterbasket")
PRESSURE_QUERY = "Copperplate amberwheel spindlecase filterbasket reported preferences?"
PRESSURE_PLAN = "\n".join((*PRESSURE_CUES, "reported", "preference"))


def seed_recall_pressure(workspace: Path) -> set[int]:
    """Twelve distinct, unclassified native topic matches, three per cue.
    No candidate, relation, workspace receipt or derived row is created."""
    ids = set()
    with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db", timeout=10)) as db, db:
        for cue in PRESSURE_CUES:
            for i in range(3):
                user = f"{cue} historical observation {i}."
                reply = "Recorded observation."
                details = f"USER SAID:\n{user}\nR2 REPLIED:\n{reply}"
                event = db.execute(
                    "INSERT INTO r2_log_events(utc_time,local_time,monotonic_ms,category,event_type,summary,details,source) "
                    "VALUES('2026-12-10 00:00:00','2026-12-10 00:00:00',1,'conversation','conversation_turn',"
                    "'topic pressure fixture',?,'r2_talk');", (details,)
                ).lastrowid
                db.execute("INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) VALUES(?,?,?)",
                           (event, user, reply))
                ids.add(event)
    assert len(ids) == 12
    return ids


def verify_bound_adoption_context(supplied: str, trace: list[str], rows: dict[int, tuple],
                                  result_id: int, crowd_recall: bool) -> dict:
    """Require the exact native cue used by the current adopted result.

    The seeded original conversations are archived rows without duplicate
    event details. Their native renderer supplies one contiguous labeled
    block containing the event ID and both original utterances.
    """
    diagnostics = [line for line in trace
                   if "Foreground relation lookup" in line or
                      "Bound relation allocation" in line or
                      "stage=conversation-answer" in line]
    receipt = f"Extended adoption receipt in index={result_id}; observed historical roots=53."
    assert receipt in supplied and "A revisable scoped pattern across the supplied preferences." in supplied, (
        f"Missing current adoption {result_id}; "
        f"prior_reconsideration={'Prior extended adoption receipt=' in supplied}; "
        f"native_evidence={'Original user message: reported preference' in supplied}; "
        f"diagnostics={diagnostics!r}")
    # R2_CI_ADOPTION_CURRENT is 1; the trace must identify the same
    # independently published result as the actual model-bound metadata.
    matches = [re.search(r"rc=1 candidate=(\d+) adoption=(\d+) state=1 extended=1 "
                         r"fresh=(\d+)/(\d+) cue=(\d+) position=(\d+)\.", line)
               for line in diagnostics if "Foreground relation lookup" in line]
    matched = [tuple(map(int, match.groups())) for match in matches if match]
    assert len(matched) == 1, diagnostics
    candidate, adoption, checked, needed, cue, position = matched[0]
    assert candidate > 0 and adoption == result_id and 0 < checked == needed <= 6, matched
    assert position > (12 if crowd_recall else 0), matched
    assert any("Bound relation allocation relation=1 native_cue=1 pair=1." in line
               for line in diagnostics), diagnostics
    assert any("stage=conversation-answer" in line and "learned_relation=1" in line
               for line in diagnostics), diagnostics
    assert cue in rows and rows[cue][-2].startswith("reported preference "), rows.get(cue)
    original_user, original_reply = rows[cue][-2:]
    original = (f"  Archived conversation [{cue}] (historical dialogue):\n"
                f"    Original user message: {original_user}\n"
                f"    Original R2 response: {original_reply}\n")
    assert f"Related scoped relation {candidate} (Life Log cue {cue}):" in supplied, diagnostics
    assert original in supplied, f"Missing exact native archive block for cue {cue}"
    return {"candidate": candidate, "result": adoption, "cue": cue,
            "position": position, "verified_sources": checked}


def verify_foreground_recall(process, log_path: Path, workspace: Path, expected: int,
                             crowd_recall: bool = False) -> dict | None:
    assert process.stdin is not None
    with fixture.LocalOllama.lock:
        start = len(fixture.LocalOllama.requests)
    query = PRESSURE_QUERY if crowd_recall else RECALL_QUERY
    log_start = len(log_path.read_text(errors="replace").splitlines())
    process.stdin.write("talk " + query + "\n")
    process.stdin.flush()
    def recorded():
        rows, _ = native_snapshot(workspace)
        return [row[-1] for row in rows.values() if row[-2] == query] == [fixture.REPLY]
    await_condition(process, log_path, recorded)
    with fixture.LocalOllama.lock:
        recalls = [request["messages"] for request in fixture.LocalOllama.requests[start:]
                   if request["messages"][0]["content"].startswith(fixture.CONVERSATION_POLICIES)
                   and request["messages"][-1]["content"] == query]
        planners = [request for request in fixture.LocalOllama.requests[start:]
                    if "internal associative-memory retrieval planner" in request["messages"][0]["content"]
                    and request["messages"][-1]["content"] == query]
    if crowd_recall:
        assert len(planners) == 1, "The deterministic pressure plan must be requested through native inference"
    assert len(recalls) == 1
    supplied = "\n".join(message["content"] for message in recalls[0] if message["role"] == "system")
    if expected == APPLIED:
        with closing(ro(workspace / "cognitive-index.db")) as db:
            ((result_id,),) = db.execute("SELECT id FROM ci_extended_result_v1").fetchall()
        trace = log_path.read_text(errors="replace").splitlines()[log_start:]
        rows, _ = native_snapshot(workspace)
        verified = verify_bound_adoption_context(supplied, trace, rows, result_id, crowd_recall)
        timing = measured_topic("\n".join(trace), True)
        assert timing["rendered"] and timing["observed"] >= verified["verified_sources"] - 2, timing
        if crowd_recall:
            assert timing["late"] > 0, timing
        return {**verified, "topic_timing": timing}
    assert "Original user message: reported preference" in supplied
    assert "Extended adoption receipt in index=" not in supplied
    assert "A revisable scoped pattern across the supplied preferences." not in supplied
    return None


def mixed_run(base: Path, binary: Path, url: str, args) -> dict:
    workspace = seed(base, binary, url, args.boundary)
    initial = extended_status(workspace)
    assert initial == (PENDING, int(args.boundary == 4), 53 if args.boundary == 4 else 0)
    accepted = durable_history(workspace)
    assert len(accepted["extended_decisions"]) == 1 and accepted["workspace_accepted_frames"]
    native = workspace / "R2" / "r2_memory.db"
    initial_rows, generation = native_snapshot(workspace)
    assert len(initial_rows) == 53 and generation
    expected = OBSOLETE if args.correct_before_publication else APPLIED
    if expected == OBSOLETE:
        with closing(sqlite3.connect(native)) as db, db:
            assert db.execute("UPDATE r2_log_conversations SET assistant_text=? WHERE event_id=1",
                              ("Corrected historical interpretation.",)).rowcount == 1
    historical = append_corpus(workspace, "historical", 0, args.history)
    if args.crowd_recall:
        pressure = seed_recall_pressure(workspace)
        assert not (historical & pressure)
        historical.update(pressure)
    original, _ = native_snapshot(workspace)
    assert all(original.get(key) == value for key, value in initial_rows.items()
               if expected == APPLIED or key != 1)
    if expected == OBSOLETE:
        assert original[1] == (*initial_rows[1][:-1], "Corrected historical interpretation.")
    cohorts = {"historical": historical | set(initial_rows), "appended": set(), "foreground": set()}
    markers: set[str] = set()
    overlaps = 0
    recall_receipt = None
    os.environ["R2_TEST_COGNITIVE"] = "1"
    env = fixture.runtime_environment(workspace, url, 8192)
    for phase, turns in enumerate((2, args.turns)):
        log_path = base / f"phase-{phase}.log"
        with log_path.open("w") as output:
            process = subprocess.Popen([str(binary)], cwd=workspace, env=env, stdin=subprocess.PIPE,
                                       stdout=output, stderr=subprocess.STDOUT, text=True)
            try:
                await_condition(process, log_path, lambda: "R2-3PO ONLINE" in log_path.read_text(errors="replace"))
                overlaps += talk_while_appending(process, log_path, workspace, cohorts, markers,
                                                phase, turns, args.interval if phase else 0)
                refresh_foreground(workspace, markers, cohorts)
                if phase:
                    def completed():
                        stage = adoption_state(workspace)
                        assert stage in (PENDING, expected), stage
                        if stage != expected:
                            return False
                        current = progress(workspace, cohorts)["cohorts"]
                        return not current["appended"]["remaining"] and not current["foreground"]["remaining"]
                    # Status sampling is separate from the foreground
                    # reply measurement. Keep observer lock churn low.
                    await_condition(process, log_path, completed, timeout=args.wait_seconds,
                                    poll_interval=0.5)
                    recall_receipt = verify_foreground_recall(
                        process, log_path, workspace, expected, args.crowd_recall)
                elif args.boundary == 3 and expected == APPLIED:
                    await_condition(process, log_path, lambda: extended_status(workspace)[2] > 0,
                                    timeout=args.wait_seconds, poll_interval=0.5)
                stop_trial(process)
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
                if process.stdin is not None:
                    process.stdin.close()
        assert "[R2-3PO shut down.]" in log_path.read_text(errors="replace")
        preserve_history(accepted, durable_history(workspace), f"mixed-adoption/phase-{phase}")
        if not phase:
            at_restart = extended_status(workspace)
            assert at_restart[0] == PENDING, "Operation must be pending at the restart boundary"
            if args.boundary == 3 and expected == APPLIED:
                assert at_restart[1] == 0 and at_restart[2] > 0
            before_restart, _ = native_snapshot(workspace)
    rows, current_generation = native_snapshot(workspace)
    assert current_generation == generation
    assert all(rows.get(key) == value for key, value in (before_restart | original).items())
    for number, key in enumerate(sorted(cohorts["appended"])):
        assert rows[key][-2:] == (f"Mixed workload appended observation {number:08d}.", "Recorded observation.")
    with closing(ro(native)) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert not db.execute("PRAGMA foreign_key_check").fetchall()
    final = extended_status(workspace)
    if expected == APPLIED:
        assert final == (APPLIED, 1, 53)
    else:
        assert final[0:2] == (OBSOLETE, 0)
    return {"initial": initial, "pending_at_restart": at_restart, "terminal": final,
            "overlapping_native_transactions": overlaps, "foreground_recall_verified": True,
            "foreground_recall_receipt": recall_receipt,
            "progress": progress(workspace, cohorts)}


@contextmanager
def mixed_fixture_directory(args):
    """Keep only this disposable fixture when explicitly requested.
    Never retain a live installation or copy arbitrary host directories."""
    base = Path(tempfile.mkdtemp(prefix="r2-mixed-extended-"))
    with fixture.LocalOllama.lock:
        start = len(fixture.LocalOllama.requests)
    retained = False
    try:
        yield base
    except BaseException as error:
        if args.keep_failure:
            retained = True
            print(f"Retained failed synthetic fixture: {base}", file=sys.stderr, flush=True)
            try:
                query = PRESSURE_QUERY if args.crowd_recall else RECALL_QUERY
                with fixture.LocalOllama.lock:
                    requests = [
                        request for request in fixture.LocalOllama.requests[start:]
                        if request.get("messages") and
                        request["messages"][-1].get("content") == query
                    ]
                report = {
                    "configuration": vars(args),
                    "error_type": type(error).__name__,
                    "error": str(error),
                    "recall_requests": requests,
                    "scope": "synthetic fixture only; no live installation",
                }
                with (base / "failure.json").open("x", encoding="utf-8") as output:
                    json.dump(report, output, indent=2)
                    output.write("\n")
            except Exception as report_error:
                # A diagnostic failure must not replace the actual test
                # failure. The original logs and stores are still retained.
                print(f"Could not write failure report: {report_error}",
                      file=sys.stderr, flush=True)
        raise
    finally:
        if not retained:
            shutil.rmtree(base)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--boundary", type=int, choices=(3, 4), default=3,
                        help="3: verified before publication. 4: published before acknowledgment.")
    parser.add_argument("--correct-before-publication", action="store_true")
    parser.add_argument("--crowd-recall", action="store_true",
                        help="Require exact current adoption from beyond 12 earlier native topic matches")
    parser.add_argument("--keep-failure", action="store_true",
                        help="Retain failed disposable stores, logs and exact synthetic recall requests")
    parser.add_argument("--history", type=int, default=1024)
    parser.add_argument("--turns", type=int, default=12)
    parser.add_argument("--interval", type=float, default=.5, help="Seconds between foreground requests")
    parser.add_argument("--wait-seconds", type=int, default=360)
    args = parser.parse_args()
    if min(args.history, args.turns, args.wait_seconds) <= 0 or args.interval < 0:
        parser.error("positive sizes and timeout, and a nonnegative interval, are required")
    if args.correct_before_publication and args.boundary != 3:
        parser.error("the correction case starts before destination publication")
    if args.crowd_recall and args.correct_before_publication:
        parser.error("the late-current-adoption case requires an unchanged original basis")
    with mixed_fixture_directory(args) as base:
        server, thread = fixture.serve()
        try:
            if args.crowd_recall:
                fixture.LocalOllama.compatibility_retrieval_plans = {PRESSURE_QUERY: PRESSURE_PLAN}
            os.environ["R2_TEST_COGNITIVE"] = "1"
            binary = fixture.compile_core(base, accelerate_reflection=False)
            result = mixed_run(base, binary, f"http://127.0.0.1:{server.server_port}", args)
        finally:
            fixture.LocalOllama.compatibility_retrieval_plans = {}
            server.shutdown()
            server.server_close()
            thread.join(timeout=3)
    print(json.dumps({"configuration": vars(args), **result}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
