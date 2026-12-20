"""Finite formation visits, exact terminal disposition, and bounded recovery."""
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


def run(binary, formation):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-formation-lane-") as tmp:
            root = Path(tmp)
            original = root / "formation-template.db"
            subprocess.run([formation, "seed", str(original)], check=True)
            with sqlite3.connect(original) as template:
                knowledge_sql = [sql for sql, in template.execute("SELECT sql FROM sqlite_schema WHERE sql IS NOT NULL AND (tbl_name GLOB 'ci_candidate*' OR tbl_name GLOB 'ci_formation*' OR tbl_name GLOB 'ci_cue*') ORDER BY CASE type WHEN 'table' THEN 0 WHEN 'index' THEN 1 ELSE 2 END,rowid")]
            template.close()
            paths, dbs, manifest, schema, base = prepare_roles(formation, root, journal, knowledge_sql)
            source, target = dbs
            queue_path, work_path = root / "queue.db", root / "work.db"
            subprocess.run([formation, "seed-queue", str(original), str(queue_path)], check=True)
            queue, work = sqlite3.connect(queue_path), sqlite3.connect(work_path)
            queue.execute(f"PRAGMA journal_mode={journal}")
            work.execute(f"PRAGMA journal_mode={journal}")
            work.executescript("PRAGMA application_id=1379021655;PRAGMA user_version=1;CREATE TABLE ci_workspace_meta(id INTEGER PRIMARY KEY,store BLOB,generation INTEGER,next_id INTEGER,q1 INTEGER,q2 INTEGER,q3 INTEGER,q4 INTEGER,q5 INTEGER);CREATE TABLE ci_delivery(id INTEGER PRIMARY KEY,target BLOB,journal BLOB,done INTEGER,active INTEGER,through_id INTEGER,after_id INTEGER);")
            work.execute("INSERT INTO ci_workspace_meta VALUES(1,?,0,1,2,2,2,2,2)", (TOKENS[0],))
            work.execute("INSERT INTO ci_delivery VALUES(1,?,?,0,0,0,0)", TOKENS[2:4])
            native_dir = root / "native"
            native_dir.mkdir()
            native_path = native_dir / "native.db"
            native = sqlite3.connect(native_path)
            seed_native(native, journal)
            for turn in (3, 12, 15, 18, 21, 24, 27, 30):
                native.execute("INSERT INTO r2_log_events SELECT ?,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved FROM r2_log_events WHERE id=9", (turn,))
                native.execute("INSERT INTO r2_log_pending_conversations VALUES(?,'fixture user','fixture reply')", (turn,))
            native.execute("UPDATE r2_log_pending_conversations SET user_text=? WHERE event_id=15", ("x"*1537,))
            args = [str(manifest), str(native_dir), str(work_path), str(queue_path), *map(str, paths), str(native_path)]
            cursor = (0, 0)
            def call(exe, *argv):
                for db in (*dbs, queue, work, native):
                    db.commit()
                before = tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None for p in (native_path, Path(str(native_path)+"-wal")))
                p = subprocess.run([exe, *args, *map(str, argv)], capture_output=True, text=True, timeout=20)
                assert p.returncode == 0, (journal, argv, p.returncode, p.stdout, p.stderr)
                after = tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None for p in (native_path, Path(str(native_path)+"-wal")))
                assert before == after
                return tuple(map(int, p.stdout.strip().split(":")))
            def admit(turn):
                v = call(formation, "admit", turn)
                assert v[:3] == (0, 0, 0) and v[-1] > 0
                return v[-1]
            def verify(pending=False):
                head, count = source.execute(f"SELECT COALESCE(max(sequence),0),count(*) FROM {E}").fetchone()
                assert head == count and source.execute(f"SELECT count(*) FROM {O}").fetchone() == (0,)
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
                if pending:
                    assert cuts[0] < head and cuts[0] <= cuts[1] <= head
                else:
                    assert cuts == [head, head] and rows_hash(source, schema) == rows_hash(target, schema)
                tail = 0
                for first, last, prior, seal in target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first"):
                    assert (first, prior, seal) == (tail + 1, seals[tail], seals[last])
                    tail = last
                assert tail == cuts[1]
                for db in (*dbs, queue, work):
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                assert target.execute("SELECT count(*) FROM ci_formation_result").fetchone() == target.execute("SELECT count(*) FROM ci_cue_event").fetchone()
            def check(mode, expected, unavailable=0, pending=False, at=None):
                nonlocal cursor, checks
                v = call(binary, mode, *(cursor if at is None else at), unavailable)
                assert v == expected, (journal, mode, v, expected)
                if at is None:
                    cursor = v[1:3]
                verify(pending)
                checks += 1
            def expect(status, after=0, through=0, selected=0, visit=0, disposition=0, delivery=0, reads=0, input_id=0, candidate=0):
                return status, after, through, selected, visit, disposition, delivery, reads, input_id, candidate
            def disposition(id, state, candidate=None):
                assert queue.execute("SELECT state,candidate FROM ci_formation_offer WHERE id=?", (id,)).fetchone() == (state, candidate)
            check("normal", expect(0))
            a, b, c, d = (admit(turn) for turn in (9, 12, 99, 15))
            # A requested disposition is not evidence. Reject a new
            # terminal state without a native witness, even on a valid offer.
            check("terminal-obsolete", expect(-1, a, d), at=(a, d))
            disposition(a, 1)
            # A later negative observation supersedes the first exact
            # observation. It must be retried, not used to retire the offer.
            check("terminal-stale-witness", expect(0, c, d, reads=6), at=(c, d))
            disposition(c, 1)
            check("recover-select", expect(4))
            check("recover-read", expect(4, selected=a))
            check("yield1", expect(3))
            check("yield2", expect(3))
            check("yield5", expect(3, visit=6, reads=2))
            check("normal", expect(1, a, d, a, 3, reads=4), unavailable=9)
            disposition(a, 1)
            e = admit(18)
            # Malformed payload remains selected by identity and cannot pin the round.
            queue.execute("UPDATE ci_formation_offer SET prior_id=3.5 WHERE id=?", (b,))
            check("normal", expect(-1, b, d, b))
            queue.execute("UPDATE ci_formation_offer SET prior_id=3 WHERE id=?", (b,))
            check("queue-deny", expect(-1, c, d, c, 4, reads=4))
            disposition(c, 1)
            check("normal", expect(1, d, d, d, 5, 4, reads=4))
            disposition(d, 4)
            check("normal", expect(0))  # appended e excluded from old round
            check("normal", expect(1, a, e, a, 3, reads=4), unavailable=9)
            check("normal", expect(2, b, e, b, 1, reads=4, input_id=b))
            # Actual cycle commits knowledge but queue ACK is denied.
            v = call(formation, "ack-deny", b)
            assert v[:3] == (8, 8, 1)
            disposition(b, 1)
            check("normal", expect(1, c, e, c, 4, 3, reads=4))
            disposition(c, 3)
            check("normal", expect(2, e, e, e, 1, reads=4, input_id=e))
            check("normal", expect(0))
            check("terminal-wrong", expect(-1, b, e), at=(b, e))
            check("terminal-deny", expect(-1, b, e), at=(b, e))
            disposition(b, 1)
            check("terminal-obsolete", expect(1, b, e, disposition=2, candidate=1), at=(b, e))
            disposition(b, 2, 1)
            check("terminal-defer", expect(1, b, e, disposition=2, candidate=1), at=(b, e))
            check("terminal-obsolete", expect(1, c, e, disposition=3), at=(c, e))
            check("terminal-defer", expect(-1, c, e), at=(c, e))
            # Recover the actual knowledge commit via normal lane for a second offer.
            v = call(formation, "ack-deny", e)
            assert v[:3] == (8, 8, 1)
            check("normal", expect(1, a, e, a, 3, reads=4), unavailable=9)
            # The committed result takes precedence even at zero model capacity.
            check("capacity-0", expect(1, e, e, e, 2, 2, candidate=2))
            disposition(e, 2, 2)
            check("normal", expect(0))
            # Deliberate null proposal is also an exact receipt, never obsolete.
            f = admit(21)
            v = call(formation, "null", f)
            assert v[:3] == (2, 8, 1) and v[5] == 0
            check("terminal-obsolete", expect(1, f, f, disposition=2), at=(f, f))
            disposition(f, 2)
            # The source observation commits before the refused projection.
            # Leave the offer cursor unchanged until projection and source ACK
            # recover in separate units; the next visit retries the same offer.
            g = admit(24)
            check("project-deny", expect(4, selected=a, visit=8, reads=2), pending=True)
            check("yield2", expect(3), pending=True)
            check("project-deny", expect(-1, delivery=-1), pending=True)
            check("normal", expect(1, delivery=1), pending=True)
            check("source-deny", expect(-1, delivery=-1), pending=True)
            check("normal", expect(1, delivery=3))
            check("normal", expect(1, a, g, a, 3, reads=4), unavailable=9)
            check("normal", expect(2, g, g, g, 1, reads=4, input_id=g))
            check("normal", expect(0))
            # A pending offer becomes stale only through current-cut terminal ownership.
            native.execute("DELETE FROM r2_log_events WHERE id=9")
            check("normal", expect(1, a, g, a, 4, 3, reads=4))
            disposition(a, 3)
            # Context-size misses are neither observations nor terminal
            # native dispositions. The same fair round reaches the next
            # fitting pair, and a later source correction becomes eligible.
            h, i = admit(27), admit(30)
            native.execute("UPDATE r2_log_pending_conversations SET user_text=? WHERE event_id=27", ("x"*1000,))
            def capacity_image():
                return (source.execute(f"SELECT COALESCE(max(sequence),0) FROM {E}").fetchone(),
                        rows_hash(source, schema), rows_hash(target, schema),
                        queue.execute("SELECT id,state,candidate FROM ci_formation_offer ORDER BY id").fetchall())
            old = capacity_image()
            for _ in range(2):
                check("capacity-256", expect(5, h, i, h, 9, reads=2), at=(g, i))
                assert capacity_image() == old
            disposition(h, 1)
            check("capacity-256", expect(2, i, i, i, 1, reads=6, input_id=i), at=(h, i))
            native.execute("UPDATE r2_log_pending_conversations SET user_text='short' WHERE event_id=27")
            check("capacity-256", expect(2, h, i, h, 1, reads=6, input_id=h), at=(g, i))
            check("capacity-20000", expect(2, h, i, h, 1, reads=4, input_id=h), at=(g, i))
            disposition(h, 1)
            disposition(i, 1)
            # Invalid cursor rejected without consuming a visit.
            check("normal", expect(-1, 10, 9), at=(10, 9))
            assert target.execute("SELECT count(*) FROM ci_candidate_evidence").fetchone() == (0,)
            for db in (*dbs, queue, work):
                db.close()
            native.close()
    print(f"prepared formation lane: {checks}/{checks} passed")


if __name__ == "__main__":
    run(*sys.argv[1:])
