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


def name_key(name: str) -> str:
    """SQLite identifiers are ASCII case-insensitive, not Unicode casefolded."""
    return name.translate(str.maketrans("ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz"))


def schema_catalog(path: Path) -> dict:
    if not path.is_file() or any(p.is_symlink() for p in (path, *path.parents)):
        raise ValueError("catalog requires a regular detached database")
    uri = path.resolve().as_uri() + "?mode=ro"
    with closing(sqlite3.connect(uri, uri=True, timeout=2)) as db:
        db.execute("PRAGMA query_only=ON")
        db.execute("PRAGMA foreign_keys=ON")
        db.execute("BEGIN")
        try:
            return schema_catalog_tx(db)
        finally:
            db.rollback()


def schema_catalog_tx(db):
    """Inspect a caller-owned read-only snapshot on a dedicated connection.

    The caller must not use another authorizer or concurrent connection
    operations. The schema, program compilation and subsequent row copy
    can now share one SQLite snapshot.
    """
    if (not db.in_transaction or db.execute("PRAGMA query_only").fetchone() != (1,) or
            db.execute("PRAGMA foreign_keys").fetchone() != (1,)):
        raise ValueError("catalog requires an owned query-only snapshot with foreign keys enabled")
    if (db.execute("SELECT count(*) FROM pragma_database_list WHERE name NOT IN ('main','temp')").fetchone() != (0,) or
            db.execute("SELECT count(*) FROM temp.sqlite_schema").fetchone() != (0,)):
        raise ValueError("catalog requires only the persistent main schema")
    objects = db.execute("SELECT type,name,tbl_name,sql FROM main.sqlite_schema "
                         "WHERE name NOT GLOB 'sqlite_*' ORDER BY type,name").fetchall()
    tables = {name for kind, name, _, _ in objects if kind == "table"}
    triggers = {name: owner for kind, name, owner, _ in objects if kind == "trigger"}
    views = {name for kind, name, _, _ in objects if kind == "view"}
    programs = {}
    for kind, names in (("trigger", triggers), ("view", views)):
        for name in names:
            programs.setdefault(name_key(name), []).append((kind, name))
    edges = []
    failures = []
    columns = {}
    accesses = set()
    unresolved = set()
    observed = set()
    unsupported = []
    physical_objects = {name_key(name): name for name in tables | views}
    # sqlite_schema.tbl_name preserves the spelling used in CREATE
    # TRIGGER, which need not match the actual table/view name.
    triggers = {name: physical_objects.get(name_key(owner), owner)
                for name, owner in triggers.items()}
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
    current_sources = set()
    selected_view = None

    def authorizer(action, first, second, schema, source):
        # SQLite emits a table-level READ with an empty column and no
        # origin for some view inputs (for example, the right side of
        # JOIN USING when only the left column is projected). The
        # explicit view probe establishes reachability, not which
        # nested view introduced that input.
        table_read = action == sqlite3.SQLITE_READ and second == "" and schema is None
        if source is None:
            if not table_read or selected_view is None:
                return sqlite3.SQLITE_OK
            source = selected_view
        current_sources.add(source)
        candidates = programs.get(name_key(source), [])
        if len(candidates) == 1:
            kind, program = candidates[0]
            observed.add((kind, program))
        else:
            kind, program = "unresolved", source
            unresolved.add((source, "program", "", "", "ambiguous or unknown schema program"))
        if action in ACCESS:
            target = physical_objects.get(name_key(first)) if first else None
            # This fresh connection has only the persistent main
            # catalog. SQLite may omit its name for a table-level READ.
            main_access = schema == "main" or table_read
            if kind == "unresolved" or not main_access or target is None:
                unresolved.add((source, ACCESS[action], first or "", schema or "",
                                "unresolved source, schema or target"))
            else:
                accesses.add((kind, program, ACCESS[action], target))
        return sqlite3.SQLITE_OK
    db.set_authorizer(authorizer)
    try:
        for table in sorted(tables | views):
            quoted = identifier(table)
            commands = []
            if table in views:
                commands.append(("select", f"SELECT * FROM {quoted} LIMIT 0"))
            if table in tables or table in triggers.values():
                try:
                    cols = db.execute("SELECT name FROM pragma_table_xinfo(?) WHERE hidden=0 ORDER BY cid",
                                      (table,)).fetchall()
                except sqlite3.Error as exc:
                    cols = []
                    failures.append({"object": table, "operation": "columns", "error": str(exc)})
                commands.extend((("insert", f"INSERT INTO {quoted} DEFAULT VALUES"),
                                 ("delete", f"DELETE FROM {quoted}")))
                if cols:
                    assignments = ",".join(f"{identifier(name)}={identifier(name)}" for (name,) in cols)
                    commands.append(("update", f"UPDATE {quoted} SET {assignments}"))
            for operation, sql in commands:
                current_sources.clear()
                selected_view = table if operation == "select" else None
                try:
                    # A SELECT on EXPLAIN's instruction stream does not
                    # execute the underlying statement, including triggers.
                    db.execute("EXPLAIN " + sql).fetchall()
                except sqlite3.Error as exc:
                    detail = {"object": table, "operation": operation, "error": str(exc)}
                    # A read-only view need not implement all three write
                    # operations. Only classify the direct unsupported
                    # operation, not a failure inside an invoked program.
                    if (table in views and operation != "select" and not current_sources and
                            str(exc) == f"cannot modify {table} because it is a view"):
                        unsupported.append(detail)
                    else:
                        failures.append(detail)
    finally:
        db.set_authorizer(None)
    schema_bytes = json.dumps(objects, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    return {"schema_sha256": hashlib.sha256(schema_bytes).hexdigest(),
            "application_id": db.execute("PRAGMA application_id").fetchone()[0],
            "user_version": db.execute("PRAGMA user_version").fetchone()[0],
            "tables": sorted(tables), "columns": columns, "triggers": triggers,
            "views": sorted(views), "foreign_keys": edges,
            "schema_objects": [{"type": kind, "name": name, "owner": owner}
                               for kind, name, owner, _ in objects],
            "compiled_accesses": [{"source_kind": kind, "source": s, "operation": op, "target": target}
                                  for kind, s, op, target in sorted(accesses)],
            "unresolved_schema_accesses": [
                {"source": s, "operation": op, "target": target, "schema": schema, "reason": reason}
                for s, op, target, schema, reason in sorted(unresolved)],
            "unobserved_schema_programs": [
                {"type": kind, "name": name}
                for kind, name in sorted({item for items in programs.values() for item in items} - observed)],
            "unsupported_view_operations": unsupported,
            "compile_failures": failures,
            "page_size": db.execute("PRAGMA page_size").fetchone()[0],
            "page_count": db.execute("PRAGMA page_count").fetchone()[0],
            "freelist_count": db.execute("PRAGMA freelist_count").fetchone()[0]}


def topology_catalog(paths: dict[str, Path]) -> dict:
    if set(paths) != set(ROLES):
        raise ValueError("all three existing physical roles must be inspected")
    catalogs = {role: schema_catalog(paths[role]) for role in ROLES}
    table_roles = {}
    object_roles = {}
    for role, catalog in catalogs.items():
        for table in catalog["tables"]:
            table_roles.setdefault(name_key(table), []).append(role)
        for item in catalog["schema_objects"]:
            # Triggers have their own namespace. Tables, indexes and views
            # share the other schema namespace, including case variants.
            namespace = "trigger" if item["type"] == "trigger" else "relation"
            key = namespace + ":" + name_key(item["name"])
            object_roles.setdefault(key, []).append({"role": role, **item})
    return {"roles": catalogs,
            "single_file_application_id_conflict": len({c["application_id"] for c in catalogs.values()}) != 1,
            "single_file_user_version_conflict": len({c["user_version"] for c in catalogs.values()}) != 1,
            "table_name_collisions": {name: owners for name, owners in table_roles.items() if len(owners) > 1},
            "schema_object_name_collisions": {
                key: items for key, items in sorted(object_roles.items())
                if len({item["role"] for item in items}) > 1},
            "scope": "schema, FK and compiled trigger/view accesses only; application SQL and transaction boundaries not covered"}


def index_partition(catalog: dict, knowledge_tables) -> dict:
    """Evaluate an explicit proposed index split, never choose it automatically."""
    tables = {name_key(name): name for name in catalog["tables"]}
    knowledge = {name_key(name) for name in knowledge_tables}
    if not knowledge or knowledge == set(tables) or not knowledge <= set(tables):
        raise ValueError("partition must explicitly select a nonempty proper subset of index tables")
    partition = {key: "knowledge" if key in knowledge else "episodic" for key in tables}
    views = {name_key(name): name for name in catalog["views"]}
    dependencies = {key: set() for key in views}
    for edge in catalog["compiled_accesses"]:
        if edge["source_kind"] == "view":
            dependencies[name_key(edge["source"])].add(name_key(edge["target"]))
    unobserved = {name_key(item["name"]) for item in catalog["unobserved_schema_programs"]
                  if item["type"] == "view"}
    failed_views = {name_key(item["object"]) for item in catalog["compile_failures"]
                    if item["operation"] in ("select", "columns")}
    failed_views.update(name_key(item["source"]) for item in catalog["unresolved_schema_accesses"])

    def view_layers(key):
        # Walk each reachable graph iteratively. A shared subview is not
        # a cycle, and a deeply nested catalog must not exhaust recursion.
        layers, complete = set(), True
        active, finished = set(), set()
        stack = [(key, False)]
        while stack:
            node, leaving = stack.pop()
            if leaving:
                active.remove(node)
                finished.add(node)
                continue
            if node in partition:
                layers.add(partition[node])
                continue
            if node in active:
                complete = False
                continue
            if node in finished:
                continue
            if node not in views or node in unobserved or node in failed_views:
                complete = False
                continue
            if not dependencies[node]:
                # A constant-only subview requires an explicit placement.
                complete = False
                finished.add(node)
                continue
            active.add(node)
            stack.append((node, True))
            stack.extend((target, False) for target in sorted(dependencies[node], reverse=True))
        return layers, complete and bool(layers)

    view_placements = {}
    cross_views = []
    unresolved_views = []
    for key, name in sorted(views.items()):
        layers, complete = view_layers(key)
        detail = {"view": name, "layers": sorted(layers),
                  "direct_dependencies": sorted(dependencies[key])}
        if not complete:
            unresolved_views.append(detail)
        elif len(layers) > 1:
            cross_views.append(detail)
        else:
            view_placements[key] = next(iter(layers))

    def layer(name):
        if name is None:
            return None
        key = name_key(name)
        return partition.get(key, view_placements.get(key))

    cross_fk, unresolved_fk = [], []
    for edge in catalog["foreign_keys"]:
        # FK targets must be actual tables, not views.
        left, right = partition.get(name_key(edge["source"])), partition.get(name_key(edge["target"]))
        if left is None or right is None:
            unresolved_fk.append(edge)
        elif left != right:
            cross_fk.append(edge)
    cross_trigger = []
    unresolved = []
    for edge in catalog["compiled_accesses"]:
        if edge["source_kind"] == "view":
            continue
        owner = catalog["triggers"].get(edge["source"])
        left, right = layer(owner), layer(edge["target"])
        if left is None or right is None:
            unresolved.append(edge)
        elif left != right:
            cross_trigger.append({**edge, "trigger_owner": owner})
    return {"partitions": {name: sorted(tables[key] for key, value in partition.items() if value == name)
                           for name in ("episodic", "knowledge")},
            "cross_file_foreign_keys": cross_fk, "unresolved_foreign_keys": unresolved_fk,
            "cross_file_trigger_accesses": cross_trigger,
            "view_placements": {views[key]: value for key, value in sorted(view_placements.items())},
            "cross_file_views": cross_views, "unresolved_views": unresolved_views,
            "unresolved_compiled_accesses": unresolved,
            "unresolved_schema_accesses": catalog["unresolved_schema_accesses"],
            "unobserved_schema_programs": catalog["unobserved_schema_programs"],
            "compile_failures": catalog["compile_failures"],
            "requires_explicit_cross_store_contract": bool(
                cross_fk or unresolved_fk or cross_trigger or cross_views or unresolved_views or unresolved or
                catalog["unresolved_schema_accesses"] or catalog["unobserved_schema_programs"] or
                catalog["compile_failures"]),
            "production_equivalence_proven": False}
