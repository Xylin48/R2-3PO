"""Exact archived/pending native conversation continuity across V38/V39.

Both original Log.c schemas use independent AUTOINCREMENT event and
archive IDs. A pending archive may be published, and memory_saved may
advance, but original event metadata, text, identities and allocation
high-water cannot silently disappear or change.
"""
from contextlib import closing
import hashlib
import json
from pathlib import Path
import sqlite3

EVENTS = "r2_log_events"
ARCHIVES = "r2_log_conversations"
PENDING = "r2_log_pending_conversations"


def _digest(value):
    payload = json.dumps(value, ensure_ascii=True, separators=(",", ":"), allow_nan=False).encode("ascii")
    return hashlib.sha256(b"R2-native-conversation-v1\0" + payload).hexdigest()


def native_conversation_receipt(workspace):
    path = Path(workspace).absolute() / "R2/r2_memory.db"
    if not path.is_file() or any(p.is_symlink() for p in (path, *path.parents)):
        raise ValueError("native conversation receipt requires the existing regular fixture")
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True, timeout=5)) as db:
        db.execute("PRAGMA query_only=ON")
        db.execute("BEGIN")
        records = {}
        for table, archive in ((ARCHIVES, True), (PENDING, False)):
            for row in db.execute(
                    f"SELECT c.event_id,{'c.id' if archive else 'NULL'},c.user_text,c.assistant_text,"
                    "e.id,e.utc_time,e.local_time,e.monotonic_ms,e.session_id,e.category,e.event_type,"
                    "e.summary,e.details,e.source,e.related_event_id,e.memory_saved "
                    f"FROM main.{table} c LEFT JOIN main.{EVENTS} e ON e.id=c.event_id "
                    "ORDER BY c.event_id"):
                event, archive_id, user, assistant, linked, utc, local, monotonic, session, category, kind, summary, details, source, related, saved = row
                if (type(event) is not int or event <= 0 or type(linked) is not int or linked != event
                        or (archive and (type(archive_id) is not int or archive_id <= 0))
                        or any(type(x) is not str for x in (user, assistant, utc, local, summary))
                        or type(monotonic) is not int or monotonic < 0
                        or any(x is not None and type(x) is not int for x in (session, related))
                        or any(x is not None and type(x) is not str for x in (details, source))
                        or (category, kind) != ("conversation", "conversation_turn")
                        or type(saved) is not int or saved not in (0, 1)):
                    raise ValueError(f"invalid native conversation row: {table}/{event}")
                seal = _digest([event, user, assistant, utc, local, monotonic, session,
                                category, kind, summary, details, source, related])
                if event not in records:
                    records[event] = {"event_id": event, "archive_id": archive_id, "pending": not archive,
                                      "immutable_sha256": seal, "memory_saved": saved}
                else:
                    prior = records[event]
                    if archive or prior["pending"] or prior["immutable_sha256"] != seal or prior["memory_saved"] != saved:
                        raise ValueError("pending and archived native conversation evidence differs")
                    prior["pending"] = True

        # The original Life Log owner commits the searchable event and
        # pending archive together. An event with neither pending nor
        # archived payload is therefore not complete conversation evidence.
        turns = {event for (event,) in db.execute(
            f"SELECT id FROM main.{EVENTS} WHERE category='conversation' AND event_type='conversation_turn'")}
        if turns != set(records):
            raise ValueError("native conversation event lacks pending or archived evidence")

        sequences = {name: 0 for name in (EVENTS, ARCHIVES)}
        seen = set()
        for name, seq in db.execute("SELECT name,seq FROM main.sqlite_sequence WHERE name IN (?,?)", tuple(sequences)):
            if name in seen or type(seq) is not int or seq < 0:
                raise ValueError("invalid native conversation allocation sequence")
            seen.add(name)
            sequences[name] = seq
        for name, seq in sequences.items():
            maximum, = db.execute(f"SELECT COALESCE(max(id),0) FROM main.{name}").fetchone()
            if type(maximum) is not int or not 0 <= maximum <= seq:
                raise ValueError(f"native allocation sequence below existing IDs: {name}")
        archive_ids = [r["archive_id"] for r in records.values() if r["archive_id"] is not None]
        if len(set(archive_ids)) != len(archive_ids):
            raise ValueError("duplicate native archive identity")
        return {"sequences": sequences, "records": [records[event] for event in sorted(records)]}


def require_complete_archive(receipt, rows, stage):
    """Reconcile the stopped native receipt with the published row inventory.

    Do not use this on live or deliberately interrupted archive fixtures.
    A pending row with an already published identical payload is retained
    as evidence; a pending-only row cannot count as an archived turn.
    """
    records = receipt["records"]
    events = {record["event_id"] for record in records}
    if (len(events) != len(records) or events != set(rows) or
            any(record["archive_id"] is None for record in records)):
        raise ValueError(f"{stage}: stopped native archive inventory differs")


def preserve_conversation_receipt(previous, current, stage):
    """Allow only original pending -> archived and memory_saved progress."""
    if previous is None:
        return
    for name in (EVENTS, ARCHIVES):
        if current["sequences"][name] < previous["sequences"][name]:
            raise ValueError(f"{stage}: native allocation sequence regressed: {name}")
    old = {r["event_id"]: r for r in previous["records"]}
    new = {r["event_id"]: r for r in current["records"]}
    for event, record in old.items():
        now = new.get(event)
        if (now is None or now["immutable_sha256"] != record["immutable_sha256"]
                or now["memory_saved"] < record["memory_saved"]):
            raise ValueError(f"{stage}: original native conversation evidence lost or changed: {event}")
        if record["archive_id"] is not None and now["archive_id"] != record["archive_id"]:
            raise ValueError(f"{stage}: original native archive identity changed: {event}")
        if not record["pending"] and now["pending"]:
            raise ValueError(f"{stage}: archived conversation returned to pending: {event}")
    for event, record in new.items():
        prior = old.get(event)
        if prior is None and event <= previous["sequences"][EVENTS]:
            raise ValueError(f"{stage}: native conversation reused prior event allocation: {event}")
        if (record["archive_id"] is not None and (prior is None or prior["archive_id"] is None)
                and record["archive_id"] <= previous["sequences"][ARCHIVES]):
            raise ValueError(f"{stage}: native conversation reused prior archive allocation: {event}")
