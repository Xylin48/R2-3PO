"""Original 53-root saved concept -> prepared input -> actual receipt -> offer.

No assessment, synthesis or offer is seeded. The original parser consumes
explicit fixture decisions, and the prepared owner uses original native
evidence, checkpoint, assessment and synthesis code. Each accepted
reasoning decision is followed by a process reopen. No live model.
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


def exercise(binary, seed, journal, stale):
    with tempfile.TemporaryDirectory(prefix="r2-prepared-reasoning-") as directory:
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
        with (closing(open_role(split, "episodic")) as source, closing(open_role(split, "knowledge")) as target,
              closing(sqlite3.connect(work_path)) as work, closing(sqlite3.connect(queue_path)) as queue,
              closing(sqlite3.connect(native_path)) as native):
            dbs = source, target, work, queue
            for db in (*dbs, native):
                assert db.execute(f"PRAGMA journal_mode={journal}").fetchone()[0].upper() == journal
            # WAL readers lazily create the empty log and shared-memory
            # sidecars on their first real database read. Initialize the
            # existing observer connection before measuring exact native
            # bytes, rather than mistake pager setup for a native write.
            # The original main/WAL byte comparison below stays exact.
            assert native.execute("SELECT count(*) FROM main.sqlite_schema").fetchone()[0] > 0
            if journal == "WAL":
                assert Path(str(native_path) + "-wal").is_file()
                assert Path(str(native_path) + "-shm").is_file()
            schema = schema_hash(source)
            base = rows_hash(source, schema)
            quota = work.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta").fetchone()
            thread, initial = work.execute("SELECT id,version FROM ci_thread").fetchone()
            args = [binary, str(manifest), str(native_dir), str(work_path), str(queue_path),
                    str(split / "episodic.db"), str(split / "knowledge.db"), str(native_path)]
            checks = 0

            def count(name):
                return work.execute(f"SELECT count(*) FROM {name}").fetchone()[0]

            def snapshot():
                return tuple(work.execute(sql).fetchall() for sql in (
                    "SELECT * FROM ci_thread ORDER BY id",
                    "SELECT * FROM ci_thread_dep ORDER BY thread,ordinal",
                    "SELECT * FROM ci_concept_checkpoint ORDER BY thread,version",
                    "SELECT * FROM ci_concept_reasoning ORDER BY id",
                    "SELECT * FROM ci_concept_reasoning_source ORDER BY receipt,slot",
                    "SELECT * FROM ci_extended_assessment ORDER BY thread,start_version,ordinal",
                    "SELECT * FROM ci_extended_synthesis ORDER BY thread,start_version,through_count",
                    "SELECT * FROM ci_extended_decision_v1 ORDER BY receipt"))

            def native_bytes():
                return tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None
                             for p in (native_path, Path(str(native_path) + "-wal")))

            def call(mode, expected, phase, version):
                nonlocal checks
                for db in (*dbs, native):
                    db.commit()
                prior = native_bytes()
                identities = marker.read_bytes(), manifest.read_bytes()
                raw = invoke([*args, mode, str(thread), *map(str, quota)]).split(":")
                assert len(raw) == 7, raw
                status, step, current, nid, reads = map(int, raw[:5])
                mid, seal = map(bytes.fromhex, raw[5:])
                assert (status, step, current) == (expected, phase, version), (mode, raw)
                if mode != "stale":
                    assert native_bytes() == prior
                assert identities == (marker.read_bytes(), manifest.read_bytes())
                assert target.execute("SELECT count(*) FROM ci_extended_result_v1").fetchone() == (0,)
                check_cut(source, target, schema, base, delivery.identity())
                assert work.execute("SELECT version FROM ci_thread WHERE id=?", (thread,)).fetchone() == (version,)
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                checks += 1
                return nid, reads, mid, seal

            assert count("ci_concept_reasoning") == count("ci_extended_assessment") == count("ci_extended_synthesis") == 0
            assert count("ci_extended_decision_v1") == count("ci_extended_manifest_v1") == 0
            prior = snapshot()
            if stale:
                call("stale", 0, 1, initial)
                assert snapshot() == prior
                return checks
            assert call("yield", 4, 0, initial)[1] == 0
            call("bad-quote", -1, 1, initial)
            call("deny", -1, 1, initial)
            assert snapshot() == prior
            for ordinal in range(1, 54):
                nid, reads, _, _ = call("normal", 1, 1, initial + ordinal)
                assert nid == ordinal and reads > 0
                assert count("ci_extended_assessment") == ordinal
                row = work.execute("SELECT native_id,kind,receipt,slot FROM ci_extended_assessment WHERE ordinal=?", (ordinal,)).fetchone()
                assert row[:2] == (nid, 1) and row[3] == 1
                assert work.execute("SELECT native_id FROM ci_concept_reasoning_source WHERE receipt=? AND slot=?", row[2:]).fetchone() == (nid,)
                assert count("ci_concept_reasoning") == ordinal
                assert count("ci_extended_synthesis") == 0
            for page in range(1, 28):
                call("normal", 1, 2, initial + 53 + page)
                assert count("ci_extended_assessment") == 53
                assert count("ci_extended_synthesis") == page
                assert work.execute("SELECT max(through_count) FROM ci_extended_synthesis").fetchone() == (min(page * 2, 53),)
                assert count("ci_concept_reasoning") == 53 + page
            assert count("ci_extended_decision_v1") == 0
            before_offer = snapshot()
            _, reads, mid, seal = call("build", 3, 4, initial + 80)
            assert reads == 0 and mid != bytes(32) and seal != bytes(32)
            assert snapshot() == before_offer
            assert work.execute("SELECT position,seal FROM ci_extended_manifest_v1 WHERE id=?", (mid,)).fetchone() == (80, seal)
            assert call("preview", 0, 3, initial + 80)[2:] == (mid, seal)
            assert call("deny", -1, 3, initial + 80)[2:] == (mid, seal)
            assert snapshot() == before_offer
            assert call("normal", 1, 3, initial + 81)[2:] == (mid, seal)
            assert count("ci_concept_reasoning") == 81
            assert count("ci_extended_assessment") == 53 and count("ci_extended_synthesis") == 27
            assert work.execute("SELECT manifest,seal,state FROM ci_extended_decision_v1").fetchone() == (mid, seal, 1)
            return checks


def run(binary, seed_builder):
    with tempfile.TemporaryDirectory(prefix="r2-original-initial-concept-") as directory:
        seed = Path(directory)
        invoke([seed_builder, "--seed-compatibility", str(seed), "6"])
        checks = sum(exercise(binary, seed, journal, stale) for journal in ("DELETE", "WAL") for stale in (False, True))
    print(f"prepared 53-root reasoning input/save/offer: {checks}/{checks} visits passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    parser.add_argument("--seed-builder", required=True)
    args = parser.parse_args()
    run(args.binary, args.seed_builder)
