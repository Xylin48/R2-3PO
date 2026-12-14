"""Two-role projection delivery seam for private, independently owned clones.

This is not the full four-file layout. A target projection must be seeded
from the exact source cut before delivery. The caller owns both detached
connections and excludes other target writers. Destination commit precedes
source acknowledgment. No semantic reader may use an intermediate prefix.
"""
from dataclasses import dataclass
import hashlib
import json

from r2_cognitive_projection_experiment import (
    Binding, TABLES, bound, decode_row, head_tx, one, read_next_tx,
    require_row_mode, row_expression, token, transaction,
)

KNOWLEDGE_APPLICATION_ID = 0x5232434B
SOURCE_CURSOR = "r2_ci_projection_ack_v1"
TARGET_CURSOR = "r2_ci_projection_target_v1"
GROUP_TARGET_CURSOR = "r2_ci_projection_group_target_v1"
RECEIPT = "r2_ci_projection_receipt_v1"
KEYS = {"ci_ref": ("id",), "ci_owner_probe": ("owner",),
        "ci_source_revision": ("generation", "owner", "native_id")}
FIELDS = "workspace,queue,target,journal,stream,knowledge,schema_hash,base_hash"


def digest(value):
    if type(value) is not bytes or len(value) != 32:
        raise ValueError("invalid projection digest")
    return value


@dataclass(frozen=True)
class Delivery:
    binding: Binding
    knowledge: bytes
    schema: bytes
    base: bytes

    def __post_init__(self):
        token(self.knowledge)
        if self.knowledge in self.binding.tokens():
            raise ValueError("knowledge role must have an independent identity")
        digest(self.schema)
        digest(self.base)

    def identity(self):
        return (*self.binding.tokens(), self.knowledge, self.schema, self.base)


def schema_digest(db):
    h = hashlib.sha256(b"R2-CI-projection-schema-v1\0")
    for table, columns in TABLES.items():
        rows = db.execute("SELECT sql FROM main.sqlite_schema WHERE type='table' AND name=?", (table,)).fetchall()
        if (len(rows) != 1 or type(rows[0][0]) is not str or
                tuple(row[1] for row in db.execute(f"PRAGMA main.table_info({table})")) != columns):
            raise ValueError("projection table shape mismatch")
        h.update(json.dumps([table, rows[0][0]], ensure_ascii=True).encode("ascii") + b"\n")
    return h.digest()


def base_digest(db, schema):
    h = hashlib.sha256(b"R2-CI-projection-base-v1\0" + schema)
    for table, columns in TABLES.items():
        h.update(table.encode("ascii") + b"\0")
        order = ",".join(KEYS[table])
        for raw, in db.execute(f"SELECT {row_expression('r', columns)} FROM main.{table} r ORDER BY {order}"):
            decode_row(table, raw)
            h.update(raw.encode("ascii") + b"\n")
    return h.digest()


def cursor_schema(table):
    return (f"CREATE TABLE main.{table}(id INTEGER PRIMARY KEY CHECK(id=1),"
            "workspace BLOB NOT NULL,queue BLOB NOT NULL,target BLOB NOT NULL,"
            "journal BLOB NOT NULL,stream BLOB NOT NULL,knowledge BLOB NOT NULL,"
            "schema_hash BLOB NOT NULL,base_hash BLOB NOT NULL,"
            "after_id INTEGER NOT NULL CHECK(typeof(after_id)='integer' AND after_id>=0),"
            "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32))")


def initialize_cursor(db, table, delivery):
    db.execute(cursor_schema(table))
    db.execute(f"INSERT INTO main.{table} VALUES(1,?,?,?,?,?,?,?,?,0,?)",
               (*delivery.identity(), delivery.base))


def read_cursor(db, table, delivery):
    row = one(db, f"SELECT {FIELDS},after_id,digest FROM main.{table} WHERE id=1")
    if row[:8] != delivery.identity():
        raise ValueError("projection delivery identity mismatch")
    after, last = row[8:]
    if type(after) is not int or after < 0 or (after == 0 and last != delivery.base):
        raise ValueError("invalid projection cursor")
    return after, digest(last)


def prepare_source(db, binding, knowledge):
    """Pin the seed cut before any source mutations are allowed."""
    with transaction(db, True):
        require_row_mode(db)
        bound(db, binding)
        if head_tx(db) != 0:
            raise ValueError("source seed cut already passed")
        schema = schema_digest(db)
        delivery = Delivery(binding, knowledge, schema, base_digest(db, schema))
        initialize_cursor(db, SOURCE_CURSOR, delivery)
        if read_cursor(db, SOURCE_CURSOR, delivery) != (0, delivery.base):
            raise ValueError("source seed readback failed")
    return delivery


def target_identity(db, delivery):
    if (one(db, "PRAGMA main.application_id") != (KNOWLEDGE_APPLICATION_ID,) or
            one(db, "PRAGMA main.user_version") != (1,) or
            one(db, "PRAGMA foreign_keys") != (1,) or
            one(db, "PRAGMA recursive_triggers") != (1,) or
            any(row[1] not in ("main", "temp") for row in db.execute("PRAGMA database_list")) or
            schema_digest(db) != delivery.schema):
        raise ValueError("knowledge projection connection mismatch")


def receipt_schema():
    yield (f"CREATE TABLE main.{RECEIPT}(sequence INTEGER PRIMARY KEY CHECK(sequence>0),"
           "prior BLOB NOT NULL CHECK(typeof(prior)='blob' AND length(prior)=32),"
           "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32))")
    for action in ("UPDATE", "DELETE"):
        yield (f"CREATE TRIGGER main.{RECEIPT}_{action.lower()}_guard BEFORE {action} ON {RECEIPT} "
               "BEGIN SELECT RAISE(ABORT,'immutable projection receipt'); END")


def verify_schema(db, statements):
    for sql in statements:
        kind = sql.split()[1].lower()
        name = sql.split()[2].split(".")[1].split("(")[0]
        expected = sql.replace(f"CREATE {kind.upper()} main.", f"CREATE {kind.upper()} ", 1)
        if db.execute("SELECT sql FROM main.sqlite_schema WHERE type=? AND name=?", (kind, name)).fetchall() != [(expected,)]:
            raise ValueError("projection receipt or cursor schema changed")


def prepare_target(db, delivery):
    """Accept only the independently cloned exact seed rows and schema."""
    with transaction(db, True):
        require_other_target_absent(db, GROUP_TARGET_CURSOR)
        target_identity(db, delivery)
        if base_digest(db, delivery.schema) != delivery.base:
            raise ValueError("knowledge projection seed differs")
        initialize_cursor(db, TARGET_CURSOR, delivery)
        for sql in receipt_schema():
            db.execute(sql)
        if target_cursor(db, delivery) != (0, delivery.base):
            raise ValueError("target seed readback failed")


def source_cursor(db, delivery):
    require_row_mode(db)
    bound(db, delivery.binding)
    if schema_digest(db) != delivery.schema:
        raise ValueError("canonical source schema changed")
    verify_schema(db, (cursor_schema(SOURCE_CURSOR),))
    cursor = read_cursor(db, SOURCE_CURSOR, delivery)
    if cursor[0] > head_tx(db):
        raise ValueError("source acknowledgment ahead of stream")
    if cursor[0]:
        event = read_next_tx(db, delivery.binding, cursor[0] - 1)
        if event is None or event.digest != cursor[1]:
            raise ValueError("source acknowledgment receipt differs")
    return cursor


def require_other_target_absent(db, cursor):
    if db.execute("SELECT 1 FROM main.sqlite_schema WHERE name=?", (cursor,)).fetchone():
        raise ValueError("target enrolled in another projection mode")


def target_cursor(db, delivery):
    require_other_target_absent(db, GROUP_TARGET_CURSOR)
    target_identity(db, delivery)
    verify_schema(db, (cursor_schema(TARGET_CURSOR), *receipt_schema()))
    cursor = read_cursor(db, TARGET_CURSOR, delivery)
    count, tail = one(db, f"SELECT count(*),COALESCE(max(sequence),0) FROM main.{RECEIPT}")
    if count != cursor[0] or tail != cursor[0]:
        raise ValueError("target receipt prefix differs")
    if tail:
        row = db.execute(f"SELECT digest FROM main.{RECEIPT} WHERE sequence=?", (tail,)).fetchall()
        if row != [(cursor[1],)]:
            raise ValueError("target receipt tail differs")
    return cursor


def key_of(entity, row):
    columns = TABLES[entity]
    return tuple(row[columns.index(key)] for key in KEYS[entity])


def read_row(db, entity, key):
    where = " AND ".join(f"{column}=?" for column in KEYS[entity])
    rows = db.execute(f"SELECT {row_expression('r', TABLES[entity])} FROM main.{entity} r WHERE {where}", key).fetchall()
    if len(rows) > 1:
        raise ValueError("ambiguous projection row")
    return decode_row(entity, rows[0][0]) if rows else None


def apply_row(db, event):
    entity, before, after = event.entity, event.before, event.after
    columns = TABLES[entity]
    old_key = key_of(entity, before) if before is not None else None
    new_key = key_of(entity, after) if after is not None else None
    where = " AND ".join(f"{column}=?" for column in KEYS[entity])
    if before is None:
        if read_row(db, entity, new_key) is not None:
            raise ValueError("projection insert collision")
        changed = db.execute(f"INSERT INTO main.{entity}({','.join(columns)}) VALUES({','.join('?' for _ in columns)})", after)
    else:
        if read_row(db, entity, old_key) != before:
            raise ValueError("projection before image differs")
        if after is None:
            changed = db.execute(f"DELETE FROM main.{entity} WHERE {where}", old_key)
        else:
            changed = db.execute(f"UPDATE main.{entity} SET {','.join(c+'=?' for c in columns)} WHERE {where}", (*after, *old_key))
    if changed.rowcount != 1:
        raise ValueError("projection row count differs")
    verify_after(db, event)


def verify_after(db, event):
    entity, before, after = event.entity, event.before, event.after
    old_key = key_of(entity, before) if before is not None else None
    new_key = key_of(entity, after) if after is not None else None
    if ((after is not None and read_row(db, entity, new_key) != after) or
            (old_key is not None and old_key != new_key and read_row(db, entity, old_key) is not None)):
        raise ValueError("projection after image differs")


def advance(db, table, delivery, cursor, position, value):
    changed = db.execute(f"UPDATE main.{table} SET after_id=?,digest=? WHERE id=1 AND after_id=? AND digest=?",
                         (position, value, *cursor))
    if changed.rowcount != 1 or read_cursor(db, table, delivery) != (position, value):
        raise ValueError("projection cursor advance failed")


def exact_receipt(db, cursor, event):
    row = db.execute(f"SELECT prior,digest FROM main.{RECEIPT} WHERE sequence=?", (event.sequence,)).fetchall()
    return row == [(cursor[1], event.digest)]


def source_next(db, delivery):
    with transaction(db):
        cursor = source_cursor(db, delivery)
        return cursor, read_next_tx(db, delivery.binding, cursor[0])


def project_next(source, target, delivery):
    """Commit one destination event, without acknowledging the source."""
    cursor, event = source_next(source, delivery)
    with transaction(target, True):
        current = target_cursor(target, delivery)
        if event is None:
            if current != cursor:
                raise ValueError("projection cursor mismatch at idle")
            return None
        if current == (event.sequence, event.digest) and exact_receipt(target, cursor, event):
            verify_after(target, event)
            return event  # restart after destination commit, no duplicate effect
        if current != cursor:
            raise ValueError("projection cursor mismatch before apply")
        apply_row(target, event)
        target.execute(f"INSERT INTO main.{RECEIPT} VALUES(?,?,?)", (event.sequence, cursor[1], event.digest))
        advance(target, TARGET_CURSOR, delivery, cursor, event.sequence, event.digest)
        if target_cursor(target, delivery) != (event.sequence, event.digest) or not exact_receipt(target, cursor, event):
            raise ValueError("projection receipt readback failed")
        verify_after(target, event)
    return event


def acknowledge_next(source, target, delivery):
    """Acknowledge only the exact independently committed destination receipt."""
    cursor, event = source_next(source, delivery)
    with transaction(target):
        current = target_cursor(target, delivery)
        if event is None:
            if current != cursor:
                raise ValueError("projection cursor mismatch at acknowledgment")
            return False
        if current != (event.sequence, event.digest) or not exact_receipt(target, cursor, event):
            raise ValueError("destination receipt not committed")
        verify_after(target, event)
    with transaction(source, True):
        if source_cursor(source, delivery) != cursor or read_next_tx(source, delivery.binding, cursor[0]) != event:
            raise ValueError("source event changed before acknowledgment")
        advance(source, SOURCE_CURSOR, delivery, cursor, event.sequence, event.digest)
        if source_cursor(source, delivery) != (event.sequence, event.digest):
            raise ValueError("source acknowledgment readback failed")
    return True


def deliver_one(source, target, delivery):
    event = project_next(source, target, delivery)
    if event is None:
        return False
    if not acknowledge_next(source, target, delivery):
        raise ValueError("projection acknowledgment lost")
    return True


def caught_up(source, target, delivery):
    """Compare complete canonical rows at a bracketed, acknowledged cut.

    This is a detached acceptance observation, not a global atomic read
    or authorization for a live knowledge consumer.
    """
    with transaction(source):
        before = source_cursor(source, delivery)
        if head_tx(source) != before[0]:
            return False
        source_hash = base_digest(source, delivery.schema)
    with transaction(target):
        if target_cursor(target, delivery) != before or base_digest(target, delivery.schema) != source_hash:
            return False
    with transaction(source):
        return (source_cursor(source, delivery) == before and head_tx(source) == before[0] and
                base_digest(source, delivery.schema) == source_hash)
