"""Actual sealed 53-root operation on the prepared split.

Seed boundary 3 is independently verified but not delivered. Each call
opens the stopped clone, uses the original native reader and result
semantics, and closes all roles. Restart discards only the fresh cursor.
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


def exercise(binary, seed, journal, scenario):
    with tempfile.TemporaryDirectory(prefix="r2-prepared-extended-flight-") as directory:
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
            # Establish the native read view before taking byte receipts.
            # The initial WAL read can create an empty sidecar.
            native.execute("SELECT count(*) FROM sqlite_schema").fetchone()
            schema = schema_hash(source)
            base = rows_hash(source, schema)
            quota = work.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta").fetchone()
            receipt, mid, operation = work.execute(
                "SELECT receipt,manifest,operation FROM ci_extended_decision_v1 WHERE state=1").fetchone()
            args = [binary, str(manifest), str(native_dir), str(work_path), str(queue_path),
                    str(split / "episodic.db"), str(split / "knowledge.db"), str(native_path)]
            frames = target.execute(
                "SELECT position,kind,generation,owner,native_id FROM ci_extended_frame_v1 WHERE manifest=? ORDER BY position",
                (mid,)).fetchall()
            assert frames and frames[0][1] == 1 and frames[0][3] == 2
            source_frames = [row for row in frames if row[1] == 1]
            assert sum(row[3] == 2 for row in source_frames) >= 53
            total = len(frames)
            assert target.execute("SELECT position,verified FROM ci_extended_verify_v1 WHERE manifest=?", (mid,)).fetchone() == (total, 1)

            def result():
                return target.execute("SELECT id,operation FROM ci_extended_result_v1 WHERE manifest=?", (mid,)).fetchone()

            def observations():
                return target.execute("SELECT position,observation,revision,digest FROM ci_extended_delivery_source_v1 WHERE manifest=? ORDER BY position", (mid,)).fetchall()

            def proof():
                return target.execute("SELECT serial,sources,chain,proof FROM ci_extended_delivery_proof_v1 WHERE manifest=?", (mid,)).fetchone()

            def native_bytes():
                return tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None
                             for p in (native_path, Path(str(native_path) + "-wal")))

            def edit_first():
                event = frames[0][4]
                assert native.execute("UPDATE r2_log_pending_conversations SET user_text='corrected original report' WHERE event_id=?", (event,)).rowcount == 1
                native.commit()

            assert result() is None and not observations() and proof() is None

            def call(mode, status, state, has_result, visits=None, position=None, reads=None):
                for db in (*dbs, native):
                    db.commit()
                before = native_bytes(), marker.read_bytes(), manifest.read_bytes()
                actual = tuple(map(int, invoke([*args, mode, str(receipt), *map(str, quota)]).split(":")))
                assert actual[0] == status and len(actual) == 4, (journal, scenario, mode, actual)
                for got, expected in zip(actual[1:], (visits, position, reads)):
                    if expected is not None:
                        assert got == expected, (journal, scenario, mode, actual)
                assert before == (native_bytes(), marker.read_bytes(), manifest.read_bytes())
                assert work.execute("SELECT operation,state FROM ci_extended_decision_v1 WHERE receipt=?", (receipt,)).fetchone() == (operation, state)
                assert bool(result()) == has_result and bool(proof()) == has_result
                check_cut(source, target, schema, base, delivery.identity())
                saved = observations()
                assert [r[0] for r in saved] == [r[0] for r in source_frames[:len(saved)]]
                for pos, obs, rev, dig in saved:
                    _, _, gen, owner, nid = frames[pos - 1]
                    current = source.execute("SELECT observation,revision,digest FROM ci_source_revision WHERE generation=? AND owner=? AND native_id=?", (gen, owner, nid)).fetchone()
                    assert current and current[0] >= obs and current[1:] == (rev, dig)
                if has_result:
                    assert result()[1] == operation and proof()[1] == len(source_frames)
                    assert len(saved) == len(source_frames)
                    assert proof()[0] == target.execute("SELECT serial FROM ci_extended_delivery_epoch_v1 WHERE manifest=?", (mid,)).fetchone()[0]
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                return saved

            if scenario == "stale":
                edit_first()
                assert not call("normal", 3, 3, False, 1, 0, 2)
                return 1
            if scenario in ("unavailable", "visit"):
                assert not call(scenario, 0, 1, False, 2 if scenario == "visit" else 1, 0, 1)
                return 1

            assert not call("yield", 5, 1, False, 1, 0, 0)
            first = call("prefix", 1, 1, False, 1, 1, 2)
            assert len(first) == 1
            restarted = call("publish-deny", -1, 1, False, total + 1, total, 2 * len(source_frames))
            assert restarted[0][1] > first[0][1]
            committed = call("ack-deny", 6, 1, True, total + 1, total, 2 * len(source_frames))
            assert all(a[1] > b[1] for a, b in zip(committed, restarted))
            saved_result, saved_proof = result(), proof()
            edit_first()
            assert call("normal", 4, 2, True, 1, 0, 0) == committed
            assert call("normal", 4, 2, True, 1, 0, 0) == committed
            assert result() == saved_result and proof() == saved_proof
            return 6


def exercise_pool(binary, seed, journal):
    with tempfile.TemporaryDirectory(prefix="r2-prepared-two-flight-") as directory:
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
            # Establish the native read view before taking byte receipts.
            # The initial WAL read can create an empty sidecar.
            native.execute("SELECT count(*) FROM sqlite_schema").fetchone()
            schema = schema_hash(source)
            base = rows_hash(source, schema)
            quota = work.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta").fetchone()
            decisions = work.execute(
                "SELECT receipt,manifest,operation FROM ci_extended_decision_v1 WHERE state=1 ORDER BY receipt").fetchall()
            assert len(decisions) == 2
            args = [binary, str(manifest), str(native_dir), str(work_path), str(queue_path),
                    str(split / "episodic.db"), str(split / "knowledge.db"), str(native_path)]

            def immutable():
                return (marker.read_bytes(), manifest.read_bytes(),
                        tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None
                              for p in (native_path, Path(str(native_path) + "-wal"))))

            def observations(mid):
                return target.execute(
                    "SELECT position,observation,revision,digest FROM ci_extended_delivery_source_v1 "
                    "WHERE manifest=? ORDER BY position", (mid,)).fetchall()

            def result(mid):
                return target.execute(
                    "SELECT id,operation FROM ci_extended_result_v1 WHERE manifest=?", (mid,)).fetchone()

            prior = immutable()
            prefixes = {}
            for mode, state in (("pool-prefix", 1), ("pool-finish", 2)):
                for db in (*dbs, native):
                    db.commit()
                assert invoke([*args, mode, "0", *map(str, quota)]) == mode.removeprefix("pool-") + ":1:1"
                assert immutable() == prior
                check_cut(source, target, schema, base, delivery.identity())
                for receipt, mid, operation in decisions:
                    assert work.execute("SELECT operation,state FROM ci_extended_decision_v1 WHERE receipt=?",
                                        (receipt,)).fetchone() == (operation, state)
                    saved = observations(mid)
                    assert saved
                    if state == 1:
                        assert result(mid) is None
                        prefixes[mid] = saved
                    else:
                        assert result(mid)[1] == operation
                        assert saved[0][1] > prefixes[mid][0][1]
                        count = target.execute(
                            "SELECT count(*) FROM ci_extended_frame_v1 WHERE manifest=? AND kind=1", (mid,)).fetchone()[0]
                        assert len(saved) == count
                        assert target.execute(
                            "SELECT sources FROM ci_extended_delivery_proof_v1 WHERE manifest=?", (mid,)).fetchone() == (count,)
                for db in dbs:
                    assert not db.execute("PRAGMA foreign_key_check").fetchall()
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
    return 2


def run(binary, seed_builder):
    checks = 0
    with tempfile.TemporaryDirectory(prefix="r2-original-extended-flight-") as directory:
        seed = Path(directory)
        invoke([seed_builder, "--seed-compatibility", str(seed), "3"])
        for journal in ("DELETE", "WAL"):
            for scenario in ("publication", "stale", "unavailable", "visit"):
                checks += exercise(binary, seed, journal, scenario)
    with tempfile.TemporaryDirectory(prefix="r2-original-two-flight-") as directory:
        seed = Path(directory)
        invoke([seed_builder, "--seed-compatibility", str(seed), "9"])
        for journal in ("DELETE", "WAL"):
            checks += exercise_pool(binary, seed, journal)
    print(f"prepared extended native delivery: {checks}/{checks} passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    parser.add_argument("--seed-builder", required=True)
    a = parser.parse_args()
    run(a.binary, a.seed_builder)
