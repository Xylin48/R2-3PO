#!/usr/bin/env python3
"""Run the real native revision/registry component against two prebuilt revisions.

Compile r2_cognitive_revision_compatibility.c against each exact header tree
using strict C11 and SQLite/OpenSSL. The inputs are those private fixture
binaries, not full R2 executables. This is a two-file component experiment,
not the complete V38/V39 executable compatibility acceptance.
"""
from contextlib import nullcontext
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile


def seal(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def identity(path):
    info = path.stat()
    if not path.is_file() or path.is_symlink() or info.st_nlink != 1:
        raise ValueError("not a private regular fixture file")
    return [info.st_dev, info.st_ino]


def append(path, record):
    with path.open("a", encoding="utf-8") as stream:
        stream.write(json.dumps(record, sort_keys=True) + "\n")
        stream.flush()


def run(base, baseline, candidate):
    if not __debug__:
        raise RuntimeError("revision compatibility requires assertions")
    evidence = base / "revision-compatibility.jsonl"
    append(evidence, {"status": "started", "baseline": seal(baseline), "candidate": seal(candidate)})
    completed = 0
    for journal in ("DELETE", "WAL"):
        step = None
        try:
            directory = base / journal.lower()
            directory.mkdir()
            paths = (directory / "source", directory / "index")
            receipts = []
            initial_ids = None
            before_read = None
            for step, binary in enumerate((baseline, candidate, baseline, candidate)):
                result = subprocess.run([str(binary), *(str(p) for p in paths), journal, str(step)],
                                        capture_output=True, text=True, timeout=60)
                (directory / f"{step}.stdout").write_text(result.stdout, encoding="utf-8")
                (directory / f"{step}.stderr").write_text(result.stderr, encoding="utf-8")
                result.check_returncode()
                rec = dict(word.split("=", 1) for word in result.stdout.split())
                if set(rec) != {"generation", "digest", "revision", "observation", "owner"}:
                    raise ValueError("unexpected native receipt")
                for key, length in (("generation", 32), ("digest", 64)):
                    value = rec[key]
                    if len(value) != length or any(ch not in "0123456789abcdef" for ch in value):
                        raise ValueError("invalid native receipt encoding")
                assert int(rec["revision"]) == min(step+1, 3)
                assert rec["revision"] == rec["observation"] == rec["owner"]
                ids = [identity(path) for path in paths]
                hashes = [seal(path) for path in paths]
                if step == 0:
                    initial_ids = ids
                else:
                    assert ids == initial_ids and rec["generation"] == receipts[0]["generation"]
                    assert (rec["digest"] == receipts[0]["digest"]) == (step >= 2)
                if step == 2:
                    before_read = hashes
                if step == 3:
                    assert rec == receipts[2] and hashes == before_read
                receipts.append(rec)
                append(evidence, {"status": "transition-passed", "journal": journal, "step": step,
                                  "binary": "baseline" if step % 2 == 0 else "candidate",
                                  "receipt": rec, "identities": ids, "main_sha256": hashes})
            completed += 1
            append(evidence, {"status": "case-passed", "journal": journal})
        except BaseException as error:
            append(evidence, {"status": "failed", "journal": journal, "step": step,
                              "type": type(error).__name__, "message": str(error), "completed": completed})
            raise
    append(evidence, {"status": "passed", "completed": completed, "expected": 2})
    return completed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--output-dir", type=Path)
    args = parser.parse_args()
    baseline, candidate = args.baseline.resolve(strict=True), args.candidate.resolve(strict=True)
    if baseline == candidate or seal(baseline) == seal(candidate):
        parser.error("distinct baseline and candidate fixture binaries required")
    if any(not p.is_file() or not os.access(p, os.X_OK) for p in (baseline, candidate)):
        parser.error("fixture binaries must be executable files")
    output = None if args.output_dir is None else args.output_dir.absolute()
    if output is not None and (not output.is_dir() or any(p.is_symlink() for p in (output, *output.parents))
                               or any(output.iterdir())):
        parser.error("--output-dir requires an existing empty regular directory")
    with (tempfile.TemporaryDirectory(prefix="r2-revision-compatibility-") if output is None
          else nullcontext(str(output))) as directory:
        count = run(Path(directory), baseline, candidate)
    print(f"PASS {count} same-file native revision/registry sequences; not full executable acceptance")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
