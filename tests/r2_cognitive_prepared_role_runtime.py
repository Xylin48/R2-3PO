"""Small cross-language identity fixture; not a prepared scheduler or cut proof."""
import hashlib
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile


TOKENS = tuple(bytes([i]) * 16 for i in range(1, 7))
SCHEMA, BASE, PLACEMENT = b"s" * 32, b"b" * 32, b"p" * 16
FIELDS = "workspace,queue,target,journal,stream,knowledge,schema_hash,base_hash"
TABLES = ("ci_ref", "ci_owner_probe", "ci_source_revision")
CURSORS = ("r2_ci_projection_group_ack_v1", "r2_ci_projection_group_target_v1")


def catalog(db):
    # Same byte-level format as physical_catalog_digest and split_catalog_digest.
    physical = hashlib.sha256(b"R2-CI-layout-catalog-v1")
    for row in db.execute("SELECT type,name,tbl_name,sql FROM main.sqlite_schema "
                          "WHERE name NOT GLOB 'sqlite_*' ORDER BY type,name"):
        for field in row:
            data = field.encode("utf-8")
            physical.update(len(data).to_bytes(8, "big") + data)
    digest = hashlib.sha256(b"R2-CI-split-catalog-v1\0" + physical.digest())
    for name, in db.execute("SELECT name FROM main.sqlite_schema WHERE type='trigger' ORDER BY tbl_name,rowid"):
        data = name.encode("utf-8")
        digest.update(len(data).to_bytes(8, "big") + data)
    return digest.digest()


def guard(table, action):
    return (f"CREATE TRIGGER {table}_{action.lower()}_projection_only BEFORE {action} ON {table} "
            "WHEN r2_ci_apply_projection_v1() IS NOT 1 "
            "BEGIN SELECT RAISE(ABORT,'canonical mirror belongs to projection'); END")


def seed(db, role):
    db.execute(f"PRAGMA application_id={1379021641 if role == 0 else 0x5232434B}")
    db.execute("PRAGMA user_version=1")
    db.execute("CREATE TABLE r2_ci_split_role_v1(id INTEGER PRIMARY KEY CHECK(id=1),"
               "placement BLOB NOT NULL CHECK(typeof(placement)='blob' AND length(placement)=16),"
               "role TEXT NOT NULL CHECK(role IN ('episodic','knowledge')))")
    db.execute("INSERT INTO r2_ci_split_role_v1 VALUES(1,?,?)", (PLACEMENT, ("episodic", "knowledge")[role]))
    table = CURSORS[role]
    db.execute(f"CREATE TABLE {table}(id INTEGER PRIMARY KEY CHECK(id=1),"
               "workspace BLOB NOT NULL,queue BLOB NOT NULL,target BLOB NOT NULL,"
               "journal BLOB NOT NULL,stream BLOB NOT NULL,knowledge BLOB NOT NULL,"
               "schema_hash BLOB NOT NULL,base_hash BLOB NOT NULL,"
               "after_id INTEGER NOT NULL CHECK(typeof(after_id)='integer' AND after_id>=0),"
               "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32))")
    db.execute(f"INSERT INTO {table} VALUES(1,?,?,?,?,?,?,?,?,0,?)", (*TOKENS, SCHEMA, BASE, BASE))
    if role == 0:
        db.execute("CREATE TABLE ci_runtime_set_v1(workspace BLOB,queue BLOB,target BLOB,journal BLOB)")
        db.execute("INSERT INTO ci_runtime_set_v1 VALUES(?,?,?,?)", TOKENS[:4])
        for name, token in (("ci_consolidation_meta", TOKENS[2]), ("ci_change_meta", TOKENS[3])):
            db.execute(f"CREATE TABLE {name}(id INTEGER PRIMARY KEY,token BLOB)")
            db.execute(f"INSERT INTO {name} VALUES(1,?)", (token,))
        db.execute("CREATE TABLE r2_ci_projection_source_v1(id INTEGER PRIMARY KEY,"
                   "workspace BLOB,queue BLOB,target BLOB,journal BLOB,stream BLOB)")
        db.execute("INSERT INTO r2_ci_projection_source_v1 VALUES(1,?,?,?,?,?)", TOKENS[:5])
    else:
        for name in TABLES:
            db.execute(f"CREATE TABLE {name}(id INTEGER PRIMARY KEY)")
            for action in ("INSERT", "UPDATE", "DELETE"):
                db.execute(guard(name, action))
    db.commit()


def run(binary):
    with tempfile.TemporaryDirectory(prefix="r2-prepared-role-") as tmp:
        root = Path(tmp)
        paths = [root / f"{i}.db" for i in range(2)]
        dbs = [sqlite3.connect(path) for path in paths]
        for role, db in enumerate(dbs):
            seed(db, role)
        manifest = root / "split-projection.json"
        record = {"format": 3, "placement": PLACEMENT.hex(),
                  "delivery": [v.hex() for v in (*TOKENS, SCHEMA, BASE)],
                  "catalogs": {name: catalog(db).hex() for name, db in zip(("episodic", "knowledge"), dbs)}}
        original = (json.dumps(record, sort_keys=True) + "\n").encode("ascii")
        manifest.write_bytes(original)
        checks = 0

        def check(role, result=0, stdout="0", options=None, actual=None):
            nonlocal checks
            args = [binary, str(manifest), str(paths[role if actual is None else actual]), str(role)]
            if options is not None:
                args.append(options)
            proc = subprocess.run(args, capture_output=True, text=True, timeout=10)
            assert proc.returncode == result, (args, proc.returncode, proc.stdout, proc.stderr)
            if result == 0:
                assert proc.stdout.strip() == stdout, proc.stdout
            checks += 1

        check(0)
        check(1)
        check(0, 1, actual=1)
        check(1, 1, actual=0)
        for bad in (original[:-1], original + b"\n", original.replace(b'"format": 3', b'"format": 2'),
                    original.replace(PLACEMENT.hex().encode(), b"0" * 32),
                    original.replace(TOKENS[5].hex().encode(), TOKENS[4].hex().encode()),
                    original.replace(record["catalogs"]["episodic"].encode(), record["catalogs"]["episodic"].upper().encode())):
            manifest.write_bytes(bad)
            check(0, 1)
        manifest.write_bytes(original)
        check(0, 1, options="PRAGMA foreign_keys=OFF")
        check(1, 1, options="PRAGMA recursive_triggers=OFF")
        check(0, 1, options="CREATE TEMP TABLE extra(id)")
        check(1, 1, options="ATTACH ':memory:' AS extra")
        source, target = dbs
        source.execute("PRAGMA application_id=0")
        check(0, 1)
        source.execute("PRAGMA application_id=1379021641")
        source.execute("PRAGMA user_version=2")
        check(0, 1)
        source.execute("PRAGMA user_version=1")
        source.execute("UPDATE r2_ci_split_role_v1 SET placement=?", (b"q" * 16,))
        source.commit()
        check(0, 1)
        source.execute("UPDATE r2_ci_split_role_v1 SET placement=?", (PLACEMENT,))
        source.execute("UPDATE ci_runtime_set_v1 SET workspace=?", (b"q" * 16,))
        source.commit()
        check(0, 1)
        source.execute("UPDATE ci_runtime_set_v1 SET workspace=?", (TOKENS[0],))
        source.execute(f"UPDATE {CURSORS[0]} SET digest=?", (b"q" * 32,))
        source.commit()
        check(0, 1)
        # A nonzero cursor is an identity, never proof that its group exists.
        source.execute(f"UPDATE {CURSORS[0]} SET after_id=7")
        source.commit()
        check(0, stdout="7")
        source.execute(f"UPDATE {CURSORS[0]} SET after_id=0,digest=?", (BASE,))
        source.commit()
        check(0)
        target.execute("CREATE TABLE unexpected(id)")
        target.commit()
        check(1, 1)
        target.execute("DROP TABLE unexpected")
        target.commit()
        check(1)
        target.execute("CREATE TABLE r2_ci_projection_target_v1(id)")
        target.commit()
        record["catalogs"]["knowledge"] = catalog(target).hex()
        manifest.write_bytes((json.dumps(record, sort_keys=True) + "\n").encode("ascii"))
        check(1, 1)  # A sealed mixed-mode catalog is still not a grouped target.
        target.execute("DROP TABLE r2_ci_projection_target_v1")
        target.commit()
        manifest.write_bytes(original)
        source.execute("CREATE TABLE r2_ci_projection_ack_v1(id)")
        source.commit()
        record["catalogs"]["episodic"] = catalog(source).hex()
        manifest.write_bytes((json.dumps(record, sort_keys=True) + "\n").encode("ascii"))
        check(0, 1)  # The episodic exclusion is also independent of the external seal.
        source.execute("DROP TABLE r2_ci_projection_ack_v1")
        source.commit()
        record["catalogs"]["episodic"] = catalog(source).hex()
        target.execute("CREATE TRIGGER r2_ci_projection_target_v1 AFTER INSERT ON ci_ref BEGIN SELECT 1; END")
        target.commit()
        record["catalogs"]["knowledge"] = catalog(target).hex()
        manifest.write_bytes((json.dumps(record, sort_keys=True) + "\n").encode("ascii"))
        check(1, 1)  # The forbidden name is excluded regardless of object type.
        target.execute("DROP TRIGGER r2_ci_projection_target_v1")
        target.commit()
        target.execute("CREATE TABLE ci_ref_insert_projection_only(id)")
        target.commit()
        record["catalogs"]["knowledge"] = catalog(target).hex()
        manifest.write_bytes((json.dumps(record, sort_keys=True) + "\n").encode("ascii"))
        check(1)  # Only trigger rows participate in the exact mirror guard inventory.
        target.execute("DROP TABLE ci_ref_insert_projection_only")
        target.commit()
        record["catalogs"]["knowledge"] = catalog(target).hex()
        manifest.write_bytes(original)
        target.execute("DROP TRIGGER ci_ref_insert_projection_only")
        target.execute(guard("ci_ref", "INSERT"))
        target.commit()
        check(1, 1)  # Same DDL, changed relative trigger order.
        target.execute("DROP TRIGGER ci_ref_insert_projection_only")
        target.execute(guard("ci_ref", "INSERT").replace("IS NOT 1", "IS NOT 0"))
        target.commit()
        record["catalogs"]["knowledge"] = catalog(target).hex()
        manifest.write_bytes((json.dumps(record, sort_keys=True) + "\n").encode("ascii"))
        check(1, 1)  # Even a matching catalog must contain the original guard.
        target.execute("DROP TRIGGER ci_ref_insert_projection_only")
        target.execute(guard("ci_ref", "INSERT"))
        target.commit()
        record["catalogs"]["knowledge"] = catalog(target).hex()
        manifest.write_bytes((json.dumps(record, sort_keys=True) + "\n").encode("ascii"))
        check(1)  # Same programs in a different sealed creation order.
        target.execute("DROP TRIGGER ci_source_revision_update_projection_only")
        target.commit()
        record["catalogs"]["knowledge"] = catalog(target).hex()
        manifest.write_bytes((json.dumps(record, sort_keys=True) + "\n").encode("ascii"))
        check(1, 1)  # A resealed target still requires all nine programs.
        for db in dbs:
            db.close()
        print(f"prepared role identity: {checks}/{checks} passed")


if __name__ == "__main__":
    run(sys.argv[1])
