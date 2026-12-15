"""Reopen the original sealed extended adoption at every prepared transfer unit.

Build cognitive_extended_semantic_runtime.c and
cognitive_prepared_extended_transfer_runtime.c against the full source.
This covers transfer, independent stage verification and exact replay.
It deliberately does not pretend that a verified stage is a fresh result.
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


def run_boundary(binary, seed, boundary, journal):
    with tempfile.TemporaryDirectory(prefix="r2-prepared-extended-") as directory:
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
              closing(sqlite3.connect(queue_path)) as queue):
            dbs = source, target, work, queue
            for db in dbs:
                assert db.execute(f"PRAGMA journal_mode={journal}").fetchone()[0].upper() == journal
            schema = schema_hash(source)
            base = rows_hash(source, schema)
            quota = work.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta").fetchone()
            receipt, mid, operation, state = work.execute(
                "SELECT receipt,manifest,operation,state FROM ci_extended_decision_v1 WHERE state=1").fetchone()
            assert state == 1
            original = work.execute("SELECT header,position,cursor,checksum,seal FROM ci_extended_manifest_v1 WHERE id=?", (mid,)).fetchone()
            assert original[1] > 0 and original[4] is not None
            frame_sql = "SELECT position,kind,source_ref,generation,owner,native_id,page_end,payload FROM ci_extended_frame_v1 WHERE manifest=? ORDER BY position"
            frames = work.execute(frame_sql, (mid,)).fetchall()
            assert len(frames) == original[1]
            args = [binary, str(manifest), str(native_dir), str(work_path), str(queue_path),
                    str(split / "episodic.db"), str(split / "knowledge.db")]
            def progress():
                return (target.execute("SELECT header,position,cursor,checksum,seal FROM ci_extended_manifest_v1 WHERE id=?", (mid,)).fetchone(),
                        target.execute("SELECT position,cursor,checksum,verified FROM ci_extended_verify_v1 WHERE manifest=?", (mid,)).fetchone())
            def result():
                return target.execute("SELECT id,operation FROM ci_extended_result_v1 WHERE receipt=? AND workspace=?",
                                      (receipt, delivery.identity()[0])).fetchone()
            def call(mode, wanted, state_after):
                for db in dbs:
                    db.commit()
                before = hashlib.sha256(native_path.read_bytes()).digest(), marker.read_bytes(), manifest.read_bytes()
                status = int(invoke([*args, mode, str(receipt), *map(str, quota)]).splitlines()[-1])
                assert status == wanted, (boundary, journal, mode, status, wanted)
                assert before == (hashlib.sha256(native_path.read_bytes()).digest(), marker.read_bytes(), manifest.read_bytes())
                assert work.execute("SELECT operation,state FROM ci_extended_decision_v1 WHERE receipt=?", (receipt,)).fetchone() == (operation, state_after)
                assert rows_hash(source, schema) == base
                check_cut(source, target, schema, base, delivery.identity())
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                return progress()
            count = 0
            if boundary == 4:
                committed = result()
                assert committed and committed[1] == operation
                before = progress()
                assert call("ack-deny", -1, 1) == before
                assert call("normal", 3, 2) == before
                assert call("normal", 3, 2) == before
                assert result() == committed
                return 3
            assert result() is None
            before = progress()
            retained=[list(db.iterdump()) for db in dbs]
            assert call("verify-values", 0, 1) == before
            assert retained==[list(db.iterdump()) for db in dbs]
            assert call("yield", 5, 1) == before
            count += 2
            if boundary != 3:
                assert call("deny", -1, 1) == before
                count += 1
            # One step, one durable unit. Reopening can neither skip the
            # next frame nor start verification before the sealed tail.
            for _ in range(2 * original[1] + 3):
                stage, verified = before
                pos = stage[1] if stage else -1
                checked = verified[0] if verified else 0
                if pos == original[1] and checked == original[1]:
                    assert call("normal", 2, 1) == before
                    count += 1
                    break
                after = call("normal", 1, 1)
                count += 1
                new_stage, new_verify = after
                assert new_stage and new_stage[0] == original[0]
                if pos < original[1]:
                    assert new_stage[1] == pos + 1 and new_verify is None
                else:
                    assert new_stage == stage and new_verify[0] == checked + 1
                assert target.execute(frame_sql, (mid,)).fetchall() == frames[:new_stage[1]]
                assert result() is None
                before = after
            else:
                raise AssertionError("bounded transfer did not finish")
            assert before[0] == original and before[1][3] == 1
            assert result() is None
            return count


def run(binary, seed_builder):
    checks = 0
    for boundary in (1, 2, 3, 4):
        with tempfile.TemporaryDirectory(prefix="r2-original-extended-") as directory:
            seed = Path(directory)
            invoke([seed_builder, "--seed-compatibility", str(seed), str(boundary)])
            for journal in ("DELETE", "WAL"):
                checks += run_boundary(binary, seed, boundary, journal)
    print(f"prepared extended stage/replay: {checks}/{checks} units passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    parser.add_argument("--seed-builder", required=True)
    args = parser.parse_args()
    run(args.binary, args.seed_builder)
