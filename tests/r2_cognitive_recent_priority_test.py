"""Scoped regression of recent-priority witness interpretation."""
import unittest

from r2_cognitive_workload_progress import recent_priority_witness


class RecentPriorityTests(unittest.TestCase):
    def sample(self, *, feed=(4, 10), remaining=3, admitted=True):
        return {
            "feed": feed, "cohorts": {"historical": {"remaining": remaining}},
            "event_stages": {
                11: {"revision": 2, "digest": "a" * 64, "admitted": admitted,
                     "published": False, "acknowledged": False},
                12: {"revision": 1, "digest": "b" * 64, "admitted": True,
                     "published": True, "acknowledged": True},
            },
        }

    def test_independent_admission_beyond_unfinished_scan(self):
        result = recent_priority_witness(self.sample(), {2, 8, 10}, {11})
        self.assertEqual(result, {
            "event": 11, "revision": 2, "digest": "a" * 64,
            "feed_after": 4, "feed_through": 10, "historical_remaining": 3,
            "published": False, "acknowledged": False,
        })

    def test_does_not_count_foreground_or_stale_revision(self):
        self.assertIsNone(recent_priority_witness(
            self.sample(admitted=False), {2, 8, 10}, {11}))
        self.assertIsNone(recent_priority_witness(
            self.sample(), {2, 8, 10}, {13}))

    def test_requires_unfinished_historical_range(self):
        for feed, remaining, history in [
            (None, 3, {2, 8, 10}), ((10, 10), 3, {2, 8, 10}),
            ((4, 10), 0, {2, 8, 10}), ((4, 10), 3, {2}),
        ]:
            with self.subTest(feed=feed, remaining=remaining, history=history):
                self.assertIsNone(recent_priority_witness(
                    self.sample(feed=feed, remaining=remaining), history, {11}))

    def test_requires_append_beyond_scan_and_original_cohort(self):
        self.assertIsNone(recent_priority_witness(
            self.sample(feed=(4, 11)), {2, 8, 10}, {11}))
        self.assertIsNone(recent_priority_witness(
            self.sample(), {2, 8, 20}, {11, 12}))

    def test_preserves_exact_current_revision_and_receipt(self):
        result = recent_priority_witness(self.sample(admitted=False), {8, 10}, {11, 12})
        self.assertEqual((result["event"], result["revision"], result["digest"]),
                         (12, 1, "b" * 64))
        self.assertTrue(result["published"])
        self.assertTrue(result["acknowledged"])


if __name__ == "__main__":
    unittest.main()
