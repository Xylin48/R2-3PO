#!/usr/bin/env python3
"""Compare typed reply latency with cognitive integration enabled and disabled.

Uses a temporary production build and the offline conversation fixture's
scripted loopback model. Results are exploratory and carry no timing gate.
"""
from __future__ import annotations

from contextlib import closing
from pathlib import Path
import os
import shutil
import sqlite3
import statistics
import subprocess
import tempfile
import time

import r2_offline_conversation_integration as fixture

CONTEXT = 8192
HISTORY = 4096
SAMPLES_PER_PROCESS = 12
SCHEDULER_WARMUP_SECONDS = 15
# The scheduler runs once per second and visits multiple lanes before
# returning to the historical source. Leave room for a full rotation
# while sampling foreground replies in both modes.
TURN_SPACING_SECONDS = 2


def wait_for(process: subprocess.Popen, output: Path, needle: str, count: int) -> None:
    deadline = time.monotonic() + 30
    while time.monotonic() < deadline and process.poll() is None:
        if output.read_text(errors="replace").count(needle) >= count:
            return
        time.sleep(0.002)
    raise AssertionError(output.read_text(errors="replace")[-6000:])


def seed_history(workspace: Path) -> int:
    with closing(sqlite3.connect(workspace / "R2" / "r2_memory.db")) as db, db:
        old_max = db.execute("SELECT max(id) FROM r2_log_events;").fetchone()[0]
        ids = range(old_max + 1, old_max + HISTORY + 1)
        db.executemany(
            "INSERT INTO r2_log_events(id,utc_time,local_time,monotonic_ms,category,event_type,summary,source) "
            "VALUES(?, '2026-12-10 00:00:00', '2026-12-10 00:00:00', ?, 'conversation', 'conversation_turn', "
            "'Synthetic timing history', 'r2_talk');",
            ((native_id, native_id) for native_id in ids),
        )
        db.executemany(
            "INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) VALUES(?,?,?);",
            ((native_id, f"Synthetic historical report number {native_id}.", "Recorded.") for native_id in ids),
        )
    return ids.stop - 1


def feed_position(workspace: Path) -> tuple[int, int]:
    path = workspace / "cognitive-index.db"
    with closing(sqlite3.connect(f"file:{path}?mode=ro", uri=True)) as db:
        row = db.execute("SELECT after_id,through_id FROM ci_turn_scan "
                         "WHERE id=(SELECT scan_id FROM ci_turn_feed);").fetchone()
    assert row is not None
    return row


def measure(binary: Path, workspace: Path, url: str, log_path: Path, enabled: int, seed_end: int) -> list[float]:
    os.environ["R2_TEST_COGNITIVE"] = str(enabled)
    env = fixture.runtime_environment(workspace, url, CONTEXT)
    elapsed = []
    with log_path.open("w") as log:
        with subprocess.Popen([str(binary)], cwd=workspace, env=env, stdin=subprocess.PIPE,
                              stdout=log, stderr=subprocess.STDOUT, text=True) as process:
            assert process.stdin is not None
            try:
                wait_for(process, log_path, "R2-3PO ONLINE", 1)
                time.sleep(SCHEDULER_WARMUP_SECONDS)
                before = feed_position(workspace)[0] if enabled else 0
                if enabled:
                    assert before > 0, log_path.read_text(errors="replace")[-5000:]
                for turn in range(SAMPLES_PER_PROCESS + 1):
                    if turn:
                        time.sleep(TURN_SPACING_SECONDS)
                    start = time.monotonic()
                    process.stdin.write(f"talk Timing foreground record {turn}.\n")
                    process.stdin.flush()
                    wait_for(process, log_path, "R2-3PO: " + fixture.REPLY, turn + 1)
                    if turn:
                        elapsed.append((time.monotonic() - start) * 1000)
                after_and_through = feed_position(workspace) if enabled else None
                process.stdin.write("exit\n")
                process.stdin.flush()
                assert process.wait(timeout=30) == 0
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
    output = log_path.read_text(errors="replace")
    assert ("Recurrent storage coordinator attached" in output) == bool(enabled)
    assert "[R2-3PO shut down.]" in output
    if after_and_through is not None:
        after, through = after_and_through
        assert 0 < before < after < through and through >= seed_end, (before, after, through)
        print(f"{log_path.stem} cognitive={enabled} feed cursor {before} to {after} of {through}.", flush=True)
    return elapsed


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="r2-cognitive-timing-") as name:
        base = Path(name)
        workspace = base / "workspace"
        os.environ["R2_TEST_COGNITIVE"] = "1"
        binary = fixture.compile_core(base)
        server, thread = fixture.serve()
        url = f"http://127.0.0.1:{server.server_port}"
        samples: dict[int, list[float]] = {0: [], 1: []}
        try:
            os.environ["R2_TEST_COGNITIVE"] = "0"
            fixture.conversation(binary, workspace, url,
                                 tuple(f"Timing history record {i}." for i in range(1, 13)), CONTEXT)
            seed_end = seed_history(workspace)
            seed = base / "seed"
            shutil.copytree(workspace, seed)
            for batch, enabled in enumerate((0, 1, 1, 0)):
                shutil.rmtree(workspace)
                shutil.copytree(seed, workspace)
                values = measure(binary, workspace, url, base / f"batch-{batch}.log", enabled, seed_end)
                samples[enabled].extend(values)
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=3)
        for enabled, values in samples.items():
            values.sort()
            p95 = values[(95 * len(values) + 99) // 100 - 1]
            print(f"cognitive={enabled} n={len(values)} p50={statistics.median(values):.1f} ms "
                  f"p95={p95:.1f} ms range={values[0]:.1f}–{values[-1]:.1f} ms")


if __name__ == "__main__":
    main()
