"""Cross-language current-cut checks; synthetic detached roles, not a scheduler."""
import hashlib
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

from r2_cognitive_prepared_role_runtime import TOKENS, PLACEMENT, catalog, seed, guard, CURSORS
from r2_cognitive_prepared_group_runtime import E, G, O, R, digest, image

from r2_cognitive_prepared_cut_verification import RECEIPT, TABLES, KEYS, schema_hash, rows_hash

def setup(db, role):
    seed(db, role)
    if role:
        for name in TABLES:
            db.execute(f"DROP TABLE {name}")
    db.execute("CREATE TABLE ci_ref(id INTEGER PRIMARY KEY,generation BLOB,owner INTEGER,native_id INTEGER)")
    db.execute("CREATE TABLE ci_owner_probe(owner INTEGER PRIMARY KEY,observation INTEGER,status INTEGER,generation BLOB)")
    db.execute("CREATE TABLE ci_source_revision(generation BLOB,owner INTEGER,native_id INTEGER,observation INTEGER,revision INTEGER,status INTEGER,known INTEGER,format INTEGER,digest BLOB,PRIMARY KEY(generation,owner,native_id))")
    db.execute("INSERT INTO ci_ref VALUES(1,?,2,3)", (TOKENS[0],))
    db.execute("INSERT INTO ci_owner_probe VALUES(2,1,1,?)", (TOKENS[0],))
    db.execute("INSERT INTO ci_source_revision VALUES(?,2,3,1,1,1,1,1,?)", (TOKENS[0], b"d" * 32))
    if role:
        for name in TABLES:
            for action in ("INSERT", "UPDATE", "DELETE"):
                db.execute(guard(name, action))
        db.create_function("r2_ci_apply_projection_v1", 0, lambda: 1)
        db.execute(f"CREATE TABLE {RECEIPT}(first INTEGER PRIMARY KEY,last INTEGER UNIQUE,prior BLOB,digest BLOB)")
    else:
        db.execute(f"CREATE TABLE {E}(sequence INTEGER PRIMARY KEY AUTOINCREMENT,entity TEXT,operation TEXT,before_row TEXT,after_row TEXT)")
        db.execute(f"CREATE TABLE {G}(first INTEGER PRIMARY KEY,last INTEGER UNIQUE,digest BLOB)")
        db.execute(f"CREATE TABLE {O}(id INTEGER PRIMARY KEY,first INTEGER)")
        db.execute(f"CREATE TABLE {R}(first INTEGER PRIMARY KEY,last INTEGER UNIQUE)")
    db.commit()


def run(binary):
    with tempfile.TemporaryDirectory(prefix="r2-prepared-cut-") as tmp:
        root = Path(tmp)
        paths = [root / f"{i}.db" for i in range(2)]
        source, target = dbs = [sqlite3.connect(p) for p in paths]
        for i, db in enumerate(dbs):
            setup(db, i)
        schema, base = schema_hash(source), rows_hash(source, schema_hash(source))
        assert schema == schema_hash(target) and base == rows_hash(target, schema)
        manifest = root / "split-projection.json"
        record = {"format": 3, "placement": PLACEMENT.hex(), "delivery": [v.hex() for v in (*TOKENS, schema, base)],
                  "catalogs": {name: catalog(db).hex() for name, db in zip(("episodic", "knowledge"), dbs)}}
        manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")
        for i, db in enumerate(dbs):
            db.execute(f"UPDATE {CURSORS[i]} SET schema_hash=?,base_hash=?,digest=?", (schema, base, base))
        checks = 0

        def check(code=0, after=0, mode="write"):
            nonlocal checks
            for db in dbs:
                db.commit()
            p = subprocess.run([binary, str(manifest), *map(str, paths), mode], capture_output=True, text=True, timeout=10)
            assert p.returncode == code, (checks, p.returncode, p.stdout, p.stderr)
            if code == 0:
                assert p.stdout.strip() == str(after), p.stdout
            checks += 1

        def cursor(db, role, after, seal):
            db.execute(f"UPDATE {CURSORS[role]} SET after_id=?,digest=?", (after, seal))

        check()
        # Verify the unchanged external digest format, not merely equal
        # hashes on two roles. Exercise the full signed-SQLite integer
        # range, binary hex (including high bytes), and conditional nulls.
        maximum = (1 << 63) - 1
        mixed_token = bytes(range(240, 256))
        for db in dbs:
            db.execute("INSERT INTO ci_ref VALUES(?,?,6,?)",
                       (maximum, mixed_token, maximum))
            db.execute("INSERT INTO ci_owner_probe VALUES(7,?,3,NULL)", (maximum,))
            db.execute("INSERT INTO ci_owner_probe VALUES(6,1,5,?)", (mixed_token,))
            db.executemany("INSERT INTO ci_source_revision VALUES(?,?,?,?,?,?,?,?,?)", [
                (mixed_token, 7, 1, maximum, 0, 3, 0, 1, None),
                (mixed_token, 7, 2, maximum, maximum, 2, 2, 1, None),
                (mixed_token, 7, 3, maximum, maximum, 1, 1, 1, bytes(32)),
            ])
        mixed_base = rows_hash(source, schema)
        assert mixed_base != base and mixed_base == rows_hash(target, schema)
        record["delivery"][-1] = mixed_base.hex()
        manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")
        for i, db in enumerate(dbs):
            db.execute(f"UPDATE {CURSORS[i]} SET base_hash=?,digest=?", (mixed_base, mixed_base))
        check()
        for i, db in enumerate(dbs):
            db.execute("DELETE FROM ci_ref WHERE id=?", (maximum,))
            db.execute("DELETE FROM ci_owner_probe WHERE owner IN (6,7)")
            db.execute("DELETE FROM ci_source_revision WHERE generation=?", (mixed_token,))
            db.execute(f"UPDATE {CURSORS[i]} SET base_hash=?,digest=?", (base, base))
        record["delivery"][-1] = base.hex()
        manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")
        assert rows_hash(source, schema) == rows_hash(target, schema) == base
        check()
        check(1, mode="read")
        target.execute("UPDATE ci_ref SET native_id=4")
        check(1)
        source.execute("UPDATE ci_ref SET native_id=4")
        check(1)  # Equal rows are not enough at a zero/seed cut.
        for db in dbs:
            db.execute("UPDATE ci_ref SET native_id=3")
        check()
        token = ("blob", TOKENS[0].hex().upper())
        ref = lambda native: image(("integer", 1), token, ("integer", 2), ("integer", native))
        row1 = (1, "ci_ref", "update", ref(3), ref(4))
        seal1 = digest([row1], ())
        source.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)", row1)
        source.execute(f"INSERT INTO {G} VALUES(1,1,?)", (seal1,))
        source.execute("UPDATE ci_ref SET native_id=4")
        check(1)  # Undelivered source group.
        target.execute("UPDATE ci_ref SET native_id=4")
        target.execute(f"INSERT INTO {RECEIPT} VALUES(1,1,?,?)", (base, seal1))
        cursor(target, 1, 1, seal1)
        check(1)  # Target committed, source ACK still pending.
        cursor(source, 0, 1, seal1)
        check(after=1)
        row2 = (2, "ci_ref", "update", ref(4), ref(5))
        seal2 = digest([row2], ())
        source.execute(f"INSERT INTO {E} VALUES(?,?,?,?,?)", row2)
        source.execute(f"INSERT INTO {G} VALUES(2,2,?)", (seal2,))
        source.execute("UPDATE ci_ref SET native_id=5")
        cursor(source, 0, 2, seal2)
        check(1)  # Source ACK ahead of target.
        target.execute("UPDATE ci_ref SET native_id=5")
        target.execute(f"INSERT INTO {RECEIPT} VALUES(2,2,?,?)", (seal1, seal2))
        cursor(target, 1, 2, seal2)
        check(after=2)
        target.execute(f"UPDATE {RECEIPT} SET prior=? WHERE first=2", (base,))
        check(1)
        target.execute(f"UPDATE {RECEIPT} SET prior=? WHERE first=2", (seal1,))
        target.execute(f"DELETE FROM {RECEIPT} WHERE first=1")
        check(1)
        target.execute(f"INSERT INTO {RECEIPT} VALUES(1,1,?,?)", (base, seal1))
        source.execute(f"UPDATE {G} SET digest=? WHERE first=1", (base,))
        check(1)
        source.execute(f"UPDATE {G} SET digest=? WHERE first=1", (seal1,))
        source.execute(f"UPDATE {E} SET after_row=? WHERE sequence=2", (ref(6),))
        check(1)  # Source ACK tail event changed despite unchanged receipt.
        source.execute(f"UPDATE {E} SET after_row=? WHERE sequence=2", (ref(5),))
        target.execute("UPDATE ci_source_revision SET digest=?", (b"e" * 32,))
        check(1)
        target.execute("UPDATE ci_source_revision SET digest=?", (b"d" * 32,))
        cursor(target, 1, 2, base)
        check(1)
        cursor(target, 1, 2, seal2)
        source.execute(f"INSERT INTO {O} VALUES(1,3)")
        check(1)
        source.execute(f"DELETE FROM {O}")
        check(after=2)
        for db in dbs:
            db.execute("UPDATE ci_owner_probe SET status=2")
        check(1)  # Invalid typed row on both roles.
        for db in dbs:
            db.execute("UPDATE ci_owner_probe SET status=1")
        target.execute(f"UPDATE {CURSORS[1]} SET schema_hash=?", (base,))
        check(1)
        target.execute(f"UPDATE {CURSORS[1]} SET schema_hash=?", (schema,))
        # Matching invalid native values must still fail at a nonzero
        # cut, where equal canonical hashes alone would otherwise suffice.
        for change, repair in (
            (("UPDATE ci_ref SET generation=?", (bytes(16),)),
             ("UPDATE ci_ref SET generation=?", (TOKENS[0],))),
            (("UPDATE ci_ref SET generation=?", (b"x" * 15,)),
             ("UPDATE ci_ref SET generation=?", (TOKENS[0],))),
            (("UPDATE ci_ref SET native_id=?", (1.5,)),
             ("UPDATE ci_ref SET native_id=5", ())),
            (("UPDATE ci_ref SET native_id=?", ("not an integer",)),
             ("UPDATE ci_ref SET native_id=5", ())),
            (("UPDATE ci_owner_probe SET generation=NULL", ()),
             ("UPDATE ci_owner_probe SET generation=?", (TOKENS[0],))),
            (("UPDATE ci_source_revision SET revision=2", ()),
             ("UPDATE ci_source_revision SET revision=1", ())),
            (("UPDATE ci_source_revision SET known=0", ()),
             ("UPDATE ci_source_revision SET known=1", ())),
            (("UPDATE ci_source_revision SET digest=NULL", ()),
             ("UPDATE ci_source_revision SET digest=?", (b"d" * 32,))),
        ):
            for db in dbs:
                db.execute(*change)
            check(1)
            for db in dbs:
                db.execute(*repair)
        check(after=2)
        # Unequal stream length in either direction is not a current cut.
        source.execute("INSERT INTO ci_ref VALUES(2,?,2,6)", (TOKENS[0],))
        check(1)
        source.execute("DELETE FROM ci_ref WHERE id=2")
        target.execute("INSERT INTO ci_ref VALUES(2,?,2,6)", (TOKENS[0],))
        check(1)
        target.execute("DELETE FROM ci_ref WHERE id=2")
        check(after=2)
        # Even externally resealed catalog and cursor schema claims cannot
        # authorize a schema that differs from the independent projection seal.
        target.execute("ALTER TABLE ci_ref ADD COLUMN extra INTEGER")
        target.commit()
        record["catalogs"]["knowledge"] = catalog(target).hex()
        manifest.write_text(json.dumps(record, sort_keys=True) + "\n", encoding="ascii")
        check(1)
        for db in dbs:
            db.close()
        print(f"prepared current cut: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
