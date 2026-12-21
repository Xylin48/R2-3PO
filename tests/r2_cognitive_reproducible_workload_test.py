"""Exercise actual local Git archives and child processes, not R2 timing."""
import hashlib
import os
import json
import shutil
from pathlib import Path
import subprocess
import tempfile
import unittest

from r2_cognitive_reproducible_workload import DRIVER, run_revision, acceptance_errors
from r2_cognitive_compatibility import native_owner_case
from r2_cognitive_workload_execution import validate_result
from r2_cognitive_delivery_timeline import DeliveryTimeline
from r2_cognitive_semantic_backlog_test import empty_report
from r2_cognitive_reasoning_observation_test import empty_model_observation
from r2_cognitive_model_observation import ModelObservation, ORIGINAL_CONVERSATION_OPENING
from r2_cognitive_delivery_timeline_test import observation, snapshot, writer_fixture, live_fixture
from r2_cognitive_workload_receipts import projection_completion
from copy import deepcopy
from r2_cognitive_workload_args import parse_workload_args

SCRIPT = '''import argparse, json, sys
from pathlib import Path
assert Path.cwd() == Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument("--history", type=int, default=4096)
parser.add_argument("--output-dir")
args, rest = parser.parse_known_args()
if args.history == 100:
    print("unstructured result")
else:
    report = {"version": "committed", "args": sys.argv[1:], "status": "passed",
              "configuration": {"history": args.history, "turns": 32, "batch": 4, "context": 8192,
                "drain_seconds": 60, "drain_observer": "poll", "drain_interval": .25,
                "concurrent_writes": False, "repeat": 1, "sqlite_profile": False,
                "resource_baseline_window": False, "restart_before_drain": False,
                "restart_foreground": False, "scenario_mix": False,
                "layout_matrix": False, "output_dir": args.output_dir},
              "execution": {"all_planned_trials_completed": True, "failures": [],
                            "incomplete_reasons": [], "planned": []},
              "results": [], "comparison": {"matched_corpus_and_foreground_controls": True,
                                            "mismatches": []}}
    for position, enabled in enumerate((False, True)):
        report["execution"]["planned"].append({"trial": 1, "enabled": enabled, "observer": "poll",
                                                "status": "completed", "stage": "completed",
                                                "result_index": position})
        report["results"].append({"trial": 1, "enabled": enabled,
                                  "drain_observer": "poll" if enabled else "none",
                                  "physical_layout": "three-file" if enabled else "disabled",
                                  "binary_sha256": "a" * 64})
    if args.history == 101 or args.history == 102:
        report["status"] = "failed"
        report["execution"]["all_planned_trials_completed"] = False
    if args.history == 103:
        report["execution"]["planned"].clear()
        report["results"].clear()
    if args.history == 104:
        report["execution"]["planned"][1] = dict(report["execution"]["planned"][0], result_index=1)
        report["results"][1] = report["results"][0]
    if args.history == 105:
        report["results"][1]["physical_layout"] = "four-file"
    if args.history == 106:
        del report["results"][1]["binary_sha256"]
    if args.history == 107:
        report["comparison"]["matched_corpus_and_foreground_controls"] = False
    if args.history == 108:
        report["extra"] = float("nan")
    if args.history == 109:
        report["configuration"]["history"] = 2
    if args.history == 110:
        report["configuration"]["history"] = True
    if args.history == 111:
        del report["configuration"]["context"]
    if args.output_dir:
        (Path(args.output_dir) / "workload-progress.json").write_text(json.dumps(report))
    print(json.dumps(report))
if args.history == 101:
    print("incomplete trial", file=sys.stderr)
    sys.exit(2)
'''


class PinnedWorkloadTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.repo = Path(self.temp.name)
        self.git("init", "-q")
        self.git("config", "user.name", "fixture")
        self.git("config", "user.email", "fixture@example.invalid")
        self.path = self.repo / DRIVER
        self.path.parent.mkdir()
        self.path.write_text(SCRIPT, encoding="utf-8")
        self.git("add", ".")
        self.git("commit", "-qm", "first")
        self.commit = self.git("rev-parse", "HEAD").strip()

    def git(self, *args):
        return subprocess.check_output(["git", "-C", str(self.repo), *args], text=True)

    def test_pins_revision_and_excludes_dirty_worktree(self):
        self.path.write_text('raise RuntimeError("dirty")\n')
        report, status = run_revision(self.repo, self.commit, ["--history", "5"])
        self.assertEqual(status, 0)
        self.assertEqual(report["candidate"], self.commit)
        self.assertEqual(report["driver_sha256"], hashlib.sha256(SCRIPT.encode()).hexdigest())
        self.assertEqual(report["result"]["version"], "committed")
        self.assertEqual(report["result"]["args"], ["--history", "5"])
        self.assertEqual(report["acceptance_errors"], [])
        self.assertEqual(len(report["archive_sha256"]), 64)
        self.assertEqual(self.path.read_text(), 'raise RuntimeError("dirty")\n')

    def test_preserves_incomplete_and_unparsed_results(self):
        report, status = run_revision(self.repo, "HEAD", ["--history", "101"])
        self.assertEqual(status, 2)
        self.assertEqual(report["driver_exit_code"], 2)
        self.assertIn("incomplete trial", report["stderr"])
        self.assertEqual(report["result"]["version"], "committed")
        report, status = run_revision(self.repo, "HEAD", ["--history", "100"])
        self.assertEqual(status, 2)
        self.assertEqual(report["driver_exit_code"], 0)
        self.assertIsNone(report["result"])
        self.assertEqual(report["unparsed_stdout"], "unstructured result\n")

    def test_zero_exit_cannot_accept_incomplete_or_mismatched_report(self):
        for arg in (102, 103, 104, 105, 106, 107):
            with self.subTest(arg=arg):
                report, status = run_revision(self.repo, self.commit, ["--history", str(arg)])
                self.assertEqual(report["driver_exit_code"], 0)
                self.assertEqual(status, 2)
                self.assertIsNotNone(report["result"])
                self.assertTrue(report["acceptance_errors"])

    def test_nonfinite_report_is_retained_as_unparsed(self):
        report, status = run_revision(self.repo, self.commit, ["--history", "108"])
        self.assertEqual(report["driver_exit_code"], 0)
        self.assertEqual(status, 2)
        self.assertIsNone(report["result"])
        self.assertIn("NaN", report["unparsed_stdout"])
        self.assertTrue(report["acceptance_errors"])

    def test_requested_configuration_cannot_be_reduced_or_changed(self):
        for history, field in ((109, "history"), (110, "history"), (111, "context")):
            with self.subTest(history=history):
                report, status = run_revision(self.repo, self.commit, ["--history", str(history)])
                self.assertEqual(status, 2)
                self.assertEqual(report["driver_exit_code"], 0)
                self.assertIn("requested workload configuration differs: " + field, report["acceptance_errors"])
        requested = ["--repeat", "2", "--layout-matrix", "--drain-observer", "paired",
                     "--scenario-mix", "--restart-before-drain", "--restart-foreground",
                     "--concurrent-writes", "--resource-baseline-window", "--drain-seconds", "180"]
        report, status = run_revision(self.repo, self.commit, requested)
        self.assertEqual(status, 2)
        self.assertEqual(report["requested_configuration"], vars(parse_workload_args(requested)))
        for field in ("repeat", "layout_matrix", "drain_observer", "scenario_mix",
                      "restart_before_drain", "restart_foreground", "concurrent_writes",
                      "resource_baseline_window", "drain_seconds"):
            self.assertIn("requested workload configuration differs: " + field, report["acceptance_errors"])

    def test_relative_output_is_retained_outside_the_archive(self):
        evidence = self.repo / "evidence"
        evidence.mkdir()
        previous = Path.cwd()
        try:
            os.chdir(self.repo)
            report, status = run_revision(self.repo, self.commit, ["--output-dir=evidence"])
        finally:
            os.chdir(previous)
        self.assertEqual(status, 0)
        self.assertEqual(report["requested_configuration"]["output_dir"], str(evidence))
        self.assertEqual(report["driver_args"], ["--output-dir=evidence"])
        self.assertEqual(report["effective_driver_args"][-2:], ["--output-dir", str(evidence)])
        self.assertTrue((evidence / "workload-progress.json").is_file())

    def test_output_must_be_empty_and_non_symlink(self):
        for path in (self.repo / "missing", self.repo):
            with self.subTest(path=path), self.assertRaises(SystemExit) as error:
                run_revision(self.repo, self.commit, ["--output-dir", str(path)])
            self.assertEqual(error.exception.code, 2)
        target = self.repo / "empty"
        target.mkdir()
        alias = self.repo / "alias"
        alias.symlink_to(target, target_is_directory=True)
        with self.assertRaises(SystemExit) as error:
            run_revision(self.repo, self.commit, ["--output-dir", str(alias)])
        self.assertEqual(error.exception.code, 2)
        self.assertFalse(any(target.iterdir()))

    def matrix_report(self):
        timeline = DeliveryTimeline()
        final = {10: observation(acknowledged=True), 11: observation(acknowledged=True)}
        timeline.record("drain", 100, 104, snapshot(final, 0), {10, 11})
        writer, live = writer_fixture(), live_fixture(final)
        receipt = timeline.report(writer)
        _, _, content, _ = native_owner_case("detached-restore")
        action_sha256 = hashlib.sha256(content.encode("utf-8")).hexdigest()
        template = {"receipt": {"manifest_sha256": "a" * 64,
                                "original_action_sha256": action_sha256}}
        plan, results = [], []
        for layout in ("disabled", "one-file", "three-file", "four-file"):
            enabled = layout != "disabled"
            trial = {"enabled": enabled, "physical_layout": layout,
                     "drain_observer": "poll" if enabled else "none",
                     "binary_sha256": "b" * 64, "seeded_native_identity": "c" * 64,
                     "template_manifest_sha256": "a" * 64,
                     "original_action_sha256": action_sha256,
                     "delivery_timeline": receipt if enabled else None,
                     "semantic_backlog": empty_report(layout) if enabled else None,
                     "model_observation": empty_model_observation(),
                     "native_writer": writer, "live_drain": live if enabled else None}
            if layout == "four-file":
                trial["closed_projection"] = {"acknowledged": 1, "applied": 1, "head": 1,
                    "ack_digest": "d" * 64, "applied_digest": "d" * 64,
                    "current": True, "current_rows_verified": True}
            validate_result(trial, enabled, "poll", layout, template)
            plan.append({"trial": 1, "enabled": enabled, "physical_layout": layout,
                         "observer": "poll", "status": "completed", "stage": "completed",
                         "result_index": len(results)})
            results.append({**trial, "trial": 1})
        report = {"status": "passed", "configuration": {"repeat": 1,
                  "drain_observer": "poll", "layout_matrix": True},
                  "common_template": template["receipt"], "results": results,
                  "execution": {"all_planned_trials_completed": True, "failures": [],
                                "incomplete_reasons": [], "planned": plan},
                  "comparison": {"matched_corpus_and_foreground_controls": True,
                                 "mismatches": [], "matched_initialized_seed": True,
                                 "closed_projection": projection_completion(results)}}
        return report, template, receipt

    def test_matrix_requires_delivery_evidence_in_execution_and_archive(self):
        report, template, receipt = self.matrix_report()
        self.assertEqual(acceptance_errors(report), [])
        # Report-only historical checks remain distinct from the actual
        # archived acceptance path, which must reconstruct every transcript.
        with tempfile.TemporaryDirectory() as artifacts:
            root = Path(artifacts)
            retained = deepcopy(report)
            _, filename, content, _ = native_owner_case("detached-restore")
            action_bytes = content.encode("utf-8")
            self.assertEqual(retained["common_template"]["original_action_sha256"],
                             hashlib.sha256(action_bytes).hexdigest())
            common = root / "common-source" / "workspace"
            common.mkdir(parents=True)
            (common / filename).write_bytes(action_bytes)
            for trial in retained["results"]:
                layout = trial["physical_layout"]
                base = root / "1" / (layout + "-poll" if trial["enabled"] else "disabled")
                (base / "workspace").mkdir(parents=True)
                (base / "workspace" / filename).write_bytes(action_bytes)
                observer = ModelObservation(ORIGINAL_CONVERSATION_OPENING)
                trial["model_observation"] = observer.retain(base / "model-transcript.json")
                standalone = trial.copy()
                del standalone["trial"]
                validate_result(standalone, trial["enabled"], "poll", layout, template,
                                artifact_root=base)
            self.assertEqual(acceptance_errors(retained, artifact_root=root), [])
            for invalid in (None, "f" * 64):
                changed = deepcopy(retained)
                if invalid is None:
                    del changed["results"][1]["original_action_sha256"]
                else:
                    changed["results"][1]["original_action_sha256"] = invalid
                self.assertTrue(any("trial original action receipt differs" in error
                                    for error in acceptance_errors(changed, artifact_root=root)))
            action = root / "1" / "one-file-poll" / "workspace" / filename
            action.write_bytes(action_bytes + b"changed")
            self.assertTrue(any("retained trial action verification failed" in error
                                for error in acceptance_errors(retained, artifact_root=root)))
            action.write_bytes(action_bytes)
            target = root / "1" / "one-file-poll" / "model-transcript.json"
            original = target.read_bytes()
            target.write_bytes(original + b" ")
            self.assertTrue(any("retained model transcript verification failed" in error
                                for error in acceptance_errors(retained, artifact_root=root)))
            standalone = retained["results"][1].copy()
            del standalone["trial"]
            with self.assertRaisesRegex(ValueError, "transcript digest"):
                validate_result(standalone, True, "poll", "one-file", template,
                                artifact_root=target.parent)
            target.write_bytes(original)
            target.unlink()
            self.assertTrue(any("retained model transcript verification failed" in error
                                for error in acceptance_errors(retained, artifact_root=root)))
        for mutate in (lambda t: t.pop("delivery_timeline"),
                       lambda t: t["delivery_timeline"]["summary"].update(acknowledged_last=1),
                       lambda t: t["native_writer"]["windows"][0].update(event_ids=[99])):
            changed = deepcopy(report)
            mutate(changed["results"][1])
            self.assertIn("matched workload delivery timeline incomplete or inconsistent",
                          acceptance_errors(changed))
            trial = changed["results"][1].copy()
            del trial["trial"]
            with self.assertRaisesRegex(ValueError, "delivery timeline"):
                validate_result(trial, True, "poll", "one-file", template)
        changed = deepcopy(report)
        changed["results"][1]["model_observation"] = None
        self.assertIn("matched workload reasoning offer evidence incomplete or inconsistent", acceptance_errors(changed))
        trial = changed["results"][1].copy()
        del trial["trial"]
        with self.assertRaisesRegex(ValueError, "reasoning offer"):
            validate_result(trial, True, "poll", "one-file", template)
        changed = deepcopy(report)
        changed["results"][1]["semantic_backlog"] = None
        self.assertIn("matched workload semantic backlog evidence incomplete or inconsistent", acceptance_errors(changed))
        trial = changed["results"][1].copy()
        del trial["trial"]
        with self.assertRaisesRegex(ValueError, "semantic backlog"):
            validate_result(trial, True, "poll", "one-file", template)
        changed = deepcopy(report)
        changed["results"][0]["delivery_timeline"] = receipt
        self.assertIn("disabled workload reported cognitive delivery evidence", acceptance_errors(changed))
        trial = changed["results"][0].copy()
        del trial["trial"]
        with self.assertRaisesRegex(ValueError, "disabled workload"):
            validate_result(trial, False, "poll", "disabled", template)

    def test_archived_matrix_verifies_private_and_retained_transcripts(self):
        # Exercise the real parent archive and child process, using the
        # existing controlled matrix receipts and real transcript writer.
        # No native host or resource measurement is implied by this fixture.
        matrix, _, _ = self.matrix_report()
        matrix["configuration"] = vars(parse_workload_args(["--layout-matrix"]))
        (self.path.parent / "matrix-fixture.json").write_text(json.dumps(matrix), encoding="utf-8")
        _, filename, content, _ = native_owner_case("detached-restore")
        (self.path.parent / "matrix-action.json").write_text(
            json.dumps({"filename": filename, "content": content}), encoding="utf-8")
        for name in ("r2_cognitive_model_observation.py", "r2_cognitive_reasoning_observation.py",
                     "r2_cognitive_workload_receipts.py"):
            shutil.copyfile(Path(__file__).with_name(name), self.path.parent / name)
        self.path.write_text('''import argparse, json
from pathlib import Path
from r2_cognitive_model_observation import ModelObservation, ORIGINAL_CONVERSATION_OPENING
parser = argparse.ArgumentParser()
parser.add_argument("--layout-matrix", action="store_true", required=True)
parser.add_argument("--output-dir", type=Path, required=True)
parser.add_argument("--history", type=int, default=4096)
args = parser.parse_args()
report = json.loads(Path(__file__).with_name("matrix-fixture.json").read_text())
report["configuration"].update(output_dir=str(args.output_dir), history=args.history)
action = json.loads(Path(__file__).with_name("matrix-action.json").read_text(encoding="utf-8"))
common = args.output_dir / "common-source" / "workspace"
common.mkdir(parents=True)
(common / action["filename"]).write_bytes(action["content"].encode("utf-8"))
for trial in report["results"]:
    layout = trial["physical_layout"]
    base = args.output_dir / "1" / (layout + "-poll" if trial["enabled"] else "disabled")
    (base / "workspace").mkdir(parents=True)
    (base / "workspace" / action["filename"]).write_bytes(action["content"].encode("utf-8"))
    observer = ModelObservation(ORIGINAL_CONVERSATION_OPENING)
    trial["model_observation"] = observer.retain(base / "model-transcript.json")
target = args.output_dir / "1" / "one-file-poll" / "model-transcript.json"
if args.history == 101:
    target.write_bytes(target.read_bytes() + b" ")
if args.history == 102:
    target.unlink()
if args.history == 103:
    (target.parent / "workspace" / action["filename"]).unlink()
if args.history == 104:
    del report["results"][1]["original_action_sha256"]
if args.history == 105:
    (common / action["filename"]).write_bytes(b"changed")
print(json.dumps(report))
''', encoding="utf-8")
        self.git("add", ".")
        self.git("commit", "-qm", "matrix fixture")
        revision = self.git("rev-parse", "HEAD").strip()
        report, status = run_revision(self.repo, revision, ["--layout-matrix"])
        self.assertEqual(status, 0, report["acceptance_errors"])
        self.assertIsNone(report["requested_configuration"]["output_dir"])
        self.assertFalse(report["transcript_artifact_retention_requested"])
        self.assertFalse(Path(report["effective_configuration"]["output_dir"]).exists())
        for history in (4096, 101, 102, 103, 104, 105):
            with self.subTest(history=history):
                root = self.repo / ("evidence-" + str(history))
                root.mkdir()
                report, status = run_revision(self.repo, revision, [
                    "--layout-matrix", "--history", str(history), "--output-dir", str(root)])
                self.assertEqual(report["driver_exit_code"], 0)
                self.assertTrue(report["transcript_artifact_retention_requested"])
                self.assertEqual(report["effective_configuration"]["output_dir"], str(root))
                self.assertEqual(status, 0 if history == 4096 else 2)
                self.assertTrue((root / "1" / "disabled" / "model-transcript.json").is_file())
                expected = {101: "retained model transcript verification failed",
                            102: "retained model transcript verification failed",
                            103: "retained trial action verification failed",
                            104: "trial original action receipt differs",
                            105: "retained common action verification failed"}
                if history in expected:
                    self.assertTrue(any(expected[history] in error
                                        for error in report["acceptance_errors"]))

    def test_invalid_revision_fails_without_running_driver(self):
        with self.assertRaises(subprocess.CalledProcessError):
            run_revision(self.repo, "missing-revision", [])


if __name__ == "__main__":
    unittest.main()
