"""Detached four-file source projection seam, not a runtime or migration tool.

Only use a private prepared index clone. The actual reference, revision and
owner rows remain authoritative. The append stream captures complete typed
before/after images rather than treating the existing notification journal
as an exact replication log. No native I/O, knowledge writer, or deployment.
"""
from contextlib import contextmanager
from dataclasses import dataclass
import hashlib
import json

TABLES = {
    "ci_ref": ("id", "generation", "owner", "native_id"),
    "ci_owner_probe": ("owner", "observation", "status", "generation"),
    "ci_source_revision": ("generation", "owner", "native_id", "observation",
                           "revision", "status", "known", "format", "digest"),
}
META = "r2_ci_projection_source_v1"
EVENT = "r2_ci_projection_event_v1"
INDEX_APPLICATION_ID = 1379021641


def token(value):
    if type(value) is not bytes or len(value) != 16 or not any(value):
        raise ValueError("invalid generation token")
    return value


def one(db, query):
    rows = db.execute(query).fetchall()
    if len(rows) != 1:
        raise ValueError("expected singleton")
    return rows[0]


@dataclass(frozen=True)
class Binding:
    workspace: bytes
    queue: bytes
    target: bytes
    journal: bytes
    stream: bytes

    def __post_init__(self):
        for value in self.tokens():
            token(value)
        if self.stream in self.tokens()[:4]:
            raise ValueError("projection stream must have an independent identity")

    def tokens(self):
        return (self.workspace, self.queue, self.target, self.journal, self.stream)


def source_identity(db, binding):
    if (one(db, "PRAGMA main.application_id") != (INDEX_APPLICATION_ID,) or
            one(db, "PRAGMA main.user_version") != (1,) or
            one(db, "PRAGMA foreign_keys") != (1,) or
            one(db, "PRAGMA recursive_triggers") != (1,) or
            any(row[1] not in ("main", "temp") for row in db.execute("PRAGMA database_list"))):
        raise ValueError("unexpected source connection contract")
    actual = one(db, "SELECT workspace,queue,target,journal FROM main.ci_runtime_set_v1")
    if (actual != binding.tokens()[:4] or
            one(db, "SELECT token FROM main.ci_consolidation_meta WHERE id=1") != (binding.target,) or
            one(db, "SELECT token FROM main.ci_change_meta WHERE id=1") != (binding.journal,)):
        raise ValueError("source lineage mismatch")
    for table, columns in TABLES.items():
        if tuple(row[1] for row in db.execute(f"PRAGMA main.table_info({table})")) != columns:
            raise ValueError(f"unexpected canonical row shape: {table}")


@contextmanager
def transaction(db, write=False):
    if db.in_transaction:
        raise ValueError("caller already owns a transaction")
    db.execute("BEGIN IMMEDIATE" if write else "BEGIN")
    try:
        yield
        db.commit()
    except BaseException:
        db.rollback()
        raise


def row_expression(alias, columns):
    cells = []
    for column in columns:
        value = f"{alias}.{column}"
        cells.append(f"json_array(typeof({value}),CASE WHEN typeof({value})='blob' "
                     f"THEN hex({value}) ELSE {value} END)")
    return "json_array(" + ",".join(cells) + ")"


def trigger_sql():
    for table, columns in TABLES.items():
        for action in ("insert", "update", "delete"):
            old = "NULL" if action == "insert" else row_expression("OLD", columns)
            new = "NULL" if action == "delete" else row_expression("NEW", columns)
            yield f"CREATE TRIGGER main.r2_ci_projection_{table}_{action}_v1 AFTER {action.upper()} ON {table} " \
                  f"BEGIN INSERT INTO {EVENT}(entity,operation,before_row,after_row) " \
                  f"VALUES('{table}','{action}',{old},{new}); END"


def schema_sql():
    yield (f"CREATE TABLE main.{META}(id INTEGER PRIMARY KEY CHECK(id=1),"
           "workspace BLOB NOT NULL,queue BLOB NOT NULL,target BLOB NOT NULL,"
           "journal BLOB NOT NULL,stream BLOB NOT NULL)")
    yield (f"CREATE TABLE main.{EVENT}(sequence INTEGER PRIMARY KEY AUTOINCREMENT,"
           "entity TEXT NOT NULL,operation TEXT NOT NULL,"
           "before_row TEXT,after_row TEXT,"
           "CHECK(entity IN('ci_ref','ci_owner_probe','ci_source_revision')),"
           "CHECK((operation='insert' AND before_row IS NULL AND after_row IS NOT NULL) OR "
           "(operation='update' AND before_row IS NOT NULL AND after_row IS NOT NULL) OR "
           "(operation='delete' AND before_row IS NOT NULL AND after_row IS NULL)))")
    yield from trigger_sql()
    for table in (META, EVENT):
        for action in ("UPDATE", "DELETE"):
            yield (f"CREATE TRIGGER main.{table}_{action.lower()}_guard BEFORE {action} ON {table} "
                   "BEGIN SELECT RAISE(ABORT,'immutable projection stream'); END")


def install_capture(db, binding):
    """Install once, on the private source clone, before any split writers."""
    with transaction(db, True):
        source_identity(db, binding)
        for sql in schema_sql():
            db.execute(sql)
        db.execute(f"INSERT INTO main.{META} VALUES(1,?,?,?,?,?)", binding.tokens())
        bound(db, binding)


def bound(db, binding):
    source_identity(db, binding)
    if one(db, f"SELECT workspace,queue,target,journal,stream FROM main.{META} WHERE id=1") != binding.tokens():
        raise ValueError("projection stream mismatch")
    # Compare actual capture and guard definitions, not just their names.
    for sql in schema_sql():
        kind = sql.split()[1].lower()
        name = sql.split()[2].split(".")[1].split("(")[0]
        expected = sql.replace(f"CREATE {kind.upper()} main.", f"CREATE {kind.upper()} ", 1)
        rows = db.execute("SELECT sql FROM main.sqlite_schema WHERE type=? AND name=?", (kind, name)).fetchall()
        if rows != [(expected,)]:
            raise ValueError("capture program mismatch")


def decode_row(entity, raw):
    if raw is None:
        return None
    if type(raw) is not str:
        raise ValueError("invalid row image")
    cells = json.loads(raw)
    if type(cells) is not list or len(cells) != len(TABLES[entity]):
        raise ValueError("invalid row image width")
    row = []
    for cell in cells:
        if type(cell) is not list or len(cell) != 2:
            raise ValueError("invalid typed cell")
        kind, value = cell
        if kind == "integer" and type(value) is int and -(1 << 63) <= value < (1 << 63):
            row.append(value)
        elif kind == "blob" and type(value) is str:
            data = bytes.fromhex(value)
            if data.hex().upper() != value:
                raise ValueError("noncanonical blob")
            row.append(data)
        elif kind == "null" and value is None:
            row.append(None)
        else:
            raise ValueError("unsupported canonical row type")
    result = tuple(row)
    def integer(value, minimum, maximum=(1 << 63)-1):
        return type(value) is int and minimum <= value <= maximum
    if entity == "ci_ref":
        ref, generation, owner, native = result
        valid = integer(ref, 1) and token(generation) and integer(owner, 1, 6) and integer(native, 1)
    elif entity == "ci_owner_probe":
        owner, observation, status, generation = result
        valid = integer(owner, 1, 7) and integer(observation, 1) and status in (1, 3, 5, 6) and type(status) is int
        valid = valid and (token(generation) if generation is not None else status != 1)
    else:
        generation, owner, native, observation, revision, status, known, fmt, digest = result
        valid = token(generation) and integer(owner, 1, 7) and integer(native, 1) and integer(observation, 1)
        valid = valid and integer(revision, 0, observation) and integer(status, 1, 6) and integer(known, 0, 2)
        valid = valid and type(fmt) is int and fmt == 1 and ((known == 0) == (revision == 0))
        valid = valid and (status != 1 or known == 1) and (status != 2 or known == 2)
        valid = valid and (type(digest) is bytes and len(digest) == 32 if known == 1 else digest is None)
    if not valid:
        raise ValueError("invalid canonical row values")
    return result


@dataclass(frozen=True)
class Event:
    sequence: int
    entity: str
    operation: str
    before: tuple | None
    after: tuple | None
    digest: bytes


def head_tx(db):
    """Validate the retained stream tail inside the owned source snapshot."""
    if not db.in_transaction:
        raise ValueError("source snapshot required")
    head, = one(db, f"SELECT COALESCE(max(sequence),0) FROM main.{EVENT}")
    high = db.execute("SELECT seq FROM main.sqlite_sequence WHERE name=?", (EVENT,)).fetchall()
    if (type(head) is not int or head < 0 or
            (high != [(head,)] if head else high not in ([], [(0,)]))):
        raise ValueError("source stream rewind or missing tail")
    return head


def read_next_tx(db, binding, after):
    if not db.in_transaction or type(after) is not int or after < 0:
        raise ValueError("invalid source snapshot or stream cursor")
    bound(db, binding)
    head = head_tx(db)
    if head < after:
        raise ValueError("source stream rewind")
    row = db.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM main.{EVENT} "
                     "WHERE sequence>? ORDER BY sequence LIMIT 1", (after,)).fetchone()
    if row is None:
        if head != after:
            raise ValueError("missing stream suffix")
        return None
    return decode_event(binding, row, after + 1, head)


def decode_event(binding, row, expected, head):
    sequence, entity, operation, old, new = row
    if (type(sequence) is not int or sequence != expected or sequence > head or entity not in TABLES or
            (operation, old is None, new is None) not in
            (("insert", True, False), ("update", False, False), ("delete", False, True))):
        raise ValueError("invalid projection event identity")
    before, current = decode_row(entity, old), decode_row(entity, new)
    payload = json.dumps(row, separators=(",", ":"), ensure_ascii=True).encode("ascii")
    digest = hashlib.sha256(b"R2-CI-projection-event-v1\0" + b"".join(binding.tokens()) + payload).digest()
    return Event(sequence, entity, operation, before, current, digest)


def require_row_mode(db):
    if db.execute("SELECT 1 FROM main.sqlite_schema WHERE name=?",
                  (f"{EVENT}_group_guard",)).fetchone():
        raise ValueError("grouped projection requires group delivery")


def read_next(db, binding, after):
    """Read one immutable source event; do not advance either role."""
    with transaction(db):
        require_row_mode(db)
        return read_next_tx(db, binding, after)
