"""The relocated restore driver must append two equal-text, distinct native turns."""
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import unittest

from r2_cognitive_native_writer import append_native


class RestorePendingTest(unittest.TestCase):
    def test_duplicate_text_distinct_native_rows(self):
        with tempfile.TemporaryDirectory() as directory:
            workspace = Path(directory)
            (workspace / "R2").mkdir()
            path = workspace / "R2/r2_memory.db"
            with closing(sqlite3.connect(path)) as db, db:
                db.executescript("""CREATE TABLE r2_log_events(
                    id INTEGER PRIMARY KEY AUTOINCREMENT, utc_time TEXT, local_time TEXT,
                    monotonic_ms INTEGER, category TEXT, event_type TEXT, summary TEXT,
                    details TEXT, source TEXT);
                    CREATE TABLE r2_log_conversations(
                    id INTEGER PRIMARY KEY AUTOINCREMENT, event_id INTEGER UNIQUE REFERENCES r2_log_events(id),
                    user_text TEXT, assistant_text TEXT);""")
                db.execute("INSERT INTO r2_log_events(id,category) VALUES (8,'prior')")
            first = append_native(workspace, "detached-pending", 0, 1)
            second = append_native(workspace, "detached-pending", 0, 1)
            self.assertEqual(first.ids, {9})
            self.assertEqual(second.ids, {10})
            with closing(sqlite3.connect(path)) as db:
                rows = db.execute("SELECT event_id,user_text,assistant_text FROM r2_log_conversations ORDER BY event_id").fetchall()
                self.assertEqual(rows, [(i, "Mixed workload detached-pending observation 00000000.",
                                         "Recorded observation.") for i in (9, 10)])
                self.assertEqual(db.execute("SELECT category FROM r2_log_events WHERE id=8").fetchone(), ("prior",))
                self.assertEqual(db.execute("PRAGMA foreign_key_check").fetchall(), [])
            with self.assertRaises(ValueError):
                append_native(workspace, "unexpected-cohort", 0, 1)


if __name__ == "__main__":
    unittest.main()
