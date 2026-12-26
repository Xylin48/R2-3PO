#!/usr/bin/env python3
"""Account for a detached prepared-host timing window on one monotonic clock."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re


def tagged(log, tag, fields):
    pattern = re.escape(f"[R2 {tag}]") + "".join(
        rf" {field}=({value_pattern})" for field, value_pattern in fields)
    return [dict(zip((field for field, _ in fields), match.groups()))
            for match in re.finditer(pattern, log)]


def numeric(log, tag, *fields):
    return [{key: int(value) for key, value in record.items()}
            for record in tagged(log, tag, [(name, r"-?\d+") for name in fields])]


def ordered(intervals):
    if any(not 0 < begin <= end for begin, end in intervals):
        raise ValueError("invalid clock bounds")
    if any(a[1] > b[0] for a, b in zip(intervals, intervals[1:])):
        raise ValueError("overlapping observations")


def inside(parents, children):
    cursor = iter(parents)
    parent = next(cursor, None)
    for begin, end in children:
        while parent is not None and parent[1] < end:
            parent = next(cursor, None)
        if parent is None or begin < parent[0]:
            raise ValueError("nested timing falls outside its owner")


def account(log, window=None):
    loops = numeric(log, "Opportunity Host", "wait_ms", "next_ms", "idle_wait",
                    "wait_ns", "wake_ns", "host_begin_ns", "host_end_ns")
    optional = numeric(log, "Opportunity Optional", "start_ns", "end_ns", "due", "recovery")
    dispatch = numeric(log, "Opportunity Dispatch", "lane", "status", "start_ns", "end_ns")
    extended_build = tagged(log, "Stage Profile",
                            [("version", r"\d+"), ("part", r"[a-z-]+"), ("rc", r"-?\d+"),
                             ("rotation", r"\d+"), ("model_due", r"\d+"),
                             ("start_ns", r"\d+"), ("end_ns", r"\d+")])
    if not loops or not optional or not dispatch:
        raise ValueError("incomplete host timing")
    if any(not 0 < row["wait_ns"] <= row["wake_ns"] <= row["host_begin_ns"] <= row["host_end_ns"]
           or row["idle_wait"] not in (0, 1) for row in loops):
        raise ValueError("invalid worker phase ordering")
    hosts = [(row["host_begin_ns"], row["host_end_ns"]) for row in loops]
    opts = [(row["start_ns"], row["end_ns"]) for row in optional]
    steps = [(row["start_ns"], row["end_ns"]) for row in dispatch]
    builds = [(int(row["start_ns"]), int(row["end_ns"])) for row in extended_build]
    for items in ([(r["wait_ns"], r["host_end_ns"]) for r in loops], hosts, opts, steps, builds,
                  sorted(opts + steps)):
        ordered(items)
    inside(hosts, sorted(opts + steps))
    inside(opts, builds)
    begin, end = window if window is not None else (loops[0]["wait_ns"], loops[-1]["host_end_ns"])
    if not loops[0]["wait_ns"] <= begin < end <= loops[-1]["host_end_ns"]:
        raise ValueError("window extends outside measured worker extent")

    def duration(start, stop):
        return max(0, min(end, stop) - max(begin, start))

    def total(intervals):
        return sum(duration(a, b) for a, b in intervals)

    counts = Counter()
    lanes = Counter()
    for row, (a, b) in zip(dispatch, steps):
        if elapsed := duration(a, b):
            lanes[row["lane"]] += elapsed
            counts[row["lane"]] += 1
    breakdown = {
        "active_sleep": total((r["wait_ns"], r["wake_ns"]) for r in loops if not r["idle_wait"]),
        "idle_sleep": total((r["wait_ns"], r["wake_ns"]) for r in loops if r["idle_wait"]),
        "native_worker_outside_host": total((r["wake_ns"], r["host_begin_ns"]) for r in loops),
        "optional_outside_stage_owner": total(opts) - total(builds),
        "stage_owner": total(builds),
        "recurrent_dispatch": total(steps),
        "host_unattributed": total(hosts) - total(opts) - total(steps),
    }
    breakdown["between_worker_iterations"] = end - begin - sum(breakdown.values())
    if any(value < 0 for value in breakdown.values()):
        raise ValueError("timing categories overlap")
    return {"start_ns": begin, "end_ns": end, "interval_ns": end - begin,
            "categories_ns": breakdown, "dispatch_by_lane_ns": dict(lanes),
            "dispatch_by_lane_visits": dict(counts)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--stage-profile", type=Path)
    args = parser.parse_args()
    window = None
    if args.stage_profile:
        profile = json.loads(args.stage_profile.read_text())
        window = profile["last_synthesis_request_ns"], profile["adoption_request_ns"]
    print(json.dumps(account(args.log.read_text(errors="replace"), window), indent=2))


if __name__ == "__main__":
    main()
