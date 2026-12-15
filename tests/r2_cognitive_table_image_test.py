"""Real SQLite coverage for complete typed checkpoint images and journal matching.

These are detached component checks, not completed original C continuation cases.
"""
from contextlib import closing
import hashlib
from pathlib import Path
import shutil
import sqlite3
import tempfile
import unittest

from r2_cognitive_table_image import logical_image, configure_journal, require_journal


class TableImageTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="r2-table-image-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.path = self.root / "fixture.db"

    def sql(self, statement, parameters=()):
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute(statement, parameters)

    def dump(self):
        with closing(sqlite3.connect(self.path)) as db:
            return tuple(db.iterdump())

    def test_hidden_rowids_and_embedded_nul_text_are_not_dump_equivalent(self):
        self.sql("CREATE TABLE evidence(payload)")
        self.sql("INSERT INTO evidence(rowid,payload) VALUES(7,?)", ("same\0one",))
        dump, before = self.dump(), logical_image(self.path)
        self.sql("UPDATE evidence SET rowid=8")
        self.assertEqual(self.dump(), dump)
        moved = logical_image(self.path)
        self.assertNotEqual(before, moved)
        self.sql("UPDATE evidence SET payload=?", ("same\0two",))
        self.assertEqual(self.dump(), dump)
        self.assertNotEqual(moved, logical_image(self.path))

    def test_storage_classes_duplicates_and_generated_values_are_preserved(self):
        self.sql("CREATE TABLE evidence(value,computed GENERATED ALWAYS AS (typeof(value)) STORED)")
        self.sql("INSERT INTO evidence VALUES(?)", (1,))
        self.sql("INSERT INTO evidence VALUES(?)", (1,))
        before = logical_image(self.path)
        self.sql("UPDATE evidence SET value=? WHERE rowid=1", (1.0,))
        typed = logical_image(self.path)
        self.assertNotEqual(before, typed)
        self.sql("DELETE FROM evidence WHERE rowid=2")
        self.assertNotEqual(typed, logical_image(self.path))
        self.sql("CREATE TABLE keys(a TEXT,b INTEGER,c BLOB,PRIMARY KEY(a,b)) WITHOUT ROWID")
        self.sql("INSERT INTO keys VALUES('b',2,?)", (b"\0\xff",))
        self.sql("INSERT INTO keys VALUES('a',1,?)", (b"\xff\0",))
        image = logical_image(self.path)
        target = self.root / "backup.db"
        with closing(sqlite3.connect(self.path)) as src, closing(sqlite3.connect(target)) as dst:
            src.backup(dst)
        self.assertEqual(logical_image(target), image)

    def test_metadata_sequences_and_trigger_creation_order(self):
        self.sql("CREATE TABLE events(id INTEGER PRIMARY KEY AUTOINCREMENT,payload)")
        self.sql("INSERT INTO events(payload) VALUES('retained')")
        self.sql("CREATE TRIGGER first AFTER INSERT ON events BEGIN SELECT 1; END")
        self.sql("CREATE TRIGGER second AFTER INSERT ON events BEGIN SELECT 2; END")
        before = logical_image(self.path)
        self.sql("UPDATE sqlite_sequence SET seq=99 WHERE name='events'")
        sequence = logical_image(self.path)
        self.assertNotEqual(before, sequence)
        self.sql("PRAGMA user_version=7")
        version = logical_image(self.path)
        self.assertNotEqual(sequence, version)
        self.sql("PRAGMA application_id=1234")
        app = logical_image(self.path)
        self.assertNotEqual(version, app)
        self.sql("DROP TRIGGER first")
        self.sql("CREATE TRIGGER first AFTER INSERT ON events BEGIN SELECT 1; END")
        self.assertNotEqual(app, logical_image(self.path))

    def test_standalone_restore_continues_in_the_actual_selected_mode(self):
        names = ("workspace.db", "queue.db", "episodic.db", "knowledge.db",
                 "native/r2_memory.db", "native/r2_reality.db", "native/r2_fridge.db",
                 "native/r2_rewards.db", "native/r2_addictions.db")
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal):
                base = self.root / journal
                live, sealed, restored = (base / part for part in ("live", "sealed", "restored"))
                for root in (live, sealed, restored):
                    (root / "native").mkdir(parents=True)
                for index, name in enumerate(names):
                    with closing(sqlite3.connect(live / name)) as db, db:
                        db.execute("CREATE TABLE evidence(payload)")
                        db.execute("INSERT INTO evidence(rowid,payload) VALUES(?,?)",
                                   (index + 3, f"payload\0{index}"))
                configure_journal(live, names, journal)
                require_journal(live, names, journal)
                original = {name: logical_image(live / name) for name in names}
                for name in names:
                    # The standalone snapshot policy intentionally uses DELETE.
                    with (closing(sqlite3.connect((live / name).as_uri() + "?mode=ro", uri=True)) as src,
                          closing(sqlite3.connect(sealed / name)) as dst):
                        src.backup(dst)
                        self.assertEqual(dst.execute("PRAGMA journal_mode=DELETE").fetchone(), ("delete",))
                    shutil.copyfile(sealed / name, restored / name)
                hashes = {name: hashlib.sha256((sealed / name).read_bytes()).digest() for name in names}
                if journal == "WAL":
                    with self.assertRaisesRegex(ValueError, "actual continuation journal mode differs"):
                        require_journal(restored, names, journal)
                configure_journal(restored, names, journal)
                require_journal(restored, names, journal)
                require_journal(live, names, journal)
                self.assertEqual({name: logical_image(restored / name) for name in names}, original)
                self.assertEqual({name: hashlib.sha256((sealed / name).read_bytes()).digest()
                                  for name in names}, hashes)
                require_journal(sealed, names, "DELETE")

    def test_missing_or_symlinked_continuation_file_is_not_created_or_followed(self):
        with self.assertRaisesRegex(ValueError, "existing regular database"):
            configure_journal(self.root, ("missing.db",), "WAL")
        self.assertFalse((self.root / "missing.db").exists())
        self.sql("CREATE TABLE evidence(payload)")
        link = self.root / "linked.db"
        link.symlink_to(self.path)
        with self.assertRaisesRegex(ValueError, "existing regular database"):
            configure_journal(self.root, (link.name,), "WAL")
        with self.assertRaisesRegex(ValueError, "regular detached database"):
            logical_image(link)
        require_journal(self.root, (self.path.name,), "DELETE")

    def test_unknown_internal_catalog_is_not_silently_omitted(self):
        self.sql("CREATE TABLE evidence(payload)")
        self.sql("CREATE INDEX evidence_index ON evidence(payload)")
        self.sql("INSERT INTO evidence VALUES('retained')")
        self.sql("ANALYZE")
        with self.assertRaisesRegex(ValueError, "unsupported internal logical-image catalog"):
            logical_image(self.path)


if __name__ == "__main__":
    unittest.main()
