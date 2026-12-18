"""Coordinated offline checkpoint of a detached four-role fixture set.

This is not production backup, a migration, or permission to activate R2.
The caller declares the complete native SQLite inventory and supplies the
actual semantic verifier. Only an acknowledged projection cut is accepted;
workspace and queue pending operations remain in the captured images.
All independent writers must be stopped; directory flocks cover only
cooperating owners. No source SQLite connection is opened read-write.
"""
from contextlib import closing
from pathlib import Path
import os
import sqlite3
import stat

from r2_cognitive_projection_experiment import transaction
from r2_cognitive_projection_group_delivery_experiment import require_current_source, require_current_target
from r2_cognitive_single_file import audit, check_integrity
from r2_cognitive_split_index_experiment import MANIFEST, load_manifest, publish_record
from r2_cognitive_split_restore_experiment import encoded, staged_split, verify_cut

RECEIPT = "prepared-set-checkpoint.json"
ROLES = ("workspace", "queue", "episodic", "knowledge")
WITNESS = ".r2-cognitive-set-v1"
INITIALIZED = ".r2-database-set-initialized"
QUALIFYING_ACTION = "compatibility-full-native-checkpoint.txt"
SUFFIXES = ("-wal", "-shm", "-journal")


def declared_native(names):
    names = tuple(names)
    if (not names or len(set(names)) != len(names) or
            any(type(name) is not str or Path(name).name != name or
                not name.endswith(".db") or name == ".db" for name in names)):
        raise ValueError("explicit distinct native database basenames required")
    return tuple(sorted(names))


def paths(root, native_names, initialized, *, live=False, receipt=False, qualifying_action=False):
    """Exact canonical fixture inventory, not discovery or provisioning."""
    native_names = declared_native(native_names)
    if type(initialized) is not bool:
        raise ValueError("explicit initialized-marker contract required")
    db_names = [*(f"{role}.db" for role in ROLES), *(f"native/{name}" for name in native_names)]
    marker_names = [MANIFEST, f"native/{WITNESS}"]
    if initialized:
        marker_names.append(f"native/{INITIALIZED}")
    if type(qualifying_action) is not bool or (qualifying_action and not initialized):
        raise ValueError("qualifying action requires an initialized native set")
    if qualifying_action:
        marker_names.append(QUALIFYING_ACTION)
    required = {*db_names, *marker_names, "native"}
    if receipt:
        required.add(RECEIPT)
    allowed = required | ({name + suffix for name in db_names for suffix in SUFFIXES} if live else set())
    audit._reject_snapshot_symlink_components(root / "native")
    if not root.is_dir() or not (root / "native").is_dir():
        raise ValueError("complete prepared fixture directories required")
    actual = {path.name for path in root.iterdir()}
    actual.update(f"native/{path.name}" for path in (root / "native").iterdir())
    if not required <= actual <= allowed:
        raise ValueError("prepared set inventory differs")
    for name in actual - {"native"}:
        path = root / name
        info = path.lstat()
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            raise ValueError(f"nonregular or aliased prepared set file: {name}")
    databases = {name: root / name for name in db_names}
    markers = {name: root / name for name in marker_names}
    audit._distinct_database_paths({**databases, **markers})
    return databases, markers


def witness(root, delivery):
    payload, _ = audit._read_snapshot_manifest(root / "native" / WITNESS)
    if payload != b"R2CISET1" + b"".join(delivery.identity()[:4]):
        raise ValueError("native witness differs from external placement manifest")


def record(root, cut, native_names, initialized, *, receipt=False, qualifying_action=False):
    native_names = declared_native(native_names)
    dbs, markers = paths(root, native_names, initialized, receipt=receipt,
                         qualifying_action=qualifying_action)
    return {**({"qualifying_action": True} if qualifying_action else {}), "format": 1, "cut": [cut[0], cut[1].hex()],
            "native_databases": list(native_names), "initialized_marker": initialized,
            "files": {name: audit._snapshot_digest(path) for name, path in {**dbs, **markers}.items()}}


def checked_record(root, expected):
    try:
        if type(expected) is not dict or type(expected["format"]) is not int or expected["format"] != 1:
            raise ValueError("invalid expected checkpoint format")
        if type(expected["cut"]) is not list or len(expected["cut"]) != 2:
            raise ValueError("invalid expected cut shape")
        cut = (expected["cut"][0], bytes.fromhex(expected["cut"][1]))
        if type(cut[0]) is not int or cut[0] < 0 or len(cut[1]) != 32:
            raise ValueError("invalid expected cut")
        native_names = declared_native(expected["native_databases"])
        initialized = expected["initialized_marker"]
    except (KeyError, TypeError, IndexError, ValueError) as error:
        raise ValueError("invalid caller-selected checkpoint") from error
    qualifying_action = expected.get("qualifying_action", False)
    actual = record(root, cut, native_names, initialized, receipt=True,
                    qualifying_action=qualifying_action)
    payload, _ = audit._read_snapshot_manifest(root / RECEIPT)
    if actual != expected or payload != encoded(expected):
        raise ValueError("prepared checkpoint receipt or images differ")
    return cut, native_names, initialized


def verify_set(root, cut, delivery, native_names, initialized, verifier, *, qualifying_action=False):
    """Run the real caller-supplied semantic gate without mutating images."""
    if load_manifest(root) != delivery:
        raise ValueError("prepared placement manifest differs")
    witness(root, delivery)
    before = record(root, cut, native_names, initialized, qualifying_action=qualifying_action)
    dbs, _ = paths(root, native_names, initialized, qualifying_action=qualifying_action)
    for path in dbs.values():
        with closing(audit._readonly_connection(path)) as db:
            db.row_factory = None
            check_integrity(db)
    verify_cut(root, cut, delivery)
    if verifier(root, cut) is not True:
        raise ValueError("prepared semantic verifier did not accept the exact set")
    if record(root, cut, native_names, initialized, qualifying_action=qualifying_action) != before:
        raise ValueError("prepared semantic verification changed sealed images")
    return before


def readonly_projection(path):
    """Open the actual projection reader contract without granting writes."""
    db = audit._readonly_connection(path)
    try:
        db.row_factory = None
        db.execute("PRAGMA foreign_keys=ON")
        db.execute("PRAGMA recursive_triggers=ON")
        if any(db.execute(f"PRAGMA {setting}").fetchone() != (1,)
               for setting in ("query_only", "foreign_keys", "recursive_triggers")):
            raise ValueError("read-only projection connection contract unavailable")
        return db
    except BaseException:
        db.close()
        raise


def checkpoint_set(root, output, native_names, *, initialized, verifier, qualifying_action=False):
    """Capture the complete declared fixture under cooperating owner locks."""
    root = Path(root).absolute()
    native_names = declared_native(native_names)
    with staged_split(root, output) as stage:
        native = root / "native"
        with audit._exclusive_native_directory(native) as fd:
            dbs, markers = paths(root, native_names, initialized, live=True, qualifying_action=qualifying_action)
            with audit._exclusive_snapshot_directories(fd, native, dbs) as validate:
                paths(root, native_names, initialized, live=True, qualifying_action=qualifying_action)
                delivery = load_manifest(root)
                witness(root, delivery)
                static = {name: audit._snapshot_digest(path) for name, path in markers.items()}
                with (closing(readonly_projection(dbs["episodic.db"])) as source,
                      closing(readonly_projection(dbs["knowledge.db"])) as target,
                      transaction(source), transaction(target)):
                    cut = require_current_source(source, delivery)
                    require_current_target(source, target, delivery, cut)
                    (stage / "native").mkdir(mode=0o700)
                    for name, path in dbs.items():
                        audit.snapshot_database(path, stage / name)
                        with (stage / name).open("rb") as stream:
                            os.fsync(stream.fileno())
                    for name, path in markers.items():
                        audit._copy_marker(path, stage / name)
                    expected = verify_set(stage, cut, delivery, native_names, initialized, verifier,
                                          qualifying_action=qualifying_action)
                    validate()
                    paths(root, native_names, initialized, live=True, qualifying_action=qualifying_action)
                    if (load_manifest(root) != delivery or require_current_source(source, delivery) != cut or
                            {name: audit._snapshot_digest(path) for name, path in markers.items()} != static):
                        raise ValueError("prepared checkpoint source changed")
                    require_current_target(source, target, delivery, cut)
                    if any(expected["files"][name] != value for name, value in static.items()):
                        raise ValueError("prepared checkpoint marker bytes differ")
                audit._sync_directory(stage / "native")
                publish_record(stage, RECEIPT, encoded(expected))
                checked_record(stage, expected)
    return expected


def restore_set(snapshot, output, expected, *, verifier):
    """Restore a caller-selected complete seal into a new private fixture."""
    snapshot = Path(snapshot).absolute()
    with staged_split(snapshot, output) as stage:
        native = snapshot / "native"
        with audit._exclusive_native_directory(native) as fd:
            cut, names, initialized = checked_record(snapshot, expected)
            qualifying_action = expected.get("qualifying_action", False)
            dbs, markers = paths(snapshot, names, initialized, receipt=True,
                                 qualifying_action=qualifying_action)
            with audit._exclusive_snapshot_directories(fd, native, dbs) as validate:
                checked_record(snapshot, expected)
                delivery = load_manifest(snapshot)
                witness(snapshot, delivery)
                (stage / "native").mkdir(mode=0o700)
                for name, path in {**dbs, **markers}.items():
                    audit._copy_marker(path, stage / name)
                if verify_set(stage, cut, delivery, names, initialized, verifier,
                              qualifying_action=qualifying_action) != expected:
                    raise ValueError("restored prepared set differs from selected seal")
                validate()
                checked_record(snapshot, expected)
                audit._sync_directory(stage / "native")
    return delivery
