#!/usr/bin/env python3
"""G11: cross-revision original host comparison, on the same installed source.

The known historical baseline and candidate compile from exact archives
using the same candidate fixture compiler and scripted model. Baseline
supports original disabled/three-file placements; candidate additionally
supports one/four-file placements. No production installation is used.
The historical executable sees an independent restored candidate source:
this is a compatible rollback comparison, not a historical reinstall or
a claim about operating-system/model-cache temperature.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import sqlite3
import subprocess
import sys

import r2_offline_conversation_integration as fixture
from r2_cognitive_compatibility_common import BASELINE, archive, REPO
from r2_cognitive_cross_revision_plan import (
    cross_revision_plan, cross_revision_summary, evaluate_cross_revision, retained_cross_binary,
    cross_trial_directory,
)
from r2_cognitive_layout_fixture import layout_flags
from r2_cognitive_mixed_layout import prepare_template, verify_template
from r2_cognitive_mixed_workload import trial
from r2_cognitive_workload_args import parse_workload_args
from r2_cognitive_workload_execution import failure, retain_report
from r2_cognitive_workload_receipts import (
    comparison_evidence, projection_completion, verify_retained_original_action,
)
from r2_cognitive_model_observation import verify_model_transcript
from r2_cognitive_cache_protocol import verify_retained_cache

DRIVER = Path("tests/r2_cognitive_cross_revision_workload.py")


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def private_directory(path):
    return (path.is_dir() and not any(path.iterdir()) and
            not any(p.is_symlink() for p in (path, *path.parents)))


def execute(output, revisions, args, sources):
    if not __debug__:
        raise RuntimeError("cross-revision acceptance requires assertions")
    expected = vars(args).copy()
    plan = [dict(entry, status="not_started")
            for entry in cross_revision_plan(args.repeat, args.drain_observer,
                                             getattr(args, "cache_protocol", "uncontrolled"))]
    report = {"scope": __doc__, "revisions": revisions, "configuration": expected,
              "host": {"system": platform.system(), "release": platform.release(),
                       "machine": platform.machine(), "cpu_count": os.cpu_count(),
                       "python": platform.python_version(), "sqlite": sqlite3.sqlite_version},
              "compiler_fixture_sha256": digest(Path(fixture.__file__)),
              "common_template": None, "status": "running", "planned": plan,
              "results": [], "failures": [], "acceptance_errors": ["execution in progress"]}
    retain_report(output, report)
    server = thread = None
    previous = {key: os.environ.get(key) for key in ("R2_TEST_COGNITIVE", "R2_TEST_SANITIZERS")}
    try:
        # Measurement builds are uninstrumented by sanitizers; profiling
        # uses the separate explicit workload option on both revisions.
        os.environ["R2_TEST_SANITIZERS"] = "0"
        server, thread = fixture.serve()
        url = f"http://127.0.0.1:{server.server_port}"
        common = prepare_template(output, url, args)
        report["common_template"] = common["receipt"]
        retain_report(output, report)
        for entry in plan:
            source, layout, observer = (entry[k] for k in ("source", "physical_layout", "observer"))
            enabled = entry["enabled"]
            root = cross_trial_directory(output, entry)
            cache_state = entry.get("cache_state")
            stage = "compile"
            entry.update(status="started", stage=stage)
            retain_report(output, report)
            try:
                verify_template(common)
                root.mkdir(parents=True)
                os.environ["R2_TEST_COGNITIVE"] = str(int(enabled))
                instrumentation = ({"sqlite_contention": True} if source != "baseline" and
                                   getattr(args, "sqlite_profile", False) else {})
                binary = fixture.compile_core(root, source_root=sources[source],
                                              accelerate_reflection=False, **layout_flags(layout), **instrumentation)
                entry["binary_sha256"] = digest(binary)
                stage = "trial"
                entry["stage"] = stage
                retain_report(output, report)
                result = trial(root, binary, url, enabled, args, observer,
                               layout=layout, template=common, legacy_telemetry=source == "baseline",
                               cache_state=cache_state)
                if cache_state is not None:
                    stage = "query-plans"
                    entry["stage"] = stage
                    retain_report(output, report)
                    from r2_cognitive_query_plan_workload import observe_query_plans
                    result["query_plans"] = observe_query_plans(root / "workspace", layout, sources[source],
                                                                result["query_native_event"])
                stage = "result-validation"
                if result["binary_sha256"] != entry["binary_sha256"] or digest(binary) != entry["binary_sha256"]:
                    raise ValueError("executed binary identity changed")
                verify_model_transcript(root, result["model_observation"], fixture.CONVERSATION_OPENING,
                                        strict=source != "baseline", enabled=enabled,
                                        foreground_requests=result["foreground_requests"])
                result = {**result, "trial": entry["trial"], "source": source,
                          "source_revision": revisions[source]}
                json.dumps(result, allow_nan=False)
                entry.update(status="completed", stage="completed", result_index=len(report["results"]))
                report["results"].append(result)
            except Exception as error:
                entry.update(status="failed", stage=stage, failure=failure(stage, error))
                report["failures"].append({"trial": entry["trial"], "source": source,
                                           "physical_layout": layout, "observer": observer,
                                           **({"cache_state": cache_state} if cache_state is not None else {}),
                                           **entry["failure"]})
            finally:
                # A failed private trial does not prevent independent
                # trials. A changed common source does, without exception.
                retain_report(output, report)
                verify_template(common)
    except BaseException as error:
        report["failures"].append(failure("matrix-infrastructure", error))
        report["status"] = "failed"
        retain_report(output, report)
        raise
    finally:
        for key, value in previous.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value
        if server is not None:
            for stage, close in (("model-server-shutdown", server.shutdown),
                                 ("model-server-close", server.server_close)):
                try:
                    close()
                except Exception as error:
                    report["failures"].append(failure(stage, error))
        if thread is not None:
            try:
                thread.join(timeout=3)
                if thread.is_alive():
                    raise RuntimeError("model fixture thread did not terminate")
            except Exception as error:
                report["failures"].append(failure("model-server-join", error))
        retain_report(output, report)
    try:
        results = report["results"]
        report["comparison"] = comparison_evidence(results) if results else None
        report["closed_projection"] = projection_completion(results)
        report["summary"] = cross_revision_summary(results, plan)
        errors = evaluate_cross_revision(report, expected, revisions)
        report.update(status="failed" if errors else "passed", acceptance_errors=errors)
    except Exception as error:
        report["status"] = "failed"
        report["failures"].append(failure("comparison", error))
        report["acceptance_errors"] = ["cross-revision evidence invalid"]
        raise
    finally:
        retain_report(output, report)
    return 2 if report["acceptance_errors"] else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--cache-protocol", choices=("uncontrolled", "cold", "warm", "paired"),
                        default="uncontrolled",
                        help="Establish and measure per-file database page residency before each original host start; paired doubles the matched trial matrix.")
    parser.add_argument("--execute-archive", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("workload_args", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    forwarded = args.workload_args[1:] if args.workload_args[:1] == ["--"] else args.workload_args
    workload = parse_workload_args(forwarded)
    if args.cache_protocol != "uncontrolled":
        workload.cache_protocol = args.cache_protocol
    output = args.output_dir.absolute()
    if (not __debug__ or not private_directory(output) or not workload.layout_matrix or
            workload.output_dir is not None):
        parser.error("assertions, empty private output and --layout-matrix required; do not forward --output-dir")
    if args.execute_archive:
        baseline = output.parent / "baseline"
        if (REPO != output.parent / "candidate" or not baseline.is_dir() or
                any(p.is_symlink() for p in (baseline, *baseline.parents)) or
                len(args.candidate) != 40 or any(c not in "0123456789abcdef" for c in args.candidate) or
                args.candidate == BASELINE):
            parser.error("archive execution requires exact sibling baseline and candidate source directories")
        return execute(output, {"baseline": BASELINE, "candidate": args.candidate}, workload,
                       {"baseline": baseline, "candidate": REPO})
    baseline, candidate = output / "baseline", output / "candidate"
    old = archive(BASELINE, baseline)
    new = archive(args.candidate, candidate)
    if old != BASELINE or old == new:
        parser.error("distinct exact historical baseline and candidate required")
    run = output / "run"
    run.mkdir()
    argv = [sys.executable, "-E", "-s", "-B", str(candidate / DRIVER),
            "--execute-archive", "--candidate", new, "--output-dir", str(run),
            "--cache-protocol", args.cache_protocol, "--", *forwarded]
    env = os.environ.copy()
    env.pop("PYTHONOPTIMIZE", None)
    child = subprocess.run(argv, cwd=candidate, env=env)
    evidence = run / "workload-progress.json"
    if child.returncode != 0:
        return child.returncode if child.returncode > 0 else 128 - child.returncode
    report = json.loads(evidence.read_text(encoding="utf-8"))
    errors = evaluate_cross_revision(report, vars(workload), {"baseline": old, "candidate": new})
    if report.get("status") != "passed" or report.get("acceptance_errors") != [] or errors:
        raise ValueError("archived cross-revision acceptance incomplete: " + repr(errors))
    action_sha256 = report["common_template"].get("original_action_sha256")
    verify_retained_original_action(run / "common-source", action_sha256)
    for entry in report["planned"]:
        retained_cross_binary(run, entry)
        trial_root = cross_trial_directory(run, entry)
        trial_result = report["results"][entry["result_index"]]
        verify_retained_original_action(trial_root, trial_result.get("original_action_sha256", action_sha256))
        verify_retained_cache(trial_root, trial_result)
        verify_model_transcript(trial_root, trial_result["model_observation"],
                                fixture.CONVERSATION_OPENING, strict=entry["source"] != "baseline",
                                enabled=entry["enabled"],
                                foreground_requests=trial_result["foreground_requests"])
    print(json.dumps(report["summary"], indent=2, allow_nan=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
