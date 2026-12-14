"""Checkpoint and restore the paired experimental index roles offline."""
from contextlib import closing
import json
import os
import sqlite3

from r2_cognitive_projection_experiment import transaction
from r2_cognitive_projection_group_delivery_experiment import require_current_source, require_current_target
from r2_cognitive_single_file import audit, check_integrity
from r2_cognitive_split_index_experiment import MANIFEST, load_manifest, open_role, publish_manifest, publish_record

RECEIPT = "split-checkpoint.json"
ROLES = ("episodic", "knowledge")
NAMES = (MANIFEST, *(f"{role}.db" for role in ROLES))


def encoded(record):
    return (json.dumps(record, sort_keys=True) + "\n").encode("ascii")


def backup_role(root, snapshot, role):
    uri = (root / f"{role}.db").absolute().as_uri() + "?mode=ro"
    with (closing(sqlite3.connect(uri, uri=True)) as reader,
          closing(sqlite3.connect(snapshot / f"{role}.db")) as clone):
        reader.backup(clone)
        if clone.execute("PRAGMA journal_mode=DELETE").fetchone() != ("delete",):
            raise ValueError("checkpoint must retain a standalone SQLite image")
        check_integrity(clone)


def snapshot_receipt(root, cut):
    entries = {name: audit._snapshot_digest(root / name) for name in NAMES}
    for role in ROLES:
        path = root / f"{role}.db"
        if audit._existing_sqlite_paths(path) != [path]:
            raise ValueError("split checkpoint has SQLite sidecars")
    return {"format": 1, "cut": [cut[0], cut[1].hex()], "files": entries}


def verify_cut(root, expected, delivery):
    with (closing(open_role(root, "episodic")) as source, closing(open_role(root, "knowledge")) as target,
          transaction(source), transaction(target)):
        cut = require_current_source(source, delivery)
        require_current_target(source, target, delivery, cut)
        if cut != expected:
            raise ValueError("restored split cut differs")
        for db in (source, target):
            check_integrity(db)


def checkpoint_split(root, snapshot):
    """Checkpoint both roles while their committed cut is writer-fenced."""
    delivery = load_manifest(root)
    with (closing(open_role(root, "episodic")) as source, closing(open_role(root, "knowledge")) as target,
          transaction(source, True), transaction(target, True)):
        cut = require_current_source(source, delivery)
        require_current_target(source, target, delivery, cut)
        snapshot.mkdir()
        for role in ROLES:
            backup_role(root, snapshot, role)
        verify_cut(snapshot, cut, delivery)
        for role in ROLES:
            with (snapshot / f"{role}.db").open("rb") as stream:
                os.fsync(stream.fileno())
        publish_manifest(snapshot, delivery)
        publish_record(snapshot, RECEIPT, encoded(snapshot_receipt(snapshot, cut)))
        audit._sync_directory(snapshot.parent)
        return cut


def restore_split(snapshot, output, expected_cut):
    """Restore only the caller-selected checkpoint into a new private directory."""
    payload, _ = audit._read_snapshot_manifest(snapshot / RECEIPT)
    expected = snapshot_receipt(snapshot, expected_cut)
    if payload != encoded(expected):
        raise ValueError("split checkpoint receipt or file images differ")
    delivery = load_manifest(snapshot)
    output.mkdir()
    for role in ROLES:
        name = f"{role}.db"
        audit._copy_marker(snapshot / name, output / name)
        if audit._snapshot_digest(output / name) != expected["files"][name]:
            raise ValueError("restored split file images differ")
    verify_cut(output, expected_cut, delivery)
    publish_manifest(output, delivery)
    audit._sync_directory(output.parent)
    return delivery
