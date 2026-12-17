"""Actual write-transaction windows for the detached V40 native fixture.

An offered write can wait on SQLite's lock throughout a foreground reply.
Only time between successful BEGIN IMMEDIATE and COMMIT counts as an
acquired writer interval. These are observed client-side boundaries, not
SQLite internal lock timings or proof that inference itself overlapped.
"""
from contextlib import closing
from dataclasses import dataclass
import math
import sqlite3
import time


@dataclass(frozen=True)
class NativeWrite:
    ids: frozenset[int]
    offered: float
    acquired: float
    committed: float


def append_native(workspace, cohort, first, count, *, overrides=None):
    if (type(first) is not int or first < 0 or type(count) is not int or count <= 0
            or cohort not in ("historical", "appended", "detached-pending")):
        raise ValueError("invalid detached native cohort append")
    overrides = dict(overrides or {})
    if any(type(i) is not int or not first <= i < first + count or
           type(pair) is not tuple or len(pair) != 2 or
           any(type(item) is not str or not item for item in pair)
           for i, pair in overrides.items()):
        raise ValueError("invalid native fixture override")
    path = workspace / "R2" / "r2_memory.db"
    offered = time.monotonic()
    ids = set()
    # Never create a missing native owner while preparing a workload.
    with closing(sqlite3.connect(path.absolute().as_uri() + "?mode=rw",
                                 uri=True, timeout=10)) as db, db:
        db.execute("BEGIN IMMEDIATE")
        acquired = time.monotonic()
        for i in range(first, first + count):
            user = f"Mixed workload {cohort} observation {i:08d}."
            reply = "Recorded observation."
            user, reply = overrides.get(i, (user, reply))
            details = f"USER SAID:\n{user}\nR2 REPLIED:\n{reply}"
            event = db.execute(
                "INSERT INTO r2_log_events(utc_time,local_time,monotonic_ms,category,event_type,summary,details,source) "
                "VALUES('2026-12-10 00:00:00','2026-12-10 00:00:00',1,'conversation','conversation_turn',"
                "'mixed workload fixture',?,'r2_talk');", (details,)
            ).lastrowid
            db.execute("INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) VALUES(?,?,?)",
                       (event, user, reply))
            ids.add(event)
        if len(ids) != count:
            raise ValueError("native append allocation differs")
        db.commit()
        committed = time.monotonic()
    return NativeWrite(frozenset(ids), offered, acquired, committed)


def summarize_writes(writes, foreground, origin):
    """Retain separately the offered and actual acquired write windows."""
    foreground = tuple(foreground)
    if (not math.isfinite(origin) or any(not (math.isfinite(sent) and math.isfinite(reply)
                                            and origin <= sent <= reply)
                                         for sent, reply in foreground)):
        raise ValueError("invalid foreground observation window")

    def overlaps(start, finish):
        return start < finish and any(sent < reply and start < reply and finish > sent
                                      for sent, reply in foreground)

    rows = set()
    windows = []
    for write in writes:
        if (not all(math.isfinite(t) for t in (write.offered, write.acquired, write.committed))
                or not origin <= write.offered <= write.acquired <= write.committed
                or not write.ids or any(type(i) is not int or i <= 0 for i in write.ids)
                or rows.intersection(write.ids)):
            raise ValueError("invalid or overlapping native write receipt")
        rows.update(write.ids)
        windows.append({
            "rows": len(write.ids), "event_ids": sorted(write.ids),
            "offered_ms": (write.offered - origin) * 1000,
            "acquired_ms": (write.acquired - origin) * 1000,
            "committed_ms": (write.committed - origin) * 1000,
            "offer_to_acquire_ms": (write.acquired - write.offered) * 1000,
            "acquired_to_commit_ms": (write.committed - write.acquired) * 1000,
            "offer_overlapped_foreground": overlaps(write.offered, write.committed),
            "transaction_overlapped_foreground": overlaps(write.acquired, write.committed),
        })
    return {
        "transactions": len(windows), "rows": len(rows),
        "offers_overlapping_foreground": sum(w["offer_overlapped_foreground"] for w in windows),
        "transactions_overlapping_foreground": sum(w["transaction_overlapped_foreground"] for w in windows),
        "windows": windows,
        "scope": "client-observed BEGIN IMMEDIATE/COMMIT and foreground send/reply windows",
    }
