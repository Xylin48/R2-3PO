"""Prepared maintenance on original candidate-only seeds.

Each visit opens the actual four roles. Seeds 7/8 contain original
formation and direct/mirror classification rows, not derived history,
native inventory coverage, or a saved thread. No model or live R2.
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


def exercise(binary, seed, journal, mirrors):
    with tempfile.TemporaryDirectory(prefix="r2-prepared-maintenance-") as directory:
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
            candidate, = target.execute("SELECT id FROM ci_candidate").fetchone()
            total_rows = target.execute("SELECT count(*) FROM ci_candidate_evidence WHERE candidate=?", (candidate,)).fetchone()[0]
            assert total_rows > 0
            args = [binary, str(manifest), str(native_dir), str(work_path), str(queue_path),
                    str(split / "episodic.db"), str(split / "knowledge.db"), str(native_path)]
            checks = 0

            def snap(db, name):
                return db.execute(f"SELECT * FROM {name} ORDER BY 1,2").fetchall()

            ledger = snap(target, "ci_candidate_evidence")
            canonical = snap(target, "ci_candidate")
            assert not snap(work, "ci_thread")
            assert not snap(work, "ci_history_scan")
            assert not snap(target, "ci_history_reduction")
            assert not snap(target, "ci_inventory_pass")
            assert not snap(target, "ci_inventory_native_pass")
            native_bytes = hashlib.sha256(native_path.read_bytes()).digest()
            identities = marker.read_bytes(), manifest.read_bytes()

            def call(lane, mode="normal", now=100, expected=None):
                nonlocal checks
                for db in dbs:
                    db.commit()
                raw = tuple(map(int, invoke([*args, mode, lane, str(now), str(candidate), *map(str, quota)]).split(":")))
                assert len(raw) == 11, raw
                status, cid, created, existing, reduced, catalogued, thread, visited, swept, phase, reads = raw
                if expected is not None:
                    assert status == expected, (lane, mode, raw, expected)
                assert cid in (0, candidate)
                assert hashlib.sha256(native_path.read_bytes()).digest() == native_bytes
                assert identities == (marker.read_bytes(), manifest.read_bytes())
                assert snap(target, "ci_candidate_evidence") == ledger
                assert snap(target, "ci_candidate") == canonical
                assert not snap(work, "ci_concept_reasoning")
                assert not snap(work, "ci_extended_assessment")
                check_cut(source, target, schema, base, delivery.identity())
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                checks += 1
                return raw

            call("candidate", "yield", expected=7)
            call("candidate", "deny", expected=-1)
            assert not snap(work, "ci_thread") and not snap(work, "ci_concept_checkpoint")
            created = call("candidate", expected=1)
            thread = created[6]
            assert created[2] == 1 and thread > 0
            thread_rows = snap(work, "ci_thread")
            checkpoint_rows = snap(work, "ci_concept_checkpoint")
            existing = call("candidate", expected=0)
            assert existing[3] == 1 and existing[6] == thread
            assert snap(work, "ci_thread") == thread_rows and snap(work, "ci_concept_checkpoint") == checkpoint_rows

            call("history", "yield", expected=7)
            call("history", "deny", expected=-1)
            assert not snap(work, "ci_history_scan")
            call("history", expected=1)  # seed one original durable pass
            old = snap(work, "ci_history_scan")
            call("history", "deny", expected=-1)
            assert snap(work, "ci_history_scan") == old
            history_reads = 0
            for _ in range(total_rows + 2):
                row = call("history")
                assert row[0] in (1, 2)
                history_reads += row[-1]
                if row[0] == 2:
                    break
            else:
                raise AssertionError("native history did not complete")
            assert total_rows <= history_reads <= total_rows * 4
            assert work.execute("SELECT visited,current,changed,unavailable,complete FROM ci_history_completed").fetchone() == (total_rows, total_rows, 0, 0, 1)
            for _ in range(total_rows + 3):
                row = call("history")
                assert row[0] in (1, 2) and row[4] and row[-1] == 0
                if row[0] == 2:
                    break
            else:
                raise AssertionError("history reduction did not complete")
            reduced = target.execute("SELECT visited,current,stale,unavailable,historical,complete FROM ci_history_reduction").fetchone()
            assert reduced == (total_rows, total_rows, 0, 0, 0, 1)
            call("history", now=999, expected=0)
            call("history", now=50, expected=0)

            call("inventory", "yield", expected=7)
            call("inventory", "deny", expected=-1)
            assert not snap(target, "ci_inventory_pass") and not snap(target, "ci_inventory_native_pass")
            n_sources = 53 + 2 * mirrors
            for _ in range(2 * n_sources + total_rows + 15):
                row = call("inventory")
                assert row[0] in (1, 2)
                if row[9] == 3:
                    break
            else:
                raise AssertionError("inventory did not complete")
            assert target.execute("SELECT sources,roots,complete FROM ci_inventory_pass").fetchone() == (n_sources, 53, 1)
            assert target.execute("SELECT total,visited,resolved,admissible,checked,current,current_text,phase FROM ci_inventory_native_pass").fetchone() == (
                n_sources, n_sources, n_sources, 53, n_sources, n_sources, 53, 3)
            call("inventory", now=999, expected=0)
            call("inventory", now=50, expected=0)
            call("inventory", now=1000, expected=1)
            assert target.execute("SELECT pass,visited,phase FROM ci_inventory_native_pass").fetchone() == (2, 0, 1)
            call("history", now=1000, expected=1)
            assert work.execute("SELECT pass,visited,complete FROM ci_history_scan").fetchone() == (2, 0, 0)
            assert snap(work, "ci_thread") == thread_rows and snap(work, "ci_concept_checkpoint") == checkpoint_rows
            return checks


def run(binary, seed_builder):
    checks = 0
    for boundary in (7, 8):
        with tempfile.TemporaryDirectory(prefix="r2-original-candidate-") as directory:
            seed = Path(directory)
            invoke([seed_builder, "--seed-compatibility", str(seed), str(boundary)])
            checks += sum(exercise(binary, seed, journal, boundary == 8) for journal in ("DELETE", "WAL"))
    print(f"prepared candidate/history/inventory maintenance: {checks}/{checks} visits passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    parser.add_argument("--seed-builder", required=True)
    args = parser.parse_args()
    run(args.binary, args.seed_builder)
