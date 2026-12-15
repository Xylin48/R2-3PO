"""Exercise complete detached publication with a real enrolled projection pair.

The native, workspace and queue payloads are deliberately small fixtures;
no production native C seed or installed database set is used.
"""
from contextlib import closing
from pathlib import Path
import shutil
import sqlite3
import unittest

from r2_cognitive_group_receipt_boundary_test import fixture, group, deliver_one, projection_mutation
from r2_cognitive_projection_history_audit_test import without_triggers
from r2_cognitive_split_index_experiment import open_role, publish_manifest
import r2_cognitive_split_restore_experiment as paired
import r2_cognitive_prepared_set_checkpoint as prepared

NATIVE = ("native.db",)


def copy_roles(root, source, target, delivery, journal):
    root.mkdir()
    for name, db in (("episodic", source), ("knowledge", target)):
        with closing(sqlite3.connect(root / f"{name}.db")) as clone:
            db.backup(clone)
            assert clone.execute(f"PRAGMA journal_mode={journal}").fetchone() == (journal.lower(),)
    publish_manifest(root, delivery)


def add_aux(root, delivery, journal):
    (root / "native").mkdir()
    (root / "native" / prepared.WITNESS).write_bytes(b"R2CISET1" + b"".join(delivery.identity()[:4]))
    for name in ("workspace.db", "queue.db", "native/native.db"):
        with closing(sqlite3.connect(root / name)) as db:
            assert db.execute(f"PRAGMA journal_mode={journal}").fetchone() == (journal.lower(),)
            with db:
                db.execute("CREATE TABLE fixture_payload(id INTEGER PRIMARY KEY, payload TEXT)")
                db.execute("INSERT INTO fixture_payload VALUES(1,?)", (name,))


def drift(root, delivery):
    with (closing(open_role(root, "episodic")) as source,
          closing(open_role(root, "knowledge")) as target):
        with without_triggers(source, "ci_ref"):
            source.execute("UPDATE ci_ref SET native_id=9")
        with projection_mutation(target, delivery.pair):
            target.execute("UPDATE ci_ref SET native_id=9")


def image(root):
    return {str(path.relative_to(root)): path.read_bytes() for path in root.rglob("*") if path.is_file()}


def verify_aux(root, _cut):
    for name in ("workspace.db", "queue.db", "native/native.db"):
        with closing(sqlite3.connect((root / name).resolve().as_uri() + "?mode=ro", uri=True)) as db:
            assert db.execute("SELECT * FROM fixture_payload").fetchall() == [(1, name)]
    return True


class HistoryCheckpointTests(unittest.TestCase):
    def no_publication(self, root, output):
        self.assertFalse(output.exists())
        self.assertEqual(list(root.glob(".r2-split-*")), [])

    def exercise(self, journal, coordinated):
        with fixture(journal) as (root, source, target, delivery):
            first = group(source, target, delivery, 2)
            self.assertTrue(deliver_one(source, target, delivery))
            cut = first.last, first.digest
            live, sealed, restored = (root / name for name in ("live", "sealed", "restored"))
            copy_roles(live, source, target, delivery, journal)
            callbacks = []
            def verifier(path, actual):
                self.assertEqual(actual, cut)
                callbacks.append(actual)
                return verify_aux(path, actual)
            if coordinated:
                add_aux(live, delivery, journal)
                expected = prepared.checkpoint_set(live, sealed, NATIVE, initialized=False, verifier=verifier)
                self.assertEqual(callbacks, [cut])
            else:
                self.assertEqual(paired.checkpoint_split(live, sealed), cut)
                expected = paired.checked_snapshot(sealed, cut)
            retained = image(sealed)
            if coordinated:
                self.assertEqual(prepared.restore_set(sealed, restored, expected, verifier=verifier), delivery)
                self.assertEqual(callbacks, [cut, cut])
                self.assertEqual(prepared.record(restored, cut, NATIVE, False), expected)
            else:
                self.assertEqual(paired.restore_split(sealed, restored, cut), delivery)
                self.assertEqual(paired.snapshot_receipt(restored, cut), expected)
            self.assertEqual(image(sealed), retained)

            # A later source snapshot with matching rows and receipts, but
            # unjournaled drift on both roles, is not a valid checkpoint.
            drift(live, delivery)
            invalid_capture = root / "invalid-capture"
            with self.assertRaisesRegex(ValueError, "restored split history differs"):
                if coordinated:
                    prepared.checkpoint_set(live, invalid_capture, NATIVE, initialized=False, verifier=verifier)
                else:
                    paired.checkpoint_split(live, invalid_capture)
            self.no_publication(root, invalid_capture)

            # Even a newly self-consistent byte seal cannot establish that
            # the retained transition history reaches the original seed.
            corrupt = root / "corrupt-seal"
            shutil.copytree(sealed, corrupt)
            drift(corrupt, delivery)
            if coordinated:
                selected = prepared.record(corrupt, cut, NATIVE, False, receipt=True)
                (corrupt / prepared.RECEIPT).write_bytes(paired.encoded(selected))
                self.assertEqual(prepared.checked_record(corrupt, selected)[0], cut)
            else:
                selected = paired.snapshot_receipt(corrupt, cut)
                (corrupt / paired.RECEIPT).write_bytes(paired.encoded(selected))
                self.assertEqual(paired.checked_snapshot(corrupt, cut), selected)
            corrupt_before = image(corrupt)
            invalid_restore = root / "invalid-restore"
            with self.assertRaisesRegex(ValueError, "restored split history differs"):
                if coordinated:
                    prepared.restore_set(corrupt, invalid_restore, selected, verifier=verifier)
                else:
                    paired.restore_split(corrupt, invalid_restore, cut)
            self.no_publication(root, invalid_restore)
            self.assertEqual(image(corrupt), corrupt_before)
            self.assertEqual(image(sealed), retained)
            self.assertEqual(callbacks, [cut, cut] if coordinated else [])

    def test_paired_checkpoint_and_restore(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal):
                self.exercise(journal, False)

    def test_coordinated_checkpoint_and_restore(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal):
                self.exercise(journal, True)


if __name__ == "__main__":
    unittest.main()
