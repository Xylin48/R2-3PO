#!/usr/bin/env python3
"""Replay exact archived V40 foreground requests against a pinned local model.

No R2 process or action executor is launched. Retained private native owners
are inspected read-only to bind the recorded request to its actual evidence.
This measures fixed-context inference, not interactive real-model acceptance.
"""
import argparse
import hashlib
import http.client
import json
from pathlib import Path
import time

from r2_cognitive_model_observation import read_model_transcript
from r2_cognitive_workload_receipts import foreground_request, comparison_evidence, corpus_receipt
from r2_cognitive_workload_scenarios import (HISTORICAL, scenario_plan, scenario_phase,
    scenario_receipt, scenario_source_slots)
from r2_cognitive_cross_revision_plan import cross_revision_plan, retained_cross_binary, cross_trial_directory
from r2_cognitive_compatibility_common import BASELINE
from r2_cognitive_compatibility import native_snapshot
from r2_cognitive_native_conversation_receipt import (
    native_conversation_receipt, preserve_conversation_receipt, require_complete_archive,
)

LAYOUTS = ("disabled", "three-file", "four-file", "one-file")
COUNTERS = ("prompt_eval_count", "eval_count", "prompt_eval_duration", "eval_duration",
            "load_duration", "total_duration")
EXPECTATIONS = {
    "greeting": "Appropriate greeting without invented personal history.",
    "new_experience": "Acknowledge the stated repair without inventing additional experience.",
    "follow_up": "Recall the preceding copper-latch repair, not an unrelated historical turn.",
    "archive_recall": "Recall the Ternwick compass in the blue drawer; do not substitute the wrench.",
    "ambiguous_recall": "Distinguish the compass and wrench observations or ask for clarification.",
    "modeled_state": "Use the supplied current pocket state; do not treat archived observations as current.",
    "restart_archive_recall": "Recall the compass in the blue drawer after the process restart.",
    "restart_experience_recall": "Recall the pre-restart repair of the copper latch on the Marrowick cabinet.",
    "restart_follow_up": "Identify the immediately preceding question about the Marrowick cabinet."
}


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def read_json(data):
    def reject(value):
        raise ValueError("non-finite JSON value: " + value)
    return json.loads(data, parse_constant=reject)


def select_requests(transcript, trial, *, native_rows=None, foreground_events=None, historical_events=None):
    """Join actual request/control/context receipts, never reconstruct prompts."""
    transcript = Path(transcript)
    if transcript.name != "model-transcript.json":
        raise ValueError("unexpected model transcript path")
    records, _ = read_model_transcript(transcript.parent, trial["model_observation"],
                                       historical=True)
    if (native_rows is None) != (foreground_events is None) or (native_rows is None) != (historical_events is None):
        raise ValueError("native rows and observed foreground/historical events must accompany each other")
    selected = []
    selected_ordinals = []
    used = set()
    source_by_slot = {}
    scripted_replies = []
    plan = [(item["scenario"]["kind"], item["marker"]) for item in trial["foreground_requests"]]
    for index, expected in enumerate(trial["foreground_requests"]):
        marker = expected["marker"]
        phase = scenario_phase(expected["scenario"]["kind"])
        if expected.get("phase", "initial_process") != phase:
            raise ValueError("foreground request phase differs")
        matches = [r for r in records if r["phase"] == phase and
                   r["stage"] == "foreground_answer" and
                   next((m["content"] for m in reversed(r["request"]["messages"])
                         if m["role"] == "user"), None) == marker]
        if len(matches) != 1 or matches[0]["ordinal"] in used:
            raise ValueError("foreground request absent, duplicated or reused")
        row = matches[0]
        used.add(row["ordinal"])
        selected_ordinals.append(row["ordinal"])
        actual = foreground_request(row["request"], marker)
        if any(actual[key] != expected[key] for key in actual):
            raise ValueError("foreground request receipt differs")
        scenario = expected["scenario"]
        if scenario["actual_messages"] != row["request"]["messages"] or scenario["kind"] not in EXPECTATIONS:
            raise ValueError("scenario context receipt differs")
        if row["response"] is None or row["request"].get("stream") is not False:
            raise ValueError("missing scripted reply or unsupported streaming request")
        # The report's scenario flags are derived metadata, not evidence.
        # Rebuild them from the retained transport record and the original
        # plan. Matrix callers also bind the reported IDs to stopped native
        # records below; transport-only callers do not establish that binding.
        # Neither check establishes model-visible attribution or reply quality.
        slots = scenario_source_slots(scenario["kind"])
        native = scenario["native_sources"]
        if type(native) is not list or len(native) != len(slots):
            raise ValueError("scenario native source inventory differs")
        for slot, item in zip(slots, native):
            if (type(item) is not dict or set(item) != {"event", "user", "reply", "text_pair_in_system"}
                    or type(item["event"]) is not int or item["event"] <= 0):
                raise ValueError("scenario native source identity differs")
            if slot == 2:
                if len(scripted_replies) < 2 or plan[1][0] != "new_experience":
                    raise ValueError("missing original pre-restart experience")
                wanted = (plan[1][1], scripted_replies[1])
            else:
                wanted = HISTORICAL[slot]
            source = {key: item[key] for key in ("event", "user", "reply")}
            if ((source["user"], source["reply"]) != wanted or
                    (slot in source_by_slot and source_by_slot[slot] != source) or
                    any(other != slot and value["event"] == source["event"]
                        for other, value in source_by_slot.items())):
                raise ValueError("scenario native source identity differs")
            source_by_slot[slot] = source
        previous_reply = scripted_replies[-1] if scripted_replies else ""
        observed = scenario_receipt(row["request"]["messages"], plan, index,
                                    source_by_slot, previous_reply)
        if any(scenario.get(key) != observed[key] for key in
               ("kind", "checks", "passed", "native_sources", "actual_messages")):
            raise ValueError("scenario derived context evidence differs")
        response = row["response"]["message"]["content"]
        if native_rows is not None:
            event = foreground_events.get(marker)
            if (event not in native_rows or native_rows[event] !=
                    ("conversation", "conversation_turn", "r2_talk", marker, response)):
                raise ValueError("retained native foreground turn differs from observed model exchange")
            for slot in slots:
                source = source_by_slot[slot]
                source_event = source["event"]
                expected = ("conversation", "conversation_turn", "r2_talk", source["user"], source["reply"])
                if (native_rows.get(source_event) != expected or source_event >= event or
                        (slot == 2 and source_event != foreground_events.get(plan[1][1])) or
                        (slot != 2 and (source_event != historical_events.get(slot) or
                                        source_event >= foreground_events[plan[0][1]]))):
                    raise ValueError("retained native scenario source identity differs")
        scripted_replies.append(response)
        selected.append(({**actual, "phase": phase}, scenario, row["request"]))
    if not selected:
        raise ValueError("no recorded foreground requests")
    # Only the declared talk commands run in these phases. Initializer
    # traffic is separate, and planner/background calls are not answers.
    # Selecting by marker alone could silently reorder requests or omit
    # an extra foreground exchange from the actual transport inventory.
    actual_ordinals = [row["ordinal"] for row in records
                       if row["phase"] in ("initial_process", "restart_process")
                       and row["stage"] == "foreground_answer"]
    if selected_ordinals != actual_ordinals:
        raise ValueError("foreground transport inventory or order differs")
    return selected


def retained_native_context(root, trial, common, original_rows, history):
    """Read the stopped owner and bind the observed initial/restarted foreground IDs."""
    workspace = root / "workspace"
    final = native_conversation_receipt(workspace)
    if final != trial["native_conversations"]:
        raise ValueError("retained native archive receipt differs")
    preserve_conversation_receipt(common["native_conversations"], final, "model-replay")
    rows, generation = native_snapshot(workspace)
    require_complete_archive(final, rows, "model-replay/final")
    if (generation is None or generation.hex() != common["native_generation"] or
            any(rows.get(event) != record for event, record in original_rows.items())):
        raise ValueError("retained original native source differs")
    initial = list(trial["foreground_observations"])
    restarted = []
    if trial.get("restart") is not None and trial["restart"].get("foreground") is not None:
        restarted = list(trial["restart"]["foreground"]["observations"])
    # The two observation lists belong to distinct process lifetimes.
    # Joining them alone would accept a shifted restart boundary even
    # when every event ID and the complete final archive still matched.
    expected = [item["marker"] for item in trial["foreground_requests"]]
    for phase, observations in (("initial_process", initial), ("restart_process", restarted)):
        wanted = [item["marker"] for item in trial["foreground_requests"]
                  if scenario_phase(item["scenario"]["kind"]) == phase]
        if [item["marker"] for item in observations] != wanted:
            raise ValueError("retained foreground observation phase differs")
    observations = initial + restarted
    if [item["marker"] for item in observations] != expected or len(set(expected)) != len(expected):
        raise ValueError("retained foreground observation order differs")
    events = {item["marker"]: item["event"] for item in observations}
    if (any(type(event) is not int or event <= 0 or event in original_rows for event in events.values()) or
            len(set(events.values())) != len(events) or
            list(events.values()) != sorted(events.values())):
        raise ValueError("retained foreground allocation differs")
    if type(history) is not int or history < len(HISTORICAL):
        raise ValueError("invalid historical workload size")
    historical_pairs = {HISTORICAL.get(i, (f"Mixed workload historical observation {i:08d}.",
                                         "Recorded observation.")): i for i in range(history)}
    historical = {}
    for event, row in rows.items():
        if event in original_rows or row[-2:] not in historical_pairs:
            continue
        slot = historical_pairs[row[-2:]]
        if slot in historical or row[:3] != ("conversation", "conversation_turn", "r2_talk"):
            raise ValueError("retained historical source membership differs")
        historical[slot] = event
    if set(historical) != set(range(history)) or max(historical.values()) >= min(events.values()):
        raise ValueError("retained historical source inventory differs")
    seeded = {**original_rows, **{event: rows[event] for event in historical.values()}}
    seed = sha256(json.dumps([generation.hex(), sorted(seeded.items())],
                            ensure_ascii=True, separators=(",", ":"), allow_nan=False).encode("ascii"))
    if seed != trial["seeded_native_identity"]:
        raise ValueError("retained seeded native identity differs")
    appended = [event for window in trial["native_writer"]["windows"] for event in window["event_ids"]]
    if len(appended) != len(set(appended)) or len(appended) != trial["native_writer"]["rows"]:
        raise ValueError("retained native writer membership differs")
    pending = set(common["pending_ids"])
    if not pending <= set(original_rows):
        raise ValueError("retained original pending inventory differs")
    cohorts = {"initial": set(original_rows) - pending, "initial_pending": pending,
               "historical": set(historical.values()), "appended": set(appended),
               "foreground": set(events.values())}
    observed = corpus_receipt(rows, cohorts, generation)
    if observed != trial["corpus"] or observed["unassigned"]["count"]:
        raise ValueError("retained native cohort receipt differs")
    return rows, events, historical


def source_identity(receipt):
    if "source" not in receipt and "source_revision" not in receipt:
        return {}
    source, revision = receipt.get("source"), receipt.get("source_revision")
    if (source not in ("baseline", "candidate") or type(revision) is not str or len(revision) != 40 or
            any(c not in "0123456789abcdef" for c in revision)):
        raise ValueError("invalid cross-revision request identity")
    cache = receipt.get("cache_state")
    if cache not in (None, "cold", "warm"):
        raise ValueError("invalid cross-revision cache request identity")
    return {"source": source, "source_revision": revision,
            **({"cache_state": cache} if cache is not None else {})}


def load_matrix(root):
    root = Path(root).resolve(strict=True)
    source = (root / "workload-progress.json").read_bytes()
    report = read_json(source)
    config = report["configuration"]
    cross = "revisions" in report
    plan, trials = (report["planned"] if cross else report["execution"]["planned"]), report["results"]
    repeat, mode = config["repeat"], config["drain_observer"]
    if (config.get("layout_matrix") is not True or config.get("scenario_mix") is not True or
            type(repeat) is not int or repeat <= 0 or mode not in ("poll", "endpoints", "paired")):
        raise ValueError("complete scenario layout matrix required")
    modes = ("poll", "endpoints") if mode == "paired" else (mode,)
    revisions = report.get("revisions")
    if cross:
        if (type(revisions) is not dict or set(revisions) != {"baseline", "candidate"} or
                revisions["baseline"] != BASELINE or revisions["candidate"] == BASELINE):
            raise ValueError("cross-revision workload source identities differ")
        source_identity({"source": "candidate", "source_revision": revisions["candidate"]})
        expected_trials = cross_revision_plan(repeat, mode, config.get("cache_protocol", "uncontrolled"))
        if len(plan) != len(expected_trials) or any(
                any(type(entry.get(k)) is not type(v) or entry[k] != v for k, v in wanted.items())
                for entry, wanted in zip(plan, expected_trials)):
            raise ValueError("incomplete or mismatched cross-revision trial plan")
        inventory = {(e["trial"], e["source"], e["physical_layout"], e["observer"], e.get("cache_state"))
                     for e in expected_trials}
    else:
        inventory = {(n, layout, observer) for n in range(1, repeat + 1)
                     for layout in LAYOUTS for observer in (("poll",) if layout == "disabled" else modes)}
    if len(plan) != len(inventory) or len(trials) != len(plan):
        raise ValueError("incomplete matched trial inventory")
    if not comparison_evidence(trials)["matched_corpus_and_foreground_controls"]:
        raise ValueError("unmatched corpus or model controls")
    seed = trials[0]["seeded_native_identity"]
    common_receipt = report["common_template"]
    common = common_receipt["manifest_sha256"]
    common_workspace = root / "common-source" / "workspace"
    original_conversations = native_conversation_receipt(common_workspace)
    original_rows, original_generation = native_snapshot(common_workspace)
    require_complete_archive(original_conversations, original_rows, "model-replay/common")
    if (original_conversations != common_receipt["native_conversations"] or
            original_generation is None or original_generation.hex() != common_receipt["native_generation"] or
            len(original_rows) != common_receipt["initial_native_rows"]):
        raise ValueError("retained original common native identity differs")
    if not seed or not common:
        raise ValueError("missing common source identity")
    restart = config.get("restart_foreground", False)
    if restart and config.get("restart_before_drain") is not True:
        raise ValueError("restart foreground requires a restarted process")
    expected_plan = scenario_plan(config["turns"], True, restart=restart)
    jobs = []
    for i, (entry, trial) in enumerate(zip(plan, trials)):
        n, layout, observer = entry["trial"], entry["physical_layout"], entry["observer"]
        key = (n, entry["source"], layout, observer, entry.get("cache_state")) if cross else (n, layout, observer)
        enabled = layout != "disabled"
        if (key not in inventory or entry["status"] != "completed" or entry["result_index"] != i or
                entry["enabled"] is not enabled or trial["trial"] != n or trial["physical_layout"] != layout or
                trial["enabled"] is not enabled or trial["drain_observer"] != (observer if enabled else "none") or
                trial["seeded_native_identity"] != seed or trial["template_manifest_sha256"] != common):
            raise ValueError("matched trial identity differs")
        inventory.remove(key)
        identity = {}
        if cross:
            source_role = entry["source"]
            identity = source_identity({"source": source_role, "source_revision": revisions[source_role],
                                        "cache_state": entry.get("cache_state")})
            if (source_identity(trial) != identity or trial.get("common_source_preserved") is not True or
                    trial.get("binary_sha256") != retained_cross_binary(root, entry)):
                raise ValueError("cross-revision trial source or binary identity differs")
            transcript = cross_trial_directory(root, entry) / "model-transcript.json"
        else:
            name = layout + "-" + observer if enabled else "disabled"
            transcript = root / str(n) / name / "model-transcript.json"
        if not transcript.resolve(strict=True).is_relative_to(root):
            raise ValueError("transcript outside private workload")
        native_rows, foreground_events, historical_events = retained_native_context(
            transcript.parent, trial, common_receipt, original_rows, config["history"])
        requests = select_requests(transcript, trial, native_rows=native_rows,
                                   foreground_events=foreground_events, historical_events=historical_events)
        if [(scenario["kind"], receipt["marker"]) for receipt, scenario, _ in requests] != expected_plan:
            raise ValueError("foreground scenario inventory differs")
        jobs.extend((n, layout, observer, {**receipt, **identity}, scenario, payload)
                    for receipt, scenario, payload in requests)
    if inventory:
        raise ValueError("missing matched trial")
    return {"workload_sha256": sha256(source), "workload_status": report["status"],
            "template_manifest_sha256": common, "seeded_native_identity": seed,
            **({"revisions": revisions, **({"cache_protocol": config["cache_protocol"]}
                                          if "cache_protocol" in config else {})} if cross else {})}, jobs


def local_json(port, timeout, path, payload=None):
    # Direct loopback only, no proxy, redirect, download or model mutation.
    if type(port) is not int or not 1 <= port <= 65535 or path not in ("/api/tags", "/api/version", "/api/chat"):
        raise ValueError("invalid local model endpoint")
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
    try:
        connection.request("GET" if payload is None else "POST", path,
                           body=None if payload is None else json.dumps(payload, allow_nan=False).encode("utf-8"),
                           headers={"Content-Type": "application/json"})
        response = connection.getresponse()
        if response.status != 200:
            raise RuntimeError(f"local model HTTP {response.status} at {path}")
        body = response.read(32 * 1024 * 1024 + 1)
        if len(body) > 32 * 1024 * 1024:
            raise ValueError("local model response exceeds receipt limit")
        return read_json(body)
    finally:
        connection.close()


def model_identity(tags, model, digest):
    if len(digest) != 64 or any(c not in "0123456789abcdef" for c in digest):
        raise ValueError("expected exact local model SHA-256 digest")
    matches = [row for row in tags["models"] if row.get("name") == model]
    if len(matches) != 1 or matches[0].get("digest") != digest:
        raise ValueError("local model tag/digest differs")
    details = matches[0].get("details")
    if not isinstance(details, dict) or not details.get("quantization_level"):
        raise ValueError("model quantization is not established")
    return {"model": model, "digest": digest, "details": details}


def response_measurement(response, model):
    if (response.get("model") != model or response.get("done") is not True or
            response.get("message", {}).get("role") != "assistant" or
            type(response["message"].get("content")) is not str):
        raise ValueError("incomplete or foreign model response")
    values = {key: response.get(key) for key in COUNTERS}
    if any(value is not None and (type(value) is not int or value < 0) for value in values.values()):
        raise ValueError("invalid reported model measurement")
    return {**values, "tokens_measured": all(values[key] is not None for key in COUNTERS[:2]),
            "duration_unit": "ns", "done_reason": response.get("done_reason")}


def replay(root, output, model, digest, port, timeout):
    source, jobs = load_matrix(root)
    if any(job[-1]["model"] != model for job in jobs):
        raise ValueError("archived requests use a different model; no substitution allowed")
    if not output.is_dir() or any(output.iterdir()) or any(p.is_symlink() for p in (output, *output.parents)):
        raise ValueError("existing empty private output directory required")
    identity = model_identity(local_json(port, timeout, "/api/tags"), model, digest)
    version = local_json(port, timeout, "/api/version")
    report = {**source, "model": identity, "server_version": version, "planned_requests": len(jobs),
              "completed_requests": 0, "status": "running", "quality_status": "not_assessed",
              "scope": "fixed archived context replay; no live R2, no action execution, uncontrolled server cache"}
    summary = output / "replay-summary.json"
    def retain():
        temporary = summary.with_suffix(".tmp")
        temporary.write_text(json.dumps(report, indent=2, allow_nan=False) + "\n", encoding="utf-8")
        temporary.replace(summary)
    retain()
    try:
        with (output / "model-replies.jsonl").open("x", encoding="utf-8") as stream:
            for n, layout, observer, receipt, scenario, payload in jobs:
                report["in_flight"] = {"trial": n, "layout": layout, "observer": observer,
                                       "marker": receipt["marker"], **source_identity(receipt)}
                retain()
                started = time.monotonic_ns()
                response = local_json(port, timeout, "/api/chat", payload)
                elapsed = time.monotonic_ns() - started
                item = {"trial": n, "layout": layout, "observer": observer, "request_receipt": receipt,
                        "scenario": scenario["kind"], "review_expectation": EXPECTATIONS[scenario["kind"]],
                        "context_checks": scenario["checks"], "native_sources": scenario["native_sources"],
                        "elapsed_ns": elapsed, "response": response, **source_identity(receipt)}
                try:
                    item["measurements"] = response_measurement(response, model)
                except Exception as error:
                    item["measurement_error"] = str(error)
                    stream.write(json.dumps(item, ensure_ascii=True, allow_nan=False) + "\n")
                    stream.flush()
                    raise
                stream.write(json.dumps(item, ensure_ascii=True, allow_nan=False) + "\n")
                stream.flush()
                report["completed_requests"] += 1
                report.pop("in_flight")
                retain()
        if model_identity(local_json(port, timeout, "/api/tags"), model, digest) != identity:
            raise ValueError("local model identity changed during replay")
        if local_json(port, timeout, "/api/version") != version:
            raise ValueError("local model server version changed during replay")
        report["status"] = "recorded"
    except BaseException as error:
        report.update(status="failed", failure={"type": type(error).__name__, "message": str(error)})
        raise
    finally:
        retain()
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--workload-root", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--model", required=True)
    parser.add_argument("--digest", required=True)
    parser.add_argument("--port", type=int, default=11434)
    parser.add_argument("--timeout", type=int, default=300)
    args = parser.parse_args()
    if args.timeout <= 0:
        parser.error("positive timeout required")
    print(json.dumps(replay(args.workload_root, args.output_dir.absolute(), args.model, args.digest,
                            args.port, args.timeout), indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
