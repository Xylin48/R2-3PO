"""Component receipt checks, not executed original-host workloads."""
from copy import deepcopy
import json
import unittest

from r2_cognitive_delivery_timeline import DeliveryTimeline, valid_delivery_timeline


def observation(revision=1, admitted=False, published=False, acknowledged=False):
    return {"revision": revision, "digest": str(revision) * 64, "admitted": admitted,
            "published": published, "acknowledged": acknowledged}


def snapshot(events, historical=2):
    return {"event_stages": events,
            "cohorts": {"historical": {"total": 2, "remaining": historical},
                        "appended": {"total": len(events)}}}


def writer_fixture():
    return {"rows": 2, "windows": [
        {"rows": 1, "event_ids": [10], "acquired_ms": 5, "committed_ms": 8},
        {"rows": 1, "event_ids": [11], "acquired_ms": 35, "committed_ms": 38}]}


def live_fixture(events, historical=0):
    ack = sum(bool(v and v["acknowledged"]) for v in events.values())
    return {"cohorts": {"historical": {"total": 2, "last_remaining": historical},
                        "appended": {"total": len(events), "last_acknowledged": ack,
                                     "last_remaining": len(events) - ack}},
            "event_stages": {key: {"identity": (v["revision"], v["digest"]) if v else None,
                                   "available_at_last_sample": v is not None,
                                   "last_stages": {k: v[k] for k in ("admitted", "published", "acknowledged")} if v else {}}
                             for key, v in events.items()}}


class DeliveryTimelineTests(unittest.TestCase):
    def test_cumulative_clock_and_exact_revision_across_restart(self):
        timeline = DeliveryTimeline()
        timeline.record("foreground", 10, 12, snapshot({10: observation(admitted=True)}), {10})
        timeline.record("before-drain", 40, 42, snapshot({10: observation(admitted=True, published=True,
            acknowledged=True), 11: None}), {10, 11})
        # A real changed revision invalidates the old visibility bounds.
        timeline.record("restart", 60, 62, snapshot({10: observation(2, admitted=True), 11: None}, 1), {10, 11})
        final = {10: observation(2, admitted=True, published=True, acknowledged=True),
                 11: observation(admitted=True)}
        timeline.record("drain", 100, 104, snapshot(final, 0), {10, 11})
        writer, live = writer_fixture(), live_fixture(final)
        report = timeline.report(writer)
        self.assertTrue(valid_delivery_timeline(report, writer, live))
        self.assertTrue(valid_delivery_timeline(report, writer, json.loads(json.dumps(live))))
        self.assertEqual(report["events"]["10"]["identity_changes"], 1)
        self.assertEqual(report["events"]["10"]["first_visible"]["admitted"]["started_ms"], 60)
        self.assertEqual(report["events"]["10"]["first_visible"]["acknowledged"]["completed_ms"], 104)
        self.assertEqual(report["summary"], {
            "appended_total": 2, "acknowledged_last": 1, "unavailable_last": 0,
            "sampled_pending_last": 1, "max_ack_visibility_age_upper_ms": 99,
            "max_pending_observation_age_lower_ms": 62,
            "historical_pending_age_since_start_ms": 60})
        self.assertEqual(report["historical"]["first_complete_sample"]["phase"], "drain")
        for mutate in (
            lambda r: r["events"].pop("11"),
            lambda r: r["events"]["10"].update(identity=[1, "1"*64]),
            lambda r: r["events"]["10"].update(native_commit_return_ms=10),
            lambda r: r["events"]["10"]["first_visible"]["acknowledged"].update(completed_ms=105),
            lambda r: r["summary"].update(acknowledged_last=2),
            lambda r: r["last_sample"].update(phase="restart"),
        ):
            changed = deepcopy(report)
            mutate(changed)
            self.assertFalse(valid_delivery_timeline(changed, writer, live))

    def test_unavailable_does_not_manufacture_a_current_receipt(self):
        timeline = DeliveryTimeline()
        timeline.record("foreground", 10, 12, snapshot({10: observation(1, True, True, True)}), {10})
        final = {10: None, 11: None}
        timeline.record("drain", 100, 104, snapshot(final), {10, 11})
        writer, live = writer_fixture(), live_fixture(final, 2)
        report = timeline.report(writer)
        self.assertTrue(valid_delivery_timeline(report, writer, live))
        self.assertEqual(report["summary"]["unavailable_last"], 2)
        self.assertEqual(report["summary"]["acknowledged_last"], 0)
        self.assertIsNone(report["summary"]["max_ack_visibility_age_upper_ms"])
        self.assertEqual(report["events"]["10"]["first_visible"]["acknowledged"]["phase"], "foreground")

    def test_missing_endpoint_foreign_id_and_reordered_samples_refused(self):
        timeline = DeliveryTimeline()
        timeline.record("foreground", 10, 12, snapshot({10: observation()}), {10})
        with self.assertRaises(ValueError):
            timeline.report(writer_fixture())
        with self.assertRaises(ValueError):
            timeline.record("restart", 11, 13, snapshot({10: observation()}), {10})
        with self.assertRaises(ValueError):
            timeline.record("restart", 40, 42, snapshot({11: observation()}), {11})
        timeline.record("drain", 100, 104, snapshot({10: observation(), 11: observation()}), {10, 11})
        writer = writer_fixture()
        writer["windows"][1]["event_ids"] = [10]
        with self.assertRaises(ValueError):
            timeline.report(writer)


if __name__ == "__main__":
    unittest.main()
