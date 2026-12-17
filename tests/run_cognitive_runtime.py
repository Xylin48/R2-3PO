#!/usr/bin/env python3
"""Run native cognitive fixtures directly, outside CI and outside R2's live stores."""
import argparse
from contextlib import nullcontext
import hashlib
import os
from pathlib import Path
import shlex
import signal
import subprocess
import sys
import tempfile

from r2_cognitive_runtime_plan import (
    fixture_plan, select_jobs, PREPARE, SEED, SINGLE, BOUNDED, CUMULATIVE, ARCHIVED_COMPONENTS, ARCHIVED_HOST_DRIVERS,
)

ROOT = Path(__file__).resolve().parents[1]


def blob(path):
    data = path.read_bytes()
    return hashlib.sha1(b"blob " + str(len(data)).encode("ascii") + b"\0" + data).hexdigest()


# Preserve the fixture-specific real syscall failure injections.
FAULT_WRAPS = {
    "cognitive_native_set_fault_runtime": ("openat", "read", "write", "fsync", "linkat", "unlinkat"),
    "native_provision_fault_runtime": ("openat", "fsync", "unlinkat"),
}


def checked(argv, cwd, env, timeout):
    """Timeout a detached driver and its children, not only its Python parent."""
    with subprocess.Popen(argv, cwd=cwd, env=env, start_new_session=True) as process:
        try:
            code = process.wait(timeout=timeout)
        except BaseException:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            process.wait()
            raise
        if code:
            raise subprocess.CalledProcessError(code, argv)


def run_job(job, binaries, isolated, env, timeout, root=ROOT):
    if job.mode == "single-file":
        driver = root / "tests" / "r2_cognitive_single_file_runtime.py"
        print(f"DRIVER {driver.relative_to(root)} {blob(driver)}", flush=True)
        argv = [sys.executable, "-B", driver, "--prepare", binaries[PREPARE],
                "--probe", binaries[SINGLE], "--seed-builder", binaries[SEED],
                "--output-dir", isolated, "--timeout", str(timeout)]
        if BOUNDED in job.sources and CUMULATIVE in job.sources:
            argv.extend(("--bounded-seed", binaries[BOUNDED], "--cumulative-seed", binaries[CUMULATIVE]))
        elif BOUNDED in job.sources or CUMULATIVE in job.sources:
            raise ValueError("single-file knowledge seed dependencies must be paired")
    elif job.mode == "classification":
        seed = isolated / "seed"
        seed.mkdir()
        checked([binaries[SEED], "--seed-compatibility", seed, "1"], isolated, env, timeout)
        argv = [sys.executable, "-B", root / "tests" / job.driver, binaries[job.name]]
        for role, filename in (("index", "index"), ("queue", "queue"),
                               ("workspace", "work"), ("native", "native.db")):
            argv.extend(("--prepared-" + role, seed / filename))
    elif job.mode == "python":
        argv = [sys.executable, "-B", root / "tests" / job.driver,
                *(binaries[arg[1:]] if arg.startswith("@") else arg for arg in job.arguments)]
    elif job.mode == "database-pair":
        argv = [binaries[job.name], isolated / "delete.db", isolated / "wal.db"]
    elif job.mode in ("direct", "mixed"):
        argv = [binaries[job.name]]
    else:
        raise ValueError(f"unknown fixture execution mode: {job.mode}")
    checked(argv, isolated, env, timeout)
    if job.mode == "mixed":
        # Both ordinary and coordinator-backed mixed workloads are intended.
        coordinated = isolated / "coordinator"
        coordinated.mkdir()
        checked([binaries[job.name], "--coordinator"], coordinated, env, timeout)


def execute(jobs, root, output, compiler, flags, env, timeout, driver_timeout, compile_only=False):
    # These fixtures use assertions as their acceptance contract.
    # Neither inherited Python optimization nor a CC -DNDEBUG option
    # may turn a failing test into a nominal successful process exit.
    env = dict(env)
    for key in ("PYTHONOPTIMIZE", "PYTHONPATH", "PYTHONHOME", "PYTHONSTARTUP"):
        env.pop(key, None)
    flags = [*flags, "-UNDEBUG"]
    binaries = {}
    failed_builds = []
    failed_jobs = []
    blocked = []
    sources = sorted({source for job in jobs for source in job.sources})
    for source in sources:
        fixture = root / "tests" / f"{source}.c"
        binary = output / "bin" / source
        binary.parent.mkdir(exist_ok=True)
        print(f"BUILD {fixture.relative_to(root)} {blob(fixture)}", flush=True)
        wraps = ["-Wl,--wrap=" + symbol for symbol in FAULT_WRAPS.get(source, ())]
        try:
            checked(compiler + flags + [str(fixture), "-o", str(binary),
                    "-lsqlite3", "-lcrypto", "-ljson-c", *wraps], output, env, timeout)
        except (OSError, ValueError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as error:
            failed_builds.append(source)
            print(f"BUILD FAIL {source}: {error}", flush=True)
        else:
            binaries[source] = binary
            print(f"BUILD PASS {source}", flush=True)
    print(f"Compiled {len(binaries)}/{len(sources)} native fixture binaries", flush=True)
    if compile_only:
        print("Compile-only: no fixture execution or semantic pass claimed", flush=True)
        return int(bool(failed_builds))
    for job in jobs:
        unavailable = [source for source in job.sources if source not in binaries]
        if unavailable:
            blocked.append(job.name)
            print(f"BLOCKED {job.name}: {', '.join(unavailable)}", flush=True)
            continue
        isolated = output / job.name
        isolated.mkdir()
        if job.driver:
            driver = root / "tests" / job.driver
            print(f"DRIVER {driver.relative_to(root)} {blob(driver)}", flush=True)
        print(f"TEST {job.name} ({job.mode})", flush=True)
        try:
            run_job(job, binaries, isolated, env, driver_timeout, root)
        except (OSError, ValueError, AssertionError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as error:
            failed_jobs.append(job.name)
            print(f"FAIL {job.name}: {error}", flush=True)
        else:
            print(f"PASS {job.name}", flush=True)
    print(f"Passed {len(jobs)-len(failed_jobs)-len(blocked)}/{len(jobs)} execution jobs; "
          f"{len(failed_jobs)} failed, {len(blocked)} blocked", flush=True)
    return int(bool(failed_builds or failed_jobs or blocked))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true", help="Enable address and undefined behavior sanitizers")
    parser.add_argument("--timeout", type=int, default=120, help="Seconds per compilation")
    parser.add_argument("--driver-timeout", type=int, default=900, help="Seconds per detached driver or direct fixture")
    parser.add_argument("--only", action="append", default=[], metavar="JOB", help="Select exact job names; repeat as needed")
    parser.add_argument("--list", action="store_true", help="Print execution plan without compiling or running")
    parser.add_argument("--compile-only", action="store_true", help="Compile selected dependencies without executing fixtures")
    parser.add_argument("--output-dir", type=Path,
                        help="Existing empty private directory; retain binaries and all fixture artifacts, including failures")
    args = parser.parse_args()
    if min(args.timeout, args.driver_timeout) <= 0:
        parser.error("timeouts must be positive")
    output = args.output_dir.absolute() if args.output_dir is not None else None
    if output is not None and (not output.is_dir() or
                               any(path.is_symlink() for path in (output, *output.parents)) or
                               any(output.iterdir())):
        parser.error("output directory must be an existing empty non-symlink directory")
    try:
        jobs = select_jobs(fixture_plan(ROOT), args.only)
    except ValueError as error:
        parser.error(str(error))
    if args.list:
        for job in jobs:
            print(f"{job.name}: {job.mode}; {' '.join(job.sources)}"
                  + (f"; {job.driver} {' '.join(job.arguments)}" if job.driver else ""))
        print(f"{len(jobs)} detached execution jobs")
        if not args.only:
            for name, driver in sorted(ARCHIVED_COMPONENTS.items()):
                print(f"ARCHIVE ONLY {name}: {driver}")
            for driver in sorted(ARCHIVED_HOST_DRIVERS):
                print(f"ARCHIVE ONLY host: {driver}")
        return 0
    compiler = shlex.split(os.environ.get("CC", "cc"))
    if not compiler:
        parser.error("CC must contain a compiler command")
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-I", str(ROOT)]
    env = os.environ.copy()
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
        env["ASAN_OPTIONS"] = "detect_leaks=1:halt_on_error=1"
        env["UBSAN_OPTIONS"] = "halt_on_error=1"
    for header in sorted(ROOT.glob("r2_ci_*.h")) + sorted(ROOT.glob("r2_evidence*.h")) + [
            ROOT / "r2_input.h", ROOT / "r2_native_provision.h", ROOT / "r2_sqlite_profile.h"]:
        print(f"INPUT {header.relative_to(ROOT)} {blob(header)}", flush=True)
    print(f"Selected {len(jobs)} detached execution jobs", flush=True)
    if not args.only:
        print("Separate revision-pinned acceptance drivers are not included in this result: "
              + ", ".join(sorted(set(ARCHIVED_COMPONENTS.values()) | ARCHIVED_HOST_DRIVERS)), flush=True)
    if output is not None:
        print(f"Retaining detached execution artifacts in {output}", flush=True)
    with (tempfile.TemporaryDirectory(prefix="r2-cognitive-runtime-") if output is None
          else nullcontext(str(output))) as directory:
        return execute(jobs, ROOT, Path(directory), compiler, flags, env,
                       args.timeout, args.driver_timeout, args.compile_only)


if __name__ == "__main__":
    raise SystemExit(main())
