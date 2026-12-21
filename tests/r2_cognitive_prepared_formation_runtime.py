"""Selected formation offer -> actual native reads -> original C publication and queue ACK."""
import hashlib
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import TOKENS, CURSORS
from r2_cognitive_prepared_cut_runtime import rows_hash, E, G, O, R, RECEIPT, digest
from r2_cognitive_prepared_evidence_runtime import prepare_roles
from r2_cognitive_prepared_native_evidence_runtime import seed_native, GEN


def run(binary):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-formation-") as tmp:
            root = Path(tmp)
            original = root / "formation-template.db"
            subprocess.run([binary, "seed", str(original)], check=True)
            with sqlite3.connect(original) as template:
                knowledge_sql = [sql for sql, in template.execute("SELECT sql FROM sqlite_schema WHERE sql IS NOT NULL AND (tbl_name GLOB 'ci_candidate*' OR tbl_name GLOB 'ci_formation*' OR tbl_name GLOB 'ci_cue*') ORDER BY CASE type WHEN 'table' THEN 0 WHEN 'index' THEN 1 ELSE 2 END,rowid")]
            template.close()
            paths, dbs, manifest, schema, base = prepare_roles(binary, root, journal, knowledge_sql)
            source, target = dbs
            queue_path, work_path = root / "queue.db", root / "work.db"
            subprocess.run([binary, "seed-queue", str(original), str(queue_path)], check=True)
            queue, work = sqlite3.connect(queue_path), sqlite3.connect(work_path)
            queue.execute(f"PRAGMA journal_mode={journal}")
            work.execute(f"PRAGMA journal_mode={journal}")
            work.executescript("PRAGMA application_id=1379021655;PRAGMA user_version=1;CREATE TABLE ci_workspace_meta(id INTEGER PRIMARY KEY,store BLOB,generation INTEGER,next_id INTEGER,q1 INTEGER,q2 INTEGER,q3 INTEGER,q4 INTEGER,q5 INTEGER);CREATE TABLE ci_delivery(id INTEGER PRIMARY KEY,target BLOB,journal BLOB,done INTEGER,active INTEGER,through_id INTEGER,after_id INTEGER);")
            work.execute("INSERT INTO ci_workspace_meta VALUES(1,?,0,1,2,2,2,2,2)", (TOKENS[0],))
            work.execute("INSERT INTO ci_delivery VALUES(1,?,?,0,0,0,0)", TOKENS[2:4])
            work.commit()
            native_dir = root / "native"
            native_dir.mkdir()
            native_path = native_dir / "native.db"
            native = sqlite3.connect(native_path)
            seed_native(native, journal)
            for turn in (3, 12, 15, 18, 21, 24, 27, 30, 33, 36):
                native.execute("INSERT INTO r2_log_events SELECT ?,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved FROM r2_log_events WHERE id=9", (turn,))
                native.execute("INSERT INTO r2_log_pending_conversations VALUES(?,'fixture user','fixture reply')", (turn,))
            def native_bytes():
                return tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None for p in (native_path, Path(str(native_path)+"-wal")))
            def counts():
                return tuple(target.execute(f"SELECT count(*) FROM {name}").fetchone()[0] for name in ("ci_candidate", "ci_formation_result", "ci_cue_event", "ci_candidate_cue"))
            def check(mode, identity, status, reads=0, model=0, candidate=0, admitted=0, unchanged=False, pending=False):
                nonlocal checks
                for db in (*dbs, queue, work, native):
                    db.commit()
                before = native_bytes()
                head_before = source.execute(f"SELECT COALESCE(max(sequence),0) FROM {E}").fetchone()[0]
                p = subprocess.run([binary, str(manifest), str(native_dir), str(work_path), str(queue_path), *map(str, paths), str(native_path), mode, str(identity)], capture_output=True, text=True, timeout=20)
                assert p.returncode == 0, (journal, mode, identity, p.returncode, p.stdout, p.stderr)
                value = tuple(map(int, p.stdout.strip().split(":")))
                assert value[:3] == (status, reads, model) and value[5] == candidate and (admitted is None or value[-1] == admitted), (journal, mode, identity, value, (status, reads, model, candidate, admitted))
                if mode == "admit":
                    assert value[-1] > 0 and queue.execute("SELECT generation,prior_id,turn_id FROM ci_formation_offer WHERE id=?", (value[-1],)).fetchone() == (GEN, 3, identity)
                if mode != "changed":
                    assert native_bytes() == before, "native main/WAL bytes changed"
                if status == 2 and mode not in ("recover", "admit"):
                    assert value[6] > 0 and value[7] > 0
                    if model:
                        assert value[3:5] == value[6:8]
                    receipt = target.execute("SELECT prior_observation,turn_observation,candidate FROM ci_formation_result WHERE queue=? AND offer=?", (TOKENS[1], identity)).fetchone()
                    assert receipt == (*value[6:8], candidate or None)
                    assert queue.execute("SELECT state,candidate FROM ci_formation_offer WHERE id=?", (identity,)).fetchone() == (2, candidate or None)
                if status == 8:
                    assert value[5:8] == (0, 0, 0)
                    assert queue.execute("SELECT state,candidate FROM ci_formation_offer WHERE id=?", (identity,)).fetchone() == (1, None)
                    assert target.execute("SELECT count(*) FROM ci_formation_result WHERE queue=? AND offer=?", (TOKENS[1], identity)).fetchone() == (1,)
                head, count = source.execute(f"SELECT COALESCE(max(sequence),0),count(*) FROM {E}").fetchone()
                assert head == count and (not unchanged or head == head_before)
                assert source.execute(f"SELECT count(*) FROM {O}").fetchone() == (0,)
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
                cuts = []
                for i, db in enumerate(dbs):
                    cut, seal = db.execute(f"SELECT after_id,digest FROM {CURSORS[i]}").fetchone()
                    assert seal == seals[cut]
                    cuts.append(cut)
                if not pending:
                    assert cuts == [head, head]
                    assert rows_hash(source, schema) == rows_hash(target, schema)
                else:
                    assert cuts[0] < head and cuts[0] <= cuts[1] <= head
                tail = 0
                for first, last, prior, seal in target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first"):
                    assert (first, prior, seal) == (tail + 1, seals[tail], seals[last])
                    tail = last
                assert tail == cuts[1]
                for db in (*dbs, queue, work):
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                assert counts()[1] == counts()[2], "formation event stream diverged from receipts"
                checks += 1
                return value
            offer1 = check("admit", 9, 0, admitted=None, unchanged=True)[-1]
            check("admit", 9, 0, admitted=offer1, unchanged=True)
            check("visit", 999, 0, unchanged=True)
            check("cycle", offer1, 2, 8, 1, 1)
            assert counts() == (1, 1, 1, 0)
            check("cycle", offer1, 2, candidate=1, unchanged=True)
            assert counts() == (1, 1, 1, 0)
            offer2 = check("admit", 12, 0, admitted=None, unchanged=True)[-1]
            check("null", offer2, 2, 8, 1)
            assert counts() == (1, 2, 2, 1)
            check("cycle", offer2, 2, unchanged=True)
            assert counts() == (1, 2, 2, 1)
            offer3 = check("admit", 15, 0, admitted=None, unchanged=True)[-1]
            check("ack-deny", offer3, 8, 8, 1)
            assert counts()[:3] == (2, 3, 3)
            saved = counts()
            check("cycle", offer3, 2, candidate=2, unchanged=True)
            check("cycle", offer3, 2, candidate=2, unchanged=True)
            assert counts() == saved
            offer4 = check("admit", 18, 0, admitted=None, unchanged=True)[-1]
            queue.execute("CREATE TRIGGER test_block BEFORE UPDATE ON ci_formation_offer BEGIN SELECT RAISE(ABORT,'test queue interruption'); END")
            check("cycle", offer4, 8, 8, 1)
            saved = counts()
            check("cycle", offer4, -1, unchanged=True)
            queue.execute("DROP TRIGGER test_block")
            check("cycle", offer4, 2, candidate=3, unchanged=True)
            assert counts() == saved
            offer5 = check("admit", 21, 0, admitted=None, unchanged=True)[-1]
            saved = counts()
            check("pub-deny", offer5, -1, 8, 1)
            assert counts() == saved
            assert queue.execute("SELECT state FROM ci_formation_offer WHERE id=?", (offer5,)).fetchone() == (1,)
            check("cycle", offer5, 2, 8, 1, 4)
            offer6 = check("admit", 24, 0, admitted=None, unchanged=True)[-1]
            saved = counts()
            check("digest-fork", offer6, 7, 8, 1)
            assert counts() == saved
            check("changed", offer6, 7, 8, 1)
            assert counts() == saved
            check("cycle", offer6, 2, 8, 1, 5)
            offer7 = check("admit", 27, 0, admitted=None, unchanged=True)[-1]
            saved = counts()
            check("invalid-decision", offer7, -1, 4, 1)
            check("yield", offer7, 6, 2)
            check("visit", offer7, 1, 4)
            assert counts() == saved
            offer8 = check("admit", 99, 0, admitted=None, unchanged=True)[-1]
            check("visit", offer8, 4, 4)
            offer9 = check("admit", 30, 0, admitted=None, unchanged=True)[-1]
            native.execute("UPDATE r2_log_pending_conversations SET user_text=? WHERE event_id=30", ("a"*1537,))
            check("visit", offer9, 5, 4)
            offer10 = check("admit", 33, 0, admitted=None, unchanged=True)[-1]
            native.execute("UPDATE r2_ci_store_identity SET generation=?", (b"z"*16,))
            check("visit", offer10, 4, 1)
            native.execute("UPDATE r2_ci_store_identity SET generation=?", (GEN,))
            native.execute("ALTER TABLE r2_log_conversations RENAME TO unavailable")
            check("visit", offer10, 3, 1)
            native.execute("ALTER TABLE unavailable RENAME TO r2_log_conversations")
            queue.execute("UPDATE ci_formation_offer SET state=2 WHERE id=?", (offer10,))
            check("cycle", offer10, -1, unchanged=True)
            queue.execute("UPDATE ci_formation_offer SET state=1 WHERE id=?", (offer10,))
            check("project-deny", offer10, 3, 2, pending=True)
            check("cycle", offer10, 3, unchanged=True, pending=True)
            check("recover", offer10, 1, unchanged=True, pending=True)
            check("recover", offer10, 3, unchanged=True)
            check("cycle", offer10, 2, 8, 1, 6)
            queue.execute("UPDATE ci_queue_meta SET token=?", (b"z"*16,))
            check("cycle", offer1, -2, unchanged=True)
            queue.execute("UPDATE ci_queue_meta SET token=?", (TOKENS[1],))
            queue.execute("UPDATE ci_formation_offer SET candidate=99 WHERE id=?", (offer1,))
            check("cycle", offer1, -1, unchanged=True)
            queue.execute("UPDATE ci_formation_offer SET candidate=1 WHERE id=?", (offer1,))
            check("cycle", offer1, 2, candidate=1, unchanged=True)
            assert target.execute("SELECT count(*) FROM ci_candidate_evidence").fetchone() == (0,)
            for db in (*dbs, queue, work):
                assert "changed fixture" not in "\n".join(db.iterdump())
                db.close()
            native.close()
    print(f"prepared formation cycle: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
