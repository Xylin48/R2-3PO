"""Measured Linux page residency for stopped, private workload files.

No global cache drop, privileged operation, production path or fabricated
cache state. Only the explicitly named database payload files are touched.
The result says what was observed immediately before launch; it does not
claim kernel, executable, SQLite connection or real-model cache control.
"""
import ctypes
import json
import mmap
import os
from pathlib import Path
import stat
import sys

from r2_cognitive_resource_observation import physical_role_paths, storage_scope

STATES = ("cold", "warm")
PAYLOAD_SUFFIXES = ("", "-wal", "-journal")


def database_payloads(workspace, cognitive_paths):
    paths = physical_role_paths(cognitive_paths)
    root = Path(workspace).absolute()
    scope = storage_scope(root, paths)
    result = []
    for relative in paths.values():
        main = root / relative
        for suffix in PAYLOAD_SUFFIXES:
            path = main.with_name(main.name + suffix)
            if any(parent.is_symlink() for parent in (path, *path.parents)):
                raise ValueError("aliased private cache file")
            try:
                path.lstat()
            except FileNotFoundError:
                continue
            result.append(path)
    return root, scope, result


def resident_pages(fd, size):
    if size == 0:
        return 0, 0
    if sys.platform != "linux":
        raise OSError("Linux mincore residency is unavailable")
    page = mmap.PAGESIZE
    total = (size + page - 1) // page
    libc = ctypes.CDLL(None, use_errno=True)
    mincore = libc.mincore
    mincore.argtypes = (ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_ubyte))
    mincore.restype = ctypes.c_int
    # Copy-on-write mapping is never written or faulted in by reading it.
    # from_buffer obtains the address, not the mapped file contents.
    with mmap.mmap(fd, size, access=mmap.ACCESS_COPY) as mapping:
        address = ctypes.c_char.from_buffer(mapping)
        vector = (ctypes.c_ubyte * total)()
        try:
            if mincore(ctypes.addressof(address), size, vector):
                error = ctypes.get_errno()
                raise OSError(error, os.strerror(error))
            return total, sum(bool(value & 1) for value in vector)
        finally:
            del address


def condition_payloads(root, paths, state, *, scope=None):
    """Condition only independently owned fixture payloads, then sample all."""
    if state not in STATES:
        raise ValueError("unknown requested cache state")
    root = Path(root).absolute()
    if not root.is_dir() or any(p.is_symlink() for p in (root, *root.parents)):
        raise ValueError("private regular cache directory required")
    handles, seen, observations = [], set(), []
    error = None
    try:
        for path in paths:
            path = Path(path).absolute()
            if (not path.is_relative_to(root) or path == root or ".." in path.parts or
                    any(p.is_symlink() for p in (path, *path.parents))):
                raise ValueError("cache payload outside private fixture")
            fd = os.open(path, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW)
            try:
                info = os.fstat(fd)
                identity = (info.st_dev, info.st_ino)
                if (not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or
                        info.st_uid != os.getuid() or identity in seen):
                    raise ValueError("cache payload must be independently owned regular file")
                seen.add(identity)
                handles.append((path, fd, info))
            except BaseException:
                os.close(fd)
                raise
        if not handles or not any(info.st_size for _, _, info in handles):
            raise ValueError("nonempty private database payload inventory required")
        try:
            for path, fd, info in handles:
                if state == "cold":
                    # Flush this fixture's dirty pages before a per-file
                    # advisory eviction. No host-wide sync/drop_caches.
                    os.fsync(fd)
                    os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED)
                else:
                    os.lseek(fd, 0, os.SEEK_SET)
                    while os.read(fd, 1024 * 1024):
                        pass
            for path, fd, info in handles:
                total, resident = resident_pages(fd, info.st_size)
                current = path.lstat()
                if ((current.st_dev, current.st_ino, current.st_size) !=
                        (info.st_dev, info.st_ino, info.st_size)):
                    raise ValueError("private cache payload changed during observation")
                observations.append({"path": str(path.relative_to(root)), "bytes": info.st_size,
                                     "device": info.st_dev, "inode": info.st_ino,
                                     "pages": total, "resident_pages": resident})
        except (OSError, AttributeError) as failure:
            # A filesystem may decline advisory eviction or mincore.
            # Retain the limitation; never replace missing counts with zero.
            error = {"type": type(failure).__name__, "message": str(failure)}
        total = sum(row["pages"] for row in observations)
        resident = sum(row["resident_pages"] for row in observations)
        complete = error is None and len(observations) == len(handles) and total > 0
        established = complete and resident == (total if state == "warm" else 0)
        return {"requested": state, "established": established,
                "inventory_complete": complete, "storage_scope_sha256": scope,
                "files": observations, "pages": total if complete else None,
                "resident_pages": resident if complete else None, "error": error,
                "page_size": mmap.PAGESIZE, "scope": "stopped private database main/WAL/rollback-journal file pages; excludes SHM, executable, OS-global and model caches"}
    finally:
        for _, fd, _ in handles:
            os.close(fd)


def condition_workload(workspace, cognitive_paths, state):
    root, scope, paths = database_payloads(workspace, cognitive_paths)
    result = condition_payloads(root, paths, state, scope=scope)
    after_root, after_scope, after_paths = database_payloads(workspace, cognitive_paths)
    if root != after_root or scope != after_scope or paths != after_paths:
        raise ValueError("private cache file inventory changed")
    return result


def established_cache(receipt, state):
    if type(receipt) is not dict or receipt.get("requested") != state or state not in STATES:
        return False
    if (receipt.get("established") is not True or receipt.get("inventory_complete") is not True
            or receipt.get("error") is not None or type(receipt.get("pages")) is not int
            or receipt["pages"] <= 0 or type(receipt.get("resident_pages")) is not int):
        return False
    files = receipt.get("files")
    if type(files) is not list or not files or any(type(row) is not dict or
            type(row.get("pages")) is not int or type(row.get("resident_pages")) is not int or
            not 0 <= row["resident_pages"] <= row["pages"] for row in files):
        return False
    page_size = receipt.get("page_size")
    if type(page_size) is not int or page_size <= 0:
        return False
    if any(type(row.get("path")) is not str or not row["path"] or Path(row["path"]).is_absolute() or
           ".." in Path(row["path"]).parts or type(row.get("bytes")) is not int or row["bytes"] < 0 or
           type(row.get("device")) is not int or type(row.get("inode")) is not int or
           row["pages"] != (row["bytes"]+page_size-1)//page_size for row in files):
        return False
    if (len({row["path"] for row in files}) != len(files) or
            len({(row["device"],row["inode"]) for row in files}) != len(files)):
        return False
    pages, resident = sum(row["pages"] for row in files), sum(row["resident_pages"] for row in files)
    return (receipt["pages"] == pages and receipt["resident_pages"] == resident and
            resident == (pages if state == "warm" else 0))


def cache_matches_storage(receipt, state, storage):
    """Bind complete residency to the same stopped database payload inventory."""
    if (not established_cache(receipt, state) or type(storage) is not dict or
            not storage.get("storage_scope_sha256") or
            receipt.get("storage_scope_sha256") != storage["storage_scope_sha256"]):
        return False
    sizes = {"main": 0, "wal": 0, "journal": 0}
    for row in receipt["files"]:
        kind = "wal" if row["path"].endswith("-wal") else (
            "journal" if row["path"].endswith("-journal") else "main")
        sizes[kind] += row["bytes"]
    return all(type(storage.get(f"sqlite_{kind}_bytes")) is int and
               storage[f"sqlite_{kind}_bytes"] == size for kind, size in sizes.items())


def verify_retained_cache(root, trial):
    """Check the original prelaunch observations after the archived child exits."""
    if trial.get("cache_state") is None:
        return
    phases = [("initial", trial["cache_start"])]
    if trial.get("restart") is not None:
        phases.append(("restart", trial["restart"]["cache_start"]))
    for phase, expected in phases:
        path = Path(root).absolute() / (phase + "-cache.json")
        if not path.is_file() or any(part.is_symlink() for part in (path, *path.parents)):
            raise ValueError(f"missing or aliased {phase} database cache observation")
        observed = json.loads(path.read_text(encoding="utf-8"))
        if json.dumps(observed, sort_keys=True, allow_nan=False) != json.dumps(
                expected, sort_keys=True, allow_nan=False):
            raise ValueError(f"retained {phase} database cache observation differs")
