"""G04 private prepared-host restart at both durable projection cuts.

Stage only reference identities belonging to existing native events. The
Python projection protocol prepares the fault cut; the original compiled
prepared host, not this helper, must recover and consume it after restore.
"""
from contextlib import closing
from pathlib import Path
import stat

from r2_cognitive_compatibility_common import projection_ro
from r2_cognitive_layout_fixture import PHYSICAL, projection_receipt
from r2_cognitive_projection_group_delivery_experiment import (
    GROUP, RECEIPT, project_next, write_reference_group,
)
from r2_cognitive_restore_layout import COGNITIVE, digest
from r2_cognitive_split_index_experiment import MANIFEST, load_manifest, open_role


CUTS = ("source-committed", "destination-committed")


def stage_native_references(workspace, generation, events, cut):
    """Create one real protocol group, optionally commit only its destination.

    The caller has already verified native generation and exact conversation
    rows in a stopped disposable clone. No native revision or model decision
    is synthesized here. New episode/job/receipt creation is left to R2.
    """
    if cut not in CUTS or not events or type(generation) is not bytes or len(generation) != 16 or not any(generation):
        raise ValueError("invalid private projection restart input")
    if any(type(event) is not int or event <= 0 for event in events):
        raise ValueError("invalid native event identity")
    root = workspace / "cognitive-prepared"
    before = projection_receipt(workspace, require_current=True)
    delivery = load_manifest(root)
    refs = {}
    with closing(open_role(root, "episodic")) as source, closing(open_role(root, "knowledge")) as target:
        def insert(db):
            for event in sorted(events):
                key = generation, 2, event
                if db.execute("SELECT id FROM main.ci_ref WHERE generation=? AND owner=? AND native_id=?", key).fetchone():
                    raise ValueError("restart input must be an unreferenced native event")
                row = db.execute("INSERT INTO main.ci_ref(generation,owner,native_id) VALUES(?,?,?)", key)
                if row.rowcount != 1 or row.lastrowid <= 0:
                    raise ValueError("reference allocation failed")
                refs[event] = row.lastrowid
        group = write_reference_group(source, target, delivery, insert)
        if (group is None or group.first != before["head"] + 1 or
                group.last - group.first + 1 != len(events)):
            raise ValueError("staged native reference group differs")
        if cut == "destination-committed" and project_next(source, target, delivery) != group:
            raise ValueError("independent destination commit differs")
    expected = {"cut": cut, "first": group.first, "last": group.last,
                "prior": before["ack_digest"], "digest": group.digest.hex(),
                "generation": generation.hex(), "references": refs}
    observed = projection_receipt(workspace)
    wanted_applied = group.last if cut == "destination-committed" else before["head"]
    if (observed["acknowledged"], observed["applied"], observed["head"]) != (
            before["head"], wanted_applied, group.last):
        raise ValueError("selected interruption boundary not reached")
    check_restart_group(workspace, expected, recovered=False)
    return expected


def check_restart_group(workspace, expected, *, recovered):
    """Retain the original group's exact source seal, one receipt and references."""
    root = workspace / "cognitive-prepared"
    digest_bytes = bytes.fromhex(expected["digest"])
    prior = bytes.fromhex(expected["prior"])
    generation = bytes.fromhex(expected["generation"])
    first, last = expected["first"], expected["last"]
    with closing(projection_ro(root / "episodic.db")) as source, closing(projection_ro(root / "knowledge.db")) as target:
        for db in (source, target):
            db.execute("BEGIN")
        if source.execute(f"SELECT last,digest FROM main.{GROUP} WHERE first=?", (first,)).fetchall() != [(last, digest_bytes)]:
            raise ValueError("original source transaction group changed")
        committed = recovered or expected["cut"] == "destination-committed"
        wanted = [(last, prior, digest_bytes)] if committed else []
        if target.execute(f"SELECT last,prior,digest FROM main.{RECEIPT} WHERE first=?", (first,)).fetchall() != wanted:
            raise ValueError("original destination receipt lost, duplicated or changed")
        for event, ref in expected["references"].items():
            for db, present in ((source, True), (target, committed)):
                actual = db.execute("SELECT id FROM main.ci_ref WHERE generation=? AND owner=2 AND native_id=?",
                                    (generation, event)).fetchall()
                if actual != ([(ref,)] if present else []):
                    raise ValueError("original projected reference identity changed")
    cut = projection_receipt(workspace, require_current=recovered)
    if recovered and cut["acknowledged"] < last:
        raise ValueError("restored group not acknowledged")
    return cut


def stopped_cut_files(workspace, present, action):
    """Exact manifest inventory for a private four-role saved cut."""
    paths = [name if name.startswith("Devices/") else "R2/" + name
             for name in present if name not in COGNITIVE]
    paths.extend(PHYSICAL["four-file"].values())
    paths.extend(("cognitive-prepared/" + MANIFEST, action))
    if len(paths) != len(set(paths)):
        raise ValueError("duplicate stopped-cut path")
    for name in paths:
        path = workspace / name
        if any(p.is_symlink() for p in (path, *path.parents)):
            raise ValueError("symlink in stopped cut")
        info = path.lstat()
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            raise ValueError("stopped cut requires independent regular files")
        if path.suffix == ".db" and any(
                Path(str(path) + suffix).exists() or Path(str(path) + suffix).is_symlink()
                for suffix in ("-wal", "-shm", "-journal")):
            raise ValueError("stopped cut is not standalone: " + name)
    return {name: digest(workspace / name) for name in paths}


def restore_stopped_cut(source, target, present, action):
    """Copy an exact standalone private cut, without opening or mutating SQLite."""
    before = stopped_cut_files(source, present, action)
    if target.exists() or target.is_symlink() or source.resolve() in target.resolve().parents:
        raise ValueError("restore requires a new independent workspace")
    target.mkdir(mode=0o700)
    for name, expected in before.items():
        old, new = source / name, target / name
        new.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        with old.open("rb") as reader, new.open("xb") as writer:
            new.chmod(0o600)
            import shutil
            shutil.copyfileobj(reader, writer)
        if digest(new) != expected or new.stat().st_ino == old.stat().st_ino and new.stat().st_dev == old.stat().st_dev:
            raise ValueError("restored cut differs or aliases source")
    if stopped_cut_files(source, present, action) != before or stopped_cut_files(target, present, action) != before:
        raise ValueError("selected stopped-cut bytes changed during restoration")
    return before
