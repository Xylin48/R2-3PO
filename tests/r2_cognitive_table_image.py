"""Typed logical SQLite images for detached migration and checkpoint fixtures.

Catalog order, allocation sequences, hidden row identities and every stored
or generated value are included. Physical page layout and journal mode are
separate evidence: a standalone backup need not have identical page bytes.
"""
from contextlib import closing
import hashlib
import json
from pathlib import Path
import sqlite3

from r2_cognitive_topology_inventory import identifier, name_key
from r2_cognitive_layout_outcome import typed


def objects(db):
    return db.execute(
        "SELECT type,name,tbl_name,sql FROM main.sqlite_schema "
        "WHERE name NOT GLOB 'sqlite_*' ORDER BY rowid").fetchall()


def trigger_order(catalog):
    """Group creation-ordered trigger names by their owning table or view."""
    grouped = {}
    for kind, name, owner, _ in catalog:
        if kind == "trigger":
            grouped.setdefault(owner, []).append(name)
    return grouped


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



def sequence_rows(db):
    if not db.execute("SELECT 1 FROM main.sqlite_schema WHERE name='sqlite_sequence'").fetchone():
        return []
    rows = db.execute("SELECT name,seq FROM main.sqlite_sequence ORDER BY name").fetchall()
    if any(type(name) is not str or type(seq) is not int for name, seq in rows):
        raise ValueError("invalid AUTOINCREMENT sequence")
    if len({name_key(name) for name, _ in rows}) != len(rows):
        raise ValueError("ambiguous AUTOINCREMENT sequence")
    return rows



def logical_image(path):
    """Read a complete, bounded-memory, typed image in one SQLite snapshot."""
    path = Path(path).absolute()
    if not path.is_file() or any(part.is_symlink() for part in (path, *path.parents)):
        raise ValueError("logical image requires a regular detached database")
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
        db.execute("PRAGMA query_only=ON")
        db.execute("BEGIN")
        catalog = objects(db)
        internal = db.execute(
            "SELECT name FROM main.sqlite_schema WHERE name GLOB 'sqlite_*' "
            "AND name NOT GLOB 'sqlite_autoindex_*' AND name!='sqlite_sequence'").fetchall()
        if internal:
            raise ValueError(f"unsupported internal logical-image catalog: {internal}")
        tables = []
        for kind, name, _, _ in catalog:
            if kind != "table":
                continue
            shape = table_columns(db, name)
            _, columns, order = shape
            projection = ",".join(identifier(col) for col in columns)
            ordering = ",".join(identifier(col) for col in order)
            seal = hashlib.sha256(b"R2-CI-logical-table-image-v1")
            count = 0
            with closing(db.execute(
                    f"SELECT {projection} FROM main.{identifier(name)} ORDER BY {ordering}")) as cursor:
                while batch := cursor.fetchmany(256):
                    for row in batch:
                        data = json.dumps([typed(value) for value in row], ensure_ascii=True,
                                          separators=(",", ":")).encode("ascii")
                        seal.update(len(data).to_bytes(8, "big"))
                        seal.update(data)
                        count += 1
            tables.append((name, tuple(tuple(part) for part in shape), count, seal.hexdigest()))
        return {
            "application_id": db.execute("PRAGMA main.application_id").fetchone()[0],
            "user_version": db.execute("PRAGMA main.user_version").fetchone()[0],
            "catalog": tuple(catalog),
            "sequences": tuple(sequence_rows(db)),
            "tables": tuple(tables),
        }


def configure_journal(root, names, journal):
    """Set the requested mode on private writable continuation files only."""
    if journal not in ("DELETE", "WAL"):
        raise ValueError("unsupported continuation journal mode")
    for name in names:
        path = (Path(root) / name).absolute()
        if not path.is_file() or any(part.is_symlink() for part in (path, *path.parents)):
            raise ValueError("continuation requires an existing regular database")
        with closing(sqlite3.connect(path.as_uri() + "?mode=rw", uri=True)) as db:
            if db.execute(f"PRAGMA journal_mode={journal}").fetchone() != (journal.lower(),):
                raise ValueError(f"cannot configure continuation journal mode: {name}")


def require_journal(root, names, journal):
    """Independently check the actual reopened journal mode for every role."""
    if journal not in ("DELETE", "WAL"):
        raise ValueError("unsupported continuation journal mode")
    for name in names:
        path = (Path(root) / name).absolute()
        if not path.is_file() or any(part.is_symlink() for part in (path, *path.parents)):
            raise ValueError("continuation requires an existing regular database")
        with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
            if db.execute("PRAGMA journal_mode").fetchone() != (journal.lower(),):
                raise ValueError(f"actual continuation journal mode differs: {name}")
