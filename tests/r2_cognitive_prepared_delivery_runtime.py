"""Independent durable group publication/ACK with reopened synthetic roles."""
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import TOKENS, PLACEMENT, catalog, CURSORS
from r2_cognitive_prepared_cut_runtime import setup, schema_hash, rows_hash, E, G, RECEIPT, digest, image


def run(binary):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-delivery-") as tmp:
            root = Path(tmp)
            paths = [root / f"{i}.db" for i in range(2)]
            source, target = dbs = [sqlite3.connect(p) for p in paths]
            for i, db in enumerate(dbs):
                db.execute(f"PRAGMA journal_mode={journal}")
                setup(db, i)
            target.execute("CREATE TABLE ci_test_audit(id INTEGER PRIMARY KEY,native_id INTEGER)")
            target.execute("CREATE TRIGGER ci_test_audit_update AFTER UPDATE ON ci_ref BEGIN INSERT INTO ci_test_audit(native_id) VALUES(new.native_id); END")
            target.execute("CREATE TABLE ci_test_knowledge(ref INTEGER REFERENCES ci_ref(id))")
            target.execute("CREATE TABLE ci_test_fk(ref INTEGER REFERENCES ci_ref(id))")
            target.execute("CREATE TABLE ci_test_parent(id INTEGER PRIMARY KEY)")
            target.execute("CREATE TABLE ci_test_deferred(ref INTEGER REFERENCES ci_test_parent(id) DEFERRABLE INITIALLY DEFERRED)")
            target.execute("CREATE TRIGGER ci_test_deferred_update AFTER UPDATE ON ci_ref WHEN new.native_id=12 BEGIN INSERT INTO ci_test_deferred VALUES(999); END")
            target.execute("INSERT INTO ci_test_fk VALUES(1)")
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
            ref = lambda n: image(("integer", 1), token, ("integer", 2), ("integer", n))
            seals = {0: base}

            def publish(rows, new_native):
                seal = digest(rows, ())
                source.executemany(f"INSERT INTO {E} VALUES(?,?,?,?,?)", rows)
                source.execute(f"INSERT INTO {G} VALUES(?,?,?)", (rows[0][0], rows[-1][0], seal))
                if new_native is None:
                    source.execute("DELETE FROM ci_ref WHERE id=1")
                else:
                    source.execute("UPDATE ci_ref SET native_id=? WHERE id=1", (new_native,))
                source.commit()
                seals[rows[-1][0]] = seal

            def check(mode, status, a, b, native, audit, knowledge=0, group=(0, 0), busy=None):
                nonlocal checks
                for db in dbs:
                    db.commit()
                if busy is not None:
                    busy.execute("BEGIN IMMEDIATE")
                try:
                    p = subprocess.run([binary, str(manifest), *map(str, paths), mode], capture_output=True, text=True, timeout=10)
                    assert p.returncode == 0, (journal, mode, p.returncode, p.stdout, p.stderr)
                    assert p.stdout.strip() == f"{status}:{group[0]}:{group[1]}", (journal, mode, p.stdout, status, group)
                finally:
                    if busy is not None:
                        busy.rollback()
                assert source.execute(f"SELECT after_id,digest FROM {CURSORS[0]}").fetchone() == (a, seals[a])
                assert target.execute(f"SELECT after_id,digest FROM {CURSORS[1]}").fetchone() == (b, seals[b])
                receipts = target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first").fetchall()
                tail, prior = 0, base
                for first, last, prev, seal in receipts:
                    assert (first, prev, seal) == (tail + 1, prior, seals[last])
                    tail, prior = last, seal
                assert tail == b
                assert target.execute("SELECT native_id FROM ci_ref WHERE id=1").fetchone() == (native,)
                assert target.execute("SELECT native_id FROM ci_test_audit ORDER BY id").fetchall() == [(n,) for n in audit]
                assert target.execute("SELECT count(*) FROM ci_test_knowledge").fetchone() == (knowledge,)
                for db in dbs:
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                checks += 1

            check("project", 0, 0, 0, 3, [])
            check("ack", 0, 0, 0, 3, [])
            check("knowledge", 0, 0, 0, 3, [], 1)
            publish([(1, "ci_ref", "update", ref(3), ref(4))], 4)
            check("ack", -1, 0, 0, 3, [], 1)
            check("knowledge", -1, 0, 0, 3, [], 1)
            check("project", -1, 0, 0, 3, [], 1, busy=source)
            check("project", -1, 0, 0, 3, [], 1, busy=target)
            check("project-deny", -1, 0, 0, 3, [], 1)
            check("project", 1, 0, 1, 4, [4], 1, (1, 1))
            check("knowledge", -1, 0, 1, 4, [4], 1)
            check("ack-deny", -1, 0, 1, 4, [4], 1)
            check("project", 2, 0, 1, 4, [4], 1, (1, 1))
            # Equal cursor/receipt does not excuse a different final image.
            target.execute("UPDATE ci_ref SET native_id=9")
            check("project", -1, 0, 1, 9, [4, 9], 1)
            check("ack", -1, 0, 1, 9, [4, 9], 1)
            target.execute("UPDATE ci_ref SET native_id=4")
            check("ack", 3, 1, 1, 4, [4, 9, 4], 1, (1, 1))
            check("project", 0, 1, 1, 4, [4, 9, 4], 1)
            check("ack", 0, 1, 1, 4, [4, 9, 4], 1)
            check("knowledge", 0, 1, 1, 4, [4, 9, 4], 2)
            # Two pending groups: only the first is applied/ACKed per unit.
            publish([(2, "ci_ref", "update", ref(4), ref(5)), (3, "ci_ref", "update", ref(5), ref(6))], 6)
            publish([(4, "ci_ref", "update", ref(6), ref(7))], 7)
            check("project", 1, 1, 3, 6, [4, 9, 4, 5, 6], 2, (2, 3))
            check("project", 2, 1, 3, 6, [4, 9, 4, 5, 6], 2, (2, 3))
            check("ack", 3, 3, 3, 6, [4, 9, 4, 5, 6], 2, (2, 3))
            check("knowledge", -1, 3, 3, 6, [4, 9, 4, 5, 6], 2)
            check("project", 1, 3, 4, 7, [4, 9, 4, 5, 6, 7], 2, (4, 4))
            # A changed, unrelated canonical row also prevents final ACK.
            target.execute("UPDATE ci_owner_probe SET observation=2")
            check("ack", -1, 3, 4, 7, [4, 9, 4, 5, 6, 7], 2)
            target.execute("UPDATE ci_owner_probe SET observation=1")
            check("ack", 3, 4, 4, 7, [4, 9, 4, 5, 6, 7], 2, (4, 4))
            check("knowledge", 0, 4, 4, 7, [4, 9, 4, 5, 6, 7], 3)
            # A cold pending prefix and a cold replay prefix each retain
            # their independently validated receipts across warm recovery.
            audit = [4, 9, 4, 5, 6, 7]
            publish([(5, "ci_ref", "update", ref(7), ref(8))], 8)
            publish([(6, "ci_ref", "update", ref(8), ref(9))], 9)
            audit.extend((8, 9))
            check("owned-backlog", 3, 6, 6, 9, audit, 3, (6, 6))
            publish([(7, "ci_ref", "update", ref(9), ref(10))], 10)
            publish([(8, "ci_ref", "update", ref(10), ref(11))], 11)
            audit.append(10)
            check("project", 1, 6, 7, 10, audit, 3, (7, 7))
            audit.append(11)
            check("owned-replay-backlog", 3, 8, 8, 11, audit, 3, (8, 8))
            # The exact typed image can succeed while a local trigger
            # creates deferred FK debt. A cold proof must not hide it.
            publish([(9, "ci_ref", "update", ref(11), ref(12))], 12)
            check("owned-reject-fk", -1, 8, 8, 11, audit, 3)
            assert target.execute("SELECT count(*) FROM ci_test_deferred").fetchone() == (0,)
            target.execute("INSERT INTO ci_test_parent VALUES(999)")
            audit.append(12)
            check("project", 1, 8, 9, 12, audit, 3, (9, 9))
            check("ack", 3, 9, 9, 12, audit, 3, (9, 9))
            assert target.execute("SELECT ref FROM ci_test_deferred").fetchall() == [(999,)]
            # Target FK refusal: no projection receipt, cursor, or ACK.
            publish([(10, "ci_ref", "delete", ref(12), None)], None)
            check("project", -1, 9, 9, 12, audit, 3)
            check("ack", -1, 9, 9, 12, audit, 3)
            source.close()
            target.close()
    print(f"prepared group delivery: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
