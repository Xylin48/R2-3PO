"""Observe exact private V40 model traffic without changing the fixture reply."""
import hashlib
import json
from pathlib import Path
import threading
import time
from r2_cognitive_reasoning_observation import summarize_reasoning, valid_reasoning_observation
from r2_cognitive_workload_receipts import foreground_request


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



MODEL_SCOPE = "scripted fixture traffic; request/response text bytes, not tokenizer or real-model measurements"
ORIGINAL_CONVERSATION_OPENING = "You are the robot running this program. Your name is R2-3PO."


def transcript_receipt(path, records, payload):
    phases = summarize(records)
    return {"path": path.name, "sha256": hashlib.sha256(payload).hexdigest(),
            "requests": sum(p["requests"] for p in phases.values()), "phases": phases,
            "reasoning_offers": summarize_reasoning(records), "scope": MODEL_SCOPE}


def read_model_transcript(root, receipt, conversation_opening=ORIGINAL_CONVERSATION_OPENING,
                          *, historical=False):
    """Read and reconstruct the exact transport evidence once.

    Only the separate historical foreground replay path may read older
    format-1 receipts that did not yet include reasoning measurements or
    request timestamps. Missing fields stay missing. Current workload
    acceptance always requires the complete modern observation contract.
    """
    root = Path(root).absolute()
    path = root / "model-transcript.json"
    try:
        if (type(receipt) is not dict or receipt.get("path") != path.name or
                not path.is_file() or any(p.is_symlink() for p in (path, *path.parents))):
            raise ValueError("missing or aliased model transcript")
        payload = path.read_bytes()
        if hashlib.sha256(payload).hexdigest() != receipt.get("sha256"):
            raise ValueError("retained model transcript digest differs")
        data = json.loads(payload)
        if (type(data) is not dict or set(data) != {"format", "records"} or
                type(data["format"]) is not int or data["format"] != 1 or
                type(data["records"]) is not list or canonical_bytes(data) != payload):
            raise ValueError("invalid canonical model transcript")
        records = data["records"]
        legacy = historical and "reasoning_offers" not in receipt
        timed = not legacy or (bool(records) and "request_elapsed_ns" in records[0])
        fields = {"ordinal", "phase", "stage", "request", "response"}
        if timed:
            fields.add("request_elapsed_ns")
        prior_phase, prior_time = -1, -1
        for ordinal, record in enumerate(records):
            if (type(record) is not dict or set(record) != fields or
                    type(record["ordinal"]) is not int or record["ordinal"] != ordinal or
                    record["phase"] not in PHASES or PHASES.index(record["phase"]) < prior_phase or
                    record["stage"] != request_stage(record["request"], conversation_opening)):
                raise ValueError("invalid retained model request identity or order")
            if timed:
                elapsed = record["request_elapsed_ns"]
                if type(elapsed) is not int or elapsed < 0 or elapsed < prior_time:
                    raise ValueError("invalid retained model request identity or order")
                prior_time = elapsed
            prior_phase = PHASES.index(record["phase"])
        if legacy:
            phases = summarize(records)
            rebuilt = {"path": path.name, "sha256": hashlib.sha256(payload).hexdigest(),
                       "requests": sum(p["requests"] for p in phases.values()), "phases": phases,
                       "scope": MODEL_SCOPE}
        else:
            rebuilt = transcript_receipt(path, records, payload)
        if canonical_bytes(rebuilt) != canonical_bytes(receipt):
            raise ValueError("retained model transcript and measurement receipt differs")
        return records, rebuilt
    except (KeyError, TypeError, AttributeError, IndexError, OverflowError, OSError) as error:
        raise ValueError("invalid retained model transcript") from error


def verify_model_transcript(root, receipt, conversation_opening=ORIGINAL_CONVERSATION_OPENING,
                            *, strict=False, enabled=True, foreground_requests=None):
    """Verify retained model measurements and any reported foreground controls."""
    records, rebuilt = read_model_transcript(root, receipt, conversation_opening)
    if not valid_reasoning_observation(rebuilt, strict=strict, enabled=enabled):
        raise ValueError("retained reasoning offers do not satisfy requested scope")
    if foreground_requests is not None:
        foreground = [record for record in records if record["stage"] == "foreground_answer"
                      and record["phase"] in ("initial_process", "restart_process")]
        if not foreground or len(foreground) != len(foreground_requests):
            raise ValueError("retained foreground request inventory differs")
        for record, expected in zip(foreground, foreground_requests):
            payload = record["request"]
            actual = foreground_request(payload, expected["marker"])
            scenario = expected.get("scenario")
            if (record["response"] is None or
                    record["phase"] != expected.get("phase", "initial_process") or
                    any(expected.get(key) != value for key, value in actual.items()) or
                    (scenario is not None and scenario.get("actual_messages") != payload["messages"])):
                raise ValueError("retained foreground request controls, context or phase differs")
    return rebuilt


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
            receipt = transcript_receipt(path, self.records, payload)
        with path.open("xb") as stream:
            stream.write(payload)
        return receipt
