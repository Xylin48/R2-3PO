#!/usr/bin/env python3
"""Cross-revision native extended-operation compatibility on synthetic owners.

Seed a real accepted operation via the candidate's existing native semantic
fixture, then run the same small component driver against two immutable
header revisions. Exercise durable copy, verification and commit/ack
boundaries. This is NOT an old/new full R2 executable or real model test.
"""
from __future__ import annotations

import argparse
from contextlib import closing
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

from r2_cognitive_compatibility import BASELINE, OWNERS, archive, extended_history, preserve_history, ro
from r2_cognitive_classification_history import classification_history, verify_classification_history


def compile_fixture(source: Path, headers: Path, output: Path, sanitize: bool) -> None:
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-g", "-I", str(headers)]
    if sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"]
    compiler = shlex.split(os.environ.get("CC", "cc"))
    subprocess.run(compiler + flags + ["-UNDEBUG", str(source), "-o", str(output),
                   "-lsqlite3", "-lcrypto", "-ljson-c"], check=True, timeout=180)


def snapshot(directory: Path) -> tuple[dict[str, set[tuple]], int, int]:
    history: dict[str, set[tuple]] = {}
    for owner, filename in (("native", "native.db"), ("workspace", "work"),
                            ("queue", "queue"), ("index", "index")):
        with closing(ro(directory / filename)) as db, db:
            db.execute("BEGIN")
            assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
            assert not db.execute("PRAGMA foreign_key_check").fetchall()
            if owner == "native":
                for table in ("r2_log_events", "r2_log_conversations",
                              "r2_log_pending_conversations", "r2_sensory_journal",
                              "r2_sensory_journal_diary_links", "r2_sensory_journal_reflection_links",
                              "r2_ci_store_identity"):
                    history[table] = set(db.execute("SELECT * FROM " + table).fetchall())
                assert len(history["r2_log_pending_conversations"]) == 53
            else:
                app = db.execute("PRAGMA application_id").fetchone()[0]
                identity = db.execute(OWNERS[owner]).fetchall()
                assert app and len(identity) == 1
                history[owner + "_identity"] = {(app, *identity[0])}
                history.update(extended_history(db, owner))
                history.update(classification_history(db, owner))
                if owner == "workspace":
                    decisions = db.execute("SELECT state FROM ci_extended_decision_v1").fetchall()
                    assert len(decisions) == 1 and decisions[0][0] in (1, 2)
                    state = decisions[0][0]
                if owner == "index":
                    results = db.execute("SELECT count(*) FROM ci_extended_result_v1").fetchone()[0]
    verify_classification_history(history)
    assert len(history["extended_decisions"]) == 1
    assert history["workspace_accepted_manifests"] and history["workspace_accepted_frames"]
    assert history["extended_reasoning_slots"]
    assert history["queue_identity"] and history["index_identity"]
    assert next(iter(history["queue_identity"]))[2] == next(iter(history["index_identity"]))[1]
    if state == 2:
        assert results == 1 and history["extended_applied_keys"] == history["extended_result_keys"]
    return history, state, results


def destination_progress(directory: Path) -> tuple[int, int, int]:
    """Distinguish a copied header, durable frames, verification and observations."""
    with closing(ro(directory / "index")) as db, db:
        db.execute("BEGIN")
        stages = db.execute("SELECT position FROM ci_extended_manifest_v1").fetchall()
        verification = db.execute("SELECT position FROM ci_extended_verify_v1").fetchall()
        observations = db.execute("SELECT count(*) FROM ci_extended_delivery_source_v1").fetchone()[0]
        assert len(stages) <= 1 and len(verification) <= 1
        copied = stages[0][0] if stages else -1
        verified = verification[0][0] if verification else 0
        assert -1 <= copied and 0 <= verified <= max(0, copied) and observations >= 0
        return copied, verified, observations


def cases(base: Path, seed: Path, old: Path, new: Path, env: dict[str, str]) -> None:
    scenarios = (
        ("accepted", 1, ((old, "step", 1), (new, "finish", 2))),
        ("copied", 2, ((new, "step", 1), (old, "step", 1), (new, "finish", 2))),
        ("verified", 3, ((old, "step", 1), (new, "finish", 2))),
        ("committed-old-ack", 4, ((new, "read", 1), (old, "ack", 2))),
        ("committed-new-ack", 4, ((old, "read", 1), (new, "ack", 2))),
    )
    for name, boundary, actions in scenarios:
        directory = base / name
        directory.mkdir()
        subprocess.run([str(seed), "--seed-compatibility", str(directory), str(boundary)],
                       check=True, timeout=180, env=env)
        previous, state, count = snapshot(directory)
        assert state == 1 and count == int(boundary == 4), name
        native = {k: v for k, v in previous.items() if k.startswith("r2_")}
        progress = destination_progress(directory)
        if boundary == 1:
            assert progress == (-1, 0, 0), name
        elif boundary == 2:
            assert progress == (2, 0, 0), name
        else:
            assert progress[0] > 2 and progress[0] == progress[1], name
            assert (progress[2] > 0) == (boundary == 4), name
        for binary, mode, expected in (*actions, (old, "read", 2), (new, "read", 2)):
            subprocess.run([str(binary), str(directory), mode], check=True, timeout=180, env=env)
            current, state, count = snapshot(directory)
            preserve_history(previous, current, name + "/" + binary.name + "/" + mode)
            assert {k: v for k, v in current.items() if k.startswith("r2_")} == native
            assert state == expected and count == int(state == 2 or boundary == 4), name
            observed = destination_progress(directory)
            if mode == "step":
                assert all(a <= b for a, b in zip(progress, observed)) and observed != progress, name
            elif mode in ("read", "ack"):
                assert observed == progress, name
            if state == 2:
                assert observed[0] == observed[1] and observed[2] > 0, name
            previous, progress = current, observed
        print(f"PASS {name}: exact original inputs, native owner rows and destination receipt retained",
              flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", default=BASELINE)
    parser.add_argument("--candidate", default="HEAD")
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="r2-pending-compatibility-") as tmp:
        base = Path(tmp)
        old, new = base / "old", base / "new"
        old_sha, new_sha = archive(args.baseline, old), archive(args.candidate, new)
        if old_sha == new_sha:
            parser.error("baseline and candidate must differ")
        print(f"Native component compatibility baseline={old_sha} candidate={new_sha}", flush=True)
        driver = new / "tests/r2_cognitive_pending_compatibility.c"
        seed = base / "seed"
        old_bin, new_bin = base / "old-component", base / "new-component"
        compile_fixture(new / "tests/cognitive_extended_semantic_runtime.c", new, seed, args.sanitize)
        compile_fixture(driver, old, old_bin, args.sanitize)
        compile_fixture(driver, new, new_bin, args.sanitize)
        env = os.environ.copy()
        if args.sanitize:
            env.update(ASAN_OPTIONS="detect_leaks=1:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1")
        cases(base, seed, old_bin, new_bin, env)
    print("PASS five cross-revision native component scenarios (synthetic owner; not whole R2)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
