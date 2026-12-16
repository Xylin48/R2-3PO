"""Run the committed V40 driver from an exact local Git revision.

Only the archived test driver runs. This does not deploy R2 or select a
physical layout. The existing driver compares disabled and three-file
fixtures; alternate-layout equivalence is still a separate gate.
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

DRIVER = Path("tests/r2_cognitive_mixed_workload.py")


def file_sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def acceptance_errors(result):
    """Check the archived driver's completion receipt, not its performance claims.

    A complete reported run remains scoped to the supplied configuration and
    the driver's own measurements. This is not alternate-layout acceptance.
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
    plan, results = execution.get("planned"), result.get("results")
    repeat, observer = config.get("repeat"), config.get("drain_observer")
    if type(repeat) is not int or repeat <= 0 or observer not in ("poll", "endpoints", "paired"):
        return errors + ["invalid planned workload configuration"]
    modes = {(False, "poll"), (True, "poll"), (True, "endpoints")} if observer == "paired" else {
        (False, "poll"), (True, observer)}
    if (type(plan) is not list or type(results) is not list or
            len(plan) != repeat * len(modes) or len(results) != len(plan)):
        return errors + ["planned and completed trial inventories differ"]
    seen = set()
    for position, (entry, trial) in enumerate(zip(plan, results)):
        if type(entry) is not dict or type(trial) is not dict:
            return errors + ["invalid trial receipt"]
        repetition, enabled, mode = entry.get("trial"), entry.get("enabled"), entry.get("observer")
        if (type(repetition) is not int or not 1 <= repetition <= repeat or type(enabled) is not bool or
                type(mode) is not str or (enabled, mode) not in modes):
            return errors + ["unexpected planned trial identity"]
        identity = (repetition, enabled, mode)
        if identity in seen:
            return errors + ["duplicate planned trial identity"]
        seen.add(identity)
        digest = trial.get("binary_sha256")
        if (entry.get("status") != "completed" or entry.get("stage") != "completed" or
                type(entry.get("result_index")) is not int or entry["result_index"] != position or
                type(trial.get("trial")) is not int or trial["trial"] != repetition or
                trial.get("enabled") is not enabled or
                trial.get("drain_observer") != (mode if enabled else "none") or
                trial.get("physical_layout") != ("three-file" if enabled else "disabled") or
                type(digest) is not str or len(digest) != 64 or any(c not in "0123456789abcdef" for c in digest)):
            return errors + ["completed trial does not match its planned identity or binary receipt"]
    return errors


def reject_json_constant(value):
    raise ValueError("non-finite JSON constant: " + value)


def run_revision(repository, revision, driver_args):
    repository = Path(repository).resolve(strict=True)
    commit = subprocess.check_output(
        ["git", "-C", str(repository), "rev-parse", "--verify", "--end-of-options",
         revision + "^{commit}"], text=True).strip()
    if len(commit) not in (40, 64) or any(c not in "0123456789abcdef" for c in commit):
        raise ValueError("invalid resolved Git commit")
    with tempfile.TemporaryDirectory(prefix="r2-pinned-workload-") as temporary:
        root = Path(temporary)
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
        child = subprocess.run([sys.executable, "-s", "-B", str(driver), *driver_args],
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
                  "host": {"system": platform.system(), "release": platform.release(),
                           "machine": platform.machine(), "cpu_count": os.cpu_count(),
                           "python": platform.python_version(), "sqlite": sqlite3.sqlite_version},
                  "driver_exit_code": child.returncode, "result": result,
                  "acceptance_errors": acceptance_errors(result),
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
