"""Existing-only four-role opening and restart states on detached SQLite fixtures."""
import fcntl
import json
from pathlib import Path
import os
import sqlite3
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import TOKENS, PLACEMENT, catalog, CURSORS
from r2_cognitive_prepared_cut_runtime import setup, schema_hash, rows_hash, E, G, RECEIPT, digest, image


def run(binary):
    subprocess.run([binary, "guard"], check=True)
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-open-") as tmp:
            root = Path(tmp)
            dirs = [root / name for name in ("native", "work", "queue", "episode", "knowledge")]
            for d in dirs:
                d.mkdir()
            paths = [d / "main.db" for d in dirs[1:]]
            work, queue, source, target = dbs = [sqlite3.connect(p) for p in paths]
            for db in dbs:
                db.execute(f"PRAGMA journal_mode={journal}")
            for db, app in ((work, 1379021655), (queue, 1379021656)):
                db.execute(f"PRAGMA application_id={app}")
                db.execute("PRAGMA user_version=1")
            work.execute("CREATE TABLE ci_workspace_meta(id INTEGER PRIMARY KEY,store BLOB,generation INTEGER,next_id INTEGER,q1 INTEGER,q2 INTEGER,q3 INTEGER,q4 INTEGER,q5 INTEGER)")
            work.execute("INSERT INTO ci_workspace_meta VALUES(1,?,0,1,2,2,2,2,2)", (TOKENS[0],))
            work.execute("CREATE TABLE ci_delivery(id INTEGER PRIMARY KEY,target BLOB,journal BLOB,done INTEGER,active INTEGER,through_id INTEGER,after_id INTEGER)")
            work.execute("INSERT INTO ci_delivery VALUES(1,?,?,0,0,0,0)", TOKENS[2:4])
            queue.execute("CREATE TABLE ci_queue_meta(id INTEGER PRIMARY KEY,token BLOB,target BLOB)")
            queue.execute("INSERT INTO ci_queue_meta VALUES(1,?,?)", TOKENS[1:3])
            for i, db in enumerate((source, target)):
                setup(db, i)
            schema, base = schema_hash(source), rows_hash(source, schema_hash(source))
            manifest = root / "split-projection.json"
            record = {"format": 3, "placement": PLACEMENT.hex(), "delivery": [v.hex() for v in (*TOKENS, schema, base)],
                      "catalogs": {name: catalog(db).hex() for name, db in zip(("episodic", "knowledge"), (source, target))}}
            manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")
            for i, db in enumerate((source, target)):
                db.execute(f"UPDATE {CURSORS[i]} SET schema_hash=?,base_hash=?,digest=?", (schema, base, base))
            def check(expected, mode="normal", actual=None, busy=None):
                nonlocal checks
                for db in dbs:
                    db.commit()
                before = [list(db.iterdump()) for db in dbs]
                if busy is not None:
                    fd = os.open(busy, os.O_RDONLY | os.O_DIRECTORY)
                    fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                try:
                    p = subprocess.run([binary, str(manifest), str(dirs[0]), *map(str, actual or paths), mode], capture_output=True, text=True, timeout=10)
                    assert p.returncode == 0 and p.stdout.strip() == str(expected), (journal, checks, mode, p.returncode, p.stdout, p.stderr)
                finally:
                    if busy is not None:
                        os.close(fd)
                assert before == [list(db.iterdump()) for db in dbs], "opening changed logical state"
                for d in dirs:
                    fd = os.open(d, os.O_RDONLY | os.O_DIRECTORY)
                    try:
                        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    finally:
                        os.close(fd)
                checks += 1
            check(0)
            check(0, "save-blocked")
            for mode in ("witness", "quota", "zero"):
                check(-1, mode)
            check(-1, actual=[*paths[:2], paths[3], paths[2]])
            check(-1, actual=[*paths[:3], paths[2]])
            missing = dirs[4] / "missing.db"
            check(-1, actual=[*paths[:3], missing])
            assert not missing.exists()
            reserved = dirs[0] / "r2_memory.db"
            # Valid knowledge clones, not empty files that would fail SQL
            # preflight independently of native reserved path exclusion.
            for name in ("r2_memory.db", "r2_rewards.db-wal", ".r2-cognitive-set-v1.pending"):
                reserved = dirs[0] / name
                with sqlite3.connect(reserved) as clone:
                    target.backup(clone)
                clone.close()
                check(-1, actual=[*paths[:3], reserved])
                reserved.unlink()
            check(-1, busy=dirs[4])
            queue.execute("UPDATE ci_queue_meta SET target=?", (TOKENS[0],))
            check(-1)
            queue.execute("UPDATE ci_queue_meta SET target=?", (TOKENS[2],))
            work.execute("UPDATE ci_delivery SET journal=?", (TOKENS[0],))
            check(-1)
            work.execute("UPDATE ci_delivery SET journal=?", (TOKENS[3],))
            work.execute("CREATE VIEW R2_CI_PROJECTION_TEST AS SELECT 1")
            check(-1)
            work.execute("DROP VIEW R2_CI_PROJECTION_TEST")
            check(0)
            token = ("blob", TOKENS[0].hex().upper())
            ref = lambda n: image(("integer", 1), token, ("integer", 2), ("integer", n))
            event = (1, "ci_ref", "update", ref(3), ref(4))
            seal = digest([event], ())
            source.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)", event)
            source.execute(f"INSERT INTO {G} VALUES(1,1,?)", (seal,))
            source.execute("UPDATE ci_ref SET native_id=4")
            check(1)
            check(1, "build-wait")
            target.execute("UPDATE ci_ref SET native_id=5")
            check(-1)  # wrong sealed base before delivery
            target.execute("UPDATE ci_ref SET native_id=4")
            target.execute(f"INSERT INTO {RECEIPT} VALUES(1,1,?,?)", (base, seal))
            target.execute(f"UPDATE {CURSORS[1]} SET after_id=1,digest=?", (seal,))
            check(2)
            check(2, "build-wait")
            target.execute("UPDATE ci_ref SET native_id=5")
            check(-1)
            target.execute("UPDATE ci_ref SET native_id=4")
            source.execute(f"UPDATE {CURSORS[0]} SET after_id=1,digest=?", (seal,))
            check(0)
            target.execute("UPDATE ci_owner_probe SET observation=2")
            check(-1)
            target.execute("UPDATE ci_owner_probe SET observation=1")
            check(0)
            second = (2, "ci_ref", "update", ref(4), ref(5))
            seal2 = digest([second], ())
            source.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)", second)
            source.execute(f"INSERT INTO {G} VALUES(2,2,?)", (seal2,))
            source.execute("UPDATE ci_ref SET native_id=5")
            check(1)  # Pending after an acknowledged nonzero prefix.
            check(1, "build-wait")
            target.execute("UPDATE ci_ref SET native_id=6")
            check(-1)  # Prior acknowledged final image changed.
            target.execute("UPDATE ci_ref SET native_id=4")
            check(1)
            for db in dbs:
                db.close()
    print(f"prepared open: {checks}/{checks} passed")
    from r2_cognitive_open_history_cross_language import run as run_history
    run_history(binary)


if __name__ == "__main__":
    run(sys.argv[1])
