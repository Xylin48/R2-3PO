"""Authoritative historical comparison-reference repair from exact native evidence."""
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
        with tempfile.TemporaryDirectory(prefix="r2-prepared-cue-repair-") as tmp:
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
            def check(mode, expected, candidate=1, pending=False):
                nonlocal checks
                value = call(binary, mode, candidate)
                assert value == expected, (journal, mode, value, expected)
                verify(pending)
                checks += 1
            def want(status, reads=0, key=0, resolution=0, ref=0, selected=0, applied=0, candidate=0):
                return status, reads, key, resolution, ref, selected, applied, candidate
            def ref(id):
                return source.execute("SELECT id FROM ci_ref WHERE owner=2 AND native_id=? AND generation=?", (id, GEN)).fetchone()
            def cursor():
                return target.execute("SELECT COALESCE((SELECT after_event FROM ci_cue_reconcile_candidate WHERE candidate=1),0)").fetchone()[0]
            def historical(offer, turn, old, queue=TOKENS[1]):
                target.execute("INSERT INTO ci_formation_result SELECT ?,?,generation,prior_id,?,prior_observation,prior_revision,prior_digest,turn_observation,turn_revision,turn_digest,NULL,0,0,0,0 FROM ci_formation_result WHERE queue=? AND offer=?", (queue, offer, turn, TOKENS[1], old))
            check("normal", want(-1))
            a = admit(9)
            assert call(formation, "cycle", a)[:3] == (2, 8, 1)
            b = admit(12)
            assert call(formation, "null", b)[:3] == (2, 8, 1)
            check("normal", want(0))
            historical(701, 15, b)
            assert ref(15) is None
            check("yield1", want(4))
            check("yield2", want(4))
            target.execute("UPDATE ci_cue_event SET turn_id=18 WHERE offer=701")
            check("normal", want(-1))
            target.execute("UPDATE ci_cue_event SET turn_id=15 WHERE offer=701")
            native.execute("UPDATE r2_ci_store_identity SET generation=?", (b"z"*16,))
            check("normal", want(2,1,15,4))
            assert ref(15) is None and cursor() == 0
            native.execute("UPDATE r2_ci_store_identity SET generation=?", (GEN,))
            native.execute("ALTER TABLE r2_log_conversations RENAME TO unavailable")
            check("normal", want(2,1,15,5))
            native.execute("ALTER TABLE unavailable RENAME TO r2_log_conversations")
            native.execute("DELETE FROM r2_log_events WHERE id=15")
            check("normal", want(2,2,15,2))
            assert ref(15) is None and cursor() == 0
            native.execute("INSERT INTO r2_log_events SELECT 15,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved FROM r2_log_events WHERE id=9")
            check("source-deny", want(-1,2))
            assert ref(15) is None
            check("project-deny", want(5,2), pending=True)
            allocated = ref(15)[0]
            assert target.execute("SELECT count(*) FROM ci_ref WHERE native_id=15").fetchone()==(0,)
            check("normal", want(3), pending=True)
            check("recover", want(1), pending=True)
            check("normal", want(3), pending=True)
            check("recover", want(3))
            assert target.execute("SELECT id FROM ci_ref WHERE native_id=15").fetchone()==(allocated,)
            check("normal", want(0))
            assert cursor() == 0
            check("step", want(1,selected=1,applied=1,candidate=1))
            assert cursor() > 0
            assert target.execute("SELECT q.offer,r.native_id FROM ci_candidate_cue q JOIN ci_ref r ON r.id=q.source WHERE q.candidate=1 ORDER BY q.offer").fetchall()==[(b,12),(701,15)]
            check("step", want(0,selected=1))
            historical(702, 27, b, b"q"*16)
            old = cursor()
            assert ref(27) is None
            # The bound scheduler observes the absence, then retains the
            # exact historical identity without inventing a present source
            # revision or supplying a slot. Later events must not starve.
            native.execute("DELETE FROM r2_log_events WHERE id=27")
            historical(703, 24, b)
            check("step", want(1,2,27,2,allocated+1,1,0,1))
            assert cursor()==old and ref(27)==(allocated+1,)
            assert target.execute("SELECT status,known,digest FROM ci_source_revision WHERE generation=? AND owner=2 AND native_id=27", (GEN,)).fetchone()==(2,2,None)
            assert target.execute("SELECT count(*) FROM ci_candidate_cue WHERE offer=702").fetchone()==(0,)
            check("step", want(0,selected=1))
            check("step", want(1,2,24,1,allocated+2,1,0,1))
            assert cursor()==old and ref(24)==(allocated+2,)
            check("step", want(0,selected=1))
            check("step", want(1,selected=1,applied=1,candidate=1))
            assert cursor()>old
            check("normal", want(0))
            assert target.execute("SELECT q.offer,r.native_id FROM ci_candidate_cue q JOIN ci_ref r ON r.id=q.source WHERE q.candidate=1 ORDER BY q.offer").fetchall()==[(b,12),(701,15),(702,27),(703,24)]
            assert target.execute("SELECT status,known,digest FROM ci_source_revision WHERE generation=? AND owner=2 AND native_id=27", (GEN,)).fetchone()==(2,2,None)
            # Returning native content receives a real current observation;
            # the identity and historical comparison remain unchanged.
            native.execute("INSERT INTO r2_log_events SELECT 27,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved FROM r2_log_events WHERE id=9")
            check("observe", want(0,3,27,1), candidate=27)
            assert ref(27)==(allocated+1,)
            assert target.execute("SELECT status,known,length(digest) FROM ci_source_revision WHERE generation=? AND owner=2 AND native_id=27", (GEN,)).fetchone()==(1,1,32)
            assert target.execute("SELECT count(*) FROM ci_candidate_evidence").fetchone()==(0,)
            for db in (*dbs, queue, work):
                db.close()
            native.close()
    print(f"prepared cue repair: {checks}/{checks} passed")


if __name__ == "__main__":
    run(*sys.argv[1:])
