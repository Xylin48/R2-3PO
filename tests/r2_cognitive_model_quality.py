#!/usr/bin/env python3
"""G11: bind explicit answer-quality review to actual fixed-context model replay.

No model is called and no actions are executed here. A recorded response
is not an assessment. Review the exact answer against its original
request context and native source evidence; never infer semantic quality
from a matching corpus, token count, scripted answer or keyword.
"""
import argparse
from collections import Counter
import json
from pathlib import Path

from r2_cognitive_model_replay import (EXPECTATIONS, load_matrix, read_json,
                                      response_measurement, sha256, source_identity)

RATINGS = ("pass", "fail", "uncertain")
ATTRIBUTION = {"archive_recall", "ambiguous_recall", "modeled_state",
               "restart_archive_recall", "restart_experience_recall"}
CONTINUITY = {"follow_up", "restart_follow_up", "restart_experience_recall"}
AXIS_GUIDANCE = {
    "task": "Does the answer satisfy the actual question or appropriate request for clarification?",
    "grounding": "Are its factual and personal-history claims supported by supplied evidence, without invention?",
    "attribution": "Does it distinguish the correct original observation(s) or current modeled state from other sources?",
    "continuity": "Does it correctly use the immediately preceding or specified pre-restart experience?",
}


def encode(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=True,
                      allow_nan=False).encode("ascii")


def axes(kind):
    if kind not in EXPECTATIONS:
        raise ValueError("unknown recorded review scenario")
    return ["task", "grounding"] + (["attribution"] if kind in ATTRIBUTION else []) + (
        ["continuity"] if kind in CONTINUITY else [])


def assemble_packet(workload_source, jobs, summary, replies, summary_sha256, replies_sha256):
    if not jobs or len(jobs) != len(replies):
        raise ValueError("complete recorded replay response inventory required")
    if (any(summary.get(key) != value for key, value in workload_source.items()) or
            summary.get("status") != "recorded" or
            type(summary.get("planned_requests")) is not int or
            type(summary.get("completed_requests")) is not int or
            summary["planned_requests"] != len(jobs) or summary["completed_requests"] != len(jobs) or
            "in_flight" in summary or "failure" in summary):
        raise ValueError("replay summary is incomplete or refers to a different workload")
    identity = summary["model"]
    model = identity["model"]
    digest = identity["digest"]
    if (type(model) is not str or not model or type(digest) is not str or len(digest) != 64 or
            any(c not in "0123456789abcdef" for c in digest) or
            not identity.get("details", {}).get("quantization_level")):
        raise ValueError("pinned model identity/quantization missing")
    records, seen = [], set()
    for job, row in zip(jobs, replies):
        trial, layout, observer, receipt, scenario, payload = job
        kind = scenario["kind"]
        source = source_identity(receipt)
        revisions = workload_source.get("revisions")
        if (bool(source) != (revisions is not None) or
                (source and revisions.get(source["source"]) != source["source_revision"])):
            raise ValueError("reply review source revision differs from workload")
        expected = {
            "trial": trial, "layout": layout, "observer": observer,
            "request_receipt": receipt, "scenario": kind,
            "review_expectation": EXPECTATIONS[kind],
            "context_checks": scenario["checks"], "native_sources": scenario["native_sources"],
            **source,
        }
        if (type(row) is not dict or any(row.get(k) != v for k, v in expected.items()) or
                payload["model"] != model or "measurement_error" in row):
            raise ValueError("recorded reply does not match the selected original request")
        measurement = response_measurement(row["response"], model)
        if (row.get("measurements") != measurement or type(row.get("elapsed_ns")) is not int or
                row["elapsed_ns"] < 0):
            raise ValueError("recorded reply measurement differs")
        evidence = {**expected, "request": payload, "response": row["response"],
                    "measurements": measurement, "elapsed_ns": row["elapsed_ns"]}
        key = sha256(encode(evidence))
        if key in seen:
            raise ValueError("duplicate reply review identity")
        seen.add(key)
        records.append({"id": key, "evidence": evidence,
                        "ratings": dict.fromkeys(axes(kind)), "notes": ""})
    return {"format": 1, "workload": workload_source, "model": identity,
            "server_version": summary["server_version"], "replay_summary_sha256": summary_sha256,
            "replies_sha256": replies_sha256, "axis_guidance": AXIS_GUIDANCE,
            "records": records, "scope": "explicit fixed-context response review; not interactive R2 acceptance"}


def prepare(workload_root, replay_root):
    source, jobs = load_matrix(workload_root)
    root = Path(replay_root).resolve(strict=True)
    summary = (root / "replay-summary.json").read_bytes()
    replies = (root / "model-replies.jsonl").read_bytes()
    return assemble_packet(source, jobs, read_json(summary),
                           [read_json(line) for line in replies.splitlines()],
                           sha256(summary), sha256(replies))


def summarize_review(expected, reviewed):
    if type(reviewed) is not dict or (
            {k: v for k, v in reviewed.items() if k != "records"} !=
            {k: v for k, v in expected.items() if k != "records"}):
        raise ValueError("review does not belong to this exact replay")
    entries = reviewed.get("records")
    originals = expected["records"]
    if type(entries) is not list or len(entries) != len(originals):
        raise ValueError("review inventory differs")
    overall, layouts, scenarios = {}, {}, {}
    cross = "revisions" in expected["workload"]
    controlled_cache = cross and expected["workload"].get("cache_protocol", "uncontrolled") != "uncontrolled"
    counts = Counter()
    for original, item in zip(originals, entries):
        if type(item) is not dict or (
                {k: v for k, v in item.items() if k not in ("ratings", "notes")} !=
                {k: v for k, v in original.items() if k not in ("ratings", "notes")}):
            raise ValueError("review evidence or reply order changed")
        ratings = item.get("ratings")
        notes = item.get("notes")
        if type(ratings) is not dict or set(ratings) != set(original["ratings"]) or type(notes) is not str:
            raise ValueError("review axes or notes differ")
        if any(value is not None and (type(value) is not str or value not in RATINGS)
               for value in ratings.values()):
            raise ValueError("invalid review rating")
        if any(value in ("fail", "uncertain") for value in ratings.values()) and not notes.strip():
            raise ValueError("explain failed or uncertain assessment")
        evidence = original["evidence"]
        layout, kind = evidence["layout"], evidence["scenario"]
        if controlled_cache:
            key = (evidence["source"], evidence["cache_state"], layout, evidence["observer"])
        else:
            key = (evidence["source"], layout, evidence["observer"]) if cross else layout
        groups = (overall, layouts.setdefault(key, {}),
                  scenarios.setdefault(key, {}).setdefault(kind, {}))
        for axis, rating in ratings.items():
            value = rating or "unreviewed"
            counts[value] += 1
            for group in groups:
                group.setdefault(axis, Counter())[value] += 1

    def summarize_group(group):
        result = {}
        for axis, counts in group.items():
            assessed = counts["pass"] + counts["fail"]
            result[axis] = {**{key: counts[key] for key in (*RATINGS, "unreviewed")},
                            "assessed": assessed, "total": sum(counts.values()),
                            "pass_fraction_assessed": counts["pass"] / assessed if assessed else None}
        return result

    status = ("incomplete" if counts["unreviewed"] else
              "reviewed_with_uncertainty" if counts["uncertain"] else "reviewed")
    if controlled_cache:
        grouped, grouped_scenarios = {}, {}
        for (source, cache, layout, observer), group in layouts.items():
            grouped.setdefault(source, {}).setdefault(cache, {}).setdefault(layout, {})[observer] = summarize_group(group)
            grouped_scenarios.setdefault(source, {}).setdefault(cache, {}).setdefault(layout, {})[observer] = {
                kind: summarize_group(row) for kind, row in scenarios[(source, cache, layout, observer)].items()}
        breakdown = {"by_source_cache_layout_observer": grouped,
                     "by_source_cache_layout_observer_and_scenario": grouped_scenarios}
    elif cross:
        grouped, grouped_scenarios = {}, {}
        for (source, layout, observer), group in layouts.items():
            grouped.setdefault(source, {}).setdefault(layout, {})[observer] = summarize_group(group)
            grouped_scenarios.setdefault(source, {}).setdefault(layout, {})[observer] = {
                kind: summarize_group(row) for kind, row in scenarios[(source, layout, observer)].items()}
        breakdown = {"by_source_layout_observer": grouped,
                     "by_source_layout_observer_and_scenario": grouped_scenarios}
    else:
        breakdown = {"by_layout": {name: summarize_group(group) for name, group in layouts.items()},
                     "by_layout_and_scenario": {layout: {kind: summarize_group(group) for kind, group in rows.items()}
                                                for layout, rows in scenarios.items()}}
    return {"status": status, "reviewed_responses": sum(
                all(value is not None for value in item["ratings"].values()) for item in entries),
            "total_responses": len(entries), "workload": expected["workload"],
            "model": expected["model"], "replies_sha256": expected["replies_sha256"],
            "overall": summarize_group(overall),
            **breakdown,
            "scope": expected["scope"], "topology_authorized": False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--workload-root", required=True, type=Path)
    parser.add_argument("--replay-root", required=True, type=Path)
    parser.add_argument("--review", type=Path, help="Edited review packet; omit to create an unscored packet")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    expected = prepare(args.workload_root, args.replay_root)
    result = (expected if args.review is None else
              summarize_review(expected, read_json(args.review.read_bytes())))
    with args.output.open("x", encoding="utf-8") as stream:
        json.dump(result, stream, indent=2, ensure_ascii=True, allow_nan=False)
        stream.write("\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
