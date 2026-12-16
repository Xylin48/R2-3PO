#!/usr/bin/env python3
"""Run the original native preflight on detached SQLite fixture shells.

Extract the actual shared functions from r2.c and compile against the
original provisioning header. No audio, model or complete core required.
This is original-owner component evidence, not a full native installation.
"""
import argparse
from contextlib import closing
import hashlib
import json
from pathlib import Path
import sqlite3
import subprocess

from r2_cognitive_migration_closure import (OWNERS, MODES, fault_plan, image,
    main_images, materialize, run_refusals, snapshot_mapping)

REPO = Path(__file__).resolve().parents[1]

PREFIX = '''#define _GNU_SOURCE
#include <sqlite3.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include "r2_native_provision.h"
#define R2_HOME "."
#define DB_PATH R2_HOME "/r2_memory.db"
static int core_storage_lock=-1;
'''
SUFFIX = '''int main(int argc,char **argv)
{
    if(argc!=2 || chdir(argv[1])) return 2;
    core_storage_lock=open(".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(core_storage_lock<0 || flock(core_storage_lock,LOCK_EX|LOCK_NB)) return 2;
    int rc=verify_initialized_database_set();
    if(close(core_storage_lock)) return 2;
    if(rc) {fprintf(stderr,"[R2] Initialization failed: could not verify the established database set\\n");return 1;}
    puts("original native preflight accepted");return 0;
}
'''


def original_slices(source):
    text = source.read_text(encoding="utf-8")
    start = text.index("static int check_existing_store(")
    end = text.index("static int mark_initialized_database_set(void)", start)
    mapping_start = text.rindex("static const struct {", 0, start)
    mapping_end = text.index("};", mapping_start) + 3
    mapping = text[mapping_start:mapping_end]
    if "native_database_stores[R2_NATIVE_STORE_COUNT]" not in mapping:
        raise ValueError("original native store mapping not found")
    return mapping, text[start:end]


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def shell_fixture(root):
    root.mkdir()
    for name in snapshot_mapping():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        if name.endswith(".db"):
            with closing(sqlite3.connect(path)) as db, db:
                table = OWNERS.get(name, "derived_fixture")
                db.execute(f"CREATE TABLE {table}(value TEXT)")
                db.execute(f"INSERT INTO {table} VALUES (?)", (name,))
        else:
            path.write_bytes(b"witness" if name.endswith("set-v1") else b"")


def execute(base, source, sanitize):
    mapping, preflight = original_slices(source / "r2.c")
    header = source / "r2_native_provision.h"
    generated = base / "preflight.c"
    generated.write_text(PREFIX + mapping + preflight + SUFFIX, encoding="utf-8")
    binary = base / "preflight"
    flags = (["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-no-pie"]
             if sanitize else ["-O2"])
    command = ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", *flags,
               "-I", str(source), str(generated), "-lsqlite3", "-o", str(binary)]
    with (base / "build.log").open("x", encoding="utf-8") as log:
        subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=90)
    source_receipt = {"mapping_sha256": sha256(mapping.encode()), "preflight_sha256": sha256(preflight.encode()),
                      "header_sha256": sha256(header.read_bytes()), "generated": image(generated),
                      "binary": image(binary), "command": command, "sanitize": sanitize}
    (base / "build.json").write_text(json.dumps(source_receipt, indent=2) + "\n", encoding="utf-8")
    seed, workspace = base / "shells", base / "workspace"
    shell_fixture(seed)
    materialize(seed, workspace)
    before = main_images(workspace)
    positives = []

    def invoke(directory):
        child = subprocess.run([str(binary), str(directory / "R2")], capture_output=True,
                               text=True, timeout=10)
        if "AddressSanitizer" in child.stderr or "runtime error:" in child.stderr:
            raise AssertionError(child.stderr)
        return child

    def launch(mode, directory):
        child = invoke(directory)
        return child.returncode, child.stdout + child.stderr

    def recover(mode, directory, case):
        child = invoke(directory)
        if child.returncode or child.stdout.strip() != "original native preflight accepted" or child.stderr:
            raise AssertionError(f"preflight recovery refused: {child.returncode}: {child.stderr}")
        positives.append(mode)
        return {"scope": "original native preflight only", "exit": child.returncode}

    count = run_refusals(base / "cases", seed, workspace, launch, recover)
    if count != len(fault_plan()) or positives != list(MODES) or main_images(workspace) != before:
        raise AssertionError("original preflight component matrix incomplete")
    report = {"scope": "original shared native preflight, synthetic SQLite shells; compile modes are repeat labels",
              "distinct_fault_paths": len({(owner, fault) for _, owner, fault in fault_plan()}),
              "refusal_executions": count, "restored_preflight_acceptances": len(positives),
              "full_core_executions": 0, "source": source_receipt}
    (base / "preflight-result.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=REPO)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    output = args.output_dir.absolute()
    if (not output.is_dir() or any(output.iterdir()) or
            any(p.is_symlink() for p in (output, *output.parents))):
        parser.error("output directory must be an existing empty private regular directory")
    result = execute(output, args.source.resolve(), args.sanitize)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
