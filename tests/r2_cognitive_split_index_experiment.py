"""Assemble the Phase G index partition in two disposable SQLite files."""
from contextlib import closing
from pathlib import Path
import sqlite3

from r2_cognitive_projection_experiment import INDEX_APPLICATION_ID, TABLES, one, transaction
from r2_cognitive_projection_delivery_experiment import KNOWLEDGE_APPLICATION_ID
from r2_cognitive_single_file import (
    check_integrity, copy_table, objects, physical_catalog_digest, sequence_rows,
    validate_local_dependencies,
)
from r2_cognitive_topology_inventory import index_partition, schema_catalog

EPISODIC = frozenset(
    """ci_change ci_change_meta ci_consolidation_meta ci_episode ci_member
    ci_owner_probe ci_ref ci_runtime_set_v1 ci_source_revision ci_turn_feed
    ci_turn_gap_progress ci_turn_receipt ci_turn_scan ci_turn_scan_gap
    ci_turn_scan_queue""".split()
)


def placement(catalog):
    if len(catalog["tables"]) != 53 or not EPISODIC <= set(catalog["tables"]):
        raise ValueError("unexpected prepared index table inventory")
    knowledge = set(catalog["tables"]) - EPISODIC
    partition = index_partition(catalog, knowledge)
    dependencies = {
        "unresolved_foreign_keys", "cross_file_views", "unresolved_views",
        "unresolved_compiled_accesses", "unresolved_schema_accesses",
        "unobserved_schema_programs", "compile_failures",
    }
    if any(partition[key] for key in dependencies) or catalog["views"]:
        raise ValueError("unverified prepared index programs")
    references = partition["cross_file_foreign_keys"]
    if len(references) != 15 or any(edge["target"] != "ci_ref" or edge["source"] not in knowledge
                                   for edge in references):
        raise ValueError("unexpected prepared cross-role FK")
    crossings = partition["cross_file_trigger_accesses"]
    relocated = {edge["source"] for edge in crossings}
    if len(crossings) != 79 or len(relocated) != 17 or any(
            edge["trigger_owner"] not in TABLES or edge["target"] not in knowledge for edge in crossings):
        raise ValueError("unexpected prepared cross-role trigger")
    role_tables = {"episodic": EPISODIC, "knowledge": knowledge | set(TABLES)}
    role_triggers = {}
    for trigger, owner in catalog["triggers"].items():
        role_triggers[trigger] = "knowledge" if trigger in relocated or owner in knowledge else "episodic"
    for edge in catalog["compiled_accesses"]:
        if edge["target"] not in role_tables[role_triggers[edge["source"]]]:
            raise ValueError(f"trigger would lose original dependency: {edge}")
    return role_tables, role_triggers


def role_objects(catalog, role, tables, triggers):
    return [
        (kind, name, owner, sql) for kind, name, owner, sql in catalog
        if ((kind in ("table", "index") and owner in tables) or
            (kind == "trigger" and triggers[name] == role))
    ]


def assemble_role(source, target, catalog, tables, application_id):
    if objects(target) or one(target, "PRAGMA main.application_id") != (0,):
        raise ValueError("split destination must be empty and unused")
    if one(target, "PRAGMA foreign_keys") != (0,):
        raise ValueError("split destination requires detached bulk assembly")
    with transaction(target, True):
        for kind, name, owner, sql in catalog:
            if kind == "table":
                target.execute(sql)
        for table in sorted(tables):
            copy_table(source, target, table)
        sequences = [row for row in sequence_rows(source) if row[0] in tables]
        target.execute("DELETE FROM main.sqlite_sequence")
        target.executemany("INSERT INTO main.sqlite_sequence(name,seq) VALUES(?,?)", sequences)
        for kind, name, owner, sql in catalog:
            if kind in ("index", "trigger"):
                target.execute(sql)
        target.execute(f"PRAGMA main.application_id={application_id}")
        target.execute("PRAGMA main.user_version=1")
        if set(objects(target)) != set(catalog) or sequence_rows(target) != sequences:
            raise ValueError("split catalog or allocation sequence differs")
        check_integrity(target)
        validate_local_dependencies(target)
        return physical_catalog_digest(target)


def verify_placement(original, rebuilt, role, tables, triggers):
    if (set(rebuilt["tables"]) != tables or
            rebuilt["triggers"] != {name: owner for name, owner in original["triggers"].items()
                                    if triggers[name] == role}):
        raise ValueError("prepared split object placement differs")
    def edges(catalog, key, include):
        return {tuple(sorted(edge.items())) for edge in catalog[key] if include(edge)}
    if (edges(original, "foreign_keys", lambda edge: edge["source"] in tables) !=
            edges(rebuilt, "foreign_keys", lambda edge: True) or
            edges(original, "compiled_accesses", lambda edge: triggers[edge["source"]] == role) !=
            edges(rebuilt, "compiled_accesses", lambda edge: True) or
            any(rebuilt[key] for key in ("compile_failures", "unobserved_schema_programs",
                                         "unresolved_schema_accesses", "unsupported_view_operations"))):
        raise ValueError("prepared split dependency identities differ")


def assemble_index(index: Path, output: Path):
    """Use a stopped, private prepared index. Return only after both roles verify."""
    catalog = schema_catalog(index)
    tables, triggers = placement(catalog)
    output.mkdir()
    report = {}
    uri = index.resolve().as_uri() + "?mode=ro"
    with closing(sqlite3.connect(uri, uri=True)) as source, transaction(source):
        if (one(source, "PRAGMA main.application_id") != (INDEX_APPLICATION_ID,) or
                one(source, "PRAGMA main.user_version") != (1,)):
            raise ValueError("unexpected prepared index identity")
        original = objects(source)
        for role, application_id in (("episodic", INDEX_APPLICATION_ID),
                                     ("knowledge", KNOWLEDGE_APPLICATION_ID)):
            path = output / f"{role}.db"
            with closing(sqlite3.connect(path, isolation_level=None)) as target:
                seal = assemble_role(source, target, role_objects(original, role, tables[role], triggers),
                                     tables[role], application_id)
            verify_placement(catalog, schema_catalog(path), role, tables[role], triggers)
            report[role] = (path, seal)
    return report
