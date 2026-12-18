"""Detached readback of original Life Log conversation identity boundaries."""
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import unittest

from r2_cognitive_native_conversation_receipt import (
    native_conversation_receipt as receipt, preserve_conversation_receipt as preserve,
    require_complete_archive,
)

# The four relevant CREATE TABLE contracts from baseline and candidate Log.c.
SCHEMA = """
CREATE TABLE IF NOT EXISTS r2_log_sessions (
 id INTEGER PRIMARY KEY AUTOINCREMENT,
 started_utc TEXT NOT NULL,
 started_local TEXT NOT NULL,
 ended_utc TEXT,
 ended_local TEXT,
 start_monotonic_ms INTEGER NOT NULL,
 end_monotonic_ms INTEGER,
 process_id INTEGER NOT NULL,
 end_reason TEXT
);
CREATE TABLE IF NOT EXISTS r2_log_events (
 id INTEGER PRIMARY KEY AUTOINCREMENT,
 utc_time TEXT NOT NULL,
 local_time TEXT NOT NULL,
 monotonic_ms INTEGER NOT NULL,
 session_id INTEGER,
 category TEXT NOT NULL,
 event_type TEXT NOT NULL,
 summary TEXT NOT NULL,
 details TEXT,
 source TEXT,
 related_event_id INTEGER,
 memory_saved INTEGER NOT NULL DEFAULT 0,
 FOREIGN KEY(session_id) REFERENCES r2_log_sessions(id),
 FOREIGN KEY(related_event_id) REFERENCES r2_log_events(id)
);
CREATE TABLE IF NOT EXISTS r2_log_conversations (
 id INTEGER PRIMARY KEY AUTOINCREMENT,
 event_id INTEGER NOT NULL UNIQUE,
 user_text TEXT NOT NULL,
 assistant_text TEXT NOT NULL,
 FOREIGN KEY(event_id) REFERENCES r2_log_events(id)
);
CREATE TABLE IF NOT EXISTS r2_log_pending_conversations (
 event_id INTEGER PRIMARY KEY REFERENCES r2_log_events(id),
 user_text TEXT NOT NULL, assistant_text TEXT NOT NULL
);
"""


class ConversationReceiptTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / "R2").mkdir()
        self.path = self.root / "R2/r2_memory.db"
        with closing(sqlite3.connect(self.path)) as db, db:
            db.executescript(SCHEMA)
        self.event(1, archived=True)

    def sql(self, statement, values=()):
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute(statement, values)

    def event(self, number, *, archived):
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("INSERT INTO r2_log_events(id,utc_time,local_time,monotonic_ms,category,event_type,summary,details,source) "
                       "VALUES(?,'utc','local',5,'conversation','conversation_turn','summary',?,'r2_talk')",
                       (number, "exact\0details"))
            if archived:
                db.execute("INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) VALUES(?,?,?)",
                           (number, "user\0text", "assistant"))
            else:
                db.execute("INSERT INTO r2_log_pending_conversations VALUES(?,?,?)",
                           (number, "user\0text", "assistant"))

    def publish(self, event):
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) "
                       "SELECT event_id,user_text,assistant_text FROM r2_log_pending_conversations WHERE event_id=?",
                       (event,))
            db.execute("DELETE FROM r2_log_pending_conversations WHERE event_id=?", (event,))

    def test_exact_pending_archive_progress_in_delete_and_wal(self):
        self.event(2, archived=False)
        original = receipt(self.root)
        self.assertIsNone(original["records"][1]["archive_id"])
        for journal in ("DELETE", "WAL"):
            with self.subTest(journal=journal), closing(sqlite3.connect(self.path)) as db:
                self.assertEqual(db.execute(f"PRAGMA journal_mode={journal}").fetchone(), (journal.lower(),))
                self.assertEqual(receipt(self.root), original)
        self.publish(2)
        self.sql("UPDATE r2_log_events SET memory_saved=1 WHERE id=1")
        self.event(3, archived=True)
        now = receipt(self.root)
        preserve(original, now, "upgrade")
        self.assertEqual([r["archive_id"] for r in now["records"]], [1, 2, 3])
        self.assertEqual(now["records"][0]["memory_saved"], 1)

    def test_stopped_inventory_rejects_pending_only_but_preserves_published_replay(self):
        self.event(2, archived=False)
        with self.assertRaisesRegex(ValueError, "stopped native archive inventory differs"):
            require_complete_archive(receipt(self.root), {1}, "stopped")
        self.publish(2)
        require_complete_archive(receipt(self.root), {1, 2}, "stopped")
        self.sql("INSERT INTO r2_log_pending_conversations "
                 "SELECT event_id,user_text,assistant_text FROM r2_log_conversations WHERE event_id=2")
        require_complete_archive(receipt(self.root), {1, 2}, "stopped")
        with self.assertRaisesRegex(ValueError, "stopped native archive inventory differs"):
            require_complete_archive(receipt(self.root), {1, 2, 3}, "stopped")

    def test_replaced_archive_id_with_same_event_and_text_refused(self):
        before = receipt(self.root)
        self.sql("UPDATE r2_log_conversations SET id=9 WHERE event_id=1")
        self.sql("UPDATE sqlite_sequence SET seq=9 WHERE name='r2_log_conversations'")
        with self.assertRaisesRegex(ValueError, "archive identity changed"):
            preserve(before, receipt(self.root), "rollback")

    def test_exact_metadata_and_text_suffix_changes_refused(self):
        before = receipt(self.root)
        self.sql("UPDATE r2_log_events SET details=? WHERE id=1", ("exact\0changed",))
        with self.assertRaisesRegex(ValueError, "evidence lost or changed"):
            preserve(before, receipt(self.root), "rollback")
        self.sql("UPDATE r2_log_events SET details=? WHERE id=1", ("exact\0details",))
        self.sql("UPDATE r2_log_conversations SET user_text=? WHERE event_id=1", ("user\0changed",))
        with self.assertRaisesRegex(ValueError, "evidence lost or changed"):
            preserve(before, receipt(self.root), "rollback")

    def test_missing_pending_and_regressed_memory_saved_refused(self):
        self.event(2, archived=False)
        self.sql("UPDATE r2_log_events SET memory_saved=1 WHERE id=1")
        before = receipt(self.root)
        self.sql("UPDATE r2_log_events SET memory_saved=0 WHERE id=1")
        with self.assertRaisesRegex(ValueError, "evidence lost or changed"):
            preserve(before, receipt(self.root), "rollback")
        self.sql("UPDATE r2_log_events SET memory_saved=1 WHERE id=1")
        self.sql("DELETE FROM r2_log_pending_conversations WHERE event_id=2")
        with self.assertRaisesRegex(ValueError, "event lacks pending or archived evidence"):
            receipt(self.root)

    def test_allocation_high_water_and_reuse_refused(self):
        self.sql("UPDATE sqlite_sequence SET seq=20 WHERE name='r2_log_events'")
        self.sql("UPDATE sqlite_sequence SET seq=20 WHERE name='r2_log_conversations'")
        before = receipt(self.root)
        self.sql("UPDATE sqlite_sequence SET seq=10 WHERE name='r2_log_events'")
        with self.assertRaisesRegex(ValueError, "sequence regressed"):
            preserve(before, receipt(self.root), "rollback")
        self.sql("UPDATE sqlite_sequence SET seq=20 WHERE name='r2_log_events'")
        self.event(4, archived=True)
        with self.assertRaisesRegex(ValueError, "reused prior event allocation"):
            preserve(before, receipt(self.root), "rollback")
        self.sql("UPDATE r2_log_events SET id=21 WHERE id=4")
        self.sql("UPDATE r2_log_conversations SET event_id=21,id=4 WHERE event_id=4")
        self.sql("UPDATE sqlite_sequence SET seq=21 WHERE name='r2_log_events'")
        with self.assertRaisesRegex(ValueError, "reused prior archive allocation"):
            preserve(before, receipt(self.root), "rollback")

    def test_orphans_and_conflicting_pending_archive_refused(self):
        self.sql("INSERT INTO r2_log_pending_conversations VALUES(1,'wrong','assistant')")
        with self.assertRaisesRegex(ValueError, "pending and archived"):
            receipt(self.root)
        self.sql("DELETE FROM r2_log_pending_conversations")
        self.sql("INSERT INTO r2_log_pending_conversations VALUES(999,'user','assistant')")
        with self.assertRaisesRegex(ValueError, "invalid native conversation row"):
            receipt(self.root)

    def test_exact_already_published_pending_replay_and_missing_both_payloads(self):
        self.sql("INSERT INTO r2_log_pending_conversations "
                 "SELECT event_id,user_text,assistant_text FROM r2_log_conversations WHERE event_id=1")
        before = receipt(self.root)
        self.assertTrue(before["records"][0]["pending"])
        self.assertEqual(before["records"][0]["archive_id"], 1)
        self.sql("DELETE FROM r2_log_pending_conversations WHERE event_id=1")
        preserve(before, receipt(self.root), "acknowledge")
        self.sql("DELETE FROM r2_log_conversations WHERE event_id=1")
        with self.assertRaisesRegex(ValueError, "event lacks pending or archived evidence"):
            receipt(self.root)

    def test_missing_owner_and_sequence_below_actual_id_refused(self):
        self.sql("UPDATE sqlite_sequence SET seq=0 WHERE name='r2_log_conversations'")
        with self.assertRaisesRegex(ValueError, "allocation sequence below"):
            receipt(self.root)
        self.path.unlink()
        with self.assertRaisesRegex(ValueError, "existing regular fixture"):
            receipt(self.root)
        self.assertFalse(self.path.exists())


if __name__ == "__main__":
    unittest.main()
