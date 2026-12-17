"""Fault-chain contract: controlled callbacks, not original C execution."""
import unittest
from r2_cognitive_prepared_set_checkpoint_runtime import delivery_fault_chain


class RestoredFaultChainTests(unittest.TestCase):
    def exercise(self, *, corrupt=None):
        op = b"operation"
        empty = ([(op, 1)], [], [], [])
        prefix = ([(op, 1)], [], [], [(1, 2, 1, b"a")])
        denied = ([(op, 1)], [], [], [(1, 3, 1, b"a"), (3, 4, 1, b"b")])
        committed = ([(op, 1)], [(b"result",)], [(b"proof",)],
                     [(1, 5, 1, b"a"), (3, 6, 1, b"b")])
        acked = ([(op, 2)], *committed[1:])
        cases = [
            ("unavailable", (0, 1, 0, 1), empty, 10),
            ("prefix", (1, 1, 1, 2), prefix, 11),
            ("publish-deny", (-1, 4, 3, 4), denied, 12),
            ("ack-deny", (6, 4, 3, 4), committed, 13),
            ("normal", (4, 1, 0, 0), acked, 13),
        ]
        if corrupt == "unavailable":
            cases[0] = ("unavailable", cases[0][1], prefix, 10)
        if corrupt == "publication":
            cases[2] = ("publish-deny", cases[2][1], committed, 12)
        if corrupt == "early-ack":
            cases[3] = ("ack-deny", cases[3][1], acked, 13)
        if corrupt == "changed-proof":
            cases[4] = ("normal", cases[4][1], (acked[0], acked[1], [(b"other",)], acked[3]), 13)
        if corrupt == "changed-cut":
            cases[4] = ("normal", cases[4][1], acked, 14)
        if corrupt == "stale-observation":
            cases[3] = ("ack-deny", cases[3][1], (*committed[:3], denied[3]), 13)
        current = empty
        seen = []

        def call(mode, *, expected_status):
            nonlocal current
            wanted, result, current, cut = cases[len(seen)]
            self.assertEqual(mode, wanted)
            self.assertEqual(expected_status, result[0])
            seen.append(mode)
            return result, (cut, b"digest"), 0

        result = delivery_fault_chain(call, lambda: current, op, 3, (1, 3), (10, b"digest"))
        self.assertEqual(len(seen), 5)
        return result

    def test_fault_chain_reopens_and_acknowledges_exact_publication(self):
        self.assertEqual(self.exercise(), ((4, 1, 0, 0), (13, b"digest"), 0))

    def test_unavailable_or_denied_publication_cannot_publish(self):
        for fault in ("unavailable", "publication", "early-ack"):
            with self.subTest(fault=fault), self.assertRaises(AssertionError):
                self.exercise(corrupt=fault)

    def test_ack_must_retain_proof_cut_and_new_observations(self):
        for fault in ("changed-proof", "changed-cut", "stale-observation"):
            with self.subTest(fault=fault), self.assertRaises(AssertionError):
                self.exercise(corrupt=fault)


if __name__ == "__main__":
    unittest.main()
