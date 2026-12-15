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
            result = json.loads(child.stdout)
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
                  "stderr": child.stderr}
        if result is None:
            report["unparsed_stdout"] = child.stdout
        status = child.returncode if child.returncode >= 0 else 128 - child.returncode
        # Do not accept a nominal zero exit without its structured evidence.
        return report, status or (0 if result is not None else 2)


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
