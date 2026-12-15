"""Real SQLite writer contention and transaction-receipt component checks."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

from r2_cognitive_native_writer import append_native, summarize_writes, NativeWrite


class NativeWriterTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / "R2").mkdir()
        self.path = self.root / "R2/r2_memory.db"
        with closing(sqlite3.connect(self.path)) as db, db:
            db.executescript("""
                CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY,
                    utc_time,local_time,monotonic_ms,category,event_type,
                    summary,details,source);
                CREATE TABLE r2_log_conversations(event_id INTEGER PRIMARY KEY,
                    user_text,assistant_text);
            """)

    def test_lock_wait_is_not_an_acquired_concurrent_transaction(self):
        real_connect = sqlite3.connect
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal):
                connected = threading.Event()
                origin = time.monotonic()
                with closing(real_connect(self.path)) as blocker:
                    self.assertEqual(blocker.execute(f"PRAGMA journal_mode={journal}").fetchone(),
                                     (journal.lower(),))
                    blocker.execute("BEGIN IMMEDIATE")

                    def connect(*args, **kwargs):
                        db = real_connect(*args, **kwargs)
                        connected.set()
                        return db

                    with ThreadPoolExecutor(max_workers=1) as executor:
                        with patch("r2_cognitive_native_writer.sqlite3.connect", side_effect=connect):
                            future = executor.submit(append_native, self.root, "appended", 0, 2)
                            try:
                                self.assertTrue(connected.wait(5))
                                sent = time.monotonic()
                                # A foreground window while the other connection
                                # still owns the write lock cannot count as acquired.
                                reply = time.monotonic()
                                self.assertFalse(future.done())
                            finally:
                                blocker.rollback()
                            write = future.result(timeout=12)
                    self.assertLessEqual(write.offered, sent)
                    self.assertGreaterEqual(write.acquired, reply)
                    result = summarize_writes([write], [(sent, reply)], origin)
                    self.assertEqual(result["offers_overlapping_foreground"], 1)
                    self.assertEqual(result["transactions_overlapping_foreground"], 0)
                    self.assertEqual(result["rows"], 2)
                    result = summarize_writes([write], [(write.acquired, write.committed + .01)], origin)
                    self.assertEqual(result["transactions_overlapping_foreground"], 1)

    def test_append_preserves_exact_payload_and_rolls_back_whole_batch(self):
        first = append_native(self.root, "historical", 12, 2)
        with closing(sqlite3.connect(self.path)) as db, db:
            expected = [(event, f"Mixed workload historical observation {i:08d}.",
                         "Recorded observation.") for event, i in zip(sorted(first.ids), (12, 13))]
            self.assertEqual(db.execute("SELECT * FROM r2_log_conversations ORDER BY event_id").fetchall(),
                             expected)
            db.execute("""CREATE TRIGGER reject_second BEFORE INSERT ON r2_log_conversations
                        WHEN NEW.user_text LIKE '%00000001.'
                        BEGIN SELECT RAISE(ABORT,'reject second'); END""")
        with self.assertRaisesRegex(sqlite3.IntegrityError, "reject second"):
            append_native(self.root, "appended", 0, 2)
        with closing(sqlite3.connect(self.path)) as db:
            self.assertEqual(db.execute("SELECT count(*) FROM r2_log_events").fetchone(), (2,))
            self.assertEqual(db.execute("SELECT * FROM r2_log_conversations ORDER BY event_id").fetchall(),
                             expected)

    def test_missing_owner_is_never_created(self):
        self.path.unlink()
        with self.assertRaises(sqlite3.OperationalError):
            append_native(self.root, "appended", 0, 1)
        self.assertFalse(self.path.exists())

    def test_duplicate_or_invalid_windows_refused(self):
        write = NativeWrite(frozenset({1}), 2, 3, 4)
        with self.assertRaises(ValueError):
            summarize_writes([write, write], [], 1)
        with self.assertRaises(ValueError):
            summarize_writes([NativeWrite(frozenset({1}), 3, 2, 4)], [], 1)
        with self.assertRaises(ValueError):
            summarize_writes([write], [], 3)


    def test_zero_duration_is_not_overlap_and_nonfinite_windows_refused(self):
        write = NativeWrite(frozenset({1}), 2, 3, 3)
        self.assertEqual(summarize_writes([write], [(2.5, 3.5)], 1)
                         ["transactions_overlapping_foreground"], 0)
        write = NativeWrite(frozenset({1}), 2, 3, 4)
        self.assertEqual(summarize_writes([write], [(3.5, 3.5)], 1)
                         ["transactions_overlapping_foreground"], 0)
        for windows in ([(4, 3)], [(2, float("inf"))], [(0, 2)]):
            with self.assertRaisesRegex(ValueError, "foreground observation"):
                summarize_writes([write], windows, 1)
        with self.assertRaises(ValueError):
            summarize_writes([NativeWrite(frozenset({1}), 2, 3, float("inf"))], [], 1)



if __name__ == "__main__":
    unittest.main()
