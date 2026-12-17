"""Exercise model observation without starting an R2 process."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest

from r2_cognitive_model_observation import ModelObservation, summarize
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
