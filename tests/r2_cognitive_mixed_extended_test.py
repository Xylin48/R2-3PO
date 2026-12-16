"""Regression for the mixed adoption workload's native writer contract."""
from contextlib import closing
import io
from pathlib import Path
import queue
import sqlite3
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import r2_cognitive_mixed_extended as mixed
from r2_cognitive_native_writer import NativeWrite, append_native


class MixedNativeWriterTest(unittest.TestCase):
    def test_real_native_writer_returns_receipt_not_tuple(self):
        with tempfile.TemporaryDirectory() as temporary:
            workspace = Path(temporary)
            (workspace / "R2").mkdir()
            native = workspace / "R2/r2_memory.db"
            with closing(sqlite3.connect(native)) as db, db:
                db.executescript("""CREATE TABLE r2_log_events(
                    id INTEGER PRIMARY KEY, utc_time TEXT, local_time TEXT,
                    monotonic_ms INTEGER, category TEXT, event_type TEXT,
                    summary TEXT, details TEXT, source TEXT);
                    CREATE TABLE r2_log_conversations(
                    event_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id),
                    user_text TEXT, assistant_text TEXT);""")
            log = workspace / "foreground.log"
            log.touch()
            completed = queue.Queue()
            model = SimpleNamespace(REPLY="scripted foreground reply")

            def append(work, first, count):
                receipt = append_native(work, "appended", first, count)
                completed.put(receipt)
                return receipt

            def wait(process, path, condition):
                completed.get(timeout=5)
                with path.open("a", encoding="utf-8") as stream:
                    stream.write("R2-3PO: " + model.REPLY + "\n")
                self.assertTrue(condition())

            cohorts, markers = {"appended": set()}, set()
            process = SimpleNamespace(stdin=io.StringIO())
            with (patch.object(mixed, "fixture", model),
                  patch.object(mixed, "timed_append", side_effect=append),
                  patch.object(mixed, "await_condition", side_effect=wait)):
                self.assertEqual(mixed.talk_while_appending(
                    process, log, workspace, cohorts, markers, 0, 2, 0), 2)
            self.assertEqual(cohorts["appended"], {1, 2})
            self.assertEqual(len(markers), 2)
            with closing(sqlite3.connect(native)) as db:
                self.assertEqual(db.execute("SELECT event_id,user_text,assistant_text "
                    "FROM r2_log_conversations ORDER BY event_id").fetchall(), [
                        (1, "Mixed workload appended observation 00000000.", "Recorded observation."),
                        (2, "Mixed workload appended observation 00000001.", "Recorded observation.")])

    def test_offered_but_not_acquired_during_reply_is_not_overlap(self):
        clock = iter((1.0, 2.0, 3.0))  # origin, send, reply observation
        receipt = NativeWrite(frozenset({1}), 2.1, 3.1, 4.0)
        process = SimpleNamespace(stdin=io.StringIO())
        with (patch.object(mixed, "time", SimpleNamespace(monotonic=lambda: next(clock))),
              patch.object(mixed, "timed_append", return_value=receipt),
              patch.object(mixed, "await_condition")):
            with self.assertRaisesRegex(AssertionError, "No acquired native write transaction"):
                mixed.talk_while_appending(process, Path("unused"), Path("unused"),
                                           {"appended": set()}, set(), 0, 1, 0)


if __name__ == "__main__":
    unittest.main()
