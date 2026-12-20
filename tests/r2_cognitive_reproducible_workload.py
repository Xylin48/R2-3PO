"""Run the committed V40 driver from an exact local Git revision.

Only the archived test driver runs. This does not deploy R2 or select a
physical layout. Both the original two-mode workload and the opt-in
matched physical-layout matrix retain exact planned trial receipts.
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
import tarfile
import tempfile

from r2_cognitive_workload_receipts import projection_completion, verify_retained_original_action
from r2_cognitive_delivery_timeline import valid_delivery_timeline
from r2_cognitive_semantic_backlog import valid_report as valid_semantic_backlog
from r2_cognitive_reasoning_observation import valid_reasoning_observation
from r2_cognitive_model_observation import verify_model_transcript
from r2_cognitive_workload_scenarios import scenario_coverage
from r2_cognitive_workload_args import parse_workload_args

DRIVER = Path("tests/r2_cognitive_mixed_workload.py")


def file_sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def acceptance_errors(result, expected_configuration=None, *, artifact_root=None):
    """Check the archived driver's completion receipt, not its performance claims.

    A complete reported run remains scoped to the supplied configuration and
    the driver's own measurements, not real-model or deployment acceptance.
    """
    if type(result) is not dict:
        return ["driver did not emit a structured workload report"]
    errors = []
    if result.get("status") != "passed":
        errors.append("driver did not report a passing workload")
    execution = result.get("execution")
    config = result.get("configuration")
    comparison = result.get("comparison")
    if (type(comparison) is not dict or comparison.get("matched_corpus_and_foreground_controls") is not True or
            comparison.get("mismatches") != []):
        errors.append("matched corpus and foreground controls not established")
    if type(execution) is not dict or type(config) is not dict:
        return errors + ["missing workload configuration or execution receipt"]
    if (execution.get("all_planned_trials_completed") is not True or execution.get("failures") != [] or
            execution.get("incomplete_reasons") != []):
        errors.append("driver execution receipt is incomplete")
    if expected_configuration is not None:
        # Compare JSON types as well as values: True is not an integer
        # workload count. The caller's request, not the child's report,
        # defines the required repetition, placement and runtime controls.
        for key, expected in expected_configuration.items():
            actual = config.get(key)
            if key not in config or type(actual) is not type(expected) or actual != expected:
                errors.append("requested workload configuration differs: " + key)
    plan, results = execution.get("planned"), result.get("results")
    repeat, observer = config.get("repeat"), config.get("drain_observer")
    if type(repeat) is not int or repeat <= 0 or observer not in ("poll", "endpoints", "paired"):
        return errors + ["invalid planned workload configuration"]
    restart_foreground = config.get("restart_foreground", False)
    if type(restart_foreground) is not bool or (restart_foreground and
            (config.get("restart_before_drain") is not True or config.get("scenario_mix") is not True)):
        return errors + ["invalid post-restart foreground configuration"]
    matrix = config.get("layout_matrix", False)
    if type(matrix) is not bool:
        return errors + ["invalid layout matrix configuration"]
    def sha256(value):
        return type(value) is str and len(value) == 64 and all(c in "0123456789abcdef" for c in value)
    enabled_modes = ("poll", "endpoints") if observer == "paired" else (observer,)
    layouts = ("one-file", "three-file", "four-file") if matrix else ("three-file",)
    modes = {("disabled", "poll")} | {(layout, mode) for layout in layouts for mode in enabled_modes}
    template_digest = None
    seeded_digest = None
    if matrix:
        template = result.get("common_template")
        if type(template) is not dict or not sha256(template.get("manifest_sha256")):
            return errors + ["missing common initialized template receipt"]
        template_digest = template["manifest_sha256"]
        if artifact_root is not None:
            action_sha256 = template.get("original_action_sha256")
            try:
                verify_retained_original_action(Path(artifact_root) / "common-source", action_sha256)
            except (OSError, ValueError) as error:
                errors.append("retained common action verification failed: " + str(error))
        if type(comparison) is not dict or comparison.get("matched_initialized_seed") is not True:
            errors.append("matched initialized seed not established")
    if (type(plan) is not list or type(results) is not list or
            len(plan) != repeat * len(modes) or len(results) != len(plan)):
        return errors + ["planned and completed trial inventories differ"]
    seen = set()
    for position, (entry, trial) in enumerate(zip(plan, results)):
        if type(entry) is not dict or type(trial) is not dict:
            return errors + ["invalid trial receipt"]
        repetition, enabled, mode = entry.get("trial"), entry.get("enabled"), entry.get("observer")
        layout = entry.get("physical_layout") if matrix else ("three-file" if enabled else "disabled")
        if (type(repetition) is not int or not 1 <= repetition <= repeat or type(enabled) is not bool or
                type(mode) is not str or type(layout) is not str or (layout, mode) not in modes or
                enabled != (layout != "disabled")):
            return errors + ["unexpected planned trial identity"]
        identity = (repetition, layout, mode)
        if identity in seen:
            return errors + ["duplicate planned trial identity"]
        seen.add(identity)
        if (entry.get("status") != "completed" or entry.get("stage") != "completed" or
                type(entry.get("result_index")) is not int or entry["result_index"] != position or
                type(trial.get("trial")) is not int or trial["trial"] != repetition or
                trial.get("enabled") is not enabled or
                trial.get("drain_observer") != (mode if enabled else "none") or
                trial.get("physical_layout") != layout or not sha256(trial.get("binary_sha256"))):
            return errors + ["completed trial does not match its planned identity or binary receipt"]
        if restart_foreground:
            try:
                probe = trial["restart"]["foreground"]
                requests = trial["foreground_requests"]
                observations = probe["observations"]
                if (not scenario_coverage(requests, config["turns"], restart=True) or
                        len(observations) != 3 or
                        [o["marker"] for o in observations] != [r["marker"] for r in requests[-3:]] or
                        len({o["event"] for o in observations}) != 3 or
                        any(type(o["event"]) is not int or o["event"] <= 0 for o in observations) or
                        probe["latency"]["samples"] != 3 or probe["subsequent_latency"]["samples"] != 2):
                    errors.append("post-restart foreground evidence incomplete")
            except (KeyError, TypeError, ValueError):
                errors.append("invalid post-restart foreground evidence")
        if matrix:
            seed = trial.get("seeded_native_identity")
            if (trial.get("template_manifest_sha256") != template_digest or
                    not sha256(seed) or (seeded_digest is not None and seed != seeded_digest)):
                return errors + ["trial initialized source identity differs"]
            seeded_digest = seed
            if enabled and not valid_delivery_timeline(trial.get("delivery_timeline"),
                    trial.get("native_writer"), trial.get("live_drain")):
                errors.append("matched workload delivery timeline incomplete or inconsistent")
            if not valid_reasoning_observation(trial.get("model_observation"), strict=True, enabled=enabled):
                errors.append("matched workload reasoning offer evidence incomplete or inconsistent")
            if enabled and not valid_semantic_backlog(trial.get("semantic_backlog"), layout,
                    bool(config.get("restart_before_drain", False))):
                errors.append("matched workload semantic backlog evidence incomplete or inconsistent")
        # Pure report checks remain usable for historical analysis. An
        # actual revision-pinned matrix always supplies its artifact root.
        if artifact_root is not None and (matrix or trial.get("model_observation") is not None):
            name = (layout + "-" + mode if enabled else "disabled") if matrix else (
                ("enabled-" + mode) if enabled else "disabled")
            trial_root = Path(artifact_root) / str(repetition) / name
            if matrix:
                try:
                    trial_action_sha256 = trial.get("original_action_sha256")
                    if not sha256(trial_action_sha256) or trial_action_sha256 != action_sha256:
                        raise ValueError("trial original action receipt differs from the common receipt")
                    verify_retained_original_action(trial_root, trial_action_sha256)
                except (OSError, ValueError) as error:
                    errors.append("retained trial action verification failed: " + str(error))
            try:
                verify_model_transcript(trial_root,
                                        trial.get("model_observation"), strict=matrix, enabled=enabled)
            except ValueError as error:
                errors.append("retained model transcript verification failed: " + str(error))
        if not enabled and trial.get("semantic_backlog") is not None:
            errors.append("disabled workload reported semantic backlog evidence")
        if not enabled and trial.get("delivery_timeline") is not None:
            errors.append("disabled workload reported cognitive delivery evidence")
    if matrix:
        try:
            projection = projection_completion(results)
            if (type(comparison) is not dict or comparison.get("closed_projection") != projection or
                    not projection["all_four_file_cuts_current"]):
                errors.append("four-file projection completion not established")
        except (KeyError, TypeError, ValueError):
            errors.append("invalid four-file projection completion evidence")
    return errors


def reject_json_constant(value):
    raise ValueError("non-finite JSON constant: " + value)


def run_revision(repository, revision, driver_args):
    expected_configuration = vars(parse_workload_args(driver_args)).copy()
    # The archived child has a different cwd. Preserve the requested
    # evidence destination in the caller's filesystem, not the archive.
    effective_args = list(driver_args)
    if expected_configuration["output_dir"] is not None:
        effective_args.extend(("--output-dir", expected_configuration["output_dir"]))
    repository = Path(repository).resolve(strict=True)
    commit = subprocess.check_output(
        ["git", "-C", str(repository), "rev-parse", "--verify", "--end-of-options",
         revision + "^{commit}"], text=True).strip()
    if len(commit) not in (40, 64) or any(c not in "0123456789abcdef" for c in commit):
        raise ValueError("invalid resolved Git commit")
    with tempfile.TemporaryDirectory(prefix="r2-pinned-workload-") as temporary:
        root = Path(temporary)
        effective_configuration = expected_configuration.copy()
        artifact_root = expected_configuration["output_dir"]
        # With no requested output, keep the matrix's actual trial files
        # until the independent parent verifies them, then remove the
        # private temporary directory as before.
        if artifact_root is None and expected_configuration["layout_matrix"]:
            artifacts = root / "trial-evidence"
            artifacts.mkdir()
            artifact_root = str(artifacts)
            effective_args.extend(("--output-dir", artifact_root))
            effective_configuration["output_dir"] = artifact_root
        archive = root / "candidate.tar"
        checkout = root / "candidate"
        checkout.mkdir()
        subprocess.run(["git", "-C", str(repository), "archive", "--format=tar",
                        "-o", str(archive), commit], check=True)
        archive_sha256 = file_sha256(archive)
        with tarfile.open(archive) as bundle:
            bundle.extractall(checkout, filter="data")
        driver = checkout / DRIVER
        if not driver.is_file() or not driver.resolve().is_relative_to(checkout):
            raise ValueError("archived workload driver is missing or outside candidate")
        driver_sha256 = file_sha256(driver)
        env = os.environ.copy()
        for key in ("PYTHONPATH", "PYTHONHOME", "PYTHONSTARTUP", "PYTHONOPTIMIZE"):
            env.pop(key, None)
        child = subprocess.run([sys.executable, "-s", "-B", str(driver), *effective_args],
                               cwd=checkout, env=env, capture_output=True, text=True,
                               encoding="utf-8", errors="replace")
        try:
            result = json.loads(child.stdout, parse_constant=reject_json_constant)
        except (ValueError, TypeError):
            result = None
        if not isinstance(result, dict):
            result = None
        report = {"scope": "revision-pinned detached V40 driver; not layout selection",
                  "candidate": commit, "archive_sha256": archive_sha256,
                  "driver_sha256": driver_sha256, "driver_args": list(driver_args),
                  "effective_driver_args": effective_args,
                  "host": {"system": platform.system(), "release": platform.release(),
                           "machine": platform.machine(), "cpu_count": os.cpu_count(),
                           "python": platform.python_version(), "sqlite": sqlite3.sqlite_version},
                  "driver_exit_code": child.returncode, "result": result,
                  "requested_configuration": expected_configuration,
                  "effective_configuration": effective_configuration,
                  "transcript_artifact_retention_requested": expected_configuration["output_dir"] is not None,
                  "acceptance_errors": acceptance_errors(result, effective_configuration,
                                                         artifact_root=artifact_root),
                  "stderr": child.stderr}
        if result is None:
            report["unparsed_stdout"] = child.stdout
        status = child.returncode if child.returncode >= 0 else 128 - child.returncode
        # Do not accept a nominal zero exit without a complete matching receipt.
        return report, status or (2 if report["acceptance_errors"] else 0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repository", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("driver_args", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    forwarded = args.driver_args[1:] if args.driver_args[:1] == ["--"] else args.driver_args
    report, status = run_revision(args.repository, args.candidate, forwarded)
    print(json.dumps(report, indent=2, ensure_ascii=True))
    return status


if __name__ == "__main__":
    raise SystemExit(main())
