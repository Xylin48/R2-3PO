#!/usr/bin/env python3
"""Detached CI-22 single-file catalog/data prototype, not runtime enrollment.

Requires a verified snapshot of the complete existing three-role set.
Never mutate originals; SQLite rewrites role-local references on private clones.
Unknown object collisions, unsupported table kinds and unverified lineage
fail explicitly rather than silently coalescing tables.
"""
from contextlib import closing, contextmanager, ExitStack
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sqlite3
import stat
import tempfile

from r2_cognitive_topology_inventory import ROLES, identifier, name_key, schema_catalog
from r2_cognitive_topology_report import audit

ROLE_IDS = {"workspace": 1379021655, "queue": 1379021656, "index": 1379021641}
APPLICATION_ID = 0x52324347
VERSION = 1
STAGE_TABLES = (
    "ci_extended_manifest_v1", "ci_extended_frame_v1",
    "ci_extended_verify_v1", "ci_extended_stage_epoch_v1",
)
STAGE_TRIGGERS = frozenset(
    [f"{table}_stage_epoch_{event}_v1"
     for table in STAGE_TABLES[:2] for event in ("i", "u", "d")]
    + ["ci_extended_verify_header_i_v1",
       "ci_extended_frame_integer_i_v1", "ci_extended_frame_integer_u_v1",
       "ci_extended_verify_frame_i", "ci_extended_verify_frame_d",
       "ci_extended_verify_frame_u", "ci_extended_verify_header_u",
       "ci_extended_verify_header_d"]
)
ROLE_LOCAL_TABLES = STAGE_TABLES + (
    "ci_cumulative_manifest", "ci_cumulative_manifest_source",
    "ci_cumulative_manifest_page", "ci_cumulative_manifest_identity",
    "ci_extended_audit_epoch",
)
ROLE_LOCAL_TRIGGERS = STAGE_TRIGGERS | {
    "ci_cumulative_manifest_identity_capture",
    "ci_cumulative_manifest_identity_update",
    "ci_cumulative_manifest_identity_delete",
}
PREFIX = {"workspace": "r2w_", "index": "r2i_"}
META_TABLE = "r2_ci_layout_roles_v1"
SEAL_TABLE = "r2_ci_layout_source_v1"


def objects(db):
    return db.execute(
        "SELECT type,name,tbl_name,sql FROM main.sqlite_schema "
        "WHERE name NOT GLOB 'sqlite_*' ORDER BY rowid").fetchall()


def schema_digest(db):
    catalog = db.execute(
        "SELECT type,name,tbl_name,sql FROM main.sqlite_schema "
        "WHERE name NOT GLOB 'sqlite_*' ORDER BY type,name").fetchall()
    return hashlib.sha256(json.dumps(catalog, ensure_ascii=False,
                                     separators=(",", ":")).encode()).digest()


def physical_catalog_digest(db):
    """Stable C-compatible catalog hash; lengths are unsigned big-endian."""
    digest = hashlib.sha256(b"R2-CI-layout-catalog-v1")
    for row in db.execute("SELECT type,name,tbl_name,sql FROM main.sqlite_schema "
                          "WHERE name NOT GLOB 'sqlite_*' ORDER BY type,name"):
        for field in row:
            if not isinstance(field, str):
                raise ValueError("non-text catalog field")
            data = field.encode("utf-8")
            digest.update(len(data).to_bytes(8, "big"))
            digest.update(data)
    return digest.digest()


def exactly_one(db, sql):
    rows = db.execute(sql).fetchmany(2)
    if len(rows) != 1:
        raise ValueError("expected exactly one metadata row")
    return rows[0]


def token(value):
    if type(value) is not bytes or len(value) != 16 or not any(value):
        raise ValueError("invalid cognitive lineage token")
    return value


def singleton(db, table, columns):
    values = exactly_one(db, f"SELECT id,{columns} FROM main.{identifier(table)}")
    if type(values[0]) is not int or values[0] != 1:
        raise ValueError(f"invalid singleton identity: {table}")
    return values[1:]


def role_identity(w, q, i):
    workspace, = singleton(w, "ci_workspace_meta", "store")
    queue, qtarget = singleton(q, "ci_queue_meta", "token,target")
    target, = singleton(i, "ci_consolidation_meta", "token")
    journal, = singleton(i, "ci_change_meta", "token")
    dtarget, djournal = singleton(w, "ci_delivery", "target,journal")
    witness = singleton(i, "ci_runtime_set_v1", "workspace,queue,target,journal")
    actual = tuple(map(token, (workspace, queue, target, journal)))
    if (tuple(map(token, witness)) != actual or token(qtarget) != target or
            token(dtarget) != target or token(djournal) != journal):
        raise ValueError("cognitive lineage differs from its runtime-set witness")
    return actual


def source_identity(stores):
    for role, db in stores.items():
        if (exactly_one(db, "PRAGMA main.application_id")[0] != ROLE_IDS[role] or
                exactly_one(db, "PRAGMA main.user_version")[0] != VERSION):
            raise ValueError(f"unexpected source role/version: {role}")
    return role_identity(*(stores[name] for name in ROLES))


def check_integrity(db):
    if db.execute("PRAGMA main.integrity_check").fetchall() != [("ok",)]:
        raise ValueError("integrity check failed")
    if db.execute("PRAGMA main.foreign_key_check").fetchone() is not None:
        raise ValueError("foreign key check failed")


def validate_local_dependencies(db):
    """Do not let an absent local parent become valid via another role."""
    catalog = objects(db)
    tables = {name_key(name) for kind, name, _, _ in catalog if kind == "table"}
    for kind, name, owner, _ in catalog:
        if kind == "table":
            for (target,) in db.execute('SELECT "table" FROM pragma_foreign_key_list(?)', (name,)):
                if name_key(target) not in tables:
                    raise ValueError(f"foreign key parent absent from original role: {name}/{target}")
        elif kind == "view":
            db.execute(f"EXPLAIN SELECT * FROM main.{identifier(name)} LIMIT 0").fetchall()


def clone_role(source, clone, role):
    source.backup(clone)
    check_integrity(clone)
    validate_local_dependencies(clone)
    names = {name: kind for kind, name, _, _ in objects(clone)}
    if any(name_key(name).startswith(("r2w_", "r2i_")) for name in names):
        raise ValueError("source contains reserved prototype namespace")
    if role not in PREFIX:
        if (set(ROLE_LOCAL_TABLES) | ROLE_LOCAL_TRIGGERS) & {name_key(name) for name in names}:
            raise ValueError("unexpected queue ownership of a role-local object")
        return
    if any(names.get(name) != "table" for name in ROLE_LOCAL_TABLES):
        raise ValueError(f"incomplete {role} role-local tables")
    if any(names.get(name) != "trigger" for name in ROLE_LOCAL_TRIGGERS):
        raise ValueError(f"incomplete {role} role-local triggers")
    clone.execute("PRAGMA legacy_alter_table=OFF")
    clone.execute("PRAGMA foreign_keys=ON")
    clone.execute("BEGIN")
    try:
        for name in ROLE_LOCAL_TABLES:
            clone.execute(f"ALTER TABLE main.{identifier(name)} RENAME TO {identifier(PREFIX[role] + name)}")
        clone.commit()
    except BaseException:
        clone.rollback()
        raise
    check_integrity(clone)
    validate_local_dependencies(clone)


def renamed_trigger(sql, old, new):
    # SQLite rewrites trigger bodies/references via ALTER TABLE above.
    # Only the fixed trigger's CREATE header remains to be renamed.
    pattern = r'\ACREATE\s+TRIGGER\s+(?:IF\s+NOT\s+EXISTS\s+)?(?:main\.)?(?:"' + re.escape(old) + r'"|' + re.escape(old) + r')(?=\s)'
    rewritten, count = re.subn(pattern, "CREATE TRIGGER " + identifier(new), sql,
                               count=1, flags=re.IGNORECASE)
    if count != 1:
        raise ValueError(f"unrecognized role-local trigger header: {old}")
    return rewritten


def merged_catalog(clones):
    result = []
    seen = {}
    for role in ROLES:
        for kind, name, owner, ddl in objects(clones[role]):
            if kind not in ("table", "index", "view", "trigger") or not ddl:
                raise ValueError(f"unsupported schema object: {role}/{name}")
            if kind == "trigger" and name in ROLE_LOCAL_TRIGGERS:
                if role not in PREFIX:
                    raise ValueError("unexpected role-local trigger owner")
                new = PREFIX[role] + name
                ddl = renamed_trigger(ddl, name, new)
                name = new
            key = ("trigger" if kind == "trigger" else "relation", name_key(name))
            if key in seen:
                raise ValueError(f"unresolved object collision: {seen[key]} and {role}/{name}")
            if name_key(name) in (META_TABLE, SEAL_TABLE):
                raise ValueError("source uses reserved prototype metadata name")
            seen[key] = f"{role}/{name}"
            result.append((role, kind, name, owner, ddl))
    return result


def table_columns(db, name):
    rows = db.execute("SELECT type,wr FROM pragma_table_list WHERE schema='main' AND name=?", (name,)).fetchall()
    if len(rows) != 1 or rows[0][0] != "table":
        raise ValueError(f"virtual/shadow/unsupported table: {name}")
    without_rowid = bool(rows[0][1])
    info = db.execute("SELECT name,type,pk,hidden FROM pragma_table_xinfo(?) ORDER BY cid", (name,)).fetchall()
    if not info or any(hidden not in (0, 2, 3) for _, _, _, hidden in info):
        raise ValueError(f"unsupported column shape: {name}")
    columns = [column for column, _, _, _ in info]
    writable = [column for column, _, _, hidden in info if hidden == 0]
    primary = sorted((pk, column, dtype) for column, dtype, pk, _ in info if pk)
    if without_rowid:
        if not primary:
            raise ValueError("WITHOUT ROWID table lacks primary key")
        order = [column for _, column, _ in primary]
    else:
        has_pk_index = db.execute("SELECT 1 FROM pragma_index_list(?) WHERE origin='pk'", (name,)).fetchone()
        if len(primary) == 1 and primary[0][2].upper() == "INTEGER" and not has_pk_index:
            order = [primary[0][1]]
        else:
            taken = {name_key(column) for column in columns}
            rowid = next((alias for alias in ("rowid", "_rowid_", "oid") if alias not in taken), None)
            if rowid is None:
                raise ValueError(f"all rowid aliases shadowed: {name}")
            writable.insert(0, rowid)
            columns.insert(0, rowid)
            order = [rowid]
    return writable, columns, order


def copy_table(source, dest, name):
    writable, _, order = table_columns(source, name)
    quoted = identifier(name)
    def names(items):
        return ",".join(identifier(item) for item in items)
    select = f"SELECT {names(writable)} FROM main.{quoted} ORDER BY {names(order)}"
    insert = f"INSERT INTO main.{quoted}({names(writable)}) VALUES({','.join('?' for _ in writable)})"
    cursor = source.execute(select)
    count = 0
    while batch := cursor.fetchmany(256):
        dest.executemany(insert, batch)
        count += len(batch)
    if compare_table_rows(source, dest, name, name) != count:
        raise ValueError(f"copied row count differs: {name}")
    return count


def compare_table_rows(source, dest, original, renamed):
    """Compare all typed columns, generated values and hidden rowids."""
    shape = table_columns(source, original)
    if table_columns(dest, renamed) != shape:
        raise ValueError(f"copied table column shape differs: {original}/{renamed}")
    _, columns, order = shape
    projection = ",".join(f"typeof({identifier(col)}),{identifier(col)}" for col in columns)
    ordering = ",".join(identifier(col) for col in order)
    def query(name):
        return f"SELECT {projection} FROM main.{identifier(name)} ORDER BY {ordering}"
    count = 0
    with closing(source.execute(query(original))) as left, closing(dest.execute(query(renamed))) as right:
        while True:
            a, b = left.fetchmany(256), right.fetchmany(256)
            if a != b:
                raise ValueError(f"copied rows differ: {original}/{renamed}")
            if not a:
                return count
            count += len(a)


def sequence_rows(db):
    if not db.execute("SELECT 1 FROM main.sqlite_schema WHERE name='sqlite_sequence'").fetchone():
        return []
    rows = db.execute("SELECT name,seq FROM main.sqlite_sequence ORDER BY name").fetchall()
    if any(type(name) is not str or type(seq) is not int for name, seq in rows):
        raise ValueError("invalid AUTOINCREMENT sequence")
    if len({name_key(name) for name, _ in rows}) != len(rows):
        raise ValueError("ambiguous AUTOINCREMENT sequence")
    return rows


def build(stores, dest, source_seal):
    """Build on a blank disposable connection. Caller owns source leases."""
    if set(stores) != set(ROLES) or type(source_seal) is not bytes or len(source_seal) != 32:
        raise ValueError("complete sealed source required")
    if (dest.in_transaction or dest.execute("SELECT count(*) FROM main.sqlite_schema").fetchone()[0] or
            exactly_one(dest, "PRAGMA application_id")[0] or exactly_one(dest, "PRAGMA user_version")[0]):
        raise ValueError("destination must be blank")
    if any(db.in_transaction for db in stores.values()):
        raise ValueError("source backup requires committed role snapshots")
    if any(db is dest for db in stores.values()):
        raise ValueError("source connection cannot be destination")
    identity = source_identity(stores)
    digests = {role: schema_digest(stores[role]) for role in ROLES}
    with ExitStack() as stack:
        clones = {role: stack.enter_context(closing(sqlite3.connect(":memory:"))) for role in ROLES}
        for role in ROLES:
            clone_role(stores[role], clones[role], role)
            unsupported = clones[role].execute(
                "SELECT name FROM main.sqlite_schema WHERE name GLOB 'sqlite_*' "
                "AND name NOT GLOB 'sqlite_autoindex_*' AND name!='sqlite_sequence'").fetchall()
            if unsupported:
                raise ValueError(f"unhandled internal catalog: {role}: {unsupported}")
        catalog = merged_catalog(clones)
        dest.execute("PRAGMA foreign_keys=OFF")
        if exactly_one(dest, "PRAGMA foreign_keys")[0] != 0:
            raise ValueError("cannot enter detached bulk copy mode")
        counts = {}
        dest.execute("BEGIN IMMEDIATE")
        try:
            for role, kind, name, owner, ddl in catalog:
                if kind == "table":
                    table_columns(clones[role], name)
                    dest.execute(ddl)
            for role, kind, name, owner, ddl in catalog:
                if kind == "table":
                    counts[name] = copy_table(clones[role], dest, name)
            # Preserve explicit indexes, views and relative trigger order.
            # Triggers must not run during row restoration.
            for phase in ("index", "view", "trigger"):
                for role, kind, name, owner, ddl in catalog:
                    if kind == phase:
                        dest.execute(ddl)
            sequences = sorted(row for clone in clones.values() for row in sequence_rows(clone))
            if len({name_key(name) for name, _ in sequences}) != len(sequences):
                raise ValueError("sequence namespace collision")
            if dest.execute("SELECT 1 FROM main.sqlite_schema WHERE name='sqlite_sequence'").fetchone():
                dest.execute("DELETE FROM main.sqlite_sequence")
                dest.executemany("INSERT INTO main.sqlite_sequence(name,seq) VALUES(?,?)", sequences)
            if sequence_rows(dest) != sequences:
                raise ValueError("AUTOINCREMENT sequence differs")
            dest.execute(f"CREATE TABLE main.{META_TABLE}(role TEXT PRIMARY KEY,"
                         "application_id INTEGER NOT NULL,user_version INTEGER NOT NULL,"
                         "source_schema BLOB NOT NULL CHECK(length(source_schema)=32)) WITHOUT ROWID")
            dest.executemany(f"INSERT INTO main.{META_TABLE} VALUES(?,?,?,?)",
                             [(role, ROLE_IDS[role], VERSION, digests[role]) for role in ROLES])
            dest.execute(f"CREATE TABLE main.{SEAL_TABLE}(id INTEGER PRIMARY KEY CHECK(id=1),"
                         "manifest BLOB NOT NULL CHECK(typeof(manifest)='blob' AND length(manifest)=32),"
                         "catalog BLOB NOT NULL CHECK(typeof(catalog)='blob' AND length(catalog)=32))")
            catalog_hash = physical_catalog_digest(dest)
            dest.execute(f"INSERT INTO main.{SEAL_TABLE} VALUES(1,?,?)", (source_seal, catalog_hash))
            dest.execute(f"PRAGMA main.application_id={APPLICATION_ID}")
            dest.execute(f"PRAGMA main.user_version={VERSION}")
            expected = {(kind, name, owner) for _, kind, name, owner, _ in catalog}
            expected.update({("table", META_TABLE, META_TABLE), ("table", SEAL_TABLE, SEAL_TABLE)})
            actual_catalog = {(kind, name, owner): ddl for kind, name, owner, ddl in objects(dest)}
            if set(actual_catalog) != expected:
                raise ValueError("destination schema inventory differs")
            for _, kind, name, owner, ddl in catalog:
                if actual_catalog[(kind, name, owner)] != ddl:
                    raise ValueError(f"destination DDL differs: {kind}/{name}")
            if role_identity(dest, dest, dest) != identity:
                raise ValueError("destination cognitive lineage differs")
            check_integrity(dest)
            dest.commit()
        except BaseException:
            dest.rollback()
            raise
        finally:
            dest.execute("PRAGMA foreign_keys=ON")
        if exactly_one(dest, "PRAGMA foreign_keys")[0] != 1:
            raise ValueError("cannot restore foreign key enforcement")
    return {"application_id": APPLICATION_ID, "version": VERSION,
            "rows_by_table": counts, "source_manifest_sha256": source_seal.hex(),
            "physical_catalog_sha256": catalog_hash.hex(),
            "source_schema_sha256": {role: digest.hex() for role, digest in digests.items()},
            "lineage": [value.hex() for value in identity],
            "production_equivalence_proven": False}


def require_verified_programs(catalogs):
    for key in ("compile_failures", "unobserved_schema_programs", "unsupported_view_operations",
                "unresolved_schema_accesses"):
        if any(catalog[key] for catalog in catalogs):
            raise ValueError(f"prepared catalog has unverified program operations: {key}")


def compare_dependencies(original, merged):
    """Compare SQLite-resolved dependencies under the explicit renames."""
    if set(original) != set(ROLES):
        raise ValueError("complete original dependency inventory required")
    require_verified_programs([merged, *original.values()])
    ownership = {
        "foreign_keys": ("source", "target"),
        "compiled_accesses": ("source", "target"),
        "unresolved_schema_accesses": ("source", "target"),
    }
    for key, identifiers in ownership.items():
        expected = set()
        for role, catalog in original.items():
            renames = {name_key(name): PREFIX[role] + name
                       for name in set(ROLE_LOCAL_TABLES) | ROLE_LOCAL_TRIGGERS} if role in PREFIX else {}
            for edge in catalog[key]:
                expected.add(tuple(sorted(
                    (field, renames.get(name_key(value), value) if field in identifiers else value)
                    for field, value in edge.items()
                )))
        actual = {tuple(sorted(edge.items())) for edge in merged[key]}
        if actual != expected:
            raise ValueError(f"merged catalog {key}: missing={sorted(expected-actual)!r}; "
                             f"unexpected={sorted(actual-expected)!r}")


def verify_staged_binding(path, report, source_seal, source_catalogs, lineage, sources):
    """Read back the closed candidate before exposing its pathname."""
    expected_schemas = {role: source_catalogs[role]["schema_sha256"] for role in ROLES}
    if (report["source_manifest_sha256"] != source_seal.hex() or
            report["source_schema_sha256"] != expected_schemas or
            report["lineage"] != [value.hex() for value in lineage] or
            report["application_id"] != APPLICATION_ID or report["version"] != VERSION):
        raise ValueError("assembly report differs from independent source identity")
    with closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)) as db:
        db.execute("PRAGMA query_only=ON")
        db.execute("PRAGMA foreign_keys=ON")
        if (exactly_one(db, "PRAGMA main.application_id") != (APPLICATION_ID,) or
                exactly_one(db, "PRAGMA main.user_version") != (VERSION,) or
                role_identity(db, db, db) != lineage):
            raise ValueError("reopened prototype role identity differs")
        expected_roles = sorted((role, ROLE_IDS[role], VERSION, bytes.fromhex(expected_schemas[role]))
                                for role in ROLES)
        if db.execute(f"SELECT role,application_id,user_version,source_schema FROM main.{META_TABLE} "
                      "ORDER BY role").fetchall() != expected_roles:
            raise ValueError("reopened prototype source schema identity differs")
        catalog = physical_catalog_digest(db)
        if (report["physical_catalog_sha256"] != catalog.hex() or
                exactly_one(db, f"SELECT id,manifest,catalog FROM main.{SEAL_TABLE}") !=
                (1, source_seal, catalog)):
            raise ValueError("reopened prototype catalog or source seal differs")
        expected_counts, expected_sequences = {}, []
        for role in ROLES:
            def renamed(name):
                return PREFIX[role] + name if role in PREFIX and name in ROLE_LOCAL_TABLES else name
            original = sources[role]
            for name in source_catalogs[role]["tables"]:
                destination = renamed(name)
                if destination in expected_counts:
                    raise ValueError("reopened prototype table ownership differs")
                count = compare_table_rows(original, db, name, destination)
                expected_counts[destination] = count
            expected_sequences.extend((renamed(name), seq) for name, seq in sequence_rows(original))
        if report["rows_by_table"] != expected_counts:
            raise ValueError("reopened prototype row count differs from assembly report")
        if sequence_rows(db) != sorted(expected_sequences):
            raise ValueError("reopened prototype allocation sequence differs")
        check_integrity(db)


def require_new_output(output):
    """Refuse the entire SQLite pathname family, including dangling links."""
    if any(p.is_symlink() for p in (output, *output.parents)) or output.exists():
        raise ValueError("output must be a new non-symlink path")
    conflicts = audit._existing_sqlite_paths(output)
    if conflicts:
        raise FileExistsError(f"output SQLite path already exists: {conflicts[0]}")


@contextmanager
def private_assembly(parent):
    """Keep private staging cleanup anchored to the original parent inode.

    The caller owns the cooperating destination lock. Refuse path
    replacement rather than publishing or deleting a replacement stage.
    """
    parent_fd = os.open(parent, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC)
    try:
        info = os.fstat(parent_fd)
        parent_identity = info.st_dev, info.st_ino
        stage = Path(tempfile.mkdtemp(prefix=".r2-layout-", dir=parent))
        info = os.stat(stage.name, dir_fd=parent_fd, follow_symlinks=False)
        stage_identity = info.st_dev, info.st_ino
        if not stat.S_ISDIR(info.st_mode):
            raise ValueError("invalid private assembly directory")

        def same(info, identity):
            return stat.S_ISDIR(info.st_mode) and (info.st_dev, info.st_ino) == identity

        def validate():
            audit._reject_snapshot_symlink_components(stage)
            if (not same(parent.lstat(), parent_identity) or
                    not same(stage.lstat(), stage_identity) or
                    not same(os.stat(stage.name, dir_fd=parent_fd, follow_symlinks=False), stage_identity)):
                raise ValueError("assembly parent or staging directory changed")

        try:
            validate()
            yield stage, parent_fd, validate
        finally:
            try:
                info = os.stat(stage.name, dir_fd=parent_fd, follow_symlinks=False)
            except FileNotFoundError:
                pass
            else:
                if not same(info, stage_identity):
                    raise ValueError("assembly staging directory replaced; cleanup refused")
                shutil.rmtree(stage.name, dir_fd=parent_fd)
    finally:
        os.close(parent_fd)


def from_snapshot(snapshot, output):
    snapshot, output = snapshot.absolute(), output.absolute()
    require_new_output(output)
    if not output.parent.is_dir() or output.resolve().is_relative_to(snapshot.resolve()):
        raise ValueError("output must be outside the sealed source directory")
    paths = {role: snapshot / f"Cognitive/{role}.db" for role in ROLES}
    with audit._exclusive_native_directory(snapshot) as native_fd, audit._exclusive_snapshot_directories(
            native_fd, snapshot, paths, output.parent) as validate, private_assembly(
                output.parent) as (staging, parent_fd, validate_stage), ExitStack() as stack:
        validate()
        validate_stage()
        require_new_output(output)
        manifest = audit.verify_snapshot_manifest(snapshot)
        if manifest["status"] != "verified" or not manifest["cognitive_configured"] or not all(
                f"Cognitive/{role}.db" in manifest["present"] for role in ROLES):
            raise ValueError("verified complete cognitive snapshot required")
        original_dependencies = {role: schema_catalog(path) for role, path in paths.items()}
        require_verified_programs(original_dependencies.values())
        sources = {role: stack.enter_context(closing(sqlite3.connect(path.resolve().as_uri()+"?mode=ro", uri=True)))
                   for role, path in paths.items()}
        for db in sources.values():
            db.execute("PRAGMA query_only=ON")
        lineage = source_identity(sources)
        source_seal = bytes.fromhex(manifest["manifest_sha256"])
        staged = staging / "prototype.db"
        with closing(sqlite3.connect(staged)) as dest:
            report = build(sources, dest, source_seal)
        validate()
        validate_stage()
        if audit.verify_snapshot_manifest(snapshot) != manifest:
            raise ValueError("sealed source changed during assembly")
        if audit._existing_sqlite_paths(staged) != [staged] or not staged.is_file() or staged.is_symlink():
            raise ValueError("assembled prototype is not a standalone SQLite file")
        compare_dependencies(original_dependencies, schema_catalog(staged))
        verify_staged_binding(staged, report, source_seal, original_dependencies, lineage, sources)
        if audit._existing_sqlite_paths(staged) != [staged]:
            raise ValueError("prototype readback created SQLite sidecars")
        with staged.open("rb") as stream:
            os.fsync(stream.fileno())
        # The destination parent is cooperatively locked throughout assembly.
        # Recheck its identity and the entire pathname family before publish.
        validate()
        validate_stage()
        if audit.verify_snapshot_manifest(snapshot) != manifest:
            raise ValueError("sealed source changed during final readback")
        require_new_output(output)
        # Atomic no-overwrite publication into the original locked parent,
        # after SQLite closes its file. Never publish into a replacement.
        os.link(staged, output.name, dst_dir_fd=parent_fd, follow_symlinks=False)
        try:
            os.fsync(parent_fd)
        except OSError as exc:
            # Publication already occurred. Never remove the only visible
            # completed file on uncertain directory durability.
            raise OSError("prototype published; directory durability not confirmed") from exc
        return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--snapshot", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        report = from_snapshot(args.snapshot, args.output)
    except (OSError, ValueError, sqlite3.Error) as exc:
        parser.error(str(exc))
    print(json.dumps(report, indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
