import copy
from pathlib import Path
import tempfile
import unittest

from r2_cognitive_layout_receipts import plan, sha256, summarize, validate_builds, validate_report


REVISION = "a" * 40


def report_for(repeat=3, boundaries=(1, 3), journals=("DELETE", "WAL"), sanitize=False):
    """Synthetic receipts only: no native owner or measured resource result."""
    trials = plan(repeat, boundaries, journals)
    for i, entry in enumerate(trials):
        storage = {"cognitive_sqlite_bytes": 8192, "cognitive_sqlite_allocated_bytes": 8192}
        receipt = {"journal": entry["journal"], "main": {
            "identity": [1, i + 1], "bytes": 4096, "sha256": "b" * 64}, "sidecars": {}}
        semantic = {"decision": {"rows": 1, "sha256": "c" * 64},
                    "stage": [{"rows": 1, "sha256": c * 64} for c in "def"],
                    "result": {"rows": 1, "sha256": "e" * 64},
                    "source_revisions": {"rows": 1, "sha256": "f" * 64}}
        initial = {"decision": {"rows": 1, "sha256": "a" * 64}, "source_stage": copy.deepcopy(semantic["stage"]),
                   "destination_stage": copy.deepcopy(semantic["stage"]) if entry["boundary"] == 3 else
                   [{"rows": 0, "sha256": "0" * 64} for _ in range(3)]}
        entry.update(status="completed", native_before=receipt, native_after=copy.deepcopy(receipt),
                     initial_outcome=initial, outcome={"source_count": 1, "semantic": semantic},
                     measurement={"exit_code": 0, "elapsed_seconds": entry["trial"],
                         "cpu_user_seconds": .1, "cpu_system_seconds": .2, "max_rss_KiB": 100,
                         "minor_faults": 2, "major_faults": 0, "block_input_operations": 0,
                         "block_output_operations": 1, "storage_before": dict(storage),
                         "storage_after": dict(storage), "sampled_cognitive_file_peaks": dict(storage)})
    return {"status": "passed", "revision": REVISION, "repeat": repeat, "sanitize": sanitize,
            "boundaries": list(boundaries), "journals": list(journals), "trials": trials,
            "resource_summaries": summarize(trials, plan(repeat, boundaries, journals))}


class MatchedLayoutReceipts(unittest.TestCase):
    def check(self, report):
        return validate_report(report, REVISION, 3, (1, 3), ("DELETE", "WAL"), False)

    def test_default_matrix_is_complete_balanced_and_summarized(self):
        report = report_for()
        self.assertTrue(self.check(report))
        self.assertEqual(len(report["trials"]), 36)
        self.assertEqual(len(report["resource_summaries"]), 12)
        for start in range(0, 36, 9):
            group = report["trials"][start:start + 9]
            for position in range(3):
                self.assertEqual({entry["layout"] for entry in group[position::3]}, {"one", "three", "four"})
        for summary in report["resource_summaries"]:
            self.assertEqual(summary["trials"], 3)
            self.assertEqual(summary["resources"]["elapsed_seconds"],
                             {"min": 1, "median": 2, "max": 3, "sample_stddev": 1})

    def test_explicit_smaller_plan_is_not_a_default_matrix(self):
        report = report_for(1, (3,), ("WAL",), True)
        self.assertTrue(validate_report(report, REVISION, 1, (3,), ("WAL",), True))
        self.assertEqual(len(report["trials"]), 3)
        with self.assertRaises(ValueError):
            self.check(report)

    def test_missing_duplicate_or_reordered_trial_refused(self):
        for mutation in ("missing", "duplicate", "reordered", "wrong_type", "not_completed"):
            with self.subTest(mutation=mutation):
                report = report_for()
                trials = report["trials"]
                if mutation == "missing":
                    trials.pop()
                elif mutation == "duplicate":
                    trials[1] = copy.deepcopy(trials[0])
                elif mutation == "reordered":
                    trials[0], trials[1] = trials[1], trials[0]
                elif mutation == "wrong_type":
                    trials[0]["trial"] = True
                else:
                    trials[0]["status"] = "started"
                with self.assertRaises(ValueError):
                    self.check(report)

    def test_invalid_owner_exit_or_component_measurement_refused(self):
        for key, value in (("exit_code", False), ("exit_code", 2), ("cpu_user_seconds", -.1),
                           ("cpu_user_seconds", True), ("cpu_system_seconds", float("inf")),
                           ("elapsed_seconds", float("nan"))):
            with self.subTest(key=key, value=value):
                report = report_for()
                report["trials"][0]["measurement"][key] = value
                with self.assertRaises(ValueError):
                    self.check(report)

    def test_changed_report_status_configuration_or_summary_refused(self):
        for key, value in (("status", "failed"), ("failure", {}), ("revision", "b" * 40),
                           ("repeat", 2), ("sanitize", 0), ("boundaries", [3, 1]),
                           ("journals", ["WAL", "DELETE"]), ("resource_summaries", [])):
            with self.subTest(key=key):
                report = report_for()
                report[key] = value
                with self.assertRaises(ValueError):
                    self.check(report)

    def test_native_file_change_and_different_matched_inputs_refused(self):
        report = report_for()
        report["trials"][0]["native_after"]["main"]["identity"][1] += 1
        with self.assertRaises(ValueError):
            self.check(report)
        report = report_for()
        for key in ("native_before", "native_after"):
            report["trials"][1][key]["main"]["sha256"] = "c" * 64
        with self.assertRaises(ValueError):
            self.check(report)

    def test_different_layout_semantic_receipt_refused(self):
        report = report_for()
        report["trials"][1]["outcome"]["semantic"]["source_revisions"]["sha256"] = "a" * 64
        with self.assertRaises(ValueError):
            self.check(report)
        report = report_for()
        report["trials"][1]["outcome"]["source_count"] = 2
        with self.assertRaises(ValueError):
            self.check(report)

    def test_valid_older_report_without_explicit_axis_fields(self):
        report = report_for()
        del report["boundaries"], report["journals"]
        self.assertTrue(self.check(report))

    def test_initial_boundary_and_empty_receipt_refused(self):
        report = report_for()
        entry = report["trials"][0]
        entry["initial_outcome"]["destination_stage"] = entry["outcome"]["semantic"]["stage"]
        with self.assertRaises(ValueError):
            self.check(report)
        report = report_for()
        report["trials"][0]["outcome"]["semantic"]["result"] = {}
        with self.assertRaises(ValueError):
            self.check(report)

    def test_build_receipts_bind_real_files_and_measured_program(self):
        report = report_for()
        with tempfile.TemporaryDirectory() as temp:
            candidate, run = Path(temp) / "candidate", Path(temp) / "run"
            (candidate / "tests").mkdir(parents=True)
            run.mkdir()
            sources = {name: name + ".c" for name in ("seed", "one", "three", "four")}
            report["binaries"] = {}
            for name, source in sources.items():
                source_path = candidate / "tests" / source
                binary = run / (name + "-owner")
                source_path.write_text("/* " + name + " */\n")
                binary.write_bytes(name.encode())
                report["binaries"][name] = {"source_sha256": sha256(source_path), "binary_sha256": sha256(binary)}
            for entry in report["trials"]:
                entry["measurement"]["argv"] = [str(run / (entry["layout"] + "-owner"))]
            validate_builds(report, candidate, run, sources)
            entry = report["trials"][0]
            actual = entry["measurement"]["argv"][0]
            entry["measurement"]["argv"][0] = str(run / "seed-owner")
            with self.assertRaises(ValueError):
                validate_builds(report, candidate, run, sources)
            entry["measurement"]["argv"][0] = actual
            (run / "one-owner").write_bytes(b"changed")
            with self.assertRaises(ValueError):
                validate_builds(report, candidate, run, sources)
            (run / "one-owner").write_bytes(b"one")
            (candidate / "tests" / sources["one"]).write_text("different source")
            with self.assertRaises(ValueError):
                validate_builds(report, candidate, run, sources)

    def test_invalid_plan_controls_refused(self):
        for repeat, boundaries, journals in ((0, (1,), ("WAL",)), (True, (1,), ("WAL",)),
                (1, (1, 1), ("WAL",)), (1, (True,), ("WAL",)),
                (1, (), ("WAL",)), (1, (1,), ("WAL", "WAL"))):
            with self.subTest(repeat=repeat, boundaries=boundaries, journals=journals):
                with self.assertRaises(ValueError):
                    plan(repeat, boundaries, journals)


if __name__ == "__main__":
    unittest.main()
