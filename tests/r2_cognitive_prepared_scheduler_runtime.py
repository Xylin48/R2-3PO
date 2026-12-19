"""Detached prepared scheduler on the original compatibility seeds.

No substitute scheduler, no model invocation, no live R2. This covers
cooperative scheduling and actual reasoning input/accept boundaries.
The original seed builder and complete C include graph are required.
"""
import argparse
from contextlib import closing
import hashlib
from pathlib import Path
import sqlite3
import tempfile

from r2_cognitive_prepared_knowledge_lane_runtime import invoke, check_cut
from r2_cognitive_prepared_classification_runtime import clone
from r2_cognitive_split_index_experiment import assemble_index, enroll_index, open_role, MANIFEST
from r2_cognitive_prepared_cut_runtime import rows_hash, schema_hash


def exercise(binary, seed, journal, mode):
    with tempfile.TemporaryDirectory(prefix="r2-prepared-scheduler-") as directory:
        root = Path(directory)
        split = root / "split"
        native_dir = root / "native"
        native_dir.mkdir()
        delivery = enroll_index(split, assemble_index(seed / "index", split))
        work_path, queue_path = root / "work.db", root / "queue.db"
        native_path = native_dir / "native.db"
        for name, path in (("work", work_path), ("queue", queue_path), ("native.db", native_path)):
            clone(seed / name, path)
        marker = native_dir / ".r2-cognitive-set-v1"
        marker.write_bytes(b"R2CISET1" + b"".join(delivery.identity()[:4]))
        manifest = split / MANIFEST
        with (closing(open_role(split, "episodic")) as source,
              closing(open_role(split, "knowledge")) as target,
              closing(sqlite3.connect(work_path)) as work,
              closing(sqlite3.connect(queue_path)) as queue,
              closing(sqlite3.connect(native_path)) as native):
            dbs = source, target, work, queue
            for db in (*dbs, native):
                assert db.execute(f"PRAGMA journal_mode={journal}").fetchone()[0].upper() == journal
            schema = schema_hash(source)
            base = rows_hash(source, schema)
            quota = work.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta").fetchone()
            args = [binary, str(manifest), str(native_dir), str(work_path), str(queue_path),
                    str(split / "episodic.db"), str(split / "knowledge.db"), str(native_path)]

            def native_bytes():
                wal = Path(str(native_path) + "-wal")
                # A WAL-mode read can materialize an empty sidecar. Every
                # durable byte in the main file and any WAL must match.
                payload = wal.read_bytes() if wal.exists() else b""
                return (hashlib.sha256(native_path.read_bytes()).digest(),
                        hashlib.sha256(payload).digest() if payload else None)

            ledger = target.execute("SELECT * FROM ci_candidate_evidence ORDER BY 1,2").fetchall()
            before = work.execute("SELECT count(*) FROM ci_concept_reasoning").fetchone()[0]
            assessments = work.execute("SELECT count(*) FROM ci_extended_assessment").fetchone()[0]
            prior = native_bytes(), marker.read_bytes(), manifest.read_bytes()
            assert ledger
            # Each subprocess holds the actual native-directory lock;
            # the detached scheduler is reinitialized on restart.
            # The durable scan/receipt owners, not disposable cursors,
            # determine what can be observed again.
            visits = 0
            for phase in (mode, "maintenance"):
                for db in (*dbs, native):
                    db.commit()
                ticks = 384 if phase == "maintenance" else 768
                raw = tuple(map(int, invoke([*args, phase, str(ticks), *map(str, quota)]).split(":")))
                assert len(raw) == 11, raw
                used, lanes, recurrent, intents, progress, blocked, yields, inputs, accepted, reads, bounds = raw
                assert 0 < used <= ticks and yields == used and progress > 0 and reads > 0 and bounds > 0
                assert inputs == int(phase != "maintenance") and accepted == int(phase == "reasoning")
                if phase == "maintenance":
                    assert intents == 126 and lanes & (1 << 1) and lanes & (1 << 3)
                    assert recurrent
                before += accepted
                assessments += accepted
                assert work.execute("SELECT count(*) FROM ci_concept_reasoning").fetchone() == (before,)
                assert work.execute("SELECT count(*) FROM ci_extended_assessment").fetchone() == (assessments,)
                assert target.execute("SELECT * FROM ci_candidate_evidence ORDER BY 1,2").fetchall() == ledger
                assert prior == (native_bytes(), marker.read_bytes(), manifest.read_bytes())
                check_cut(source, target, schema, base, delivery.identity())
                for db in dbs:
                    assert db.execute("PRAGMA foreign_key_check").fetchall() == []
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                visits += used
            return visits


def run(binary, seed_builder):
    visits, cases = 0, 0
    for boundary, modes in ((6, ("reasoning", "bad-quote")), (7, ("maintenance",)), (8, ("maintenance",))):
        with tempfile.TemporaryDirectory(prefix="r2-original-scheduler-") as directory:
            seed = Path(directory)
            invoke([seed_builder, "--seed-compatibility", str(seed), str(boundary)])
            for journal in ("DELETE", "WAL"):
                for mode in modes:
                    visits += exercise(binary, seed, journal, mode)
                    cases += 1
    print(f"detached prepared scheduler: {cases} cases, {visits} visits and foreground yields passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    parser.add_argument("--seed-builder", required=True)
    args = parser.parse_args()
    run(args.binary, args.seed_builder)
