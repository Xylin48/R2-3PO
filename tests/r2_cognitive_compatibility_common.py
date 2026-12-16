"""Shared immutable-revision archive and durable-history readers.

Independent of the full offline executable/model fixture. Both compatibility
runners use these exact helpers; no synthetic owner or model is imported here.
"""
from __future__ import annotations

from pathlib import Path
import sqlite3
import subprocess
import tarfile

REPO = Path(__file__).resolve().parents[1]
BASELINE = "d6c9e13ce5dfc2a05bb9ab4b7b7a1e67421a82dc"
OWNERS = {
    "workspace": "SELECT store FROM ci_workspace_meta WHERE id=1",
    "queue": "SELECT token,target FROM ci_queue_meta WHERE id=1",
    "index": "SELECT token FROM ci_consolidation_meta WHERE id=1",
}


def git(*args: str) -> str:
    return subprocess.check_output(["git", "-C", str(REPO), *args], text=True).strip()


def archive(revision: str, dest: Path) -> str:
    commit = git("rev-parse", "--verify", revision + "^{commit}")
    dest.mkdir()
    tar = dest.parent / (dest.name + ".tar")
    subprocess.run(["git", "-C", str(REPO), "archive", "--format=tar", "-o", str(tar), commit],
                   check=True)
    with tarfile.open(tar) as bundle:
        bundle.extractall(dest, filter="data")
    tar.unlink()
    return commit


def ro(path: Path) -> sqlite3.Connection:
    return sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True, timeout=5)


def projection_ro(path: Path) -> sqlite3.Connection:
    """Read-only connection satisfying the actual projection owner contract."""
    db = ro(path)
    try:
        for setting in ("foreign_keys", "recursive_triggers", "query_only"):
            db.execute(f"PRAGMA {setting}=ON")
            if db.execute(f"PRAGMA {setting}").fetchone() != (1,):
                raise ValueError("projection reader connection setting unavailable: " + setting)
        return db
    except BaseException:
        db.close()
        raise


def extended_history(db: sqlite3.Connection, owner: str, *, single_layout: bool = False) -> dict[str, set[tuple]]:
    """Observe accepted operations, not disposable in-flight cursors.

    Older revisions may lack optional sidecars. A previously recorded
    row must survive even if an older executable no longer reads it.
    Pending operations can advance to terminal states, but the original
    decision, reasoning slots and sealed source evidence cannot change.
    """
    installed = {row[0] for row in db.execute(
        "SELECT name FROM main.sqlite_schema WHERE type='table'")}
    history: dict[str, set[tuple]] = {}
    if owner == "workspace" and "ci_extended_decision_v1" in installed:
        history["extended_decisions"] = set(db.execute(
            "SELECT workspace,receipt,manifest,seal,operation,note,typeof(receipt),typeof(note) "
            "FROM ci_extended_decision_v1").fetchall())
        history["extended_terminal"] = set(db.execute(
            "SELECT workspace,receipt,state,typeof(state) FROM ci_extended_decision_v1 "
            "WHERE state IN (2,3)").fetchall())
        history["extended_applied_keys"] = set(db.execute(
            "SELECT workspace,receipt,manifest,seal,operation,note "
            "FROM ci_extended_decision_v1 WHERE state=2").fetchall())
        history["extended_reasoning_slots"] = set(db.execute(
            "SELECT d.workspace,d.receipt,r.thread,r.version,r.note,"
            "s.slot,s.generation,s.native_id,s.observation,s.revision,s.digest,"
            "typeof(r.thread),typeof(r.version),typeof(r.note),typeof(s.slot),"
            "typeof(s.native_id),typeof(s.observation),typeof(s.revision) "
            "FROM ci_extended_decision_v1 d JOIN ci_concept_reasoning r ON r.id=d.receipt "
            "JOIN ci_concept_reasoning_source s ON s.receipt=r.id").fetchall())
        accepted = "ci_extended_decision_v1"
    elif owner == "index" and "ci_extended_result_v1" in installed:
        history["extended_results"] = set(db.execute(
            "SELECT id,candidate,workspace,receipt,thread,version,manifest,seal,operation,note,slots,"
            "typeof(candidate),typeof(receipt),typeof(thread),typeof(version),typeof(note) "
            "FROM ci_extended_result_v1").fetchall())
        history["extended_result_keys"] = set(db.execute(
            "SELECT workspace,receipt,manifest,seal,operation,note FROM ci_extended_result_v1").fetchall())
        if "ci_extended_delivery_proof_v1" in installed:
            history["extended_delivery_proofs"] = set(db.execute(
                "SELECT p.manifest,p.serial,p.sources,p.chain,p.proof,typeof(p.serial),typeof(p.sources) "
                "FROM ci_extended_delivery_proof_v1 p JOIN ci_extended_result_v1 r USING(manifest)").fetchall())
            history["extended_delivery_observations"] = set(db.execute(
                "SELECT o.manifest,o.position,o.observation,o.revision,o.digest,"
                "typeof(o.position),typeof(o.observation),typeof(o.revision) "
                "FROM ci_extended_delivery_source_v1 o JOIN ci_extended_result_v1 r USING(manifest)").fetchall())
        accepted = "ci_extended_result_v1"
    else:
        return history
    # The merged placement preserves both independently named local stage tables.
    prefix = ({"workspace": "r2w_", "index": "r2i_"}[owner] if single_layout else "")
    # accepted is one of the two constant table names above, not input.
    history[owner + "_accepted_manifests"] = set(db.execute(
        "SELECT m.id,m.header,m.position,m.seal,typeof(m.position) "
        "FROM " + prefix + "ci_extended_manifest_v1 m JOIN " + accepted + " a ON a.manifest=m.id").fetchall())
    history[owner + "_accepted_frames"] = set(db.execute(
        "SELECT f.manifest,f.position,f.kind,f.source_ref,f.generation,f.owner,f.native_id,f.page_end,f.payload,"
        "typeof(f.position),typeof(f.kind),typeof(f.source_ref),typeof(f.owner),"
        "typeof(f.native_id),typeof(f.page_end) "
        "FROM " + prefix + "ci_extended_frame_v1 f JOIN " + accepted + " a ON a.manifest=f.manifest").fetchall())
    return history


def preserve_history(previous: dict[str, set[tuple]], current: dict[str, set[tuple]], stage: str) -> None:
    for name, rows in previous.items():
        if not rows <= current.get(name, set()):
            raise AssertionError(f"{stage}: durable {name} lost or changed")
