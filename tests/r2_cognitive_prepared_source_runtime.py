"""Native C grouping over SQL capture triggers on detached synthetic roles."""
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import TOKENS, PLACEMENT, catalog, CURSORS
from r2_cognitive_prepared_cut_runtime import setup, schema_hash, rows_hash, TABLES, E, G, O, R, RECEIPT, digest


def row_expression(alias, columns):
    cells = []
    for column in columns:
        value = f"{alias}.{column}"
        cells.append(f"json_array(typeof({value}),CASE WHEN typeof({value})='blob' "
                     f"THEN hex({value}) ELSE {value} END)")
    return "json_array(" + ",".join(cells) + ")"


def capture(db):
    db.execute(f"DROP TABLE {O}")
    db.execute(f"CREATE TABLE {O}(id INTEGER PRIMARY KEY CHECK(id=1),first INTEGER NOT NULL REFERENCES {G}(first) DEFERRABLE INITIALLY DEFERRED)")
    for table, columns in TABLES.items():
        for action in ("insert", "update", "delete"):
            old = "NULL" if action == "insert" else row_expression("OLD", columns)
            new = "NULL" if action == "delete" else row_expression("NEW", columns)
            db.execute(f"CREATE TRIGGER r2_ci_projection_{table}_{action}_v1 AFTER {action.upper()} ON {table} "
                       f"BEGIN INSERT INTO {E}(entity,operation,before_row,after_row) VALUES('{table}','{action}',{old},{new}); END")
    db.execute(f"CREATE TRIGGER {E}_group_guard BEFORE INSERT ON {E} WHEN NOT EXISTS(SELECT 1 FROM {O} WHERE id=1) "
               "BEGIN SELECT RAISE(ABORT,'projection writer requires a transaction group'); END")
    db.execute(f"CREATE TRIGGER {R}_group_guard BEFORE INSERT ON {R} WHEN NOT EXISTS(SELECT 1 FROM {O} WHERE id=1 AND first<=new.first) "
               "BEGIN SELECT RAISE(ABORT,'reference replacement requires a transaction group'); END")


def run(binary):
    checks = 0
    for journal in ("DELETE", "WAL"):
        with tempfile.TemporaryDirectory(prefix="r2-prepared-source-") as tmp:
            root = Path(tmp)
            paths = [root / f"{i}.db" for i in range(2)]
            source, target = dbs = [sqlite3.connect(p) for p in paths]
            for i, db in enumerate(dbs):
                db.execute(f"PRAGMA journal_mode={journal}")
                setup(db, i)
            capture(source)
            source.execute("CREATE TABLE ci_test_source_audit(observation INTEGER)")
            source.execute("CREATE TABLE ci_turn_gap_progress(scan_id INTEGER,native_id INTEGER,through_scan INTEGER,through_native INTEGER)")
            source.execute("CREATE TRIGGER ci_test_owner_update AFTER UPDATE ON ci_owner_probe BEGIN INSERT INTO ci_test_source_audit VALUES(new.observation); END")
            target.execute("CREATE TABLE ci_test_target_audit(old INTEGER)")
            target.execute("CREATE TRIGGER ci_test_replace BEFORE INSERT ON ci_ref BEGIN INSERT INTO ci_test_target_audit SELECT native_id FROM ci_ref WHERE id=new.id; END")
            target.execute("CREATE TABLE ci_test_fk(ref INTEGER REFERENCES ci_ref(id))")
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
            def check(mode, status, head, a, b, src_refs, dst_refs, src_obs=1, dst_obs=1, audit=(), group=(0, 0), busy=None):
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
                assert source.execute(f"SELECT count(*) FROM {O}").fetchone() == (0,)
                assert source.execute(f"SELECT COALESCE(max(sequence),0),count(*) FROM {E}").fetchone() == (head, head)
                tail, seals = 0, {0: base}
                for first, last, seal in source.execute(f"SELECT first,last,digest FROM {G} ORDER BY first"):
                    assert first == tail + 1
                    events = source.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM {E} WHERE sequence BETWEEN ? AND ? ORDER BY sequence", (first, last)).fetchall()
                    spans = source.execute(f"SELECT first,last FROM {R} WHERE first BETWEEN ? AND ? ORDER BY first", (first, last)).fetchall()
                    assert seal == digest(events, spans)
                    tail = last
                    seals[last] = seal
                assert tail == head
                for i, (db, pos, refs, obs) in enumerate(zip(dbs, (a, b), (src_refs, dst_refs), (src_obs, dst_obs))):
                    assert db.execute(f"SELECT after_id,digest FROM {CURSORS[i]}").fetchone() == (pos, seals[pos])
                    assert db.execute("SELECT id,native_id FROM ci_ref ORDER BY id").fetchall() == refs
                    assert db.execute("SELECT observation FROM ci_owner_probe").fetchone() == (obs,)
                    assert db.execute("SELECT observation FROM ci_source_revision").fetchone() == (obs,)
                    assert db.execute("PRAGMA foreign_key_check").fetchall() == []
                    db.execute("BEGIN IMMEDIATE")
                    db.rollback()
                assert source.execute("SELECT observation FROM ci_test_source_audit").fetchall() == [(n,) for n in range(2,src_obs+1)]
                assert target.execute("SELECT old FROM ci_test_target_audit").fetchall() == [(n,) for n in audit]
                assert target.execute(f"SELECT COALESCE(max(last),0) FROM {RECEIPT}").fetchone() == (b,)
                checks += 1
            seed = [(1, 3)]
            check("noop", 0, 0, 0, 0, seed, seed)
            check("identity", 0, 0, 0, 0, seed, seed)
            for mode in ("stale", "deny-event", "deny-span", "deny-commit", "deny-pragma", "deny-role", "deny-target", "commit-deny", "delete"):
                check(mode, -1, 0, 0, 0, seed, seed)
            check("batch", -1, 0, 0, 0, seed, seed, busy=source)
            check("batch", -1, 0, 0, 0, seed, seed, busy=target)
            batch = [(1, 3), (2, 8)]
            check("batch", 1, 3, 0, 0, batch, seed, 2, 1, group=(1, 3))
            check("replace", -1, 3, 0, 0, batch, seed, 2, 1)
            check("project", 1, 3, 0, 3, batch, batch, 2, 2, group=(1, 3))
            check("replace", -1, 3, 0, 3, batch, batch, 2, 2)
            check("ack", 3, 3, 3, 3, batch, batch, 2, 2, group=(1, 3))
            replaced = [(1, 9), (2, 8)]
            check("replace", 1, 5, 3, 3, replaced, batch, 2, 2, group=(4, 5))
            assert source.execute(f"SELECT first,last FROM {R}").fetchall() == [(4, 5)]
            check("project", 1, 5, 3, 5, replaced, replaced, 2, 2, (3,), (4, 5))
            check("ack", 3, 5, 5, 5, replaced, replaced, 2, 2, (3,), (4, 5))
            check("delete", -1, 5, 5, 5, replaced, replaced, 2, 2, (3,))
            check("noop", 0, 5, 5, 5, replaced, replaced, 2, 2, (3,))
            check("proof-retry", -1, 5, 5, 5, replaced, replaced, 2, 2, (3,))
            # Exercise the actual same-handle proof through a local-only
            # write, canonical no-op fallback, direct preview, target
            # publication and separate ACK at an established nonzero cut.
            check("proof-cycle", 3, 7, 7, 7, replaced, replaced, 3, 3, (3,), (6, 7))
            assert source.execute("SELECT * FROM ci_turn_gap_progress").fetchall() == [(1,2,3,4)]
            # The original target BEFORE INSERT audit is an extra write,
            # so the typed REPLACE must retain the complete replay check.
            replaced_again = [(1, 10), (2, 8)]
            check("proof-cycle-side-effect", 3, 9, 9, 9, replaced_again, replaced_again, 3, 3, (3,9), (8,9))
            # An extra compiled staging metadata trigger forces the
            # existing complete checks rather than certifying local-only.
            source.execute("CREATE TABLE ci_test_meta_audit(first INTEGER)")
            source.execute(f"CREATE TRIGGER ci_test_meta_append AFTER INSERT ON {O} BEGIN INSERT INTO ci_test_meta_audit VALUES(new.first); END")
            source.commit()
            record["catalogs"]["episodic"] = catalog(source).hex()
            manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")
            check("proof-meta-fallback", 0, 9, 9, 9, replaced_again, replaced_again, 3, 3, (3,9))
            assert source.execute("SELECT first FROM ci_test_meta_audit").fetchall() == [(10,)]
            source.execute("DROP TRIGGER ci_test_meta_append")
            # A resealed catalog without one capture trigger must still fail
            # the full canonical source/preview equality check.
            source.execute("DROP TRIGGER r2_ci_projection_ci_ref_update_v1")
            source.commit()
            record["catalogs"]["episodic"] = catalog(source).hex()
            manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")
            check("uncaptured", -1, 9, 9, 9, replaced_again, replaced_again, 3, 3, (3,9))
            check("proof-uncaptured", -1, 9, 9, 9, replaced_again, replaced_again, 3, 3, (3,9))
            source.close()
            target.close()
    print(f"prepared source capture: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
