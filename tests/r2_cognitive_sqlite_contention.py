"""Actual selected SQLite API returns and observed VFS retry sleep.

Counters are grouped by the private physical role basename, per process.
No statement or database payload is retained. A successful call can
sleep before returning; SQLITE_BUSY/LOCKED outcomes are not wait counts.
Historical/uninstrumented execution remains unavailable, not zero.
"""
import re

ROLES = ("native-memory", "native-reality", "native-fridge", "native-rewards", "native-addictions",
         "derived-workspace", "derived-queue", "derived-index", "derived-single", "derived-episodic",
         "derived-knowledge", "device-gameboy", "device-gameboy-state", "other")
COUNTERS = ("calls", "busy", "locked", "sleeps", "sleep_us", "sleep_ns", "invalid")


def fields(line, expected):
    pairs = [word.split("=", 1) for word in line.split()]
    if any(len(pair) != 2 for pair in pairs):
        raise ValueError("invalid SQLite contention fields")
    result = dict(pairs)
    if len(result) != len(pairs) or set(result) != set(expected):
        raise ValueError("invalid SQLite contention fields")
    return result


def counter(value):
    if not re.fullmatch(r"0|[1-9][0-9]*", value) or int(value) > 2**64-1:
        raise ValueError("invalid SQLite contention counter")
    return int(value)


def summarize_sqlite_contention(log, enabled):
    headers = re.findall(r"^\[R2 SQLite Contention\] ([^\r\n]+)$", log, re.MULTILINE)
    lines = re.findall(r"^\[R2 SQLite Contention Role\] ([^\r\n]+)$", log, re.MULTILINE)
    if not enabled:
        if headers or lines:
            raise ValueError("unexpected SQLite contention observation")
        return None
    if len(headers) != 1:
        raise ValueError("SQLite contention observer missing or duplicated")
    header = {k: counter(v) for k, v in fields(headers[0], ("available", "explicit_vfs")).items()}
    if header["available"] not in (0, 1):
        raise ValueError("invalid SQLite contention availability")
    roles = {}
    for line in lines:
        row = fields(line, ("role", *COUNTERS))
        role = row.pop("role")
        values = {key: counter(value) for key, value in row.items()}
        if (role not in ROLES or role in roles or not values["calls"] or
                values["busy"] + values["locked"] > values["calls"] or
                (not values["sleeps"] and any(values[key] for key in ("sleep_us", "sleep_ns", "invalid"))) or
                (not header["available"] and values["sleeps"])):
            raise ValueError("invalid SQLite contention role")
        roles[role] = values
    if "native-memory" not in roles:
        raise ValueError("native-memory SQLite contention calls missing")
    sleep_available = bool(header["available"] and not header["explicit_vfs"] and
                           all(not row["invalid"] for row in roles.values()))
    retry_sleep = ({role: {key: row[key] for key in ("sleeps", "sleep_us", "sleep_ns")}
                    for role, row in roles.items()} if sleep_available else None)
    return {"roles": roles, "retry_sleep": retry_sleep, "vfs_available": bool(header["available"]),
            "explicit_vfs_opens": header["explicit_vfs"], "retry_sleep_available": sleep_available,
            "scope": "outer selected SQLite prepare/step/exec/WAL checkpoint returns; actual default VFS xSleep during calls; not all kernel or mutex lock waits"}
