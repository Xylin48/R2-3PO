"""Prepared comparison reconciliation with original C cue functions."""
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
        with tempfile.TemporaryDirectory(prefix="r2-prepared-cue-") as tmp:
            root = Path(tmp)
            original = root / "formation-template.db"
            subprocess.run([formation, "seed", str(original)], check=True)
            with sqlite3.connect(original) as template:
                knowledge_sql = [sql for sql, in template.execute("SELECT sql FROM sqlite_schema WHERE sql IS NOT NULL AND (tbl_name GLOB 'ci_candidate*' OR tbl_name GLOB 'ci_formation*' OR tbl_name GLOB 'ci_cue*') ORDER BY CASE type WHEN 'table' THEN 0 WHEN 'index' THEN 1 ELSE 2 END,rowid")]
                cue_state = template.execute("SELECT singleton,boot_queue,boot_offer,boot_done,candidate_after,candidate_through FROM ci_cue_reconcile_state").fetchone()
            template.close()
            paths, dbs, manifest, schema, base = prepare_roles(formation, root, journal, knowledge_sql)
            source, target = dbs
            target.execute("INSERT INTO ci_cue_reconcile_state VALUES(?,?,?,?,?,?)", cue_state)
            target.commit()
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
            for turn in (3, 12, 15, 18, 21, 24, 27):
                native.execute("INSERT INTO r2_log_events SELECT ?,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved FROM r2_log_events WHERE id=9", (turn,))
                native.execute("INSERT INTO r2_log_pending_conversations VALUES(?,'fixture user','fixture reply')", (turn,))
            native.execute("UPDATE r2_log_pending_conversations SET user_text=? WHERE event_id=15", ("x"*1537,))
            args = [str(manifest), str(native_dir), str(work_path), str(queue_path), *map(str, paths), str(native_path)]
            def call(exe, *argv):
                for db in (*dbs, queue, work, native):
                    db.commit()
                before = tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None for p in (native_path, Path(str(native_path)+"-wal")))
                p = subprocess.run([exe, *(args if exe == formation else args[:-1]), *map(str, argv)], capture_output=True, text=True, timeout=20)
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
            def check(mode, expected, id=0, pending=False):
                nonlocal checks
                head = source.execute(f"SELECT COALESCE(max(sequence),0) FROM {E}").fetchone()[0]
                v = call(binary, mode, id)
                assert v == expected, (journal, mode, v, expected)
                assert source.execute(f"SELECT COALESCE(max(sequence),0) FROM {E}").fetchone() == (head + int(mode == "allocate"),)
                verify(pending)
                checks += 1
            def expect(status, selected=0, applied=0, candidate=0, bootstrap=0, boot_visited=0, after=0, through=0, visited=0, pending=0, older=0):
                return status, selected, applied, candidate, bootstrap, boot_visited, candidate if applied else 0, after, through, visited, pending, older
            def cursors():
                return target.execute("SELECT candidate_after,candidate_through FROM ci_cue_reconcile_state").fetchone()
            def candidate_cursor(id):
                return target.execute("SELECT COALESCE((SELECT after_event FROM ci_cue_reconcile_candidate WHERE candidate=?),0)", (id,)).fetchone()[0]
            def cues(id):
                return target.execute("SELECT q.offer,r.native_id FROM ci_candidate_cue q JOIN ci_ref r ON r.id=q.source WHERE q.candidate=? ORDER BY q.offer", (id,)).fetchall()
            def legacy_candidate(a, b, scope):
                refs = [target.execute("SELECT id FROM ci_ref WHERE generation=? AND owner=2 AND native_id=?", (GEN, n)).fetchone()[0] for n in (a, b)]
                return target.execute("INSERT INTO ci_candidate(subject,object,predicate,scope) VALUES(?,?,'legacy fixture',?)", (*refs, scope)).lastrowid
            check("normal", expect(0, selected=1))
            a = admit(9)
            v = call(formation, "cycle", a)
            assert v[:3] == (2, 8, 1) and v[5] == 1
            b = admit(12)
            assert call(formation, "null", b)[:3] == (2, 8, 1)
            # Simulate an old null receipt whose source reference has not yet
            # been projected, matching the existing historical retry fixture.
            target.execute("INSERT INTO ci_formation_result SELECT queue,701,generation,prior_id,15,prior_observation,prior_revision,prior_digest,turn_observation,turn_revision,turn_digest,NULL,0,0,0,0 FROM ci_formation_result WHERE queue=? AND offer=?", (TOKENS[1], b))
            c = admit(18)
            assert call(formation, "null", c)[:3] == (2, 8, 1)
            d = admit(21)
            assert call(formation, "null", d)[:3] == (2, 8, 1)
            assert cues(1) == [(b, 12), (c, 18), (d, 21)]
            two = legacy_candidate(9, 12, "two")
            assert two == 2
            target.execute("UPDATE ci_cue_reconcile_state SET boot_queue=zeroblob(16),boot_offer=0,boot_done=0")
            check("coverage", expect(0, pending=1), id=1)
            check("select-deny", expect(-1))
            assert target.execute("SELECT boot_done,boot_offer FROM ci_cue_reconcile_state").fetchone() == (0, 0)
            check("normal", expect(1, selected=1, bootstrap=1, boot_visited=4))
            check("normal", expect(1, selected=1, bootstrap=1, boot_visited=1))
            assert target.execute("SELECT boot_done,boot_offer FROM ci_cue_reconcile_state").fetchone() == (1, 701)
            check("yield1", expect(3))
            check("yield2", expect(3, selected=1, candidate=1))
            assert cursors() == (1, two) and candidate_cursor(1) == 0
            three = legacy_candidate(12, 18, "three")
            assert three == 3
            check("normal", expect(1, 1, 1, two, through=5))
            assert cursors() == (two, two)
            check("normal", expect(0, selected=1))
            check("normal", expect(2, selected=1, candidate=1))
            assert cursors() == (1, three) and candidate_cursor(1) == 0 and cues(1) == [(b, 12), (c, 18), (d, 21)]
            check("normal", expect(1, 1, 1, two, after=5, through=5))
            check("normal", expect(1, 1, 1, three, through=5))
            check("normal", expect(0, selected=1))
            assert source.execute("SELECT count(*) FROM ci_ref WHERE owner=2 AND native_id=15").fetchone() == (0,)
            check("allocate", expect(1), id=15, pending=True)
            check("normal", expect(4), pending=True)
            check("coverage", expect(-1), id=1, pending=True)
            check("recover", expect(1), pending=True)
            check("normal", expect(4), pending=True)
            check("recover", expect(3))
            check("select-deny", expect(-1))
            assert cursors() == (0, 0)
            check("apply-deny", expect(-1, selected=1, candidate=1))
            assert cursors() == (1, three) and candidate_cursor(1) == 0 and cues(1) == [(b, 12), (c, 18), (d, 21)]
            check("normal", expect(1, 1, 1, two, after=5, through=5))
            check("normal", expect(1, 1, 1, three, after=5, through=5))
            check("normal", expect(0, selected=1))
            check("normal", expect(1, 1, 1, 1, through=5, visited=4))
            assert candidate_cursor(1) == 5 and cues(1) == [(b, 12), (c, 18), (d, 21), (701, 15)]
            check("coverage", expect(0), id=1)
            e = admit(24)
            assert call(formation, "null", e)[:3] == (2, 8, 1)
            latest = target.execute("SELECT max(id) FROM ci_cue_event").fetchone()[0]
            check("coverage", expect(0, pending=1), id=1)
            check("normal", expect(1, 1, 1, two, after=5, through=latest))
            check("normal", expect(1, 1, 1, three, after=5, through=latest))
            check("normal", expect(0, selected=1))
            target.execute("UPDATE ci_cue_event SET turn_id=27 WHERE offer=?", (e,))
            check("normal", expect(-1, selected=1, candidate=1))
            assert candidate_cursor(1) == 5
            target.execute("UPDATE ci_cue_event SET turn_id=24 WHERE offer=?", (e,))
            check("normal", expect(1, 1, 1, two, after=latest, through=latest))
            check("normal", expect(1, 1, 1, three, after=latest, through=latest))
            check("normal", expect(0, selected=1))
            check("normal", expect(1, 1, 1, 1, after=5, through=latest, visited=1))
            assert candidate_cursor(1) == latest and cues(1) == [(b, 12), (c, 18), (d, 21), (e, 24), (701, 15)]
            check("coverage", expect(0), id=1)
            assert target.execute("SELECT count(*) FROM ci_candidate_evidence").fetchone() == (0,)
            for db in (*dbs, queue, work):
                db.close()
            native.close()
    print(f"prepared cue reconciliation: {checks}/{checks} passed")


if __name__ == "__main__":
    run(*sys.argv[1:])
