"""Orchestration/readback controls, not original C compatibility acceptance.

The seed and action callbacks deliberately operate on small private SQLite
databases. Keep the actual journal, identity, logical-image, receipt and
case-plan implementation under test; substitute only native execution
and the full semantic history query, whose real fixtures are separate.
"""
from contextlib import closing, redirect_stdout
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import r2_cognitive_pending_compatibility as driver
import r2_cognitive_compatibility_common as common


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

    def run_cases(self, journals=driver.JOURNALS, *, baseline_produced=False):
        with patch.object(driver.subprocess, "run", side_effect=self.simulate), \
                patch.object(driver, "snapshot", side_effect=self.history), redirect_stdout(io.StringIO()):
            return driver.cases(self.base, self.seed, self.old, self.new, {}, journals,
                                baseline_produced=baseline_produced)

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

    def test_baseline_initialization_is_separate_from_replay(self):
        self.assertEqual(self.run_cases(("DELETE",), baseline_produced=True), 5)
        rows = self.receipts()
        migrations = [r for r in rows if r["status"] == "migration-preserved"]
        self.assertEqual(len(migrations), 5)
        self.assertEqual([r["boundary"] for r in migrations], [1, 2, 3, 4, 4])
        for row in migrations:
            self.assertEqual(row["state"], 1)
            self.assertEqual(row["before"], row["after"])
            self.assertEqual(row["result_count"], int(row["boundary"] == 4))
        self.assertEqual(rows[-1], {"status": "passed", "completed": 5, "expected": 5})

    def test_baseline_initializer_cannot_change_pending_state(self):
        original = self.simulate
        def changed(argv, **kwargs):
            original(argv, **kwargs)
            if argv[-1] == "open":
                self.sql(Path(argv[1]) / "work", "UPDATE decision SET state=2;")
        with patch.object(self, "simulate", side_effect=changed):
            with self.assertRaises(AssertionError):
                self.run_cases(("DELETE",), baseline_produced=True)
        self.assertEqual(self.receipts()[-1]["stage"], "candidate-initializer")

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


class BaselineSourceControl(unittest.TestCase):
    def test_unreviewed_source_cannot_be_adapted(self):
        with self.assertRaisesRegex(ValueError, "reviewed baseline"):
            driver.baseline_seed_source(b"unreviewed source")

    def test_exact_pinned_baseline_adapter(self):
        # The actual old fixture is available only with the historical Git
        # object; this source-only test does not run or compile either owner.
        try:
            raw = subprocess.check_output(
                ["git", "-C", str(common.REPO), "show",
                 common.BASELINE + ":tests/cognitive_extended_semantic_runtime.c"],
                stderr=subprocess.DEVNULL)
        except subprocess.CalledProcessError:
            self.skipTest("pinned historical Git object unavailable")
        adapted = driver.baseline_seed_source(raw)
        self.assertIn("retained_directory?native:", adapted)
        self.assertIn("retained_boundary==4", adapted)
        self.assertIn("r2_ci_extended_transfer_step(b,s->work,s->queue,s->index", adapted)
        self.assertIn('return run(1);', adapted)
        self.assertNotEqual(adapted.encode("utf-8"), raw)
        with self.assertRaises(ValueError):
            driver.baseline_seed_source(raw + b" ")


class PendingBuildControl(unittest.TestCase):
    """Actual Git archives, compiler and child failures in a toy repository.

    No R2 owner is implemented by these tiny C programs. The assertions
    cover retained build evidence, not semantic compatibility acceptance.
    """
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.base = Path(self.tmp.name)
        self.repo = self.base / "repo"
        self.repo.mkdir()
        self.output = self.base / "output"
        self.output.mkdir()
        self.git("init", "-q")
        (self.repo / "tests").mkdir()
        (self.repo / "version.h").write_text("#define TOY_VERSION 1\n")
        self.old = self.commit("baseline")
        (self.repo / "version.h").write_text("#define TOY_VERSION 2\n")
        (self.repo / "tests" / "r2_cognitive_pending_compatibility.c").write_text(
            '#include "version.h"\nint main(void){return TOY_VERSION;}\n')
        self.seed_source = self.repo / "tests" / "cognitive_extended_semantic_runtime.c"
        self.seed_source.write_text('#include <stdio.h>\nint main(void){fputs("toy seed failure\\n", stderr);return 17;}\n')
        # The production launcher now executes the selected archive's Python
        # harness as well as its C fixtures. Retain the actual dependency set.
        for name in (
                "r2_cognitive_pending_compatibility.py",
                "r2_cognitive_compatibility_common.py",
                "r2_cognitive_classification_history.py",
                "r2_cognitive_layout_outcome.py",
                "r2_cognitive_table_image.py",
                "r2_cognitive_topology_inventory.py",
                "r2_cognitive_native_installation_receipt.py"):
            shutil.copy2(Path(driver.__file__).parent / name, self.repo / "tests" / name)
        self.new = self.commit("candidate")

    def git(self, *args):
        return subprocess.check_output(["git", "-C", str(self.repo), *args], text=True).strip()

    def commit(self, message):
        self.git("add", ".")
        self.git("-c", "user.name=R2 fixture", "-c", "user.email=fixture@example.invalid",
                 "-c", "commit.gpgsign=false", "commit", "-qm", message)
        return self.git("rev-parse", "HEAD")

    def run_main(self, old=None, new=None):
        argv = ["pending", "--baseline", old or self.old, "--candidate", new or self.new,
                "--journal", "DELETE", "--output-dir", str(self.output)]
        with patch.object(common, "REPO", self.repo), patch.object(sys, "argv", argv), \
                redirect_stdout(io.StringIO()):
            return driver.main()

    def build_receipts(self):
        return [json.loads(line) for line in
                (self.output / "pending-compatibility-build.jsonl").read_text().splitlines()]

    def test_archive_failure_is_retained(self):
        with self.assertRaises(subprocess.CalledProcessError):
            self.run_main(old="refs/heads/missing")
        rows = self.build_receipts()
        self.assertEqual([r["status"] for r in rows], ["started", "failed"])
        self.assertEqual(rows[-1]["stage"], "archive-baseline")
        self.assertFalse((self.output / "pending-compatibility.jsonl").exists())
        self.assertEqual(self.git("status", "--porcelain"), "")

    def test_compiler_failure_retains_diagnostics(self):
        self.seed_source.write_text("#error TOY_BUILD_FAILURE\n")
        new = self.commit("invalid seed")
        with self.assertRaises(subprocess.CalledProcessError):
            self.run_main(new=new)
        rows = self.build_receipts()
        self.assertEqual([r["status"] for r in rows], ["started", "archived", "failed"])
        self.assertEqual(rows[-1]["stage"], "build-seed")
        self.assertIn("TOY_BUILD_FAILURE", (self.output / "seed.build.log").read_text())
        self.assertFalse((self.output / "pending-compatibility.jsonl").exists())
        self.assertEqual(self.git("status", "--porcelain"), "")

    def test_archived_revisions_build_and_failed_seed_stays_unaccepted(self):
        with self.assertRaises(subprocess.CalledProcessError) as error:
            self.run_main()
        self.assertEqual(error.exception.returncode, 17)
        rows = self.build_receipts()
        self.assertEqual([r["status"] for r in rows],
                         ["started", "archived", "built", "built", "built", "ready", "failed"])
        self.assertEqual((rows[1]["baseline"], rows[1]["candidate"]), (self.old, self.new))
        self.assertEqual(rows[-1]["stage"], "cases")
        self.assertEqual(rows[-2]["harness"], hashlib.sha256(
            (self.output / "new/tests/r2_cognitive_pending_compatibility.py").read_bytes()).hexdigest())
        self.assertEqual((self.output / "old" / "version.h").read_text(), "#define TOY_VERSION 1\n")
        self.assertEqual((self.output / "new" / "version.h").read_text(), "#define TOY_VERSION 2\n")
        for receipt in rows[2:5]:
            binary = self.output / receipt["binary"]
            self.assertEqual(receipt["sha256"], hashlib.sha256(binary.read_bytes()).hexdigest())
            self.assertTrue((self.output / receipt["log"]).is_file())
        self.assertEqual(subprocess.run([str(self.output / "old-component")]).returncode, 1)
        self.assertEqual(subprocess.run([str(self.output / "new-component")]).returncode, 2)
        case_rows = [json.loads(line) for line in
                     (self.output / "pending-compatibility.jsonl").read_text().splitlines()]
        self.assertEqual([r["status"] for r in case_rows], ["started", "failed"])
        self.assertEqual(case_rows[-1]["stage"], "seed")
        self.assertEqual(case_rows[-1]["completed"], 0)
        self.assertIn("toy seed failure", (self.output / "delete" / "accepted" / "seed.log").read_text())
        self.assertEqual(self.git("status", "--porcelain"), "")


    def test_archived_python_isolated_from_worktree_and_pythonpath(self):
        scripts = self.repo / "tests"
        probe = scripts / "archived_probe.py"
        probe.write_text('MARKER = "exact candidate"\n')
        with (scripts / "r2_cognitive_pending_compatibility.py").open("a") as stream:
            stream.write('\nfrom archived_probe import MARKER\n'
                         '(Path(__file__).resolve().parents[2] / "archive-probe").write_text(MARKER)\n')
        new = self.commit("candidate Python import probe")
        probe.write_text('raise RuntimeError("dirty worktree imported")\n')
        dirty = self.git("status", "--porcelain")
        poison = self.base / "poison"
        poison.mkdir()
        (poison / "archived_probe.py").write_text('raise RuntimeError("PYTHONPATH imported")\n')
        with patch.dict(os.environ, {"PYTHONPATH": str(poison), "PYTHONOPTIMIZE": "2"}):
            with self.assertRaises(subprocess.CalledProcessError) as error:
                self.run_main(new=new)
        self.assertEqual(error.exception.returncode, 17)
        self.assertEqual((self.output / "archive-probe").read_text(), "exact candidate")
        self.assertEqual(self.build_receipts()[-1]["stage"], "cases")
        self.assertEqual(self.git("status", "--porcelain"), dirty)

    def test_missing_candidate_archive_protocol_refused(self):
        (self.repo / "tests/r2_cognitive_pending_compatibility.py").write_text("pass\n")
        new = self.commit("candidate missing archive protocol")
        with self.assertRaises(subprocess.CalledProcessError):
            self.run_main(new=new)
        self.assertEqual(self.build_receipts()[-1]["stage"], "execute-archive")
        self.assertFalse((self.output / "pending-compatibility.jsonl").exists())

    def test_zero_exit_without_archived_verdict_refused(self):
        (self.repo / "tests/r2_cognitive_pending_compatibility.py").write_text(
            "def execute_archived(*args): return 0\n")
        new = self.commit("candidate omitted verdict")
        with self.assertRaisesRegex(ValueError, "acceptance incomplete"):
            self.run_main(new=new)
        self.assertEqual(self.build_receipts()[-1]["stage"], "execute-archive")
        self.assertFalse((self.output / "pending-compatibility.jsonl").exists())


if __name__ == "__main__":
    unittest.main()
