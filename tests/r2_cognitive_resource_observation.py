"""Linux process and fixture SQLite resource observations, without SQLite reads.

Only the named database roles in the isolated executable workload are counted.
These are samples, not process-tree or GPU accounting, and not SQLite cache
hit statistics. No host cache is dropped; physical I/O counters are best effort.
"""
from pathlib import Path
import hashlib
import json
import os
import stat


NATIVE_ROLE_PATHS = {
    f"native_{name}": f"R2/r2_{name}.db"
    for name in ("memory", "reality", "fridge", "rewards", "addictions")
}
DEVICE_ROLE_PATHS = {
    "device_gameboy": "Devices/GameBoyAdvance/gameboy.db",
    "device_gameboy_state": "Devices/GameBoyAdvance/State/console_state.db",
}
DEFAULT_COGNITIVE_PATHS = {name: f"cognitive-{name}.db" for name in ("workspace", "queue", "index")}
COGNITIVE_LAYOUTS = (
    frozenset(("combined",)),
    frozenset(("workspace", "queue", "index")),
    frozenset(("workspace", "queue", "episodic", "knowledge")),
)
ROLE_PATHS = {
    **NATIVE_ROLE_PATHS,
    **{f"cognitive_{name}": path for name, path in DEFAULT_COGNITIVE_PATHS.items()},
    **DEVICE_ROLE_PATHS,
}
SUFFIXES = {"main": "", "wal": "-wal", "shm": "-shm", "journal": "-journal"}
COUNTERS = ("cpu_seconds", "cpu_user_seconds", "cpu_system_seconds",
            "minor_faults", "major_faults", "io_rchar", "io_wchar", "io_syscr",
            "io_syscw", "io_read_bytes", "io_write_bytes")
RSS_FIELDS = ("VmRSS", "VmHWM", "RssAnon", "RssFile", "RssShmem", "VmSwap")
RESOURCE_IDENTITY_FIELDS = frozenset(("process_pid", "process_start_ticks", "storage_scope_sha256"))


def physical_role_paths(cognitive_paths=None) -> dict[str, Path]:
    """Explicit physical files, never inferred from whatever happens to exist.

    The legacy three-file defaults remain unchanged. A combined file is
    counted once, not once per logical role. A split requires all four
    physical paths. All paths are relative to the same fixture workspace.
    """
    cognitive = DEFAULT_COGNITIVE_PATHS if cognitive_paths is None else cognitive_paths
    if frozenset(cognitive) not in COGNITIVE_LAYOUTS:
        raise ValueError("unknown physical cognitive layout")
    raw = {**NATIVE_ROLE_PATHS, **{f"cognitive_{name}": cognitive[name] for name in sorted(cognitive)},
           **DEVICE_ROLE_PATHS}
    paths = {}
    allocated_names = set()
    for role, value in raw.items():
        relative = Path(value)
        if relative.is_absolute() or not relative.parts or ".." in relative.parts:
            raise ValueError(f"invalid relative physical path: {role}")
        paths[role] = relative
        for suffix in SUFFIXES.values():
            name = relative.with_name(relative.name + suffix)
            if name in allocated_names:
                raise ValueError("physical database or sidecar path is aliased")
            allocated_names.add(name)
    if any(parent in allocated_names for name in allocated_names for parent in name.parents):
        raise ValueError("physical database or sidecar path is nested under another file")
    return paths


def storage_scope(workspace: Path, paths: dict[str, Path]) -> str:
    """Bind the interval to an exact directory incarnation and role paths.

    This is measurement identity, not a database content or topology seal.
    Sidecars can appear/disappear; the selected paths must not change.
    """
    workspace = workspace.absolute()
    if any(part.is_symlink() for part in (workspace, *workspace.parents)):
        raise ValueError("symlinked workload workspace")
    info = workspace.stat()
    if not stat.S_ISDIR(info.st_mode):
        raise ValueError("workload workspace must be a directory")
    identity = [str(workspace.resolve()), info.st_dev, info.st_ino,
                sorted((role, str(path)) for role, path in paths.items())]
    return hashlib.sha256(json.dumps(identity, ensure_ascii=True, separators=(",", ":")).encode("ascii")).hexdigest()


def storage_snapshot(workspace: Path, *, cognitive_paths=None) -> dict:
    """Measure main/sidecar apparent and allocated bytes, no SQLite reads.

    Supply the same explicit physical map at every endpoint of an interval.
    Missing files contribute zero; duplicate physical files are rejected.
    """
    paths = physical_role_paths(cognitive_paths)
    scope = storage_scope(workspace, paths)
    result = {"sqlite_bytes": 0, "sqlite_allocated_bytes": 0, "sqlite_files": 0,
              "storage_scope_sha256": scope}
    for kind in SUFFIXES:
        result[f"sqlite_{kind}_bytes"] = 0
    for group in ("native", "cognitive", "device"):
        result[f"{group}_sqlite_bytes"] = 0
        result[f"{group}_sqlite_allocated_bytes"] = 0
    seen = set()
    for role, relative in paths.items():
        main = workspace / relative
        group = role.split("_", 1)[0]
        # Only descend through ordinary fixture directories. A missing
        # role is legal, but a symlinked parent must not redirect it.
        for parent in relative.parents:
            if parent.parts and (workspace / parent).is_symlink():
                raise ValueError(f"symlinked workload database parent: {relative}")
        result[f"{role}_bytes"] = 0
        result[f"{role}_allocated_bytes"] = 0
        for kind, suffix in SUFFIXES.items():
            path = main.with_name(main.name + suffix)
            try:
                info = path.lstat()
            except FileNotFoundError:
                continue  # A checkpoint may remove a sidecar mid-sample.
            if not stat.S_ISREG(info.st_mode):
                raise ValueError(f"nonregular workload database path: {relative}{suffix}")
            identity = info.st_dev, info.st_ino
            if identity in seen:
                raise ValueError(f"physical workload database file is aliased: {relative}{suffix}")
            seen.add(identity)
            allocated = info.st_blocks * 512  # POSIX st_blocks units on Linux.
            result["sqlite_files"] += 1
            result["sqlite_bytes"] += info.st_size
            result["sqlite_allocated_bytes"] += allocated
            result[f"sqlite_{kind}_bytes"] += info.st_size
            result[f"{group}_sqlite_bytes"] += info.st_size
            result[f"{group}_sqlite_allocated_bytes"] += allocated
            result[f"{role}_bytes"] += info.st_size
            result[f"{role}_allocated_bytes"] += allocated
    if storage_scope(workspace, paths) != scope:
        raise RuntimeError("workload workspace identity changed during observation")
    return result


def _process_stat(path: Path, pid: int) -> list[str]:
    # comm is parenthesized and may contain spaces or ')' characters.
    raw = path.read_text()
    prefix, separator, rest = raw.partition(" (")
    if not separator or prefix != str(pid) or ")" not in rest:
        raise RuntimeError("resource sample process PID differs")
    fields = rest.rsplit(")", 1)[1].split()
    if len(fields) < 20 or fields[0] in {"Z", "X", "x"}:
        raise RuntimeError("resource sample requires a live process")
    return fields


def resources(pid: int, workspace: Path, *, proc_root=Path("/proc"), clock_ticks=None,
              cognitive_paths=None) -> dict:
    if type(pid) is not int or pid <= 0:
        raise ValueError("positive process PID required")
    root = proc_root / str(pid)
    first = _process_stat(root / "stat", pid)
    fields = {}
    for line in (root / "status").read_text().splitlines():
        name, _, value = line.partition(":")
        if name in RSS_FIELDS:
            parts = value.split()
            if len(parts) != 2 or parts[1] != "kB":
                raise ValueError(f"unexpected /proc status unit: {name}")
            fields[name + "_KiB"] = int(parts[0])
        elif name == "Threads":
            fields["threads"] = int(value)
    if "VmRSS_KiB" not in fields or "VmHWM_KiB" not in fields:
        raise RuntimeError("process RSS unavailable")
    try:
        io_text = (root / "io").read_text()
    except (FileNotFoundError, PermissionError):
        io_text = None
    if io_text is not None:
        for line in io_text.splitlines():
            name, _, value = line.partition(":")
            key = "io_" + name
            if key in COUNTERS:
                fields[key] = int(value)
    fields["io_counters_available"] = int(all(key in fields for key in COUNTERS if key.startswith("io_")))
    fields.update(storage_snapshot(workspace, cognitive_paths=cognitive_paths))
    last = _process_stat(root / "stat", pid)
    if first[19] != last[19]:
        raise RuntimeError("process identity changed during resource observation")
    ticks = os.sysconf("SC_CLK_TCK") if clock_ticks is None else clock_ticks
    if ticks <= 0:
        raise ValueError("invalid clock tick frequency")
    fields.update(process_pid=pid, process_start_ticks=int(last[19]), minor_faults=int(last[7]), major_faults=int(last[9]),
                  cpu_user_seconds=int(last[11]) / ticks, cpu_system_seconds=int(last[12]) / ticks)
    fields["cpu_seconds"] = fields["cpu_user_seconds"] + fields["cpu_system_seconds"]
    if any(value < 0 for key, value in fields.items() if key != "storage_scope_sha256"):
        raise ValueError("negative resource counter")
    return fields


def resource_delta(first: dict, last: dict) -> dict:
    """Same-process interval counters, and signed file size differences.

    Counters missing from either endpoint are omitted, never replaced by zero.
    File sizes may shrink after a checkpoint; they are not monotonic counters.
    """
    if any(first.get(key) != last.get(key) for key in ("process_pid", "process_start_ticks")):
        raise ValueError("resource interval crosses process identities")
    if first.get("storage_scope_sha256") != last.get("storage_scope_sha256"):
        raise ValueError("resource interval crosses physical storage layouts or workspace identities")
    counters = {key: last[key] - first[key] for key in COUNTERS if key in first and key in last}
    if any(value < 0 for value in counters.values()):
        raise ValueError("resource counter regressed within one process")
    def storage_keys(sample):
        return {key for key in sample if key.endswith("_bytes") and not key.startswith("io_")}
    if "sqlite_files" in first and "sqlite_files" in last and storage_keys(first) != storage_keys(last):
        raise ValueError("resource interval crosses physical storage layouts")
    storage = {key: last[key] - first[key] for key in storage_keys(first) & storage_keys(last)}
    return {"counter_delta": counters, "storage_delta_bytes": dict(sorted(storage.items()))}
