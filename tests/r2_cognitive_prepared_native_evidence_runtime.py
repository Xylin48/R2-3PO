"""Prepared evidence through the real SQLite owner reader, not the complete core."""
import hashlib
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import CURSORS
from r2_cognitive_prepared_cut_runtime import rows_hash, E, G, O, R, RECEIPT, digest
from r2_cognitive_prepared_evidence_runtime import prepare_roles

GEN = b"q" * 16


def fingerprint(owner, fields):
    def u64(n):
        return struct.pack(">Q", n & ((1 << 64) - 1))
    h = hashlib.sha256(u64(1) + GEN + u64(owner) + u64(9) + u64(len(fields)))
    for value in fields:
        if value is None:
            h.update(u64(0))
        elif type(value) is int:
            h.update(u64(1) + u64(value))
        elif type(value) is float:
            h.update(u64(2) + struct.pack(">d", value))
        else:
            data = value.encode("utf-8") if type(value) is str else value
            h.update(u64(3 if type(value) is str else 4) + u64(len(data)) + data)
    return h.digest()


def seed_native(db, journal):
    db.execute(f"PRAGMA journal_mode={journal}")
    db.executescript("""
        CREATE TABLE r2_ci_store_identity(id INTEGER PRIMARY KEY,generation BLOB);
        CREATE TABLE memories(id INTEGER PRIMARY KEY,memory TEXT,category TEXT,created_at TEXT,updated_at TEXT);
        CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,utc_time TEXT,local_time TEXT,monotonic_ms INTEGER,session_id TEXT,
            category TEXT,event_type TEXT,summary TEXT,details,source TEXT,related_event_id INTEGER,memory_saved INTEGER);
        CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY,event_id INTEGER,user_text TEXT,assistant_text TEXT);
        CREATE TABLE r2_log_pending_conversations(event_id INTEGER,user_text TEXT,assistant_text TEXT);
        CREATE TABLE diary_entries(id INTEGER PRIMARY KEY,entry TEXT,created_at TEXT);
        CREATE TABLE r2_diary_entry_links(diary_entry_id INTEGER,log_event_id INTEGER,relationship TEXT,linked_at TEXT,memory_indexed INTEGER);
        CREATE TABLE r2_diary_pending_reflections(diary_entry_id INTEGER,speech_count INTEGER);
        CREATE TABLE r2_diary_pending_reflection_tool(diary_entry_id INTEGER,result TEXT);
        CREATE TABLE r2_diary_pending_mirrors(diary_entry_id INTEGER);
        CREATE TABLE r2_visual_experiences(id INTEGER PRIMARY KEY,created_utc TEXT,source TEXT,image_path TEXT,model TEXT,prompt TEXT,
            description TEXT,width INTEGER,height INTEGER,frame_number INTEGER,frame_timestamp REAL,life_log_event_id INTEGER);
        CREATE TABLE r2_sensory_journal(event_id INTEGER PRIMARY KEY,journal_kind TEXT,indexed_utc TEXT);
        CREATE TABLE r2_sensory_journal_diary_links(event_id INTEGER,diary_entry_id INTEGER,linked_utc TEXT);
        CREATE TABLE r2_sensory_journal_reflection_links(event_id INTEGER,diary_entry_id INTEGER);
        CREATE TABLE r2_log_links(id INTEGER PRIMARY KEY,from_event_id INTEGER,to_event_id INTEGER,relationship TEXT,notes TEXT,created_utc TEXT);
        CREATE TABLE r2_log_activity_sessions(id INTEGER PRIMARY KEY,activity_key TEXT,activity_name TEXT,started_utc TEXT,started_local TEXT,
            started_epoch INTEGER,start_monotonic_ms INTEGER,ended_utc TEXT,ended_local TEXT,ended_epoch INTEGER,duration_ms INTEGER,
            last_verified_state TEXT,stop_reason TEXT,start_event_id INTEGER,end_event_id INTEGER,status TEXT);
    """)
    db.execute("INSERT INTO r2_ci_store_identity VALUES(1,?)", (GEN,))
    memory = ("fixture café", "category", "created", None)
    turn = ("utc", "local", 99, "session", "conversation", "conversation_turn", "preview", b"\x00\x01", "fixture", None, 0)
    diary = ("fixture diary", "created")
    visual = ("utc", "camera", "/fixture/frame", "model", "prompt", "fixture visual", 320, 240, 1, 0.125, 9)
    sensory = ("conversation", "indexed")
    edge = (3, 9, "related", "fixture edge", "utc")
    activity = ("key", "fixture activity", "utc", "local", 123, 25, None, None, None, None, "observed", None, 9, None, "open")
    def insert(table, fields):
        db.execute(f"INSERT INTO {table} VALUES({','.join('?' for _ in range(len(fields)+1))})", (9, *fields))
    for table, fields in zip(("memories", "r2_log_events", "diary_entries", "r2_visual_experiences", "r2_sensory_journal", "r2_log_links", "r2_log_activity_sessions"),
                             (memory, turn, diary, visual, sensory, edge, activity)):
        insert(table, fields)
    db.execute("INSERT INTO r2_log_pending_conversations VALUES(9,'fixture user','fixture reply')")
    db.execute("INSERT INTO r2_diary_entry_links VALUES(9,9,'reflection','linked',1)")
    db.execute("INSERT INTO r2_diary_pending_reflections VALUES(9,2)")
    db.execute("INSERT INTO r2_diary_pending_reflection_tool VALUES(9,'fixture tool')")
    db.execute("INSERT INTO r2_diary_pending_mirrors VALUES(9)")
    db.execute("INSERT INTO r2_sensory_journal_diary_links VALUES(9,9,'linked')")
    db.execute("INSERT INTO r2_sensory_journal_reflection_links VALUES(9,9)")
    db.commit()
    return {1: memory, 2: (*turn, None, None, None, "fixture user", "fixture reply"),
            3: (*diary, 9, "reflection", "linked", 1, 2, "fixture tool", 9), 4: visual,
            5: (*sensory, 9, "linked", 9), 6: edge, 7: (*activity, 1)}


def run(binary):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-native-evidence-") as tmp:
            root = Path(tmp)
            paths, dbs, manifest, schema, base = prepare_roles(binary, root, journal)
            source, target = dbs
            native_path = root / "native.db"
            native = sqlite3.connect(native_path)
            fields = seed_native(native, journal)
            head = a = b = 0
            def native_bytes():
                return tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None
                             for p in (native_path, Path(str(native_path) + "-wal")))
            def check(mode, owner, expected, delta=0, digest_value=None, allocate=None, cut=None):
                nonlocal checks, head, a, b
                native.commit()
                before = native_bytes()
                if allocate is None:
                    allocate = int(owner < 7)
                p = subprocess.run([binary, str(manifest), *map(str, paths), str(native_path), mode, str(owner), str(allocate)],
                                   capture_output=True, text=True, timeout=15)
                assert p.returncode == 0, (journal, mode, owner, p.returncode, p.stdout, p.stderr)
                vals = p.stdout.strip().split(":")
                assert tuple(map(int, vals[:-1])) == expected, (journal, mode, owner, p.stdout, expected)
                assert bytes.fromhex(vals[-1]) == (digest_value or bytes(32)), (journal, mode, owner, vals[-1])
                assert native_bytes() == before, "native main/WAL bytes changed during read"
                head += delta
                if cut == "pending":
                    pass
                elif cut == "replay":
                    b = head
                elif cut == "unchanged":
                    pass
                else:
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
                checks += 1
            def result(status=0, reads=0, resolution=0, has=0, obs=0, revobs=0, rev=0, ref=0, payload=0, turn=0, first=0, last=0):
                return status, reads, resolution, has, obs, revobs, rev, ref, payload, turn, first, last
            for owner in range(1, 8):
                check("normal", owner, result(0, 2, 1, 1, 1, 1, 1, owner if owner < 7 else 0, 1, int(owner == 2)),
                      3 if owner < 7 else 2, fingerprint(owner, fields[owner]))
            assert source.execute("SELECT count(*) FROM ci_ref").fetchone() == (6,)
            original = fingerprint(2, fields[2])
            check("normal", 2, result(0, 2, 1, 1, 2, 2, 1, 2, 1, 1), 2, original)
            native.execute("INSERT INTO r2_log_conversations VALUES(18,9,'fixture user','fixture reply')")
            native.execute("DELETE FROM r2_log_pending_conversations")
            fields[2] = (*fields[2][:11], 18, "fixture user", "fixture reply", None, None)
            archived = fingerprint(2, fields[2])
            check("normal", 2, result(0, 2, 1, 1, 3, 3, 2, 2, 1, 1), 2, archived)
            native.execute("UPDATE r2_log_conversations SET user_text='fixture corrected'")
            fields[2] = (*fields[2][:12], "fixture corrected", *fields[2][13:])
            corrected = fingerprint(2, fields[2])
            check("normal", 2, result(0, 2, 1, 1, 4, 4, 3, 2, 1, 1), 2, corrected)
            native.execute("INSERT INTO r2_log_pending_conversations VALUES(9,'different user','fixture reply')")
            fields[2] = (*fields[2][:14], "different user", "fixture reply")
            conflict = fingerprint(2, fields[2])
            check("normal", 2, result(0, 2, 1, 1, 5, 5, 4, 2, 1, 0), 2, conflict)
            native.execute("INSERT INTO r2_log_pending_conversations VALUES(9,'duplicate','fixture reply')")
            check("normal", 2, result(0, 2, 5, 1, 6, 6, 4), 2, conflict)
            native.execute("DELETE FROM r2_log_pending_conversations")
            native.execute("UPDATE r2_log_events SET details=zeroblob(8388608)")
            check("normal", 2, result(0, 2, 5, 1, 7, 7, 4), 2, conflict)
            native.execute("UPDATE r2_log_events SET details=?", (b"\x00\x01",))
            native.execute("UPDATE r2_ci_store_identity SET generation=?", (b"z" * 16,))
            check("normal", 2, result(0, 1, 4, 0, 8), 1)
            native.execute("UPDATE r2_ci_store_identity SET generation=?", (GEN,))
            native.execute("ALTER TABLE r2_log_conversations RENAME TO inaccessible")
            check("normal", 2, result(0, 1, 5, 0, 9), 1)
            native.execute("ALTER TABLE inaccessible RENAME TO r2_log_conversations")
            native.execute("DROP TABLE r2_ci_store_identity")
            check("normal", 2, result(0, 1, 3, 0, 10), 1)
            native.execute("CREATE TABLE r2_ci_store_identity(id INTEGER PRIMARY KEY,generation BLOB)")
            native.execute("INSERT INTO r2_ci_store_identity VALUES(1,?)", (GEN,))
            native.execute("DELETE FROM r2_log_events")
            check("normal", 2, result(0, 2, 2, 1, 11, 8, 5), 2)
            assert source.execute("SELECT count(*) FROM ci_ref WHERE owner=2").fetchone() == (1,)
            # Committed owner/revision observations and exact reference are
            # not repeated during recovery of the independent projection.
            check("source-deny", 1, result(-1, 2), cut="unchanged")
            check("project-deny", 1, result(3, 2), 2, cut="pending")
            check("normal", 1, result(2), cut="unchanged")
            check("recover", 1, result(1, first=head-1, last=head), cut="replay")
            check("recover", 1, result(3, first=head-1, last=head))
            check("ack-deny", 1, result(3, 2), 2, cut="replay")
            check("recover", 1, result(3, first=head-1, last=head))
            check("normal", 1, result(0, 2, 1, 1, 4, 4, 1, 1, 1), 2, fingerprint(1, fields[1]))
            check("recover", 1, result())
            for db in dbs:
                assert "fixture café" not in "\n".join(db.iterdump())
                assert "fixture corrected" not in "\n".join(db.iterdump())
                db.close()
            native.close()
    print(f"prepared native SQLite evidence: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
