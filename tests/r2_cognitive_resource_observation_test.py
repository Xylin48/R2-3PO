from contextlib import ExitStack, closing
import os
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

from r2_cognitive_resource_observation import physical_role_paths, resources, resource_delta, storage_snapshot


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


    def test_explicit_layouts_count_distinct_physical_files(self):
        layouts = (
            {"combined": "combined.db"},
            {"workspace": "work.db", "queue": "queue.db", "index": "index.db"},
            {"workspace": "work.db", "queue": "queue.db", "episodic": "split/episodic.db",
             "knowledge": "split/knowledge.db"},
        )
        for layout in layouts:
            with self.subTest(layout=layout), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                with ExitStack() as stack:
                    for relative in layout.values():
                        path = root / relative
                        path.parent.mkdir(parents=True, exist_ok=True)
                        db = stack.enter_context(closing(sqlite3.connect(path)))
                        self.assertEqual(db.execute("PRAGMA journal_mode=WAL").fetchone(), ("wal",))
                        db.execute("PRAGMA wal_autocheckpoint=0")
                        db.execute("CREATE TABLE evidence(id INTEGER PRIMARY KEY, value BLOB)")
                        db.execute("INSERT INTO evidence VALUES(1,zeroblob(8192))")
                        db.commit()
                    (root / "cognitive-index.db").write_bytes(b"unselected legacy role")
                    with patch("sqlite3.connect", side_effect=AssertionError("observer opened SQLite")):
                        live = storage_snapshot(root, cognitive_paths=layout)
                        sampled = resources(os.getpid(), root, cognitive_paths=layout)
                    actual = {}
                    for role, relative in layout.items():
                        paths = [root / (relative + suffix) for suffix in ("", "-wal", "-shm")]
                        self.assertTrue(all(path.is_file() for path in paths))
                        stats = [path.stat() for path in paths]
                        actual[role] = sum(info.st_size for info in stats)
                        self.assertEqual(live[f"cognitive_{role}_bytes"], actual[role])
                        self.assertEqual(live[f"cognitive_{role}_allocated_bytes"],
                                         sum(info.st_blocks * 512 for info in stats))
                    self.assertEqual(live["sqlite_files"], 3 * len(layout))
                    self.assertEqual(live["sqlite_bytes"], sum(actual.values()))
                    self.assertEqual(live["cognitive_sqlite_bytes"], sum(actual.values()))
                    self.assertEqual(sampled["sqlite_bytes"], live["sqlite_bytes"])
                    self.assertEqual(sampled["sqlite_files"], live["sqlite_files"])
                    self.assertEqual(live["sqlite_bytes"], sum(live[f"sqlite_{kind}_bytes"]
                        for kind in ("main", "wal", "shm", "journal")))
                closed = storage_snapshot(root, cognitive_paths=layout)
                self.assertEqual(closed["sqlite_files"], len(layout))
                self.assertEqual(closed["sqlite_wal_bytes"], 0)
                self.assertEqual(closed["sqlite_shm_bytes"], 0)
                self.assertLess(resource_delta(live, closed)["storage_delta_bytes"]["sqlite_wal_bytes"], 0)

    def test_layout_rejects_incomplete_and_colliding_path_contracts(self):
        bad = (
            ({}, "unknown physical"),
            ({"workspace": "w.db", "queue": "q.db", "episodic": "e.db"}, "unknown physical"),
            ({"combined": "/outside.db"}, "invalid relative"),
            ({"combined": "../outside.db"}, "invalid relative"),
            ({"combined": "."}, "invalid relative"),
            ({"combined": "R2/r2_memory.db"}, "aliased"),
            ({"combined": "R2/r2_memory.db-wal"}, "aliased"),
            ({"workspace": "same.db", "queue": "same.db", "index": "i.db"}, "aliased"),
            ({"workspace": "w.db", "queue": "w.db-shm", "index": "i.db"}, "aliased"),
            ({"workspace": "w.db", "queue": "w.db/q.db", "index": "i.db"}, "nested"),
        )
        for layout, reason in bad:
            with self.subTest(layout=layout), self.assertRaisesRegex(ValueError, reason):
                physical_role_paths(layout)

    def test_hardlinked_roles_or_sidecars_are_not_double_counted(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            layout = {"workspace": "w.db", "queue": "q.db", "episodic": "e.db", "knowledge": "k.db"}
            (root / "e.db").write_bytes(b"same physical file")
            os.link(root / "e.db", root / "k.db")
            with self.assertRaisesRegex(ValueError, "file is aliased"):
                storage_snapshot(root, cognitive_paths=layout)
            (root / "k.db").unlink()
            os.link(root / "e.db", root / "e.db-wal")
            with self.assertRaisesRegex(ValueError, "file is aliased"):
                storage_snapshot(root, cognitive_paths=layout)

    def test_symlinked_parent_cannot_redirect_explicit_role(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "actual").mkdir()
            (root / "actual" / "combined.db").write_bytes(b"file")
            (root / "alias").symlink_to(root / "actual", target_is_directory=True)
            with self.assertRaisesRegex(ValueError, "symlinked workload database parent"):
                storage_snapshot(root, cognitive_paths={"combined": "alias/combined.db"})

    def test_interval_refuses_different_physical_role_sets(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            before = storage_snapshot(root)
            after = storage_snapshot(root, cognitive_paths={"combined": "combined.db"})
            self.assertEqual(before["sqlite_bytes"], after["sqlite_bytes"])
            with self.assertRaisesRegex(ValueError, "physical storage layouts"):
                resource_delta(before, after)


    def test_exact_physical_scope_rejects_changed_paths_or_workspace(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            first, second = root / "first", root / "second"
            first.mkdir()
            second.mkdir()
            layout = {"workspace": "w.db", "queue": "q.db", "index": "i.db"}
            a = storage_snapshot(first, cognitive_paths=layout)
            b = storage_snapshot(first, cognitive_paths=dict(reversed(list(layout.items()))))
            self.assertEqual(a, b)
            for other in (storage_snapshot(first, cognitive_paths={**layout, "index": "other.db"}),
                          storage_snapshot(second, cognitive_paths=layout)):
                with self.assertRaisesRegex(ValueError, "physical storage layouts"):
                    resource_delta(a, other)
            first.rename(root / "retired")
            first.mkdir()
            replacement = storage_snapshot(first, cognitive_paths=layout)
            with self.assertRaisesRegex(ValueError, "workspace identities"):
                resource_delta(a, replacement)

    def test_same_start_tick_is_not_same_process(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fields = ["0"] * 20
            fields[0], fields[19] = "S", "1001"
            for pid in (42, 43):
                process = root / str(pid)
                process.mkdir()
                (process / "stat").write_text(f"{pid} (fixture) " + " ".join(fields))
                (process / "status").write_text("VmRSS: 10 kB\nVmHWM: 10 kB\n")
            a = resources(42, root, proc_root=root, clock_ticks=100)
            b = resources(43, root, proc_root=root, clock_ticks=100)
            self.assertEqual(a["process_start_ticks"], b["process_start_ticks"])
            self.assertEqual(a["process_pid"], 42)
            with self.assertRaisesRegex(ValueError, "process identities"):
                resource_delta(a, b)
            (root / "42" / "stat").write_text("43 (fixture) " + " ".join(fields))
            with self.assertRaisesRegex(RuntimeError, "PID differs"):
                resources(42, root, proc_root=root, clock_ticks=100)


if __name__ == "__main__":
    unittest.main()
