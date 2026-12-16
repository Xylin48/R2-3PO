"""Scoped restart-helper regressions with real SQLite files and controlled protocol callbacks.

The actual prepared-host executable acceptance is in
r2_cognitive_prepared_host_runtime.py, not this unit test.
"""
from contextlib import closing
from pathlib import Path
import sqlite3
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import r2_cognitive_layout_fixture as layout
import r2_cognitive_projection_restart as restart


class RestartCutTests(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.base = Path(temp.name)
        self.saved = self.base / "saved"
        self.saved.mkdir()
        self.action = "original-action.txt"
        self.present = ("r2_memory.db", ".r2-cognitive-set-v1",
                        "Cognitive/workspace.db", "Cognitive/queue.db", "Cognitive/index.db")
        self.gen = b"g" * 16
        self.prior = b"p" * 32
        self.seal = b"s" * 32
        self.delivery = SimpleNamespace(binding=object())
        split = self.saved / "cognitive-prepared"
        split.mkdir()
        (self.saved / "R2").mkdir()
        for name in ("R2/r2_memory.db", "cognitive-workspace.db", "cognitive-queue.db"):
            with closing(sqlite3.connect(self.saved / name)) as db:
                db.execute("CREATE TABLE witness(id INTEGER PRIMARY KEY)")
        for name in ("R2/.r2-cognitive-set-v1", self.action, "cognitive-prepared/" + restart.MANIFEST):
            (self.saved / name).write_bytes(name.encode())
        for role in ("episodic", "knowledge"):
            with closing(sqlite3.connect(split / (role + ".db"))) as db, db:
                db.execute("CREATE TABLE ci_ref(id INTEGER PRIMARY KEY AUTOINCREMENT,generation BLOB,owner INTEGER,native_id INTEGER,"
                           "UNIQUE(generation,owner,native_id))")
                db.execute(f"CREATE TABLE {restart.GROUP}(first INTEGER PRIMARY KEY,last INTEGER,digest BLOB)")
                db.execute(f"CREATE TABLE {restart.RECEIPT}(first INTEGER PRIMARY KEY,last INTEGER,prior BLOB,digest BLOB)")
                db.execute(f"CREATE TABLE {layout.SOURCE}(id INTEGER PRIMARY KEY,after_id INTEGER,digest BLOB)")
                db.execute(f"INSERT INTO {layout.SOURCE} VALUES(1,0,?)", (self.prior,))

    def connect(self, role):
        return sqlite3.connect(self.saved / "cognitive-prepared" / (role + ".db"))

    def cursor(self, db, *_):
        return db.execute(f"SELECT after_id,digest FROM {layout.SOURCE} WHERE id=1").fetchone()

    def head(self, db, *_):
        return db.execute(f"SELECT coalesce(max(last),0) FROM {restart.GROUP}").fetchone()[0]

    def read_group(self, db, binding, after):
        row = db.execute(f"SELECT first,last,digest FROM {restart.GROUP} WHERE first=?", (after+1,)).fetchone()
        return SimpleNamespace(first=row[0], last=row[1], digest=row[2]) if row else None

    def current_target(self, source, target, delivery, cut):
        if self.cursor(target) != cut or source.execute("SELECT * FROM ci_ref ORDER BY id").fetchall() != target.execute("SELECT * FROM ci_ref ORDER BY id").fetchall():
            raise ValueError("controlled target row mismatch")

    def protocol(self):
        # Real SQL observations; controlled protocol writes. This does not
        # stand in for the original C or Python group transaction owners.
        return patch.multiple(layout, load_manifest=lambda _: self.delivery,
                              source_cursor=self.cursor, target_cursor=self.cursor,
                              group_head_tx=self.head, read_group_tx=self.read_group,
                              require_current_target=self.current_target)

    def write_group(self, source, target, delivery, mutate):
        with source:
            mutate(source)
            source.execute(f"INSERT INTO {restart.GROUP} VALUES(1,2,?)", (self.seal,))
        return SimpleNamespace(first=1, last=2, digest=self.seal)

    def project(self, source, target, delivery):
        group = self.read_group(source, None, 0)
        with target:
            target.executemany("INSERT INTO ci_ref VALUES(?,?,?,?)", source.execute("SELECT * FROM ci_ref"))
            target.execute(f"INSERT INTO {restart.RECEIPT} VALUES(1,2,?,?)", (self.prior, self.seal))
            target.execute(f"UPDATE {layout.SOURCE} SET after_id=2,digest=?", (self.seal,))
        return group

    def stage(self, cut):
        with self.protocol(), patch.multiple(restart, load_manifest=lambda _: self.delivery,
                                            write_reference_group=self.write_group, project_next=self.project):
            return restart.stage_native_references(self.saved, self.gen, {17, 19}, cut)

    def acknowledge(self):
        with closing(self.connect("episodic")) as source, source:
            source.execute(f"UPDATE {layout.SOURCE} SET after_id=2,digest=?", (self.seal,))

    def test_source_only_restore_and_destination_replay(self):
        expected = self.stage("source-committed")
        self.assertFalse(layout.projection_quiet(self.saved))
        target = self.base / "restored"
        image = restart.restore_stopped_cut(self.saved, target, self.present, self.action)
        self.assertEqual(restart.stopped_cut_files(target, self.present, self.action), image)
        with self.protocol():
            self.assertEqual(restart.check_restart_group(target, expected, recovered=False)["applied"], 0)
            with self.assertRaises(ValueError):
                restart.check_restart_group(target, expected, recovered=True)
        with closing(self.connect("episodic")) as source, closing(self.connect("knowledge")) as target_db:
            self.project(source, target_db, self.delivery)
        self.acknowledge()
        with self.protocol():
            self.assertEqual(restart.check_restart_group(self.saved, expected, recovered=True)["acknowledged"], 2)
        self.assertTrue(layout.projection_quiet(self.saved))
        self.assertEqual(restart.stopped_cut_files(target, self.present, self.action), image)

    def test_destination_commit_without_ack_is_not_completion(self):
        expected = self.stage("destination-committed")
        with self.protocol():
            self.assertEqual(restart.check_restart_group(self.saved, expected, recovered=False)["applied"], 2)
            with self.assertRaises(ValueError):
                layout.projection_receipt(self.saved, require_current=True)
        with self.protocol():
            self.assertFalse(layout.projection_receipt(self.saved, verify_current_rows=True)["current_rows_verified"])
        self.acknowledge()
        with self.protocol():
            self.assertEqual(restart.check_restart_group(self.saved, expected, recovered=True)["acknowledged"], 2)
            self.assertTrue(layout.projection_receipt(self.saved, verify_current_rows=True)["current_rows_verified"])
        with closing(self.connect("knowledge")) as db, db:
            db.execute(f"UPDATE {restart.RECEIPT} SET digest=zeroblob(32)")
        with self.protocol(), self.assertRaisesRegex(ValueError, "receipt lost"):
            restart.check_restart_group(self.saved, expected, recovered=True)

    def test_equal_cursor_not_equal_rows(self):
        expected = self.stage("destination-committed")
        self.acknowledge()
        with closing(self.connect("knowledge")) as db, db:
            db.execute("INSERT INTO ci_ref(generation,owner,native_id) VALUES(?,2,999)", (self.gen,))
        with self.protocol():
            self.assertEqual(layout.projection_receipt(self.saved)["acknowledged"], 2)
            with self.assertRaisesRegex(ValueError, "row mismatch"):
                layout.projection_receipt(self.saved, verify_current_rows=True)
            with self.assertRaisesRegex(ValueError, "row mismatch"):
                restart.check_restart_group(self.saved, expected, recovered=True)

    def test_refuse_nonstandalone_or_existing_target(self):
        path = self.saved / "cognitive-queue.db-wal"
        path.write_bytes(b"unsealed")
        with self.assertRaisesRegex(ValueError, "not standalone"):
            restart.restore_stopped_cut(self.saved, self.base / "restored", self.present, self.action)
        path.unlink()
        existing = self.base / "existing"
        existing.mkdir()
        with self.assertRaisesRegex(ValueError, "new independent workspace"):
            restart.restore_stopped_cut(self.saved, existing, self.present, self.action)


if __name__ == "__main__":
    unittest.main()
