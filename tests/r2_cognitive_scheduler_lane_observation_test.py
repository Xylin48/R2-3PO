"""Receipt controls for scheduler lane observations, not R2 execution."""
import copy
import unittest
from r2_cognitive_scheduler_lane_observation import (
    LANES, scheduler_lane_observation, valid_lane_observation,
    PROBE_FIELDS, scheduler_aux_observation, valid_aux_observation,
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

    def test_single_file_concept_source_is_a_recurrent_receipt(self):
        layout = "one-file"
        original = rows(layout)
        index = LANES[layout].index("concept-source")
        self.assertEqual(index, 18)
        original[index] = (f"[R2 Scheduler Lane] layout={layout} lane={index} "
                           "attempts=1 progress=1 blocked=0 yielded=0")
        result = scheduler_lane_observation("\n".join(original), True, layout, False, {"units":4})
        self.assertTrue(valid_lane_observation(result, layout, 4))
        self.assertEqual(result["lanes"]["concept-source"]["progress"], 1)
        with self.assertRaises(ValueError):
            scheduler_lane_observation("\n".join(original[:index]+original[index+1:]),
                                       True, layout, False, {"units":4})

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


def aux_rows(layout):
    prefix = f"[R2 Scheduler Optional] layout={layout}"
    return [
        prefix + " lane=formation visits=3 consumed=2 preparation_progress=1 model_attempts=1 accepted=1",
        prefix + " lane=reasoning visits=2 consumed=1 preparation_progress=0 model_attempts=1 accepted=0",
        f"[R2 Scheduler Probes] layout={layout} " + " ".join(
            f"{key}={int(key == 'recent_idle')}" for key in PROBE_FIELDS),
    ]


class SchedulerAuxObservationTests(unittest.TestCase):
    def summary(self, layout):
        summary = {"units": 4, "optional": 3}
        if layout != "three-file":
            summary["model_attempts"] = 2
        return summary

    def test_exact_optional_counts_and_layouts(self):
        for layout in LANES:
            result = scheduler_aux_observation("\n".join(aux_rows(layout)), True, layout, False, self.summary(layout))
            self.assertTrue(valid_aux_observation(result, layout, self.summary(layout)))
            self.assertEqual(result["optional"]["formation"]["accepted"], 1)
            self.assertEqual(result["optional"]["reasoning"]["model_attempts"], 1)
            self.assertEqual(result["probes"]["recent_idle"], 1)

    def test_missing_duplicate_malformed_and_fabricated_counts(self):
        layout = "four-file"
        original = aux_rows(layout)
        for altered in (original[:-1], [original[0], original[0], original[2]],
                        [original[0].replace("accepted=1", "accepted=2"), *original[1:]],
                        [original[0].replace("preparation_progress=1", "preparation_progress=2"), *original[1:]],
                        [*original[:2], original[2].replace("projection_idle=0", "projection_idle=9")],
                        [*original[:2], original[2].replace("recent_idle=1", "recent_idle=5")]):
            with self.assertRaises(ValueError):
                scheduler_aux_observation("\n".join(altered), True, layout, False, self.summary(layout))
        for key in ("optional", "model_attempts"):
            summary = self.summary(layout)
            summary[key] += 1
            with self.assertRaises(ValueError):
                scheduler_aux_observation("\n".join(original), True, layout, False, summary)

    def test_unsupported_probe_not_invented(self):
        layout = "one-file"
        rows = aux_rows(layout)
        rows[-1] = rows[-1].replace("knowledge_fallback=0", "knowledge_fallback=1")
        with self.assertRaises(ValueError):
            scheduler_aux_observation("\n".join(rows), True, layout, False, self.summary(layout))

    def test_uninstrumented_receipts(self):
        self.assertIsNone(scheduler_aux_observation("", True, "three-file", True, None))
        self.assertIsNone(scheduler_aux_observation("", False, "disabled", False, None))
        with self.assertRaises(ValueError):
            scheduler_aux_observation("\n".join(aux_rows("three-file")), True, "three-file", True, None)


if __name__ == "__main__":
    unittest.main()
