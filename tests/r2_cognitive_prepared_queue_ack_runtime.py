"""Prepared formation ACK transaction ownership; semantic callback is a fixture."""
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import TOKENS, CURSORS
from r2_cognitive_prepared_cut_runtime import E, RECEIPT
from r2_cognitive_prepared_evidence_runtime import prepare_roles

RECEIPT_SQL = "CREATE TABLE ci_test_formation_receipt(queue BLOB,target BLOB,generation BLOB,offer INTEGER,prior INTEGER,turn INTEGER,candidate INTEGER,PRIMARY KEY(queue,offer))"


def run(binary):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-queue-ack-") as tmp:
            root = Path(tmp)
            paths, dbs, manifest, _, _ = prepare_roles(binary, root, journal, (RECEIPT_SQL,))
            source, knowledge = dbs
            queue_path = root / "queue.db"
            queue = sqlite3.connect(queue_path)
            queue.execute(f"PRAGMA journal_mode={journal}")
            queue.execute("PRAGMA application_id=1379021656")
            queue.execute("PRAGMA user_version=1")
            queue.execute("CREATE TABLE ci_queue_meta(id INTEGER PRIMARY KEY,token BLOB,target BLOB)")
            queue.execute("INSERT INTO ci_queue_meta VALUES(1,?,?)", TOKENS[1:3])
            queue.execute("CREATE TABLE ci_formation_offer(id INTEGER PRIMARY KEY AUTOINCREMENT,generation BLOB NOT NULL,prior_id INTEGER NOT NULL,turn_id INTEGER NOT NULL,state INTEGER NOT NULL DEFAULT 1 CHECK(state BETWEEN 1 AND 4),candidate INTEGER CHECK(candidate>0),CHECK(state=2 OR candidate IS NULL),UNIQUE(generation,prior_id,turn_id))")
            queue.execute("INSERT INTO ci_formation_offer(generation,prior_id,turn_id) VALUES(?,3,9),(?,9,12)", (b"q"*16,b"q"*16))
            queue.execute("CREATE TABLE ci_job(id INTEGER PRIMARY KEY,generation BLOB,owner INTEGER,native_id INTEGER,revision INTEGER,digest BLOB,observation INTEGER,method INTEGER,state INTEGER,attempt INTEGER,episode INTEGER)")
            queue.execute("CREATE TABLE ci_job_claim_owner(job INTEGER REFERENCES ci_job(id),attempt INTEGER,owner BLOB)")
            queue.execute("CREATE TABLE ci_test_queue_sideeffect(value INTEGER)")
            queue.commit()
            def check(mode, expected, disposition=(1, None), count=0, head=0, a=0, b=0, busy=None):
                nonlocal checks
                for db in (*dbs, queue):
                    db.commit()
                if busy is not None:
                    busy.execute("BEGIN IMMEDIATE")
                try:
                    p = subprocess.run([binary, str(manifest), *map(str, paths), str(queue_path), mode], capture_output=True, text=True, timeout=10)
                    assert p.returncode == 0 and tuple(map(int, p.stdout.strip().split(":"))) == expected, (journal, mode, p.returncode, p.stdout, p.stderr)
                finally:
                    if busy is not None:
                        busy.rollback()
                assert queue.execute("SELECT state,candidate FROM ci_formation_offer WHERE id=1").fetchone() == disposition
                assert queue.execute("SELECT state,candidate FROM ci_formation_offer WHERE id=2").fetchone() == (1,None)
                assert knowledge.execute("SELECT count(*) FROM ci_test_formation_receipt").fetchone() == (count,)
                assert source.execute(f"SELECT COALESCE(max(sequence),0) FROM {E}").fetchone() == (head,)
                assert source.execute(f"SELECT after_id FROM {CURSORS[0]}").fetchone() == (a,)
                assert knowledge.execute(f"SELECT after_id FROM {CURSORS[1]}").fetchone() == (b,)
                assert knowledge.execute(f"SELECT COALESCE(max(last),0) FROM {RECEIPT}").fetchone() == (b,)
                assert queue.execute("SELECT count(*) FROM ci_test_queue_sideeffect").fetchone() == (0,)
                for db in (*dbs, queue):
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                checks += 1
            check("ack", (0, 1))
            check("proof-ack", (0, 2))
            check("owned-ack", (0, 2))
            check("owned-orphan", (0, 2))
            check("write-no-receipt", (-1, 1))
            check("missing-offer", (-1, 0))
            check("accept-pending", (-1, 1))
            check("wrong-row", (-1, 1))
            check("multi-row", (-1, 1))
            check("owned", (-1, 0))
            check("ack", (-1, 0), busy=source)
            check("ack", (-1, 0), busy=queue)
            check("publish", (0, 0), count=1)
            check("owned-commit-deny", (-1, 1), count=1)
            for mode in ("deny-knowledge", "deny-meta", "deny-generation", "deny-commit", "deny-pragma", "commit-deny"):
                check(mode, (-1, 1), count=1)
            queue.execute("CREATE TRIGGER test_block BEFORE UPDATE ON ci_formation_offer BEGIN SELECT RAISE(ABORT,'denied'); END")
            check("ack", (-1, 1), count=1)
            queue.execute("DROP TRIGGER test_block")
            queue.execute("CREATE TRIGGER test_sideeffect AFTER UPDATE ON ci_formation_offer BEGIN INSERT INTO ci_test_queue_sideeffect VALUES(1); END")
            check("ack", (-1, 1), count=1)
            queue.execute("DROP TRIGGER test_sideeffect")
            queue.execute("UPDATE ci_queue_meta SET token=?", (b"z"*16,))
            check("ack", (-1, 0), count=1)
            queue.execute("UPDATE ci_queue_meta SET token=?", (TOKENS[1],))
            queue.execute("UPDATE ci_queue_meta SET target=?", (b"z"*16,))
            check("ack", (-1, 0), count=1)
            queue.execute("UPDATE ci_queue_meta SET target=?", (TOKENS[2],))
            queue.execute("UPDATE ci_formation_offer SET generation=?", (b"z"*16,))
            check("ack", (-1, 1), count=1)
            queue.execute("UPDATE ci_formation_offer SET generation=?", (b"q"*16,))
            check("stage", (1, 0), count=1, head=1)
            check("ack", (-1, 0), count=1, head=1)
            check("recover", (1, 0), count=1, head=1, b=1)
            check("ack", (-1, 0), count=1, head=1, b=1)
            check("recover", (3, 0), count=1, head=1, a=1, b=1)
            check("commit-deny", (-1, 1), count=1, head=1, a=1, b=1)
            check("proof-deny-source", (-1, 1), count=1, head=1, a=1, b=1)
            assert source.execute("SELECT observation FROM ci_owner_probe WHERE owner=2").fetchone() == (1,)
            check("owned-ack", (1, 2), (2, 7), count=1, head=1, a=1, b=1)
            queue.execute("UPDATE ci_formation_offer SET state=1,candidate=NULL WHERE id=1")
            check("proof-ack", (1, 2), (2, 7), count=1, head=1, a=1, b=1)
            check("ack", (1, 1), (2, 7), count=1, head=1, a=1, b=1)
            check("no-receipt-terminal", (-1, 1), (2, 7), count=1, head=1, a=1, b=1)
            check("replace-terminal", (-1, 1), (2, 7), count=1, head=1, a=1, b=1)
            for db in (*dbs, queue):
                db.close()
    print(f"prepared queue ACK ownership: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
