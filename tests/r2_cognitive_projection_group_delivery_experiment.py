"""Atomic whole-group transfer between the detached projection roles."""
from contextlib import ExitStack, contextmanager
from dataclasses import dataclass
import sqlite3

from r2_cognitive_projection_experiment import TABLES, one, transaction
from r2_cognitive_projection_delivery_experiment import (
    Delivery, GROUP_TARGET_CURSOR, TARGET_CURSOR, advance, apply_row, base_digest,
    cursor_schema, initialize_cursor, key_of, read_cursor, read_row,
    require_other_target_absent, schema_digest, target_identity, verify_schema,
)
from r2_cognitive_projection_group_experiment import (
    GROUP, REPLACE_REFERENCE_SQL, group_at_tail_tx, group_head_tx, read_group_tx,
    reference_replacement_row, stage_group_tx,
)

from r2_cognitive_split_role_experiment import ROLE, RolePair, projection_mutation, verify_role

SOURCE = "r2_ci_projection_group_ack_v1"
TARGET = GROUP_TARGET_CURSOR
RECEIPT = "r2_ci_projection_group_receipt_v1"


@dataclass(frozen=True)
class GroupDelivery(Delivery):
    pair: RolePair | None = None


def receipt_schema():
    yield (f"CREATE TABLE main.{RECEIPT}(first INTEGER PRIMARY KEY CHECK(first>0),"
           "last INTEGER NOT NULL UNIQUE CHECK(last>=first),"
           "prior BLOB NOT NULL CHECK(typeof(prior)='blob' AND length(prior)=32),"
           "digest BLOB NOT NULL CHECK(typeof(digest)='blob' AND length(digest)=32))")
    for action in ("UPDATE", "DELETE"):
        yield (f"CREATE TRIGGER main.{RECEIPT}_{action.lower()}_guard BEFORE {action} ON {RECEIPT} "
               "BEGIN SELECT RAISE(ABORT,'immutable projection group receipt'); END")


def prepare_source(db, binding, knowledge):
    with transaction(db, True):
        if group_head_tx(db, binding) != 0:
            raise ValueError("source seed cut already passed")
        schema = schema_digest(db)
        delivery = GroupDelivery(binding, knowledge, schema, base_digest(db, schema))
        initialize_cursor(db, SOURCE, delivery)
        if source_cursor(db, delivery) != (0, delivery.base):
            raise ValueError("source group seed readback failed")
        return delivery


def prepare_target(db, delivery):
    with transaction(db, True):
        require_other_target_absent(db, TARGET_CURSOR)
        target_identity(db, delivery)
        if base_digest(db, delivery.schema) != delivery.base:
            raise ValueError("knowledge projection seed differs")
        initialize_cursor(db, TARGET, delivery)
        for sql in receipt_schema():
            db.execute(sql)
        if target_cursor(db, delivery) != (0, delivery.base):
            raise ValueError("target group seed readback failed")


def source_cursor(db, delivery):
    verify_role(db, delivery.pair, "episodic")
    head = group_head_tx(db, delivery.binding)
    if schema_digest(db) != delivery.schema:
        raise ValueError("canonical source schema changed")
    verify_schema(db, (cursor_schema(SOURCE),))
    cursor = read_cursor(db, SOURCE, delivery)
    if cursor[0] > head or (cursor[0] and
            group_at_tail_tx(db, delivery.binding, cursor[0]).digest != cursor[1]):
        raise ValueError("invalid acknowledged source group")
    return cursor


def target_cursor(db, delivery, source=None):
    """Check local receipt continuity and, when paired, exact source boundaries.

    A target-only check is sufficient at initial zero-cut enrollment. Every
    cross-role read, write, delivery and acknowledgment supplies the source
    snapshot; equal tail digests alone cannot authenticate group boundaries.
    """
    if source is not None and (source is db or not source.in_transaction or not db.in_transaction):
        raise ValueError("paired receipt validation requires independent transactions")
    verify_role(db, delivery.pair, "knowledge")
    require_other_target_absent(db, TARGET_CURSOR)
    target_identity(db, delivery)
    verify_schema(db, (cursor_schema(TARGET), *receipt_schema()))
    cursor = read_cursor(db, TARGET, delivery)
    last, final = 0, delivery.base
    for first, end, prior, digest in db.execute(
            f"SELECT first,last,prior,digest FROM main.{RECEIPT} ORDER BY first"):
        if (type(first) is not int or type(end) is not int or first != last + 1 or
                not first <= end <= cursor[0] or prior != final or
                type(digest) is not bytes or len(digest) != 32):
            raise ValueError("target group receipt prefix differs")
        if source is not None and source.execute(
                f"SELECT last,digest FROM main.{GROUP} WHERE first=?", (first,)
        ).fetchall() != [(end, digest)]:
            raise ValueError("target receipt differs from exact source group")
        last, final = end, digest
    if cursor != (last, final):
        raise ValueError("target group receipt tail differs")
    return cursor


def source_next(db, delivery):
    with transaction(db):
        cursor = source_cursor(db, delivery)
        return cursor, read_group_tx(db, delivery.binding, cursor[0])


def exact_receipt(db, cursor, group):
    return db.execute(f"SELECT last,prior,digest FROM main.{RECEIPT} WHERE first=?",
                      (group.first,)).fetchone() == (group.last, cursor[1], group.digest)


def verify_final_images(db, events):
    # A key can change multiple times in the same transaction. Compare its
    # final image, including keys deleted or re-created later in the group.
    expected = {}
    for event in events:
        if event.before is not None:
            expected[event.entity, key_of(event.entity, event.before)] = None
        if event.after is not None:
            expected[event.entity, key_of(event.entity, event.after)] = event.after
    for (entity, key), row in expected.items():
        if read_row(db, entity, key) != row:
            raise ValueError("projection group final image differs")


def apply_reference_replacement(db, events):
    row = reference_replacement_row(events)
    conflicts = tuple(db.execute(
        "SELECT id,generation,owner,native_id FROM main.ci_ref "
        "WHERE id=? OR (generation=? AND owner=? AND native_id=?)", row))
    if sorted(conflicts) != sorted(event.before for event in events[:-1]):
        raise ValueError("reference replacement conflicts differ")
    if db.execute(REPLACE_REFERENCE_SQL, row).rowcount != 1:
        raise ValueError("reference replacement row count differs")
    verify_final_images(db, events)


def apply_group(db, group):
    ends = dict(group.reference_replacements)
    skip_through = 0
    for event in group.events:
        if event.sequence <= skip_through:
            continue
        if event.sequence in ends:
            skip_through = ends[event.sequence]
            apply_reference_replacement(db, group.events[event.sequence-group.first:skip_through-group.first+1])
        else:
            apply_row(db, event)


def project_next(source, target, delivery):
    """Commit only the target group under the source writer reservation."""
    with transaction(source, True):
        cursor = source_cursor(source, delivery)
        group = read_group_tx(source, delivery.binding, cursor[0])
        head = group_head_tx(source, delivery.binding)
        with transaction(target, True):
            current = target_cursor(target, delivery, source)
            if group is None:
                require_current_target(source, target, delivery, cursor)
                return None
            if current == (group.last, group.digest) and exact_receipt(target, cursor, group):
                verify_final_images(target, group.events)
                if group.last == head:
                    require_current_target(source, target, delivery, current)
                return group
            if current != cursor:
                raise ValueError("projection group cursor mismatch before apply")
            if not current[0] and base_digest(target, delivery.schema) != delivery.base:
                raise ValueError("target projection seed differs")
            with projection_mutation(target, delivery.pair):
                apply_group(target, group)
            target.execute(f"INSERT INTO main.{RECEIPT} VALUES(?,?,?,?)",
                           (group.first, group.last, cursor[1], group.digest))
            # The final event sequence is the cursor; the digest is of the whole group.
            advance(target, TARGET, delivery, cursor, group.last, group.digest)
            if (target_cursor(target, delivery, source) != (group.last, group.digest) or
                    not exact_receipt(target, cursor, group)):
                raise ValueError("projection group receipt readback failed")
            verify_final_images(target, group.events)
            if group.last == head:
                require_current_target(source, target, delivery, (group.last, group.digest))
            return group


def acknowledge_next(source, target, delivery):
    """Retain the independently committed target snapshot through source ACK."""
    with ExitStack() as snapshot:
        with transaction(source, True):
            cursor = source_cursor(source, delivery)
            group = read_group_tx(source, delivery.binding, cursor[0])
            head = group_head_tx(source, delivery.binding)
            snapshot.enter_context(transaction(target))
            current = target_cursor(target, delivery, source)
            if group is None:
                require_current_target(source, target, delivery, cursor)
                return False
            if current != (group.last, group.digest) or not exact_receipt(target, cursor, group):
                raise ValueError("destination group receipt not committed")
            verify_final_images(target, group.events)
            if group.last == head:
                require_current_target(source, target, delivery, current)
            advance(source, SOURCE, delivery, cursor, group.last, group.digest)
            if source_cursor(source, delivery) != current:
                raise ValueError("source group acknowledgment readback failed")
            return True


def deliver_one(source, target, delivery):
    group = project_next(source, target, delivery)
    if group is None:
        return False
    if not acknowledge_next(source, target, delivery):
        raise ValueError("projection group acknowledgment lost")
    return True


def require_current_source(db, delivery):
    cut = source_cursor(db, delivery)
    if group_head_tx(db, delivery.binding) != cut[0]:
        raise ValueError("source has unacknowledged transaction groups")
    return cut


def require_current_target(source, target, delivery, cut):
    if target_cursor(target, delivery, source) != cut:
        raise ValueError("target projection is not current")
    source_rows = base_digest(source, delivery.schema)
    if source_rows != base_digest(target, delivery.schema) or (not cut[0] and source_rows != delivery.base):
        raise ValueError("target projection is not current")


def read_current(source, target, delivery, read):
    """Run a detached semantic read at an acknowledged, writer-fenced cut.

    The caller provides a query-only knowledge connection and a synchronous
    reader that materializes results before returning. It must leave the
    transaction and connection settings under this function's ownership.
    """
    if one(target, "PRAGMA query_only") != (1,):
        raise ValueError("current projection reads require a query-only target")
    with transaction(source, True):
        cut = require_current_source(source, delivery)
        with transaction(target):
            require_current_target(source, target, delivery, cut)
            result = read(target)
            if not target.in_transaction or one(target, "PRAGMA query_only") != (1,):
                raise ValueError("projection reader lost transaction ownership")
            return result


@contextmanager
def constraint_preview(db):
    if db.in_transaction:
        raise ValueError("caller already owns a preview transaction")
    db.execute("BEGIN IMMEDIATE")
    try:
        yield
    finally:
        db.rollback()


def write_reference_group(source, target, delivery, mutate):
    """Preview target constraints while staging a canonical source mutation.

    Both roles must be current first. Locks are acquired source then target
    and held through the source commit. Target writes here are disposable;
    the ordinary delivery path still owns target publication and receipts.
    This requires trusted, SQLite-local trigger programs and owned writers.
    """
    with ExitStack() as preview:
        with transaction(source, True):
            cut = require_current_source(source, delivery)
            preview.enter_context(constraint_preview(target))
            require_current_target(source, target, delivery, cut)
            group = stage_group_tx(source, delivery.binding, mutate, delivery.pair)
            if group is not None:
                with projection_mutation(target, delivery.pair):
                    apply_group(target, group)
                verify_final_images(target, group.events)
                if target.execute("PRAGMA main.foreign_key_check").fetchone():
                    raise ValueError("reference group would violate target foreign keys")
            return group


@contextmanager
def knowledge_statements(db):
    tables = {
        name for name, in db.execute(
            "SELECT name FROM main.sqlite_schema WHERE type='table' AND name NOT GLOB 'sqlite_*'"
        )
        if name not in TABLES and name != ROLE and not name.startswith("r2_ci_projection_")
    }
    read_actions = {sqlite3.SQLITE_READ, sqlite3.SQLITE_SELECT, sqlite3.SQLITE_FUNCTION, sqlite3.SQLITE_RECURSIVE}
    write_actions = {sqlite3.SQLITE_INSERT, sqlite3.SQLITE_UPDATE, sqlite3.SQLITE_DELETE}

    def authorize(action, first, second, schema, program):
        if action in read_actions or (action in write_actions and schema == "main" and first in tables):
            return sqlite3.SQLITE_OK
        return sqlite3.SQLITE_DENY

    db.set_authorizer(authorize)
    try:
        yield
    finally:
        db.set_authorizer(None)


def write_current(source, target, delivery, write):
    """Run an owned knowledge mutation at a fenced, acknowledged cut.

    The synchronous callback receives an owned target connection without
    custom authorizers or connection functions. Its normal SQL can modify
    knowledge tables and run local triggers, with commit owned by this API.
    """
    if delivery.pair is None:
        raise ValueError("knowledge writes require a sealed prepared split")
    with transaction(source, True):
        cut = require_current_source(source, delivery)
        with transaction(target, True):
            require_current_target(source, target, delivery, cut)
            with knowledge_statements(target):
                result = write(target)
            if not target.in_transaction:
                raise ValueError("knowledge writer lost transaction ownership")
            require_current_target(source, target, delivery, cut)
            if target.execute("PRAGMA main.foreign_key_check").fetchone():
                raise ValueError("knowledge write would violate target foreign keys")
            return result
