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


def check_cut(source, target, schema, base, identity):
    """Compare the complete acknowledged chain at a stopped fixture cut.

    The caller must exclude concurrent writers. This independently checks
    C-produced group digests, receipt prefixes, canonical rows and the
    external enrolled identity, not full runtime semantics.
    """
    identity = tuple(identity)
    assert len(identity) == 8 and identity[-2:] == (schema, base)
    assert schema_hash(source) == schema_hash(target) == schema
    head, n = source.execute(f"SELECT COALESCE(max(sequence),0),count(*) FROM {E}").fetchone()
    assert head == n and source.execute(f"SELECT count(*) FROM {O}").fetchone() == (0,)
    seals = {0: base}
    tail = 0
    for first, last, seal in source.execute(f"SELECT first,last,digest FROM {G} ORDER BY first"):
        assert first == tail + 1
        events = source.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM {E} WHERE sequence BETWEEN ? AND ? ORDER BY sequence", (first, last)).fetchall()
        spans = source.execute(f"SELECT first,last FROM {R} WHERE first BETWEEN ? AND ? ORDER BY first", (first, last)).fetchall()
        assert events and len(events) == last - first + 1
        assert all(row[0] == expected for expected, row in enumerate(events, first))
        assert seal == group_digest(events, spans, identity[:5])
        tail = last
        seals[last] = seal
    assert tail == head
    for cursor, db in zip(CURSORS, (source, target)):
        row = db.execute(f"SELECT workspace,queue,target,journal,stream,knowledge,schema_hash,base_hash,after_id,digest FROM {cursor}").fetchall()
        assert row == [(*identity, head, seals[head])]
    assert rows_hash(source, schema) == rows_hash(target, schema)
    if not head:
        assert rows_hash(source, schema) == base
    tail = 0
    for first, last, prior, seal in target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first"):
        assert last in seals and tail < last
        assert (first, prior, seal) == (tail + 1, seals[tail], seals[last])
        tail = last
    assert tail == head
