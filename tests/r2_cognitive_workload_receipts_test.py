"""Exact receipt comparison tests; not executable R2 performance results."""
import copy
import unittest

from r2_cognitive_workload_receipts import corpus_receipt, foreground_request, comparison_evidence

ROW = ("conversation", "conversation_turn", "r2_talk", "same report", "recorded reply")
OTHER = (*ROW[:3], "corrected report", ROW[-1])


def request(marker="turn", context="memory", model="llama3.1:8b", num_ctx=8192):
    return {"model": model, "stream": False, "options": {"num_ctx": num_ctx},
            "messages": [{"role": "system", "content": context}, {"role": "user", "content": marker}]}


class ReceiptTests(unittest.TestCase):
    def test_exact_duplicate_content_and_independent_local_identity(self):
        a = corpus_receipt({1: ROW, 2: ROW, 3: OTHER}, {"history": [1, 2], "foreground": [3]}, b"a"*16)
        b = corpus_receipt({7: OTHER, 8: ROW, 9: ROW}, {"foreground": [7], "history": [9, 8]}, b"b"*16)
        self.assertEqual(a["semantic_sha256"], b["semantic_sha256"])
        self.assertEqual(a["cohorts"]["history"]["count"], 2)
        self.assertNotEqual(a["cohorts"]["history"]["identity_sha256"], b["cohorts"]["history"]["identity_sha256"])
        fewer = corpus_receipt({1: ROW, 3: OTHER}, {"history": [1], "foreground": [3]}, None)
        self.assertNotEqual(a["semantic_sha256"], fewer["semantic_sha256"])

    def test_changed_row_or_cohort_is_not_equivalent(self):
        original = corpus_receipt({1: ROW, 2: OTHER}, {"history": [1], "foreground": [2]}, None)
        for rows, cohorts in (({1: OTHER, 2: OTHER}, {"history": [1], "foreground": [2]}),
                              ({1: ROW, 2: OTHER}, {"history": [2], "foreground": [1]}),
                              ({1: (*ROW[:2], "different owner", *ROW[3:]), 2: OTHER},
                               {"history": [1], "foreground": [2]})):
            self.assertNotEqual(original["semantic_sha256"], corpus_receipt(rows, cohorts, None)["semantic_sha256"])

    def test_invalid_native_identity_and_membership(self):
        bad = (({1: ROW}, {"a": [1, 1]}, None),
               ({1: ROW}, {"a": [1], "b": [1]}, None),
               ({1: ROW}, {"a": [2]}, None),
               ({1: ROW}, {"a": [True]}, None),
               ({1: ROW}, {"a": [-1]}, None),
               ({1: ROW[:-1]}, {"a": [1]}, None),
               ({1: ROW}, {"a": [1]}, b"\0"*16),
               ({1: ROW}, {}, None))
        for rows, cohorts, generation in bad:
            with self.subTest(cohorts=cohorts), self.assertRaises(ValueError):
                corpus_receipt(rows, cohorts, generation)

    def test_unassigned_archive_rows_retained_and_refused_even_when_equal(self):
        complete = corpus_receipt({1: ROW}, {"history": [1]}, None)
        extra = corpus_receipt({1: ROW, 2: OTHER}, {"history": [1]}, None)
        self.assertEqual(complete["semantic_sha256"], extra["semantic_sha256"])
        self.assertEqual(extra["snapshot_count"], 2)
        self.assertEqual(extra["unassigned"]["count"], 1)
        self.assertNotEqual(complete["unassigned"]["semantic_sha256"],
                            extra["unassigned"]["semantic_sha256"])
        a = {"trial": 1, "enabled": False, "drain_observer": "none",
             "corpus": extra, "foreground_requests": [foreground_request(request(), "turn")]}
        b = {**a, "enabled": True, "drain_observer": "poll"}
        report = comparison_evidence([a, b])
        self.assertFalse(report["matched_corpus_and_foreground_controls"])
        self.assertEqual([item["result_index"] for item in report["mismatches"]], [0, 1])
        self.assertTrue(all(item["reasons"] == ["native rows outside declared cohorts"]
                            for item in report["mismatches"]))

    def test_initial_cohort_and_independent_identity_cover_whole_archive(self):
        a = corpus_receipt({1: ROW, 2: OTHER}, {"initial": [1], "history": [2]}, None)
        b = corpus_receipt({8: OTHER, 9: ROW}, {"initial": [9], "history": [8]}, b"b"*16)
        self.assertEqual(a["snapshot_count"], 2)
        self.assertEqual(a["unassigned"]["count"], 0)
        self.assertEqual(a["semantic_sha256"], b["semantic_sha256"])
        changed = corpus_receipt({8: OTHER, 9: OTHER}, {"initial": [9], "history": [8]}, b"b"*16)
        self.assertNotEqual(a["semantic_sha256"], changed["semantic_sha256"])

    def test_unknown_coverage_and_malformed_extra_rows_refused(self):
        for rows in ({True: ROW}, {1: ROW, -1: OTHER}, {1: ROW, 2: OTHER[:-1]}):
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                corpus_receipt(rows, {"history": [1]}, None)
        corpus = corpus_receipt({1: ROW}, {"history": [1]}, None)
        a = {"trial": 1, "enabled": False, "drain_observer": "none",
             "corpus": corpus, "foreground_requests": [foreground_request(request(), "turn")]}
        for incomplete in ({key: v for key, v in corpus.items() if key != "unassigned"},
                           {**corpus, "snapshot_count": 2}):
            b = {**a, "corpus": incomplete}
            report = comparison_evidence([a, b])
            self.assertFalse(report["matched_corpus_and_foreground_controls"])
            self.assertEqual(report["mismatches"][0]["reasons"], ["native corpus coverage unverified"])

    def test_request_controls_and_context_remain_separate(self):
        a = foreground_request(request(), "turn")
        b = foreground_request(request(context="different retrieved evidence"), "turn")
        self.assertEqual(a["control_sha256"], b["control_sha256"])
        self.assertNotEqual(a["context_sha256"], b["context_sha256"])
        self.assertNotEqual(a["input_bytes"], b["input_bytes"])
        for change in (request(model="different"), request(num_ctx=4096)):
            self.assertNotEqual(a["control_sha256"], foreground_request(change, "turn")["control_sha256"])
        reordered = dict(reversed(list(request().items())))
        self.assertEqual(a, foreground_request(reordered, "turn"))

    def test_refuse_invalid_request(self):
        for payload, marker in ((request(), "different"), ({}, "turn"),
                                (request(num_ctx=float("nan")), "turn"),
                                ({**request(), "messages": [{"role": "user", "content": None}]}, "turn")):
            with self.subTest(marker=marker), self.assertRaises(ValueError):
                foreground_request(payload, marker)

    def test_comparison_retains_negative_results_and_ignores_local_ids(self):
        a = {"trial": 1, "enabled": False, "drain_observer": "none",
             "corpus": corpus_receipt({1: ROW}, {"history": [1]}, None),
             "foreground_requests": [foreground_request(request(), "turn")]}
        b = {"trial": 1, "enabled": True, "drain_observer": "poll",
             "corpus": corpus_receipt({7: ROW}, {"history": [7]}, b"b"*16),
             "foreground_requests": [foreground_request(request(context="different"), "turn")]}
        self.assertTrue(comparison_evidence([a, b])["matched_corpus_and_foreground_controls"])
        changed = copy.deepcopy(b)
        changed["corpus"] = corpus_receipt({7: OTHER}, {"history": [7]}, b"b"*16)
        changed["foreground_requests"] = [foreground_request(request(num_ctx=4096), "turn")]
        report = comparison_evidence([a, b, changed])
        self.assertFalse(report["matched_corpus_and_foreground_controls"])
        self.assertEqual(report["mismatches"], [{"result_index": 2, "trial": 1, "enabled": True,
            "observer": "poll", "reasons": ["native cohort content differs", "foreground request order or model controls differ"]}])
        with self.assertRaises(ValueError):
            comparison_evidence([])
        with self.assertRaises(ValueError):
            comparison_evidence([{**a, "foreground_requests": a["foreground_requests"]*2}])


if __name__ == "__main__":
    unittest.main()
