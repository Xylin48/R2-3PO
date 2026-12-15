"""Component tests for detached measurement and outcome readback.

These use actual SQLite files and child processes, not original R2 semantic
owners. They must not be counted as completed V40 layout trials.
"""
from contextlib import closing
import os
from pathlib import Path
import sqlite3
import subprocess
import signal
import sys
import tempfile
import unittest
from unittest.mock import patch

from r2_cognitive_layout_measurement import measured
from r2_cognitive_layout_outcome import original, outcome, verify_initial, digest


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
