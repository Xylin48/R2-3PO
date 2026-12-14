"""Typed group application and replay-image verification on detached roles."""
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import TOKENS, PLACEMENT, catalog, guard, CURSORS
from r2_cognitive_prepared_cut_runtime import setup, schema_hash, rows_hash, E, G, R, digest, image


def run(binary):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-apply-") as tmp:
            root = Path(tmp)
            paths = [root / f"{i}.db" for i in range(2)]
            source, target = dbs = [sqlite3.connect(p) for p in paths]
            for i, db in enumerate(dbs):
                db.execute(f"PRAGMA journal_mode={journal}")
                setup(db, i)
                db.execute("DROP TABLE ci_ref")
                db.execute("CREATE TABLE ci_ref(id INTEGER PRIMARY KEY,generation BLOB,owner INTEGER,native_id INTEGER,UNIQUE(generation,owner,native_id))")
                db.execute("INSERT INTO ci_ref VALUES(1,?,2,3)", (TOKENS[0],))
                if i:
                    for action in ("INSERT", "UPDATE", "DELETE"):
                        db.execute(guard("ci_ref", action))
                db.commit()
            target.execute("CREATE TABLE ci_test_fk(ref INTEGER REFERENCES ci_ref(id))")
            target.execute("INSERT INTO ci_test_fk VALUES(1)")
            target.execute("CREATE TABLE ci_test_replace(old INTEGER)")
            target.execute("CREATE TRIGGER ci_test_replace_probe BEFORE INSERT ON ci_ref BEGIN INSERT INTO ci_test_replace SELECT native_id FROM ci_ref WHERE id=new.id; END")
            target.execute("CREATE TRIGGER ci_test_denied BEFORE UPDATE ON ci_ref WHEN new.native_id=99 BEGIN SELECT RAISE(ABORT,'fixture deny'); END")
            schema, base = schema_hash(source), rows_hash(source, schema_hash(source))
            assert schema == schema_hash(target) and base == rows_hash(target, schema)
            manifest = root / "split-projection.json"
            record = {"format": 3, "placement": PLACEMENT.hex(), "delivery": [v.hex() for v in (*TOKENS, schema, base)],
                      "catalogs": {name: catalog(db).hex() for name, db in zip(("episodic", "knowledge"), dbs)}}
            manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")
            for i, db in enumerate(dbs):
                db.execute(f"UPDATE {CURSORS[i]} SET schema_hash=?,base_hash=?,digest=?", (schema, base, base))
                db.commit()
            token = ("blob", TOKENS[0].hex().upper())
            ref = lambda i, n: image(("integer", i), token, ("integer", 2), ("integer", n))
            probe = lambda owner, observation: image(("integer", owner), ("integer", observation), ("integer", 1), token)
            rev = lambda native, observation: image(token, ("integer", 2), ("integer", native), ("integer", observation),
                                                    ("integer", observation), ("integer", 1), ("integer", 1), ("integer", 1), ("blob", "64" * 32))
            def group(rows, spans=()):
                source.executemany(f"INSERT INTO {E} VALUES(?,?,?,?,?)", rows)
                source.executemany(f"INSERT INTO {R} VALUES(?,?)", spans)
                source.execute(f"INSERT INTO {G} VALUES(?,?,?)", (rows[0][0], rows[-1][0], digest(rows, spans)))
                source.commit()
            def check(after, mode, code=0, refs=None):
                nonlocal checks
                for db in dbs:
                    db.commit()
                p = subprocess.run([binary, str(manifest), *map(str, paths), str(after), mode], capture_output=True, text=True, timeout=10)
                assert p.returncode == code, (journal, after, mode, p.returncode, p.stdout, p.stderr)
                if refs is not None:
                    assert target.execute("SELECT id,native_id FROM ci_ref ORDER BY id").fetchall() == refs
                checks += 1
            group([(1, "ci_ref", "insert", None, ref(2, 4)), (2, "ci_owner_probe", "update", probe(2, 1), probe(2, 2)),
                   (3, "ci_source_revision", "update", rev(3, 1), rev(3, 2)), (4, "ci_ref", "update", ref(2, 4), ref(2, 5))])
            check(0, "verify", 1, [(1, 3)])
            check(0, "apply", refs=[(1, 3), (2, 5)])
            assert target.execute("SELECT observation FROM ci_owner_probe").fetchone() == (2,)
            assert target.execute("SELECT observation FROM ci_source_revision").fetchone() == (2,)
            check(0, "verify", refs=[(1, 3), (2, 5)])
            check(0, "apply", 1, [(1, 3), (2, 5)])
            # Same-ID REPLACE with retained FK; original BEFORE INSERT sees old row.
            group([(5, "ci_ref", "delete", ref(1, 3), None), (6, "ci_ref", "insert", None, ref(1, 6))], ((5, 6),))
            check(4, "apply", refs=[(1, 6), (2, 5)])
            assert target.execute("SELECT old FROM ci_test_replace").fetchall() == [(3,)]
            check(4, "verify", refs=[(1, 6), (2, 5)])
            # Two conflicting unique keys; original statement preserves id=1.
            group([(7, "ci_ref", "delete", ref(2, 5), None), (8, "ci_ref", "delete", ref(1, 6), None),
                   (9, "ci_ref", "insert", None, ref(1, 5))], ((7, 9),))
            check(6, "apply", refs=[(1, 5)])
            check(6, "verify", refs=[(1, 5)])
            assert target.execute("SELECT old FROM ci_test_replace").fetchall() == [(3,), (6,)]
            # Reused key, update of a composite key, and deletion.
            group([(10, "ci_ref", "insert", None, ref(3, 7)), (11, "ci_ref", "update", ref(3, 7), ref(4, 7)),
                   (12, "ci_ref", "delete", ref(4, 7), None), (13, "ci_source_revision", "update", rev(3, 2), rev(5, 3))])
            check(9, "apply", refs=[(1, 5)])
            check(9, "verify", refs=[(1, 5)])
            assert target.execute("SELECT native_id,observation FROM ci_source_revision").fetchall() == [(5, 3)]
            target.execute("UPDATE ci_source_revision SET observation=4")
            check(9, "verify", 1, [(1, 5)])
            target.execute("UPDATE ci_source_revision SET observation=3")
            # Later rejected row rolls back the earlier staged row.
            group([(14, "ci_ref", "insert", None, ref(6, 8)), (15, "ci_ref", "update", ref(1, 5), ref(1, 99))])
            check(13, "apply", 1, [(1, 5)])
            group([(16, "ci_ref", "update", ref(1, 4), ref(1, 9))])
            check(15, "apply", 1, [(1, 5)])
            group([(17, "ci_ref", "delete", ref(1, 5), None)])
            check(16, "apply", 1, [(1, 5)])  # Retained immediate FK.
            group([(18, "ci_ref", "insert", None, ref(1, 5))], ((18, 18),))
            check(17, "apply", 1, [(1, 5)])  # Uncaptured replacement conflict.
            check(18, "verify", 1, [(1, 5)])  # No group after head.
            source.close()
            target.close()
    print(f"prepared group images: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
