"""Real stopped SQLite files; no original C restoration acceptance claimed."""
from contextlib import closing
from pathlib import Path
import shutil
import sqlite3
import tempfile
import unittest

from r2_cognitive_continuation_receipt import continuation_receipt
from r2_cognitive_layout_outcome import native_input_receipt
from r2_cognitive_table_image import configure_journal, logical_image


class ContinuationReceiptTests(unittest.TestCase):
    roles = ("workspace.db", "queue.db", "episodic.db", "knowledge.db")
    natives = ("native/memory.db", "native/reality.db")
    markers = ("placement.json", "native/witness")

    def fixture(self, root, journal):
        (root / "native").mkdir(parents=True)
        for name in (*self.roles, *self.natives):
            with closing(sqlite3.connect(root / name)) as db:
                db.execute("CREATE TABLE t(id INTEGER PRIMARY KEY, payload BLOB)")
                db.execute("INSERT INTO t VALUES(1, x'0001')")
                db.commit()
        for name in self.markers:
            (root / name).write_bytes(name.encode())
        configure_journal(root, (*self.roles, *self.natives), journal)

    def observe(self, root, journal, prior=None):
        return continuation_receipt(root, self.roles, self.natives, self.markers, journal, prior)

    def test_independent_copies_and_legal_derived_progress(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), tempfile.TemporaryDirectory() as directory:
                a, b = (Path(directory) / name for name in ("live", "restored"))
                self.fixture(a, journal)
                shutil.copytree(a, b)
                first, second = self.observe(a, journal), self.observe(b, journal)
                self.assertNotEqual(first["identities"], second["identities"])
                for name in (*self.roles, *self.natives):
                    self.assertEqual(logical_image(a / name), logical_image(b / name))
                for root, prior in ((a, first), (b, second)):
                    with closing(sqlite3.connect(root / "workspace.db")) as db:
                        db.execute("UPDATE t SET payload=x'0002'")
                        db.commit()
                    final = self.observe(root, journal, prior)
                    self.assertEqual(final["identities"], prior["identities"])
                    self.assertEqual(final["markers"], prior["markers"])
                self.assertEqual(logical_image(a / "workspace.db"), logical_image(b / "workspace.db"))

    def test_logically_identical_file_replacement_is_not_continuity(self):
        for name in (*self.roles, *self.natives, *self.markers):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                self.fixture(root, "DELETE")
                prior = self.observe(root, "DELETE")
                path = root / name
                copy = path.with_suffix(".replacement")
                shutil.copyfile(path, copy)
                if name not in self.markers:
                    self.assertEqual(logical_image(path), logical_image(copy))
                else:
                    self.assertEqual(path.read_bytes(), copy.read_bytes())
                copy.replace(path)
                with self.assertRaisesRegex(ValueError, "identity or inventory changed"):
                    self.observe(root, "DELETE", prior)

    def test_same_inode_native_and_marker_changes_refused(self):
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                self.fixture(root, journal)
                prior = self.observe(root, journal)
                marker = root / self.markers[0]
                original = marker.read_bytes()
                marker.write_bytes(b"changed")
                with self.assertRaisesRegex(ValueError, "marker bytes changed"):
                    self.observe(root, journal, prior)
                marker.write_bytes(original)
                with closing(sqlite3.connect(root / self.natives[0])) as db:
                    db.execute("UPDATE t SET payload=x'ff'")
                    db.commit()
                with self.assertRaisesRegex(ValueError, "native fixture identity or bytes changed"):
                    self.observe(root, journal, prior)

    def test_read_only_wal_sidecars_are_not_original_seed_seal(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.fixture(root, "WAL")
            path = root / self.natives[0]
            with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
                self.assertEqual(db.execute("SELECT count(*) FROM t").fetchone(), (1,))
            wal = Path(str(path) + "-wal")
            self.assertTrue(wal.is_file())
            self.assertEqual(wal.stat().st_size, 0)
            with self.assertRaisesRegex(ValueError, "unexpected native input sidecar"):
                native_input_receipt(path, "WAL")
            self.observe(root, "WAL")
            # A payload-bearing WAL is refused even during initial observation.
            with closing(sqlite3.connect(path)) as db:
                db.execute("PRAGMA wal_autocheckpoint=0")
                db.execute("UPDATE t SET payload=x'0002'")
                db.commit()
                self.assertGreater(wal.stat().st_size, 0)
                with self.assertRaisesRegex(ValueError, "unexpected native input sidecar"):
                    self.observe(root, "WAL")

    def test_missing_aliased_or_wrong_journal_file_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.fixture(root, "DELETE")
            prior = self.observe(root, "DELETE")
            path = root / self.roles[0]
            alias = root / "alias"
            alias.hardlink_to(path)
            with self.assertRaisesRegex(ValueError, "invalid native installation file"):
                self.observe(root, "DELETE", prior)
            alias.unlink()
            configure_journal(root, (self.roles[0],), "WAL")
            with self.assertRaisesRegex(ValueError, "journal mode differs"):
                self.observe(root, "DELETE", prior)
            path.unlink()
            with self.assertRaises(FileNotFoundError):
                self.observe(root, "DELETE", prior)


if __name__ == "__main__":
    unittest.main()
