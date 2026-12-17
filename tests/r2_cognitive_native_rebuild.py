#!/usr/bin/env python3
"""G11 native-history regeneration cost, on fresh isolated bound owners.

Rebuild deterministic turn/episode receipts from common native history.
This is not recovery of model-created knowledge from deleted derived files.
No established witness is cleared. Compilation and seed creation stay outside
the regeneration interval. Checkpoint, restore and layout assembly are reported
separately. A sealed native-only input permits deterministic measurement
without a scripted foreground seed.
"""
from __future__ import annotations

import argparse
from contextlib import closing, nullcontext
import json
import os
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
import time

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import (
    archive, await_condition, build, native_owner_history, native_snapshot,
    preserve_history, ro, run_case, seed_legacy_diary,
)
from r2_cognitive_installed_native_seed import template_receipt
from r2_cognitive_layout_fixture import (
    LAYOUTS, activate_environment, install_layout, layout_flags, physical_paths,
    projection_quiet, projection_receipt,
)
from r2_cognitive_mixed_workload import append_corpus, stop_trial, validate_shutdown_log
from r2_cognitive_native_installation_receipt import (
    append_receipt, native_installation_receipt, preserve_native_installation,
)
from r2_cognitive_pending_compatibility import compile_fixture
from r2_cognitive_restore_layout import digest
from r2_cognitive_restore_runtime import audit, canonical_paths, sealed_source_digests
from r2_cognitive_workload_progress import progress

DRIVER = Path("tests/r2_cognitive_native_rebuild.py")


def exact_inventory(workspace, flags, generation, ids, *, empty=False):
    layout = "four-file" if flags["prepared_layout"] else "one-file" if flags["single_layout"] else "three-file"
    paths = physical_paths(layout)
    queue_path = workspace / paths["combined" if flags["single_layout"] else "queue"]
    index_path = workspace / paths["combined" if flags["single_layout"] else
                                   "episodic" if flags["prepared_layout"] else "index"]
    with closing(ro(queue_path)) as queue, closing(ro(index_path)) as index:
        jobs = queue.execute("SELECT native_id,revision,digest,episode,state FROM ci_job "
                             "WHERE generation=? AND owner=2 AND method=1", (generation,)).fetchall()
        receipts = index.execute("SELECT native_id,revision,digest,episode FROM ci_turn_receipt "
                                 "WHERE generation=? AND owner=2 AND method=1", (generation,)).fetchall()
        if empty:
            assert not jobs and not receipts
            assert index.execute("SELECT count(*) FROM ci_episode").fetchone() == (0,)
            return
        assert len(jobs) == len(receipts) == len(ids)
        assert all(row[-1] == 5 for row in jobs)
        assert {row[:-1] for row in jobs} == set(receipts)
        assert {row[0] for row in receipts} == ids
        assert len({row[3] for row in receipts}) == len(ids)
        assert index.execute("SELECT count(*) FROM ci_episode WHERE kind='conversation_turn'").fetchone() == (len(ids),)


def require_empty(workspace, ids, flags):
    state = progress(workspace, {"history": ids}, **flags)
    cohort = state["cohorts"]["history"]
    assert cohort["remaining"] == len(ids)
    assert cohort["historical_admitted"] == cohort["historical_published"] == 0
    assert cohort["historical_acknowledged"] == 0 and not state["job_states"]
    return state


def require_complete(state, ids):
    cohort = state["cohorts"]["history"]
    assert cohort["total"] == len(ids) and cohort["remaining"] == 0
    for key in ("admitted", "published", "acknowledged", "observed_current",
                "historical_admitted", "historical_published", "historical_acknowledged"):
        assert cohort[key] == len(ids), (key, cohort)
    assert cohort["historical_only"] == 0
    stages = state["event_stages"]
    assert set(stages) == ids
    assert all(s and s["admitted"] and s["published"] and s["acknowledged"]
               for s in stages.values())
    return stages


def seed(base, url, sanitize, timeout, count, native_template):
    base.mkdir()
    workspace = base / "workspace"
    seed_observation = {"mode": "scripted-foreground"}
    if native_template is None:
        binary = build(fixture.REPO, base, "native-only", False, sanitize)
        workspace.mkdir()
        seed_legacy_diary(workspace)
        run_case(binary, workspace, url, "Original native-only rebuild seed.",
                 False, False, base / "native.log", timeout)
    else:
        template = template_receipt(native_template)
        workspace.mkdir()
        started = time.monotonic_ns()
        restored = audit.restore_snapshot_set(native_template, workspace / "R2")
        assert restored["status"] == "restored" and not restored["activated"]
        assert template_receipt(workspace / "R2") == template_receipt(native_template) == template
        seed_observation = {"mode": "sealed-native-only", "template": template,
                            "restore_ns": time.monotonic_ns() - started}
    original_rows, _ = native_snapshot(workspace)
    historical = append_corpus(workspace, "historical", 0, count)
    # Duplicate text, distinct native identities must survive regeneration.
    duplicate = append_corpus(workspace, "historical", 0, 1)
    before_rows, _ = native_snapshot(workspace)
    assert len(historical) == count and len(duplicate) == 1 and not historical & duplicate
    assert set(before_rows) == set(original_rows) | historical | duplicate
    assert all(before_rows[key] == row for key, row in original_rows.items())
    native_installation_receipt(workspace)
    assert not (workspace / "R2" / ".r2-cognitive-set-v1").exists()
    paths = canonical_paths(workspace)
    assert all(not path.exists() for path in paths.values())
    initializer = base / "prepare-empty"
    compile_fixture(fixture.REPO / "tests/cognitive_native_rebuild_prepare.c",
                    fixture.REPO, initializer, sanitize, log=base / "prepare.build.log")
    subprocess.run([str(initializer), str(workspace / "R2"),
                    *(str(paths["Cognitive/" + role + ".db"]) for role in ("workspace", "queue", "index"))],
                   cwd=workspace, check=True, timeout=timeout)
    rows, generation = native_snapshot(workspace)
    assert rows == before_rows and generation
    ids = set(rows)
    require_empty(workspace, ids, layout_flags("three-file"))
    exact_inventory(workspace, layout_flags("three-file"), generation, ids, empty=True)
    sealed, detached = base / "sealed", base / "detached"
    checkpoint_started = time.monotonic_ns()
    audit.create_snapshot_set(workspace / "R2", sealed,
                              gameboy_root=workspace / "Devices/GameBoyAdvance",
                              cognitive_paths=paths)
    manifest = audit.verify_snapshot_manifest(sealed)
    assert manifest["status"] == "verified"
    checkpoint_ns = time.monotonic_ns() - checkpoint_started
    restore_started = time.monotonic_ns()
    restored = audit.restore_snapshot_set(sealed, detached)
    assert restored["status"] == "restored" and not restored["activated"]
    assert restored["cognitive_handoffs"]["status"] == "checked"
    assert audit.verify_snapshot_manifest(detached) == manifest
    seed_observation.update(checkpoint_ns=checkpoint_ns,
                            common_restore_ns=time.monotonic_ns() - restore_started)
    return workspace, rows, generation, sealed, detached, manifest, seed_observation


def trial(base, layout, detached, manifest, rows, generation, url, sanitize, timeout):
    base.mkdir()
    flags = layout_flags(layout)
    binary = build(fixture.REPO, base, "enabled", True, sanitize, **flags)
    workspace = base / "workspace"
    start = time.monotonic_ns()
    install_layout(detached, workspace, manifest, layout, base)
    assembly_ns = time.monotonic_ns() - start
    assert native_snapshot(workspace) == (rows, generation)
    installation = native_installation_receipt(workspace)
    owners = native_owner_history(workspace)
    ids = set(rows)
    initial = require_empty(workspace, ids, flags)
    exact_inventory(workspace, flags, generation, ids, empty=True)
    previous = os.environ.get("R2_TEST_COGNITIVE")
    try:
        os.environ["R2_TEST_COGNITIVE"] = "1"
        env = activate_environment(fixture.runtime_environment(
            workspace, url or "http://127.0.0.1:1", 8192), layout)
    finally:
        if previous is None:
            os.environ.pop("R2_TEST_COGNITIVE", None)
        else:
            os.environ["R2_TEST_COGNITIVE"] = previous
    # Deterministic native turn delivery only; model-created semantic
    # decisions are not reconstructible from native dialogue alone.
    env["R2_COGNITIVE_REASONING"] = "0"
    log = base / "rebuild.log"
    def observe():
        return progress(workspace, {"history": ids}, trace_cohorts=("history",), **flags)
    with log.open("x", encoding="utf-8") as output:
        started = time.monotonic_ns()
        process = subprocess.Popen([str(binary)], cwd=workspace, env=env,
                                   stdin=subprocess.PIPE, stdout=output,
                                   stderr=subprocess.STDOUT, text=True)
        try:
            await_condition(process, log, lambda: "R2-3PO ONLINE" in log.read_text(errors="replace"))
            online = time.monotonic_ns()
            def finished():
                state = observe()
                if state["cohorts"]["history"]["remaining"]:
                    return False
                return not flags["prepared_layout"] or projection_quiet(workspace)
            await_condition(process, log, finished, timeout, poll_interval=.5)
            complete = time.monotonic_ns()
            stop_trial(process)
            stopped = time.monotonic_ns()
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            if process.stdin and not process.stdin.closed:
                process.stdin.close()
    validate_shutdown_log(log.read_text(errors="replace"), True)
    final = observe()
    require_complete(final, ids)
    exact_inventory(workspace, flags, generation, ids)
    assert native_snapshot(workspace) == (rows, generation), "native conversation corpus changed"
    preserve_native_installation(installation, native_installation_receipt(workspace), "rebuild")
    preserve_history(owners, native_owner_history(workspace), "rebuild")
    projection = (projection_receipt(workspace, require_current=True, verify_current_rows=True)
                  if flags["prepared_layout"] else None)
    physical = {}
    for role, relative in physical_paths(layout).items():
        path = workspace / relative
        physical[role] = {suffix or "main": p.stat().st_size
                          for suffix in ("", "-wal", "-shm", "-journal")
                          if (p := Path(str(path) + suffix)).is_file()}
    return {"layout": layout, "binary_sha256": digest(binary), "assembly_ns": assembly_ns,
            "launch_to_online_ns": online-started, "launch_to_complete_ns": complete-started,
            "shutdown_ns": stopped-complete, "initial": initial, "final": final,
            "projection": projection, "stopped_physical_bytes": physical}


def exercise(base, revision, sanitize, timeout, repeat, count, url, native_template=None):
    source, rows, generation, sealed, detached, manifest, seed_observation = seed(
        base / "source", url, sanitize, timeout, count, native_template)
    original = sealed_source_digests(source)
    receipt = base / "rebuild-run.jsonl"
    append_receipt(receipt, {"status": "seed-verified", "candidate": revision,
                            "native_turn_count": len(rows), "generation": generation.hex(),
                            "source_manifest_sha256": manifest["manifest_sha256"],
                            "seed": seed_observation})
    trials, reference = [], None
    for repetition in range(repeat):
        order = LAYOUTS[repetition % len(LAYOUTS):] + LAYOUTS[:repetition % len(LAYOUTS)]
        for layout in order:
            name = f"trial-{repetition+1}-{layout}"
            append_receipt(receipt, {"status": "started", "trial": name})
            current = trial(base / name, layout, detached, manifest, rows, generation,
                            url, sanitize, timeout)
            stages = current["final"]["event_stages"]
            if reference is None:
                reference = stages
            else:
                assert stages == reference, "reconstructed native revisions/digests differ"
            assert audit.verify_snapshot_manifest(sealed) == audit.verify_snapshot_manifest(detached) == manifest
            assert sealed_source_digests(source) == original
            current["repetition"] = repetition + 1
            append_receipt(receipt, {"status": "passed", "trial": name, "receipt": current})
            trials.append(current)
    summary = {}
    for layout in LAYOUTS:
        times = [r["launch_to_complete_ns"] for r in trials if r["layout"] == layout]
        assert len(times) == repeat
        summary[layout] = {"samples_ns": times, "median_ns": statistics.median(times),
                           "min_ns": min(times), "max_ns": max(times)}
    if native_template is not None:
        assert template_receipt(native_template) == seed_observation["template"]
    return {"candidate": revision, "scope": "fresh bound native-history turn/episode regeneration; sampled completion; excludes model-created knowledge reconstruction",
            "seed": seed_observation,
            "repeat": repeat, "native_turn_count": len(rows), "generation": generation.hex(),
            "source_manifest_sha256": manifest["manifest_sha256"], "trials": trials, "summary": summary}


def execute(base, args):
    server = thread = None
    try:
        url = None
        if args.native_template is None:
            server, thread = fixture.serve()
            url = f"http://127.0.0.1:{server.server_port}"
        result = exercise(base, args.candidate, args.sanitize, args.progress_timeout,
                          args.repeat, args.history, url, args.native_template)
        with (base / "rebuild-result.json").open("x", encoding="utf-8") as stream:
            json.dump(result, stream, indent=2, allow_nan=False)
            stream.write("\n")
    except BaseException as error:
        append_receipt(base / "rebuild-run.jsonl", {"status": "failed", "type": type(error).__name__, "message": str(error)})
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
                raise RuntimeError("fixture model server did not terminate")


def main():
    if not __debug__:
        raise RuntimeError("rebuild measurements require assertions")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--progress-timeout", type=int, default=600)
    parser.add_argument("--repeat", type=int, default=3)
    parser.add_argument("--history", type=int, default=128)
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--native-template", type=Path,
                        help="Use an existing sealed native-only installation as the historical seed")
    parser.add_argument("--execute-archive", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.repeat < 2 or args.history < 1 or args.progress_timeout <= 0:
        parser.error("at least two repetitions and positive history/timeout required")
    output = None if args.output_dir is None else args.output_dir.absolute()
    if output is not None and (not output.is_dir() or any(output.iterdir()) or
                               any(p.is_symlink() for p in (output, *output.parents))):
        parser.error("output must be an empty non-symlink directory")
    if args.native_template is not None:
        args.native_template = args.native_template.absolute()
    if args.execute_archive:
        if output is None or fixture.REPO.parent != output.parent:
            parser.error("archive execution requires an empty sibling fixture directory")
        execute(output, args)
        return 0
    with (tempfile.TemporaryDirectory(prefix="r2-native-rebuild-") if output is None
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
                "--progress-timeout", str(args.progress_timeout), "--repeat", str(args.repeat),
                "--history", str(args.history)]
        if args.sanitize:
            argv.append("--sanitize")
        if args.native_template is not None:
            argv.extend(("--native-template", str(args.native_template)))
        subprocess.run(argv, cwd=candidate, env=env, check=True)
        result = json.loads((run / "rebuild-result.json").read_text(encoding="utf-8"))
        assert result["candidate"] == revision and result["repeat"] == args.repeat
        assert result["seed"]["mode"] == ("scripted-foreground" if args.native_template is None
                                           else "sealed-native-only")
        assert sorted((r["repetition"], r["layout"]) for r in result["trials"]) == sorted(
            (i, layout) for i in range(1, args.repeat+1) for layout in LAYOUTS)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
