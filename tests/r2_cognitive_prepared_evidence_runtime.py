"""Actual registry/revision C APIs and canonical schema, detached scoped-reader fixture."""
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import TOKENS, PLACEMENT, catalog, CURSORS, guard
from r2_cognitive_prepared_cut_runtime import setup, schema_hash, rows_hash, TABLES, E, G, O, R, RECEIPT, digest
from r2_cognitive_prepared_source_runtime import capture


def prepare_roles(binary, root, journal, knowledge_sql=()):
    seed = root / "seed.db"
    subprocess.run([binary, "seed", str(seed)], check=True)
    with sqlite3.connect(seed) as template:
        definitions = [template.execute("SELECT sql FROM sqlite_schema WHERE name=?", (name,)).fetchone()[0] for name in TABLES]
    template.close()
    paths = [root / f"{i}.db" for i in range(2)]
    source, target = dbs = [sqlite3.connect(p) for p in paths]
    for i, db in enumerate(dbs):
        db.execute(f"PRAGMA journal_mode={journal}")
        setup(db, i)
        for table, ddl in zip(TABLES, definitions):
            db.execute(f"DROP TABLE {table}")
            db.execute(ddl)
            if i:
                for action in ("INSERT", "UPDATE", "DELETE"):
                    db.execute(guard(table, action))
        db.commit()
    capture(source)
    target.execute("CREATE TABLE ci_test_outcome(id INTEGER PRIMARY KEY)")
    for sql in knowledge_sql:
        target.execute(sql)
    schema, base = schema_hash(source), rows_hash(source, schema_hash(source))
    assert schema == schema_hash(target) and base == rows_hash(target, schema)
    manifest = root / "split-projection.json"
    record = {"format": 3, "placement": PLACEMENT.hex(), "delivery": [v.hex() for v in (*TOKENS, schema, base)],
              "catalogs": {name: catalog(db).hex() for name, db in zip(("episodic", "knowledge"), dbs)}}
    manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")
    for i, db in enumerate(dbs):
        db.execute(f"UPDATE {CURSORS[i]} SET schema_hash=?,base_hash=?,digest=?", (schema, base, base))
        db.commit()
    return paths, dbs, manifest, schema, base


def run(binary):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-evidence-") as tmp:
            root = Path(tmp)
            paths, dbs, manifest, schema, base = prepare_roles(binary, root, journal)
            source, target = dbs

            def check(mode, expected, head, a, b, owner=2, allocate=1):
                nonlocal checks
                p = subprocess.run([binary, str(manifest), *map(str, paths), mode, str(owner), str(allocate)], capture_output=True, text=True, timeout=10)
                assert p.returncode == 0, (journal, mode, p.returncode, p.stdout, p.stderr)
                assert tuple(map(int, p.stdout.strip().split(":"))) == expected, (journal, mode, p.stdout, expected)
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
                for i, (db, cut) in enumerate(zip(dbs, (a, b))):
                    assert db.execute(f"SELECT after_id,digest FROM {CURSORS[i]}").fetchone() == (cut, seals[cut])
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                receipts = target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first").fetchall()
                tail = 0
                for first, last, prior, seal in receipts:
                    assert (first, prior, seal) == (tail + 1, seals[tail], seals[last])
                    tail = last
                assert tail == b
                if a == b == head:
                    assert rows_hash(source, schema) == rows_hash(target, schema)
                checks += 1

            def result(status, reads=0, resolution=0, has=0, obs=0, revobs=0, rev=0, ref=0, payload=0, first=0, last=0):
                return status, reads, resolution, has, obs, revobs, rev, ref, payload, first, last

            check("source-deny", result(-1, 2), 0, 0, 0)
            check("proof", result(0, 2, 1, 1, 1, 1, 1, 1, 1), 3, 3, 3)
            before = source.execute("SELECT digest FROM ci_source_revision WHERE owner=2").fetchone()[0]
            check("proof", result(0, 2, 1, 1, 2, 2, 1, 1, 1), 5, 5, 5)
            check("changed", result(0, 2, 1, 1, 3, 3, 2, 1, 1), 7, 7, 7)
            changed = source.execute("SELECT digest FROM ci_source_revision WHERE owner=2").fetchone()[0]
            assert before != changed
            check("unavailable", result(0, 1, 5, 0, 4), 8, 8, 8)
            assert source.execute("SELECT revision,status,digest FROM ci_source_revision WHERE owner=2").fetchone() == (2, 1, changed)
            check("unenrolled", result(0, 1, 3, 0, 5), 9, 9, 9)
            check("invalid-probe", result(0, 1, 6, 0, 6), 10, 10, 10)
            check("generation", result(0, 1, 4, 0, 7), 11, 11, 11)
            check("exact-generation", result(0, 2, 4, 1, 8, 4, 2), 13, 13, 13)
            check("exact-unavailable", result(0, 2, 5, 1, 9, 5, 2), 15, 15, 15)
            check("exact-unenrolled", result(0, 2, 3, 1, 10, 6, 2), 17, 17, 17)
            check("invalid-exact", result(0, 2, 6, 1, 11, 7, 2), 19, 19, 19)
            check("missing", result(0, 2, 2, 1, 12, 8, 3), 21, 21, 21)
            assert source.execute("SELECT known,digest FROM ci_source_revision WHERE owner=2").fetchone() == (2, None)
            check("normal", result(0, 2, 1, 1, 13, 9, 4, 1, 1), 23, 23, 23)
            check("competing", result(1, 2), 24, 24, 24)
            assert source.execute("SELECT observation FROM ci_owner_probe WHERE owner=2").fetchone() == (14,)
            assert source.execute("SELECT observation FROM ci_source_revision WHERE owner=2").fetchone() == (9,)
            check("project-deny", result(3, 2), 26, 24, 24)
            check("normal", result(2), 26, 24, 24)
            check("recover", result(1, first=25, last=26), 26, 24, 26)
            check("normal", result(2), 26, 24, 26)
            check("recover", result(3, first=25, last=26), 26, 26, 26)
            check("recover", result(0), 26, 26, 26)
            check("ack-deny", result(3, 2), 28, 26, 28)
            check("normal", result(2), 28, 26, 28)
            check("recover", result(3, first=27, last=28), 28, 28, 28)
            check("normal", result(0, 2, 1, 1, 17, 12, 4, 1, 1), 30, 30, 30)
            check("normal", result(-1), 30, 30, 30, owner=7, allocate=1)
            check("normal", result(0, 2, 1, 1, 1, 1, 1, 0, 1), 32, 32, 32, owner=7, allocate=0)
            check("normal", result(0, 2, 1, 1, 1, 1, 1, 0, 1), 34, 34, 34, owner=1, allocate=0)
            check("normal", result(0, 2, 1, 1, 2, 2, 1, 2, 1), 37, 37, 37, owner=1, allocate=1)
            assert source.execute("SELECT id,owner,native_id FROM ci_ref ORDER BY id").fetchall() == [(1, 2, 9), (2, 1, 9)]
            check("knowledge-deny", result(-1), 37, 37, 37)
            check("knowledge-deny-mirror", result(-1), 37, 37, 37)
            check("knowledge", result(0), 37, 37, 37)
            assert target.execute("SELECT * FROM ci_test_outcome").fetchall() == [(1,)]

            # Keep the external witness in sync only with deliberate
            # disposable fixture catalog changes; retained row digests
            # and source/target cursor identities are not rewritten.
            def reseal():
                for db in dbs:
                    db.commit()
                record = json.loads(manifest.read_text(encoding="ascii"))
                record["catalogs"] = {name: catalog(db).hex() for name, db in zip(("episodic", "knowledge"), dbs)}
                manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")

            # An ordinary semantic side effect is allowed during typed
            # projection but must not cause full canonical scans again.
            target.execute("CREATE TRIGGER ci_test_local_effect AFTER UPDATE ON ci_owner_probe WHEN new.owner=2 BEGIN INSERT INTO ci_test_outcome VALUES(42); END")
            reseal()
            check("proof", result(0, 2, 1, 1, 18, 13, 4, 1, 1), 39, 39, 39)
            assert target.execute("SELECT * FROM ci_test_outcome ORDER BY id").fetchall() == [(1,), (42,)]
            target.execute("DROP TRIGGER ci_test_local_effect")

            # An additional canonical target mutation must disqualify
            # the witness and fail the original complete comparison.
            target.execute("CREATE TRIGGER ci_test_extra_canonical AFTER UPDATE ON ci_owner_probe WHEN new.owner=2 BEGIN UPDATE ci_owner_probe SET observation=observation+1 WHERE owner=1; END")
            reseal()
            check("proof-fallback", result(-1, 2), 39, 39, 39)
            assert target.execute("SELECT observation FROM ci_owner_probe WHERE owner=1").fetchone() == (2,)
            target.execute("DROP TRIGGER ci_test_extra_canonical")

            # A missing capture cannot be inferred from a valid trigger
            # name set or a contiguous tail. Independent old/new images
            # disagree; the source mutation must be rolled back.
            source.execute("DROP TRIGGER r2_ci_projection_ci_owner_probe_update_v1")
            reseal()
            check("proof-fallback", result(-1, 2), 39, 39, 39)
            assert source.execute("SELECT observation FROM ci_owner_probe WHERE owner=2").fetchone() == (18,)
            for db in dbs:
                db.close()
    print(f"prepared evidence adapter: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
