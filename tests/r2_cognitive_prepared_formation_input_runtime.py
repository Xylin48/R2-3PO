"""Prepared formation inputs with existing validators and actual SQLite native reads."""
import hashlib
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import CURSORS
from r2_cognitive_prepared_cut_runtime import rows_hash, E, G, O, R, RECEIPT, digest
from r2_cognitive_prepared_evidence_runtime import prepare_roles
from r2_cognitive_prepared_native_evidence_runtime import seed_native, GEN


def run(binary):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-formation-input-") as tmp:
            root = Path(tmp)
            paths, dbs, manifest, schema, base = prepare_roles(binary, root, journal)
            source, target = dbs
            native_path = root / "native.db"
            native = sqlite3.connect(native_path)
            seed_native(native, journal)
            native.execute("INSERT INTO r2_log_events SELECT 3,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved FROM r2_log_events WHERE id=9")
            native.execute("INSERT INTO r2_log_pending_conversations VALUES(3,'prior text','prior reply')")
            head = a = b = 0
            def native_bytes():
                return tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None
                             for p in (native_path, Path(str(native_path) + "-wal")))
            def check(mode, expected, delta=0, cut=None):
                nonlocal checks, head, a, b
                native.commit()
                before = native_bytes()
                p = subprocess.run([binary, str(manifest), *map(str, paths), str(native_path), mode], capture_output=True, text=True, timeout=15)
                assert p.returncode == 0, (journal, mode, p.returncode, p.stdout, p.stderr)
                assert tuple(map(int, p.stdout.strip().split(":"))) == expected, (journal, mode, p.stdout, expected)
                assert native_bytes() == before, "native main/WAL bytes changed"
                head += delta
                if cut == "replay":
                    b = head
                elif cut != "pending" and cut != "unchanged":
                    a = b = head
                assert source.execute(f"SELECT COALESCE(max(sequence),0),count(*) FROM {E}").fetchone() == (head, head)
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
                for i, (db, pos) in enumerate(zip(dbs, (a, b))):
                    assert db.execute(f"SELECT after_id,digest FROM {CURSORS[i]}").fetchone() == (pos, seals[pos])
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                tail = 0
                for first, last, prior, seal in target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first"):
                    assert (first, prior, seal) == (tail + 1, seals[tail], seals[last])
                    tail = last
                assert tail == b
                if a == b == head:
                    assert rows_hash(source, schema) == rows_hash(target, schema)
                assert target.execute("SELECT count(*) FROM ci_test_outcome").fetchone() == (0,)
                checks += 1
            def result(status=0, reads=0, yields=0, length1=0, length2=0, obs1=0, obs2=0, rev1=0, rev2=0, first=0, last=0):
                return status, reads, yields, length1, length2, obs1, obs2, rev1, rev2, first, last
            for mode in ("wrong-queue", "wrong-target", "decided", "bad-endpoints"):
                check(mode, result(-1))
            for mode, status in (("read-normal", 0), ("read-retry", 1), ("read-deny", -1), ("read-commit", -1), ("read-pragma", -1)):
                check(mode, result(status, 1))
            check("yield1", result(4, 0, 1))
            check("source-deny", result(-1, 2, 1))
            check("yield2", result(4, 2, 2), 3)
            check("yield3", result(4, 4, 3), 5)
            check("normal", result(0, 4, 3, 10, 12, 3, 2, 1, 1), 4)
            check("competing", result(1, 4, 3), 5)
            check("normal", result(0, 4, 3, 10, 12, 6, 4, 3, 1), 4)
            native.execute("UPDATE r2_log_pending_conversations SET user_text='updated prior' WHERE event_id=3")
            check("normal", result(0, 4, 3, 13, 12, 7, 5, 4, 1), 4)
            native.execute("INSERT INTO r2_log_conversations VALUES(18,9,'different user','fixture reply')")
            check("normal", result(2, 4, 2), 4)
            native.execute("DELETE FROM r2_log_conversations")
            native.execute("UPDATE r2_log_pending_conversations SET user_text=CAST(x'c080' AS TEXT) WHERE event_id=9")
            check("normal", result(2, 4, 2), 4)
            native.execute("UPDATE r2_log_pending_conversations SET user_text=? WHERE event_id=9", ("a" * 1537,))
            check("normal", result(3, 4, 2), 4)
            native.execute("UPDATE r2_log_pending_conversations SET user_text='fixture user' WHERE event_id=9")
            native.execute("DELETE FROM r2_log_events WHERE id=9")
            check("normal", result(2, 4, 2), 4)
            native.execute("UPDATE r2_ci_store_identity SET generation=?", (b"z" * 16,))
            check("normal", result(2, 1, 1), 1)
            native.execute("UPDATE r2_ci_store_identity SET generation=?", (GEN,))
            native.execute("ALTER TABLE r2_log_conversations RENAME TO inaccessible")
            check("normal", result(1, 1, 1), 1)
            native.execute("ALTER TABLE inaccessible RENAME TO r2_log_conversations")
            check("project-deny", result(1, 2, 1), 2, cut="pending")
            check("normal", result(1, 0, 1), cut="unchanged")
            check("read-normal", result(-1), cut="unchanged")
            check("recover", result(1, first=head-1, last=head), cut="replay")
            check("normal", result(1, 0, 1), cut="unchanged")
            check("recover", result(3, first=head-1, last=head))
            check("read-normal", result(0, 1))
            for db in dbs:
                assert "updated prior" not in "\n".join(db.iterdump())
                db.close()
            native.close()
    print(f"prepared formation input: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
