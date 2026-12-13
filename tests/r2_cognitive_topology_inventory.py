"""Inspect the actual derived SQLite schemas before a Phase G topology experiment.

Run on stopped, disposable fixture files. EXPLAIN only compiles statements;
read-only/query-only connections cannot execute a write. Catalog observations
are not proof of application-level transaction or semantic equivalence.
"""
from contextlib import closing
import hashlib
import json
from pathlib import Path
import sqlite3


ROLES = ("workspace", "queue", "index")
ACCESS = {sqlite3.SQLITE_READ: "read", sqlite3.SQLITE_INSERT: "insert",
          sqlite3.SQLITE_UPDATE: "update", sqlite3.SQLITE_DELETE: "delete"}


def identifier(name: str) -> str:
    return '"' + name.replace('"', '""') + '"'


def schema_catalog(path: Path) -> dict:
    if not path.is_file() or any(p.is_symlink() for p in (path, *path.parents)):
        raise ValueError("catalog requires a regular detached database")
    uri = path.resolve().as_uri() + "?mode=ro"
    with closing(sqlite3.connect(uri, uri=True, timeout=2)) as db:
        db.execute("PRAGMA query_only=ON")
        db.execute("PRAGMA foreign_keys=ON")
        objects = db.execute("SELECT type,name,tbl_name,sql FROM sqlite_schema "
                             "WHERE name NOT GLOB 'sqlite_*' ORDER BY type,name").fetchall()
        tables = {name for kind, name, _, _ in objects if kind == "table"}
        triggers = {name: owner for kind, name, owner, _ in objects if kind == "trigger"}
        views = {name for kind, name, _, _ in objects if kind == "view"}
        source_objects = set(triggers) | views
        edges = []
        failures = []
        columns = {}
        accesses = set()
        for table in sorted(tables):
            cols = db.execute("SELECT name,hidden FROM pragma_table_xinfo(?) ORDER BY cid", (table,)).fetchall()
            columns[table] = [name for name, _ in cols]
            for fk in db.execute("SELECT id,seq,\"table\",\"from\",\"to\",on_update,on_delete "
                                 "FROM pragma_foreign_key_list(?) ORDER BY id,seq", (table,)):
                key, seq, target, source_col, target_col, on_update, on_delete = fk
                edges.append({"source": table, "target": target, "fk": key, "column_position": seq,
                              "source_column": source_col, "target_column": target_col,
                              "on_update": on_update, "on_delete": on_delete})
        # Authorizer callbacks reveal resolved trigger/view accesses while
        # SQLite compiles EXPLAIN statements. No payload rows are read.
        def authorizer(action, first, second, schema, source):
            if action in ACCESS and schema == "main" and source in source_objects and first in tables | views:
                accesses.add((source, ACCESS[action], first))
            return sqlite3.SQLITE_OK
        db.set_authorizer(authorizer)
        try:
            for table in sorted(tables | views):
                quoted = identifier(table)
                commands = []
                if table in views:
                    commands.append(("select", f"SELECT * FROM {quoted} LIMIT 0"))
                if table in tables or table in triggers.values():
                    cols = db.execute("SELECT name FROM pragma_table_xinfo(?) WHERE hidden=0 ORDER BY cid",
                                      (table,)).fetchall()
                    commands.extend((("insert", f"INSERT INTO {quoted} DEFAULT VALUES"),
                                     ("delete", f"DELETE FROM {quoted}")))
                    if cols:
                        assignments = ",".join(f"{identifier(name)}={identifier(name)}" for (name,) in cols)
                        commands.append(("update", f"UPDATE {quoted} SET {assignments}"))
                for operation, sql in commands:
                    try:
                        # A SELECT on EXPLAIN's instruction stream does not
                        # execute the underlying statement, including triggers.
                        db.execute("EXPLAIN " + sql).fetchall()
                    except sqlite3.Error as exc:
                        failures.append({"object": table, "operation": operation, "error": str(exc)})
        finally:
            db.set_authorizer(None)
        schema_bytes = json.dumps(objects, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
        return {"schema_sha256": hashlib.sha256(schema_bytes).hexdigest(),
                "application_id": db.execute("PRAGMA application_id").fetchone()[0],
                "user_version": db.execute("PRAGMA user_version").fetchone()[0],
                "tables": sorted(tables), "columns": columns, "triggers": triggers,
                "views": sorted(views), "foreign_keys": edges,
                "compiled_accesses": [{"source": s, "operation": op, "target": target}
                                      for s, op, target in sorted(accesses)],
                "compile_failures": failures,
                "page_size": db.execute("PRAGMA page_size").fetchone()[0],
                "page_count": db.execute("PRAGMA page_count").fetchone()[0],
                "freelist_count": db.execute("PRAGMA freelist_count").fetchone()[0]}


def topology_catalog(paths: dict[str, Path]) -> dict:
    if set(paths) != set(ROLES):
        raise ValueError("all three existing physical roles must be inspected")
    catalogs = {role: schema_catalog(paths[role]) for role in ROLES}
    table_roles = {}
    for role, catalog in catalogs.items():
        for table in catalog["tables"]:
            table_roles.setdefault(table, []).append(role)
    return {"roles": catalogs,
            "single_file_application_id_conflict": len({c["application_id"] for c in catalogs.values()}) != 1,
            "table_name_collisions": {name: owners for name, owners in table_roles.items() if len(owners) > 1},
            "scope": "schema, FK and compiled trigger/view accesses only; application SQL and transaction boundaries not covered"}


def index_partition(catalog: dict, knowledge_tables) -> dict:
    """Evaluate an explicit proposed index split, never choose it automatically."""
    knowledge = set(knowledge_tables)
    tables = set(catalog["tables"])
    if not knowledge or knowledge == tables or not knowledge <= tables:
        raise ValueError("partition must explicitly select a nonempty proper subset of index tables")
    partition = {table: "knowledge" if table in knowledge else "episodic" for table in tables}
    def layer(table):
        return partition.get(table)
    cross_fk = [edge for edge in catalog["foreign_keys"] if layer(edge["source"]) != layer(edge["target"])]
    cross_trigger = []
    unresolved = []
    for edge in catalog["compiled_accesses"]:
        owner = catalog["triggers"].get(edge["source"])
        left, right = layer(owner), layer(edge["target"])
        if left is None or right is None:
            unresolved.append(edge)
        elif left != right:
            cross_trigger.append({**edge, "trigger_owner": owner})
    return {"partitions": {name: sorted(t for t, layer_name in partition.items() if layer_name == name)
                           for name in ("episodic", "knowledge")},
            "cross_file_foreign_keys": cross_fk, "cross_file_trigger_accesses": cross_trigger,
            "unresolved_compiled_accesses": unresolved, "compile_failures": catalog["compile_failures"],
            "requires_explicit_cross_store_contract": bool(cross_fk or cross_trigger),
            "production_equivalence_proven": False}
