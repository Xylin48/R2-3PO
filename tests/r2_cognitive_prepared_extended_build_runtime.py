"""Original 53-root completed synthesis -> prepared audit -> sealed offer.

Seed mode 5 saves the original reasoning assessments/synthesis, not a
prebuilt audit, stage or adoption. Every prepared build invocation
reopens all roles and advances at most one actual durable unit.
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


def exercise(binary, seed, journal):
    with tempfile.TemporaryDirectory(prefix="r2-prepared-audit-offer-") as directory:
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
              closing(sqlite3.connect(work_path)) as work, closing(sqlite3.connect(queue_path)) as queue):
            dbs = source, target, work, queue
            for db in dbs:
                assert db.execute(f"PRAGMA journal_mode={journal}").fetchone()[0].upper() == journal
            schema = schema_hash(source)
            base = rows_hash(source, schema)
            quota = work.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta").fetchone()
            thread, version = work.execute("SELECT thread,max(version) FROM ci_concept_checkpoint GROUP BY thread").fetchone()
            assert work.execute("SELECT count(*) FROM ci_extended_assessment").fetchone() == (53,)
            assert work.execute("SELECT count(*) FROM ci_extended_synthesis").fetchone() == (27,)
            args = [binary, str(manifest), str(native_dir), str(work_path), str(queue_path),
                    str(split / "episodic.db"), str(split / "knowledge.db")]
            original_reasoning = work.execute("SELECT * FROM ci_concept_reasoning ORDER BY id").fetchall()
            original_checkpoint = work.execute("SELECT * FROM ci_concept_checkpoint ORDER BY thread,version").fetchall()

            def progress():
                return tuple(work.execute(sql).fetchone() for sql in (
                    "SELECT visited,assessed,through_count FROM ci_extended_audit_cursor",
                    "SELECT id,position,seal FROM ci_extended_manifest_v1",
                    "SELECT position,verified FROM ci_extended_verify_v1"))

            def call(mode, expected=None, current_version=version):
                for db in dbs:
                    db.commit()
                original = hashlib.sha256(native_path.read_bytes()).digest(), marker.read_bytes(), manifest.read_bytes()
                raw = invoke([*args, mode, str(thread), str(current_version), *map(str, quota)]).split(":")
                assert len(raw) == 3, raw
                status, mid, seal = int(raw[0]), bytes.fromhex(raw[1]), bytes.fromhex(raw[2])
                if expected is not None:
                    assert status == expected, (journal, mode, status, expected)
                assert original == (hashlib.sha256(native_path.read_bytes()).digest(), marker.read_bytes(), manifest.read_bytes())
                assert rows_hash(source, schema) == base
                check_cut(source, target, schema, base, delivery.identity())
                assert work.execute("SELECT * FROM ci_concept_reasoning ORDER BY id").fetchall() == original_reasoning
                assert work.execute("SELECT * FROM ci_concept_checkpoint ORDER BY thread,version").fetchall() == original_checkpoint
                assert work.execute("SELECT count(*) FROM ci_extended_decision_v1").fetchone() == (0,)
                assert target.execute("SELECT count(*) FROM ci_extended_result_v1").fetchone() == (0,)
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                if status != 3:
                    assert mid == seal == bytes(32)
                return status, mid, seal

            assert progress() == (None, None, None)
            call("yield", 5)
            call("normal", 4, version + 1)
            call("deny", -1)
            assert progress() == (None, None, None)
            checks = 3
            audit_units = stage_units = 0
            tested_stage_denial = False
            for _ in range(250):
                before = progress()
                if before[0] == (53, 53, 53) and before[1] is None and not tested_stage_denial:
                    call("deny", -1)
                    assert progress() == before
                    checks += 1
                    tested_stage_denial = True
                status, mid, seal = call("normal")
                checks += 1
                after = progress()
                if status == 1:
                    audit_units += 1
                    assert after[1:] == before[1:]
                    v, a, t = after[0]
                    pv, pa, pt = before[0] or (0, 0, 0)
                    assert (v == pv + 1 and a == pa + 1 and t == pt) or (
                        v == pv == 53 and a == pa == 53 and t > pt and t - pt <= 2)
                elif status == 2:
                    stage_units += 1
                    assert before[0] == after[0] == (53, 53, 53)
                    if before[1] is None:
                        assert after[1][1:] == (0, None) and after[2] is None
                    elif before[1][2] is None:
                        assert after[1][0] == before[1][0] and after[1][1] == before[1][1] + 1
                        assert after[2] is None
                    else:
                        assert after[1] == before[1]
                        assert after[2][0] == (before[2][0] if before[2] else 0) + 1
                elif status == 3:
                    assert before == after
                    assert after[1] == (mid, 80, seal) and after[2] == (80, 1)
                    assert call("normal", 3) == (3, mid, seal)
                    assert progress() == after
                    checks += 1
                    break
                else:
                    raise AssertionError((journal, status, before, after))
            else:
                raise AssertionError("audit and staging did not finish")
            assert audit_units == 80 and stage_units == 161 and tested_stage_denial
            return checks


def run(binary, seed_builder):
    invoke([binary, "--pending-ownership"])
    with tempfile.TemporaryDirectory(prefix="r2-original-predecision-") as directory:
        seed = Path(directory)
        invoke([seed_builder, "--seed-compatibility", str(seed), "5"])
        checks = sum(exercise(binary, seed, journal) for journal in ("DELETE", "WAL"))
    print(f"prepared predecision audit/stage/offer: {checks}/{checks} units passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    parser.add_argument("--seed-builder", required=True)
    args = parser.parse_args()
    run(args.binary, args.seed_builder)
