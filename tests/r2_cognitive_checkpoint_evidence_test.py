"""Detached runner accounting tests; not original C-owner execution."""
import json
from pathlib import Path
import tempfile
import unittest

from r2_cognitive_checkpoint_evidence import CheckpointEvidence, case_plan


class EvidenceTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def records(self):
        return [json.loads(line) for line in (self.root / "checkpoint-cases.jsonl").read_text().splitlines()]

    def test_complete_matrix_and_retained_directories(self):
        evidence = CheckpointEvidence(output_dir=self.root)
        self.assertEqual(len(evidence.plan), 32)
        self.assertEqual(len(set(evidence.plan)), 32)
        with evidence.run():
            for boundary in (1, 2, 3, 4):
                with evidence.directory(boundary) as directory:
                    (directory / "fixture").write_text(str(boundary))
                for key in evidence.plan:
                    if key[0] == boundary:
                        evidence.passed(*key)
        records = self.records()
        self.assertEqual(records[-1], {"status": "passed", "completed": 32, "expected": 32})
        self.assertEqual([tuple(record["case"]) for record in records[1:-1]], list(case_plan()))
        self.assertEqual((self.root / "boundary-4/fixture").read_text(), "4")

    def test_missing_case_and_failure_preserve_progress(self):
        evidence = CheckpointEvidence([2], self.root)
        with self.assertRaisesRegex(ValueError, "explicit case plan"):
            with evidence.run():
                with evidence.directory(2) as directory:
                    (directory / "failure-context").write_text("retained")
                evidence.passed(*evidence.plan[0])
        record = self.records()[-1]
        self.assertEqual(record["status"], "failed")
        self.assertEqual(record["completed"], 1)
        self.assertEqual(tuple(record["next_case"]), evidence.plan[1])
        self.assertTrue((self.root / "boundary-2/failure-context").is_file())

    def test_duplicate_or_out_of_order_case_is_refused(self):
        evidence = CheckpointEvidence([1], self.root)
        with self.assertRaisesRegex(ValueError, "unexpected checkpoint case"):
            with evidence.run():
                evidence.passed(*evidence.plan[0])
                evidence.passed(*evidence.plan[0])
        self.assertEqual(self.records()[-1]["completed"], 1)

    def test_ephemeral_mode_and_invalid_boundaries(self):
        evidence = CheckpointEvidence([4])
        with evidence.run():
            with evidence.directory(4) as directory:
                self.assertTrue(directory.is_dir())
            self.assertFalse(directory.exists())
            for key in evidence.plan:
                evidence.passed(*key)
        for invalid in ([], [1, 1], [True], [5]):
            with self.assertRaises(ValueError):
                case_plan(invalid)

    def test_nonempty_or_symlink_output_refused(self):
        (self.root / "existing").write_text("unchanged")
        with self.assertRaises(ValueError):
            CheckpointEvidence(output_dir=self.root)
        directory = self.root / "empty"
        directory.mkdir()
        link = self.root / "link"
        link.symlink_to(directory, target_is_directory=True)
        with self.assertRaises(ValueError):
            CheckpointEvidence(output_dir=link)
        self.assertEqual((self.root / "existing").read_text(), "unchanged")


if __name__ == "__main__":
    unittest.main()
