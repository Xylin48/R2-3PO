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
    print(json.dumps({"version": "committed", "args": sys.argv[1:]}))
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
        self.assertEqual(report["result"], {"version": "committed", "args": ["--history", "5"]})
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

    def test_invalid_revision_fails_without_running_driver(self):
        with self.assertRaises(subprocess.CalledProcessError):
            run_revision(self.repo, "missing-revision", [])


if __name__ == "__main__":
    unittest.main()
