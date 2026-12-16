"""Real SQLite connection contract, not a prepared-host acceptance run."""
from contextlib import closing
import hashlib
from pathlib import Path
import sqlite3
import tempfile
import unittest

from r2_cognitive_compatibility_common import ro, projection_ro


class ProjectionReaderTests(unittest.TestCase):
    def check_journal(self, journal):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "owner.db"
            with closing(sqlite3.connect(path)) as writer:
                self.assertEqual(writer.execute("PRAGMA journal_mode=" + journal).fetchone()[0], journal.lower())
                writer.execute("CREATE TABLE original(id INTEGER PRIMARY KEY)")
                writer.execute("INSERT INTO original VALUES(1)")
                writer.commit()
            before = hashlib.sha256(path.read_bytes()).hexdigest()
            with closing(ro(path)) as original:
                self.assertEqual(original.execute("PRAGMA foreign_keys").fetchone(), (0,))
            with closing(projection_ro(path)) as reader:
                for setting in ("foreign_keys", "recursive_triggers", "query_only"):
                    self.assertEqual(reader.execute("PRAGMA " + setting).fetchone(), (1,))
                reader.execute("BEGIN")
                self.assertEqual(reader.execute("SELECT id FROM original").fetchall(), [(1,)])
                self.assertEqual(reader.execute("PRAGMA quick_check(1)").fetchone(), ("ok",))
                self.assertEqual(reader.execute("PRAGMA foreign_key_check").fetchall(), [])
                with self.assertRaises(sqlite3.OperationalError):
                    reader.execute("DELETE FROM original")
            self.assertEqual(hashlib.sha256(path.read_bytes()).hexdigest(), before)

    def test_delete_reader_contract(self):
        self.check_journal("DELETE")

    def test_wal_reader_contract(self):
        self.check_journal("WAL")


if __name__ == "__main__":
    unittest.main()
