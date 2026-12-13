#!/usr/bin/env python3
"""Phase G executable acceptance: sealed native/derived restore and resumed discovery.

Compile the exact candidate into two independent disposable fixture layouts.
The scripted loopback model tests real native persistence and integration,
not independent model cognition. Pending native turns are deliberately
appended while the original core is stopped. This does not substitute for
the separate queue-commit/ack and extended-operation interruption fixtures.
"""
from __future__ import annotations

import argparse
from contextlib import closing
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import (
    archive, await_condition, build, durable_history, native_owner_case,
    native_owner_history, native_snapshot, owner_model_trace, preserve_history,
    ro, run_case, seed_legacy_diary, store_bytes, store_snapshot, turn_processed,
)
from r2_cognitive_mixed_workload import append_corpus, stop_trial
from r2_cognitive_restore_layout import REQUIRED, OPTIONAL, digest, fixture_layout
from r2_cognitive_workload_progress import progress
from r2_cognitive_topology_inventory import topology_catalog

sys.path.insert(0, str(fixture.REPO / "tools"))
import audit_r2_databases as audit


def canonical_paths(workspace: Path) -> dict[str, Path]:
    return {name: workspace / ("cognitive-" + Path(name).name)
            for name in audit.COGNITIVE_DATABASES}


def sealed_source_digests(workspace: Path) -> dict[str, str]:
    paths = canonical_paths(workspace)
    paths.update({name: workspace / "R2" / name for name in REQUIRED if name not in paths})
    paths.update({name: workspace / name for name in OPTIONAL if (workspace / name).exists()})
    return {name: digest(path) for name, path in paths.items()}


def source_case(binary: Path, base: Path, url: str, timeout: int) -> set[int]:
    workspace = base / "workspace"
    workspace.mkdir()
    seed_legacy_diary(workspace)
    case = native_owner_case("detached-restore")
    request, filename, content, diary = case
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.requests.clear()
        fixture.LocalOllama.compatibility_writes = {request: (filename, content)}
        fixture.LocalOllama.compatibility_diary_entry = diary
    try:
        run_case(binary, workspace, url, "Original accepted restore fixture turn.",
                 True, True, base / "source.log", timeout, case)
        owner_model_trace(case)
    finally:
        with fixture.LocalOllama.lock:
            fixture.LocalOllama.compatibility_writes = {}
            fixture.LocalOllama.compatibility_diary_entry = None
    # Equal text is deliberately NOT an equal event identity.
    first = append_corpus(workspace, "detached-pending", 0, 1)
    second = append_corpus(workspace, "detached-pending", 0, 1)
    assert len(first) == len(second) == 1 and not (first & second)
    pending = first | second
    rows, generation = native_snapshot(workspace)
    assert generation and len({rows[key][-2:] for key in pending}) == 1
    pending_progress = progress(workspace, {"pending": pending})["cohorts"]["pending"]
    assert pending_progress["remaining"] == 2 and pending_progress["historical_admitted"] == 0
    return pending


def resume_restored(binary: Path, workspace: Path, url: str, pending: set[int],
                    log_path: Path, timeout: int) -> dict:
    os.environ["R2_TEST_COGNITIVE"] = "1"
    env = fixture.runtime_environment(workspace, url, 8192)
    marker = "New foreground turn after detached restoration."
    with log_path.open("w", encoding="utf-8") as output:
        process = subprocess.Popen([str(binary)], cwd=workspace, env=env, stdin=subprocess.PIPE,
                                   stdout=output, stderr=subprocess.STDOUT, text=True)
        try:
            await_condition(process, log_path, lambda: "R2-3PO ONLINE" in log_path.read_text(errors="replace"))
            assert "Recurrent storage coordinator attached" in log_path.read_text(errors="replace")
            assert process.stdin is not None
            process.stdin.write("talk " + marker + "\n")
            process.stdin.flush()
            await_condition(process, log_path,
                            lambda: "R2-3PO: " + fixture.REPLY in log_path.read_text(errors="replace"))
            def finished():
                observed = progress(workspace, {"pending": pending}, trace_cohorts=("pending",))
                if observed["cohorts"]["pending"]["remaining"] or not turn_processed(workspace, marker):
                    return None
                return observed
            await_condition(process, log_path, finished, timeout, poll_interval=.5)
            observed = finished()
            assert observed is not None
            stop_trial(process)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            if process.stdin is not None:
                process.stdin.close()
    text = log_path.read_text(errors="replace")
    assert "[R2-3PO shut down.]" in text
    assert "Derived store preparation failed" not in text and "Reasoning activation failed" not in text
    return observed


def exercise(base: Path, candidate: Path, url: str, sanitize: bool, timeout: int) -> dict:
    source_base, restored_base = base / "source-core", base / "restored-core"
    source_base.mkdir()
    restored_base.mkdir()
    source_binary = build(candidate, source_base, "source-on", True, sanitize)
    restored_on = build(candidate, restored_base, "restored-on", True, sanitize)
    restored_off = build(candidate, restored_base, "restored-off", False, sanitize)
    source_workspace, restored_workspace = source_base / "workspace", restored_base / "workspace"
    pending = source_case(source_binary, source_base, url, timeout)
    original_rows, generation = native_snapshot(source_workspace)
    original_owners = native_owner_history(source_workspace)
    original_stores = store_snapshot(source_workspace)
    original_history = durable_history(source_workspace)
    before_progress = progress(source_workspace, {"pending": pending}, trace_cohorts=("pending",))
    original_bytes = sealed_source_digests(source_workspace)
    sealed, detached = base / "sealed", base / "detached"
    audit.create_snapshot_set(source_workspace / "R2", sealed,
                              gameboy_root=source_workspace / "Devices/GameBoyAdvance",
                              cognitive_paths=canonical_paths(source_workspace))
    manifest = audit.verify_snapshot_manifest(sealed)
    assert manifest["status"] == "verified", manifest
    result = audit.restore_snapshot_set(sealed, detached)
    assert result["status"] == "restored" and not result["activated"]
    assert result["cognitive_handoffs"]["status"] == "checked", result
    assert audit.verify_snapshot_manifest(detached) == manifest
    sealed_catalog = topology_catalog({name: detached / f"Cognitive/{name}.db"
                                       for name in ("workspace", "queue", "index")})
    mapping = fixture_layout(detached, restored_workspace, manifest["present"])
    relocated_catalog = topology_catalog({name: restored_workspace / f"cognitive-{name}.db"
                                          for name in ("workspace", "queue", "index")})
    assert relocated_catalog == sealed_catalog
    assert native_snapshot(restored_workspace) == (original_rows, generation)
    assert native_owner_history(restored_workspace) == original_owners
    assert store_snapshot(restored_workspace) == original_stores
    assert durable_history(restored_workspace) == original_history
    assert progress(restored_workspace, {"pending": pending}, trace_cohorts=("pending",)) == before_progress
    # Disabled compile must neither use nor alter retained cognitive data,
    # even when its environment explicitly supplies the cognitive paths.
    derived_before = store_bytes(restored_workspace)
    run_case(restored_off, restored_workspace, url, "Disabled build after detached restoration.",
             True, False, restored_base / "disabled.log", timeout)
    assert store_bytes(restored_workspace) == derived_before
    disabled_rows, disabled_generation = native_snapshot(restored_workspace)
    assert disabled_generation == generation
    assert all(disabled_rows.get(key) == row for key, row in original_rows.items())
    assert len(disabled_rows) == len(original_rows) + 1
    disabled_turn = set(disabled_rows) - set(original_rows)
    observed = resume_restored(restored_on, restored_workspace, url, pending | disabled_turn,
                               restored_base / "resumed.log", timeout)
    assert not observed["cohorts"]["pending"]["remaining"]
    current, current_generation = native_snapshot(restored_workspace)
    assert current_generation == generation and all(current.get(key) == row for key, row in disabled_rows.items())
    assert store_snapshot(restored_workspace) == original_stores
    preserve_history(original_history, durable_history(restored_workspace), "restored")
    preserve_history(original_owners, native_owner_history(restored_workspace), "restored/native")
    with closing(ro(restored_workspace / "cognitive-index.db")) as db:
        distinct = db.execute(
            "SELECT r.native_id,e.id FROM ci_episode e JOIN ci_ref r ON r.id=e.anchor_ref "
            "WHERE r.generation=? AND r.owner=2 AND r.native_id IN (?,?) ORDER BY r.native_id",
            (generation, *sorted(pending))).fetchall()
    assert len(distinct) == 2 and {row[0] for row in distinct} == pending and len({row[1] for row in distinct}) == 2
    assert sealed_source_digests(source_workspace) == original_bytes
    assert audit.verify_snapshot_manifest(sealed) == audit.verify_snapshot_manifest(detached) == manifest
    return {"manifest_format": manifest["format"], "relocated_roles": len(mapping),
            "native_generation": generation.hex(), "original_turns": len(original_rows),
            "sealed_schema_catalog": sealed_catalog,
            "restored_turns": len(current), "distinct_duplicate_episodes": distinct,
            "live_pending_progress": observed["cohorts"]["pending"],
            "retained_derived_bytes_in_disabled_build": True,
            "original_and_detached_seal_unchanged": True}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--progress-timeout", type=int, default=600)
    args = parser.parse_args()
    if args.progress_timeout <= 0:
        parser.error("progress timeout must be positive")
    with tempfile.TemporaryDirectory(prefix="r2-detached-runtime-") as directory:
        base = Path(directory)
        candidate = base / "candidate"
        sha = archive(args.candidate, candidate)
        server, thread = fixture.serve()
        try:
            result = exercise(base, candidate, f"http://127.0.0.1:{server.server_port}",
                              args.sanitize, args.progress_timeout)
            print(json.dumps({"candidate": sha, "scope": "scripted-model executable restore",
                              **result}, indent=2))
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=3)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
