"""Actual SQLite projection receipts under independently enrolled identities."""
from contextlib import closing
from pathlib import Path
import tempfile
import unittest

from r2_cognitive_prepared_cut_verification import check_cut, group_digest, E, R, CURSORS
from r2_cognitive_prepared_set_projection_test import seed, advance_revision, GEN
from r2_cognitive_projection_group_experiment import replace_reference
from r2_cognitive_projection_group_delivery_experiment import (
    acknowledge_next, deliver_one, project_next, write_reference_group,
)
from r2_cognitive_split_index_experiment import open_role


class CutVerificationTest(unittest.TestCase):
    def exercise(self, journal):
        with tempfile.TemporaryDirectory(prefix="r2-enrolled-cut-") as directory:
            root = Path(directory) / "fixture"
            delivery, _ = seed(root)
            identity = delivery.identity()
            with (closing(open_role(root, "episodic")) as source,
                  closing(open_role(root, "knowledge")) as target):
                for db in (source, target):
                    self.assertEqual(db.execute(f"PRAGMA journal_mode={journal}").fetchone(), (journal.lower(),))

                def verify(binding=identity):
                    check_cut(source, target, delivery.schema, delivery.base, binding)

                verify()
                foreign = (*identity[:4], bytes(value ^ 0xff for value in identity[4]), *identity[5:])
                # Wrong external stream is refused even at the zero cut.
                with self.assertRaises(AssertionError):
                    verify(foreign)
                group = write_reference_group(source, target, delivery, advance_revision)
                with self.assertRaises(AssertionError):
                    verify()
                self.assertEqual(project_next(source, target, delivery), group)
                with self.assertRaises(AssertionError):
                    verify()
                self.assertTrue(acknowledge_next(source, target, delivery))
                verify()

                # Actual replacement-group spans use the same explicit
                # binding, not a fixed synthetic stream or role token.
                group = write_reference_group(source, target, delivery,
                    lambda db: replace_reference(db, 2, GEN, 1, 7))
                self.assertTrue(deliver_one(source, target, delivery))
                verify()
                rows = source.execute(f"SELECT sequence,entity,operation,before_row,after_row FROM {E} WHERE sequence BETWEEN ? AND ? ORDER BY sequence", (group.first, group.last)).fetchall()
                spans = source.execute(f"SELECT first,last FROM {R} WHERE first BETWEEN ? AND ? ORDER BY first", (group.first, group.last)).fetchall()
                self.assertTrue(spans)
                self.assertEqual(group_digest(rows, spans, identity[:5]), group.digest)
                fixed = tuple(bytes([n]) * 16 for n in range(1, 6))
                self.assertNotEqual(group_digest(rows, spans, fixed), group.digest)
                with self.assertRaises(AssertionError):
                    verify((*fixed, *identity[5:]))
                with self.assertRaises(ValueError):
                    group_digest(rows, spans, identity)

                # Exact cursor identity matters independently of the
                # canonical rows and group digests. Roll back the fixture.
                target.execute("BEGIN IMMEDIATE")
                try:
                    target.execute(f"UPDATE {CURSORS[1]} SET stream=?", (foreign[4],))
                    with self.assertRaises(AssertionError):
                        verify()
                finally:
                    target.rollback()
                verify()

    def test_delete(self):
        self.exercise("DELETE")

    def test_wal(self):
        self.exercise("WAL")


if __name__ == "__main__":
    unittest.main()
