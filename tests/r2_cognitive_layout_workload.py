#!/usr/bin/env python3
"""V40 detached physical-layout comparison of one original accepted operation.

No full R2 executable, model, live store or topology selection. Build the
actual C owners from one immutable candidate. Each measured child completes
the same independently cloned extended operation, with identical native
evidence and pre-existing transfer boundary. Assembly, seed generation and
independent verification are deliberately outside the measurement interval.
"""
import argparse
from contextlib import closing, nullcontext
import json
import os
from pathlib import Path
import platform
import sqlite3
import subprocess
import sys
import tempfile
import time

from r2_cognitive_compatibility_common import archive
from r2_cognitive_pending_compatibility import compile_fixture
from r2_cognitive_single_file import audit, from_snapshot, ROLES
from r2_cognitive_split_index_experiment import assemble_index, enroll_index, open_role, MANIFEST, EPISODIC
from r2_cognitive_topology_report import verified_topology_catalog
from r2_cognitive_topology_inventory import index_partition
from r2_cognitive_split_restore_experiment import verify_cut
from r2_cognitive_prepared_cut_verification import CURSORS
from r2_cognitive_layout_measurement import measured
from r2_cognitive_layout_cost import physical_copy_cost, summarize_costs
from r2_cognitive_table_image import logical_image
from r2_cognitive_layout_receipts import LAYOUTS, plan, sha256, summarize, validate_builds, validate_report
from r2_cognitive_layout_outcome import copy_native_input, native_input_receipt, original, outcome, verify_initial

REPO = Path(__file__).resolve().parents[1]
DRIVER = Path("tests/r2_cognitive_layout_workload.py")
SOURCES = {
    "seed": "cognitive_extended_semantic_runtime.c",
    "one": "cognitive_single_file_binding_runtime.c",
    "three": "r2_cognitive_pending_compatibility.c",
    "four": "cognitive_prepared_extended_lane_runtime.c",
}


def sealed_seed(seed, binary, boundary, timeout):
    seed.mkdir()
    subprocess.run([binary, "--seed-compatibility", str(seed), str(boundary)],
                   check=True, timeout=timeout)
    names = ("work", "queue", "index", "native.db")
    receipts = {name: native_input_receipt(seed / name, None) for name in names}
    snapshot = seed.parent / (seed.name + "-sealed")
    paths = {f"Cognitive/{role}.db": seed / ("work" if role == "workspace" else role)
             for role in ROLES}
    audit.create_snapshot_set(seed, snapshot, cognitive_paths=paths)
    seal = audit.verify_snapshot_manifest(snapshot)
    if seal["status"] != "verified" or not all(name in seal["present"] for name in paths):
        raise ValueError("original cognitive seed did not seal")
    operation = original(seed / "work")
    verify_seed(seed, receipts)
    return snapshot, seal, receipts, operation


def verify_seed(seed, receipts):
    """All four original stopped inputs retain their original inode and bytes."""
    for name, receipt in receipts.items():
        native_input_receipt(seed / name, receipt["journal"], receipt)


def prepare(root, seed, snapshot, layout, binaries, operation, boundary, native_receipt):
    root.mkdir()
    native = root / ("native/native.db" if layout == "four" else "native.db")
    native.parent.mkdir(exist_ok=True)
    copied = copy_native_input(seed / "native.db", native, native_receipt)
    source = lambda role: snapshot / f"Cognitive/{role}.db"
    extra = None
    if layout == "one":
        work = index = root / "combined.db"
        binding = from_snapshot(snapshot, work)
        paths = {"combined": "combined.db"}
        argv = [binaries["one"], work, binding["source_manifest_sha256"],
                binding["physical_catalog_sha256"],
                *(binding["source_schema_sha256"][role] for role in ROLES),
                *binding["lineage"], "--measure-delivery", native]
    elif layout == "three":
        work, index = root / "work", root / "index"
        paths = {"workspace": "work", "queue": "queue", "index": "index"}
        for role, filename in paths.items():
            audit.snapshot_database(source(role), root / filename)
        argv = [binaries["three"], root, "measure"]
    elif layout == "four":
        # Split assembly owns atomic directory publication; workspace,
        # queue and native remain outside that directory.
        split = root / "split"
        delivery = enroll_index(split, assemble_index(source("index"), split))
        work, index = root / "workspace.db", split / "knowledge.db"
        audit.snapshot_database(source("workspace"), work)
        audit.snapshot_database(source("queue"), root / "queue.db")
        native_dir = native.parent
        (native_dir / ".r2-cognitive-set-v1").write_bytes(b"R2CISET1" + b"".join(delivery.identity()[:4]))
        paths = {"workspace": "workspace.db", "queue": "queue.db",
                 "episodic": "split/episodic.db", "knowledge": "split/knowledge.db"}
        with closing(sqlite3.connect(work)) as db:
            quota, = db.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta").fetchall()
        argv = [binaries["four"], split / MANIFEST, native_dir,
                *(root / paths[role] for role in ("workspace", "queue", "episodic", "knowledge")),
                native, "measure-resume" if boundary == 1 else "measure-normal",
                str(operation[0][1]), *map(str, quota)]
        extra = split, delivery
    else:
        raise ValueError("unknown layout")
    return paths, argv, work, index, native, extra, copied


def journal_mode(path, journal):
    if journal not in ("DELETE", "WAL"):
        raise ValueError("unsupported matched journal mode")
    with closing(sqlite3.connect(path)) as db:
        if db.execute(f"PRAGMA journal_mode={journal}").fetchone() != (journal.lower(),):
            raise ValueError(f"requested journal mode not available: {path.name}")


def verify_final(root, paths, journal, work, index, operation, extra):
    for filename in paths.values():
        with closing(sqlite3.connect((root / filename).as_uri() + "?mode=ro", uri=True)) as db:
            if db.execute("PRAGMA journal_mode").fetchone() != (journal.lower(),):
                raise ValueError("actual layout journal mode changed")
            if db.execute("PRAGMA integrity_check").fetchall() != [("ok",)] or db.execute("PRAGMA foreign_key_check").fetchall():
                raise ValueError("completed layout integrity differs")
    if extra:
        split, delivery = extra
        with closing(open_role(split, "episodic")) as db:
            cut, = db.execute(f"SELECT after_id,digest FROM {CURSORS[0]}").fetchall()
        verify_cut(split, cut, delivery)
    return outcome(work, index, operation, combined="combined" in paths)


def execute(base, revision, args):
    if not __debug__:
        raise RuntimeError("layout workload requires Python assertions")
    boundaries, journals = args.boundary or (1, 3), args.journal or ("DELETE", "WAL")
    expected = plan(args.repeat, boundaries, journals)
    report = {
        "scope": "partial V40: matched extended-operation component only; no model accuracy or topology choice",
        "revision": revision, "host": {"system": platform.system(), "release": platform.release(),
            "machine": platform.machine(), "python_sqlite": sqlite3.sqlite_version,
            "cpu_count": os.cpu_count()},
        "repeat": args.repeat, "sanitize": args.sanitize,
        "boundaries": list(boundaries), "journals": list(journals),
        "trials": [dict(entry) for entry in expected],
        "seeds": {}, "binaries": {}, "status": "incomplete",
    }
    result_path = base / "layout-workload.json"

    def retain():
        result_path.write_text(json.dumps(report, indent=2, allow_nan=False) + "\n", encoding="utf-8")

    retain()
    try:
        binaries = {}
        for name, source in SOURCES.items():
            binary = base / (name + "-owner")
            compile_fixture(REPO / "tests" / source, REPO, binary, args.sanitize)
            binaries[name] = binary
            report["binaries"][name] = {"source_sha256": sha256(REPO / "tests" / source),
                                         "binary_sha256": sha256(binary)}
            retain()
        seeds = {}
        references = {}
        native_references = {}
        for entry in report["trials"]:
            boundary, journal, repetition, layout = (entry[key] for key in ("boundary", "journal", "trial", "layout"))
            entry["status"] = "started"
            retain()
            if boundary not in seeds:
                seed = base / f"seed-{boundary}"
                snapshot, seal, receipts, operation = sealed_seed(seed, binaries["seed"], boundary, args.timeout)
                seeds[boundary] = seed, snapshot, seal, receipts, operation
                report["seeds"][str(boundary)] = {"seal": seal, "original_file_sha256": {
                    name: receipt["main"]["sha256"] for name, receipt in receipts.items()},
                    "original_file_receipts": receipts}
                # G02: inspect the actual original C-generated schema on
                # the sealed copy, outside every measured operation.
                schema = verified_topology_catalog(snapshot, compare_original=True)
                report["seeds"][str(boundary)]["schema_inventory"] = schema
                retain()
                if schema["snapshot_manifest_sha256"] != seal["manifest_sha256"] or (
                        schema["original_runtime_source_comparison"]["status"] != "matched"):
                    raise ValueError("original runtime schema inventory differs; inspect retained catalog")
                schema["proposed_index_partition"] = index_partition(schema["roles"]["index"],
                    set(schema["roles"]["index"]["tables"]) - EPISODIC)
                retain()
            seed, snapshot, seal, receipts, operation = seeds[boundary]
            verify_seed(seed, receipts)
            root = base / f"boundary-{boundary}-{journal.lower()}-{repetition}-{layout}"
            assembly_start = time.monotonic_ns()
            paths, argv, work, index, native, extra, copied = prepare(
                root, seed, snapshot, layout, binaries, operation, boundary, receipts["native.db"])
            assembly_ns = time.monotonic_ns() - assembly_start
            entry["native_clone"] = copied
            for filename in paths.values():
                journal_mode(root / filename, journal)
            journal_mode(native, journal)
            entry["initial_outcome"] = verify_initial(work, index, operation, boundary, combined=layout == "one")
            entry["native_before"] = native_input_receipt(native, journal)
            if entry["native_before"]["main"]["identity"] != copied["main"]["identity"]:
                raise ValueError("native clone was replaced before measurement")
            # Every trial in a boundary/journal group must read identical
            # native input bytes, even after switching its journal mode.
            native_key = boundary, journal
            native_main = entry["native_before"]["main"]
            native_value = (native_main["bytes"], native_main["sha256"])
            if native_references.setdefault(native_key, native_value) != native_value:
                raise ValueError("matched native input differs before measurement")
            entry["measurement"] = measured(argv, root, paths, timeout=args.timeout)
            retain()
            if entry["measurement"]["exit_code"] != 0:
                raise RuntimeError(f"original {layout}-file operation failed; see {root.name}/operation.stderr")
            entry["native_after"] = native_input_receipt(native, journal, entry["native_before"])
            observed = verify_final(root, paths, journal, work, index, operation, extra)
            if native_input_receipt(native, journal, entry["native_before"]) != entry["native_after"]:
                raise ValueError("native input changed during independent final verification")
            entry["outcome"] = observed
            # Separate from the measured delivery interval. All writers have
            # exited; preserve the actual final derived physical cut.
            entry["physical_cost"] = physical_copy_cost(
                root, paths, root / "physical-cost", audit.snapshot_database, logical_image,
                layout=layout, assembly_ns=assembly_ns, source_seal=seal["manifest_sha256"])
            if native_input_receipt(native, journal, entry["native_before"]) != entry["native_after"]:
                raise ValueError("native input changed during physical cost observation")
            retain()
            if boundary in references and observed["semantic"] != references[boundary]:
                raise ValueError("matched layout operation semantics differ")
            references.setdefault(boundary, observed["semantic"])
            verify_seed(seed, receipts)
            if audit.verify_snapshot_manifest(snapshot) != seal:
                raise ValueError("original cognitive seal changed")
            entry["status"] = "completed"
            retain()
            print(f"PASS {root.name}: matched original operation", flush=True)
        report["resource_summaries"] = summarize(report["trials"], expected)
        report["physical_cost_summaries"] = summarize_costs(report["trials"], report["seeds"], required=True)
        report["status"] = "passed"
        validate_report(report, revision, args.repeat, boundaries, journals, args.sanitize, require_physical_cost=True)
        validate_builds(report, REPO, base, SOURCES)
    except Exception as error:
        report["status"] = "failed"
        report["failure"] = {"type": type(error).__name__, "message": str(error)}
        for entry in report["trials"]:
            if entry["status"] == "started":
                entry["status"] = "failed"
        raise
    finally:
        retain()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--output-dir", type=Path, required=True,
                        help="Existing empty directory; retain actual builds, logs, databases and report")
    parser.add_argument("--repeat", type=int, default=3)
    parser.add_argument("--boundary", action="append", type=int, choices=(1, 3))
    parser.add_argument("--journal", action="append", choices=("DELETE", "WAL"))
    parser.add_argument("--timeout", type=int, default=900)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--execute-archive", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    base = args.output_dir.absolute()
    if (not __debug__ or args.repeat <= 0 or args.timeout <= 0 or not base.is_dir() or
            any(base.iterdir()) or any(path.is_symlink() for path in (base, *base.parents)) or
            any(values and len(values) != len(set(values)) for values in (args.boundary, args.journal))):
        parser.error("assertions, positive repeat/timeout, distinct selections and empty regular output required")
    if args.execute_archive:
        if REPO.parent != base.parent:
            parser.error("archived fixture execution requires a private sibling output directory")
        execute(base, args.candidate, args)
        return 0
    candidate = base / "candidate"
    revision = archive(args.candidate, candidate)
    run = base / "run"
    run.mkdir()
    argv = [sys.executable, "-E", "-s", "-B", str(candidate / DRIVER), "--execute-archive",
            "--candidate", revision, "--output-dir", str(run), "--repeat", str(args.repeat),
            "--timeout", str(args.timeout)]
    for option, selections in (("--boundary", args.boundary), ("--journal", args.journal)):
        for value in selections or ():
            argv.extend((option, str(value)))
    if args.sanitize:
        argv.append("--sanitize")
    env = os.environ.copy()
    if args.sanitize:
        env.update(ASAN_OPTIONS="detect_leaks=1:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1")
    subprocess.run(argv, cwd=candidate, env=env, check=True)
    # The requested matrix is owned by this caller, not the archived child's
    # reported inventory. A nominal exit without matching evidence is failure.
    report = json.loads((run / "layout-workload.json").read_text(encoding="utf-8"))
    validate_report(report, revision, args.repeat, args.boundary or (1, 3),
                    args.journal or ("DELETE", "WAL"), args.sanitize, require_physical_cost=True)
    validate_builds(report, candidate, run, SOURCES)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
