"""V40 orchestration regressions using explicit synthetic trial results."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from r2_cognitive_workload_execution import execute_workload, trial_plan, retain_report
from r2_cognitive_workload_receipts import corpus_receipt, foreground_request

ROW = ("conversation", "conversation_turn", "r2_talk", "turn", "reply")


class Server:
    server_port = 12345

    def __init__(self, events, fail_shutdown=False):
        self.events = events
        self.fail_shutdown = fail_shutdown

    def shutdown(self):
        self.events.append("shutdown")
        if self.fail_shutdown:
            raise OSError("injected shutdown failure")

    def server_close(self):
        self.events.append("close")


class Thread:
    def __init__(self, events, alive=False):
        self.events = events
        self.alive = alive

    def join(self, timeout):
        self.events.append(("join", timeout))

    def is_alive(self):
        return self.alive


def result(enabled, observer, *, row=ROW, overlap=1, drained=True, live=True):
    return {"enabled": enabled, "drain_observer": observer if enabled else "none",
            "physical_layout": "three-file" if enabled else "disabled",
            "corpus": corpus_receipt({1: row}, {"foreground": [1]}, None),
            "foreground_requests": [foreground_request({"model": "fixture", "options": {},
                "messages": [{"role": "user", "content": "turn"}]}, "turn")],
            "native_writer": {"transactions_overlapping_foreground": overlap},
            "drained": drained if enabled else None, "drained_at_last_live_sample": live if enabled else None}


class WorkloadExecutionTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="r2-workload-execution-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.events = []
        self.args = SimpleNamespace(repeat=2, drain_observer="paired", concurrent_writes=True)

    def serve(self):
        self.events.append("serve")
        return Server(self.events), Thread(self.events)

    def compile(self, base, *, accelerate_reflection):
        self.assertFalse(accelerate_reflection)
        self.assertTrue(base.is_dir())
        self.events.append(("compile", base.name, os.environ["R2_TEST_COGNITIVE"]))
        return base / "synthetic-binary"

    def trial(self, base, binary, url, enabled, args, observer):
        self.assertEqual(binary, base / "synthetic-binary")
        self.assertEqual(url, "http://127.0.0.1:12345")
        self.assertIs(args, self.args)
        self.assertEqual(os.environ["R2_TEST_COGNITIVE"], str(int(enabled)))
        self.events.append(("trial", enabled, observer))
        return result(enabled, observer)

    def execute(self, *, serve=None, compile_core=None, trial=None, retain=False):
        report, status = execute_workload(self.root, self.args, serve or self.serve,
                                          compile_core or self.compile, trial or self.trial, retain=retain)
        json.dumps(report, allow_nan=False)
        return report, status

    def test_exact_complete_plan_and_original_order(self):
        with patch.dict(os.environ, {"R2_TEST_COGNITIVE": "original"}):
            report, status = self.execute()
            self.assertEqual(os.environ["R2_TEST_COGNITIVE"], "original")
        self.assertEqual(status, 0)
        plan = report["execution"]["planned"]
        expected = [(r, enabled, observer) for r in (1, 2) for enabled, observer in trial_plan(r, "paired")]
        self.assertEqual([(p["trial"], p["enabled"], p["observer"]) for p in plan], expected)
        self.assertEqual([p["result_index"] for p in plan], list(range(6)))
        self.assertTrue(all(p["status"] == "completed" for p in plan))
        self.assertTrue(report["execution"]["all_planned_trials_completed"])
        self.assertTrue(report["comparison"]["matched_corpus_and_foreground_controls"])
        self.assertEqual(self.events[-3:], ["shutdown", "close", ("join", 3)])

    def test_actual_child_compile_failure_retains_earlier_result(self):
        def compile_core(base, *, accelerate_reflection):
            binary = self.compile(base, accelerate_reflection=accelerate_reflection)
            if base.name == "enabled-poll":
                subprocess.run([sys.executable, "-c", "raise SystemExit(7)"], check=True)
            return binary
        with patch.dict(os.environ):
            os.environ.pop("R2_TEST_COGNITIVE", None)
            report, status = self.execute(compile_core=compile_core)
            self.assertNotIn("R2_TEST_COGNITIVE", os.environ)
        self.assertEqual(status, 2)
        plan = report["execution"]["planned"]
        self.assertEqual([p["status"] for p in plan], ["completed", "failed"] + ["not_started"] * 4)
        self.assertEqual(len(report["results"]), 1)
        self.assertIsNone(report["comparison"])
        self.assertEqual(plan[1]["failure"]["stage"], "compile")
        self.assertEqual(plan[1]["failure"]["type"], "CalledProcessError")
        self.assertIn("7", plan[1]["failure"]["message"])
        self.assertEqual(len([e for e in self.events if isinstance(e, tuple) and e[0] == "compile"]), 2)
        self.assertEqual(self.events[-3:], ["shutdown", "close", ("join", 3)])

    def test_trial_failure_is_not_retried(self):
        def trial(base, binary, url, enabled, args, observer):
            value = self.trial(base, binary, url, enabled, args, observer)
            if enabled:
                raise AssertionError("original foreground invariant failed")
            return value
        report, status = self.execute(trial=trial)
        self.assertEqual(status, 2)
        self.assertEqual(len(report["results"]), 1)
        failed = report["execution"]["planned"][1]["failure"]
        self.assertEqual(failed["stage"], "trial")
        self.assertIn("foreground invariant failed", failed["traceback"])
        self.assertIsNone(report["comparison"])

    def test_result_identity_and_serialization_are_required(self):
        for invalid in ({"enabled": False}, {"drain_observer": "wrong"}, {"physical_layout": "one-file"},
                        {"trial": 9}, {"invalid": float("nan")}):
            with self.subTest(invalid=invalid), tempfile.TemporaryDirectory() as tmp:
                self.root = Path(tmp)
                def trial(base, binary, url, enabled, args, observer):
                    value = self.trial(base, binary, url, enabled, args, observer)
                    return {**value, **invalid} if enabled else value
                report, status = self.execute(trial=trial)
                self.assertEqual(status, 2)
                self.assertEqual(len(report["results"]), 1)
                self.assertEqual(report["execution"]["planned"][1]["failure"]["stage"], "result-validation")
                self.assertIsNone(report["comparison"])

    def test_start_failure_keeps_exact_unstarted_inventory(self):
        def serve():
            raise OSError("loopback server unavailable")
        report, status = self.execute(serve=serve)
        self.assertEqual(status, 2)
        self.assertEqual(report["results"], [])
        self.assertTrue(all(p["status"] == "not_started" for p in report["execution"]["planned"]))
        self.assertEqual(report["execution"]["failures"][0]["stage"], "model-server-start")

    def test_cleanup_failures_preserve_completed_evidence(self):
        report, status = self.execute(serve=lambda: (Server(self.events, True), Thread(self.events, True)))
        self.assertEqual(status, 2)
        self.assertEqual(len(report["results"]), 6)
        self.assertTrue(report["execution"]["all_planned_trials_completed"])
        self.assertEqual([f["stage"] for f in report["execution"]["failures"]],
                         ["model-server-shutdown", "model-server-join"])
        self.assertEqual(self.events[-3:], ["shutdown", "close", ("join", 3)])

    def test_complete_trials_can_fail_acceptance_without_losing_results(self):
        def trial(base, binary, url, enabled, args, observer):
            return result(enabled, observer, row=(*ROW[:-1], "different reply") if enabled else ROW,
                          overlap=0 if enabled else 1, live=not enabled)
        report, status = self.execute(trial=trial)
        self.assertEqual(status, 2)
        self.assertEqual(len(report["results"]), 6)
        self.assertTrue(report["execution"]["all_planned_trials_completed"])
        self.assertFalse(report["comparison"]["matched_corpus_and_foreground_controls"])
        self.assertEqual(report["execution"]["incomplete_reasons"], [
            "corpus or foreground controls differ", "concurrent writer did not overlap foreground",
            "enabled live drain incomplete"])

    def test_comparison_exception_retains_completed_results(self):
        def trial(base, binary, url, enabled, args, observer):
            value = result(enabled, observer)
            if enabled:
                value["foreground_requests"] = []
            return value
        report, status = self.execute(trial=trial)
        self.assertEqual(status, 2)
        self.assertEqual(len(report["results"]), 6)
        self.assertIsNone(report["comparison"])
        self.assertEqual(report["execution"]["failures"][0]["stage"], "comparison")
        self.assertIn("comparison evidence invalid", report["execution"]["incomplete_reasons"])


    def test_paired_order_rotates_every_mode_through_every_position(self):
        plans = [trial_plan(repetition, "paired") for repetition in range(1, 7)]
        self.assertEqual(len(set(plans)), 6)
        expected = set(plans[0])
        for offset in (0, 3):
            for position in range(3):
                self.assertEqual({plan[position] for plan in plans[offset:offset+3]}, expected)
        for invalid in (0, -1, True):
            with self.assertRaises(ValueError):
                trial_plan(invalid, "paired")

    def read_progress(self):
        return json.loads((self.root / "workload-progress.json").read_text())

    def test_retained_progress_before_compile_and_after_trial_failure(self):
        def compile_core(base, *, accelerate_reflection):
            current = self.read_progress()
            self.assertEqual(current["status"], "running")
            entry, = [p for p in current["execution"]["planned"] if p["status"] == "started"]
            self.assertEqual(entry["stage"], "compile")
            return self.compile(base, accelerate_reflection=accelerate_reflection)

        def trial(base, binary, url, enabled, args, observer):
            current = self.read_progress()
            entry, = [p for p in current["execution"]["planned"] if p["status"] == "started"]
            self.assertEqual(entry["stage"], "trial")
            if enabled:
                self.assertEqual(len(current["results"]), 1)
                (base / "trial.log").write_text("actual failure evidence")
                raise RuntimeError("original trial failure")
            return self.trial(base, binary, url, enabled, args, observer)

        report, status = self.execute(compile_core=compile_core, trial=trial, retain=True)
        self.assertEqual(status, 2)
        self.assertEqual(report["status"], "failed")
        self.assertEqual(self.read_progress(), report)
        self.assertEqual((self.root / "1/enabled-poll/trial.log").read_text(), "actual failure evidence")
        self.assertFalse(list(self.root.glob(".workload-progress-*")))

    def test_interruption_retains_previous_results_and_restores_environment(self):
        def trial(base, binary, url, enabled, args, observer):
            if enabled:
                raise KeyboardInterrupt("fixture interruption")
            return self.trial(base, binary, url, enabled, args, observer)
        with patch.dict(os.environ, {"R2_TEST_COGNITIVE": "original"}):
            with self.assertRaises(KeyboardInterrupt):
                self.execute(trial=trial, retain=True)
            self.assertEqual(os.environ["R2_TEST_COGNITIVE"], "original")
        report = self.read_progress()
        self.assertEqual(report["status"], "interrupted")
        self.assertEqual(len(report["results"]), 1)
        self.assertEqual(report["execution"]["planned"][1]["status"], "interrupted")
        self.assertEqual(report["execution"]["planned"][1]["failure"]["stage"], "trial")
        self.assertFalse(report["execution"]["all_planned_trials_completed"])
        self.assertEqual(self.events[-3:], ["shutdown", "close", ("join", 3)])

    def test_atomic_progress_preserves_previous_valid_image(self):
        retain_report(self.root, {"status": "running", "results": []})
        before = self.read_progress()
        with self.assertRaises(ValueError):
            retain_report(self.root, {"invalid": float("nan")})
        self.assertEqual(self.read_progress(), before)
        self.assertFalse(list(self.root.glob(".workload-progress-*")))

    def test_retained_directory_refusal_does_not_start_server(self):
        (self.root / "existing").write_text("original")
        with self.assertRaisesRegex(ValueError, "empty regular directory"):
            self.execute(retain=True)
        self.assertEqual(self.events, [])
        self.assertEqual((self.root / "existing").read_text(), "original")

    def test_optimized_python_cannot_accept_workload(self):
        code = (
            "from r2_cognitive_workload_execution import execute_workload; "
            "execute_workload(None, None, None, None, None)"
        )
        child = subprocess.run([sys.executable, "-O", "-c", code],
                               cwd=Path(__file__).resolve().parent, capture_output=True, text=True)
        self.assertNotEqual(child.returncode, 0)
        self.assertIn("mixed workload acceptance requires Python assertions", child.stderr)


if __name__ == "__main__":
    unittest.main()
