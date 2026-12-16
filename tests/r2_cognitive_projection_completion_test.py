"""The split projection and native drain are independent acceptance evidence."""
import unittest

from r2_cognitive_workload_receipts import projection_completion


def trial(ack, applied, head):
    return {"physical_layout": "four-file", "drained": True,
            "closed_projection": {"acknowledged": ack, "applied": applied, "head": head,
                                  "ack_digest": "a" * 64,
                                  "applied_digest": ("a" if ack == applied else "b") * 64,
                                  "current": ack == applied == head,
                                  "current_rows_verified": ack == applied == head}}


class ProjectionCompletionTests(unittest.TestCase):
    def test_pending_native_drained_is_not_equivalent(self):
        rows = [trial(1, 1, 2), {"physical_layout": "one-file"}, trial(2, 2, 2), trial(1, 2, 2)]
        self.assertEqual(projection_completion(rows), {
            "current_result_indices": [2], "pending_result_indices": [0, 3],
            "missing_result_indices": [], "all_four_file_cuts_current": False})

    def test_complete_and_missing(self):
        self.assertTrue(projection_completion([trial(0, 0, 0), trial(2, 2, 2)])["all_four_file_cuts_current"])
        self.assertFalse(projection_completion([trial(0, 0, 0), {"physical_layout": "four-file"}])["all_four_file_cuts_current"])
        self.assertFalse(projection_completion([{"physical_layout": "disabled"}])["all_four_file_cuts_current"])

    def test_equal_cursor_without_row_proof_is_incomplete(self):
        for proof in (None, False):
            with self.subTest(proof=proof):
                row = trial(2, 2, 2)
                if proof is None:
                    del row["closed_projection"]["current_rows_verified"]
                else:
                    row["closed_projection"]["current_rows_verified"] = proof
                result = projection_completion([row])
                self.assertEqual(result["missing_result_indices"], [0])
                self.assertFalse(result["all_four_file_cuts_current"])

    def test_pending_cut_cannot_claim_row_proof(self):
        row = trial(1, 1, 2)
        row["closed_projection"]["current_rows_verified"] = True
        with self.assertRaises(ValueError):
            projection_completion([row])

    def test_inconsistent_cut_refused(self):
        for changes in ({"current": True}, {"applied": 0}, {"acknowledged": True},
                        {"ack_digest": "x" * 64}, {"applied_digest": "b" * 64}):
            with self.subTest(changes=changes):
                row = trial(1, 1, 2)
                row["closed_projection"].update(changes)
                with self.assertRaises(ValueError):
                    projection_completion([row])


if __name__ == "__main__":
    unittest.main()
