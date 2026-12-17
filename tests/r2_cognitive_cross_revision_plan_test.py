"""Receipt-level cross-revision workload tests; not actual R2 measurement."""
from copy import deepcopy
import unittest

from r2_cognitive_cross_revision_plan import (
    cross_revision_plan, cross_revision_summary, evaluate_cross_revision,
)
from r2_cognitive_workload_receipts import corpus_receipt, foreground_request
from r2_cognitive_delivery_timeline import DeliveryTimeline
from r2_cognitive_semantic_backlog_test import empty_report
from r2_cognitive_reasoning_observation_test import empty_model_observation
from r2_cognitive_delivery_timeline_test import observation, snapshot, writer_fixture, live_fixture
from r2_cognitive_scheduler_lane_observation import LANES, SCOPE, AUX_SCOPE, OPTIONAL_FIELDS, PROBE_FIELDS
from r2_cognitive_workload_scenarios import scenario_plan, scenario_phase

REVISIONS = {"baseline": "a"*40, "candidate": "b"*40}


def lane_fixture(layout):
    lanes = {name: {"attempts": 0, "progress": 0, "blocked": 0, "yielded": 0}
             for name in LANES[layout]}
    lanes["maintenance"].update(attempts=3, progress=2)
    return {"layout": layout, "scope": SCOPE, "lanes": lanes, "attempts": 3}


def scheduler_fixture(layout):
    result = {"units": 3, "optional": 2}
    if layout != "three-file":
        result["model_attempts"] = 1
    return result


def aux_fixture(layout):
    optional = {name: dict.fromkeys(OPTIONAL_FIELDS, 0) for name in ("formation", "reasoning")}
    optional["formation"].update(visits=2, consumed=1, model_attempts=1, accepted=1)
    optional["reasoning"].update(visits=2, consumed=1, preparation_progress=1)
    return {"layout": layout, "scope": AUX_SCOPE, "optional": optional, "probes": dict.fromkeys(PROBE_FIELDS, 0)}


def report_fixture(repeat=2, observer="paired", scenario=False):
    config = {"repeat": repeat, "drain_observer": observer, "layout_matrix": True,
              "concurrent_writes": True, "scenario_mix": scenario,
              "turns": 6, "restart_before_drain": scenario, "restart_foreground": scenario}
    plan, results = cross_revision_plan(repeat, observer), []
    requests = []
    for kind, marker in scenario_plan(6, scenario, restart=scenario):
        request = foreground_request({"model": "fixture", "options": {"num_ctx": 8192},
            "messages": [{"role": "user", "content": marker}]}, marker)
        request.update(phase=scenario_phase(kind), scenario={"kind": kind, "passed": True})
        requests.append(request)
    corpus = corpus_receipt({1: ("conversation", "conversation_turn", "r2_talk", "original", "reply")},
                            {"initial": {1}}, b"g"*16)
    for entry in plan:
        source, enabled, layout, mode = (entry[k] for k in ("source", "enabled", "physical_layout", "observer"))
        legacy = source == "baseline"
        entry.update(status="completed", result_index=len(results), binary_sha256="d"*64)
        trial = {"trial": entry["trial"], "source": source, "source_revision": REVISIONS[source],
                 "enabled": enabled, "physical_layout": layout, "drain_observer": mode if enabled else "none",
                 "binary_sha256": entry["binary_sha256"], "template_manifest_sha256": "e"*64,
                 "model_observation": empty_model_observation(),
                 "seeded_native_identity": "f"*64, "common_source_preserved": True,
                 "telemetry": "historical-baseline" if legacy else "candidate",
                 "scheduler": None if legacy or not enabled else scheduler_fixture(layout),
                 "scheduler_lanes": None if legacy or not enabled else lane_fixture(layout),
                 "scheduler_aux": None if legacy or not enabled else aux_fixture(layout),
                 "topic_timing": None if legacy else {"native_selection": {"p95_ms": 3}},
                 "restart": {"previous_scheduler": None if legacy or not enabled else scheduler_fixture(layout),
                             "previous_scheduler_lanes": None if legacy or not enabled else lane_fixture(layout),
                             "previous_scheduler_aux": None if legacy or not enabled else aux_fixture(layout),
                             "foreground": {"topic_timing": None}} if scenario else None,
                 "drained": True if enabled else None, "drained_at_last_live_sample": True if enabled else None,
                 "native_writer": {"transactions_overlapping_foreground": 1,
                                   "windows": [{"offer_to_acquire_ms": 8 if legacy else 4}]},
                 "live_drain": {"cohorts": {"historical": {"initial_remaining": 3,
                     "last_remaining": 0, "first_complete_ms": 15 if legacy else 5}}} if enabled else None,
                 "corpus": deepcopy(corpus), "foreground_requests": deepcopy(requests),
                 "latency": {"p95_ms": 20 if legacy else 10}}
        if enabled:
            events = {10: observation(1, True, True, True), 11: observation(1, True, True, True)}
            timeline = DeliveryTimeline()
            timeline.record("drain", 100, 104, snapshot(events, 0), {10, 11})
            trial["native_writer"].update(writer_fixture())
            trial["native_writer"]["windows"][0]["offer_to_acquire_ms"] = 8 if legacy else 4
            trial["native_writer"]["windows"][1]["offer_to_acquire_ms"] = 8 if legacy else 4
            trial["live_drain"]["cohorts"]["historical"].update(total=2)
            live = live_fixture(events)
            trial["live_drain"]["cohorts"]["appended"] = live["cohorts"]["appended"]
            trial["live_drain"]["event_stages"] = live["event_stages"]
            trial["delivery_timeline"] = timeline.report(trial["native_writer"])
        if enabled and not legacy:
            trial["semantic_backlog"] = empty_report(layout,scenario)
        if layout == "four-file":
            trial["closed_projection"] = {"acknowledged": 1, "applied": 1, "head": 1,
                "ack_digest": "c"*64, "applied_digest": "c"*64, "current": True, "current_rows_verified": True}
        results.append(trial)
    return {"configuration": config, "revisions": REVISIONS.copy(), "planned": plan,
            "results": results, "failures": [], "common_template": {"manifest_sha256": "e"*64}}


class CrossRevisionPlanTests(unittest.TestCase):
    def test_requested_plan_rotates_and_never_builds_historical_experiments(self):
        self.assertEqual(len(cross_revision_plan(1, "paired")), 10)
        plan = cross_revision_plan(10, "paired")
        first = {(x["source"], x["physical_layout"], x["observer"]) for x in plan[:10]}
        for position in range(10):
            self.assertEqual({(x["source"], x["physical_layout"], x["observer"])
                              for x in plan[position::10]}, first)
        self.assertFalse(any(x["source"] == "baseline" and x["physical_layout"] in ("one-file", "four-file")
                             for x in plan))
        self.assertEqual(len(cross_revision_plan(1, "endpoints")), 6)

    def test_complete_matching_receipt_and_separate_measurement_groups(self):
        for observer in ("poll", "endpoints", "paired"):
            report = report_fixture(observer=observer, scenario=True)
            self.assertEqual(evaluate_cross_revision(report, report["configuration"], REVISIONS), [])
            groups = cross_revision_summary(report["results"], report["planned"])["groups"]
            for group in groups:
                legacy = group["source"] == "baseline"
                self.assertEqual(group["completed"], 2)
                self.assertEqual(group["metrics"]["foreground_p95_ms"]["median"], 20 if legacy else 10)
                self.assertEqual(group["metrics"]["native_selection_p95_ms"]["observed"], 0 if legacy else 2)
                self.assertEqual(group["metrics"]["writer_max_offer_to_acquire_ms"]["median"], 8 if legacy else 4)
                if group["physical_layout"] != "disabled":
                    self.assertEqual(group["drain_cohorts"]["historical"]["first_complete_ms"]["median"],
                                     15 if legacy else 5)
                for status in group["statuses"]:
                    self.assertEqual(report["planned"][status["plan_index"]]["source"], group["source"])

    def test_requested_inventory_and_revision_identity_cannot_be_reduced(self):
        report = report_fixture()
        config = report["configuration"].copy()
        for mutate in (lambda r: r["configuration"].update(repeat=1),
                       lambda r: r["planned"].pop(),
                       lambda r: r["results"].pop(),
                       lambda r: r["results"][0].update(source_revision="c"*40),
                       lambda r: r["results"][1].update(seeded_native_identity="a"*64),
                       lambda r: r["planned"][0].update(binary_sha256="b"*64)):
            altered = deepcopy(report)
            mutate(altered)
            self.assertTrue(evaluate_cross_revision(altered, config, REVISIONS))

    def test_failure_missing_telemetry_and_incomplete_drain_never_pass(self):
        report = report_fixture(scenario=True)
        for mutate in (
            lambda r: r["results"][0].update(topic_timing={"native_selection": {"p95_ms": 0}}),
            lambda r: r["results"][1].update(drained_at_last_live_sample=False),
            lambda r: next(x for x in r["results"] if x["enabled"]).update(delivery_timeline=None),
            lambda r: next(x for x in r["results"] if x["enabled"]).update(model_observation=None),
            lambda r: next(x for x in r["results"] if x["enabled"] and x["source"] == "candidate").update(semantic_backlog=None),
            lambda r: next(x for x in r["results"] if x["enabled"] and x["source"] == "candidate")["semantic_backlog"]["final"].update(candidates=1),
            lambda r: next(x for x in r["results"] if x["enabled"])["delivery_timeline"]["summary"].update(acknowledged_last=0),
            lambda r: r["results"][2]["foreground_requests"][-1]["scenario"].update(passed=False),
            lambda r: r["results"][3].update(common_source_preserved=False),
            lambda r: r["results"][4].update(native_writer={"transactions_overlapping_foreground": 0}),
            lambda r: next(x for x in r["results"] if x["scheduler_lanes"] is not None).update(scheduler_lanes=None),
            lambda r: next(x for x in r["results"] if x["scheduler_lanes"] is not None)["restart"].update(previous_scheduler_lanes=None),
            lambda r: next(x for x in r["results"] if x["source"] == "baseline").update(scheduler_lanes=lane_fixture("three-file")),
            lambda r: next(x for x in r["results"] if x["scheduler_aux"] is not None).update(scheduler_aux=None),
            lambda r: next(x for x in r["results"] if x["scheduler_aux"] is not None)["restart"].update(previous_scheduler_aux=None),
            lambda r: next(x for x in r["results"] if x["source"] == "baseline").update(scheduler_aux=aux_fixture("three-file")),
            lambda r: r["failures"].append({"type": "fixture failure"}),
        ):
            altered = deepcopy(report)
            mutate(altered)
            self.assertTrue(evaluate_cross_revision(altered, report["configuration"], REVISIONS))


if __name__ == "__main__":
    unittest.main()
