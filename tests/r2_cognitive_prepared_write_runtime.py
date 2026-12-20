"""Owned knowledge write and rollback checks, with synthetic prepared role fixtures."""
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import TOKENS, PLACEMENT, catalog, CURSORS
from r2_cognitive_prepared_cut_runtime import setup, schema_hash, rows_hash, E, G, digest, image


def run(binary):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-write-") as tmp:
            root = Path(tmp)
            paths = [root / f"{i}.db" for i in range(2)]
            source, target = dbs = [sqlite3.connect(p) for p in paths]
            for i, db in enumerate(dbs):
                db.execute(f"PRAGMA journal_mode={journal}")
                setup(db, i)
            target.execute("CREATE TABLE ci_test_outcome(id INTEGER PRIMARY KEY AUTOINCREMENT,ref INTEGER REFERENCES ci_ref(id) DEFERRABLE INITIALLY DEFERRED)")
            target.execute("CREATE TABLE ci_test_audit(id INTEGER PRIMARY KEY)")
            target.execute("CREATE TRIGGER ci_test_audit_insert AFTER INSERT ON ci_test_outcome BEGIN INSERT INTO ci_test_audit VALUES(new.id); END")
            target.execute("CREATE TABLE ci_test_protected(id INTEGER PRIMARY KEY)")
            target.execute("CREATE TRIGGER ci_test_protected_insert AFTER INSERT ON ci_test_protected BEGIN UPDATE ci_ref SET native_id=9; END")
            schema, base = schema_hash(source), rows_hash(source, schema_hash(source))
            assert schema == schema_hash(target) and base == rows_hash(target, schema)
            manifest = root / "split-projection.json"
            record = {"format": 3, "placement": PLACEMENT.hex(), "delivery": [v.hex() for v in (*TOKENS, schema, base)],
                      "catalogs": {name: catalog(db).hex() for name, db in zip(("episodic", "knowledge"), dbs)}}
            manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")
            for i, db in enumerate(dbs):
                db.execute(f"UPDATE {CURSORS[i]} SET schema_hash=?,base_hash=?,digest=?", (schema, base, base))
                db.commit()
            count = 0

            def check(mode, code=1, busy=None):
                nonlocal checks, count
                if busy is not None:
                    busy.execute("BEGIN IMMEDIATE")
                try:
                    p = subprocess.run([binary, str(manifest), *map(str, paths), mode], capture_output=True, text=True, timeout=10)
                    assert p.returncode == code, (journal, mode, p.returncode, p.stdout, p.stderr)
                finally:
                    if busy is not None:
                        busy.rollback()
                if code == 0:
                    count += 1
                for table in ("ci_test_outcome", "ci_test_audit"):
                    assert target.execute(f"SELECT id FROM {table} ORDER BY id").fetchall() == [(i,) for i in range(1, count + 1)]
                assert target.execute("SELECT count(*) FROM ci_test_protected").fetchone() == (0,)
                assert source.execute("SELECT native_id FROM ci_ref").fetchone() == (3,)
                assert target.execute("SELECT native_id FROM ci_ref").fetchone() == (3,)
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                checks += 1

            check("success", 0)
            check("retry-fixture")
            for mode in ("callback-fail", "deny-mirror", "deny-receipt", "deny-commit", "deny-ddl", "deny-pragma",
                         "deny-savepoint", "deny-role", "deny-trigger", "foreign-key", "commit-hook", "owned"):
                check(mode)
            check("success", busy=source)
            check("success", busy=target)
            check("success", 0)
            token = ("blob", TOKENS[0].hex().upper())
            ref = lambda n: image(("integer", 1), token, ("integer", 2), ("integer", n))
            row = (1, "ci_ref", "update", ref(3), ref(4))
            source.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)", row)
            source.execute(f"INSERT INTO {G} VALUES(1,1,?)", (digest([row], ()),))
            source.commit()
            check("success")  # A pending group cannot publish knowledge.
            source.close()
            target.close()
    print(f"prepared knowledge write: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
