"""Test observation grouping without claiming native executable acceptance."""
import unittest

from r2_cognitive_layout_matrix_summary import describe, summarize_matrix


def entry(layout, observer, repetition, index=None):
    value = {"physical_layout": layout, "observer": observer, "trial": repetition,
             "enabled": layout != "disabled", "status": "not_started"}
    if index is not None:
        value.update(status="completed", result_index=index)
    return value


def result(layout, observer, repetition, elapsed, cpu=None, remaining=None):
    return {"physical_layout": layout, "drain_observer": observer, "trial": repetition,
            "enabled": True, "latency": {"p95_ms": elapsed},
            "foreground_resource_delta": {"counter_delta": {"cpu_seconds": cpu}},
            "live_drain": {"cohorts": {"historical": {"last_remaining": remaining}}}}


class LayoutSummaryTests(unittest.TestCase):
    def test_missing_observation_is_not_zero(self):
        self.assertEqual(describe([None, None]), {"trials": 2, "observed": 0, "missing": 2,
                         "min": None, "median": None, "max": None, "sample_stdev": None})
        self.assertEqual(describe([0, None])["median"], 0)
        self.assertIsNone(describe([1])["sample_stdev"])
        for invalid in (float("inf"), float("nan"), True, -1):
            with self.assertRaises(ValueError):
                describe([invalid])

    def test_group_repetition_and_failure(self):
        plan = [entry("one-file", "poll", 1, 0), entry("one-file", "endpoints", 1, 1),
                entry("one-file", "poll", 2, 2), entry("one-file", "endpoints", 2),
                entry("four-file", "poll", 1)]
        plan[-1].update(status="failed", stage="compile")
        results = [result("one-file", "poll", 1, 4, 2, 3),
                   result("one-file", "endpoints", 1, 40, None, 0),
                   result("one-file", "poll", 2, 8, None, 0)]
        groups = {(g["physical_layout"], g["observer"]): g for g in summarize_matrix(results, plan)["groups"]}
        poll = groups["one-file", "poll"]
        self.assertEqual(poll["metrics"]["foreground_p95_ms"]["median"], 6)
        self.assertEqual(poll["metrics"]["foreground_cpu_seconds"]["observed"], 1)
        self.assertEqual(poll["drain_cohorts"]["historical"]["last_remaining"]["max"], 3)
        endpoints = groups["one-file", "endpoints"]
        self.assertEqual((endpoints["planned"], endpoints["completed"]), (2, 1))
        self.assertEqual(endpoints["metrics"]["foreground_p95_ms"]["median"], 40)
        failed = groups["four-file", "poll"]
        self.assertEqual(failed["completed"], 0)
        self.assertIsNone(failed["metrics"]["foreground_p95_ms"]["median"])
        self.assertEqual(failed["statuses"][0]["stage"], "compile")

    def test_result_identity_mismatch(self):
        with self.assertRaises(ValueError):
            summarize_matrix([result("one-file", "poll", 1, 4)],
                             [entry("four-file", "poll", 1, 0)])


if __name__ == "__main__":
    unittest.main()
