#!/usr/bin/env python3
"""Run native cognitive fixtures directly, outside CI and outside R2's live stores."""
import argparse
import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

from r2_cognitive_single_file_runtime import run_extended_delivery, run_prepared

ROOT = Path(__file__).resolve().parents[1]


def blob(path):
    data = path.read_bytes()
    return hashlib.sha1(b"blob " + str(len(data)).encode("ascii") + b"\0" + data).hexdigest()


# These two fixtures exercise real syscall failure boundaries via GNU
# ld wrapping. Other fixtures must retain ordinary libc behavior.
FAULT_WRAPS = {
    "cognitive_native_set_fault_runtime": ("openat", "read", "write", "fsync", "linkat", "unlinkat"),
    "native_provision_fault_runtime": ("openat", "fsync", "unlinkat"),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true", help="Enable address and undefined behavior sanitizers")
    parser.add_argument("--timeout", type=int, default=120, help="Seconds per compile or fixture")
    args = parser.parse_args()
    if args.timeout <= 0:
        parser.error("timeout must be positive")
    fixtures = sorted([*ROOT.glob("tests/cognitive_*runtime.c"),
                       *ROOT.glob("tests/native_provision*runtime.c")])
    if not fixtures:
        parser.error("No cognitive runtime fixtures found")
    compiler = shlex.split(os.environ.get("CC", "cc"))
    if not compiler:
        parser.error("CC must contain a compiler command")
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-I", str(ROOT)]
    env = os.environ.copy()
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
        env["ASAN_OPTIONS"] = "detect_leaks=1:halt_on_error=1"
        env["UBSAN_OPTIONS"] = "halt_on_error=1"
    failed = []
    print(f"Discovered {len(fixtures)} native cognitive fixtures", flush=True)
    for header in sorted(ROOT.glob("r2_ci_*.h")) + sorted(ROOT.glob("r2_evidence*.h")) + [ROOT / "r2_input.h", ROOT / "r2_native_provision.h", ROOT / "r2_sqlite_profile.h"]:
        print(f"INPUT {header.relative_to(ROOT)} {blob(header)}", flush=True)
    with tempfile.TemporaryDirectory(prefix="r2-cognitive-runtime-") as directory:
        root = Path(directory)
        for fixture in fixtures:
            name = fixture.stem
            isolated = root / name
            isolated.mkdir()
            binary = isolated / "fixture"
            print(f"TEST {fixture.relative_to(ROOT)} {blob(fixture)}", flush=True)
            wraps = ["-Wl,--wrap=" + symbol for symbol in FAULT_WRAPS.get(name, ())]
            try:
                subprocess.run(compiler + flags + [str(fixture), "-o", str(binary), "-lsqlite3", "-lcrypto", "-ljson-c", *wraps],
                               cwd=isolated, check=True, timeout=args.timeout, env=env)
                if name == "cognitive_single_file_binding_runtime":
                    prepare_source = ROOT / "tests/cognitive_single_file_prepare.c"
                    prepare = isolated / "prepare"
                    print(f"INPUT {prepare_source.relative_to(ROOT)} {blob(prepare_source)}", flush=True)
                    subprocess.run(compiler + flags + [str(prepare_source), "-o", str(prepare),
                                   "-lsqlite3", "-lcrypto", "-ljson-c"],
                                   cwd=isolated, check=True, timeout=args.timeout, env=env)
                    run_prepared(isolated, prepare, binary, env=env, timeout=args.timeout)
                    seed_source = ROOT / "tests/cognitive_extended_semantic_runtime.c"
                    seed = isolated / "seed"
                    subprocess.run(compiler + flags + [str(seed_source), "-o", str(seed),
                                   "-lsqlite3", "-lcrypto", "-ljson-c"],
                                   cwd=isolated, check=True, timeout=args.timeout, env=env)
                    run_extended_delivery(isolated, seed, binary, env=env, timeout=args.timeout)
                else:
                    subprocess.run([binary], cwd=isolated, check=True, timeout=args.timeout, env=env)
            except (OSError, ValueError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as error:
                failed.append(name)
                print(f"FAIL {name}: {error}", flush=True)
            else:
                print(f"PASS {name}", flush=True)
    print(f"Passed {len(fixtures) - len(failed)}/{len(fixtures)} native fixtures", flush=True)
    if failed:
        print("Failed: " + ", ".join(failed), flush=True)
    return int(bool(failed))


if __name__ == "__main__":
    raise SystemExit(main())
