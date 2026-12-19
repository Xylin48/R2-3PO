#!/usr/bin/env python3
"""G07: exact executable-created five-owner fixture, original C pending restore.

The compile-disabled core is built for a new private directory and speaks
only to the scripted loopback model. The original native state is sealed.
The original C semantic seed then appends evidence to an independent
memory clone, and the prepared four-role owner resumes it after restore.
This does not activate a storage layout or access an installed user store.
"""
import argparse
from contextlib import nullcontext
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from r2_cognitive_compatibility import (
    LEGACY_DIARY, archive, build, native_owner_history, native_snapshot,
    run_case, seed_legacy_diary, store_bytes, native_owner_case,
    owner_model_trace, owner_write_processed, owner_diary_processed,
)
from r2_cognitive_native_installation_receipt import native_installation_receipt, regular_identity, append_receipt
from r2_cognitive_pending_compatibility import compile_fixture
from r2_cognitive_native_conversation_receipt import native_conversation_receipt, require_complete_archive
from r2_cognitive_installed_native_seed import template_receipt, qualifying_native_receipt
from r2_cognitive_prepared_set_checkpoint import QUALIFYING_ACTION
from r2_cognitive_prepared_set_checkpoint_runtime import run as run_checkpoint
from r2_cognitive_single_file import audit
import r2_offline_conversation_integration as fixture

REPO = Path(__file__).resolve().parents[1]
DRIVER = Path("tests/r2_cognitive_full_native_checkpoint.py")
FIXTURES = (
    "cognitive_prepared_aux_binding_runtime",
    "cognitive_extended_semantic_runtime",
    "cognitive_prepared_extended_lane_runtime",
)


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def execute_archive(base, revision, sanitize):
    if not __debug__:
        raise RuntimeError("full native checkpoint requires Python assertions")
    run_evidence = base / "full-native-run.jsonl"
    append_receipt(run_evidence, {"status": "started", "revision": revision, "sanitize": sanitize})
    try:
        _execute_archive(base, revision, sanitize)
    except BaseException as error:
        append_receipt(run_evidence, {"status": "failed", "type": type(error).__name__,
                                      "message": str(error)})
        raise
    append_receipt(run_evidence, {"status": "passed", "cases": 32})


def _execute_archive(base, revision, sanitize):
    native_base = base / "native-core"
    native_base.mkdir()
    core = build(REPO, native_base, "native-off", False, sanitize)
    workspace = native_base / "workspace"
    workspace.mkdir()
    seed_legacy_diary(workspace)
    legacy = regular_identity(workspace / "R2/r2_memory.db", nonempty=True)
    owner_case = native_owner_case("full-native-checkpoint")
    request, filename, content, entry = owner_case
    with fixture.LocalOllama.lock:
        fixture.LocalOllama.requests.clear()
        fixture.LocalOllama.compatibility_writes = {request: (filename, content)}
        fixture.LocalOllama.compatibility_diary_entry = entry
    server, thread = fixture.serve()
    try:
        marker = "Original installed native checkpoint fixture turn."
        run_case(core, workspace, f"http://127.0.0.1:{server.server_port}",
                 marker, False, False, native_base / "native.log", 600,
                 owner_case=owner_case, owner_before_marker=True)
        action_model_trace = owner_model_trace(owner_case)
        assert owner_write_processed(workspace, owner_case)
        assert owner_diary_processed(workspace, owner_case)
    finally:
        with fixture.LocalOllama.lock:
            fixture.LocalOllama.compatibility_writes = {}
            fixture.LocalOllama.compatibility_diary_entry = None
        try:
            server.shutdown()
        finally:
            server.server_close()
            thread.join(timeout=3)
            if thread.is_alive():
                raise RuntimeError("native fixture model server did not terminate")
    installation = native_installation_receipt(workspace)
    assert installation["owners"]["r2_memory.db"]["identity"] == legacy
    owner_history = native_owner_history(workspace)
    assert LEGACY_DIARY in owner_history["native_diaries"]
    assert filename == QUALIFYING_ACTION
    action_path = workspace / filename
    action_identity = regular_identity(action_path, nonempty=True)
    action_sha256 = sha256(action_path)
    inputs = {"request": request, "response": fixture.REPLY, "content": content,
              "entry": entry, "original_path": str(action_path.resolve())}
    qualifying = qualifying_native_receipt(workspace / "R2/r2_memory.db", action_path, **inputs)
    qualification = {"inputs": inputs, "native": qualifying}
    sealed_action = base / filename
    audit._copy_marker(action_path, sealed_action)
    sealed_action_identity = regular_identity(sealed_action, nonempty=True)
    assert sealed_action_identity != action_identity
    rows, generation = native_snapshot(workspace)
    conversations = native_conversation_receipt(workspace)
    require_complete_archive(conversations, rows, "full-native/source")
    assert len([row for row in rows.values() if row[-2:] == (marker, fixture.REPLY)]) == 1
    assert not store_bytes(workspace)
    template = base / "native-sealed"
    audit.create_snapshot_set(workspace / "R2", template)
    seal = template_receipt(template)
    assert qualifying_native_receipt(template / "r2_memory.db", sealed_action, **inputs) == qualifying
    # This is the source installation created by the exact candidate core,
    # not a schema imitation; do not remove or edit any native source row.
    native_original = {name: sha256(workspace / "R2" / name) for name in installation["owners"]}
    binaries = {}
    for name in FIXTURES:
        binary = base / name
        compile_fixture(REPO / "tests" / f"{name}.c", REPO, binary, sanitize)
        binaries[name] = binary
    evidence = {
        "scope": "actual initialized native fixture; detached prepared four-role operation",
        "revision": revision, "sanitize": sanitize,
        "native_installation": installation, "original_native_turns": len(rows),
        "native_conversations": conversations,
        "original_memory_generation": generation.hex() if generation else None,
        "native_template": seal,
        "original_native_main_sha256": native_original,
        "original_native_action": {"filename": filename, "sha256": action_sha256,
                                   "source_identity": action_identity, "sealed_identity": sealed_action_identity},
        "qualifying_native_receipt": qualification,
        "action_model_trace": action_model_trace,
        "core_sha256": sha256(core),
        "fixture_binaries": {name: sha256(binary) for name, binary in binaries.items()},
        "status": "incomplete",
    }
    evidence_path = base / "full-native-checkpoint.json"
    def retain():
        evidence_path.write_text(json.dumps(evidence, sort_keys=True, indent=2) + "\n", encoding="utf-8")
    retain()
    try:
        case_output = base / "checkpoint-cases"
        case_output.mkdir()
        count = run_checkpoint(*(str(binaries[name]) for name in FIXTURES), native_template=template,
                               output_dir=case_output, native_action=sealed_action, qualification=qualification)
        assert count == 32
        assert template_receipt(template) == seal
        assert {name: sha256(workspace / "R2" / name) for name in installation["owners"]} == native_original
        current_installation = native_installation_receipt(workspace)
        assert current_installation["initialized"] == installation["initialized"]
        assert set(current_installation["owners"]) == set(installation["owners"])
        # Read-only SQLite access may create transient sidecars. Compare
        # durable owner identity/catalog and separately checked main bytes.
        for name, expected in installation["owners"].items():
            observed = current_installation["owners"][name]
            assert {k: v for k, v in observed.items() if not k.startswith("sidecars_")} == {
                k: v for k, v in expected.items() if not k.startswith("sidecars_")}, name
        assert native_snapshot(workspace) == (rows, generation)
        assert native_conversation_receipt(workspace) == conversations
        assert native_owner_history(workspace) == owner_history
        assert regular_identity(action_path, nonempty=True) == action_identity
        assert regular_identity(sealed_action, nonempty=True) == sealed_action_identity
        assert sha256(action_path) == sha256(sealed_action) == action_sha256
        assert qualifying_native_receipt(template / "r2_memory.db", sealed_action, **inputs) == qualifying
        assert qualifying_native_receipt(workspace / "R2/r2_memory.db", action_path, **inputs) == qualifying
        assert owner_write_processed(workspace, owner_case)
        assert owner_diary_processed(workspace, owner_case)
        evidence.update(status="passed", cases=count, original_native_action_preserved=True)
    except Exception as error:
        evidence.update(status="failed", failure={"type": type(error).__name__, "message": str(error)})
        raise
    finally:
        retain()
    print("PASS: full initialized five-owner detached checkpoint and continuation", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--output-dir", type=Path,
                        help="Existing empty directory to retain exact source, binaries, native seal and evidence")
    parser.add_argument("--execute-archive", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    if not __debug__:
        raise RuntimeError("full native checkpoint requires Python assertions")
    output = None if args.output_dir is None else args.output_dir.absolute()
    if args.execute_archive:
        if (output is None or not output.is_dir() or any(output.iterdir()) or
                any(path.is_symlink() for path in (output, *output.parents)) or
                REPO.parent != output.parent):
            parser.error("archive execution requires its own empty sibling fixture directory")
        execute_archive(output, args.candidate, args.sanitize)
        return 0
    if output is not None and (not output.is_dir() or any(output.iterdir()) or
                               any(path.is_symlink() for path in (output, *output.parents))):
        parser.error("output directory must be an existing empty non-symlink directory")
    with (tempfile.TemporaryDirectory(prefix="r2-full-native-checkpoint-") if output is None
          else nullcontext(str(output))) as tmp:
        base = Path(tmp)
        candidate = base / "candidate"
        revision = archive(args.candidate, candidate)
        run_root = base / "run"
        run_root.mkdir()
        env = os.environ.copy()
        if args.sanitize:
            env.update(ASAN_OPTIONS="detect_leaks=1:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1")
        argv = [sys.executable, "-E", "-s", "-B", str(candidate / DRIVER),
                "--execute-archive", "--candidate", revision, "--output-dir", str(run_root)]
        if args.sanitize:
            argv.append("--sanitize")
        subprocess.run(argv, cwd=candidate, env=env, check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
