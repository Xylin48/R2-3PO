"""Prepared four-role reopen checks with genuine Python-enrolled history."""
import fcntl
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
from contextlib import closing

from r2_cognitive_group_receipt_boundary_test import (
    GEN, fixture, group, project_next, acknowledge_next, deliver_one,
)
from r2_cognitive_projection_history_audit_test import without_triggers
from r2_cognitive_prepared_cut_verification import E, G, R, image


def run(binary):
    binary = Path(binary).resolve(strict=True)
    checks = 0
    for journal in ("DELETE", "WAL"):
        with fixture(journal) as (root, source, target, delivery):
            native = root / "native"
            native.mkdir()
            work, queue = root / "work.db", root / "queue.db"
            tokens = delivery.identity()
            with closing(sqlite3.connect(work)) as db, db:
                db.execute(f"PRAGMA journal_mode={journal}")
                db.execute("PRAGMA application_id=1379021655")
                db.execute("PRAGMA user_version=1")
                db.execute("CREATE TABLE ci_workspace_meta(id INTEGER PRIMARY KEY,store BLOB,generation INTEGER,next_id INTEGER,q1 INTEGER,q2 INTEGER,q3 INTEGER,q4 INTEGER,q5 INTEGER)")
                db.execute("INSERT INTO ci_workspace_meta VALUES(1,?,0,1,2,2,2,2,2)", (tokens[0],))
                db.execute("CREATE TABLE ci_delivery(id INTEGER PRIMARY KEY,target BLOB,journal BLOB)")
                db.execute("INSERT INTO ci_delivery VALUES(1,?,?)", tokens[2:4])
            with closing(sqlite3.connect(queue)) as db, db:
                db.execute(f"PRAGMA journal_mode={journal}")
                db.execute("PRAGMA application_id=1379021656")
                db.execute("PRAGMA user_version=1")
                db.execute("CREATE TABLE ci_queue_meta(id INTEGER PRIMARY KEY,token BLOB,target BLOB)")
                db.execute("INSERT INTO ci_queue_meta VALUES(1,?,?)", tokens[1:3])
            manifest = root / "manifest.json"
            manifest.write_text(json.dumps({
                "format": 3, "placement": delivery.pair.placement.hex(),
                "delivery": [v.hex() for v in tokens],
                "catalogs": {"episodic": delivery.pair.episodic.hex(),
                             "knowledge": delivery.pair.knowledge.hex()},
            }, sort_keys=True) + "\n", encoding="utf-8")
            paths = (work, queue, root / "source.db", root / "target.db")

            def snapshot():
                result = []
                for path in paths:
                    with closing(sqlite3.connect(path)) as db:
                        result.append(list(db.iterdump()))
                return result

            def check(label, expected):
                nonlocal checks
                before = snapshot()
                result = subprocess.run([str(binary), str(manifest), str(native),
                                         *map(str, paths), "normal"],
                                        capture_output=True, text=True, timeout=30)
                assert result.returncode == 0 and result.stdout.strip() == str(expected), (journal, label, result)
                assert before == snapshot(), "opening changed logical state"
                for directory in (root, native):
                    fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY)
                    try:
                        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    finally:
                        os.close(fd)
                checks += 1
                print(journal, label, "PASS")

            check("current seed", 0)
            with without_triggers(source, R):
                source.execute(f"INSERT INTO {R} VALUES(100,100)")
            check("zero-cut orphan span", -1)
            with without_triggers(source, R):
                source.execute(f"DELETE FROM {R} WHERE first=100")
            group(source, target, delivery, 2)
            check("first pending", 1)
            project_next(source, target, delivery)
            check("first replay", 2)
            acknowledge_next(source, target, delivery)
            check("first current", 0)
            group(source, target, delivery, 3)
            deliver_one(source, target, delivery)
            check("second current", 0)
            old = source.execute(f"SELECT before_row FROM {E} WHERE sequence=1").fetchone()[0]
            with without_triggers(source, E):
                source.execute(f"UPDATE {E} SET before_row=? WHERE sequence=1", (
                    image(("integer", 2), ("integer", 9), ("integer", 1), ("blob", GEN.hex().upper())),))
            check("old event changed at current cut", -1)
            with without_triggers(source, E):
                source.execute(f"UPDATE {E} SET before_row=? WHERE sequence=1", (old,))
            check("old event restored", 0)
            pending = group(source, target, delivery, 4)
            check("nonzero pending", 1)
            with without_triggers(source, E):
                source.execute(f"UPDATE {E} SET before_row=? WHERE sequence=1", (
                    image(("integer", 2), ("integer", 9), ("integer", 1), ("blob", GEN.hex().upper())),))
            check("old event changed while pending", -1)
            with without_triggers(source, E):
                source.execute(f"UPDATE {E} SET before_row=? WHERE sequence=1", (old,))
            project_next(source, target, delivery)
            check("nonzero replay", 2)
            with without_triggers(source, E):
                source.execute(f"UPDATE {E} SET before_row=? WHERE sequence=1", (
                    image(("integer", 2), ("integer", 9), ("integer", 1), ("blob", GEN.hex().upper())),))
            check("old event changed while replaying", -1)
            with without_triggers(source, E):
                source.execute(f"UPDATE {E} SET before_row=? WHERE sequence=1", (old,))
            with without_triggers(source, G):
                source.execute(f"UPDATE {G} SET digest=? WHERE first=?", (bytes(32), pending.first))
            check("pending seal changed", -1)
            with without_triggers(source, G):
                source.execute(f"UPDATE {G} SET digest=? WHERE first=?", (pending.digest, pending.first))
            check("replay restored", 2)
            acknowledge_next(source, target, delivery)
            check("final current", 0)
    print(f"prepared open history: {checks}/{checks} passed")
    return checks


if __name__ == "__main__":
    run(sys.argv[1])
