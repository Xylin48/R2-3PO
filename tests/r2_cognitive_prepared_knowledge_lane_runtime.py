"""Original bounded/cumulative knowledge intent -> prepared split delivery.

Build the three C fixtures against the original complete include graph:
cognitive_knowledge_learning_runtime.c, cognitive_expanded_adoption_runtime.c,
and cognitive_prepared_knowledge_lane_runtime.c. All seeds are created by
the original formation/reasoning parser and receipt writer, not SQL inserts.
"""
import argparse
from contextlib import closing
import hashlib
from pathlib import Path
import sqlite3
import subprocess
import tempfile

from r2_cognitive_prepared_classification_runtime import clone
from r2_cognitive_split_index_experiment import assemble_index, enroll_index, open_role, MANIFEST
from r2_cognitive_prepared_role_runtime import CURSORS
from r2_cognitive_prepared_cut_runtime import rows_hash, schema_hash, E, G, O, R, RECEIPT, digest


def invoke(args):
    p = subprocess.run(args, capture_output=True, text=True, timeout=180)
    assert p.returncode == 0, (args, p.returncode, p.stdout, p.stderr)
    return p.stdout.strip()


def check_cut(source, target, schema, base):
    head, n = source.execute(f"SELECT COALESCE(max(sequence),0),count(*) FROM {E}").fetchone()
    assert head == n and source.execute(f"SELECT count(*) FROM {O}").fetchone() == (0,)
    seals = {0: base}
    tail = 0
    for first, last, seal in source.execute(f"SELECT first,last,digest FROM {G} ORDER BY first"):
        assert first == tail + 1
        events = source.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM {E} WHERE sequence BETWEEN ? AND ? ORDER BY sequence", (first, last)).fetchall()
        spans = source.execute(f"SELECT first,last FROM {R} WHERE first BETWEEN ? AND ? ORDER BY first", (first, last)).fetchall()
        assert seal == digest(events, spans)
        tail = last
        seals[last] = seal
    assert tail == head
    for i, db in enumerate((source, target)):
        assert db.execute(f"SELECT after_id,digest FROM {CURSORS[i]}").fetchone() == (head, seals[head])
    assert rows_hash(source, schema) == rows_hash(target, schema)
    tail = 0
    for first, last, prior, seal in target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first"):
        assert (first, prior, seal) == (tail + 1, seals[tail], seals[last])
        tail = last
    assert tail == head


def exercise(binary, seed, receipt, kind, journal, stale, replay_binary=None):
    with tempfile.TemporaryDirectory(prefix="r2-prepared-knowledge-") as directory:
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
            quota = work.execute("SELECT q1,q2,q3,q4,q5 FROM ci_workspace_meta").fetchone()
            args = [binary, str(manifest), str(native_dir), str(work_path), str(queue_path),
                    str(split / "episodic.db"), str(split / "knowledge.db"), str(native_path)]
            schema = schema_hash(source)
            base = rows_hash(source, schema)
            assert work.execute("SELECT kind,state FROM ci_concept_knowledge_intent WHERE receipt=?", (receipt,)).fetchone() == (1 if kind == "reaffirm" else 2, 1)
            retained = work.execute("SELECT generation,native_id,observation,revision,digest FROM ci_concept_reasoning_source WHERE receipt=? ORDER BY slot", (receipt,)).fetchall()
            assert retained
            expanded = work.execute("SELECT operation_digest,source_count FROM ci_cumulative_manifest WHERE receipt=?", (receipt,)).fetchone()
            assert bool(expanded) == (kind == "cumulative")
            total = expanded[1] if expanded else len(retained)
            before_basis = target.execute("SELECT count(*) FROM ci_basis_reaffirmation").fetchone()[0]

            def stored_result():
                return target.execute("SELECT id,basis FROM ci_knowledge_result WHERE workspace=? AND receipt=?", (delivery.identity()[0], receipt)).fetchone()

            assert stored_result() is None

            def native_bytes():
                return tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None
                             for p in (native_path, Path(str(native_path) + "-wal")))

            def change_native():
                if expanded:
                    event = work.execute("SELECT s.native_id FROM ci_cumulative_manifest_source s JOIN ci_cumulative_manifest m ON m.id=s.manifest WHERE m.receipt=? AND s.owner=2 ORDER BY s.ordinal LIMIT 1", (receipt,)).fetchone()[0]
                else:
                    event = retained[0][1]
                assert native.execute("UPDATE r2_log_pending_conversations SET user_text='changed original fixture premise' WHERE event_id=?", (event,)).rowcount == 1
                native.commit()

            def call(mode, status, state, stored, has_result, expected_reads=None, expected_commits=None):
                for db in (*dbs, native):
                    db.commit()
                original = native_bytes(), marker.read_bytes(), manifest.read_bytes()
                v = tuple(map(int, invoke([*args, mode, str(receipt), *map(str, quota)]).split(":")))
                assert len(v) == 8 and v[:3] == (status, receipt, state), (kind, journal, mode, v)
                assert original == (native_bytes(), marker.read_bytes(), manifest.read_bytes())
                assert work.execute("SELECT state FROM ci_concept_knowledge_intent WHERE receipt=?", (receipt,)).fetchone() == (stored,)
                result = stored_result()
                assert bool(result) == has_result
                assert target.execute("SELECT count(*) FROM ci_basis_reaffirmation").fetchone()[0] == before_basis + int(has_result and kind == "reaffirm")
                if has_result:
                    saved = target.execute("SELECT r.generation,r.native_id,s.observation,s.revision,s.digest FROM ci_knowledge_result_source s JOIN ci_ref r ON r.id=s.source WHERE s.result=? ORDER BY s.slot", (result[0],)).fetchall()
                    assert saved == retained
                    saved_manifest = target.execute("SELECT operation_digest,source_count FROM ci_cumulative_manifest WHERE workspace=? AND receipt=?", (delivery.identity()[0], receipt)).fetchone()
                    assert saved_manifest == expanded
                if status == 1 and state == 2:
                    assert v[3:5] == (result[0], result[1] or 0)
                else:
                    assert v[3:5] == (0, 0)
                if expected_reads is not None:
                    assert v[6] == expected_reads, (kind, journal, mode, v)
                if expected_commits is not None:
                    assert v[7] == expected_commits, (kind, journal, mode, v)
                check_cut(source, target, schema, base)
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                return result

            def replay(mode, status, state, stored, result):
                # This is the independent original-operation reader and ACK,
                # not the knowledge-lane wrapper that also performs delivery.
                for db in (*dbs, native):
                    db.commit()
                snapshots = [list(db.iterdump()) for db in dbs]
                original = native_bytes(), marker.read_bytes(), manifest.read_bytes()
                output = invoke([replay_binary, *args[1:-1], mode, str(receipt), *map(str, quota)])
                assert output == "replay:" + ":".join(map(str, (status, state, *(result or (0, 0))))), (kind, journal, mode, output)
                assert original == (native_bytes(), marker.read_bytes(), manifest.read_bytes())
                assert work.execute("SELECT state FROM ci_concept_knowledge_intent WHERE receipt=?", (receipt,)).fetchone() == (stored,)
                assert snapshots[:2] == [list(db.iterdump()) for db in dbs[:2]]
                assert snapshots[3] == list(queue.iterdump())
                if stored == state:
                    assert snapshots[2] == list(work.iterdump())
                if result:
                    saved = stored_result()
                    assert result == (saved[0], saved[1] or 0)
                check_cut(source, target, schema, base)
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()

            if replay_binary:
                replay("normal", 0, 1, 1, None)
                replay("wrong-operation", -1, 1, 1, None)
            retained_dump=[list(db.iterdump()) for db in dbs]
            call("recover-next", 4, 1, 1, False, 0)
            call("recover-active", 4, 1, 1, False, 0)
            assert retained_dump==[list(db.iterdump()) for db in dbs]
            if stale:
                change_native()
                call("normal", 1, 3, 3, False)
                return 3 + (2 if replay_binary else 0)
            call("yield", 3, 1, 1, False, 0)
            call("publish-deny", -1, 1, 1, False, 2 * total, 2)
            committed = call("ack-deny", 4, 1, 1, True, 2 * total)
            change_native()
            if replay_binary:
                result = (committed[0], committed[1] or 0)
                replay("wrong-operation", -1, 1, 1, None)
                replay("ack-deny", -1, 1, 1, None)
                replay("normal", 1, 1, 2, result)
                replay("normal", 1, 2, 2, result)
            assert call("normal", 1, 2, 2, True, 0) == committed
            assert call("normal", 1, 2, 2, True, 0) == committed
            return 7 + (6 if replay_binary else 0)


def run(binary, bounded_seed, cumulative_seed, replay_binary=None):
    checks = 0
    for kind in ("reaffirm", "adopt", "cumulative"):
        with tempfile.TemporaryDirectory(prefix=f"r2-original-{kind}-") as directory:
            seed = Path(directory)
            builder = cumulative_seed if kind == "cumulative" else bounded_seed
            receipt = int(invoke([builder, f"--seed-prepared-{kind}", str(seed)]).splitlines()[-1])
            for journal in ("DELETE", "WAL"):
                for stale in (False, True):
                    checks += exercise(binary, seed, receipt, kind, journal, stale, replay_binary)
    print(f"full prepared original knowledge delivery: {checks}/{checks} passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    parser.add_argument("--bounded-seed", required=True)
    parser.add_argument("--cumulative-seed", required=True)
    parser.add_argument("--replay-binary", help="also exercise direct original-operation replay")
    a = parser.parse_args()
    run(a.binary, a.bounded_seed, a.cumulative_seed, a.replay_binary)
