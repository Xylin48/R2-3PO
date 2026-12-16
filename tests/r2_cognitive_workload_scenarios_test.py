import unittest
from r2_cognitive_workload_scenarios import (HISTORICAL, historical_sources,
    scenario_plan, scenario_receipt, scenario_coverage, restart_source, scenario_phase)


class Scenarios(unittest.TestCase):
    def setUp(self):
        self.plan = scenario_plan(6, True)
        self.sources = historical_sources({4: HISTORICAL[0], 8: HISTORICAL[1]}, {4, 8})

    def receipt(self, index, prior=(), system=()):
        messages = [{"role": "system", "content": text} for text in system]
        messages += [{"role": role, "content": text} for role, text in prior]
        messages += [{"role": "user", "content": self.plan[index][1]}]
        return scenario_receipt(messages, self.plan, index, self.sources, "reply")

    def test_plan_and_legacy_default(self):
        self.assertEqual(scenario_plan(1, False), [("generic", "Mixed foreground turn 00000000.")])
        self.assertEqual(len({marker for _, marker in scenario_plan(32, True)}), 32)
        with self.assertRaises(ValueError):
            scenario_plan(5, True)

    def test_follow_up(self):
        self.assertTrue(self.receipt(2, [("user", self.plan[1][1]), ("assistant", "reply")])["passed"])
        self.assertFalse(self.receipt(2)["passed"])

    def test_archives_and_ambiguity(self):
        one = "\n".join(HISTORICAL[0])
        two = "\n".join(HISTORICAL[1])
        self.assertTrue(self.receipt(3, system=[one])["passed"])
        self.assertFalse(self.receipt(4, system=[one])["passed"])
        self.assertFalse(self.receipt(3, system=[HISTORICAL[0][0]])["passed"])
        receipt = self.receipt(4, system=[one, two])
        self.assertTrue(receipt["passed"])
        self.assertEqual([s["event"] for s in receipt["native_sources"]], [4, 8])
        with self.assertRaises(ValueError):
            historical_sources({4: HISTORICAL[0], 8: HISTORICAL[0]}, {4, 8})

    def test_state_and_coverage(self):
        self.assertFalse(self.receipt(5, system=["POCKETS"])["passed"])
        good = self.receipt(5, system=["PERSISTENT REALITY CONTEXT\nPOCKETS"])
        self.assertTrue(good["passed"])
        requests = [{"marker": marker, "scenario": {"kind": kind, "passed": True}}
                    for kind, marker in self.plan]
        self.assertTrue(scenario_coverage(requests, 6))
        requests[4]["scenario"]["passed"] = False
        self.assertFalse(scenario_coverage(requests, 6))
        self.assertFalse(scenario_coverage(requests[:-1], 6))


class RestartScenarioTests(unittest.TestCase):
    def test_restart_receipts_bind_pre_restart_experience(self):
        plan = scenario_plan(6, True, restart=True)
        self.assertEqual(len(plan), 9)
        self.assertEqual(len(set(marker for _, marker in plan)), 9)
        prior = plan[1][1]
        source = restart_source({13: ("conversation", prior, "reply")}, prior, "reply")
        self.assertEqual(source["event"], 13)
        with self.assertRaises(ValueError):
            restart_source({13: (prior, "reply"), 14: (prior, "reply")}, prior, "reply")
        messages = [{"role": "system", "content": prior + "\nreply"},
                    {"role": "user", "content": plan[7][1]}]
        receipt = scenario_receipt(messages, plan, 7, {2: source}, "reply")
        self.assertTrue(receipt["passed"])
        self.assertEqual(receipt["native_sources"][0]["event"], 13)
        messages[0]["content"] = "unrelated cabinet"
        self.assertFalse(scenario_receipt(messages, plan, 7, {2: source}, "reply")["passed"])
        dialogue = [{"role": "user", "content": plan[7][1]},
                    {"role": "assistant", "content": "reply"},
                    {"role": "user", "content": plan[8][1]}]
        self.assertTrue(scenario_receipt(dialogue, plan, 8, {}, "reply")["passed"])

    def test_restart_coverage_requires_exact_phase_and_inventory(self):
        plan = scenario_plan(6, True, restart=True)
        requests = [{"marker": marker, "phase": scenario_phase(kind),
                     "scenario": {"kind": kind, "passed": True}} for kind, marker in plan]
        self.assertTrue(scenario_coverage(requests, 6, restart=True))
        self.assertFalse(scenario_coverage(requests[:-1], 6, restart=True))
        requests[-1]["phase"] = "initial_process"
        self.assertFalse(scenario_coverage(requests, 6, restart=True))
        with self.assertRaises(ValueError):
            scenario_plan(6, False, restart=True)


if __name__ == "__main__":
    unittest.main()
