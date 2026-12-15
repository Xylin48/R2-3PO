"""Exact transaction boundaries for actual detached Python projection owners.

The canonical payload schema is deliberately small; the original capture,
role enrollment, preview, group delivery and receipt owners are executed.
No live R2 or original installed native database is opened.
"""
from contextlib import closing, contextmanager
from dataclasses import replace
from pathlib import Path
import sqlite3
import tempfile
import unittest

from r2_cognitive_projection_experiment import Binding, INDEX_APPLICATION_ID, install_capture, transaction
from r2_cognitive_projection_delivery_experiment import KNOWLEDGE_APPLICATION_ID
from r2_cognitive_projection_group_experiment import install_groups, replace_reference, REF_REPLACE
from r2_cognitive_projection_group_delivery_experiment import (
    SOURCE, TARGET, RECEIPT, prepare_source, prepare_target, receipt_schema,
    project_next, acknowledge_next, deliver_one, read_current, write_current,
    require_current_source, require_current_target, target_cursor, write_reference_group,
)
from r2_cognitive_split_role_experiment import RolePair, install_role, projection_mutation
from r2_cognitive_prepared_cut_verification import check_cut

GEN = b"g" * 16
TOKENS = tuple(bytes([n]) * 16 for n in range(1, 8))
CANONICAL = (
    "CREATE TABLE ci_ref(id INTEGER PRIMARY KEY,generation BLOB,owner INTEGER,native_id INTEGER,UNIQUE(generation,owner,native_id))",
    "CREATE TABLE ci_owner_probe(owner INTEGER PRIMARY KEY,observation INTEGER,status INTEGER,generation BLOB)",
    "CREATE TABLE ci_source_revision(generation BLOB,owner INTEGER,native_id INTEGER,observation INTEGER,revision INTEGER,status INTEGER,known INTEGER,format INTEGER,digest BLOB,PRIMARY KEY(generation,owner,native_id))",
)


@contextmanager
def fixture(journal):
    with tempfile.TemporaryDirectory(prefix="r2-group-boundary-") as tmp:
        root = Path(tmp)
        with (closing(sqlite3.connect(root / "source.db", isolation_level=None)) as source,
              closing(sqlite3.connect(root / "target.db", isolation_level=None)) as target):
            for db, application in ((source, INDEX_APPLICATION_ID), (target, KNOWLEDGE_APPLICATION_ID)):
                db.execute(f"PRAGMA application_id={application}")
                db.execute("PRAGMA user_version=1")
                db.execute("PRAGMA foreign_keys=ON")
                db.execute("PRAGMA recursive_triggers=ON")
                assert db.execute(f"PRAGMA journal_mode={journal}").fetchone() == (journal.lower(),)
                with transaction(db, True):
                    for sql in CANONICAL:
                        db.execute(sql)
                    db.execute("INSERT INTO ci_ref VALUES(1,?,2,3)", (GEN,))
                    db.execute("INSERT INTO ci_owner_probe VALUES(2,1,1,?)", (GEN,))
                    db.execute("INSERT INTO ci_source_revision VALUES(?,2,3,1,1,1,1,1,?)", (GEN, b"d" * 32))
            binding = Binding(*TOKENS[:5])
            with transaction(source, True):
                source.execute("CREATE TABLE ci_runtime_set_v1(workspace BLOB,queue BLOB,target BLOB,journal BLOB)")
                source.execute("INSERT INTO ci_runtime_set_v1 VALUES(?,?,?,?)", binding.tokens()[:4])
                for name, token in (("ci_consolidation_meta", binding.target), ("ci_change_meta", binding.journal)):
                    source.execute(f"CREATE TABLE {name}(id INTEGER PRIMARY KEY,token BLOB)")
                    source.execute(f"INSERT INTO {name} VALUES(1,?)", (token,))
            target.execute("CREATE TABLE knowledge_notes(id INTEGER PRIMARY KEY,note TEXT)")
            install_capture(source, binding)
            install_groups(source, binding)
            delivery = prepare_source(source, binding, TOKENS[5])
            prepare_target(target, delivery)
            with transaction(source, True), transaction(target, True):
                a = install_role(source, TOKENS[6], "episodic")
                b = install_role(target, TOKENS[6], "knowledge")
            yield root, source, target, replace(delivery, pair=RolePair(TOKENS[6], a, b))


def receipts(target):
    return target.execute(f"SELECT first,last,prior,digest FROM {RECEIPT} ORDER BY first").fetchall()


def alter_receipts(target, rows):
    """Deliberate fixture corruption with the exact original DDL restored."""
    with transaction(target, True):
        for action in ("update", "delete"):
            target.execute(f"DROP TRIGGER {RECEIPT}_{action}_guard")
        target.execute(f"DELETE FROM {RECEIPT}")
        target.executemany(f"INSERT INTO {RECEIPT} VALUES(?,?,?,?)", rows)
        for sql in tuple(receipt_schema())[1:]:
            target.execute(sql)


def group(source, target, delivery, observation):
    return write_reference_group(source, target, delivery, lambda db:
        db.execute("UPDATE ci_owner_probe SET observation=? WHERE owner=2", (observation,)))


def independent(source, target, delivery):
    check_cut(source, target, delivery.schema, delivery.base, delivery.identity())


def current(source, target, delivery):
    with transaction(source, True), transaction(target):
        cut = require_current_source(source, delivery)
        require_current_target(source, target, delivery, cut)
        return cut


class GroupReceiptBoundaryTests(unittest.TestCase):
    def test_separate_groups_and_replay(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), fixture(journal) as (_, source, target, delivery):
                self.assertEqual(current(source, target, delivery), (0, delivery.base))
                independent(source, target, delivery)
                first = group(source, target, delivery, 2)
                self.assertEqual(project_next(source, target, delivery), first)
                with self.assertRaises(ValueError):
                    current(source, target, delivery)
                saved = receipts(target)
                self.assertEqual(project_next(source, target, delivery), first)
                self.assertEqual(receipts(target), saved)
                self.assertTrue(acknowledge_next(source, target, delivery))
                second = write_reference_group(source, target, delivery,
                    lambda db: replace_reference(db, 1, GEN, 2, 4))
                self.assertEqual(len(second.events), 2)
                self.assertTrue(deliver_one(source, target, delivery))
                independent(source, target, delivery)
                self.assertEqual(receipts(target), [(first.first, first.last, delivery.base, first.digest),
                    (second.first, second.last, first.digest, second.digest)])
                self.assertIsNone(project_next(source, target, delivery))
                self.assertFalse(acknowledge_next(source, target, delivery))
                self.assertEqual(current(source, target, delivery), (second.last, second.digest))

    def test_merged_receipt_rejected_by_all_cross_role_owners(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), fixture(journal) as (_, source, target, delivery):
                for observation in (2, 3):
                    group(source, target, delivery, observation)
                    self.assertTrue(deliver_one(source, target, delivery))
                original = receipts(target)
                merged = [(original[0][0], original[-1][1], original[0][2], original[-1][3])]
                alter_receipts(target, merged)
                # A locally contiguous chain still matches the final cursor.
                self.assertEqual(target_cursor(target, delivery), (merged[0][1], merged[0][3]))
                saved = list(source.iterdump()), list(target.iterdump())
                for call in (lambda: current(source, target, delivery),
                             lambda: project_next(source, target, delivery),
                             lambda: acknowledge_next(source, target, delivery),
                             lambda: group(source, target, delivery, 4),
                             lambda: write_current(source, target, delivery, lambda db:
                                 db.execute("INSERT INTO knowledge_notes VALUES(1,'not published')"))):
                    with self.assertRaisesRegex(ValueError, "exact source group"):
                        call()
                    self.assertFalse(source.in_transaction or target.in_transaction)
                    self.assertEqual((list(source.iterdump()), list(target.iterdump())), saved)
                target.execute("PRAGMA query_only=ON")
                with self.assertRaisesRegex(ValueError, "exact source group"):
                    read_current(source, target, delivery, lambda db: self.fail("reader invoked"))
                target.execute("PRAGMA query_only=OFF")
                with self.assertRaises(AssertionError):
                    independent(source, target, delivery)
                alter_receipts(target, original)
                independent(source, target, delivery)
                self.assertEqual(write_current(source, target, delivery, lambda db:
                    db.execute("INSERT INTO knowledge_notes VALUES(1,'accepted')").rowcount), 1)
                target.execute("PRAGMA query_only=ON")
                self.assertEqual(read_current(source, target, delivery, lambda db:
                    db.execute("SELECT note FROM knowledge_notes").fetchall()), [("accepted",)])

    def test_seed_and_final_rows_are_verified_before_publication(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), fixture(journal) as (_, source, target, delivery):
                # A source mutation cannot be previewed against the wrong seed.
                with projection_mutation(target, delivery.pair):
                    target.execute("UPDATE ci_ref SET native_id=9")
                with self.assertRaisesRegex(ValueError, "not current"):
                    group(source, target, delivery, 2)
                with projection_mutation(target, delivery.pair):
                    target.execute("UPDATE ci_ref SET native_id=3")
                first = group(source, target, delivery, 2)
                with projection_mutation(target, delivery.pair):
                    target.execute("UPDATE ci_ref SET native_id=9")
                with self.assertRaisesRegex(ValueError, "seed differs"):
                    project_next(source, target, delivery)
                self.assertEqual(receipts(target), [])
                with projection_mutation(target, delivery.pair):
                    target.execute("UPDATE ci_ref SET native_id=3")
                self.assertTrue(deliver_one(source, target, delivery))
                self.assertEqual(current(source, target, delivery), (first.last, first.digest))
                second = group(source, target, delivery, 3)
                with projection_mutation(target, delivery.pair):
                    target.execute("UPDATE ci_ref SET native_id=9")
                before = receipts(target)
                with self.assertRaisesRegex(ValueError, "not current"):
                    project_next(source, target, delivery)
                self.assertEqual(receipts(target), before)
                self.assertEqual(target.execute("SELECT observation FROM ci_owner_probe").fetchone(), (2,))
                with projection_mutation(target, delivery.pair):
                    target.execute("UPDATE ci_ref SET native_id=3")
                self.assertEqual(project_next(source, target, delivery), second)
                with projection_mutation(target, delivery.pair):
                    target.execute("UPDATE ci_ref SET native_id=9")
                with self.assertRaisesRegex(ValueError, "not current"):
                    acknowledge_next(source, target, delivery)
                self.assertEqual(source.execute(f"SELECT after_id FROM {SOURCE}").fetchone(), (first.last,))
                with projection_mutation(target, delivery.pair):
                    target.execute("UPDATE ci_ref SET native_id=3")
                self.assertTrue(acknowledge_next(source, target, delivery))
                independent(source, target, delivery)

    def test_publication_and_ack_keep_paired_snapshots(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), fixture(journal) as (root, source, target, delivery):
                group(source, target, delivery, 2)
                observed = []
                with closing(sqlite3.connect(root / "source.db", timeout=0, isolation_level=None)) as competitor:
                    def on_target(sql):
                        if sql.startswith(f"INSERT INTO main.{RECEIPT}"):
                            try:
                                competitor.execute("BEGIN IMMEDIATE")
                            except sqlite3.OperationalError as error:
                                observed.append((source.in_transaction, "locked" in str(error)))
                            else:
                                competitor.rollback()
                                observed.append((source.in_transaction, False))
                    target.set_trace_callback(on_target)
                    try:
                        project_next(source, target, delivery)
                    finally:
                        target.set_trace_callback(None)
                self.assertEqual(observed, [(True, True)])
                observed.clear()
                def on_source(sql):
                    if sql.startswith(f"UPDATE main.{SOURCE}") or sql == "COMMIT":
                        observed.append(target.in_transaction)
                source.set_trace_callback(on_source)
                try:
                    self.assertTrue(acknowledge_next(source, target, delivery))
                finally:
                    source.set_trace_callback(None)
                self.assertEqual(observed, [True, True])
                self.assertFalse(source.in_transaction or target.in_transaction)
                independent(source, target, delivery)

    def test_independent_checker_rejects_orphan_span_and_invalid_shared_rows(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), fixture(journal) as (_, source, target, delivery):
                group(source, target, delivery, 2)
                self.assertTrue(deliver_one(source, target, delivery))
                independent(source, target, delivery)
                with self.assertRaises(AssertionError):
                    # Deliberately add a span outside the committed stream.
                    with transaction(source, True):
                        source.execute(f"DROP TRIGGER {REF_REPLACE}_group_guard")
                        source.execute(f"INSERT INTO {REF_REPLACE} VALUES(100,100)")
                        independent(source, target, delivery)
                independent(source, target, delivery)
                # Force a malformed canonical value on both roles in private
                # rollback-only transactions; equal bytes must not imply validity.
                with self.assertRaises(AssertionError):
                    with transaction(source, True), transaction(target, True):
                        source.execute("DROP TRIGGER r2_ci_projection_ci_owner_probe_update_v1")
                        source.execute("UPDATE ci_owner_probe SET status=2")
                        with projection_mutation(target, delivery.pair):
                            target.execute("UPDATE ci_owner_probe SET status=2")
                        independent(source, target, delivery)
                independent(source, target, delivery)


if __name__ == "__main__":
    unittest.main()
