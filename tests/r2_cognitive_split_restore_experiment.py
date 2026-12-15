"""Checkpoint and restore the paired experimental index roles offline."""
from contextlib import closing, contextmanager
import json
import os
from pathlib import Path
import shutil
import sqlite3
import stat
import tempfile

from r2_cognitive_projection_experiment import transaction
from r2_cognitive_prepared_cut_verification import audit_cut
from r2_cognitive_projection_group_delivery_experiment import require_current_source, require_current_target
from r2_cognitive_single_file import audit, check_integrity
from r2_cognitive_split_index_experiment import MANIFEST, load_manifest, open_role, publish_manifest, publish_record

RECEIPT = "split-checkpoint.json"
ROLES = ("episodic", "knowledge")
NAMES = (MANIFEST, *(f"{role}.db" for role in ROLES))


def encoded(record):
    return (json.dumps(record, sort_keys=True) + "\n").encode("ascii")


def directory_identity(path):
    info = path.stat()
    return info.st_dev, info.st_ino


@contextmanager
def staged_split(root, output):
    """Publish a completed offline fixture, never a half-created destination.

    The private stage and final path share a parent. Existing destination
    entries are not replaced. A final parent-sync failure is reported but
    must not delete an already published complete set. These are cooperating
    offline fixture paths, not an adversarial filesystem or live installer.
    """
    root, output = Path(root).absolute(), Path(output).absolute()
    for path in (root, output):
        audit._reject_snapshot_symlink_components(path)
    if not root.is_dir() or not output.parent.is_dir():
        raise ValueError("split source and destination parent must exist")
    if output.exists() or output.is_symlink():
        raise FileExistsError("split destination must be new")
    if root.resolve() == output.resolve() or root.resolve() in output.resolve().parents:
        raise ValueError("split destination must be outside the source")
    source_identity = directory_identity(root)
    parent_fd = os.open(output.parent, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC)
    try:
        info = os.fstat(parent_fd)
        parent_identity = info.st_dev, info.st_ino
        stage = Path(tempfile.mkdtemp(prefix=".r2-split-", dir=output.parent))
        info = os.stat(stage.name, dir_fd=parent_fd, follow_symlinks=False)
        stage_identity = info.st_dev, info.st_ino
        if not stat.S_ISDIR(info.st_mode):
            raise ValueError("invalid split staging directory")
        published = False
        try:
            yield stage
            for path in (root, output, stage):
                audit._reject_snapshot_symlink_components(path)
            if (directory_identity(root) != source_identity or
                    directory_identity(output.parent) != parent_identity or
                    directory_identity(stage) != stage_identity):
                raise ValueError("split source, staging directory or destination parent changed")
            audit._sync_directory(stage)
            audit._rename_new_directory(stage, output)
            published = True
            audit._sync_directory(output.parent)
        finally:
            if not published:
                # A renamed parent must not redirect cleanup into a
                # replacement directory. Remove only the original stage.
                try:
                    entry = os.stat(stage.name, dir_fd=parent_fd, follow_symlinks=False)
                except FileNotFoundError:
                    pass
                else:
                    if not stat.S_ISDIR(entry.st_mode) or (entry.st_dev, entry.st_ino) != stage_identity:
                        raise ValueError("split staging directory replaced; cleanup refused")
                    shutil.rmtree(stage.name, dir_fd=parent_fd)
    finally:
        os.close(parent_fd)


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


def checked_snapshot(root, cut):
    """Require exact sealed inventory and a caller-selected acknowledged cut."""
    if {path.name for path in root.iterdir()} != {*NAMES, RECEIPT}:
        raise ValueError("split checkpoint receipt or file images differ: unexpected inventory")
    payload, _ = audit._read_snapshot_manifest(root / RECEIPT)
    expected = snapshot_receipt(root, cut)
    if payload != encoded(expected):
        raise ValueError("split checkpoint receipt or file images differ")
    return expected


def verify_history_cut(source, target, delivery):
    # The hot current-cut reader checks lineage, receipts and current
    # row agreement. Publication of a detached image additionally
    # requires the entire retained history to reach the sealed seed.
    try:
        audit_cut(source, target, delivery.schema, delivery.base, delivery.identity())
    except (AssertionError, ValueError) as error:
        raise ValueError("restored split history differs") from error


def verify_cut(root, expected, delivery):
    with (closing(open_role(root, "episodic")) as source, closing(open_role(root, "knowledge")) as target,
          transaction(source), transaction(target)):
        cut = require_current_source(source, delivery)
        require_current_target(source, target, delivery, cut)
        if cut != expected:
            raise ValueError("restored split cut differs")
        verify_history_cut(source, target, delivery)
        for db in (source, target):
            check_integrity(db)


def checkpoint_split(root, snapshot):
    """Capture both roles under writer fences; publish only a verified set."""
    root = Path(root).absolute()
    with staged_split(root, snapshot) as stage:
        delivery = load_manifest(root)
        with (closing(open_role(root, "episodic")) as source, closing(open_role(root, "knowledge")) as target,
              transaction(source, True), transaction(target, True)):
            cut = require_current_source(source, delivery)
            require_current_target(source, target, delivery, cut)
            for role in ROLES:
                backup_role(root, stage, role)
            verify_cut(stage, cut, delivery)
            for role in ROLES:
                with (stage / f"{role}.db").open("rb") as stream:
                    os.fsync(stream.fileno())
            publish_manifest(stage, delivery)
            expected = snapshot_receipt(stage, cut)
            publish_record(stage, RECEIPT, encoded(expected))
            if (checked_snapshot(stage, cut) != expected or load_manifest(root) != delivery or
                    require_current_source(source, delivery) != cut):
                raise ValueError("split source or staged checkpoint changed")
            require_current_target(source, target, delivery, cut)
        # Release the original transactions before the final publication;
        # the sealed private images already represent the selected cut.
    return cut


def restore_split(snapshot, output, expected_cut):
    """Restore only the selected checkpoint; do not activate the output."""
    snapshot = Path(snapshot).absolute()
    with staged_split(snapshot, output) as stage:
        expected = checked_snapshot(snapshot, expected_cut)
        delivery = load_manifest(snapshot)
        for role in ROLES:
            name = f"{role}.db"
            audit._copy_marker(snapshot / name, stage / name)
            if audit._snapshot_digest(stage / name) != expected["files"][name]:
                raise ValueError("restored split file images differ")
        verify_cut(stage, expected_cut, delivery)
        publish_manifest(stage, delivery)
        if (snapshot_receipt(stage, expected_cut) != expected or
                checked_snapshot(snapshot, expected_cut) != expected):
            raise ValueError("split source or restored images changed")
        # The restored working pair is not a new sealed checkpoint. The
        # original checkpoint receipt remains in the immutable source.
    return delivery
