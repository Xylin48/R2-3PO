#!/usr/bin/env python3
"""Matched original-host G03/G04 acceptance, using only private archived fixtures.

A stopped real candidate installation seeds all three placements. The original
disabled core and the three enabled host routes execute identical foreground
requests; exact durable receipts, not the scripted response alone, decide
acceptance. This is neither production migration nor real-model evaluation.
"""
from __future__ import annotations

import argparse
from contextlib import closing, nullcontext
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility import (
    archive, build, durable_history, native_owner_case, native_owner_history,
    native_snapshot, owner_model_trace, preserve_history, ro, run_case,
    store_bytes, store_snapshot,
)
from r2_cognitive_native_installation_receipt import (
    append_receipt, native_installation_receipt, preserve_native_installation,
)
from r2_cognitive_native_conversation_receipt import (
    native_conversation_receipt, preserve_conversation_receipt,
)
from r2_cognitive_restore_runtime import (
    audit, canonical_paths, sealed_source_digests, source_case,
)
from r2_cognitive_restore_layout import digest, fixture_layout
from r2_cognitive_split_index_experiment import (
    assemble_index, enroll_index, load_manifest,
)
from r2_cognitive_projection_group_delivery_experiment import (
    group_head_tx, read_group_tx, source_cursor, target_cursor,
)
from r2_cognitive_workload_progress import progress
from r2_cognitive_single_file import from_snapshot as assemble_single

DRIVER = Path("tests/r2_cognitive_prepared_host_runtime.py")
DISABLED = "The original native record survives the disabled host."
FIRST = "The cedar cabinet contains the green compass."
FOLLOWUP = "What color was the compass in the cedar cabinet?"


def write_json(path, record):
    with path.open("x", encoding="utf-8") as stream:
        json.dump(record, stream, indent=2, allow_nan=False)
        stream.write("\n")


def derived_bytes(workspace):
    result = store_bytes(workspace)
    for folder in ("cognitive-prepared", "cognitive-single"):
        split = workspace / folder
        if split.is_dir():
            for path in sorted(split.iterdir()):
                if not path.is_file() or path.is_symlink():
                    raise ValueError("unexpected experimental fixture artifact")
                result[str(path.relative_to(workspace))] = digest(path)
    return result


def projection_receipt(workspace):
    split = workspace / "cognitive-prepared"
    delivery = load_manifest(split)
    with closing(ro(split / "episodic.db")) as source, closing(ro(split / "knowledge.db")) as target:
        source.execute("BEGIN")
        target.execute("BEGIN")
        for db in (source, target):
            assert db.execute("PRAGMA quick_check(1)").fetchall() == [("ok",)]
            assert not db.execute("PRAGMA foreign_key_check").fetchall()
        ack = source_cursor(source, delivery)
        applied = target_cursor(target, delivery, source)
        head = group_head_tx(source, delivery.binding)
        assert 0 <= ack[0] <= applied[0] <= head
        if ack != applied:
            group = read_group_tx(source, delivery.binding, ack[0])
            assert group is not None and (group.last, group.digest) == applied
        return {"acknowledged": ack[0], "applied": applied[0], "head": head,
                "ack_digest": ack[1].hex(), "applied_digest": applied[1].hex()}


def preserved_native(workspace, rows, generation, installation, conversations, owners, stage):
    current, gen = native_snapshot(workspace)
    assert gen == generation and all(current.get(key) == row for key, row in rows.items()), stage
    final_installation = native_installation_receipt(workspace)
    final_conversations = native_conversation_receipt(workspace)
    preserve_native_installation(installation, final_installation, stage)
    preserve_conversation_receipt(conversations, final_conversations, stage)
    preserve_history(owners, native_owner_history(workspace), stage)
    return current, final_installation, final_conversations


def matched_foreground(base, on, off, url, timeout, pending, original, prepared, single=False):
    workspace = base / "workspace"
    rows, generation, initial_installation, conversations, owners, stores, history = original
    relocated = native_installation_receipt(workspace)
    assert native_snapshot(workspace) == (rows, generation)
    assert native_conversation_receipt(workspace) == conversations
    assert native_owner_history(workspace) == owners
    assert relocated["initialized"]["sha256"] == initial_installation["initialized"]["sha256"]
    for name, owner in initial_installation["owners"].items():
        other = relocated["owners"][name]
        assert other["identity"] != owner["identity"]
        for field in ("required_table", "generation", "schema_sha256", "application_id", "user_version"):
            assert other[field] == owner[field], (name, field)
    assert store_snapshot(workspace, prepared_layout=prepared, single_layout=single) == stores
    assert durable_history(workspace, prepared_layout=prepared, single_layout=single) == history
    before = derived_bytes(workspace)
    run_case(off, workspace, url, DISABLED, True, False, base / "disabled.log", timeout)
    assert derived_bytes(workspace) == before, "disabled host altered derived stores"
    disabled, _, disabled_conversations = preserved_native(workspace, rows, generation, relocated, conversations, owners, "disabled")
    new = set(disabled) - set(rows)
    assert len(new) == 1 and disabled[next(iter(new))][-2:] == (DISABLED, fixture.REPLY)
    case = native_owner_case("matched-layout")
    request, filename, content, diary = case
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.requests.clear()
        fixture.LocalOllama.compatibility_writes = {request: (filename, content)}
        fixture.LocalOllama.compatibility_diary_entry = diary
    try:
        run_case(on, workspace, url, FIRST, True, True, base / "enabled.log", timeout, case,
                 prepared_layout=prepared, single_layout=single, pending_ids=pending | new)
        owner_model_trace(case)
        with fixture.LocalOllama.lock:
            write_json(base / "enabled-model-requests.json", list(fixture.LocalOllama.requests))
    finally:
        with fixture.LocalOllama.lock:
            fixture.LocalOllama.compatibility_writes = {}
            fixture.LocalOllama.compatibility_diary_entry = None
            fixture.LocalOllama.requests.clear()
    interim, _, interim_conversations = preserved_native(
        workspace, disabled, generation, relocated, disabled_conversations, owners, "enabled")
    preserve_history(history, durable_history(workspace, prepared_layout=prepared, single_layout=single), "enabled")
    # Restart the SAME placement and read the original native context.
    run_case(on, workspace, url, FOLLOWUP, True, True, base / "restart.log", timeout,
             prepared_layout=prepared, single_layout=single, pending_ids=pending | new)
    with fixture.LocalOllama.lock:
        requests = list(fixture.LocalOllama.requests)
    write_json(base / "restart-model-requests.json", requests)
    answers = [payload for payload in requests
               if payload.get("messages") and
               payload["messages"][0]["content"].startswith(fixture.CONVERSATION_POLICIES) and
               payload["messages"][-1] == {"role": "user", "content": FOLLOWUP}]
    assert len(answers) == 1, "restart foreground model input missing or duplicated"
    assert FIRST in json.dumps(answers[0]["messages"]), "original antecedent lost at restart"
    final, final_installation, final_conversations = preserved_native(
        workspace, interim, generation, relocated, interim_conversations, owners, "restart")
    assert store_snapshot(workspace, prepared_layout=prepared, single_layout=single) == stores
    preserve_history(history, durable_history(workspace, prepared_layout=prepared, single_layout=single), "restart")
    actual = [final[key][-2:] for key in sorted(set(final) - set(rows))]
    expected = [(text, fixture.REPLY) for text in (DISABLED, FIRST, request, FOLLOWUP)]
    assert actual == expected, actual
    assert (workspace / filename).read_bytes() == content.encode("utf-8")
    obs = progress(workspace, {"pending": pending | new}, trace_cohorts=("pending",),
                   prepared_layout=prepared, single_layout=single)
    assert not obs["cohorts"]["pending"]["remaining"]
    index = workspace / ("cognitive-single/roles.db" if single else "cognitive-prepared/episodic.db" if prepared else "cognitive-index.db")
    with closing(ro(index)) as db:
        distinct = db.execute(
            "SELECT r.native_id,e.id FROM ci_episode e JOIN ci_ref r ON r.id=e.anchor_ref "
            "WHERE r.generation=? AND r.owner=2 AND r.native_id IN (?,?) ORDER BY r.native_id",
            (generation, *sorted(pending))).fetchall()
    assert len(distinct) == 2 and {r[0] for r in distinct} == pending and len({r[1] for r in distinct}) == 2
    prepared_metrics = []
    if prepared or single:
        metric_label = "[R2 Single Scheduler]" if single else "[R2 Prepared Scheduler]"
        for name in ("enabled.log", "restart.log"):
            lines = [line for line in (base / name).read_text(errors="replace").splitlines()
                     if metric_label in line]
            assert len(lines) == 1, (name, lines)
            fields = {key: int(value) for key, value in re.findall(r"(\w+)=(\d+)", lines[0])}
            assert fields["units"] > 0
            prepared_metrics.append(fields)
        assert sum(m["foreground_reads"] for m in prepared_metrics) > 0, "experimental foreground route never visited"
    return {"native_installation": final_installation, "native_conversations": final_conversations,
            "ordered_new_turns": actual, "pending_receipts": obs, "distinct_duplicate_episodes": distinct,
            "disabled_preserved_derived_bytes": True, "prepared_metrics": prepared_metrics,
            "projection": projection_receipt(workspace) if prepared else None}


def exercise(base, candidate, url, sanitize, timeout):
    source_base = base / "source"
    source_base.mkdir()
    source_binary = build(candidate, source_base, "source-on", True, sanitize)
    pending = source_case(source_binary, source_base, url, timeout)
    workspace = source_base / "workspace"
    rows, generation = native_snapshot(workspace)
    original = (rows, generation, native_installation_receipt(workspace),
                native_conversation_receipt(workspace), native_owner_history(workspace),
                store_snapshot(workspace), durable_history(workspace))
    original_bytes = sealed_source_digests(workspace)
    sealed, detached = base / "sealed", base / "detached"
    audit.create_snapshot_set(workspace / "R2", sealed,
                              gameboy_root=workspace / "Devices/GameBoyAdvance",
                              cognitive_paths=canonical_paths(workspace))
    manifest = audit.verify_snapshot_manifest(sealed)
    assert manifest["status"] == "verified", manifest
    restored = audit.restore_snapshot_set(sealed, detached)
    assert restored["status"] == "restored" and not restored["activated"], restored
    assert restored["cognitive_handoffs"]["status"] == "checked", restored
    assert audit.verify_snapshot_manifest(detached) == manifest
    outputs, binaries = {}, {"source": digest(source_binary)}
    for name, prepared, single in (("three-role", False, False), ("four-role", True, False), ("one-file", False, True)):
        trial = base / name
        trial.mkdir()
        on = build(candidate, trial, "enabled", True, sanitize, prepared_layout=prepared, single_layout=single)
        off = build(candidate, trial, "disabled", False, sanitize)
        binaries[name] = {"enabled": digest(on), "disabled": digest(off)}
        target = trial / "workspace"
        fixture_layout(detached, target, manifest["present"])
        # The native action file is outside the database seal; copy it
        # explicitly from the stopped source, never regenerate its content.
        action = native_owner_case("detached-restore")[1]
        shutil.copyfile(workspace / action, target / action)
        assert digest(workspace / action) == digest(target / action)
        if prepared:
            split = target / "cognitive-prepared"
            legacy = target / "cognitive-index.db"
            roles = assemble_index(legacy, split)
            enroll_index(split, roles)
            retained = trial / "original-index-retained.db"
            assert digest(legacy) == digest(detached / "Cognitive/index.db")
            legacy.rename(retained)
            assert not legacy.exists()
            assert projection_receipt(target)["head"] == 0
        if single:
            merged = target / "cognitive-single"
            merged.mkdir()
            report = assemble_single(detached, merged / "roles.db")
            write_json(trial / "single-assembly.json", report)
            hashes = [report["source_manifest_sha256"], report["physical_catalog_sha256"],
                      *(report["source_schema_sha256"][role] for role in ("workspace", "queue", "index"))]
            pieces = [bytes.fromhex(value) for value in hashes + report["lineage"]]
            assert [len(piece) for piece in pieces] == [32]*5 + [16]*4
            with (merged / "expectation.bin").open("xb") as stream:
                stream.write(b"R2SINGL1" + b"".join(pieces))
            retained = trial / "original-roles-retained"
            retained.mkdir()
            for role in ("workspace", "queue", "index"):
                old = target / f"cognitive-{role}.db"
                assert digest(old) == digest(detached / f"Cognitive/{role}.db")
                old.rename(retained / old.name)
        outputs[name] = matched_foreground(trial, on, off, url, timeout, pending, original, prepared, single)
        write_json(trial / "acceptance.json", outputs[name])
        assert audit.verify_snapshot_manifest(sealed) == audit.verify_snapshot_manifest(detached) == manifest
        assert sealed_source_digests(workspace) == original_bytes
    assert outputs["three-role"]["ordered_new_turns"] == outputs["four-role"]["ordered_new_turns"] == outputs["one-file"]["ordered_new_turns"]
    # Event IDs of the common input remain exact; newly allocated event
    # IDs and wall-clock observations in independent processes need not match.
    assert [r[0] for r in outputs["three-role"]["distinct_duplicate_episodes"]] == [
        r[0] for r in outputs["four-role"]["distinct_duplicate_episodes"]] == [
        r[0] for r in outputs["one-file"]["distinct_duplicate_episodes"]]
    return {"manifest": manifest, "restore_receipt": restored, "binaries": binaries,
            "source_native_installation": original[2], "source_native_conversations": original[3],
            "matched": outputs, "source_and_seals_unchanged": True}


def execute_archive(base, revision, sanitize, timeout):
    evidence = base / "prepared-host-run.jsonl"
    append_receipt(evidence, {"status": "started", "candidate": revision, "sanitize": sanitize})
    server = thread = None
    try:
        server, thread = fixture.serve()
        result = exercise(base, fixture.REPO, f"http://127.0.0.1:{server.server_port}", sanitize, timeout)
        write_json(base / "prepared-host-result.json", {"candidate": revision, "sanitize": sanitize,
                   "scope": "matched scripted-model original host; three and prepared four roles", **result})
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
                raise RuntimeError("fixture model server did not terminate")
    append_receipt(evidence, {"status": "passed", "candidate": revision})


def main():
    if not __debug__:
        raise RuntimeError("prepared host acceptance requires Python assertions")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--progress-timeout", type=int, default=600)
    parser.add_argument("--output-dir", type=Path)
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
    with (tempfile.TemporaryDirectory(prefix="r2-prepared-host-") if output is None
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
