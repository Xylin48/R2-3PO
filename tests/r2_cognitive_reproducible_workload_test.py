"""Exercise actual local Git archives and child processes, not R2 timing."""
import hashlib
from pathlib import Path
import subprocess
import tempfile
import unittest

from r2_cognitive_reproducible_workload import DRIVER, run_revision

SCRIPT = '''import json, sys
from pathlib import Path
assert Path.cwd() == Path(__file__).resolve().parents[1]
if "--invalid" in sys.argv:
    print("unstructured result")
else:
    report = {"version": "committed", "args": sys.argv[1:], "status": "passed",
              "configuration": {"repeat": 1, "drain_observer": "poll"},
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
    if "--fail" in sys.argv or "--false-success" in sys.argv:
        report["status"] = "failed"
        report["execution"]["all_planned_trials_completed"] = False
    if "--empty-plan" in sys.argv:
        report["execution"]["planned"].clear()
        report["results"].clear()
    if "--duplicate" in sys.argv:
        report["execution"]["planned"][1] = dict(report["execution"]["planned"][0], result_index=1)
        report["results"][1] = report["results"][0]
    if "--wrong-result" in sys.argv:
        report["results"][1]["physical_layout"] = "four-file"
    if "--missing-binary" in sys.argv:
        del report["results"][1]["binary_sha256"]
    if "--unmatched" in sys.argv:
        report["comparison"]["matched_corpus_and_foreground_controls"] = False
    if "--nan" in sys.argv:
        report["extra"] = float("nan")
    print(json.dumps(report))
if "--fail" in sys.argv:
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
        report, status = run_revision(self.repo, "HEAD", ["--fail"])
        self.assertEqual(status, 2)
        self.assertEqual(report["driver_exit_code"], 2)
        self.assertIn("incomplete trial", report["stderr"])
        self.assertEqual(report["result"]["version"], "committed")
        report, status = run_revision(self.repo, "HEAD", ["--invalid"])
        self.assertEqual(status, 2)
        self.assertEqual(report["driver_exit_code"], 0)
        self.assertIsNone(report["result"])
        self.assertEqual(report["unparsed_stdout"], "unstructured result\n")

    def test_zero_exit_cannot_accept_incomplete_or_mismatched_report(self):
        for arg in ("--false-success", "--empty-plan", "--duplicate", "--wrong-result",
                    "--missing-binary", "--unmatched"):
            with self.subTest(arg=arg):
                report, status = run_revision(self.repo, self.commit, [arg])
                self.assertEqual(report["driver_exit_code"], 0)
                self.assertEqual(status, 2)
                self.assertIsNotNone(report["result"])
                self.assertTrue(report["acceptance_errors"])

    def test_nonfinite_report_is_retained_as_unparsed(self):
        report, status = run_revision(self.repo, self.commit, ["--nan"])
        self.assertEqual(report["driver_exit_code"], 0)
        self.assertEqual(status, 2)
        self.assertIsNone(report["result"])
        self.assertIn("NaN", report["unparsed_stdout"])
        self.assertTrue(report["acceptance_errors"])

    def test_invalid_revision_fails_without_running_driver(self):
        with self.assertRaises(subprocess.CalledProcessError):
            run_revision(self.repo, "missing-revision", [])


if __name__ == "__main__":
    unittest.main()
