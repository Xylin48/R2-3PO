"""Read-only evidence for every native owner after an executable transition.

Matches the native startup table and marker contract in both the pinned
legacy baseline and the candidate. Schema inventory is diagnostic: it may
legitimately evolve. Existing file and enrolled generation identity may not
silently change during this in-place compatibility experiment.
"""
from contextlib import closing
import hashlib
import json
from pathlib import Path
import sqlite3
import stat

OWNERS = {
    "r2_memory.db": "memories",
    "r2_reality.db": "r2_reality_self",
    "r2_fridge.db": "r2_fridge_items",
    "r2_rewards.db": "reward_events",
    "r2_addictions.db": "addiction_events",
}
INITIALIZED = ".r2-database-set-initialized"
PROVISION = tuple(".r2-database-set-provision-" + mode + "-v1"
                  for mode in ("fresh", "legacy", "reserved"))


def regular_identity(path, *, nonempty=False):
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or (nonempty and not info.st_size):
        raise ValueError(f"invalid native installation file: {path.name}")
    return [info.st_dev, info.st_ino]


def sqlite_sidecars(root, name):
    sidecars = []
    for suffix in ("-wal", "-shm", "-journal"):
        sidecar = root / (name + suffix)
        if sidecar.exists() or sidecar.is_symlink():
            regular_identity(sidecar)
            sidecars.append(sidecar.name)
    return sidecars


def native_installation_receipt(workspace):
    """Inspect all five stopped owners without creating or repairing payloads.

    SQLite read-only WAL access may itself create transient sidecars.
    Retain both observations, not as durable installation identity.
    """
    root = Path(workspace) / "R2"
    if not root.is_dir() or any(path.is_symlink() for path in (root, *root.parents)):
        raise ValueError("native installation requires a regular directory")
    marker = root / INITIALIZED
    receipt = {"initialized": {"identity": regular_identity(marker),
                               "sha256": hashlib.sha256(marker.read_bytes()).hexdigest()},
               "owners": {}}
    if any((root / name).exists() or (root / name).is_symlink() for name in PROVISION):
        raise ValueError("native provisioning did not finish")
    for name, required in OWNERS.items():
        path = root / name
        identity = regular_identity(path, nonempty=True)
        before_sidecars = sqlite_sidecars(root, name)
        with closing(sqlite3.connect(path.absolute().as_uri() + "?mode=ro", uri=True, timeout=5)) as db:
            db.execute("PRAGMA query_only=ON")
            db.execute("BEGIN")
            if db.execute("PRAGMA main.quick_check(1)").fetchall() != [("ok",)]:
                raise ValueError(f"native integrity check failed: {name}")
            catalog = db.execute("SELECT type,name,tbl_name,sql FROM main.sqlite_schema "
                                 "WHERE name NOT GLOB 'sqlite_*' ORDER BY type,name").fetchall()
            tables = sorted(table for kind, table, _, _ in catalog if kind == "table")
            if required not in tables:
                raise ValueError(f"native owner table missing: {name}/{required}")
            generation = None
            if "r2_ci_store_identity" in tables:
                rows = db.execute("SELECT id,generation FROM main.r2_ci_store_identity").fetchall()
                if (len(rows) != 1 or type(rows[0][0]) is not int or rows[0][0] != 1 or
                        type(rows[0][1]) is not bytes or len(rows[0][1]) != 16 or not any(rows[0][1])):
                    raise ValueError(f"native generation differs: {name}")
                generation = rows[0][1].hex()
            encoded = json.dumps(catalog, ensure_ascii=False, separators=(",", ":")).encode()
            receipt["owners"][name] = {"identity": identity, "required_table": required,
                "generation": generation, "tables": tables, "schema_sha256": hashlib.sha256(encoded).hexdigest(),
                "application_id": db.execute("PRAGMA main.application_id").fetchone()[0],
                "user_version": db.execute("PRAGMA main.user_version").fetchone()[0],
                "sidecars_before_readback": before_sidecars}
            db.rollback()
        receipt["owners"][name]["sidecars_after_readback"] = sqlite_sidecars(root, name)
        if regular_identity(path, nonempty=True) != identity:
            raise ValueError(f"native owner changed during readback: {name}")
    if (regular_identity(marker) != receipt["initialized"]["identity"] or
            hashlib.sha256(marker.read_bytes()).hexdigest() != receipt["initialized"]["sha256"]):
        raise ValueError("native initialization marker changed during readback")
    return receipt


def preserve_native_installation(previous, current, stage):
    """Preserve the existing installation while allowing legitimate schema updates."""
    if set(current["owners"]) != set(OWNERS):
        raise ValueError(f"{stage}: incomplete native owner evidence")
    if previous is None:
        return
    if set(previous["owners"]) != set(OWNERS):
        raise ValueError(f"{stage}: incomplete prior native owner evidence")
    if previous["initialized"] != current["initialized"]:
        raise ValueError(f"{stage}: initialized native witness replaced or changed")
    for name, old in previous["owners"].items():
        new = current["owners"][name]
        if old["identity"] != new["identity"]:
            raise ValueError(f"{stage}: native owner file replaced: {name}")
        if old["generation"] is not None and old["generation"] != new["generation"]:
            raise ValueError(f"{stage}: native owner generation lost or changed: {name}")


def append_receipt(path, record):
    """Retain each accepted transition, including when a later one fails."""
    with Path(path).open("a", encoding="utf-8") as stream:
        stream.write(json.dumps(record, sort_keys=True, allow_nan=False) + "\n")
        stream.flush()
