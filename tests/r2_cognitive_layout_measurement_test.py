"""Component tests for detached measurement and outcome readback.

These use actual SQLite files and child processes, not original R2 semantic
owners. They must not be counted as completed V40 layout trials.
"""
from contextlib import closing
import os
import shutil
from pathlib import Path
import sqlite3
import subprocess
import signal
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch

from r2_cognitive_layout_measurement import measured
from r2_cognitive_resource_observation import storage_snapshot
from r2_cognitive_layout_outcome import (
    original, outcome, verify_initial, digest, native_input_receipt, copy_native_input,
)


class MeasurementTests(unittest.TestCase):
    def setUp(self):
        root = tempfile.TemporaryDirectory(prefix="r2-layout-measurement-")
        self.addCleanup(root.cleanup)
        self.root = Path(root.name)

    def test_real_child_storage_and_resource_observation(self):
        script = """import sqlite3,sys,time
connections=[]
for path in sys.argv[1:]:
    db=sqlite3.connect(path)
    db.execute('PRAGMA journal_mode=WAL')
    db.execute('CREATE TABLE payload(value BLOB)')
    db.execute('INSERT INTO payload VALUES(zeroblob(32768))')
    db.commit()
    connections.append(db)
time.sleep(.15)
for db in connections: db.close()
print('completed')
"""
        for paths in ({"combined": "one.db"},
                      {"workspace": "work", "queue": "queue", "index": "index"},
                      {"workspace": "work", "queue": "queue", "episodic": "episode", "knowledge": "knowledge"}):
            with self.subTest(layout=len(paths)):
                directory = self.root / str(len(paths))
                directory.mkdir()
                result = measured([sys.executable, "-c", script, *paths.values()], directory, paths,
                                  interval=.01, timeout=10)
                self.assertEqual(result["exit_code"], 0)
                self.assertEqual(result["storage_before"]["sqlite_files"], 0)
                self.assertEqual(result["storage_after"]["sqlite_files"], len(paths))
                self.assertGreater(result["max_rss_KiB"], 0)
                self.assertGreater(result["storage_after"]["cognitive_sqlite_bytes"], 0)
                self.assertGreaterEqual(result["sampled_cognitive_file_peaks"]["cognitive_sqlite_bytes"],
                                        result["storage_after"]["cognitive_sqlite_bytes"])
                self.assertEqual((directory / "operation.stdout").read_text(), "completed\n")

    def test_multiple_measured_phases_have_independent_exclusive_logs(self):
        logs = self.root / "logs"
        logs.mkdir()
        paths = {"combined": "one.db"}
        for name in ("first", "second"):
            result = measured([sys.executable, "-c", f"print('{name}')"], self.root, paths,
                              timeout=10, log=logs / name)
            self.assertEqual(result["exit_code"], 0)
            self.assertEqual((logs / (name + ".stdout")).read_text(), name + "\n")
        with self.assertRaises(FileExistsError):
            measured([sys.executable, "-c", "raise AssertionError"], self.root, paths,
                     timeout=10, log=logs / "first")
        with self.assertRaises(ValueError):
            measured([sys.executable, "-c", "raise AssertionError"], self.root, paths,
                     timeout=10, log=self.root.parent / "outside")

    def test_short_child_does_not_wait_for_sampling_interval(self):
        result = measured([sys.executable, "-c", "print('short')"], self.root,
                          {"combined": "one.db"}, interval=5, timeout=10)
        self.assertEqual(result["exit_code"], 0)
        self.assertLess(result["elapsed_seconds"], 4.5)

    def test_nonzero_child_status_and_logs_are_retained(self):
        result = measured([sys.executable, "-c", "import sys; print('failure', file=sys.stderr); sys.exit(7)"],
                          self.root, {"combined": "one.db"}, timeout=10)
        self.assertEqual(result["exit_code"], 7)
        self.assertEqual((self.root / "operation.stderr").read_text(), "failure\n")

    def test_timeout_terminates_and_reaps_child(self):
        children = []
        real_popen = subprocess.Popen

        def capture(*args, **kwargs):
            child = real_popen(*args, **kwargs)
            children.append(child)
            return child

        with patch("r2_cognitive_layout_measurement.subprocess.Popen", side_effect=capture):
            with self.assertRaises(subprocess.TimeoutExpired):
                measured([sys.executable, "-c", "import time; time.sleep(30)"], self.root,
                         {"combined": "one.db"}, timeout=.75)
        child, = children
        self.assertEqual(child.returncode, -signal.SIGKILL)
        with self.assertRaises(ChildProcessError):
            os.waitpid(child.pid, os.WNOHANG)


    def test_slow_storage_sample_cannot_accept_late_child(self):
        real_thread = threading.Thread
        real_popen = subprocess.Popen
        for name, sleep, timeout, late in (("on-time", .05, 5, False),
                                            ("late", 1.5, .5, True)):
            with self.subTest(name=name):
                directory = self.root / name
                directory.mkdir()
                children, waiters = [], []

                def capture_child(*args, **kwargs):
                    child = real_popen(*args, **kwargs)
                    children.append(child)
                    return child

                def capture_waiter(*args, **kwargs):
                    waiter = real_thread(*args, **kwargs)
                    waiters.append(waiter)
                    return waiter

                def delayed_sample(*args, **kwargs):
                    # Force the storage observation to span the real child
                    # exit. The reaper owns wait4; no competing waitpid.
                    if waiters:
                        waiters[0].join(15)
                        self.assertFalse(waiters[0].is_alive())
                    return storage_snapshot(*args, **kwargs)

                with patch("r2_cognitive_layout_measurement.subprocess.Popen", side_effect=capture_child), \
                     patch("r2_cognitive_layout_measurement.threading.Thread", side_effect=capture_waiter), \
                     patch("r2_cognitive_layout_measurement.storage_snapshot", side_effect=delayed_sample):
                    argv = ["/bin/sleep", str(sleep)]
                    paths = {"combined": "one.db"}
                    if late:
                        with self.assertRaises(subprocess.TimeoutExpired):
                            measured(argv, directory, paths, timeout=timeout)
                    else:
                        result = measured(argv, directory, paths, timeout=timeout)
                        self.assertEqual(result["exit_code"], 0)
                        self.assertLess(result["elapsed_seconds"], timeout)
                child, = children
                self.assertEqual(child.returncode, 0)
                with self.assertRaises(ChildProcessError):
                    os.waitpid(child.pid, os.WNOHANG)


class NativeInputTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="r2-native-measurement-input-")
        self.addCleanup(temp.cleanup)
        self.path = Path(temp.name) / "native.db"

    def initialize(self, journal):
        with closing(sqlite3.connect(self.path)) as db, db:
            self.assertEqual(db.execute(f"PRAGMA journal_mode={journal}").fetchone(), (journal.lower(),))
            db.execute("CREATE TABLE fixture(id INTEGER PRIMARY KEY,payload TEXT)")
            db.execute("INSERT INTO fixture VALUES(1,'original')")
        return native_input_receipt(self.path, journal)

    def test_read_only_wal_artifacts_do_not_invalidate_original_payload(self):
        before = self.initialize("WAL")
        with closing(sqlite3.connect(self.path.as_uri() + "?mode=ro", uri=True)) as db:
            self.assertEqual(db.execute("SELECT * FROM fixture").fetchall(), [(1, "original")])
        after = native_input_receipt(self.path, "WAL", before)
        self.assertEqual(before["main"], after["main"])
        self.assertEqual(before["sidecars"], {})
        if "-wal" in after["sidecars"]:
            self.assertEqual(after["sidecars"]["-wal"], 0)

    def test_main_bytes_and_inode_must_both_match(self):
        before = self.initialize("DELETE")
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("UPDATE fixture SET payload='changed'")
        with self.assertRaisesRegex(ValueError, "identity or bytes changed"):
            native_input_receipt(self.path, "DELETE", before)
        current = native_input_receipt(self.path, "DELETE")
        previous = self.path.with_name("original.db")
        self.path.rename(previous)
        shutil.copyfile(previous, self.path)
        self.assertEqual(previous.read_bytes(), self.path.read_bytes())
        with self.assertRaisesRegex(ValueError, "identity or bytes changed"):
            native_input_receipt(self.path, "DELETE", current)

    def test_sidecars_cannot_conceal_new_payload_or_wrong_mode(self):
        before = self.initialize("WAL")
        wal = self.path.with_name(self.path.name + "-wal")
        shm = self.path.with_name(self.path.name + "-shm")
        journal = self.path.with_name(self.path.name + "-journal")
        wal.touch()
        with self.assertRaisesRegex(ValueError, "unexpected native input sidecar"):
            native_input_receipt(self.path, "WAL")
        native_input_receipt(self.path, "WAL", before)
        wal.write_bytes(b"unexpected payload pages")
        with self.assertRaisesRegex(ValueError, "unexpected native input sidecar"):
            native_input_receipt(self.path, "WAL", before)
        wal.unlink()
        shm.touch()
        with self.assertRaisesRegex(ValueError, "SHM lacks its WAL"):
            native_input_receipt(self.path, "WAL", before)
        shm.unlink()
        journal.touch()
        with self.assertRaisesRegex(ValueError, "unexpected native input sidecar"):
            native_input_receipt(self.path, "WAL", before)
        journal.unlink()
        wal.symlink_to(self.path.with_name("missing"))
        with self.assertRaisesRegex(ValueError, "invalid native input file"):
            native_input_receipt(self.path, "WAL", before)
        wal.unlink()
        with self.assertRaisesRegex(ValueError, "requested SQLite journal mode"):
            native_input_receipt(self.path, "DELETE")


    def test_exact_stopped_clones_across_journal_modes(self):
        parent = self.path.parent
        for source_mode in ("DELETE", "WAL"):
            with self.subTest(source_mode=source_mode):
                self.path = parent / (source_mode + ".db")
                before = self.initialize(source_mode)
                self.assertEqual(native_input_receipt(self.path, None), before)
                for target_mode in ("DELETE", "WAL"):
                    images = []
                    for layout in ("one", "three", "four"):
                        target = parent / f"{source_mode}-{target_mode}-{layout}.db"
                        copied = copy_native_input(self.path, target, before)
                        self.assertNotEqual(copied["main"]["identity"], before["main"]["identity"])
                        self.assertEqual(target.read_bytes(), self.path.read_bytes())
                        self.assertEqual(target.stat().st_mode & 0o777, 0o600)
                        with closing(sqlite3.connect(target)) as db:
                            self.assertEqual(db.execute(f"PRAGMA journal_mode={target_mode}").fetchone(),
                                             (target_mode.lower(),))
                        ready = native_input_receipt(target, target_mode)
                        self.assertEqual(ready["main"]["identity"], copied["main"]["identity"])
                        images.append((ready["main"]["bytes"], ready["main"]["sha256"]))
                        with closing(sqlite3.connect(target.as_uri() + "?mode=ro", uri=True)) as db:
                            self.assertEqual(db.execute("SELECT * FROM fixture").fetchall(), [(1, "original")])
                        native_input_receipt(target, target_mode, ready)
                    self.assertEqual(len(set(images)), 1)
                self.assertEqual(native_input_receipt(self.path, source_mode), before)

    def test_clone_refuses_existing_target_family_and_source_sidecars(self):
        before = self.initialize("WAL")
        target = self.path.with_name("clone.db")
        for suffix in ("", "-wal", "-shm", "-journal"):
            path = target.with_name(target.name + suffix)
            path.symlink_to(self.path.with_name("missing"))
            with self.assertRaisesRegex(FileExistsError, "native clone path already exists"):
                copy_native_input(self.path, target, before)
            self.assertTrue(path.is_symlink())
            path.unlink()
        wal = self.path.with_name(self.path.name + "-wal")
        wal.touch()
        with self.assertRaisesRegex(ValueError, "not sidecar-free"):
            copy_native_input(self.path, target, before)
        self.assertFalse(target.exists())
        wal.unlink()
        self.assertEqual(native_input_receipt(self.path, "WAL"), before)

    def test_clone_refuses_changed_original_and_preserves_completed_target(self):
        before = self.initialize("DELETE")
        target = self.path.with_name("clone.db")
        copied = copy_native_input(self.path, target, before)
        with self.assertRaises(FileExistsError):
            copy_native_input(self.path, target, before)
        self.assertEqual(native_input_receipt(target, "DELETE"), copied)
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("UPDATE fixture SET payload='changed'")
        refused = target.with_name("refused.db")
        with self.assertRaisesRegex(ValueError, "identity or bytes changed"):
            copy_native_input(self.path, refused, before)
        self.assertFalse(refused.exists())
        self.assertEqual(native_input_receipt(target, "DELETE"), copied)


class OutcomeTests(unittest.TestCase):
    def setUp(self):
        root = tempfile.TemporaryDirectory(prefix="r2-layout-outcome-")
        self.addCleanup(root.cleanup)
        self.root = Path(root.name)
        self.d = (b"w" * 16, 7, b"m" * 32, b"s" * 32, "original decision", b"o" * 32, 1)
        self.seed = self.root / "seed"
        with closing(sqlite3.connect(self.seed)) as db, db:
            self.make_work(db, "", 1)
        self.operation = original(self.seed)

    def make_stage(self, db, prefix, populated):
        db.execute(f"CREATE TABLE {prefix}ci_extended_manifest_v1(id,header,position,cursor,checksum,seal)")
        db.execute(f"CREATE TABLE {prefix}ci_extended_frame_v1(manifest,position,kind,source_ref,generation,owner,native_id,page_end,payload)")
        db.execute(f"CREATE TABLE {prefix}ci_extended_verify_v1(manifest,position,cursor,checksum,verified)")
        if populated:
            db.execute(f"INSERT INTO {prefix}ci_extended_manifest_v1 VALUES(?,?,?,?,?,?)",
                       (self.d[2], b"header", 2, b"cursor", b"c" * 32, self.d[3]))
            db.executemany(f"INSERT INTO {prefix}ci_extended_frame_v1 VALUES(?,?,?,?,?,?,?,?,?)", [
                (self.d[2], 1, 1, 8, b"g" * 16, 2, 19, None, b"original source"),
                (self.d[2], 2, 2, None, None, None, None, 1, b"original page")])
            db.execute(f"INSERT INTO {prefix}ci_extended_verify_v1 VALUES(?,?,?,?,?)",
                       (self.d[2], 2, b"cursor", b"c" * 32, 1))

    def make_work(self, db, prefix, state):
        self.make_stage(db, prefix, True)
        db.execute("CREATE TABLE ci_extended_decision_v1(workspace,receipt,manifest,seal,note,operation,state)")
        db.execute("INSERT INTO ci_extended_decision_v1 VALUES(?,?,?,?,?,?,?)", (*self.d[:-1], state))

    def make_index(self, db, prefix, populated, completed, observation):
        self.make_stage(db, prefix, populated)
        db.execute("CREATE TABLE ci_extended_result_v1(id,candidate,workspace,receipt,thread,version,manifest,seal,operation,note,slots)")
        db.execute("CREATE TABLE ci_extended_delivery_source_v1(manifest,position,observation,revision,digest)")
        db.execute("CREATE TABLE ci_extended_delivery_proof_v1(manifest,serial,sources,chain,proof)")
        if completed:
            db.execute("INSERT INTO ci_extended_result_v1 VALUES(?,?,?,?,?,?,?,?,?,?,?)",
                       (1, 5, self.d[0], self.d[1], 2, 3, self.d[2], self.d[3], self.d[5], self.d[4], b"slots"))
            db.execute("INSERT INTO ci_extended_delivery_source_v1 VALUES(?,?,?,?,?)",
                       (self.d[2], 1, observation, 2, b"d" * 32))
            db.execute("INSERT INTO ci_extended_delivery_proof_v1 VALUES(?,?,?,?,?)",
                       (self.d[2], observation, 1, bytes([observation]) * 32, b"p" * 32))

    def fixture(self, name, combined, populated=True, completed=True, observation=3):
        work = self.root / (name + "-work")
        index = work if combined else self.root / (name + "-index")
        with closing(sqlite3.connect(work)) as db, db:
            self.make_work(db, "r2w_" if combined else "", 2 if completed else 1)
            if combined:
                self.make_index(db, "r2i_", populated, completed, observation)
        if not combined:
            with closing(sqlite3.connect(index)) as db, db:
                self.make_index(db, "", populated, completed, observation)
        return work, index

    def test_common_semantics_and_separate_observation_history(self):
        left = self.fixture("three", False, observation=3)
        right = self.fixture("one", True, observation=4)
        a = outcome(*left, self.operation)
        b = outcome(*right, self.operation, combined=True)
        self.assertEqual(a["semantic"], b["semantic"])
        self.assertNotEqual(a["execution_history"], b["execution_history"])
        self.assertEqual(a["source_count"], 1)
        self.assertNotEqual(digest([(1,)]), digest([(1.0,)]))

    def test_initial_transfer_boundary_must_be_equal(self):
        for combined in (False, True):
            for boundary in (1, 3):
                with self.subTest(combined=combined, boundary=boundary):
                    pair = self.fixture(f"{combined}-{boundary}", combined,
                                        populated=boundary == 3, completed=False)
                    verify_initial(*pair, self.operation, boundary, combined=combined)
                    with self.assertRaisesRegex(ValueError, "initial destination transfer boundary"):
                        verify_initial(*pair, self.operation, 3 if boundary == 1 else 1, combined=combined)

    def test_same_count_different_payload_rejected(self):
        work, index = self.fixture("changed", True)
        with closing(sqlite3.connect(index)) as db, db:
            db.execute("UPDATE r2i_ci_extended_frame_v1 SET payload=? WHERE position=1", (b"different source",))
        with self.assertRaisesRegex(ValueError, "verified stage differs"):
            outcome(work, index, self.operation, combined=True)

    def test_missing_acknowledgment_or_extra_result_rejected(self):
        work, index = self.fixture("unack", False)
        with closing(sqlite3.connect(work)) as db, db:
            db.execute("UPDATE ci_extended_decision_v1 SET state=1")
        with self.assertRaisesRegex(ValueError, "acknowledged decision differs"):
            outcome(work, index, self.operation)
        with closing(sqlite3.connect(work)) as db, db:
            db.execute("UPDATE ci_extended_decision_v1 SET state=2")
        with closing(sqlite3.connect(index)) as db, db:
            db.execute("INSERT INTO ci_extended_result_v1 SELECT * FROM ci_extended_result_v1")
        with self.assertRaisesRegex(ValueError, "exactly one original result"):
            outcome(work, index, self.operation)

    def test_changed_source_revision_cannot_match_other_layout(self):
        left = self.fixture("original", False)
        right = self.fixture("changed", True)
        a = outcome(*left, self.operation)
        with closing(sqlite3.connect(right[1])) as db, db:
            db.execute("UPDATE ci_extended_delivery_source_v1 SET revision=3")
        b = outcome(*right, self.operation, combined=True)
        self.assertNotEqual(a["semantic"], b["semantic"])
        with closing(sqlite3.connect(right[1])) as db, db:
            db.execute("UPDATE ci_extended_delivery_proof_v1 SET sources=2")
        with self.assertRaisesRegex(ValueError, "proof does not name"):
            outcome(*right, self.operation, combined=True)


if __name__ == "__main__":
    unittest.main()
