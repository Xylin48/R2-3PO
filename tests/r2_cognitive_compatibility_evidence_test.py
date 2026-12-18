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
import r2_cognitive_compatibility_common as common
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

    def test_owner_receipts_require_current_write_path_and_exact_linked_reflection(self):
        workspace = self.base / "workspace"
        request, filename, content, entry = case = compat.native_owner_case("receipt")
        home = workspace / "R2"
        home.mkdir(parents=True)
        (workspace / filename).write_text(content, encoding="utf-8")
        with closing(sqlite3.connect(home / "r2_memory.db")) as db:
            db.executescript("""
                CREATE TABLE r2_log_conversations(user_text, assistant_text);
                CREATE TABLE r2_log_events(id INTEGER PRIMARY KEY, category, event_type,
                                           source, summary, details);
                CREATE TABLE diary_entries(id INTEGER PRIMARY KEY, entry);
                CREATE TABLE r2_sensory_journal_reflection_links(event_id, diary_entry_id);
            """)
            db.execute("INSERT INTO r2_log_conversations VALUES (?,?)", (request, compat.fixture.REPLY))
            db.execute("INSERT INTO diary_entries VALUES (1,?)", (entry,))
            db.execute("INSERT INTO r2_log_events VALUES (1,'filesystem','write_succeeded',"
                       "'filesystem',?,'Workspace write completed.')",
                       (f"write_succeeded: {workspace / 'other' / filename} (success)",))
            db.execute("INSERT INTO r2_log_events VALUES (2,'thinking','reflection_completed',"
                       "'internal_thinking','Private diary reflection was written.','Another reflection.')")
            db.execute("INSERT INTO r2_sensory_journal_reflection_links VALUES (2,1)")
            db.commit()
            with self.subTest(receipt="write"):
                self.assertFalse(compat.owner_write_processed(workspace, case))
            with self.subTest(receipt="diary"):
                self.assertFalse(compat.owner_diary_processed(workspace, case))
            db.execute("UPDATE r2_log_events SET summary=? WHERE id=1",
                       (f"write_succeeded: {workspace / filename} (success)",))
            db.execute("UPDATE r2_log_events SET details=? WHERE id=2", (entry,))
            db.commit()
            self.assertTrue(compat.owner_write_processed(workspace, case))
            self.assertTrue(compat.owner_diary_processed(workspace, case))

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

    def test_extra_native_turn_refuses_transition_and_retains_prior_result(self):
        def extra(*args, **kwargs):
            synthetic_transition(*args, **kwargs)
            if args[3].endswith("legacy-enrolled"):
                with closing(sqlite3.connect(args[1] / "R2/r2_memory.db")) as db, db:
                    event = db.execute(
                        "INSERT INTO r2_log_events(utc_time,local_time,monotonic_ms,category,event_type,summary,source) "
                        "VALUES('2026-12-15 00:00:00','2026-12-15 00:00:00',2,'conversation','conversation_turn','fixture','fixture')"
                    ).lastrowid
                    db.execute("INSERT INTO r2_log_conversations(event_id,user_text,assistant_text) VALUES(?,?,?)",
                               (event, "Unexpected extra turn", compat.fixture.REPLY))
        with self.assertRaisesRegex(AssertionError, "unexpected native turn allocation"):
            self.matrix(extra)
        self.assertEqual([(r["stage"], r["status"]) for r in self.records()],
                         [("legacy-disabled", "passed"), ("legacy-enrolled", "failed")])

    def test_pending_only_extra_turn_refuses_stopped_transition(self):
        def extra(*args, **kwargs):
            synthetic_transition(*args, **kwargs)
            if args[3].endswith("legacy-enrolled"):
                with closing(sqlite3.connect(args[1] / "R2/r2_memory.db")) as db, db:
                    event = db.execute(
                        "INSERT INTO r2_log_events(utc_time,local_time,monotonic_ms,category,event_type,summary,source) "
                        "VALUES('2026-12-15 00:00:00','2026-12-15 00:00:00',2,'conversation','conversation_turn','fixture','fixture')"
                    ).lastrowid
                    db.execute("INSERT INTO r2_log_pending_conversations VALUES(?,?,?)",
                               (event, "Unexpected pending turn", compat.fixture.REPLY))
        with self.assertRaisesRegex(ValueError, "stopped native archive inventory differs"):
            self.matrix(extra)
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

    def build_request(self, *, migration_closure=False):
        (self.base / "old").mkdir()
        (self.base / "new").mkdir()
        return {"baseline": "baseline-synthetic-sha", "candidate": "HEAD-synthetic-sha",
                "sanitize": False, "native_owners": migration_closure,
                "migration_closure": migration_closure, "progress_timeout": 30}

    def test_failed_build_preserves_completed_binary_and_failure_stage(self):
        request = self.build_request()
        def build(source, base, name, enabled, sanitize):
            path = base / name
            (base / (name + ".build.log")).write_text("compiler output for " + name)
            if name == "old-on":
                raise subprocess.CalledProcessError(1, ["cc"])
            path.write_bytes(name.encode())
            return path
        with (patch.object(compat, "build", side_effect=build),
              patch.object(compat, "matrix") as matrix, redirect_stdout(io.StringIO())):
            with self.assertRaises(subprocess.CalledProcessError):
                compat.run_archived_matrix(self.base, request)
            matrix.assert_not_called()
        record = json.loads((self.base / "build-evidence.json").read_text())
        self.assertEqual(record["status"], "failed")
        self.assertEqual(record["stage"], "old-on")
        self.assertEqual(set(record["binaries"]), {"old-off"})
        self.assertEqual(record["failure"]["log"], "old-on.build.log")
        self.assertEqual((self.base / "old-on.build.log").read_text(), "compiler output for old-on")

    def test_explicit_output_retains_build_evidence_after_later_failure(self):
        request = self.build_request()
        def build(source, base, name, enabled, sanitize):
            path = base / name
            path.write_bytes(name.encode())
            return path
        with (patch.object(compat, "build", side_effect=build),
              patch.object(compat, "matrix", side_effect=ValueError("injected matrix failure")),
              redirect_stdout(io.StringIO())):
            with self.assertRaisesRegex(ValueError, "injected matrix failure"):
                compat.run_archived_matrix(self.base, request)
        record = json.loads((self.base / "build-evidence.json").read_text())
        self.assertEqual(set(record["binaries"]), set(self.binaries))
        self.assertEqual(record["candidate"], "HEAD-synthetic-sha")
        self.assertTrue(all(path.is_file() for path in self.binaries.values()))

    def test_requested_migration_cannot_pass_without_closure_verdict(self):
        request = self.build_request(migration_closure=True)
        def build(source, base, name, enabled, sanitize):
            path = base / name
            path.write_bytes(name.encode())
            return path
        with (patch.object(compat, "build", side_effect=build),
              patch.object(compat, "matrix", return_value=None),
              redirect_stdout(io.StringIO())):
            with self.assertRaisesRegex(ValueError, "migration closure produced no verdict"):
                compat.run_archived_matrix(self.base, request)
        self.assertEqual(json.loads((self.base / "build-evidence.json").read_text())["status"], "built")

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



class ArchivedCompatibilityLaunchTests(unittest.TestCase):
    """Real Git archive/child controls with a synthetic verdict writer, not R2."""
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="r2-original-compatibility-launch-")
        self.addCleanup(temp.cleanup)
        self.base = Path(temp.name)
        self.repo = self.base / "repo"
        self.repo.mkdir()
        self.git("init", "-q")
        (self.repo / "baseline").write_text("baseline")
        self.old = self.commit("baseline")
        self.scripts = self.repo / "tests"
        self.scripts.mkdir()
        self.driver = self.scripts / "r2_cognitive_compatibility.py"
        self.probe = self.scripts / "archive_probe.py"
        self.probe.write_text('MARKER = "exact candidate"\n')
        self.driver.write_text(
            'import json\nfrom pathlib import Path\nfrom archive_probe import MARKER\n'
            'def execute_archived(base, request):\n'
            '    assert __debug__ and Path(__file__).parent == base / "new/tests"\n'
            '    assert request["native_owners"] and request["migration_closure"] and request["sanitize"]\n'
            '    assert request["progress_timeout"] == 30\n'
            '    (base / "archive-probe").write_text(MARKER)\n'
            '    (base / "compatibility-verdict.json").write_text(json.dumps('
            '{"request": request, "status": "partial", "returncode": 2}))\n'
            '    return 2\n')
        self.new = self.commit("candidate")
        self.output = self.base / "output"
        self.output.mkdir()

    def git(self, *args):
        return subprocess.check_output(["git", "-C", str(self.repo), *args], text=True).strip()

    def commit(self, message):
        self.git("add", ".")
        self.git("-c", "user.name=R2 fixture", "-c", "user.email=fixture@example.invalid",
                 "-c", "commit.gpgsign=false", "commit", "-qm", message)
        return self.git("rev-parse", "HEAD")

    def run_main(self, *, baseline=None, candidate=None):
        argv = ["compatibility", "--baseline", baseline or self.old,
                "--candidate", candidate or self.new, "--native-owners", "--migration-closure",
                "--sanitize", "--progress-timeout", "30", "--output-dir", str(self.output)]
        with patch.object(common, "REPO", self.repo), patch.object(sys, "argv", argv):
            return compat.main()

    def record(self, name):
        return json.loads((self.output / name).read_text())

    def test_archived_candidate_and_partial_verdict_preserved(self):
        self.probe.write_text('raise RuntimeError("dirty worktree imported")\n')
        dirty = self.git("status", "--porcelain")
        poison = self.base / "poison"
        poison.mkdir()
        (poison / "archive_probe.py").write_text('raise RuntimeError("PYTHONPATH imported")\n')
        with patch.dict(os.environ, {"PYTHONPATH": str(poison), "PYTHONOPTIMIZE": "2"}):
            self.assertEqual(self.run_main(), 2)
        request = self.record("archive-evidence.json")["request"]
        self.assertEqual((request["baseline"], request["candidate"]), (self.old, self.new))
        self.assertEqual((self.output / "archive-probe").read_text(), "exact candidate")
        self.assertEqual(self.record("compatibility-verdict.json")["status"], "partial")
        self.assertEqual(self.record("compatibility-launch.json")["returncode"], 2)
        self.assertEqual(self.git("status", "--porcelain"), dirty)

    def test_archive_failure_retained(self):
        with self.assertRaises(subprocess.CalledProcessError):
            self.run_main(baseline="refs/heads/missing")
        self.assertEqual(self.record("archive-evidence.json")["stage"], "archive-baseline")
        self.assertFalse((self.output / "compatibility-verdict.json").exists())

    def test_successful_child_without_verdict_refused(self):
        self.driver.write_text("def execute_archived(*args): return 0\n")
        new = self.commit("missing verdict")
        with self.assertRaisesRegex(ValueError, "verdict missing or incomplete"):
            self.run_main(candidate=new)
        self.assertEqual(self.record("compatibility-launch.json")["status"], "failed")

    def test_partial_exit_without_verdict_refused(self):
        self.driver.write_text("def execute_archived(*args): return 2\n")
        new = self.commit("missing partial verdict")
        with self.assertRaisesRegex(ValueError, "verdict missing or incomplete"):
            self.run_main(candidate=new)
        self.assertEqual(self.record("compatibility-launch.json")["status"], "failed")


if __name__ == "__main__":
    unittest.main()
