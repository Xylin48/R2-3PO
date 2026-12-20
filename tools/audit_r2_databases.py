#!/usr/bin/env python3
"""Read-only preflight audit for R2's SQLite databases.

Point --root at the R2 data directory containing r2_reality.db, r2_fridge.db,
r2_memory.db, r2_rewards.db, and r2_addictions.db. The tool never initializes R2, creates tables, or migrates a
source database. --snapshot-dir makes independent SQLite-backup snapshots
without overwriting existing files, then audits those snapshots. For a
cross-database-consistent snapshot, stop R2 before running this tool.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import ctypes
import errno
import fcntl
import hashlib
import json
import os
import re
import shutil
import sqlite3
import stat
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

DATABASES = (
    "r2_reality.db", "r2_fridge.db", "r2_memory.db",
    "r2_rewards.db", "r2_addictions.db",
)
# Device databases are optional because some installations do not deploy those
# peripherals. If present, they are audited and snapshotted too.
OPTIONAL_DATABASES = (
    "Devices/GameBoyAdvance/gameboy.db",
    "Devices/GameBoyAdvance/State/console_state.db",
)
ALL_DATABASES = DATABASES + OPTIONAL_DATABASES
# Snapshot names are deliberately independent of the configured live paths.
# No default path is inferred for an optional cognitive installation.
COGNITIVE_DATABASES = (
    "Cognitive/workspace.db", "Cognitive/queue.db", "Cognitive/index.db",
)
COGNITIVE_APP_IDS = dict(zip(COGNITIVE_DATABASES, (1379021655, 1379021656, 1379021641)))
INITIALIZED_MARKER = ".r2-database-set-initialized"
PROVISION_MARKERS = (
    ".r2-database-set-provision-fresh-v1",
    ".r2-database-set-provision-legacy-v1",
    ".r2-database-set-provision-reserved-v1",
)
NATIVE_COGNITIVE_MARKER = ".r2-cognitive-set-v1"
NATIVE_COGNITIVE_PENDING = ".r2-cognitive-set-v1.pending"
SNAPSHOT_MANIFEST = "r2-snapshot-manifest.v1.json"
SNAPSHOT_PENDING = ".r2-snapshot-manifest.v1.pending"
LEGACY_PHANTOM_DESCRIPTION = (
    "Guaranteed filling burger generated because the fridge was empty"
)


def _readonly_connection(path: Path) -> sqlite3.Connection:
    uri = path.resolve().as_uri() + "?mode=ro"
    db = sqlite3.connect(uri, uri=True, timeout=2.0)
    try:
        db.row_factory = sqlite3.Row
        db.execute("PRAGMA query_only=ON")
    except sqlite3.Error:
        db.close()
        raise
    return db


def _sqlite_error_detail(exc: sqlite3.Error) -> str:
    # A read-only SQLite connection cannot recover a hot rollback journal.
    # Distinguish that condition from corruption or ordinary contention.
    if (getattr(exc, "sqlite_errorcode", None) ==
            getattr(sqlite3, "SQLITE_READONLY_ROLLBACK", 776)):
        return ("SQLite requires hot rollback journal recovery; preserve the "
                "database and its journal together for detached recovery")
    return f"{type(exc).__name__}: {exc}"


def _existing_sqlite_paths(path: Path) -> list[Path]:
    candidates = [path, *(path.with_name(path.name + suffix)
                          for suffix in ("-wal", "-shm", "-journal"))]
    return [candidate for candidate in candidates
            if candidate.exists() or candidate.is_symlink()]


def _invalid_database_path(path: Path, existing: list[Path]) -> str | None:
    for candidate in existing:
        if candidate.is_symlink():
            return f"SQLite path is a symlink; refusing to follow it: {candidate.name}"
        if not candidate.is_file():
            return f"SQLite path is not a regular file: {candidate.name}"
    if existing and path not in existing:
        return "database file is missing but SQLite sidecars exist: " + ", ".join(
            candidate.name for candidate in existing
        )
    return None


def snapshot_database(source: Path, destination: Path) -> None:
    """Create a private, consistent SQLite backup without changing the source."""
    conflicts = _existing_sqlite_paths(destination)
    if conflicts:
        raise FileExistsError(f"refusing existing snapshot path: {conflicts[0]}")
    busy_since: float | None = None

    def check_backup_progress(status: int, _remaining: int, _total: int) -> None:
        nonlocal busy_since
        if status not in (sqlite3.SQLITE_BUSY, sqlite3.SQLITE_LOCKED):
            busy_since = None
            return
        now = time.monotonic()
        if busy_since is None:
            busy_since = now
        elif now - busy_since >= 2.0:
            raise sqlite3.OperationalError("database remained locked during snapshot")

    source_db: sqlite3.Connection | None = None
    target_db: sqlite3.Connection | None = None
    created = False
    try:
        source_db = _readonly_connection(source)
        # O_EXCL prevents races and mode 0600 keeps copied memories private.
        fd = os.open(destination, os.O_CREAT | os.O_EXCL | os.O_RDWR, 0o600)
        os.close(fd)
        created = True
        target_db = sqlite3.connect(destination, timeout=2.0)
        source_db.backup(target_db, pages=256, progress=check_backup_progress, sleep=0.05)
        target_db.commit()
        # A detached backup must be self-contained, not dependent on WAL
        # sidecars or on a later read-only open recreating them.
        if target_db.execute("PRAGMA journal_mode=DELETE").fetchone()[0].lower() != "delete":
            raise sqlite3.OperationalError("could not finalize standalone snapshot")
    except Exception:
        if target_db is not None:
            target_db.close()
            target_db = None
        if created:
            try:
                destination.unlink()
            except OSError:
                pass
        raise
    finally:
        if source_db is not None:
            source_db.close()
        if target_db is not None:
            target_db.close()


def _database_paths(root: Path, gameboy_root: Path | None,
                    cognitive_paths: dict[str, Path] | None = None) -> dict[str, Path]:
    paths = {name: root / name for name in ALL_DATABASES}
    if gameboy_root is not None:
        for name in OPTIONAL_DATABASES:
            paths[name] = gameboy_root / Path(name).relative_to("Devices/GameBoyAdvance")
    if cognitive_paths is not None:
        if set(cognitive_paths) != set(COGNITIVE_DATABASES):
            raise ValueError("all three cognitive roles must be specified together")
        paths.update({name: cognitive_paths[name] for name in COGNITIVE_DATABASES})
    return paths


def _distinct_database_paths(paths: dict[str, Path]) -> None:
    """Check all main paths and sidecar identities before opening SQLite."""
    names: dict[Path, str] = {}
    identities: dict[tuple[int, int], str] = {}
    for name, path in paths.items():
        for suffix in ("", "-wal", "-shm", "-journal"):
            candidate = path.with_name(path.name + suffix)
            normalized = Path(os.path.abspath(candidate))
            role = name + suffix
            if normalized in names:
                raise OSError(f"database paths alias: {names[normalized]} and {role}")
            names[normalized] = role
            if not candidate.exists() and not candidate.is_symlink():
                continue
            info = candidate.lstat()
            if suffix and info.st_nlink != 1:
                raise OSError(f"SQLite sidecar is hard-linked: {role}")
            identity = (info.st_dev, info.st_ino)
            if identity in identities:
                raise OSError(f"database files alias: {identities[identity]} and {role}")
            identities[identity] = role


def _path_has_symlink_component(path: Path) -> bool:
    return any(component.is_symlink() for component in (*reversed(path.parents), path))


def _reject_snapshot_symlink_components(path: Path) -> None:
    """Refuse an existing symlink at any destination ancestor or leaf."""
    absolute = path.absolute()
    for component in reversed((absolute, *absolute.parents)):
        if component.is_symlink():
            raise OSError(f"refusing symlinked snapshot destination: {component}")


@contextmanager
def _exclusive_native_directory(root: Path):
    """Use the same directory flock as the core, without creating a lockfile."""
    if _path_has_symlink_component(root):
        raise OSError("refusing symlinked native database directory")
    fd = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC)
    try:
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as exc:
            raise OSError("R2 native database directory is in use; stop the core before snapshot") from exc
        yield fd
    finally:
        os.close(fd)


@contextmanager
def _exclusive_snapshot_directories(native_fd: int, root: Path,
                                    cognitive_paths: dict[str, Path] | None, destination: Path | None = None):
    """Same parent-directory flock contract as the cooperating scheduler.

    Capture also locks its destination; restore publishes a new directory
    with a non-replacing rename and locks only the sealed source parents.
    An absent configured parent remains an absent role; it must not appear
    during this capture. Independent device writers still require shutdown.
    """
    native = os.fstat(native_fd)
    held = {(native.st_dev, native.st_ino)}
    observations = {root.absolute(): (native.st_dev, native.st_ino)}
    descriptors = []
    parents = [path.parent.absolute() for path in (cognitive_paths or {}).values()]
    if destination is not None:
        parents.append(destination.absolute())

    def validate():
        for path, expected in observations.items():
            if _path_has_symlink_component(path):
                raise OSError(f"snapshot directory became symlinked: {path}")
            try:
                info = path.stat()
            except FileNotFoundError:
                if expected is None:
                    continue
                raise OSError(f"locked snapshot directory disappeared: {path}")
            if not stat.S_ISDIR(info.st_mode) or (info.st_dev, info.st_ino) != expected:
                raise OSError(f"snapshot directory identity changed: {path}")

    try:
        for path in parents:
            if path in observations:
                continue
            if _path_has_symlink_component(path):
                raise OSError(f"refusing symlinked snapshot directory: {path}")
            try:
                fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC)
            except FileNotFoundError:
                if destination is not None and path == destination.absolute():
                    raise
                observations[path] = None
                continue
            try:
                info = os.fstat(fd)
                identity = (info.st_dev, info.st_ino)
                if identity not in held:
                    try:
                        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    except BlockingIOError as exc:
                        raise OSError(f"R2 derived or snapshot directory is in use: {path}") from exc
                    held.add(identity)
                    descriptors.append(fd)
                    fd = None
                observations[path] = identity
            finally:
                if fd is not None:
                    os.close(fd)
        validate()
        yield validate
    finally:
        for fd in reversed(descriptors):
            os.close(fd)


def _native_provision_state(root: Path) -> dict[str, Any]:
    """Mirror the native reservation protocol; never create a role here."""
    state = {"status": "unmarked", "markers": [], "sizes": {}, "error": None}
    try:
        for name in (INITIALIZED_MARKER, *PROVISION_MARKERS):
            path = root / name
            if path.exists() or path.is_symlink():
                st = path.lstat()
                if not stat.S_ISREG(st.st_mode) or st.st_nlink != 1 or (
                        name != INITIALIZED_MARKER and st.st_size != 0):
                    raise ValueError(f"invalid native provisioning marker: {name}")
                state["markers"].append(name)
        fresh, legacy, reserved = (name in state["markers"] for name in PROVISION_MARKERS)
        established = INITIALIZED_MARKER in state["markers"]
        if fresh and legacy:
            raise ValueError("conflicting native provisioning intents")
        for name in DATABASES:
            path = root / name
            existing = _existing_sqlite_paths(path)
            error = _invalid_database_path(path, existing)
            if error:
                raise ValueError(f"{name}: {error}")
            if existing:
                st = path.lstat()
                if st.st_nlink != 1:
                    raise ValueError(f"native role has additional hard links: {name}")
                state["sizes"][name] = st.st_size
        sizes = state["sizes"]
        if established:
            state["status"] = "established"
            if set(sizes) != set(DATABASES) or any(size <= 0 for size in sizes.values()):
                raise ValueError("established native roles must all be present and nonempty")
        elif reserved:
            state["status"] = "reserved"
            if set(sizes) != set(DATABASES):
                raise ValueError("reserved native role missing; refusing to recreate it")
            if legacy and sizes["r2_memory.db"] <= 0:
                raise ValueError("original legacy memory role is empty")
            if not (fresh or legacy) and any(size <= 0 for size in sizes.values()):
                raise ValueError("original complete native role is empty")
        elif fresh or legacy:
            state["status"] = "reserving"
            if legacy and sizes.get("r2_memory.db", 0) <= 0:
                raise ValueError("original legacy memory role is missing or empty")
            for name, size in sizes.items():
                if legacy and name == "r2_memory.db":
                    continue
                if size or len(_existing_sqlite_paths(root / name)) != 1:
                    raise ValueError(f"unexpected data before native reservation: {name}")
        elif not sizes:
            state["status"] = "fresh"
        elif set(sizes) == {"r2_memory.db"}:
            state["status"] = "legacy"
        elif set(sizes) == set(DATABASES):
            state["status"] = "complete"
        else:
            state["status"] = "partial"
    except (OSError, ValueError) as exc:
        state["error"] = str(exc)
        state["status"] = "invalid"
    return state


def _complete_native_reservation(state: dict[str, Any]) -> bool:
    """A reserved original complete set is not fresh/legacy provisioning."""
    return (state["status"] == "reserved" and
            not any(name in state["markers"] for name in PROVISION_MARKERS[:2]))


def _provision_allowed(report: dict[str, Any], explicit: bool) -> bool:
    state = report["native_provision"]
    if not explicit or state["error"]:
        return False
    if _complete_native_reservation(state):
        return True
    if state["status"] in ("fresh", "reserving", "reserved"):
        # Native reservation happens before the cognitive scheduler is opened.
        # Existing cognitive identity is evidence of an earlier installation.
        return (report["native_cognitive_witness"]["status"] == "absent" and
                (report["cognitive"] is None or report["cognitive"]["status"] == "not_initialized"))
    return False


def _provision_policy_error(report: dict[str, Any], explicit: bool, *,
                            require_startup: bool = False) -> str | None:
    state = report["native_provision"]
    if state["error"]:
        return state["error"]
    if state["status"] in ("reserved", "reserving") and not explicit:
        return "native provisioning requires explicit --allow-native-provision"
    if (state["status"] in ("fresh", "legacy", "reserved", "reserving") and
            not _complete_native_reservation(state) and (
                report["native_cognitive_witness"]["status"] != "absent" or
                (report["cognitive"] is not None and report["cognitive"]["status"] != "not_initialized"))):
        return "native provisioning conflicts with an existing cognitive installation"
    if (explicit or require_startup) and state["status"] in ("complete", "legacy") and any(
            size <= 0 for size in state["sizes"].values()):
        return "unmarked original native role is empty"
    return None


def _native_owner_schema_error(report: dict[str, Any]) -> str | None:
    """Match the native startup table check without requiring new schema on legacy sets."""
    if (not report["initialized_marker"]["present"] and
            report["native_cognitive_witness"]["status"] == "absent"):
        return None
    expected = dict(zip(DATABASES, ("r2_reality_self", "r2_fridge_items", "memories",
                                   "reward_events", "addiction_events")))
    for name, table in expected.items():
        if table not in report["databases"][name]["tables"]:
            return f"initialized native role lacks expected table: {name}/{table}"
    return None


def _native_cognitive_witness(root: Path) -> dict[str, Any]:
    """Mirror r2_ci_native_set.h without creating or completing a witness."""
    result: dict[str, Any] = {"status": "absent", "identities": None, "source_name": None, "error": None}
    try:
        names = (NATIVE_COGNITIVE_MARKER, NATIVE_COGNITIVE_PENDING)
        entries = []
        for name in names:
            try:
                info = (root / name).lstat()
            except FileNotFoundError:
                entries.append(None)
                continue
            if not stat.S_ISREG(info.st_mode):
                raise ValueError("native cognitive witness is not a regular file")
            entries.append(info)
        final, pending = entries
        if final is None and pending is None:
            return result
        if final is not None and pending is not None:
            if ((final.st_dev, final.st_ino) != (pending.st_dev, pending.st_ino) or
                    final.st_nlink != 2 or pending.st_nlink != 2):
                raise ValueError("ambiguous native cognitive witness publication")
            state = "linked_pending"
        else:
            if (final or pending).st_nlink != 1:
                raise ValueError("unexpected native cognitive witness hard link")
            state = "published" if final is not None else "pending"
        selected = final or pending
        source_name = names[0] if final is not None else names[1]
        if selected.st_size != 72 or _path_has_symlink_component(root / source_name):
            raise ValueError("partial or invalid native cognitive witness")
        fd = os.open(root / source_name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_CLOEXEC)
        with os.fdopen(fd, "rb") as stream:
            opened = os.fstat(stream.fileno())
            if (opened.st_dev, opened.st_ino) != (selected.st_dev, selected.st_ino):
                raise ValueError("native cognitive witness changed while opening")
            content = stream.read(73)
        tokens = [content[8+i*16:24+i*16] for i in range(4)]
        if len(content) != 72 or content[:8] != b"R2CISET1" or not all(any(token) for token in tokens):
            raise ValueError("invalid native cognitive witness content")
        result.update(status=state, source_name=source_name,
                      identities=dict(zip(("workspace", "queue", "target", "journal"),
                                          (token.hex() for token in tokens))))
    except (OSError, ValueError) as exc:
        result.update(status="invalid", error=str(exc))
    return result


def _copy_marker(source: Path, destination: Path) -> None:
    """Preserve the native initialized-set witness, not a replacement marker."""
    created = False
    try:
        with os.fdopen(os.open(source, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_CLOEXEC), "rb") as reader:
            if not stat.S_ISREG(os.fstat(reader.fileno()).st_mode):
                raise OSError("snapshot copy source is not a regular file")
            fd = os.open(destination, os.O_WRONLY | os.O_CREAT | os.O_EXCL |
                         os.O_NOFOLLOW | os.O_CLOEXEC, 0o600)
            created = True
            with os.fdopen(fd, "wb") as writer:
                shutil.copyfileobj(reader, writer)
                writer.flush()
                os.fsync(writer.fileno())
    except Exception:
        if created:
            destination.unlink()
        raise


def _snapshot_digest(path: Path) -> dict[str, Any]:
    if _path_has_symlink_component(path):
        raise OSError(f"snapshot path traverses a symlink: {path.name}")
    if not stat.S_ISREG(path.lstat().st_mode):
        raise OSError(f"invalid snapshot file: {path.name}")
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC | os.O_NONBLOCK)
    with os.fdopen(fd, "rb") as stream:
        before = os.fstat(stream.fileno())
        if not stat.S_ISREG(before.st_mode) or before.st_nlink != 1:
            raise OSError(f"invalid snapshot file: {path.name}")
        digest = hashlib.sha256()
        length = 0
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
            length += len(block)
        after = os.fstat(stream.fileno())
        if (length != before.st_size or
                (before.st_size, before.st_mtime_ns, before.st_ctime_ns) !=
                (after.st_size, after.st_mtime_ns, after.st_ctime_ns)):
            raise OSError(f"snapshot changed during verification: {path.name}")
        return {"size": length, "sha256": digest.hexdigest()}


def _sync_directory(path: Path) -> None:
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def _snapshot_space(paths: dict[str, Path], names: list[str], destination: Path) -> dict[str, int]:
    """Estimate logical SQLite copy bytes, including committed WAL pages.

    Reserve temporary journal space for the largest destination. This
    is a conservative estimate, not a reservation against other writers.
    """
    sizes = []
    for name in names:
        db = _readonly_connection(paths[name])
        try:
            db.execute("BEGIN")
            pages = db.execute("PRAGMA page_count").fetchone()[0]
            page_size = db.execute("PRAGMA page_size").fetchone()[0]
            if pages < 0 or page_size <= 0:
                raise OSError(f"invalid SQLite size estimate: {name}")
            sizes.append(pages * page_size)
        except sqlite3.OperationalError as exc:
            if (getattr(exc, "sqlite_errorcode", 0) & 255) in (sqlite3.SQLITE_BUSY, sqlite3.SQLITE_LOCKED):
                raise sqlite3.OperationalError("database remained locked during snapshot space preflight") from exc
            if getattr(exc, "sqlite_errorcode", None) == getattr(sqlite3, "SQLITE_READONLY_ROLLBACK", 776):
                raise sqlite3.OperationalError(f"{name}: {_sqlite_error_detail(exc)}") from exc
            raise
        finally:
            db.close()
    logical = sum(sizes)
    overhead = max(1024 * 1024, 2 * max(sizes, default=0))
    free = shutil.disk_usage(destination).free
    if free < logical + overhead:
        raise OSError(f"insufficient snapshot space: need estimated {logical + overhead} bytes, have {free}")
    return {"logical_bytes": logical, "reserve_bytes": overhead, "available_bytes": free}


def _manifest_roles(cognitive: bool, version: int = 3) -> tuple[str, ...]:
    return (*ALL_DATABASES, *(COGNITIVE_DATABASES if cognitive else ()), INITIALIZED_MARKER,
            *((NATIVE_COGNITIVE_MARKER,) if version >= 2 else ()),
            *(PROVISION_MARKERS if version >= 3 else ()))


def _publish_snapshot_manifest(root: Path, cognitive: bool, present: set[str],
                               space: dict[str, int]) -> None:
    entries = {}
    for name in _manifest_roles(cognitive):
        path = root / name
        if name not in present:
            if _existing_sqlite_paths(path):
                raise OSError(f"unexpected file in snapshot: {name}")
            entries[name] = {"present": False}
            continue
        if _existing_sqlite_paths(path) != [path]:
            raise OSError(f"snapshot has SQLite sidecars: {name}")
        entries[name] = {"present": True, **_snapshot_digest(path)}
        fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)
        parent = path.parent
        while parent != root:
            _sync_directory(parent)
            parent = parent.parent
    _sync_directory(root)
    pending, final = root / SNAPSHOT_PENDING, root / SNAPSHOT_MANIFEST
    created = published = False
    try:
        fd = os.open(pending, os.O_WRONLY | os.O_CREAT | os.O_EXCL |
                     os.O_NOFOLLOW | os.O_CLOEXEC, 0o600)
        created = True
        with os.fdopen(fd, "w", encoding="utf-8") as stream:
            json.dump({"format": 3, "cognitive_configured": cognitive,
                       "entries": entries, "space_estimate": space}, stream, indent=2, sort_keys=True)
            stream.write("\n")
            stream.flush()
            os.fsync(stream.fileno())
        # Publish without overwriting even if another operator created
        # the final name between preflight and completion.
        os.link(pending, final, follow_symlinks=False)
        published = True
        pending.unlink()
        created = False
        _sync_directory(root)
    except Exception:
        if published:
            final.unlink()
        if created:
            pending.unlink()
        raise


def _manifest_identity(info: os.stat_result) -> tuple:
    return (info.st_dev, info.st_ino, info.st_mode, info.st_nlink,
            info.st_size, info.st_mtime_ns, info.st_ctime_ns)


def _read_snapshot_manifest(path: Path) -> tuple[bytes, tuple]:
    """Read one bounded regular-file incarnation of the seal, never a FIFO."""
    if _path_has_symlink_component(path):
        raise ValueError("missing or invalid completed snapshot manifest")
    try:
        before = path.lstat()
    except FileNotFoundError as exc:
        raise ValueError("missing or invalid completed snapshot manifest") from exc
    if not stat.S_ISREG(before.st_mode) or before.st_nlink != 1:
        raise ValueError("missing or invalid completed snapshot manifest")
    limit = 1024 * 1024
    if before.st_size > limit:
        raise ValueError("snapshot manifest exceeds format limit")
    expected = _manifest_identity(before)
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_CLOEXEC)
    with os.fdopen(fd, "rb") as stream:
        if _manifest_identity(os.fstat(stream.fileno())) != expected:
            raise ValueError("snapshot manifest changed while opening")
        payload = stream.read(limit + 1)
        if (len(payload) != before.st_size or
                _manifest_identity(os.fstat(stream.fileno())) != expected):
            raise ValueError("snapshot manifest changed during read")
    return payload, expected


def verify_snapshot_manifest(root: Path) -> dict[str, Any]:
    """Verify exact captured bytes and missing/present roles without opening SQLite."""
    result: dict[str, Any] = {"status": "invalid", "error": None, "cognitive_configured": None}
    try:
        seal = root / SNAPSHOT_MANIFEST
        payload, seal_identity = _read_snapshot_manifest(seal)
        if _existing_sqlite_paths(root / SNAPSHOT_PENDING):
            raise ValueError("interrupted snapshot publication; review preserved files")
        data = json.loads(payload.decode("utf-8"))
        if not isinstance(data, dict) or type(data.get("format")) is not int or data["format"] not in (1, 2, 3):
            raise ValueError("unsupported snapshot manifest format")
        version = data["format"]
        if (_existing_sqlite_paths(root / NATIVE_COGNITIVE_PENDING) or
                (version == 1 and _existing_sqlite_paths(root / NATIVE_COGNITIVE_MARKER))):
            raise ValueError("unrecorded or interrupted native cognitive witness in snapshot")
        if version < 3 and any(_existing_sqlite_paths(root / name) for name in PROVISION_MARKERS):
            raise ValueError("unrecorded native provisioning markers in snapshot")
        configured = data.get("cognitive_configured")
        if type(configured) is not bool:
            raise ValueError("invalid cognitive scope")
        result["cognitive_configured"] = configured
        roles = _manifest_roles(configured, version)
        entries = data.get("entries")
        if not isinstance(entries, dict) or set(entries) != set(roles):
            raise ValueError("snapshot role inventory mismatch")
        if not configured and any(_existing_sqlite_paths(root / name) for name in COGNITIVE_DATABASES):
            raise ValueError("unrecorded cognitive snapshot files")
        for name in roles:
            item = entries[name]
            if not isinstance(item, dict) or type(item.get("present")) is not bool:
                raise ValueError(f"invalid manifest entry: {name}")
            path = root / name
            existing = _existing_sqlite_paths(path)
            if not item["present"]:
                if set(item) != {"present"} or existing:
                    raise ValueError(f"unexpected snapshot file: {name}")
                continue
            if (set(item) != {"present", "size", "sha256"} or
                    type(item["size"]) is not int or item["size"] < 0 or
                    not isinstance(item["sha256"], str) or
                    not re.fullmatch(r"[0-9a-f]{64}", item["sha256"]) or existing != [path]):
                raise ValueError(f"missing, malformed or sidecar-dependent snapshot: {name}")
            if _snapshot_digest(path) != {"size": item["size"], "sha256": item["sha256"]}:
                raise ValueError(f"snapshot bytes differ from manifest: {name}")
        if version >= 2 and entries[NATIVE_COGNITIVE_MARKER]["present"] and not configured:
            raise ValueError("established native cognitive witness lacks captured cognitive scope")
        if (_path_has_symlink_component(seal) or _manifest_identity(seal.lstat()) != seal_identity or
                _existing_sqlite_paths(root / SNAPSHOT_PENDING)):
            raise ValueError("snapshot manifest changed during verification")
        # Carry the digest of the exact parsed bytes into callers' comparisons.
        # The present/missing inventory alone cannot distinguish two seals.
        result.update(status="verified", format=version, present=[name for name in roles if entries[name]["present"]],
                      missing=[name for name in roles if not entries[name]["present"]],
                      manifest_sha256=hashlib.sha256(payload).hexdigest())
    except (OSError, ValueError, RuntimeError) as exc:
        result["error"] = str(exc)
    return result


def create_snapshot_set(root: Path, snapshot_dir: Path, *,
                        gameboy_root: Path | None = None,
                        cognitive_paths: dict[str, Path] | None = None,
                        seal_empty: bool = False) -> list[Path]:
    """Snapshot under the native core lock. Independent device writers must also be stopped."""
    _reject_snapshot_symlink_components(snapshot_dir)
    snapshot_dir.mkdir(parents=True, exist_ok=True, mode=0o700)
    _reject_snapshot_symlink_components(snapshot_dir)
    with _exclusive_native_directory(root) as native_fd:
        with _exclusive_snapshot_directories(native_fd, root, cognitive_paths, snapshot_dir) as validate:
            return _create_snapshot_set_locked(root, snapshot_dir, gameboy_root, cognitive_paths, seal_empty, validate)


def _create_snapshot_set_locked(root: Path, snapshot_dir: Path,
                                gameboy_root: Path | None,
                                cognitive_paths: dict[str, Path] | None,
                                seal_empty: bool, validate_directories) -> list[Path]:
    validate_directories()
    paths = _database_paths(root, gameboy_root, cognitive_paths)
    conflicts = [path for name in (*ALL_DATABASES, *COGNITIVE_DATABASES, INITIALIZED_MARKER,
                                     NATIVE_COGNITIVE_MARKER, NATIVE_COGNITIVE_PENDING, *PROVISION_MARKERS,
                                     SNAPSHOT_MANIFEST, SNAPSHOT_PENDING)
                 for path in _existing_sqlite_paths(snapshot_dir / name)]
    if conflicts:
        joined = ", ".join(str(path.relative_to(snapshot_dir)) for path in conflicts)
        raise FileExistsError(f"refusing to mix with existing snapshot file(s): {joined}")

    # Refuse a database or parent-directory symlink before reading/copying it.
    linked_sources = [name for name, path in paths.items() if _path_has_symlink_component(path)]
    if linked_sources:
        joined = ", ".join(linked_sources)
        raise OSError(f"refusing symlink database path(s): {joined}")

    sources = []
    for name, path in paths.items():
        existing = _existing_sqlite_paths(path)
        error = _invalid_database_path(path, existing)
        if error is not None:
            raise OSError(f"{name}: {error}")
        if existing:
            sources.append(name)

    _distinct_database_paths(paths)
    marker = root / INITIALIZED_MARKER
    marker_present = marker.exists() or marker.is_symlink()
    if marker_present and (marker.is_symlink() or not marker.is_file()):
        raise OSError("invalid native initialized-set marker")
    provision = _native_provision_state(root)
    if provision["error"]:
        raise OSError(provision["error"])
    witness = _native_cognitive_witness(root)
    if witness["error"]:
        raise OSError(witness["error"])
    if witness["status"] != "absent" and cognitive_paths is None:
        raise OSError("established native cognitive witness requires all three configured backup paths")
    # Reserve both marker names even if the pending and final names are
    # legitimate hard links from an interrupted publication.
    reserved = {Path(os.path.abspath(root / name)) for name in
                (NATIVE_COGNITIVE_MARKER, NATIVE_COGNITIVE_PENDING, *PROVISION_MARKERS)}
    for path in paths.values():
        if any(Path(os.path.abspath(path.with_name(path.name + suffix))) in reserved
               for suffix in ("", "-wal", "-shm", "-journal")):
            raise OSError("database path aliases reserved native cognitive witness")
    witness_source = root / (witness["source_name"] or NATIVE_COGNITIVE_MARKER)
    # No destination may coincide with any configured source or its sidecar,
    # even when that source is currently absent.
    _distinct_database_paths({**paths, "native-marker": marker, "native-cognitive": witness_source,
        **{f"provision:{name}": root / name for name in PROVISION_MARKERS}, **{
        f"snapshot:{name}": snapshot_dir / name
        for name in (*paths, INITIALIZED_MARKER, NATIVE_COGNITIVE_MARKER,
                     NATIVE_COGNITIVE_PENDING, *PROVISION_MARKERS, SNAPSHOT_MANIFEST, SNAPSHOT_PENDING)}})
    # Check destination parent components and filesystem before copying.
    # A single snapshot root must not hide a second mounted filesystem.
    for name in paths:
        parent = (snapshot_dir / name).parent
        _reject_snapshot_symlink_components(parent)
        while not parent.exists():
            parent = parent.parent
        if not parent.is_dir() or parent.stat().st_dev != snapshot_dir.stat().st_dev:
            raise OSError(f"snapshot destination is not on the snapshot filesystem: {name}")
    space = _snapshot_space(paths, sources, snapshot_dir) if sources else {}
    created: list[Path] = []
    marker_copies: list[Path] = []
    try:
        for name in sources:
            destination = snapshot_dir / name
            _reject_snapshot_symlink_components(destination.parent)
            destination.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
            _reject_snapshot_symlink_components(destination.parent)
            if (name in DATABASES and provision["sizes"].get(name) == 0 and
                    len(_existing_sqlite_paths(paths[name])) == 1):
                # Preserve zero-byte placeholders and ambiguous original files.
                # SQLite backup must not turn either into an apparently initialized role.
                _copy_marker(paths[name], destination)
            else:
                snapshot_database(paths[name], destination)
            created.append(destination)
        if marker_present:
            marker_destination = snapshot_dir / INITIALIZED_MARKER
            _copy_marker(marker, marker_destination)
            marker_copies.append(marker_destination)
        if witness["status"] != "absent":
            # A complete pending identity is captured as the canonical
            # published marker, with no mutation of either source name.
            destination = snapshot_dir / NATIVE_COGNITIVE_MARKER
            _copy_marker(witness_source, destination)
            marker_copies.append(destination)
            copy = _native_cognitive_witness(snapshot_dir)
            if copy["status"] != "published" or copy["identities"] != witness["identities"]:
                raise OSError("copied native cognitive witness differs")
        for name in PROVISION_MARKERS:
            if name in provision["markers"]:
                destination = snapshot_dir / name
                _copy_marker(root / name, destination)
                marker_copies.append(destination)
        validate_directories()
        if created or marker_copies or seal_empty:
            _publish_snapshot_manifest(snapshot_dir, cognitive_paths is not None,
                                       set(sources) | {path.name for path in marker_copies}, space)
    except Exception:
        for path in [*created, *marker_copies]:
            try:
                path.unlink()
            except OSError:
                pass
        raise
    return created


def audit_database(path: Path) -> dict[str, Any]:
    existing = _existing_sqlite_paths(path)
    report: dict[str, Any] = {
        "path": str(path),
        # An incomplete store with orphaned sidecars needs review as well.
        "exists": bool(existing),
        "integrity": None,
        "tables": {},
        "legacy_phantom_food_records": [],
        "foreign_key_violations": [],
        "error": None,
    }
    error = _invalid_database_path(path, existing)
    if error is not None:
        report["error"] = error
        return report
    if not report["exists"]:
        report["error"] = "database file not found"
        return report

    db: sqlite3.Connection | None = None
    try:
        db = _readonly_connection(path)
        report["integrity"] = [
            str(row[0]) for row in db.execute("PRAGMA integrity_check").fetchall()
        ]
        report["foreign_key_violations"] = [
            {"table": str(row[0]), "rowid": row[1],
             "parent": str(row[2]), "fkid": int(row[3])}
            for row in db.execute("PRAGMA foreign_key_check").fetchall()
        ]
        table_rows = db.execute(
            "SELECT name FROM sqlite_master "
            "WHERE type='table' AND name NOT LIKE 'sqlite_%' ORDER BY name"
        ).fetchall()

        for table_row in table_rows:
            table = str(table_row[0])
            quoted = '"' + table.replace('"', '""') + '"'
            columns = [
                str(row[1]) for row in db.execute(f"PRAGMA table_info({quoted})")
            ]
            count = int(db.execute(f"SELECT COUNT(*) FROM {quoted}").fetchone()[0])
            report["tables"][table] = {"rows": count, "columns": columns}

            if "description" in columns:
                matches = int(db.execute(
                    f"SELECT COUNT(*) FROM {quoted} WHERE description = ?",
                    (LEGACY_PHANTOM_DESCRIPTION,),
                ).fetchone()[0])
                if matches:
                    report["legacy_phantom_food_records"].append(
                        {"table": table, "rows": matches}
                    )
    except sqlite3.Error as exc:
        report["error"] = _sqlite_error_detail(exc)
    finally:
        if db is not None:
            db.close()
    return report


def _table_columns(db: sqlite3.Connection, table: str) -> set[str]:
    quoted = '"' + table.replace('"', '""') + '"'
    return {str(row[1]) for row in db.execute(f"PRAGMA table_info({quoted})")}


def _relationship_check(
    source_db: sqlite3.Connection | None,
    source_name: str,
    source_table: str,
    source_column: str,
    target_db: sqlite3.Connection | None,
    target_name: str,
    target_table: str,
    target_column: str,
) -> dict[str, Any]:
    name = f"{source_name}:{source_table}.{source_column}->{target_name}:{target_table}.{target_column}"
    result: dict[str, Any] = {
        "name": name, "status": "not_checked",
        "source_database": source_name, "source_table": source_table,
        "source_column": source_column, "target_database": target_name,
        "target_table": target_table, "target_column": target_column,
        "checked_rows": 0, "orphan_count": 0, "orphan_values": [],
    }
    if source_db is None or target_db is None:
        result["reason"] = "source or target database file is unavailable"
        return result
    try:
        source_tables = {str(row[0]) for row in source_db.execute(
            "SELECT name FROM sqlite_master WHERE type='table'"
        )}
        target_tables = {str(row[0]) for row in target_db.execute(
            "SELECT name FROM sqlite_master WHERE type='table'"
        )}
        if source_table not in source_tables or target_table not in target_tables:
            result["reason"] = "legacy schema is missing a source or target table"
            return result
        source_columns = _table_columns(source_db, source_table)
        target_columns = _table_columns(target_db, target_table)
        if source_column not in source_columns or target_column not in target_columns:
            result["reason"] = "legacy schema is missing a source or target column"
            return result
        qs = '"' + source_table.replace('"', '""') + '"'
        qc = '"' + source_column.replace('"', '""') + '"'
        required = (source_table, source_column) in {
            ("r2_alternate_self_branches", "log_event_id"),
            ("r2_alternate_self_event_links", "branch_id"),
            ("r2_alternate_self_event_links", "event_id"),
            ("r2_diary_entry_links", "diary_entry_id"),
            ("r2_sensory_journal", "event_id"),
            ("r2_sensory_journal_diary_links", "event_id"),
            ("r2_sensory_journal_diary_links", "diary_entry_id"),
            ("r2_sensory_journal_reflection_links", "event_id"),
            ("r2_sensory_journal_reflection_links", "diary_entry_id"),
            ("r2_log_activity_sessions", "start_event_id"),
            ("r2_log_milestones", "first_event_id"),
            ("r2_log_conversations", "event_id"),
            ("r2_log_inner_states", "event_id"),
            ("r2_log_beliefs", "last_event_id"),
            ("r2_log_structured_revisions", "event_id"),
            ("r2_log_continuity", "last_event_id"),
            ("r2_log_hypotheticals", "event_id"),
            ("r2_log_system_snapshots", "event_id"),
            ("r2_log_links", "from_event_id"),
            ("r2_log_links", "to_event_id"),
        }
        select_columns = qc
        match_conditions = ""
        if (source_table == "reward_once_keys"
                and {"target", "source"} <= source_columns & target_columns):
            # Reward retries resolve a receipt by ID and its owning key.
            select_columns += ", target, source"
            match_conditions = " AND target=? AND source=?"
        if source_table == "reward_once_keys" and "reality_meal_key" in target_columns:
            # Meal receipts have their own namespace, even if target/source match.
            match_conditions += " AND reality_meal_key IS NULL"
        select_sql = f"SELECT {select_columns} FROM {qs}" + (
            "" if required else f" WHERE {qc} IS NOT NULL"
        )
        # These older reward records use zero for a relationship that has
        # not been established yet. Check every populated ID.
        if (source_table, source_column) in {
            ("reward_events", "log_event_id"),
            ("reward_once_keys", "reward_event_id"),
        }:
            select_sql += f" AND {qc} <> 0"
        qt = '"' + target_table.replace('"', '""') + '"'
        qtc = '"' + target_column.replace('"', '""') + '"'
        orphan_values: list[Any] = []
        orphan_count = 0
        checked_rows = 0
        for row in source_db.execute(select_sql):
            value = row[0]
            checked_rows += 1
            if value is None or target_db.execute(
                f"SELECT 1 FROM {qt} WHERE {qtc}=?{match_conditions} LIMIT 1", tuple(row)
            ).fetchone() is None:
                orphan_count += 1
                if len(orphan_values) < 50:
                    # A malformed SQLite BLOB is evidence of a broken ID,
                    # not an excuse to lose the complete JSON report.
                    orphan_values.append({"type": "blob", "hex": value.hex()}
                                         if isinstance(value, bytes) else value)
        result["status"] = "checked"
        result["checked_rows"] = checked_rows
        result["orphan_count"] = orphan_count
        result["orphan_values"] = orphan_values
    except sqlite3.Error as exc:
        result["status"] = "error"
        result["reason"] = f"{type(exc).__name__}: {exc}"
    return result


def _food_learning_relationship_check(
    source_db: sqlite3.Connection | None,
    target_db: sqlite3.Connection | None,
    target_name: str,
) -> dict[str, Any]:
    """Check exact retained source identity or acknowledged native delivery.

    Reality is sampled first; a pending delivery may already exist at its
    destination, so only committed ACKs require a matching receiver receipt.
    Older installations without this source table have no such obligations.
    """
    source_table = "r2_food_learning_delivery"
    target_table, target_column = {
        "r2_reality.db": ("r2_food_experiences", "id"),
        "r2_rewards.db": ("reward_events", "reality_meal_key"),
        "r2_addictions.db": ("addiction_events", "reality_food_key"),
    }[target_name]
    result: dict[str, Any] = {
        "name": f"r2_reality.db:{source_table}.delivery_key->{target_name}:{target_table}.{target_column}",
        "status": "not_checked", "source_database": "r2_reality.db",
        "source_table": source_table, "source_column": "delivery_key",
        "target_database": target_name, "target_table": target_table,
        "target_column": target_column, "checked_rows": 0,
        "orphan_count": 0, "orphan_values": [],
    }
    if source_db is None:
        result["reason"] = "source database file unavailable"
        return result
    try:
        if not _table_columns(source_db, source_table):
            result["reason"] = "legacy schema has no food learning deliveries"
            return result
        where = {
            "r2_reality.db": "",
            "r2_rewards.db": " WHERE is_rating=0 AND reward_done=1",
            "r2_addictions.db": " WHERE addiction_done=1",
        }[target_name]
        query = ("SELECT delivery_key,experience_id,food_name,is_rating,score,"
                 "occurred_at,details FROM r2_food_learning_delivery" + where + " ORDER BY id")
        required = {
            "r2_reality.db": {"id", "food_name", "eaten_at", "rated_at"},
            "r2_rewards.db": {"reality_meal_key", "target", "source", "points", "reason",
                              "occurred_at", "modifier", "expires_at", "voluntary_choice"},
            "r2_addictions.db": {"reality_food_key", "target", "event_kind", "enjoyment",
                                 "reality_food_score", "source", "details", "occurred_at"},
        }[target_name]
        target_ready = target_db is not None and required <= _table_columns(target_db, target_table)
        for key, experience_id, food, rating, score, occurred, details in source_db.execute(query):
            result["checked_rows"] += 1
            valid = (isinstance(key, str) and len(key) == 32
                     and all(c in "0123456789abcdef" for c in key)
                     and isinstance(experience_id, int) and experience_id > 0
                     and isinstance(food, str) and 0 < len(food.encode("utf-8")) <= 4096 and "\x00" not in food
                     and type(rating) is int and rating in (0, 1)
                     and type(score) is int and (-1 if rating == 0 else 0) <= score <= 100
                     and type(occurred) is int and occurred > 0
                     and (rating == 1 or occurred <= 2**63 - 1 - 1800)
                     and isinstance(details, str) and "\x00" not in details)
            matched = False
            if valid and target_ready and target_db is not None:
                if target_name == "r2_reality.db":
                    sql = ("SELECT count(*) FROM r2_food_experiences WHERE id=? "
                           "AND food_name=? COLLATE NOCASE AND "
                           + ("rated_at" if rating else "eaten_at") + "=?")
                    args = (experience_id, food, occurred)
                elif target_name == "r2_rewards.db":
                    sql = ("SELECT count(*) FROM reward_events WHERE reality_meal_key=? COLLATE BINARY "
                           "AND target=? COLLATE BINARY AND source='food_consumed' COLLATE BINARY "
                           "AND points=2 AND reason=? COLLATE BINARY AND occurred_at=? "
                           "AND modifier=4 AND expires_at=? AND voluntary_choice=0")
                    args = (key, food, "Food consumption completed and modeled fullness/satisfaction state was updated.",
                            occurred, occurred + 1800)
                else:
                    sql = ("SELECT count(*) FROM addiction_events WHERE reality_food_key=? COLLATE BINARY "
                           "AND target=? COLLATE BINARY AND event_kind=? COLLATE BINARY AND enjoyment=? "
                           "AND reality_food_score=? AND source=? COLLATE BINARY "
                           "AND details=? COLLATE BINARY AND occurred_at=?")
                    args = (key, food, "enjoyment" if rating else "choice", 50 if score == -1 else score,
                            score, "food_feedback" if rating else "eating", details, occurred)
                matched = target_db.execute(sql, args).fetchone()[0] == 1
            if not matched:
                result["orphan_count"] += 1
                if len(result["orphan_values"]) < 50:
                    result["orphan_values"].append({"type": "blob", "hex": key.hex()}
                                                   if isinstance(key, bytes) else key)
        result["status"] = "checked"
    except (sqlite3.Error, UnicodeError) as exc:
        result["status"] = "error"
        result["reason"] = f"{type(exc).__name__}: {exc}"
    return result


def audit_relationships(
    root: Path, reports: dict[str, dict[str, Any]]
) -> list[dict[str, Any]]:
    """Read-only relationship traversal with one read snapshot per database."""
    connections: dict[str, sqlite3.Connection | None] = {}
    reopen_errors: dict[str, str] = {}
    # The Reality ACK references native Reward/Addiction receipts, and
    # Reward references Life Log. Select source snapshots before destinations.
    for name in ("r2_reality.db", "r2_rewards.db", "r2_addictions.db", "r2_memory.db"):
        path = root / name
        if reports[name]["error"] is not None or not reports[name]["exists"]:
            connections[name] = None
            continue
        connection = None
        try:
            connection = _readonly_connection(path)
            connection.execute("BEGIN")
            # A deferred BEGIN alone leaves the snapshot unselected.
            connection.execute("SELECT count(*) FROM sqlite_schema").fetchone()
            connections[name] = connection
        except (OSError, sqlite3.Error) as exc:
            if connection is not None:
                connection.close()
            connections[name] = None
            reopen_errors[name] = f"{type(exc).__name__}: {exc}"

    relations = [
        ("r2_memory.db", "r2_log_events", "session_id", "r2_memory.db", "r2_log_sessions", "id"),
        ("r2_memory.db", "r2_log_events", "related_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_log_activity_sessions", "start_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_log_activity_sessions", "end_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_log_milestones", "first_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_log_conversations", "event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_log_inner_states", "event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_log_beliefs", "last_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_log_structured_revisions", "event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_log_continuity", "last_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_log_links", "from_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_log_links", "to_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_log_hypotheticals", "event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_log_system_snapshots", "event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_visual_experiences", "life_log_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_alternate_self_branches", "log_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_alternate_self_branches", "evidence_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_alternate_self_event_links", "branch_id", "r2_memory.db", "r2_alternate_self_branches", "id"),
        ("r2_memory.db", "r2_alternate_self_event_links", "event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_diary_entry_links", "log_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_diary_entry_links", "diary_entry_id", "r2_memory.db", "diary_entries", "id"),
        ("r2_memory.db", "r2_sensory_journal", "event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_sensory_journal_diary_links", "event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_sensory_journal_diary_links", "diary_entry_id", "r2_memory.db", "diary_entries", "id"),
        ("r2_memory.db", "r2_sensory_journal_reflection_links", "event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_memory.db", "r2_sensory_journal_reflection_links", "diary_entry_id", "r2_memory.db", "diary_entries", "id"),
        ("r2_rewards.db", "reward_events", "log_event_id", "r2_memory.db", "r2_log_events", "id"),
        ("r2_rewards.db", "reward_once_keys", "reward_event_id", "r2_rewards.db", "reward_events", "id"),
    ]
    output = []
    try:
        for src_name, src_table, src_col, dst_name, dst_table, dst_col in relations:
            result = _relationship_check(
                connections[src_name], src_name, src_table, src_col,
                connections[dst_name], dst_name, dst_table, dst_col,
            )
            failed = [name for name in dict.fromkeys((src_name, dst_name))
                      if name in reopen_errors]
            if failed:
                result["status"] = "error"
                result["reason"] = "; ".join(
                    f"{name}: relationship audit reopen failed: {reopen_errors[name]}"
                    for name in failed)
            output.append(result)
        for target_name in ("r2_reality.db", "r2_rewards.db", "r2_addictions.db"):
            result = _food_learning_relationship_check(
                connections["r2_reality.db"], connections[target_name], target_name,
            )
            failed = [name for name in dict.fromkeys(("r2_reality.db", target_name))
                      if name in reopen_errors]
            if failed:
                result["status"] = "error"
                result["reason"] = "; ".join(
                    f"{name}: relationship audit reopen failed: {reopen_errors[name]}"
                    for name in failed)
            output.append(result)
    finally:
        for connection in connections.values():
            if connection is not None:
                connection.close()
    return output


def _identity_row(db: sqlite3.Connection, table: str, columns: tuple[str, ...]) -> tuple[bytes, ...]:
    # All identifiers are fixed by the internal callers, not by CLI input.
    rows = db.execute(f"SELECT {', '.join(columns)} FROM {table} WHERE id=1").fetchall()
    if len(rows) != 1:
        raise ValueError(f"{table}: missing or ambiguous identity")
    values = tuple(rows[0])
    if any(not isinstance(value, bytes) or len(value) != 16 or not any(value) for value in values):
        raise ValueError(f"{table}: invalid identity")
    return values


def audit_cognitive_binding(paths: dict[str, Path],
                            reports: dict[str, dict[str, Any]]) -> dict[str, Any]:
    present = [name for name in COGNITIVE_DATABASES if reports[name]["exists"]]
    result: dict[str, Any] = {"status": "not_initialized", "present": present, "error": None}
    if not present:
        return result
    if len(present) != len(COGNITIVE_DATABASES):
        return {**result, "status": "incomplete", "error": "partial cognitive store set; preserve for review"}
    if any(reports[name]["error"] or reports[name]["integrity"] != ["ok"] or
           reports[name]["foreign_key_violations"] for name in present):
        return {**result, "status": "invalid", "error": "cognitive store integrity or access failure"}
    connections: list[sqlite3.Connection] = []
    try:
        for name in COGNITIVE_DATABASES:
            db = _readonly_connection(paths[name])
            connections.append(db)
            db.execute("BEGIN")
            if (db.execute("PRAGMA application_id").fetchone()[0] != COGNITIVE_APP_IDS[name] or
                    db.execute("PRAGMA user_version").fetchone()[0] != 1):
                raise ValueError(f"{name}: unexpected application ID or schema version")
        work, queue, index = connections
        (workspace,) = _identity_row(work, "ci_workspace_meta", ("store",))
        queue_token, queue_target = _identity_row(queue, "ci_queue_meta", ("token", "target"))
        work_target, work_journal = _identity_row(work, "ci_delivery", ("target", "journal"))
        (target,) = _identity_row(index, "ci_consolidation_meta", ("token",))
        (journal,) = _identity_row(index, "ci_change_meta", ("token",))
        if queue_target != target or work_target != target or work_journal != journal:
            raise ValueError("cognitive workspace/queue/index binding mismatch")
        witness_exists = index.execute(
            "SELECT count(*) FROM sqlite_schema WHERE name='ci_runtime_set_v1' COLLATE NOCASE"
        ).fetchone()[0]
        if witness_exists:
            if (witness_exists != 1 or
                    index.execute("SELECT count(*) FROM ci_runtime_set_v1").fetchone()[0] != 1 or
                    _identity_row(index, "ci_runtime_set_v1", ("workspace", "queue", "target", "journal"))
                    != (workspace, queue_token, target, journal)):
                raise ValueError("established cognitive set witness mismatch")
        result.update(status="bound", witness="established" if witness_exists else "legacy_unrecorded",
                      identities={"workspace": workspace.hex(), "queue": queue_token.hex(),
                                                  "target": target.hex(), "journal": journal.hex()})
    except (OSError, sqlite3.Error, ValueError) as exc:
        result.update(status="invalid", error=str(exc))
    finally:
        for db in connections:
            db.close()
    return result


def audit_cognitive_handoffs(paths: dict[str, Path], binding: dict[str, Any]) -> dict[str, Any]:
    """Offline read-only cross-store checks, not a new owner or migration.

    Use one query-only connection over detached files so joins compare exact
    identities without loading entire archives into Python. Old generations,
    pending claims, unresolved source observations, and unvisited coverage
    are not corruption merely because they have not completed.
    """
    result: dict[str, Any] = {"status": "checked", "checks": {}, "error": None}
    if binding["status"] != "bound":
        return {**result, "status": "not_checked", "reason": "no complete bound cognitive set"}
    db = sqlite3.connect(":memory:", uri=True, timeout=2.0)
    db.row_factory = sqlite3.Row
    try:
        for alias, name in zip(("work", "queue", "idx", "native"),
                               (*COGNITIVE_DATABASES, "r2_memory.db")):
            path = paths[name]
            if _path_has_symlink_component(path) or not path.is_file():
                raise ValueError(f"invalid detached role: {name}")
            db.execute(f"ATTACH DATABASE ? AS {alias}", (path.resolve().as_uri() + "?mode=ro",))
        db.execute("PRAGMA query_only=ON")
        db.execute("BEGIN")
        queue_token = bytes.fromhex(binding["identities"]["queue"])
        # Count violations and retain at most eight numeric identifiers.
        # No source text or model payload is returned by these queries.
        def check(name: str, query: str, args: tuple = ()) -> None:
            count = db.execute("SELECT count(*) FROM (" + query + ")", args).fetchone()[0]
            samples = [row[0] for row in db.execute(query + " LIMIT 8", args)]
            result["checks"][name] = {"status": "invalid" if count else "ok",
                                      "violations": count, "sample_ids": samples}

        def table_exists(schema: str, table: str) -> bool:
            return db.execute(f"SELECT count(*) FROM {schema}.sqlite_schema "
                              "WHERE type='table' AND name=? COLLATE NOCASE", (table,)).fetchone()[0] == 1

        check("job_observation", """
            SELECT j.id FROM queue.ci_job j
            LEFT JOIN idx.ci_source_revision r ON r.generation=j.generation
              AND r.owner=j.owner AND r.native_id=j.native_id
            WHERE r.native_id IS NULL OR r.observation<j.observation OR r.revision<j.revision
               OR (r.revision=j.revision AND (r.known<>1 OR r.digest IS NOT j.digest))
            ORDER BY j.id
        """)
        check("acknowledged_turn_receipt", """
            SELECT j.id FROM queue.ci_job j LEFT JOIN idx.ci_turn_receipt r
              ON r.generation=j.generation AND r.owner=j.owner AND r.native_id=j.native_id
              AND r.revision=j.revision AND r.digest=j.digest AND r.method=j.method
            WHERE j.state=5 AND (r.episode IS NULL OR r.episode IS NOT j.episode)
            ORDER BY j.id
        """)
        check("turn_receipt_anchor", """
            SELECT r.native_id FROM idx.ci_turn_receipt r
            LEFT JOIN idx.ci_episode e ON e.id=r.episode AND e.kind='conversation_turn'
            LEFT JOIN idx.ci_ref a ON a.id=e.anchor_ref
            LEFT JOIN idx.ci_member m ON m.episode_id=e.id AND m.ref_id=e.anchor_ref AND m.role=1
            WHERE e.id IS NULL OR a.id IS NULL OR m.ref_id IS NULL OR a.generation IS NOT r.generation
               OR a.owner IS NOT r.owner OR a.native_id IS NOT r.native_id
            ORDER BY r.native_id
        """)
        # Delivery may be interrupted between starting and finishing a
        # change. Its active event is the next actual journal ID, not done+1.
        delivery = db.execute("SELECT done,active,through_id,after_id FROM work.ci_delivery WHERE id=1").fetchone()
        if delivery is None:
            raise ValueError("missing workspace delivery checkpoint")
        done, active, through, after = delivery
        valid = (all(type(value) is int for value in delivery) and done >= 0 and after >= 0 and
                 through >= after and (active > done if active else through == after == 0))
        if valid and done:
            valid = db.execute("SELECT 1 FROM idx.ci_change WHERE id=?", (done,)).fetchone() is not None
        if valid and active:
            following = db.execute("SELECT min(id) FROM idx.ci_change WHERE id>?", (done,)).fetchone()[0]
            valid = following == active
        result["checks"]["delivery_checkpoint"] = {
            "status": "ok" if valid else "invalid", "done": done, "active": active,
            "through": through, "after": after,
        }

        # All seven current core evidence adapters share the native memory
        # store. Older source generations are retained, not rewritten.
        generation = None
        if table_exists("native", "r2_ci_store_identity"):
            rows = db.execute("SELECT id,generation FROM native.r2_ci_store_identity LIMIT 2").fetchall()
            if (len(rows) != 1 or rows[0][0] != 1 or not isinstance(rows[0][1], bytes)
                    or len(rows[0][1]) != 16 or not any(rows[0][1])):
                raise ValueError("invalid native evidence generation")
            generation = rows[0][1]
        result["native_generation"] = generation.hex() if generation else None
        result["source_revision_counts"] = [
            {"owner": row[0], "current_generation": row[1], "historical_generation": row[2]}
            for row in db.execute("SELECT owner,sum(generation IS ?),sum(generation IS NOT ?) "
                                  "FROM idx.ci_source_revision GROUP BY owner ORDER BY owner",
                                  (generation, generation))
        ]
        result["job_states"] = {str(row[0]): row[1] for row in db.execute(
            "SELECT state,count(*) FROM queue.ci_job GROUP BY state ORDER BY state")}

        # A durable, exactly anchored receipt permits replay of its acknowledgment.
        # Without it, a detached copy cannot prove the original claim owner stopped.
        marked = "0"
        if table_exists("queue", "ci_job_claim_owner"):
            check("claim_owner_record", """
                SELECT o.job FROM queue.ci_job_claim_owner o
                LEFT JOIN queue.ci_job j ON j.id=o.job
                WHERE j.id IS NULL OR typeof(o.attempt)<>'integer' OR o.attempt<=0
                   OR o.attempt>j.attempt OR typeof(o.owner)<>'blob'
                   OR length(o.owner)<>16 OR o.owner=zeroblob(16)
                ORDER BY o.job
            """)
            marked = """EXISTS(SELECT 1 FROM queue.ci_job_claim_owner o
                WHERE o.job=j.id AND o.attempt=j.attempt
                  AND typeof(o.owner)='blob' AND length(o.owner)=16 AND o.owner<>zeroblob(16))"""
        else:
            result["checks"]["claim_owner_record"] = {"status": "not_checked", "reason": "legacy schema"}
        recovery = {"claimed": 0, "receipt_replayable": 0, "requires_owner_reconciliation": 0,
                    "marked_current_attempt": 0, "unmarked_current_attempt": 0}
        for replayable, owned, count in db.execute(f"""
            SELECT EXISTS(SELECT 1 FROM idx.ci_turn_receipt r
                JOIN idx.ci_episode e ON e.id=r.episode AND e.kind='conversation_turn'
                JOIN idx.ci_ref a ON a.id=e.anchor_ref
                JOIN idx.ci_member m ON m.episode_id=e.id AND m.ref_id=e.anchor_ref AND m.role=1
                WHERE r.generation=j.generation AND r.owner=j.owner AND r.native_id=j.native_id
                  AND r.revision=j.revision AND r.digest=j.digest AND r.method=j.method
                  AND a.generation=r.generation AND a.owner=r.owner AND a.native_id=r.native_id),
                {marked}, count(*) FROM queue.ci_job j WHERE j.state=2 GROUP BY 1,2
        """):
            recovery["claimed"] += count
            recovery["receipt_replayable" if replayable else "requires_owner_reconciliation"] += count
            recovery["marked_current_attempt" if owned else "unmarked_current_attempt"] += count
        result["claim_recovery"] = recovery

        if table_exists("idx", "ci_turn_feed"):
            selected = db.execute("""
                SELECT f.scan_id,s.generation,s.through_id,s.after_id,s.done,q.queue
                FROM idx.ci_turn_feed f LEFT JOIN idx.ci_turn_scan s ON s.id=f.scan_id
                LEFT JOIN idx.ci_turn_scan_queue q ON q.scan_id=f.scan_id WHERE f.queue=?
            """, (queue_token,)).fetchone()
            if selected is None:
                result["checks"]["native_feed"] = {"status": "not_selected"}
            else:
                scan, source_generation, high, cursor, finished, scan_queue = selected
                native_high = (db.execute("SELECT coalesce(max(id),0) FROM native.r2_log_events WHERE id>0").fetchone()[0]
                               if table_exists("native", "r2_log_events") else None)
                valid = (scan_queue == queue_token and generation is not None and source_generation == generation and
                         all(type(value) is int for value in (scan, high, cursor, finished, native_high)) and
                         scan > 0 and 0 <= cursor <= high <= native_high and finished in (0,1) and
                         (not finished or cursor == high))
                result["checks"]["native_feed"] = {"status": "ok" if valid else "invalid",
                    "scan": scan, "pinned_through": high, "examined_through": cursor,
                    "done": finished, "native_through": native_high,
                    "generation_matches": generation is not None and source_generation == generation}
            if table_exists("idx", "ci_turn_scan_gap"):
                check("gap_within_examined_range", """
                    SELECT g.native_id FROM idx.ci_turn_scan_gap g
                    LEFT JOIN idx.ci_turn_scan s ON s.id=g.scan_id
                    WHERE s.id IS NULL OR g.native_id<=0 OR g.native_id>s.after_id
                    ORDER BY g.scan_id,g.native_id
                """)
                columns = {row[1] for row in db.execute("PRAGMA idx.table_info(ci_turn_scan_gap)")}
                if "repaired_job" in columns:
                    check("queue_bound_gap_repair", """
                        SELECT g.native_id FROM idx.ci_turn_scan_gap g
                        JOIN idx.ci_turn_scan_queue q ON q.scan_id=g.scan_id
                        JOIN idx.ci_turn_scan s ON s.id=g.scan_id
                        LEFT JOIN queue.ci_job j ON j.id=g.repaired_job
                        WHERE q.queue=? AND g.repaired_job IS NOT NULL
                          AND (j.id IS NULL OR j.owner<>2 OR j.native_id IS NOT g.native_id
                               OR j.generation IS NOT s.generation)
                        ORDER BY g.scan_id,g.native_id
                    """, (queue_token,))
                    result["unrepaired_gaps"] = db.execute(
                        "SELECT count(*) FROM idx.ci_turn_scan_gap WHERE repaired_job IS NULL").fetchone()[0]
                else:
                    result["checks"]["queue_bound_gap_repair"] = {"status": "not_checked", "reason": "legacy schema"}
        else:
            result["checks"]["native_feed"] = {"status": "not_checked", "reason": "legacy schema"}

        if table_exists("idx", "ci_formation_result") and table_exists("queue", "ci_formation_offer"):
            check("formation_result_offer", """
                SELECT r.offer FROM idx.ci_formation_result r
                LEFT JOIN queue.ci_formation_offer o ON o.id=r.offer
                WHERE r.queue=? AND (o.id IS NULL OR o.generation IS NOT r.generation
                    OR o.prior_id IS NOT r.prior_id OR o.turn_id IS NOT r.turn_id
                    OR (o.state=2 AND o.candidate IS NOT r.candidate))
                ORDER BY r.offer
            """, (queue_token,))
            # Earlier decision APIs predate formation-result metadata.
            # Do not fabricate their origin or fail them solely for absence.
            result["decisions_without_origin"] = db.execute("""
                SELECT count(*) FROM queue.ci_formation_offer o LEFT JOIN idx.ci_formation_result r
                    ON r.queue=? AND r.offer=o.id WHERE o.state=2 AND r.offer IS NULL
            """, (queue_token,)).fetchone()[0]
        else:
            result["checks"]["formation_result_offer"] = {"status": "not_checked", "reason": "legacy schema"}
        if any(check_result["status"] == "invalid" for check_result in result["checks"].values()):
            result.update(status="invalid", error="cognitive handoff or native feed inconsistency")
    except (OSError, ValueError, sqlite3.Error) as exc:
        result.update(status="invalid", error=str(exc))
    finally:
        db.close()
    return result


def audit_root(root: Path, *, gameboy_root: Path | None = None,
               cognitive_paths: dict[str, Path] | None = None,
               verify_handoffs: bool = False) -> dict[str, Any]:
    reports: dict[str, dict[str, Any]] = {}
    paths = _database_paths(root, gameboy_root, cognitive_paths)
    path_error = None
    try:
        _distinct_database_paths(paths)
    except OSError as exc:
        path_error = str(exc)
    for name, path in paths.items():
        if path_error or _path_has_symlink_component(path):
            reports[name] = {
                "path": str(path),
                "exists": True,
                "integrity": None,
                "tables": {},
                "legacy_phantom_food_records": [],
                "foreign_key_violations": [],
                "error": path_error or "database path traverses a symlink; refusing to follow it",
            }
        else:
            reports[name] = audit_database(path)

    required = {name: reports[name] for name in DATABASES}
    optional = {name: reports[name] for name in OPTIONAL_DATABASES}
    required_existing = [item for item in required.values() if item["exists"]]
    optional_existing = [item for item in optional.values() if item["exists"]]
    failures = [
        name for name, item in reports.items()
        if item["exists"] and (
            item["error"] is not None or item["integrity"] != ["ok"]
            or item["foreign_key_violations"]
        )
    ]
    missing = [name for name, item in required.items() if not item["exists"]]
    optional_missing = [name for name, item in optional.items() if not item["exists"]]
    relationships = audit_relationships(root, reports)
    marker = root / INITIALIZED_MARKER
    marker_present = marker.exists() or marker.is_symlink()
    marker_error = None
    if marker_present and (marker.is_symlink() or not marker.is_file()):
        marker_error = "invalid native initialized-set marker"
    elif marker_present and missing:
        marker_error = "initialized native set is missing required stores"
    cognitive = audit_cognitive_binding(paths, reports) if cognitive_paths is not None else None
    native_witness = _native_cognitive_witness(root)
    if cognitive is None and not verify_handoffs:
        # A deliberately disabled legacy launch must not depend on the
        # optional extension. Report retained state without blocking it.
        if native_witness["status"] != "absent":
            native_witness["warning"] = native_witness["error"] or "cognitive paths not supplied"
            native_witness["error"] = None
    elif native_witness["status"] != "absent" and not native_witness["error"]:
        if cognitive is None or cognitive["status"] != "bound":
            native_witness["error"] = "established native cognitive witness has no complete configured set"
        elif native_witness["identities"] != cognitive["identities"]:
            native_witness["error"] = "configured set differs from native cognitive witness"
    handoffs = (audit_cognitive_handoffs(paths, cognitive) if verify_handoffs and cognitive is not None
                and not path_error and not reports["r2_memory.db"]["error"] else None)
    relationship_failures = [
        item for item in relationships
        if item["status"] == "error" or item.get("orphan_count", 0) > 0
    ]
    legacy = [
        {"database": name, **record}
        for name, item in reports.items()
        for record in item["legacy_phantom_food_records"]
    ]
    return {
        "root": str(root.resolve()),
        "read_only": True,
        "databases": reports,
        "relationships": relationships,
        "relationship_snapshot_scope": "one read snapshot per database; stop writers for a consistent set",
        "initialized_marker": {"present": marker_present, "error": marker_error},
        "native_provision": _native_provision_state(root),
        "native_cognitive_witness": native_witness,
        "path_error": path_error,
        "cognitive": cognitive,
        "cognitive_handoffs": handoffs,
        "summary": {
            "found": len(required_existing),
            "expected": len(DATABASES),
            "missing": missing,
            "optional_found": len(optional_existing),
            "optional_expected": len(OPTIONAL_DATABASES),
            "optional_missing": optional_missing,
            "integrity_failures": failures,
            "relationship_failures": relationship_failures,
            "relationship_checks_not_run": [
                item for item in relationships if item["status"] == "not_checked"
            ],
            "legacy_phantom_food_records": legacy,
        },
    }


def audit_visual_archive(database: Path, library: Path) -> dict[str, Any]:
    """Compare an archive directory with its Visual index without opening images."""
    report: dict[str, Any] = {
        "database": str(database),
        "library": str(library),
        "unindexed_candidates": [],
        "legacy_unindexed_candidates": [],
        "missing_indexed_files": [],
        "unresolved_relative_paths": [],
        "paths_outside_library": [],
        "pending_life_log_ids": [],
        "pending_archives": [],
        "withdrawn_archives": [],
        "legacy_unlinked_ids": [],
        "error": None,
    }
    db = None
    try:
        if database.is_symlink() or not database.is_file():
            raise OSError("Visual database must be an existing regular file")
        archive = library.resolve(strict=True)
        with os.scandir(archive) as entries:
            files = {entry.name for entry in entries if entry.is_file(follow_symlinks=False)}
        db = _readonly_connection(database)
        # Keep final and pending rows in the same SQLite snapshot.
        db.execute("BEGIN")
        columns = {row[1].lower() for row in db.execute("PRAGMA table_info(r2_visual_experiences)")}
        path_columns = [name for name in ("image_path", "file_path", "path") if name in columns]
        if "id" not in columns or not path_columns:
            raise sqlite3.DatabaseError("Visual index lacks an ID or a supported image path column")

        paths = ",".join(f"NULLIF({name},'')" for name in path_columns)
        event_id = "life_log_event_id" if "life_log_event_id" in columns else "NULL"
        key = "life_log_archive_key" if "life_log_archive_key" in columns else "NULL"
        indexed = set()
        for row_id, path, linked, archive_key in db.execute(
                f"SELECT id,COALESCE({paths},NULL),{event_id},{key} FROM r2_visual_experiences ORDER BY id"):
            if linked is None:
                label = "pending_life_log_ids" if archive_key else "legacy_unlinked_ids"
                report[label].append(row_id)
            if not isinstance(path, str) or not path or "\x00" in path:
                continue
            stored = Path(path)
            if not stored.is_absolute():
                report["unresolved_relative_paths"].append({"id": row_id, "path": path})
                # Its original working directory is unknown. Avoid suggesting
                # that any same-named archive is unindexed.
                indexed.add(stored.name)
            elif stored.parent.resolve() == archive:
                indexed.add(stored.name)
                if stored.name not in files:
                    report["missing_indexed_files"].append({"id": row_id, "path": path})
            else:
                matching_file = str(archive / stored.name) if stored.name in files else None
                report["paths_outside_library"].append({
                    "record_type": "published", "id": row_id, "path": path,
                    "matching_filename": matching_file,
                })
                if matching_file is not None:
                    indexed.add(stored.name)

        pending_columns = {row[1].lower() for row in
                           db.execute("PRAGMA table_info(r2_visual_pending_archives)")}
        if {"id", "image_path"} <= pending_columns:
            withdrawn_column = "withdrawn" if "withdrawn" in pending_columns else "0"
            for row_id, path, withdrawn in db.execute(
                    f"SELECT id,image_path,{withdrawn_column} FROM r2_visual_pending_archives ORDER BY id"):
                record_type = "withdrawn" if withdrawn else "pending"
                label = "withdrawn_archives" if withdrawn else "pending_archives"
                if not isinstance(path, str) or "\x00" in path:
                    continue
                stored = Path(path)
                if stored.is_absolute() and stored.parent.resolve() == archive:
                    indexed.add(stored.name)
                    report[label].append({
                        "id": row_id, "path": path, "file_present": stored.name in files,
                    })
                elif stored.is_absolute():
                    matching_file = str(archive / stored.name) if stored.name in files else None
                    report["paths_outside_library"].append({
                        "record_type": record_type, "id": row_id, "path": path,
                        "matching_filename": matching_file,
                    })
                    if matching_file is not None:
                        indexed.add(stored.name)
                else:
                    report["unresolved_relative_paths"].append({
                        "record_type": record_type, "id": row_id, "path": path,
                    })
                    indexed.add(stored.name)

        for name in sorted(files - indexed):
            if re.fullmatch(r"visual_[0-9]+_[0-9]+_[0-9a-f]{16}\.jpg", name):
                report["unindexed_candidates"].append(name)
            elif re.fullmatch(r"visual_[0-9]+_[0-9]+\.jpg", name):
                report["legacy_unindexed_candidates"].append(name)
    except (OSError, RuntimeError, sqlite3.Error) as exc:
        report["error"] = f"{type(exc).__name__}: {exc}"
    finally:
        if db is not None:
            db.close()
    return report


def _recognized_legacy_memory(report: dict[str, Any]) -> bool:
    memory_tables = report["databases"]["r2_memory.db"]["tables"]
    return (report["native_provision"]["status"] == "legacy" and
            not report["native_provision"]["error"] and
            report["native_cognitive_witness"]["status"] == "absent" and
            (report["cognitive"] is None or report["cognitive"]["status"] == "not_initialized") and
            set(report["summary"]["missing"]) == set(DATABASES) - {"r2_memory.db"} and
            ({"name", "container", "quantity"} <= set(
                memory_tables.get("r2_reality_objects", {}).get("columns", [])) or
             ("name" in memory_tables.get("r2_fridge_items", {}).get("columns", []) and
              bool({"quantity", "qty", "amount"} & set(
                  memory_tables.get("r2_fridge_items", {}).get("columns", []))))))


def _restore_audit(root: Path, manifest: dict[str, Any], legacy_memory_only: bool,
                   allow_native_provision: bool = False) -> dict[str, Any]:
    if manifest["status"] != "verified":
        raise ValueError("snapshot manifest is not verified: " + str(manifest["error"]))
    paths = ({name: root / name for name in COGNITIVE_DATABASES}
             if manifest["cognitive_configured"] else None)
    report = audit_root(root, cognitive_paths=paths, verify_handoffs=True)
    summary = report["summary"]
    if (summary["integrity_failures"] or summary["relationship_failures"] or
            report["path_error"] or report["initialized_marker"]["error"] or
            report["native_cognitive_witness"]["error"] or
            (report["cognitive"] and report["cognitive"]["error"]) or
            (report["cognitive_handoffs"] and report["cognitive_handoffs"]["error"]) or
            _provision_policy_error(report, allow_native_provision, require_startup=True) or
            (summary["missing"] and not (legacy_memory_only and _recognized_legacy_memory(report)) and
             not _provision_allowed(report, allow_native_provision))):
        raise ValueError("snapshot logical audit failed; preserve original set for review")
    # A surviving cognitive witness also proves that this is not an
    # unmarked first-install or pre-integration legacy schema.
    schema_error = _native_owner_schema_error(report)
    if schema_error:
        raise ValueError(schema_error)
    return report


def _rename_new_directory(source: Path, destination: Path) -> None:
    """Linux atomic publication, explicitly without replacing even an empty directory."""
    libc = ctypes.CDLL(None, use_errno=True)
    renameat2 = getattr(libc, "renameat2", None)
    if renameat2 is None:
        raise OSError(errno.ENOSYS, "atomic no-replace directory publication unavailable")
    renameat2.argtypes = (ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint)
    renameat2.restype = ctypes.c_int
    at_fdcwd, rename_noreplace = -100, 1
    if renameat2(at_fdcwd, os.fsencode(source), at_fdcwd, os.fsencode(destination), rename_noreplace):
        error = ctypes.get_errno()
        raise OSError(error, os.strerror(error), str(destination))


def restore_snapshot_set(source: Path, destination: Path, *,
                         legacy_memory_only: bool = False,
                         allow_native_provision: bool = False) -> dict[str, Any]:
    """Restore an exact sealed set into a new directory, never a live installation.

    A private sibling staging directory is published as one directory rename.
    This does not reconfigure native paths, activate R2, restore external
    Visual archives, or migrate any database. No existing destination is used.
    """
    source, destination = source.absolute(), destination.absolute()
    _reject_snapshot_symlink_components(source)
    _reject_snapshot_symlink_components(destination)
    if destination.exists() or destination.is_symlink():
        raise FileExistsError(f"restore destination already exists: {destination}")
    if not destination.parent.is_dir():
        raise OSError("restore destination parent must already exist")
    if source.resolve() in destination.resolve().parents:
        raise ValueError("restore destination must be outside the source snapshot")
    stage = None
    published = False
    with _exclusive_native_directory(source) as native_fd, _exclusive_snapshot_directories(
            native_fd, source, {name: source / name for name in COGNITIVE_DATABASES}) as validate_directories:
        manifest = verify_snapshot_manifest(source)
        original = _restore_audit(source, manifest, legacy_memory_only, allow_native_provision)
        original_manifest = _snapshot_digest(source / SNAPSHOT_MANIFEST)
        names = [*manifest["present"], SNAPSHOT_MANIFEST]
        # This copies closed SQLite bytes, not SQLite transactions. The
        # only additional space is filesystem metadata and copy overhead.
        needed = sum((source / name).stat().st_size for name in names) + 1024 * 1024
        if shutil.disk_usage(destination.parent).free < needed:
            raise OSError(f"insufficient restore space: estimated {needed} bytes")
        try:
            stage = Path(tempfile.mkdtemp(prefix=".r2-restore-", dir=destination.parent))
            for name in names:
                path = stage / name
                path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
                _copy_marker(source / name, path)
                # Flush directory entries bottom-up before publication.
                parent = path.parent
                while parent != stage:
                    _sync_directory(parent)
                    parent = parent.parent
            restored_manifest = verify_snapshot_manifest(stage)
            restored = _restore_audit(stage, restored_manifest, legacy_memory_only, allow_native_provision)
            if (_snapshot_digest(stage / SNAPSHOT_MANIFEST) != original_manifest or
                    _snapshot_digest(source / SNAPSHOT_MANIFEST) != original_manifest or
                    verify_snapshot_manifest(source) != manifest or
                    restored_manifest != manifest or restored["cognitive"] != original["cognitive"] or
                    restored["native_cognitive_witness"] != original["native_cognitive_witness"] or
                    restored["native_provision"] != original["native_provision"] or
                    restored["cognitive_handoffs"] != original["cognitive_handoffs"]):
                raise ValueError("source or restored set changed during capture")
            # Integrity audits must not have changed captured bytes.
            if verify_snapshot_manifest(stage) != manifest:
                raise ValueError("restored bytes changed during logical audit")
            _sync_directory(stage)
            validate_directories()
            _rename_new_directory(stage, destination)
            published = True
            # Do not delete a published set if the final directory sync
            # fails: it is complete but publication durability is unknown.
            _sync_directory(destination.parent)
        finally:
            if stage is not None and not published:
                shutil.rmtree(stage)
    return {"status": "restored", "destination": str(destination), "manifest": manifest,
            "cognitive": restored["cognitive"], "cognitive_handoffs": restored["cognitive_handoffs"],
            "native_cognitive_witness": restored["native_cognitive_witness"],
            "native_provision": restored["native_provision"], "activated": False}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True,
                        help="R2 data directory containing SQLite database files")
    parser.add_argument("--snapshot-dir", type=Path,
                        help="optional destination for non-overwriting SQLite snapshots")
    parser.add_argument("--restore-dir", type=Path,
                        help="restore a sealed snapshot to a new detached directory")
    parser.add_argument("--gameboy-root", type=Path,
                        help="installed Game Boy directory when it is outside --root")
    parser.add_argument("--cognitive-workspace", type=Path)
    parser.add_argument("--cognitive-queue", type=Path)
    parser.add_argument("--cognitive-index", type=Path)
    parser.add_argument("--cognitive-snapshot", action="store_true",
                        help="audit the three canonical Cognitive/ files inside a detached snapshot")
    parser.add_argument("--verify-snapshot", action="store_true",
                        help="require and verify the completed manifest of a detached snapshot")
    parser.add_argument("--legacy-memory-only", action="store_true",
                        help="allow a snapshotted memory-only installation with structured legacy state")
    parser.add_argument("--allow-native-provision", action="store_true",
                        help="allow fresh or consistently witnessed native provisioning; never replace missing reserved roles")
    parser.add_argument("--visual-library", type=Path,
                        help="compare a Visual JPEG directory with its SQLite index")
    parser.add_argument("--visual-db", type=Path,
                        help="detached Visual index to use with --visual-library")
    parser.add_argument("--json", action="store_true",
                        help="emit machine-readable JSON")
    args = parser.parse_args()
    cognitive_values = (args.cognitive_workspace, args.cognitive_queue, args.cognitive_index)
    if args.restore_dir is not None:
        if (args.snapshot_dir is not None or args.gameboy_root is not None or
                args.visual_library is not None or args.visual_db is not None or
                args.cognitive_snapshot or args.verify_snapshot or any(value is not None for value in cognitive_values)):
            parser.error("--restore-dir uses only the sealed snapshot's recorded paths")
        try:
            result = restore_snapshot_set(args.root, args.restore_dir, legacy_memory_only=args.legacy_memory_only,
                                          allow_native_provision=args.allow_native_provision)
        except (OSError, ValueError, sqlite3.Error) as exc:
            result = {"status": "error", "error": str(exc), "activated": False}
        if args.json:
            print(json.dumps(result, indent=2, sort_keys=True))
        elif result["status"] == "restored":
            print(f"Detached snapshot restored: {result['destination']}. R2 was not activated.")
        else:
            print(f"RESTORE ERROR: {result['error']}")
        return 0 if result["status"] == "restored" else 2
    if args.verify_snapshot and (args.snapshot_dir is not None or args.gameboy_root is not None or
                                 any(value is not None for value in cognitive_values)):
        parser.error("--verify-snapshot requires a detached snapshot with canonical role paths")
    if args.cognitive_snapshot and any(value is not None for value in cognitive_values):
        parser.error("--cognitive-snapshot cannot be combined with explicit cognitive paths")
    if any(value is not None for value in cognitive_values) and not all(value is not None and
                                                                     value.is_absolute() for value in cognitive_values):
        parser.error("all three absolute cognitive paths are required")
    cognitive_paths = (dict(zip(COGNITIVE_DATABASES, cognitive_values)) if all(cognitive_values) else
                       {name: args.root / name for name in COGNITIVE_DATABASES}
                       if args.cognitive_snapshot else None)
    if args.visual_db is not None and args.visual_library is None:
        parser.error("--visual-db requires --visual-library")

    if args.legacy_memory_only and args.snapshot_dir is None:
        parser.error("--legacy-memory-only requires --snapshot-dir")

    audit_root_path = args.root
    snapshot_errors: list[str] = []
    snapshot_created = False
    if args.snapshot_dir is not None:
        try:
            created = create_snapshot_set(args.root, args.snapshot_dir, gameboy_root=args.gameboy_root,
                                          cognitive_paths=cognitive_paths, seal_empty=args.allow_native_provision)
            if created or (args.snapshot_dir / SNAPSHOT_MANIFEST).is_file():
                audit_root_path = args.snapshot_dir
                snapshot_created = True
        except (OSError, sqlite3.Error) as exc:
            snapshot_errors.append(f"snapshot set: {type(exc).__name__}: {exc}")
            # On any snapshot failure, audit the originals read-only instead of
            # accidentally treating an old/partial snapshot as current data.
            audit_root_path = args.root

    manifest = (verify_snapshot_manifest(audit_root_path)
                if snapshot_created or args.verify_snapshot else None)
    if (args.verify_snapshot and args.cognitive_snapshot and manifest is not None and
            manifest["cognitive_configured"] is False):
        manifest.update(status="invalid", error="manifest does not include the requested cognitive scope")
    report_cognitive_paths = ({name: audit_root_path / name for name in COGNITIVE_DATABASES}
                              if (snapshot_created and cognitive_paths is not None) or
                              (manifest and manifest["cognitive_configured"] is True) else cognitive_paths)
    report = audit_root(audit_root_path, gameboy_root=None if snapshot_created else args.gameboy_root,
                        cognitive_paths=report_cognitive_paths,
                        verify_handoffs=bool(manifest and manifest["status"] == "verified"))
    report["snapshot_manifest"] = manifest
    summary = report["summary"]
    recognized_legacy = args.legacy_memory_only and snapshot_created and _recognized_legacy_memory(report)
    summary["legacy_memory_only"] = recognized_legacy
    provision_allowed = _provision_allowed(report, args.allow_native_provision)
    provision_error = _provision_policy_error(
        report, args.allow_native_provision, require_startup=args.verify_snapshot)
    if args.allow_native_provision or args.verify_snapshot:
        provision_error = provision_error or _native_owner_schema_error(report)
    summary["native_provision_allowed"] = provision_allowed
    summary["native_provision_error"] = provision_error
    report["source_root"] = str(args.root.resolve())
    report["snapshot_errors"] = snapshot_errors
    report["snapshot_created"] = snapshot_created
    report["snapshot_dir"] = str(args.snapshot_dir.resolve()) if args.snapshot_dir else None
    if args.visual_library is not None:
        report["visual_archive"] = audit_visual_archive(
            args.visual_db or audit_root_path / "r2_memory.db", args.visual_library)
    if args.json:
        print(json.dumps(report, indent=2, sort_keys=True))
    else:
        heading = "snapshot audit" if snapshot_created else "read-only audit"
        print(f"R2 database preflight ({heading}): {report['root']}")
        if snapshot_created:
            print(f"Source: {args.root.resolve()}")
        for name, item in report["databases"].items():
            if not item["exists"]:
                label = "OPTIONAL MISSING" if name in (*OPTIONAL_DATABASES, *COGNITIVE_DATABASES) else "MISSING"
                print(f"  {label}  {name}")
                continue
            integrity = ", ".join(item["integrity"] or []) or "unavailable"
            print(f"  {'ERROR' if item['error'] or integrity != 'ok' or item['foreign_key_violations'] else 'OK'}  "
                  f"{name}: integrity={integrity}, tables={len(item['tables'])}")
            if item["error"]:
                print(f"           error: {item['error']}")
            if item["foreign_key_violations"]:
                print(f"           foreign-key violations: {len(item['foreign_key_violations'])}")
            for table, detail in item["tables"].items():
                print(f"           {table}: {detail['rows']} rows")
            for record in item["legacy_phantom_food_records"]:
                print(f"           WARNING: {record['rows']} legacy phantom-food "
                      f"row(s) in {record['table']}")
        for error in snapshot_errors:
            print(f"SNAPSHOT ERROR: {error}")
        if manifest is not None:
            print(f"Snapshot manifest: {manifest['status']}")
            if manifest["error"]:
                print(f"  MANIFEST ERROR: {manifest['error']}")
        for error in (report["path_error"], report["initialized_marker"]["error"],
                      report["native_cognitive_witness"]["error"]):
            if error:
                print(f"SET ERROR: {error}")
        witness = report["native_cognitive_witness"]
        if witness["status"] != "absent":
            print(f"Native cognitive witness: {witness['status']}")
            if witness.get("warning"):
                print(f"  WITNESS NOTE: {witness['warning']}")
        if report["cognitive"] is not None:
            cognitive = report["cognitive"]
            print(f"Cognitive set: {cognitive['status']}")
            if cognitive["error"]:
                print(f"  COGNITIVE ERROR: {cognitive['error']}")
        if report["cognitive_handoffs"] is not None:
            handoffs = report["cognitive_handoffs"]
            print(f"Cognitive handoffs: {handoffs['status']}")
            if handoffs["error"]:
                print(f"  HANDOFF ERROR: {handoffs['error']}")
        summary = report["summary"]
        print(f"Summary: {summary['found']}/{summary['expected']} required database files found; "
              f"{summary['optional_found']}/{summary['optional_expected']} optional device database files found; "
              f"{len(summary['integrity_failures'])} integrity/foreign-key failure(s); "
              f"{len(summary['relationship_failures'])} broken relationship(s); "
              f"{len(summary['legacy_phantom_food_records'])} legacy phantom-food "
              "record group(s).")
        print(f"Relationship snapshot scope: {report['relationship_snapshot_scope']}.")
        for relationship in summary["relationship_failures"]:
            print(f"  RELATIONSHIP ERROR: {relationship['name']}: "
                  f"status={relationship['status']}; "
                  f"orphan_values={relationship.get('orphan_values', [])}; "
                  f"reason={relationship.get('reason', 'broken reference')}")
        if summary["missing"]:
            print("Note: missing files are reported, not created.")
        if recognized_legacy:
            print("Structured memory-only layout verified. R2 will initialize dedicated stores on startup.")
        if provision_allowed:
            print(f"Native provisioning permitted: {report['native_provision']['status']}")
        if provision_error:
            print(f"NATIVE PROVISION ERROR: {provision_error}")
        if summary["legacy_phantom_food_records"]:
            print("Note: suspicious legacy rows are reported only; no rows are changed.")
        if snapshot_created:
            print("Snapshots are per-database; stop R2 first for cross-database consistency.")
        if "visual_archive" in report:
            visual = report["visual_archive"]
            print(f"Visual archive audit: {visual['library']}")
            if visual["error"]:
                print(f"  ERROR: {visual['error']}")
            else:
                for label, items in visual.items():
                    if isinstance(items, list) and items:
                        print(f"  {label}: {json.dumps(items)}")
                print("Unindexed files are candidates. Stop R2 before interpreting archive differences.")

    # Only an explicitly selected and snapshotted legacy layout may omit the dedicated stores.
    return 2 if (report["summary"]["integrity_failures"] or
                  report["summary"]["relationship_failures"] or
                  (summary["missing"] and not recognized_legacy and not provision_allowed) or
                  provision_error or snapshot_errors or
                  (manifest and manifest["status"] != "verified") or
                  report["path_error"] or report["initialized_marker"]["error"] or
                  report["native_cognitive_witness"]["error"] or
                  (report["cognitive"] and report["cognitive"]["error"]) or
                  (report["cognitive_handoffs"] and report["cognitive_handoffs"]["error"]) or
                  report.get("visual_archive", {}).get("error")) else 0


if __name__ == "__main__":
    sys.exit(main())
