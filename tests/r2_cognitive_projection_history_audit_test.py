"""Full history acceptance on the actual detached projection owners."""
from contextlib import contextmanager
import subprocess
import sys
import unittest

from r2_cognitive_group_receipt_boundary_test import (
    GEN, fixture, group, current, receipts, alter_receipts, deliver_one,
    write_reference_group, replace_reference, projection_mutation, transaction,
)
from r2_cognitive_prepared_cut_verification import E, G, R, check_cut, audit_cut, group_digest, image


@contextmanager
def without_triggers(db, table):
    """Corrupt only a disposable fixture; restore exact relative DDL order."""
    with transaction(db, True):
        triggers = db.execute("SELECT name,sql FROM main.sqlite_schema WHERE type='trigger' "
                              "AND tbl_name=? ORDER BY rowid", (table,)).fetchall()
        assert triggers
        for name, _ in triggers:
            db.execute('DROP TRIGGER "' + name.replace('"', '""') + '"')
        yield
        for _, sql in triggers:
            db.execute(sql)


def audit(source, target, delivery):
    with transaction(source), transaction(target):
        audit_cut(source, target, delivery.schema, delivery.base, delivery.identity())


def historical_change(source, target, delivery, first, column, value):
    """Alter a historical event and reseal its own group and receipt prefix."""
    assert column in ("before_row", "after_row") and first.first == first.last == 1
    with without_triggers(source, E):
        source.execute(f"UPDATE main.{E} SET {column}=? WHERE sequence=?", (value, first.first))
    rows = source.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM main.{E} "
                          "WHERE sequence BETWEEN ? AND ? ORDER BY sequence", (first.first, first.last)).fetchall()
    spans = source.execute(f"SELECT first,last FROM main.{R} WHERE first BETWEEN ? AND ? ORDER BY first",
                           (first.first, first.last)).fetchall()
    seal = group_digest(rows, spans, delivery.identity()[:5])
    with without_triggers(source, G):
        source.execute(f"UPDATE main.{G} SET digest=? WHERE first=?", (seal, first.first))
    original = receipts(target)
    assert len(original) == 2
    a, b = original
    alter_receipts(target, [(*a[:3], seal), (b[0], b[1], seal, b[3])])


class ProjectionHistoryAuditTests(unittest.TestCase):
    def test_reverse_replacement_key_moves_and_all_canonical_entities(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), fixture(journal) as (_, source, target, delivery):
                audit(source, target, delivery)
                def mutate(db):
                    db.execute("UPDATE ci_owner_probe SET observation=2 WHERE owner=2")
                    db.execute("UPDATE ci_owner_probe SET observation=3 WHERE owner=2")
                    db.execute("INSERT INTO ci_ref VALUES(2,?,2,4)", (GEN,))
                    db.execute("UPDATE ci_source_revision SET observation=2,revision=2,digest=?", (b"e" * 32,))
                write_reference_group(source, target, delivery, mutate)
                self.assertTrue(deliver_one(source, target, delivery))
                audit(source, target, delivery)
                replacement = write_reference_group(source, target, delivery,
                    lambda db: replace_reference(db, 1, GEN, 2, 4))
                self.assertEqual(len(replacement.events), 3)
                self.assertTrue(deliver_one(source, target, delivery))
                def move(db):
                    db.execute("UPDATE ci_ref SET id=3 WHERE id=1")
                    db.execute("UPDATE ci_source_revision SET native_id=4 WHERE native_id=3")
                    db.execute("DELETE FROM ci_owner_probe WHERE owner=2")
                    db.execute("INSERT INTO ci_owner_probe VALUES(3,4,3,NULL)")
                write_reference_group(source, target, delivery, move)
                self.assertTrue(deliver_one(source, target, delivery))
                original = list(source.iterdump()), list(target.iterdump())
                for db in (source, target):
                    db.execute("PRAGMA query_only=ON")
                audit(source, target, delivery)
                self.assertEqual((list(source.iterdump()), list(target.iterdump())), original)
                self.assertFalse(source.in_transaction or target.in_transaction)

    def test_identical_unjournaled_drift_cannot_reconstruct_seed(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), fixture(journal) as (_, source, target, delivery):
                group(source, target, delivery, 2)
                self.assertTrue(deliver_one(source, target, delivery))
                with without_triggers(source, "ci_ref"):
                    source.execute("UPDATE ci_ref SET native_id=9")
                with projection_mutation(target, delivery.pair):
                    target.execute("UPDATE ci_ref SET native_id=9")
                current(source, target, delivery)
                check_cut(source, target, delivery.schema, delivery.base, delivery.identity())
                with self.assertRaisesRegex(AssertionError, "reconstructed enrollment image differs"):
                    audit(source, target, delivery)
                self.assertFalse(source.in_transaction or target.in_transaction)

    def test_coherently_resealed_history_still_needs_original_seed(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), fixture(journal) as (_, source, target, delivery):
                first = group(source, target, delivery, 2)
                self.assertTrue(deliver_one(source, target, delivery))
                group(source, target, delivery, 3)
                self.assertTrue(deliver_one(source, target, delivery))
                historical_change(source, target, delivery, first, "before_row",
                    image(("integer", 2), ("integer", 9), ("integer", 1), ("blob", GEN.hex().upper())))
                current(source, target, delivery)
                check_cut(source, target, delivery.schema, delivery.base, delivery.identity())
                with self.assertRaisesRegex(AssertionError, "reconstructed enrollment image differs"):
                    audit(source, target, delivery)

    def test_coherently_resealed_discontinuous_history_rejected(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), fixture(journal) as (_, source, target, delivery):
                first = group(source, target, delivery, 2)
                self.assertTrue(deliver_one(source, target, delivery))
                group(source, target, delivery, 3)
                self.assertTrue(deliver_one(source, target, delivery))
                historical_change(source, target, delivery, first, "after_row",
                    image(("integer", 2), ("integer", 8), ("integer", 1), ("blob", GEN.hex().upper())))
                current(source, target, delivery)
                check_cut(source, target, delivery.schema, delivery.base, delivery.identity())
                with self.assertRaisesRegex(AssertionError, "historical after-image differs"):
                    audit(source, target, delivery)

    def test_audit_requires_owned_independent_snapshots_and_assertions(self):
        with fixture("DELETE") as (_, source, target, delivery):
            args = delivery.schema, delivery.base, delivery.identity()
            with self.assertRaisesRegex(ValueError, "independent snapshots"):
                audit_cut(source, target, *args)
            with transaction(source):
                with self.assertRaisesRegex(ValueError, "independent snapshots"):
                    audit_cut(source, source, *args)
        child = subprocess.run([sys.executable, "-O", "-c", "from r2_cognitive_prepared_cut_verification import audit_cut\n"
                                "audit_cut(None,None,None,None,None)"], capture_output=True, text=True)
        self.assertNotEqual(child.returncode, 0)
        self.assertIn("detached history audit requires Python assertions", child.stderr)


if __name__ == "__main__":
    unittest.main()
