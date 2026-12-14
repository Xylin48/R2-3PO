"""Transaction-group capture for the private four-file projection experiment."""
from dataclasses import dataclass
import hashlib
import struct

from r2_cognitive_projection_experiment import (
    EVENT, Event, bound, decode_event, head_tx, one, transaction,
)
from r2_cognitive_projection_delivery_experiment import SOURCE_CURSOR, verify_schema

from r2_cognitive_split_role_experiment import verify_role

GROUP = "r2_ci_projection_group_v1"
OPEN = "r2_ci_projection_open_group_v1"
REF_REPLACE = "r2_ci_projection_ref_replace_v1"
REPLACE_REFERENCE_SQL = "INSERT OR REPLACE INTO main.ci_ref(id,generation,owner,native_id) VALUES(?,?,?,?)"


def schema_sql():
    yield (f"CREATE TABLE main.{GROUP}(first INTEGER PRIMARY KEY CHECK(first>0),"
           "last INTEGER NOT NULL UNIQUE CHECK(last>=first),"
           "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32))")
    # The writer cannot commit an open transaction that contains an unsealed
    # group. This also catches implicit commit through executescript().
    yield (f"CREATE TABLE main.{OPEN}(id INTEGER PRIMARY KEY CHECK(id=1),"
           f"first INTEGER NOT NULL REFERENCES {GROUP}(first) DEFERRABLE INITIALLY DEFERRED)")
    yield (f"CREATE TRIGGER main.{EVENT}_group_guard BEFORE INSERT ON {EVENT} "
           f"WHEN NOT EXISTS(SELECT 1 FROM {OPEN} WHERE id=1) "
           "BEGIN SELECT RAISE(ABORT,'projection writer requires a transaction group'); END")
    yield (f"CREATE TABLE main.{REF_REPLACE}(first INTEGER PRIMARY KEY CHECK(first>0),"
           "last INTEGER NOT NULL UNIQUE CHECK(last BETWEEN first AND first+2))")
    yield (f"CREATE TRIGGER main.{REF_REPLACE}_group_guard BEFORE INSERT ON {REF_REPLACE} "
           f"WHEN NOT EXISTS(SELECT 1 FROM {OPEN} WHERE id=1 AND first<=new.first) "
           "BEGIN SELECT RAISE(ABORT,'reference replacement requires a transaction group'); END")
    for table in (GROUP, REF_REPLACE):
        for action in ("UPDATE", "DELETE"):
            yield (f"CREATE TRIGGER main.{table}_{action.lower()}_guard BEFORE {action} ON {table} "
                   "BEGIN SELECT RAISE(ABORT,'immutable projection group'); END")


def install_groups(db, binding):
    """Enroll an installed capture only at its zero-event, pre-delivery cut."""
    with transaction(db, True):
        bound(db, binding)
        if head_tx(db) or db.execute(
                "SELECT 1 FROM main.sqlite_schema WHERE name=?", (SOURCE_CURSOR,)).fetchone():
            raise ValueError("group capture requires an unused source stream")
        for sql in schema_sql():
            db.execute(sql)


def group_head_tx(db, binding):
    bound(db, binding)
    verify_schema(db, schema_sql())
    if db.execute(f"SELECT 1 FROM main.{OPEN}").fetchone():
        raise ValueError("unexpected unsealed source group")
    head = head_tx(db)
    if one(db, f"SELECT COALESCE(max(last),0) FROM main.{GROUP}") != (head,):
        raise ValueError("source group tail differs from event tail")
    return head


@dataclass(frozen=True)
class Group:
    first: int
    last: int
    digest: bytes
    events: tuple[Event, ...]
    reference_replacements: tuple[tuple[int, int], ...]


def reference_replacement_row(events):
    if not 1 <= len(events) <= 3 or any(event.entity != "ci_ref" for event in events):
        raise ValueError("invalid reference replacement membership")
    if events[-1].operation != "insert" or any(event.operation != "delete" for event in events[:-1]):
        raise ValueError("invalid reference replacement event order")
    return events[-1].after


def load_group_tx(db, binding, first, last):
    h = hashlib.sha256(b"R2-CI-projection-group-v1\0" + b"".join(binding.tokens()))
    h.update(struct.pack(">QQ", first, last))
    events = []
    rows = db.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM main.{EVENT} "
                      "WHERE sequence BETWEEN ? AND ? ORDER BY sequence", (first, last))
    for expected, row in enumerate(rows, first):
        event = decode_event(binding, row, expected, last)
        events.append(event)
        h.update(event.digest)
    if len(events) != last - first + 1:
        raise ValueError("source group event missing")
    replacements = tuple(db.execute(f"SELECT first,last FROM main.{REF_REPLACE} "
                                    "WHERE first<=? AND last>=? ORDER BY first", (last, first)))
    previous_end = first - 1
    h.update(struct.pack(">Q", len(replacements)))
    for start, end in replacements:
        if not previous_end < start <= end <= last:
            raise ValueError("reference replacement crosses its group boundary")
        reference_replacement_row(events[start-first:end-first+1])
        h.update(struct.pack(">QQ", start, end))
        previous_end = end
    return Group(first, last, h.digest(), tuple(events), replacements)


def read_group_tx(db, binding, after):
    if not db.in_transaction or type(after) is not int or after < 0:
        raise ValueError("invalid source group cursor")
    head = group_head_tx(db, binding)
    if after > head:
        raise ValueError("source group stream rewind")
    if after and not db.execute(f"SELECT 1 FROM main.{GROUP} WHERE last=?", (after,)).fetchone():
        raise ValueError("cursor lies inside a source group")
    if after == head:
        return None
    row = db.execute(f"SELECT last,digest FROM main.{GROUP} WHERE first=?", (after + 1,)).fetchone()
    if row is None:
        raise ValueError("missing source group")
    last, expected = row
    if type(last) is not int or not after < last <= head:
        raise ValueError("invalid source group end")
    group = load_group_tx(db, binding, after + 1, last)
    if group.digest != expected:
        raise ValueError("source group digest differs")
    return group


def group_at_tail_tx(db, binding, last):
    row = db.execute(f"SELECT first FROM main.{GROUP} WHERE last=?", (last,)).fetchone()
    if row is None:
        raise ValueError("source acknowledgment has no group")
    group = read_group_tx(db, binding, row[0] - 1)
    if group is None or group.last != last:
        raise ValueError("source acknowledgment group differs")
    return group


def write_group(db, binding, mutate):
    """Run one caller operation with its ordered captures and seal in one commit.

    The callback may use savepoints but must leave transaction ownership with
    this writer. A transaction with no canonical changes leaves no group.
    """
    with transaction(db, True):
        return stage_group_tx(db, binding, mutate)


def stage_group_tx(db, binding, mutate, pair=None):
    """Seal a group inside a caller-owned immediate source transaction."""
    verify_role(db, pair, "episodic")
    first = group_head_tx(db, binding) + 1
    db.execute(f"INSERT INTO main.{OPEN}(id,first) VALUES(1,?)", (first,))
    mutate(db)
    if not db.in_transaction or one(db, f"SELECT id,first FROM main.{OPEN}") != (1, first):
        raise ValueError("source writer lost transaction ownership")
    last = head_tx(db)
    group = None
    if last >= first:
        group = load_group_tx(db, binding, first, last)
        db.execute(f"INSERT INTO main.{GROUP} VALUES(?,?,?)", (first, last, group.digest))
    db.execute(f"DELETE FROM main.{OPEN} WHERE id=1")
    verify_role(db, pair, "episodic")
    if read_group_tx(db, binding, first - 1) != group:
        raise ValueError("source group seal readback failed")
    return group


def replace_reference(db, ref_id, generation, owner, native_id):
    """Retain the original SQLite statement boundary for reference REPLACE."""
    if not db.in_transaction or not db.execute(f"SELECT 1 FROM main.{OPEN} WHERE id=1").fetchone():
        raise ValueError("reference replacement requires the grouped writer")
    first = head_tx(db) + 1
    db.execute(REPLACE_REFERENCE_SQL, (ref_id, generation, owner, native_id))
    db.execute(f"INSERT INTO main.{REF_REPLACE} VALUES(?,?)", (first, head_tx(db)))
