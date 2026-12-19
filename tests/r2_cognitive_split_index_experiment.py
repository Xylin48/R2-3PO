"""Assemble the Phase G index partition in two disposable SQLite files."""
from contextlib import closing
from dataclasses import replace
import json
import os
from pathlib import Path
import sqlite3
from tempfile import NamedTemporaryFile

from r2_cognitive_projection_experiment import Binding, INDEX_APPLICATION_ID, TABLES, install_capture, one, transaction
from r2_cognitive_projection_delivery_experiment import KNOWLEDGE_APPLICATION_ID
from r2_cognitive_single_file import (
    audit, check_integrity, compare_table_rows, copy_table, objects, private_assembly,
    sequence_rows, validate_local_dependencies,
)
from r2_cognitive_topology_inventory import index_partition, schema_catalog, schema_catalog_tx
from r2_cognitive_projection_group_experiment import install_groups
from r2_cognitive_projection_group_delivery_experiment import (
    GroupDelivery, prepare_source, prepare_target, source_cursor, target_cursor,
)
from r2_cognitive_split_role_experiment import RolePair, install_role, split_catalog_digest

MANIFEST = "split-projection.json"

EPISODIC = frozenset(
    """ci_change ci_change_meta ci_consolidation_meta ci_episode ci_member
    ci_owner_probe ci_ref ci_runtime_set_v1 ci_source_revision ci_turn_feed
    ci_turn_gap_progress ci_turn_receipt ci_turn_scan ci_turn_scan_gap
    ci_turn_scan_queue""".split()
)


def placement(catalog):
    original_tables = set(catalog["tables"])
    pending_epochs = "ci_revision_epoch_pending" in original_tables
    checked_epochs = "ci_revision_epoch_checked" in original_tables
    if (checked_epochs and not pending_epochs or
            len(catalog["tables"]) != 53 + int(pending_epochs) + int(checked_epochs) or
            not EPISODIC <= original_tables):
        raise ValueError("unexpected prepared index table inventory")
    knowledge = original_tables - EPISODIC
    if pending_epochs:
        # The new queue belongs exclusively to the existing semantic
        # index/knowledge owner, never to the episodic capture role.
        from r2_cognitive_runtime_schema import declared_tables
        expected = set(declared_tables()["index"])
        if not checked_epochs:
            expected.remove("ci_revision_epoch_checked")
        if original_tables != expected:
            raise ValueError("unexpected deferred epoch index inventory")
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
    if pending_epochs:
        # The six existing revision programs still cross into the same
        # semantic owner. Their per-candidate UPSERT target is replaced
        # by the reference-key queue; no new authority or crossing is
        # inferred from a changed table count.
        revision_programs = {
            "ci_hist_epoch_v2_revision_insert", "ci_hist_epoch_v2_revision_delete",
            "ci_hist_epoch_v3_revision_update", "ci_inventory_revision_insert",
            "ci_inventory_revision_delete", "ci_inventory_revision_update_v2",
        }
        queue_accesses = {(edge["source"], edge["operation"]) for edge in crossings
                          if edge["target"] == "ci_revision_epoch_pending"}
        if queue_accesses != {(program, operation) for program in revision_programs
                              for operation in ("insert", "read", "update")}:
            raise ValueError("deferred epoch trigger ownership differs")
        if any(edge["source"] in revision_programs and
               edge["target"] in ("ci_history_candidate_epoch", "ci_inventory_extra_epoch")
               for edge in crossings):
            raise ValueError("revision trigger retained synchronous candidate fanout")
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
    if (target.in_transaction or objects(target) or one(target, "PRAGMA main.application_id") != (0,) or
            one(target, "PRAGMA main.user_version") != (0,)):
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
        if target.execute("SELECT 1 FROM main.sqlite_schema WHERE name='sqlite_sequence'").fetchone():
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
        return split_catalog_digest(target)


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


def verify_assembled_role(source, path, tables, application_id, seal, catalog):
    if audit._existing_sqlite_paths(path) != [path]:
        raise ValueError("assembled role is not a standalone SQLite file")
    with closing(sqlite3.connect(path.absolute().as_uri() + "?mode=ro", uri=True)) as db:
        db.execute("PRAGMA query_only=ON")
        db.execute("PRAGMA foreign_keys=ON")
        with transaction(db):
            if (one(db, "PRAGMA main.application_id") != (application_id,) or
                    one(db, "PRAGMA main.user_version") != (1,) or split_catalog_digest(db) != seal):
                raise ValueError("reopened split role identity differs")
            actual = objects(db)
            if set(actual) != set(catalog):
                raise ValueError("reopened split catalog differs from source placement")
            # SQLite executes triggers with an order that depends on their
            # creation order. Compare that order independently of the seal
            # calculated by the builder, for every original trigger owner.
            def trigger_order(items):
                return sorted((owner, tuple(name for kind, name, table, _ in items
                                            if kind == "trigger" and table == owner))
                              for owner in {owner for kind, _, owner, _ in items if kind == "trigger"})
            if trigger_order(actual) != trigger_order(catalog):
                raise ValueError("reopened split trigger order differs")
            for table in sorted(tables):
                compare_table_rows(source, db, table, table)
            if sequence_rows(db) != [row for row in sequence_rows(source) if row[0] in tables]:
                raise ValueError("reopened split allocation sequence differs")
            check_integrity(db)
    if audit._existing_sqlite_paths(path) != [path]:
        raise ValueError("reopened role has SQLite sidecars")


def assemble_index(index: Path, output: Path):
    """Publish both verified private roles together from one stopped snapshot.

    The directory leases protect cooperating offline users. This is not
    live migration or a substitute for stopping independent source owners.
    """
    index, output = Path(index), Path(output)
    original_output = output
    index, output = index.absolute(), output.absolute()
    for path in (index, output):
        audit._reject_snapshot_symlink_components(path)
    if not index.is_file() or not output.parent.is_dir():
        raise ValueError("prepared index and destination parent must exist")
    if output.exists():
        raise FileExistsError("split destination must be new")
    source_identity = index.stat()
    def validate_source():
        audit._reject_snapshot_symlink_components(index)
        info = index.stat()
        if (info.st_dev, info.st_ino) != (source_identity.st_dev, source_identity.st_ino):
            raise ValueError("prepared index identity changed")

    report = {}
    uri = index.as_uri() + "?mode=ro"
    with audit._exclusive_native_directory(index.parent) as native_fd, audit._exclusive_snapshot_directories(
            native_fd, index.parent, None, output.parent) as validate, private_assembly(
                output.parent) as (stage, parent_fd, validate_stage):
        validate()
        validate_stage()
        validate_source()
        with closing(sqlite3.connect(uri, uri=True)) as source:
            source.execute("PRAGMA query_only=ON")
            source.execute("PRAGMA foreign_keys=ON")
            with transaction(source):
                if (one(source, "PRAGMA main.application_id") != (INDEX_APPLICATION_ID,) or
                        one(source, "PRAGMA main.user_version") != (1,)):
                    raise ValueError("unexpected prepared index identity")
                catalog = schema_catalog_tx(source)
                tables, triggers = placement(catalog)
                original = objects(source)
                roles = (("episodic", INDEX_APPLICATION_ID), ("knowledge", KNOWLEDGE_APPLICATION_ID))
                expected = {role: role_objects(original, role, tables[role], triggers) for role, _ in roles}
                for role, application_id in roles:
                    path = stage / f"{role}.db"
                    with closing(sqlite3.connect(path, isolation_level=None)) as target:
                        seal = assemble_role(source, target, expected[role], tables[role], application_id)
                    report[role] = (original_output / path.name, seal)
                # Both closed files must pass the independent readback.
                # A later assembly must not invalidate an earlier check.
                for role, application_id in roles:
                    path = stage / f"{role}.db"
                    verify_placement(catalog, schema_catalog(path), role, tables[role], triggers)
                    verify_assembled_role(source, path, tables[role], application_id, report[role][1], expected[role])
                    with path.open("rb") as stream:
                        os.fsync(stream.fileno())
                if {path.name for path in stage.iterdir()} != {"episodic.db", "knowledge.db"}:
                    raise ValueError("unexpected split staging inventory")
                validate()
                validate_stage()
                validate_source()
                audit._reject_snapshot_symlink_components(output)
                audit._sync_directory(stage)
                audit._rename_new_directory(stage, output)
                try:
                    os.fsync(parent_fd)
                except OSError as error:
                    raise OSError("split published; directory durability not confirmed") from error
    return report


def open_role(root, role):
    path = root / f"{role}.db"
    if not path.is_file() or any(part.is_symlink() for part in (path, *path.parents)):
        raise ValueError("split requires regular database paths")
    db = sqlite3.connect(path.absolute().as_uri() + "?mode=rw", uri=True, isolation_level=None)
    try:
        for setting in ("foreign_keys=ON", "recursive_triggers=ON", "synchronous=FULL"):
            db.execute(f"PRAGMA {setting}")
        return db
    except BaseException:
        db.close()
        raise


def manifest_record(delivery):
    pair = delivery.pair
    return {
        "format": 3,
        "delivery": [field.hex() for field in delivery.identity()],
        "placement": pair.placement.hex(),
        "catalogs": {"episodic": pair.episodic.hex(), "knowledge": pair.knowledge.hex()},
    }


def manifest_bytes(delivery):
    return (json.dumps(manifest_record(delivery), sort_keys=True) + "\n").encode("ascii")


def publish_record(root, name, payload):
    final = root / name
    stream = NamedTemporaryFile(mode="wb", dir=root, delete=False)
    pending = Path(stream.name)
    try:
        with stream:
            stream.write(payload)
            stream.flush()
            os.fsync(stream.fileno())
        os.link(pending, final, follow_symlinks=False)
    finally:
        pending.unlink()
    audit._sync_directory(root)


def publish_manifest(root, delivery):
    publish_record(root, MANIFEST, manifest_bytes(delivery))


def load_manifest(root):
    payload, _ = audit._read_snapshot_manifest(root / MANIFEST)
    record = json.loads(payload)
    try:
        identity = tuple(bytes.fromhex(field) for field in record["delivery"])
        pair = RolePair(bytes.fromhex(record["placement"]), bytes.fromhex(record["catalogs"]["episodic"]),
                        bytes.fromhex(record["catalogs"]["knowledge"]))
        delivery = GroupDelivery(Binding(*identity[:5]), *identity[5:], pair=pair)
    except (KeyError, TypeError, ValueError) as error:
        raise ValueError("invalid split placement manifest") from error
    if payload != manifest_bytes(delivery):
        raise ValueError("unexpected split placement manifest")
    return delivery


def enroll_index(root, roles):
    """Bind the verified private rehearsal files and publish their opening witness last."""
    if (root / MANIFEST).exists():
        raise ValueError("split already enrolled")
    with closing(open_role(root, "episodic")) as source, closing(open_role(root, "knowledge")) as target:
        for role, db in (("episodic", source), ("knowledge", target)):
            path, seal = roles[role]
            if path != root / f"{role}.db" or split_catalog_digest(db) != seal:
                raise ValueError("prepared catalog differs before enrollment")
        witness = one(source, "SELECT workspace,queue,target,journal FROM main.ci_runtime_set_v1")
        binding = Binding(*witness, os.urandom(16))
        install_capture(source, binding)
        install_groups(source, binding)
        delivery = prepare_source(source, binding, os.urandom(16))
        prepare_target(target, delivery)
        placement_token = os.urandom(16)
        with transaction(source, True):
            episodic = install_role(source, placement_token, "episodic")
        with transaction(target, True):
            knowledge = install_role(target, placement_token, "knowledge")
        delivery = replace(delivery, pair=RolePair(placement_token, episodic, knowledge))
        for db, cursor in ((source, source_cursor), (target, target_cursor)):
            with transaction(db):
                if cursor(db, delivery) != (0, delivery.base):
                    raise ValueError("prepared split was changed during enrollment")
    publish_manifest(root, delivery)
    return delivery
