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
from contextlib import closing, nullcontext
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import (
    archive, await_condition, build, durable_history, native_owner_case,
    native_owner_history, native_snapshot, owner_diary_processed, owner_model_trace,
    owner_write_processed, preserve_history,
    ro, run_case, seed_legacy_diary, store_bytes, store_snapshot, turn_processed,
)
from r2_cognitive_layout_fixture import copy_original_action
from r2_cognitive_mixed_workload import append_corpus, stop_trial
from r2_cognitive_native_installation_receipt import native_installation_receipt, preserve_native_installation, append_receipt, regular_identity
from r2_cognitive_installed_native_seed import qualifying_native_receipt
from r2_cognitive_native_conversation_receipt import (
    native_conversation_receipt, preserve_conversation_receipt, require_complete_archive,
)
from r2_cognitive_restore_layout import REQUIRED, OPTIONAL, digest, fixture_layout
from r2_cognitive_workload_progress import progress
from r2_cognitive_topology_inventory import topology_catalog

sys.path.insert(0, str(fixture.REPO / "tools"))
import audit_r2_databases as audit

DRIVER = Path("tests/r2_cognitive_restore_runtime.py")
DISABLED_MARKER = "Disabled build after detached restoration."
RESUMED_MARKER = "New foreground turn after detached restoration."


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
        assert owner_write_processed(workspace, case)
        assert owner_diary_processed(workspace, case)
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
    require_complete_archive(native_conversation_receipt(workspace), rows, "detached/source")
    pending_progress = progress(workspace, {"pending": pending})["cohorts"]["pending"]
    assert pending_progress["remaining"] == 2 and pending_progress["historical_admitted"] == 0
    return pending


def detached_action_qualification(source_workspace, case_name="detached-restore"):
    request, filename, content, entry = native_owner_case(case_name)
    action = source_workspace / filename
    inputs = {"request": request, "response": fixture.REPLY, "content": content,
              "entry": entry, "original_path": str(action.resolve())}
    return {"filename": filename, "inputs": inputs, "native": qualifying_native_receipt(
        source_workspace / "R2/r2_memory.db", action, **inputs)}


def verify_detached_action(workspace, qualification):
    observed = qualifying_native_receipt(workspace / "R2/r2_memory.db",
        workspace / qualification["filename"], **qualification["inputs"])
    if observed != qualification["native"]:
        raise ValueError("relocated qualifying turn/action/Diary receipt differs")


def resume_restored(binary: Path, workspace: Path, url: str, pending: set[int],
                    log_path: Path, timeout: int) -> dict:
    os.environ["R2_TEST_COGNITIVE"] = "1"
    env = fixture.runtime_environment(workspace, url, 8192)
    marker = RESUMED_MARKER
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
    original_installation = native_installation_receipt(source_workspace)
    original_conversations = native_conversation_receipt(source_workspace)
    original_stores = store_snapshot(source_workspace)
    original_history = durable_history(source_workspace)
    before_progress = progress(source_workspace, {"pending": pending}, trace_cohorts=("pending",))
    original_bytes = sealed_source_digests(source_workspace)
    qualification = detached_action_qualification(source_workspace)
    action = qualification["filename"]
    action_sha256 = digest(source_workspace / action)
    action_identity = regular_identity(source_workspace / action, nonempty=True)
    action_model_trace = owner_model_trace(native_owner_case("detached-restore"))
    # The native manifest has a fixed database inventory. Retain the action
    # beside it as an independently checked companion, not a native table.
    action_seal = base / "sealed-action"
    action_seal.mkdir()
    audit._copy_marker(source_workspace / action, action_seal / action)
    sealed_action_identity = regular_identity(action_seal / action, nonempty=True)
    assert sealed_action_identity != action_identity
    sealed, detached = base / "sealed", base / "detached"
    audit.create_snapshot_set(source_workspace / "R2", sealed,
                              gameboy_root=source_workspace / "Devices/GameBoyAdvance",
                              cognitive_paths=canonical_paths(source_workspace))
    manifest = audit.verify_snapshot_manifest(sealed)
    assert manifest["status"] == "verified", manifest
    assert qualifying_native_receipt(sealed / "r2_memory.db", action_seal / action,
                                    **qualification["inputs"]) == qualification["native"]
    result = audit.restore_snapshot_set(sealed, detached)
    assert result["status"] == "restored" and not result["activated"]
    assert result["cognitive_handoffs"]["status"] == "checked", result
    assert audit.verify_snapshot_manifest(detached) == manifest
    sealed_catalog = topology_catalog({name: detached / f"Cognitive/{name}.db"
                                       for name in ("workspace", "queue", "index")})
    mapping = fixture_layout(detached, restored_workspace, manifest["present"])
    assert qualifying_native_receipt(detached / "r2_memory.db", action_seal / action,
                                    **qualification["inputs"]) == qualification["native"]
    copy_original_action(action_seal, restored_workspace, action)
    restored_action_identity = regular_identity(restored_workspace / action, nonempty=True)
    assert restored_action_identity not in (action_identity, sealed_action_identity)
    verify_detached_action(restored_workspace, qualification)
    relocated_catalog = topology_catalog({name: restored_workspace / f"cognitive-{name}.db"
                                          for name in ("workspace", "queue", "index")})
    assert relocated_catalog == sealed_catalog
    assert native_snapshot(restored_workspace) == (original_rows, generation)
    relocated_installation = native_installation_receipt(restored_workspace)
    assert native_conversation_receipt(restored_workspace) == original_conversations
    assert relocated_installation["initialized"]["sha256"] == original_installation["initialized"]["sha256"]
    for name, owner in original_installation["owners"].items():
        relocated = relocated_installation["owners"][name]
        assert all(relocated[key] == owner[key] for key in ("required_table", "generation", "schema_sha256", "application_id", "user_version"))
        assert relocated["identity"] != owner["identity"]
    assert native_owner_history(restored_workspace) == original_owners
    assert store_snapshot(restored_workspace) == original_stores
    assert durable_history(restored_workspace) == original_history
    assert progress(restored_workspace, {"pending": pending}, trace_cohorts=("pending",)) == before_progress
    # Disabled compile must neither use nor alter retained cognitive data,
    # even when its environment explicitly supplies the cognitive paths.
    derived_before = store_bytes(restored_workspace)
    run_case(restored_off, restored_workspace, url, DISABLED_MARKER,
             True, False, restored_base / "disabled.log", timeout)
    assert digest(restored_workspace / action) == action_sha256
    assert regular_identity(restored_workspace / action, nonempty=True) == restored_action_identity
    verify_detached_action(restored_workspace, qualification)
    assert store_bytes(restored_workspace) == derived_before
    disabled_rows, disabled_generation = native_snapshot(restored_workspace)
    assert disabled_generation == generation
    assert all(disabled_rows.get(key) == row for key, row in original_rows.items())
    assert len(disabled_rows) == len(original_rows) + 1
    disabled_turn = set(disabled_rows) - set(original_rows)
    disabled_event, = disabled_turn
    assert disabled_rows[disabled_event][-2:] == (DISABLED_MARKER, fixture.REPLY)
    disabled_installation = native_installation_receipt(restored_workspace)
    preserve_native_installation(relocated_installation, disabled_installation, "detached/disabled")
    disabled_conversations = native_conversation_receipt(restored_workspace)
    require_complete_archive(disabled_conversations, disabled_rows, "detached/disabled")
    preserve_conversation_receipt(original_conversations, disabled_conversations, "detached/disabled")
    observed = resume_restored(restored_on, restored_workspace, url, pending | disabled_turn,
                               restored_base / "resumed.log", timeout)
    assert not observed["cohorts"]["pending"]["remaining"]
    current, current_generation = native_snapshot(restored_workspace)
    assert current_generation == generation and all(current.get(key) == row for key, row in disabled_rows.items())
    resumed_turn = set(current) - set(disabled_rows)
    assert len(resumed_turn) == 1
    resumed_event, = resumed_turn
    assert current[resumed_event][-2:] == (RESUMED_MARKER, fixture.REPLY)
    stopped_progress = progress(restored_workspace,
        {"pending": pending | disabled_turn, "resumed": resumed_turn},
        trace_cohorts=("pending", "resumed"))
    assert all(not cohort["remaining"] for cohort in stopped_progress["cohorts"].values())
    final_installation = native_installation_receipt(restored_workspace)
    preserve_native_installation(disabled_installation, final_installation, "detached/resumed")
    final_conversations = native_conversation_receipt(restored_workspace)
    require_complete_archive(final_conversations, current, "detached/resumed")
    preserve_conversation_receipt(disabled_conversations, final_conversations, "detached/resumed")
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
    assert digest(source_workspace / action) == digest(restored_workspace / action) == digest(action_seal / action) == action_sha256
    assert regular_identity(source_workspace / action, nonempty=True) == action_identity
    assert regular_identity(action_seal / action, nonempty=True) == sealed_action_identity
    assert regular_identity(restored_workspace / action, nonempty=True) == restored_action_identity
    verify_detached_action(source_workspace, qualification)
    verify_detached_action(restored_workspace, qualification)
    assert audit.verify_snapshot_manifest(sealed) == audit.verify_snapshot_manifest(detached) == manifest
    return {"manifest_format": manifest["format"], "relocated_roles": len(mapping),
            "manifest": manifest, "restore_receipt": result, "relocation_mapping": mapping,
            "source_native_installation": original_installation,
            "relocated_native_installation": relocated_installation,
            "disabled_native_installation": disabled_installation,
            "final_native_installation": final_installation,
            "source_native_conversations": original_conversations,
            "final_native_conversations": final_conversations,
            "original_native_action": {"filename": action, "sha256": action_sha256,
                "source_identity": action_identity, "sealed_identity": sealed_action_identity,
                "restored_identity": restored_action_identity},
            "qualifying_native_receipt": qualification, "action_model_trace": action_model_trace,
            "binaries": {name: digest(binary) for name, binary in (("source-on", source_binary),
                         ("restored-on", restored_on), ("restored-off", restored_off))},
            "native_generation": generation.hex(), "original_turns": len(original_rows),
            "sealed_schema_catalog": sealed_catalog,
            "restored_turns": len(current), "distinct_duplicate_episodes": distinct,
            "live_pending_progress": observed["cohorts"]["pending"],
            "stopped_progress": stopped_progress,
            "retained_derived_bytes_in_disabled_build": True,
            "original_and_detached_seal_unchanged": True}


def execute_archive(base, revision, sanitize, timeout):
    if not __debug__:
        raise RuntimeError("relocated executable restore requires Python assertions")
    evidence = base / "restore-run.jsonl"
    append_receipt(evidence, {"status": "started", "candidate": revision, "sanitize": sanitize})
    server = thread = None
    try:
        server, thread = fixture.serve()
        result = exercise(base, fixture.REPO, f"http://127.0.0.1:{server.server_port}",
                          sanitize, timeout)
        report = {"candidate": revision, "sanitize": sanitize,
                  "scope": "scripted-model executable restore; existing three-role layout",
                  **result}
        with (base / "restore-result.json").open("x", encoding="utf-8") as stream:
            json.dump(report, stream, indent=2, allow_nan=False)
            stream.write("\n")
    except BaseException as error:
        append_receipt(evidence, {"status": "failed", "type": type(error).__name__, "message": str(error)})
        raise
    finally:
        if server is not None:
            try:
                server.shutdown()
            finally:
                server.server_close()
        if thread is not None:
            thread.join(timeout=3)
            if thread.is_alive():
                append_receipt(evidence, {"status": "failed", "stage": "model-server-join"})
                raise RuntimeError("restore fixture model server did not terminate")
    append_receipt(evidence, {"status": "passed", "candidate": revision})
    print(json.dumps(report, indent=2, allow_nan=False))


def main() -> int:
    if not __debug__:
        raise RuntimeError("relocated executable restore requires Python assertions")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--progress-timeout", type=int, default=600)
    parser.add_argument("--output-dir", type=Path,
                        help="Existing empty private directory for source, binaries, sealed and restored artifacts")
    parser.add_argument("--execute-archive", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.progress_timeout <= 0:
        parser.error("progress timeout must be positive")
    output = None if args.output_dir is None else args.output_dir.absolute()
    if output is not None and (not output.is_dir() or any(output.iterdir()) or
                               any(path.is_symlink() for path in (output, *output.parents))):
        parser.error("output directory must be an existing empty non-symlink directory")
    if args.execute_archive:
        if output is None or fixture.REPO.parent != output.parent:
            parser.error("archive execution requires its own empty sibling fixture directory")
        execute_archive(output, args.candidate, args.sanitize, args.progress_timeout)
        return 0
    with (tempfile.TemporaryDirectory(prefix="r2-detached-runtime-") if output is None
          else nullcontext(str(output))) as directory:
        base = Path(directory)
        candidate = base / "candidate"
        revision = archive(args.candidate, candidate)
        run = base / "run"
        run.mkdir()
        env = os.environ.copy()
        if args.sanitize:
            env.update(ASAN_OPTIONS="detect_leaks=1:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1")
        argv = [sys.executable, "-E", "-s", "-B", str(candidate / DRIVER),
                "--execute-archive", "--candidate", revision, "--output-dir", str(run),
                "--progress-timeout", str(args.progress_timeout)]
        if args.sanitize:
            argv.append("--sanitize")
        subprocess.run(argv, cwd=candidate, env=env, check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
