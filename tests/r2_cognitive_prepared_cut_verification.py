"""Independent cross-language hash/readback helpers for prepared cut fixtures.

Synthetic C fixtures may deliberately use fixed tokens. Full enrolled
clones must pass their external delivery identity, never those constants.
"""
import hashlib
import json
import struct

E = "r2_ci_projection_event_v1"
G = "r2_ci_projection_group_v1"
O = "r2_ci_projection_open_group_v1"
R = "r2_ci_projection_ref_replace_v1"
RECEIPT = "r2_ci_projection_group_receipt_v1"
CURSORS = ("r2_ci_projection_group_ack_v1", "r2_ci_projection_group_target_v1")
TABLES = {
    "ci_ref": ("id", "generation", "owner", "native_id"),
    "ci_owner_probe": ("owner", "observation", "status", "generation"),
    "ci_source_revision": ("generation", "owner", "native_id", "observation", "revision", "status", "known", "format", "digest"),
}
KEYS = ("id", "owner", "generation,owner,native_id")


def image(*cells):
    return json.dumps(cells, separators=(",", ":"))


def group_digest(rows, spans, tokens):
    tokens = tuple(tokens)
    if len(tokens) != 5 or any(type(token) is not bytes or len(token) != 16 or not any(token) for token in tokens):
        raise ValueError("five explicit projection binding tokens required")
    h = hashlib.sha256(b"R2-CI-projection-group-v1\0" + b"".join(tokens))
    h.update(struct.pack(">QQ", rows[0][0], rows[-1][0]))
    for row in rows:
        h.update(hashlib.sha256(b"R2-CI-projection-event-v1\0" + b"".join(tokens) +
                                json.dumps(row, separators=(",", ":"), ensure_ascii=True).encode("ascii")).digest())
    h.update(struct.pack(">Q", len(spans)))
    for span in spans:
        h.update(struct.pack(">QQ", *span))
    return h.digest()


def schema_hash(db):
    h = hashlib.sha256(b"R2-CI-projection-schema-v1\0")
    for name in TABLES:
        sql, = db.execute("SELECT sql FROM sqlite_schema WHERE name=?", (name,)).fetchone()
        h.update(json.dumps([name, sql], ensure_ascii=True).encode("ascii") + b"\n")
    return h.digest()


def rows_hash(db, schema):
    h = hashlib.sha256(b"R2-CI-projection-base-v1\0" + schema)
    for (name, cols), order in zip(TABLES.items(), KEYS):
        h.update(name.encode("ascii") + b"\0")
        for row in db.execute(f"SELECT {','.join(cols)} FROM {name} ORDER BY {order}"):
            cells = [("null", None) if v is None else ("blob", v.hex().upper()) if type(v) is bytes else ("integer", v) for v in row]
            h.update(image(*cells).encode("ascii") + b"\n")
    return h.digest()


def valid_row(entity, row):
    """Independent value contract for canonical SQLite projection rows."""
    def integer(value, minimum, maximum=(1 << 63) - 1):
        return type(value) is int and minimum <= value <= maximum

    def blob(value, width, token=False):
        return type(value) is bytes and len(value) == width and (not token or any(value))

    if len(row) != len(TABLES[entity]):
        return False
    if entity == "ci_ref":
        ref, generation, owner, native = row
        return integer(ref, 1) and blob(generation, 16, True) and integer(owner, 1, 6) and integer(native, 1)
    if entity == "ci_owner_probe":
        owner, observation, status, generation = row
        return (integer(owner, 1, 7) and integer(observation, 1) and
                integer(status, 1, 6) and status in (1, 3, 5, 6) and
                (blob(generation, 16, True) or (generation is None and status != 1)))
    generation, owner, native, observation, revision, status, known, fmt, digest = row
    return (blob(generation, 16, True) and integer(owner, 1, 7) and integer(native, 1) and
            integer(observation, 1) and integer(revision, 0, observation) and
            integer(status, 1, 6) and integer(known, 0, 2) and integer(fmt, 1, 1) and
            ((known == 0) == (revision == 0)) and (status != 1 or known == 1) and
            (status != 2 or known == 2) and (blob(digest, 32) if known == 1 else digest is None))


def validate_image(entity, raw):
    assert type(raw) is str and raw.isascii() and chr(0) not in raw
    cells = json.loads(raw)
    assert type(cells) is list and len(cells) == len(TABLES[entity])
    row = []
    for cell in cells:
        assert type(cell) is list and len(cell) == 2
        kind, value = cell
        if kind == "blob":
            assert type(value) is str
            data = bytes.fromhex(value)
            assert data.hex().upper() == value
            row.append(data)
        elif kind == "integer":
            assert type(value) is int
            row.append(value)
        else:
            assert kind == "null" and value is None
            row.append(None)
    assert valid_row(entity, row)
    return tuple(row)


def check_cut(source, target, schema, base, identity):
    """Compare the complete acknowledged chain at a stopped fixture cut.

    The caller must exclude concurrent writers. This independently checks
    C-produced group digests, receipt prefixes, canonical rows and the
    external enrolled identity, not full runtime semantics.
    """
    identity = tuple(identity)
    assert len(identity) == 8 and identity[-2:] == (schema, base)
    assert all(type(v) is bytes and len(v) == 16 and any(v) for v in identity[:6])
    assert identity[4] not in identity[:4] and identity[5] not in identity[:5]
    assert all(type(v) is bytes and len(v) == 32 for v in identity[6:])
    assert schema_hash(source) == schema_hash(target) == schema
    for db in (source, target):
        for name, cols in TABLES.items():
            assert tuple(row[1] for row in db.execute(f"PRAGMA main.table_info({name})")) == cols
            assert all(valid_row(name, row) for row in db.execute(f"SELECT {','.join(cols)} FROM main.{name}"))
    head, n = source.execute(f"SELECT COALESCE(max(sequence),0),count(*) FROM {E}").fetchone()
    assert type(head) is int and head == n and head >= 0
    high = source.execute("SELECT seq FROM main.sqlite_sequence WHERE name=?", (E,)).fetchall()
    assert (high == [(head,)] if head else high in ([], [(0,)]))
    assert source.execute(f"SELECT count(*) FROM {O}").fetchone() == (0,)
    expected_receipts = []
    final = base
    span_count = 0
    tail = 0
    for first, last, seal in source.execute(f"SELECT first,last,digest FROM {G} ORDER BY first"):
        assert type(first) is int and type(last) is int and first == tail + 1 and first <= last <= head
        events = source.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM {E} WHERE sequence BETWEEN ? AND ? ORDER BY sequence", (first, last)).fetchall()
        spans = source.execute(f"SELECT first,last FROM {R} WHERE first<=? AND last>=? ORDER BY first", (last, first)).fetchall()
        assert events and len(events) == last - first + 1
        for expected, (sequence, entity, operation, old, new) in enumerate(events, first):
            assert type(sequence) is int and sequence == expected and entity in TABLES
            assert (operation, old is None, new is None) in (
                ("insert", True, False), ("delete", False, True), ("update", False, False))
            for raw in (old, new):
                if raw is not None:
                    validate_image(entity, raw)
        previous = first - 1
        for start, end in spans:
            assert type(start) is int and type(end) is int and previous < start <= end <= last and end - start <= 2
            members = events[start-first:end-first+1]
            assert all(row[1] == "ci_ref" for row in members)
            assert members[-1][2] == "insert" and all(row[2] == "delete" for row in members[:-1])
            previous = end
        span_count += len(spans)
        assert seal == group_digest(events, spans, identity[:5])
        expected_receipts.append((first, last, final, seal))
        tail, final = last, seal
    assert tail == head and source.execute(f"SELECT count(*) FROM {R}").fetchone() == (span_count,)
    for cursor, db in zip(CURSORS, (source, target)):
        row = db.execute(f"SELECT workspace,queue,target,journal,stream,knowledge,schema_hash,base_hash,after_id,digest FROM {cursor}").fetchall()
        assert row == [(*identity, head, final)]
    assert rows_hash(source, schema) == rows_hash(target, schema)
    if not head:
        assert rows_hash(source, schema) == base
    # Compare every original transaction boundary, not just the final tail.
    assert target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first").fetchall() == expected_receipts


def verify_history(source, schema, base):
    """Reverse captured transitions to the external enrollment seal in memory.

    Offline only: one image of the canonical rows, streamed event history.
    The caller owns a stable source snapshot and has checked group seals and
    event order with check_cut. No SQLite write or synthetic row repair.
    """
    positions = {name: tuple(cols.index(key) for key in order.split(","))
                 for (name, cols), order in zip(TABLES.items(), KEYS)}

    def key(name, row):
        return tuple(row[i] for i in positions[name])

    state = {}
    for name, cols in TABLES.items():
        rows = state[name] = {}
        for row in source.execute(f"SELECT {','.join(cols)} FROM main.{name}"):
            assert valid_row(name, row) and key(name, row) not in rows
            rows[key(name, row)] = row
    for entity, before, after in source.execute(
            f"SELECT entity,before_row,after_row FROM main.{E} ORDER BY sequence DESC"):
        rows = state[entity]
        if after is not None:
            new = validate_image(entity, after)
            assert rows.get(key(entity, new)) == new, "historical after-image differs"
            del rows[key(entity, new)]
        if before is not None:
            old = validate_image(entity, before)
            assert key(entity, old) not in rows, "historical before-image collision"
            rows[key(entity, old)] = old
    h = hashlib.sha256(b"R2-CI-projection-base-v1\0" + schema)
    for name in TABLES:
        h.update(name.encode("ascii") + b"\0")
        for _, row in sorted(state[name].items()):
            cells = [("null", None) if v is None else ("blob", v.hex().upper()) if type(v) is bytes else ("integer", v) for v in row]
            h.update(image(*cells).encode("ascii") + b"\n")
    assert h.digest() == base, "reconstructed enrollment image differs"


def audit_cut(source, target, schema, base, identity):
    """Full detached history acceptance, not a recurring scheduler read."""
    if not __debug__:
        raise RuntimeError("detached history audit requires Python assertions")
    if source is target or not source.in_transaction or not target.in_transaction:
        raise ValueError("detached history audit requires independent snapshots")
    check_cut(source, target, schema, base, identity)
    verify_history(source, schema, base)
