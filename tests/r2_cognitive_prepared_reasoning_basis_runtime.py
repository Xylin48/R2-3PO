"""Three-turn native reasoning basis and exact negative witness fencing."""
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
        with tempfile.TemporaryDirectory(prefix="r2-prepared-reason-basis-") as tmp:
            root = Path(tmp)
            paths, dbs, manifest, schema, base = prepare_roles(binary, root, journal)
            source, target = dbs
            native_path = root / "native.db"
            native = sqlite3.connect(native_path)
            seed_native(native, journal)
            for id in (3, 6):
                native.execute("INSERT INTO r2_log_events SELECT ?,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved FROM r2_log_events WHERE id=9", (id,))
                native.execute("INSERT INTO r2_log_pending_conversations VALUES(?,'fixture user','fixture reply')", (id,))
            retained = root / "retained.bin"
            def native_bytes():
                return tuple(hashlib.sha256(p.read_bytes()).digest() if p.exists() else None for p in (native_path, Path(str(native_path)+"-wal")))
            def check(mode, expected, pending=False):
                nonlocal checks
                native.commit()
                before = native_bytes()
                p = subprocess.run([binary, str(manifest), *map(str,paths), str(native_path), mode, str(retained)], capture_output=True, text=True, timeout=20)
                assert p.returncode == 0 and tuple(map(int,p.stdout.strip().split(":"))) == expected, (journal,mode,p.returncode,p.stdout,p.stderr,expected)
                assert before == native_bytes()
                head,count = source.execute(f"SELECT COALESCE(max(sequence),0),count(*) FROM {E}").fetchone()
                assert head == count and source.execute(f"SELECT count(*) FROM {O}").fetchone() == (0,)
                seals={0:base};tail=0
                for first,last,seal in source.execute(f"SELECT first,last,digest FROM {G} ORDER BY first"):
                    assert first==tail+1
                    events=source.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM {E} WHERE sequence BETWEEN ? AND ? ORDER BY sequence",(first,last)).fetchall()
                    spans=source.execute(f"SELECT first,last FROM {R} WHERE first BETWEEN ? AND ? ORDER BY first",(first,last)).fetchall()
                    assert seal==digest(events,spans)
                    tail=last;seals[last]=seal
                assert tail==head
                cuts=[]
                for i,db in enumerate(dbs):
                    cut,seal=db.execute(f"SELECT after_id,digest FROM {CURSORS[i]}").fetchone()
                    assert seal==seals[cut];cuts.append(cut)
                    assert db.execute("SELECT count(*) FROM ci_ref").fetchone()==(0,)
                    db.execute("BEGIN IMMEDIATE");db.rollback()
                if pending:
                    assert cuts[0]<head and cuts[0]<=cuts[1]<=head
                else:
                    assert cuts==[head,head] and rows_hash(source,schema)==rows_hash(target,schema)
                tail=0
                for first,last,prior,seal in target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first"):
                    assert (first,prior,seal)==(tail+1,seals[tail],seals[last]);tail=last
                assert tail==cuts[1]
                checks+=1
            def want(status,reads=0,yields=0,slot=0,resolution=0,incomplete=0,recheck=0):
                return status,reads,yields,slot,resolution,incomplete,recheck
            check("baseline",want(0,6))
            for mode in ("duplicate","invalid-count","wrong-owner"):
                check(mode,want(-1))
            check("future",want(0,2,1))
            check("normal",want(1,6,4,recheck=1))
            check("receipt-mismatch",want(1,6,4,recheck=-1))
            check("yield1",want(3,0,1))
            check("yield3",want(3,4,3))
            check("yield4",want(3,6,4))
            check("source-deny",want(-1,2,1))
            check("unavailable-first",want(0,6,3))
            check("normal",want(1,6,4,recheck=1))
            native.execute("UPDATE r2_log_pending_conversations SET user_text='changed third' WHERE event_id=9")
            check("unavailable-first",want(2,6,4,3,1,0,2))
            check("normal",want(2,6,4,3,1,0,2))
            check("baseline",want(0,6))
            native.execute("DELETE FROM r2_log_pending_conversations WHERE event_id=6")
            check("normal",want(2,4,3,2,1,1,2))
            native.execute("INSERT INTO r2_log_pending_conversations VALUES(6,'fixture user','fixture reply')")
            check("baseline",want(0,6))
            native.execute("DELETE FROM r2_log_events WHERE id=3")
            check("normal",want(2,2,2,1,2,0,2))
            check("negative-race",want(0,2,2))
            native.execute("INSERT INTO r2_log_events SELECT 3,utc_time,local_time,monotonic_ms,session_id,category,event_type,summary,details,source,related_event_id,memory_saved FROM r2_log_events WHERE id=9")
            check("baseline",want(0,6))
            native.execute("UPDATE r2_ci_store_identity SET generation=?",(b"z"*16,))
            check("normal",want(2,1,2,1,4,0,2))
            native.execute("UPDATE r2_ci_store_identity SET generation=?",(GEN,))
            native.execute("ALTER TABLE r2_log_conversations RENAME TO unavailable")
            check("normal",want(0,3,3))
            native.execute("ALTER TABLE unavailable RENAME TO r2_log_conversations")
            check("positive-race",want(0,6,4))
            check("baseline",want(0,6))
            check("project-deny",want(4,2,1),pending=True)
            check("normal",want(0,0,1),pending=True)
            check("recover",want(1),pending=True)
            check("normal",want(0,0,1),pending=True)
            check("recover",want(3))
            check("normal",want(1,6,4,recheck=1))
            for db in dbs:
                assert "changed third" not in "\n".join(db.iterdump())
                db.close()
            native.close()
    print(f"prepared reasoning basis: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
