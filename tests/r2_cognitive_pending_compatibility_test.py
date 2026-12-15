"""Orchestration/readback controls, not original C compatibility acceptance.

The seed and action callbacks deliberately operate on small private SQLite
databases. Keep the actual journal, identity, logical-image, receipt and
case-plan implementation under test; substitute only native execution
and the full semantic history query, whose real fixtures are separate.
"""
from contextlib import closing, redirect_stdout
import io
import json
from pathlib import Path
import shutil
import sqlite3
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import r2_cognitive_pending_compatibility as driver


class PendingCaseControl(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.base = Path(self.tmp.name)
        self.seed, self.old, self.new = (self.base / name for name in ("seed", "old", "new"))
        self.fault = None

    def sql(self, path, script):
        with closing(sqlite3.connect(path)) as db:
            db.executescript(script)

    def simulate(self, argv, **kwargs):
        # This is a synthetic child callback, never a C operation result.
        kwargs["stdout"].write("synthetic child callback\n")
        if argv[0] == str(self.seed):
            if self.fault == "seed":
                raise subprocess.CalledProcessError(9, argv)
            directory = Path(argv[2])
            boundary = int(argv[3])
            self.sql(directory / "native.db",
                     "CREATE TABLE source(id INTEGER PRIMARY KEY, payload);"
                     "INSERT INTO source VALUES(1, x'0001');")
            self.sql(directory / "queue", "CREATE TABLE retained(value); INSERT INTO retained VALUES(1);")
            self.sql(directory / "work", "CREATE TABLE decision(state); INSERT INTO decision VALUES(1);")
            self.sql(directory / "index",
                     "CREATE TABLE ci_extended_manifest_v1(position);"
                     "CREATE TABLE ci_extended_verify_v1(position);"
                     "CREATE TABLE ci_extended_delivery_source_v1(source);"
                     "CREATE TABLE published(id);")
            if boundary >= 2:
                pos = 2 if boundary == 2 else 4
                self.sql(directory / "index", f"INSERT INTO ci_extended_manifest_v1 VALUES({pos});")
            if boundary >= 3:
                self.sql(directory / "index", "INSERT INTO ci_extended_verify_v1 VALUES(4);")
            if boundary == 4:
                self.sql(directory / "index",
                         "INSERT INTO ci_extended_delivery_source_v1 VALUES(1); INSERT INTO published VALUES(1);")
            return
        directory, mode = Path(argv[1]), argv[2]
        if self.fault == "replay" and mode == "read":
            self.sql(directory / "queue", "UPDATE retained SET value=2;")
        if self.fault == "native" and mode == "step":
            self.sql(directory / "native.db", "UPDATE source SET payload=x'ff';")
        if self.fault == "replace" and mode == "step":
            target = directory / "queue"
            clone = target.with_suffix(".clone")
            shutil.copyfile(target, clone)
            clone.replace(target)
        if mode == "step":
            with closing(sqlite3.connect(directory / "index")) as db:
                db.execute("BEGIN")
                row = db.execute("SELECT position FROM ci_extended_manifest_v1").fetchone()
                if row is None:
                    db.execute("INSERT INTO ci_extended_manifest_v1 VALUES(0)")
                else:
                    db.execute("UPDATE ci_extended_manifest_v1 SET position=position+1")
                db.commit()
        elif mode == "finish":
            self.sql(directory / "index",
                     "DELETE FROM ci_extended_manifest_v1; INSERT INTO ci_extended_manifest_v1 VALUES(8);"
                     "DELETE FROM ci_extended_verify_v1; INSERT INTO ci_extended_verify_v1 VALUES(8);"
                     "INSERT INTO ci_extended_delivery_source_v1 VALUES(1); INSERT INTO published VALUES(1);")
            self.sql(directory / "work", "UPDATE decision SET state=2;")
        elif mode == "ack":
            self.sql(directory / "work", "UPDATE decision SET state=2;")

    def history(self, directory):
        # Deliberately minimal history adapter; original snapshot is not
        # exercised in this test and no semantic acceptance is claimed.
        with closing(sqlite3.connect(directory / "work")) as db:
            state = db.execute("SELECT state FROM decision").fetchone()[0]
        with closing(sqlite3.connect(directory / "index")) as db:
            count = db.execute("SELECT count(*) FROM published").fetchone()[0]
        with closing(sqlite3.connect(directory / "native.db")) as db:
            rows = set(db.execute("SELECT * FROM source"))
        return {"r2_source": rows}, state, count

    def run_cases(self, journals=driver.JOURNALS):
        with patch.object(driver.subprocess, "run", side_effect=self.simulate), \
                patch.object(driver, "snapshot", side_effect=self.history), redirect_stdout(io.StringIO()):
            return driver.cases(self.base, self.seed, self.old, self.new, {}, journals)

    def receipts(self):
        return [json.loads(line) for line in
                (self.base / "pending-compatibility.jsonl").read_text().splitlines()]

    def test_default_plan_and_retention(self):
        self.assertEqual(self.run_cases(), 10)
        rows = self.receipts()
        self.assertEqual(len(rows[0]["plan"]), 10)
        self.assertEqual(len([r for r in rows if r["status"] == "case-passed"]), 10)
        self.assertEqual(len([r for r in rows if r["status"] == "transition-passed"]), 42)
        self.assertEqual(rows[-1], {"status": "passed", "completed": 10, "expected": 10})
        for journal, name, _ in rows[0]["plan"]:
            self.assertEqual((self.base / journal.lower() / name / "seed.log").read_text(),
                             "synthetic child callback\n")

    def test_read_replay_mutation_is_not_accepted(self):
        self.fault = "replay"
        with self.assertRaisesRegex(AssertionError, "read replay changed state"):
            self.run_cases(("DELETE",))
        self.assertEqual(self.receipts()[-1]["stage"], "3-old-read")
        self.assertEqual(self.receipts()[-1]["completed"], 0)

    def test_native_byte_change_is_not_accepted(self):
        self.fault = "native"
        with self.assertRaisesRegex(ValueError, "original native fixture identity or bytes changed"):
            self.run_cases(("WAL",))
        self.assertEqual(self.receipts()[-1]["stage"], "1-old-step")

    def test_identical_replacement_is_not_accepted(self):
        self.fault = "replace"
        with self.assertRaisesRegex(ValueError, "file identity changed"):
            self.run_cases(("DELETE",))
        self.assertEqual(self.receipts()[-1]["completed"], 0)

    def test_seed_failure_is_retained(self):
        self.fault = "seed"
        with self.assertRaises(subprocess.CalledProcessError):
            self.run_cases(("DELETE",))
        self.assertEqual(self.receipts()[-1]["stage"], "seed")
        self.assertEqual((self.base / "delete" / "accepted" / "seed.log").read_text(),
                         "synthetic child callback\n")

    def test_duplicate_journal_plan_refused(self):
        with self.assertRaisesRegex(ValueError, "journal selection"):
            self.run_cases(("DELETE", "DELETE"))
        self.assertFalse((self.base / "pending-compatibility.jsonl").exists())


if __name__ == "__main__":
    unittest.main()
