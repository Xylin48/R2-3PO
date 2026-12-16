"""Receipt-level regression for the opt-in original-host V40 layout matrix.

No executable, SQLite owner, or model is simulated as accepted here.
These tests cover the planner and the independently pinned report validator.
"""
import copy
import unittest

from r2_cognitive_workload_execution import layout_trial_plan
from r2_cognitive_reproducible_workload import acceptance_errors
from r2_cognitive_workload_receipts import projection_completion
from r2_cognitive_workload_scenarios import scenario_plan, scenario_phase


def receipt(repeat=2, observer="paired"):
    plan, results = [], []
    for repetition in range(1, repeat + 1):
        for layout, mode in layout_trial_plan(repetition, observer):
            enabled = layout != "disabled"
            plan.append({"trial": repetition, "physical_layout": layout, "observer": mode,
                         "enabled": enabled, "status": "completed", "stage": "completed",
                         "result_index": len(results)})
            results.append({"trial": repetition, "physical_layout": layout, "enabled": enabled,
                            "drain_observer": mode if enabled else "none",
                            "binary_sha256": "b" * 64, "template_manifest_sha256": "a" * 64,
                            "seeded_native_identity": "c" * 64})
            if layout == "four-file":
                results[-1]["closed_projection"] = {
                    "acknowledged": 2, "applied": 2, "head": 2, "current": True,
                    "current_rows_verified": True,
                    "ack_digest": "d" * 64, "applied_digest": "d" * 64}
    return {"status": "passed", "configuration": {"layout_matrix": True, "repeat": repeat,
                                                   "drain_observer": observer},
            "common_template": {"manifest_sha256": "a" * 64},
            "comparison": {"matched_corpus_and_foreground_controls": True, "mismatches": [],
                           "matched_initialized_seed": True,
                           "closed_projection": projection_completion(results)},
            "execution": {"all_planned_trials_completed": True, "failures": [],
                          "incomplete_reasons": [], "planned": plan}, "results": results}


class LayoutMatrixReceiptTests(unittest.TestCase):
    def test_rotation_covers_every_position(self):
        first = layout_trial_plan(1, "paired")
        self.assertEqual(len(set(first)), 7)
        for position in range(7):
            self.assertEqual({layout_trial_plan(rep, "paired")[position] for rep in range(1, 8)}, set(first))
        for mode in ("poll", "endpoints"):
            self.assertEqual(len(set(layout_trial_plan(1, mode))), 4)
        with self.assertRaises(ValueError):
            layout_trial_plan(0, "paired")

    def test_complete_receipt(self):
        for mode in ("paired", "poll", "endpoints"):
            self.assertEqual(acceptance_errors(receipt(observer=mode)), [])

    def test_pending_projection_is_not_accepted_even_with_success_status(self):
        report = receipt()
        trial = next(item for item in report["results"] if item["physical_layout"] == "four-file")
        trial["closed_projection"].update(head=3, current=False, current_rows_verified=False)
        self.assertTrue(acceptance_errors(report))
        report["comparison"]["closed_projection"] = projection_completion(report["results"])
        self.assertTrue(acceptance_errors(report))

    def test_missing_and_duplicate_placement(self):
        report = receipt()
        report["results"].pop()
        self.assertTrue(acceptance_errors(report))
        report = receipt()
        report["execution"]["planned"][2].update(report["execution"]["planned"][1])
        self.assertTrue(acceptance_errors(report))

    def test_restart_foreground_requires_all_receipts(self):
        report = receipt(repeat=1)
        report["configuration"].update(restart_foreground=True, restart_before_drain=True,
                                       scenario_mix=True, turns=6)
        plan = scenario_plan(6, True, restart=True)
        for trial in report["results"]:
            trial["foreground_requests"] = [{"marker": marker, "phase": scenario_phase(kind),
                "scenario": {"kind": kind, "passed": True}} for kind, marker in plan]
            trial["restart"] = {"foreground": {"latency": {"samples": 3},
                "subsequent_latency": {"samples": 2},
                "observations": [{"marker": marker, "event": n + 1}
                                 for n, (_, marker) in enumerate(plan[-3:])]}}
        self.assertEqual(acceptance_errors(report), [])
        for mutation in ("missing", "phase", "duplicate", "timing"):
            changed = copy.deepcopy(report)
            trial = changed["results"][0]
            probe = trial["restart"]["foreground"]
            if mutation == "missing":
                del trial["restart"]["foreground"]
            elif mutation == "phase":
                trial["foreground_requests"][-1]["phase"] = "initial_process"
            elif mutation == "duplicate":
                probe["observations"][-1]["event"] = probe["observations"][0]["event"]
            else:
                probe["latency"]["samples"] = 2
            self.assertTrue(acceptance_errors(changed), mutation)

    def test_source_and_layout_mismatch(self):
        base = receipt()
        for field, value in (("seeded_native_identity", "d" * 64),
                             ("template_manifest_sha256", "e" * 64),
                             ("physical_layout", "other")):
            report = copy.deepcopy(base)
            report["results"][3][field] = value
            self.assertTrue(acceptance_errors(report))
        report = copy.deepcopy(base)
        report["comparison"]["matched_initialized_seed"] = False
        self.assertTrue(acceptance_errors(report))
        report = copy.deepcopy(base)
        report["execution"]["planned"][0]["enabled"] = True
        self.assertTrue(acceptance_errors(report))


if __name__ == "__main__":
    unittest.main()
