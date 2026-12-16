"""Exercise V38/V39 evidence orchestration, not the real R2 executable matrix."""
from contextlib import closing, redirect_stdout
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
from unittest.mock import Mock, patch

import r2_cognitive_compatibility as compat
from r2_cognitive_native_installation_receipt import INITIALIZED, OWNERS

TOKENS = tuple(bytes([i]) * 16 for i in range(1, 6))


def synthetic_transition(binary, workspace, url, marker, opted_in, attached, log, timeout, owner_case,
                         *, pending_ids=()):
    """Explicit substitute for an R2 process, retaining actual SQLite readback."""
    assert not pending_ids, "synthetic transition must not claim pending-work acceptance"
    root = workspace / "R2"
    if not root.exists():
        root.mkdir()
        for name, required in OWNERS.items():
            with closing(sqlite3.connect(root / name)) as db, db:
                db.execute(f"CREATE TABLE {required}(id INTEGER PRIMARY KEY,payload TEXT)")
        (root / INITIALIZED).touch()
        with closing(sqlite3.connect(root / "r2_memory.db")) as db, db:
            db.executescript("""
                CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY AUTOINCREMENT,
                    utc_time TEXT, local_time TEXT, monotonic_ms INTEGER, session_id INTEGER,
                    category TEXT,event_type TEXT,summary TEXT,details TEXT,source TEXT,
                    related_event_id INTEGER,memory_saved INTEGER DEFAULT 0);
                CREATE TABLE r2_log_conversations(id INTEGER PRIMARY KEY AUTOINCREMENT,
                    event_id INTEGER UNIQUE,user_text TEXT,assistant_text TEXT);
                CREATE TABLE r2_log_pending_conversations(event_id INTEGER PRIMARY KEY,
                    user_text TEXT,assistant_text TEXT);
            """)
    with closing(sqlite3.connect(root / "r2_memory.db")) as db, db:
        event = db.execute("INSERT INTO r2_log_events(utc_time,local_time,monotonic_ms,category,event_type,summary,source) "
                           "VALUES('2026-12-15 00:00:00','2026-12-15 00:00:00',1,'conversation','conversation_turn','fixture','fixture')").lastrowid
        db.execute("INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) VALUES(?,?,?)",
                   (event, marker, compat.fixture.REPLY))
        if attached and not db.execute("SELECT 1 FROM sqlite_schema WHERE name='r2_ci_store_identity'").fetchone():
            db.execute("CREATE TABLE r2_ci_store_identity(id INTEGER PRIMARY KEY,generation BLOB)")
            db.execute("INSERT INTO r2_ci_store_identity VALUES(1,?)", (TOKENS[4],))
    if attached and not (workspace / "cognitive-workspace.db").exists():
        statements = {
            "workspace": ("CREATE TABLE ci_workspace_meta(id INTEGER PRIMARY KEY,store BLOB)",
                          "INSERT INTO ci_workspace_meta VALUES(1,?)", TOKENS[:1]),
            "queue": ("CREATE TABLE ci_queue_meta(id INTEGER PRIMARY KEY,token BLOB,target BLOB)",
                      "INSERT INTO ci_queue_meta VALUES(1,?,?)", TOKENS[1:3]),
            "index": ("CREATE TABLE ci_consolidation_meta(id INTEGER PRIMARY KEY,token BLOB)",
                      "INSERT INTO ci_consolidation_meta VALUES(1,?)", TOKENS[2:3]),
        }
        for role, (ddl, insert, values) in statements.items():
            with closing(sqlite3.connect(workspace / f"cognitive-{role}.db")) as db, db:
                db.execute("PRAGMA application_id=1")
                db.execute(ddl)
                db.execute(insert, values)
                if role == "index":
                    db.execute("CREATE TABLE ci_change_meta(id INTEGER PRIMARY KEY,token BLOB)")
                    db.execute("INSERT INTO ci_change_meta VALUES(1,?)", TOKENS[3:4])
    if attached and binary.name == "new-on":
        marker_path = root / ".r2-cognitive-set-v1"
        if not marker_path.exists():
            marker_path.write_bytes(b"R2CISET1" + b"".join(TOKENS[:4]))
    log.write_text("synthetic process callback; not an R2 run\n")


class CompatibilityEvidenceTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="r2-compatibility-evidence-")
        self.addCleanup(temp.cleanup)
        self.base = Path(temp.name)
        self.binaries = {name: self.base / name for name in ("old-off", "old-on", "new-off", "new-on")}
        self.server, self.thread = Mock(server_port=12345), Mock()
        self.thread.is_alive.return_value = False

    def records(self):
        return [json.loads(line) for line in (self.base / "native-installation-evidence.jsonl").read_text().splitlines()]

    def matrix(self, callback):
        with (patch.object(compat.fixture, "serve", return_value=(self.server, self.thread)),
              patch.object(compat, "run_case", side_effect=callback),
              patch.object(compat, "turn_processed", return_value=True),
              patch.object(compat, "durable_history", return_value={}),
              patch.object(compat, "preserve_history"), redirect_stdout(io.StringIO())):
            compat.matrix(self.base, self.binaries, 10)

    def test_all_eight_original_transitions_record_complete_native_owners(self):
        self.matrix(synthetic_transition)
        records = self.records()
        self.assertEqual([r["stage"] for r in records], ["legacy-disabled", "legacy-enrolled", "upgrade",
            "runtime-disabled", "rollback", "compile-disabled", "old-compile-disabled", "reupgrade"])
        self.assertTrue(all(r["status"] == "passed" for r in records))
        self.assertEqual([r["native_conversation_id"] for r in records], list(range(1, 9)))
        for index, record in enumerate(records, 1):
            self.assertEqual(set(record["native_installation"]["owners"]), set(OWNERS))
            self.assertEqual(len(record["native_conversations"]["records"]), index)
            self.assertEqual(record["native_conversations"]["records"][0],
                             records[0]["native_conversations"]["records"][0])
        self.server.shutdown.assert_called_once()
        self.server.server_close.assert_called_once()
        self.thread.join.assert_called_once_with(timeout=3)

    def test_owner_replacement_refuses_transition_and_retains_prior_result(self):
        def replace(*args, **kwargs):
            synthetic_transition(*args, **kwargs)
            if args[3].endswith("legacy-enrolled"):
                path = args[1] / "R2/r2_fridge.db"
                old = path.with_name("original-fridge")
                path.rename(old)
                shutil.copyfile(old, path)
        with self.assertRaisesRegex(ValueError, "native owner file replaced"):
            self.matrix(replace)
        records = self.records()
        self.assertEqual([(r["stage"], r["status"]) for r in records],
                         [("legacy-disabled", "passed"), ("legacy-enrolled", "failed")])
        self.assertIn("r2_fridge.db", records[-1]["message"])
        self.server.shutdown.assert_called_once()
        self.thread.join.assert_called_once_with(timeout=3)

    def test_archive_id_change_with_same_event_and_text_is_refused(self):
        def change(*args, **kwargs):
            synthetic_transition(*args, **kwargs)
            if args[3].endswith("legacy-enrolled"):
                with closing(sqlite3.connect(args[1] / "R2/r2_memory.db")) as db, db:
                    db.execute("UPDATE r2_log_conversations SET id=50 WHERE event_id=1")
                    db.execute("UPDATE sqlite_sequence SET seq=50 WHERE name='r2_log_conversations'")
        with self.assertRaisesRegex(ValueError, "original native archive identity changed"):
            self.matrix(change)
        self.assertEqual([(r["stage"], r["status"]) for r in self.records()],
                         [("legacy-disabled", "passed"), ("legacy-enrolled", "failed")])

    def test_model_start_failure_retained_without_synthetic_pass(self):
        with patch.object(compat.fixture, "serve", side_effect=OSError("model fixture unavailable")):
            with self.assertRaisesRegex(OSError, "model fixture unavailable"):
                compat.matrix(self.base, self.binaries, 10)
        self.assertEqual(self.records(), [{"stage": "model-server-start", "status": "failed", "type": "OSError",
                                          "message": "model fixture unavailable"}])

    def test_runtime_flag_restored_when_environment_setup_fails(self):
        def environment(*args):
            self.assertEqual(os.environ["R2_TEST_COGNITIVE"], "1")
            raise OSError("fixture environment failed")
        with patch.dict(os.environ, {"R2_TEST_COGNITIVE": "original"}), patch.object(
                compat.fixture, "runtime_environment", side_effect=environment):
            with self.assertRaisesRegex(OSError, "fixture environment failed"):
                compat.run_case(self.binaries["old-on"], self.base, "unused", "unused", True, True,
                                self.base / "unused.log", 10)
            self.assertEqual(os.environ["R2_TEST_COGNITIVE"], "original")
        self.assertFalse((self.base / "unused.log").exists())

    def test_child_compiler_ignores_inherited_python_optimization(self):
        source = self.base / "source"
        source.mkdir()
        fake = source / "r2_offline_conversation_integration.py"
        fake.write_text("import os\n"
                        "def compile_core(base, *, source_root, accelerate_reflection, prepared_layout, single_layout):\n"
                        "    assert not prepared_layout and not single_layout\n"
                        "    if not __debug__: raise RuntimeError('assertions disabled')\n"
                        "    assert os.environ['R2_TEST_COGNITIVE'] == '1'\n"
                        "    assert os.environ['R2_TEST_SANITIZERS'] == '0'\n"
                        "    assert not accelerate_reflection\n"
                        "    (base / 'workspace').mkdir()\n"
                        "    (base / 'r2-offline-conversation').write_bytes(b'synthetic compiler output')\n")
        with patch.dict(os.environ, {"PYTHONOPTIMIZE": "2"}), patch.object(compat.fixture, "__file__", str(fake)):
            binary = compat.build(source, self.base, "new-on", True, False)
        self.assertEqual(binary.read_bytes(), b"synthetic compiler output")
        self.assertFalse((self.base / "workspace").exists())
        self.assertTrue((self.base / "new-on.build.log").is_file())

    def test_core_sanitizer_compiler_command_is_nonrecoverable(self):
        for sanitize in ("0", "1"):
            base = self.base / ("compiler-" + sanitize)
            base.mkdir()
            with (patch.dict(os.environ, {"R2_TEST_COGNITIVE": "0", "R2_TEST_SANITIZERS": sanitize}),
                  patch.object(compat.fixture.subprocess, "run") as compiler):
                compat.fixture.compile_core(base, accelerate_reflection=False)
            argv = compiler.call_args.args[0]
            self.assertEqual("-fno-sanitize-recover=all" in argv, sanitize == "1")
            self.assertEqual("-fsanitize=address,undefined" in argv, sanitize == "1")

    def test_failed_build_preserves_completed_binary_and_failure_stage(self):
        def archive(revision, dest):
            dest.mkdir()
            return revision + "-synthetic-sha"
        def build(source, base, name, enabled, sanitize):
            path = base / name
            (base / (name + ".build.log")).write_text("compiler output for " + name)
            if name == "old-on":
                raise subprocess.CalledProcessError(1, ["cc"])
            path.write_bytes(name.encode())
            return path
        with (patch.object(sys, "argv", ["compatibility", "--output-dir", str(self.base)]),
              patch.object(compat, "archive", side_effect=archive),
              patch.object(compat, "build", side_effect=build),
              patch.object(compat, "matrix") as matrix, redirect_stdout(io.StringIO())):
            with self.assertRaises(subprocess.CalledProcessError):
                compat.main()
            matrix.assert_not_called()
        record = json.loads((self.base / "build-evidence.json").read_text())
        self.assertEqual(record["status"], "failed")
        self.assertEqual(record["stage"], "old-on")
        self.assertEqual(set(record["binaries"]), {"old-off"})
        self.assertEqual(record["failure"]["log"], "old-on.build.log")
        self.assertEqual((self.base / "old-on.build.log").read_text(), "compiler output for old-on")

    def test_explicit_output_retains_build_evidence_after_later_failure(self):
        def archive(revision, dest):
            dest.mkdir()
            return revision + "-synthetic-sha"
        def build(source, base, name, enabled, sanitize):
            path = base / name
            path.write_bytes(name.encode())
            return path
        with (patch.object(sys, "argv", ["compatibility", "--output-dir", str(self.base)]),
              patch.object(compat, "archive", side_effect=archive), patch.object(compat, "build", side_effect=build),
              patch.object(compat, "matrix", side_effect=ValueError("injected matrix failure")),
              redirect_stdout(io.StringIO())):
            with self.assertRaisesRegex(ValueError, "injected matrix failure"):
                compat.main()
        record = json.loads((self.base / "build-evidence.json").read_text())
        self.assertEqual(set(record["binaries"]), set(self.binaries))
        self.assertEqual(record["candidate"], "HEAD-synthetic-sha")
        self.assertTrue(all(path.is_file() for path in self.binaries.values()))

    def test_optimized_parent_refuses_acceptance(self):
        result = subprocess.run([sys.executable, "-O", str(Path(compat.__file__).resolve()), "--help"],
                                capture_output=True, text=True, timeout=30)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("compatibility matrix requires Python assertions", result.stderr)


    def test_cleanup_failure_does_not_turn_completed_transitions_into_acceptance(self):
        self.server.shutdown.side_effect = OSError("shutdown failed")
        self.thread.is_alive.return_value = True
        with self.assertRaisesRegex(RuntimeError, "fixture cleanup failed"):
            self.matrix(synthetic_transition)
        records = self.records()
        self.assertEqual(len([r for r in records if r["status"] == "passed"]), 8)
        self.assertEqual([(r["stage"], r["status"]) for r in records[-2:]],
                         [("model-server-shutdown", "failed"), ("model-server-join", "failed")])
        self.server.server_close.assert_called_once()
        self.thread.join.assert_called_once_with(timeout=3)

    def test_cleanup_failure_preserves_original_transition_exception(self):
        self.server.shutdown.side_effect = OSError("shutdown failed")
        def failed(*args, **kwargs):
            raise ValueError("original transition failure")
        with self.assertRaisesRegex(ValueError, "original transition failure"):
            self.matrix(failed)
        self.assertEqual([(r["stage"], r["message"]) for r in self.records()],
                         [("legacy-disabled", "original transition failure"),
                          ("model-server-shutdown", "shutdown failed")])
        self.server.server_close.assert_called_once()
        self.thread.join.assert_called_once_with(timeout=3)


if __name__ == "__main__":
    unittest.main()
