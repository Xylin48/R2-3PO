"""Exercise model observation without starting an R2 process."""
import hashlib
from copy import deepcopy
import json
from pathlib import Path
import tempfile
import unittest

from r2_cognitive_model_observation import (ModelObservation, summarize, canonical_bytes,
    transcript_receipt, verify_model_transcript)
from r2_cognitive_reasoning_observation import summarize_reasoning, valid_reasoning_observation


def request(policy, model="llama3.1:8b", text="café"):
    return {"model": model, "messages": [{"role": "system", "content": policy},
                                         {"role": "user", "content": text}],
            "options": {"num_ctx": 8192}, "stream": False}


def reply(text="réponse"):
    return {"model": "llama3.1:8b", "done": True, "message": {"role": "assistant", "content": text}}


class ObservationTests(unittest.TestCase):
    def test_exact_archive_and_phase_ownership(self):
        observer = ModelObservation("original policy")
        initial = observer.begin(request("initialization"))
        observer.set_phase("initial_process")
        first = observer.begin(request("original policy and context"))
        observer.begin(request("internal associative-memory retrieval planner"))
        observer.set_phase("restart_process")
        late = observer.begin(request("Consider whether these two historical utterances"))
        observer.finish(first, reply())  # belongs to the initial process
        observer.finish(late, reply(""))
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "model-transcript.json"
            receipt = observer.retain(path)
            self.assertEqual(receipt["sha256"], hashlib.sha256(path.read_bytes()).hexdigest())
            data = json.loads(path.read_bytes())
            self.assertEqual(data["records"][first]["request"], request("original policy and context"))
            self.assertIsNone(data["records"][initial]["response"])
            self.assertEqual(receipt["requests"], 4)
            phases = receipt["phases"]
            self.assertEqual(phases["initial_process"]["by_stage"]["foreground_answer"], 1)
            self.assertEqual(phases["initial_process"]["by_stage"]["retrieval_planner"], 1)
            self.assertEqual(phases["initial_process"]["responses_not_observed"], 1)
            self.assertEqual(phases["initial_process"]["observed_response_text_bytes"], len("réponse".encode()))
            self.assertIsNone(phases["initialization"]["observed_response_text_bytes"])
            self.assertEqual(phases["restart_process"]["observed_response_text_bytes"], 0)
            self.assertIsNone(phases["initial_process"]["prompt_tokens"])
            self.assertEqual(summarize(data["records"]), phases)
            self.assertEqual(summarize_reasoning(data["records"]),receipt["reasoning_offers"])
            self.assertTrue(valid_reasoning_observation(receipt,strict=True,enabled=False))
            with self.assertRaises(FileExistsError):
                observer.retain(path)

    def test_reconstructs_exact_retained_transcript(self):
        observer = ModelObservation("original policy")
        observer.set_phase("initial_process")
        first = observer.begin(request("original policy"))
        observer.finish(first, reply())
        observer.begin(request("internal associative-memory retrieval planner"))
        observer.set_phase("restart_process")
        observer.begin(request("unclassified"))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            path = root / "model-transcript.json"
            receipt = observer.retain(path)
            self.assertEqual(verify_model_transcript(root, receipt, "original policy",
                                                    strict=True, enabled=False), receipt)
            original = path.read_bytes()
            # Even a plausible, internally consistent summary must match
            # the actual transcript. JSON bool/int equality is insufficient.
            for mutation in (
                    lambda r: r.update(requests=4),
                    lambda r: r.update(path="../model-transcript.json"),
                    lambda r: r["phases"]["initial_process"].update(responses_observed=0),
                    lambda r: r["phases"]["initial_process"].update(responses_observed=True),
                    lambda r: r["reasoning_offers"]["summary"].update(requests=1)):
                changed = deepcopy(receipt)
                mutation(changed)
                with self.assertRaises(ValueError):
                    verify_model_transcript(root, changed, "original policy")
            path.write_bytes(original + b" ")
            with self.assertRaises(ValueError):
                verify_model_transcript(root, receipt, "original policy")
            path.write_bytes(original)
            data = json.loads(original)
            # Recalculate digest and summary after modifying records.
            # Semantic classification and chronology are independent checks.
            for mutate in (
                    lambda r: r[0].update(stage="other"),
                    lambda r: r[0].update(ordinal=False),
                    lambda r: r[2].update(phase="initialization"),
                    lambda r: r[2].update(request_elapsed_ns=-1)):
                changed = deepcopy(data)
                mutate(changed["records"])
                payload = canonical_bytes(changed)
                path.write_bytes(payload)
                rebuilt = transcript_receipt(path, changed["records"], payload)
                with self.assertRaises(ValueError):
                    verify_model_transcript(root, rebuilt, "original policy")
            path.unlink()
            with self.assertRaises(ValueError):
                verify_model_transcript(root, receipt, "original policy")
            foreign = root / "foreign.json"
            foreign.write_bytes(original)
            path.symlink_to(foreign)
            with self.assertRaises(ValueError):
                verify_model_transcript(root, receipt, "original policy")

    def test_historical_metadata_is_not_fabricated(self):
        observer = ModelObservation("original policy")
        observer.set_phase("initial_process")
        observer.begin(request("Review your provisional concept using the supplied historical user utterances"))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            receipt = observer.retain(root / "model-transcript.json")
            self.assertEqual(verify_model_transcript(root, receipt, "original policy"), receipt)
            self.assertEqual(receipt["reasoning_offers"]["summary"]["unavailable"], 1)
            with self.assertRaises(ValueError):
                verify_model_transcript(root, receipt, "original policy", strict=True)
            with self.assertRaises(ValueError):
                verify_model_transcript(root, receipt, "original policy", enabled=False)

    def test_decoded_reasoning_measurement_reconstructed(self):
        observer = ModelObservation("original policy")
        observer.set_phase("initial_process")
        offer = {
            "candidate": 17, "source_identities": 53,
            "included_user_utterances": 1,
            "utterances": [{"slot": 1, "native_event": 31, "source_revision": 2}],
            "comparison_reconciliation_pending": False,
            "registry_review_incomplete": False,
            "extended_semantic_review": {
                "distinct_native_roots": 53, "explicitly_assessed": 1,
                "unresolved_roots": 0, "deferred_roots": 1, "visited_roots": 2,
                "review_pass": 1, "retry_available": False,
                "target_available": True, "assessment_slot": 1, "next_native_event": 31,
            },
        }
        observer.begin(request("Review your provisional concept using the supplied historical user utterances",
                               text=json.dumps(offer)))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            receipt = observer.retain(root / "model-transcript.json")
            self.assertEqual(verify_model_transcript(root, receipt, "original policy",
                                                    strict=True), receipt)
            row = receipt["reasoning_offers"]["rows"][0]
            self.assertEqual(row["status"], "decoded")
            self.assertEqual(row["offer"]["extended"]["unvisited"], 51)
            self.assertEqual(receipt["reasoning_offers"]["summary"]["max_deferred_roots"], 1)
            forged = deepcopy(receipt)
            forged["reasoning_offers"]["rows"][0]["offer"]["candidate"] = 18
            self.assertTrue(valid_reasoning_observation(forged, strict=True))
            with self.assertRaises(ValueError):
                verify_model_transcript(root, forged, "original policy", strict=True)

    def test_stage_and_model_inventory(self):
        observer = ModelObservation("original policy")
        observer.set_phase("initial_process")
        observer.begin(request("Review your provisional concept using the supplied historical user utterances"))
        observer.begin(request("unclassified", "another-model"))
        phase = summarize(observer.records)["initial_process"]
        self.assertEqual(phase["by_stage"]["concept_reasoning"], 1)
        self.assertEqual(phase["by_stage"]["other"], 1)
        self.assertEqual(phase["by_model"], {"llama3.1:8b": 1, "another-model": 1})
        self.assertEqual(phase["request_text_bytes"], sum(len(m["content"].encode())
                         for record in observer.records for m in record["request"]["messages"]))

    def test_duplicate_response_and_backward_phase_refused(self):
        observer = ModelObservation("original policy")
        ordinal = observer.begin(request("other"))
        observer.finish(ordinal, reply())
        with self.assertRaises(ValueError):
            observer.finish(ordinal, reply())
        observer.set_phase("initial_process")
        with self.assertRaises(ValueError):
            observer.set_phase("initialization")


if __name__ == "__main__":
    unittest.main()
