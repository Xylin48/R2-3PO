"""Observe exact private V40 model traffic without changing the fixture reply."""
import hashlib
import json
from pathlib import Path
import threading
import time
from r2_cognitive_reasoning_observation import summarize_reasoning


PHASES = ("initialization", "initial_process", "restart_process")
STAGES = ("foreground_answer", "retrieval_planner", "formation", "concept_reasoning", "other")


def canonical_bytes(value):
    return (json.dumps(value, ensure_ascii=True, allow_nan=False, sort_keys=True,
                       separators=(",", ":")) + "\n").encode("ascii")


def request_stage(payload, conversation_opening):
    messages = payload["messages"]
    first = messages[0]["content"] if messages else ""
    if first.startswith(conversation_opening):
        return "foreground_answer"
    if "internal associative-memory retrieval planner" in first:
        return "retrieval_planner"
    if first.startswith("Consider whether these two historical utterances"):
        return "formation"
    if first.startswith("Review your provisional concept using the supplied historical user utterances"):
        return "concept_reasoning"
    return "other"


def summarize(records):
    phases = {}
    for ordinal, record in enumerate(records):
        if record["ordinal"] != ordinal or record["phase"] not in PHASES or record["stage"] not in STAGES:
            raise ValueError("invalid model observation identity")
        payload, response = record["request"], record["response"]
        model = payload["model"]
        if type(model) is not str or not model:
            raise ValueError("missing requested model identity")
        size = sum(len(message["content"].encode("utf-8")) for message in payload["messages"])
        phase = phases.setdefault(record["phase"], {
            "requests": 0, "responses_observed": 0, "request_text_bytes": 0,
            "observed_response_text_bytes": 0, "by_stage": dict.fromkeys(STAGES, 0), "by_model": {},
            "prompt_tokens": None, "output_tokens": None,
        })
        phase["requests"] += 1
        phase["request_text_bytes"] += size
        phase["by_stage"][record["stage"]] += 1
        phase["by_model"][model] = phase["by_model"].get(model, 0) + 1
        if response is not None:
            phase["responses_observed"] += 1
            phase["observed_response_text_bytes"] += len(response["message"]["content"].encode("utf-8"))
    for phase in phases.values():
        phase["responses_not_observed"] = phase["requests"] - phase["responses_observed"]
        if not phase["responses_observed"]:
            phase["observed_response_text_bytes"] = None
    return phases


class ModelObservation:
    """One observer per trial. A late handler cannot write to a later trial.

    Request order is receipt order at the fixture, not inference order. A
    response is recorded only after the fixture successfully writes it to
    its HTTP stream; this does not prove R2 accepted or archived it.
    """
    def __init__(self, conversation_opening):
        if type(conversation_opening) is not str or not conversation_opening:
            raise ValueError("original conversation policy prefix required")
        self.opening = conversation_opening
        self.phase = PHASES[0]
        self.records = []
        self.lock = threading.Lock()
        self.started_ns = time.monotonic_ns()

    def set_phase(self, phase):
        with self.lock:
            if phase not in PHASES or PHASES.index(phase) <= PHASES.index(self.phase):
                raise ValueError("model observation phases must advance")
            self.phase = phase

    def begin(self, payload):
        with self.lock:
            ordinal = len(self.records)
            self.records.append({"ordinal": ordinal, "phase": self.phase,
                                 "stage": request_stage(payload, self.opening),
                                 "request_elapsed_ns": time.monotonic_ns()-self.started_ns,
                                 "request": payload, "response": None})
            return ordinal

    def finish(self, ordinal, response):
        with self.lock:
            record = self.records[ordinal]
            if record["response"] is not None:
                raise ValueError("duplicate fixture model response")
            record["response"] = response

    def retain(self, path):
        path = Path(path)
        with self.lock:
            # Serialize one coherent observation, not a mutable list shared
            # with handler threads. Do not invent a response for canceled work.
            payload = canonical_bytes({"format": 1, "records": self.records})
            phases = summarize(self.records)
            reasoning = summarize_reasoning(self.records)
        with path.open("xb") as stream:
            stream.write(payload)
        return {"path": path.name, "sha256": hashlib.sha256(payload).hexdigest(),
                "requests": sum(p["requests"] for p in phases.values()), "phases": phases,
                "reasoning_offers": reasoning,
                "scope": "scripted fixture traffic; request/response text bytes, not tokenizer or real-model measurements"}
