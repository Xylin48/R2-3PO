"""Receipt controls for scheduler lane observations, not R2 execution."""
import copy
import unittest
from r2_cognitive_scheduler_lane_observation import (
    LANES, scheduler_lane_observation, valid_lane_observation,
)


def rows(layout):
    return [
        f"[R2 Scheduler Lane] layout={layout} lane={i} attempts={3 if i==1 else 0} "
        f"progress={1 if i==1 else 0} blocked={1 if i==1 else 0} yielded={0}"
        for i in range(len(LANES[layout]))
    ]


class SchedulerLaneObservationTests(unittest.TestCase):
    def test_each_native_inventory_and_denominator(self):
        for layout in LANES:
            result = scheduler_lane_observation("\n".join(rows(layout)), True, layout, False, {"units":3})
            self.assertTrue(valid_lane_observation(result, layout, 3))
            self.assertEqual(result["lanes"]["maintenance"]["progress"], 1)
            self.assertEqual(result["lanes"]["unclassified"]["attempts"], 0)
            self.assertFalse(valid_lane_observation(result, layout, 4))

    def test_missing_duplicate_wrong_layout_and_bad_counter(self):
        layout = "four-file"
        original = rows(layout)
        altered = [
            original[:-1],
            original[:-1]+[original[0]],
            original[:-1]+[original[-1].replace("four-file", "one-file")],
            original[:1]+[original[1].replace("progress=1", "progress=3")]+original[2:],
            [original[0].replace("attempts=0 progress=0", "attempts=1 progress=1")]+original[1:],
        ]
        for bad in altered:
            with self.assertRaises(ValueError):
                scheduler_lane_observation("\n".join(bad), True, layout, False, {"units":3})
        with self.assertRaises(ValueError):
            scheduler_lane_observation("\n".join(original), True, layout, False, {"units":4})

    def test_historical_and_disabled_data_remain_missing(self):
        self.assertIsNone(scheduler_lane_observation("", True, "three-file", True, None))
        self.assertIsNone(scheduler_lane_observation("", False, "disabled", False, None))
        for enabled, legacy in ((True,True),(False,False)):
            with self.assertRaises(ValueError):
                scheduler_lane_observation("\n".join(rows("three-file")), enabled, "three-file", legacy, None)

    def test_fabricated_receipt_refused(self):
        result = scheduler_lane_observation("\n".join(rows("one-file")), True, "one-file", False, {"units":3})
        for key, value in (("progress", 4), ("attempts", True), ("blocked", -1)):
            altered = copy.deepcopy(result)
            altered["lanes"]["maintenance"][key] = value
            self.assertFalse(valid_lane_observation(altered, "one-file", 3))
        altered = copy.deepcopy(result)
        del altered["lanes"]["formation"]
        self.assertFalse(valid_lane_observation(altered, "one-file", 3))


if __name__ == "__main__":
    unittest.main()
