"""Quality-review receipt tests; no actual model invocation or answer grading."""
from copy import deepcopy
import unittest

from r2_cognitive_model_quality import assemble_packet, summarize_review
from r2_cognitive_model_replay import EXPECTATIONS, response_measurement


class QualityReviewTests(unittest.TestCase):
    def packet(self):
        source = {"workload_sha256": "a"*64, "workload_status": "passed",
                  "template_manifest_sha256": "b"*64, "seeded_native_identity": "c"*64}
        model = "fixture"
        summary = {**source, "status": "recorded", "planned_requests": 2, "completed_requests": 2,
                   "model": {"model": model, "digest": "d"*64, "details": {"quantization_level": "fixture"}},
                   "server_version": {"version": "fixture"}}
        jobs, replies = [], []
        for n, layout in enumerate(("disabled", "four-file"), 1):
            kind = "archive_recall"
            receipt = {"marker": "Where was the Ternwick compass stored?", "phase": "initial_process"}
            scenario = {"kind": kind, "checks": {"current_user": True},
                        "native_sources": [{"event": 4, "user": "Original compass observation", "reply": "Recorded"}]}
            payload = {"model": model, "messages": [{"role": "user", "content": receipt["marker"]}]}
            response = {"model": model, "done": True,
                        "message": {"role": "assistant", "content": "Fixture reply"},
                        "eval_count": 4, "prompt_eval_count": 10}
            jobs.append((1, layout, "poll", receipt, scenario, payload))
            replies.append({"trial": 1, "layout": layout, "observer": "poll", "request_receipt": receipt,
                            "scenario": kind, "review_expectation": EXPECTATIONS[kind],
                            "context_checks": scenario["checks"], "native_sources": scenario["native_sources"],
                            "response": response, "measurements": response_measurement(response, model),
                            "elapsed_ns": 100*n})
        self.inputs = source, jobs, summary, replies, "e"*64, "f"*64
        return assemble_packet(*self.inputs)

    def test_recorded_replay_is_not_a_quality_score(self):
        expected = self.packet()
        report = summarize_review(expected, deepcopy(expected))
        self.assertEqual(report["status"], "incomplete")
        self.assertEqual(report["reviewed_responses"], 0)
        self.assertEqual(report["overall"]["task"]["unreviewed"], 2)
        self.assertIsNone(report["overall"]["task"]["pass_fraction_assessed"])
        self.assertFalse(report["topology_authorized"])

    def test_explicit_review_keeps_uncertainty_and_denominators(self):
        expected = self.packet()
        reviewed = deepcopy(expected)
        reviewed["records"][0]["ratings"].update(task="pass", grounding="fail", attribution="uncertain")
        reviewed["records"][0]["notes"] = "Controlled reviewer outcome; not an actual model judgement."
        reviewed["records"][1]["ratings"].update(task="pass", grounding="pass", attribution="pass")
        report = summarize_review(expected, reviewed)
        self.assertEqual(report["status"], "reviewed_with_uncertainty")
        self.assertEqual(report["reviewed_responses"], 2)
        self.assertEqual(report["overall"]["grounding"]["pass_fraction_assessed"], .5)
        self.assertEqual(report["overall"]["attribution"]["assessed"], 1)
        self.assertEqual(report["overall"]["attribution"]["total"], 2)
        self.assertEqual(report["by_layout"]["disabled"]["attribution"]["uncertain"], 1)
        self.assertFalse(report["topology_authorized"])

    def test_cannot_edit_evidence_or_omit_decision_axes(self):
        expected = self.packet()
        for mutation in ("response", "source", "inventory", "axis", "notes"):
            reviewed = deepcopy(expected)
            first = reviewed["records"][0]
            if mutation == "response":
                first["evidence"]["response"]["message"]["content"] = "changed"
            elif mutation == "source":
                reviewed["replies_sha256"] = "0"*64
            elif mutation == "inventory":
                reviewed["records"].reverse()
            elif mutation == "axis":
                del first["ratings"]["grounding"]
            else:
                first["ratings"]["grounding"] = "fail"
            with self.subTest(mutation=mutation), self.assertRaises(ValueError):
                summarize_review(expected, reviewed)

    def test_replay_identity_must_match_exact_source_inventory(self):
        self.packet()
        for mutation in ("wrong_workload", "incomplete", "wrong_marker", "measurement", "wrong_model"):
            source, jobs, summary, replies, a, b = deepcopy(self.inputs)
            if mutation == "wrong_workload":
                summary["workload_sha256"] = "0"*64
            elif mutation == "incomplete":
                replies.pop()
            elif mutation == "wrong_marker":
                replies[0]["request_receipt"]["marker"] = "different"
                # The controlled receipt was shared with jobs in this fixture;
                # replace its dictionary instead of relying on alias mutation.
                jobs[0][3]["marker"] = "Where was the Ternwick compass stored?"
                replies[0]["request_receipt"] = {"marker": "different"}
            elif mutation == "measurement":
                replies[0]["measurements"]["eval_count"] = 99
            else:
                replies[0]["response"]["model"] = "different"
            with self.subTest(mutation=mutation), self.assertRaises(ValueError):
                assemble_packet(source, jobs, summary, replies, a, b)


if __name__ == "__main__":
    unittest.main()
