import os
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

from r2_cognitive_resource_observation import resources, resource_delta, storage_snapshot


class ResourceTest(unittest.TestCase):
    def test_storage_accounts_main_and_sidecars_without_database_reads(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            home = root / "R2"
            home.mkdir()
            db = sqlite3.connect(home / "r2_memory.db")
            try:
                db.execute("PRAGMA journal_mode=WAL")
                db.execute("PRAGMA wal_autocheckpoint=0")
                db.execute("CREATE TABLE evidence(id INTEGER PRIMARY KEY, value BLOB)")
                db.execute("INSERT INTO evidence VALUES(1,zeroblob(20000))")
                db.commit()
                (root / "cognitive-index.db").write_bytes(b"fixture")
                (root / "unrelated.db").write_bytes(b"not an integration role")
                with patch("sqlite3.connect", side_effect=AssertionError("observer opened SQLite")):
                    live = storage_snapshot(root)
                self.assertGreater(live["sqlite_wal_bytes"], 0)
                self.assertGreater(live["sqlite_shm_bytes"], 0)
                self.assertEqual(live["cognitive_index_bytes"], 7)
                self.assertEqual(live["sqlite_bytes"], live["native_sqlite_bytes"] + 7)
                self.assertEqual(live["sqlite_bytes"], sum(live[f"sqlite_{kind}_bytes"]
                    for kind in ("main", "wal", "shm", "journal")))
                self.assertEqual(live["sqlite_files"], 4)
            finally:
                db.close()
            closed = storage_snapshot(root)
            self.assertEqual(closed["sqlite_wal_bytes"], 0)
            self.assertEqual(closed["sqlite_shm_bytes"], 0)
            self.assertEqual(closed["sqlite_files"], 2)
            self.assertLess(resource_delta(live, closed)["storage_delta_bytes"]["sqlite_wal_bytes"], 0)

    def test_proc_fields_and_unavailable_io(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            process = root / "42"
            process.mkdir()
            fields = ["0"] * 20
            fields[0], fields[7], fields[9] = "S", "29", "3"
            fields[11], fields[12], fields[19] = "90", "10", "1001"
            (process / "stat").write_text("42 (name ) with spaces) " + " ".join(fields))
            (process / "status").write_text("VmRSS:\t3000 kB\nVmHWM:\t4000 kB\nRssAnon:\t1000 kB\nThreads:\t2\n")
            initial = resources(42, root, proc_root=root, clock_ticks=100)
            self.assertEqual(initial["cpu_seconds"], 1)
            self.assertEqual(initial["major_faults"], 3)
            self.assertEqual(initial["minor_faults"], 29)
            self.assertEqual(initial["VmRSS_KiB"], 3000)
            self.assertEqual(initial["process_start_ticks"], 1001)
            self.assertFalse(initial["io_counters_available"])
            self.assertNotIn("io_write_bytes", initial)
            (process / "io").write_text("rchar: 1\nwchar: 2\nsyscr: 3\nsyscw: 4\nread_bytes: 5\nwrite_bytes: 6\ncancelled_write_bytes: -1\n")
            fields[11] = "190"
            (process / "stat").write_text("42 (name ) with spaces) " + " ".join(fields))
            later = resources(42, root, proc_root=root, clock_ticks=100)
            self.assertEqual(later["io_counters_available"], 1)
            self.assertEqual(later["io_write_bytes"], 6)
            delta = resource_delta(initial, later)["counter_delta"]
            self.assertEqual(delta["cpu_seconds"], 1)
            self.assertNotIn("io_write_bytes", delta)
            fields[0] = "Z"
            (process / "stat").write_text("42 (name) " + " ".join(fields))
            with self.assertRaisesRegex(RuntimeError, "live process"):
                resources(42, root, proc_root=root, clock_ticks=100)

    def test_interval_refuses_restart_or_regression(self):
        a = {"process_start_ticks": 1, "io_write_bytes": 10, "sqlite_bytes": 100}
        b = {"process_start_ticks": 1, "io_write_bytes": 15, "sqlite_bytes": 90}
        self.assertEqual(resource_delta(a, b), {"counter_delta": {"io_write_bytes": 5},
                         "storage_delta_bytes": {"sqlite_bytes": -10}})
        with self.assertRaisesRegex(ValueError, "regressed"):
            resource_delta(b, a)
        with self.assertRaisesRegex(ValueError, "identities"):
            resource_delta(a, {**b, "process_start_ticks": 2})

    def test_actual_process_sample(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            initial = resources(os.getpid(), root)
            later = resources(os.getpid(), root)
            self.assertGreater(initial["VmRSS_KiB"], 0)
            self.assertGreater(initial["process_start_ticks"], 0)
            self.assertEqual(initial["sqlite_bytes"], 0)
            self.assertGreaterEqual(resource_delta(initial, later)["counter_delta"]["cpu_seconds"], 0)

    def test_nonregular_role_not_counted(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "cognitive-queue.db").symlink_to("elsewhere")
            with self.assertRaisesRegex(ValueError, "nonregular"):
                storage_snapshot(root)


if __name__ == "__main__":
    unittest.main()
