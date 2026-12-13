"""Linux process and fixture SQLite resource observations, without SQLite reads.

Only the named database roles in the isolated executable workload are counted.
These are samples, not process-tree or GPU accounting, and not SQLite cache
hit statistics. No host cache is dropped; physical I/O counters are best effort.
"""
from pathlib import Path
import os
import stat


ROLE_PATHS = {
    **{f"native_{name}": f"R2/r2_{name}.db"
       for name in ("memory", "reality", "fridge", "rewards", "addictions")},
    **{f"cognitive_{name}": f"cognitive-{name}.db"
       for name in ("workspace", "queue", "index")},
    "device_gameboy": "Devices/GameBoyAdvance/gameboy.db",
    "device_gameboy_state": "Devices/GameBoyAdvance/State/console_state.db",
}
SUFFIXES = {"main": "", "wal": "-wal", "shm": "-shm", "journal": "-journal"}
COUNTERS = ("cpu_seconds", "cpu_user_seconds", "cpu_system_seconds",
            "minor_faults", "major_faults", "io_rchar", "io_wchar", "io_syscr",
            "io_syscw", "io_read_bytes", "io_write_bytes")
RSS_FIELDS = ("VmRSS", "VmHWM", "RssAnon", "RssFile", "RssShmem", "VmSwap")


def storage_snapshot(workspace: Path) -> dict:
    """Measure main/sidecar apparent and allocated bytes, no recursive scan."""
    result = {"sqlite_bytes": 0, "sqlite_allocated_bytes": 0, "sqlite_files": 0}
    for kind in SUFFIXES:
        result[f"sqlite_{kind}_bytes"] = 0
    for group in ("native", "cognitive", "device"):
        result[f"{group}_sqlite_bytes"] = 0
        result[f"{group}_sqlite_allocated_bytes"] = 0
    for role, relative in ROLE_PATHS.items():
        main = workspace / relative
        group = role.split("_", 1)[0]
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
            allocated = info.st_blocks * 512  # POSIX st_blocks units on Linux.
            result["sqlite_files"] += 1
            result["sqlite_bytes"] += info.st_size
            result["sqlite_allocated_bytes"] += allocated
            result[f"sqlite_{kind}_bytes"] += info.st_size
            result[f"{group}_sqlite_bytes"] += info.st_size
            result[f"{group}_sqlite_allocated_bytes"] += allocated
            result[f"{role}_bytes"] += info.st_size
            result[f"{role}_allocated_bytes"] += allocated
    return result


def _process_stat(path: Path) -> list[str]:
    # comm is parenthesized and may contain spaces or ')' characters.
    fields = path.read_text().rsplit(")", 1)[1].split()
    if len(fields) < 20 or fields[0] in {"Z", "X", "x"}:
        raise RuntimeError("resource sample requires a live process")
    return fields


def resources(pid: int, workspace: Path, *, proc_root=Path("/proc"), clock_ticks=None) -> dict:
    root = proc_root / str(pid)
    first = _process_stat(root / "stat")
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
    fields.update(storage_snapshot(workspace))
    last = _process_stat(root / "stat")
    if first[19] != last[19]:
        raise RuntimeError("process identity changed during resource observation")
    ticks = os.sysconf("SC_CLK_TCK") if clock_ticks is None else clock_ticks
    if ticks <= 0:
        raise ValueError("invalid clock tick frequency")
    fields.update(process_start_ticks=int(last[19]), minor_faults=int(last[7]), major_faults=int(last[9]),
                  cpu_user_seconds=int(last[11]) / ticks, cpu_system_seconds=int(last[12]) / ticks)
    fields["cpu_seconds"] = fields["cpu_user_seconds"] + fields["cpu_system_seconds"]
    if any(value < 0 for value in fields.values()):
        raise ValueError("negative resource counter")
    return fields


def resource_delta(first: dict, last: dict) -> dict:
    """Same-process interval counters, and signed file size differences.

    Counters missing from either endpoint are omitted, never replaced by zero.
    File sizes may shrink after a checkpoint; they are not monotonic counters.
    """
    if first.get("process_start_ticks") != last.get("process_start_ticks"):
        raise ValueError("resource interval crosses process identities")
    counters = {key: last[key] - first[key] for key in COUNTERS if key in first and key in last}
    if any(value < 0 for value in counters.values()):
        raise ValueError("resource counter regressed within one process")
    storage = {key: last[key] - first[key] for key in first.keys() & last.keys()
               if key.endswith("_bytes") and not key.startswith("io_")}
    return {"counter_delta": counters, "storage_delta_bytes": dict(sorted(storage.items()))}
