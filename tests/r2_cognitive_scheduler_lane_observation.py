"""G11/V40: exact returned scheduler-dispatch observations, by placement.

A progress counter is the owner's reported nonblocked, nonyielded useful
unit, not a count of committed rows, internal empty probes or model calls.
Layout-specific lane semantics and historical missing data remain explicit.
"""
import re

SCOPE = "returned dispatches; nonblocked nonyielded owner-reported progress; not durable row counts"
RECURRENT = (
    "unclassified", "maintenance", "attention", "prospective", "historical",
    "knowledge", "refresh", "concept", "concept-source",
)
OUTER = (
    "feed", "recent", "gap", "extended", "intent-classification",
    "intent-candidate", "intent-history", "intent-knowledge-extended",
    "intent-cues", "intent-inventory",
)
LANES = {
    "three-file": RECURRENT + OUTER,
    "four-file": RECURRENT + OUTER + ("projection",),
    "one-file": (
        "unclassified", "maintenance", "attention", "prospective", "hypothesis",
        "association", "refresh", "feed", "gap", "extended", "concept",
        "classification", "knowledge", "formation", "history", "inventory",
        "cues", "recent",
    ),
}
FIELDS = ("attempts", "progress", "blocked", "yielded")
ROW = re.compile(
    r"layout=(one-file|three-file|four-file) lane=([0-9]+) attempts=([0-9]+) "
    r"progress=([0-9]+) blocked=([0-9]+) yielded=([0-9]+)"
)


def valid_lane_observation(record, layout, units):
    names = LANES.get(layout)
    if (names is None or type(units) is not int or units < 0 or
            not isinstance(record, dict) or set(record) != {"layout", "scope", "lanes", "attempts"} or
            record["layout"] != layout or record["scope"] != SCOPE or
            type(record["attempts"]) is not int or record["attempts"] != units or
            not isinstance(record["lanes"], dict) or set(record["lanes"]) != set(names)):
        return False
    for name, counts in record["lanes"].items():
        if (not isinstance(counts, dict) or set(counts) != set(FIELDS) or
                any(type(value) is not int or value < 0 for value in counts.values()) or
                counts["progress"] + counts["blocked"] + counts["yielded"] > counts["attempts"] or
                (name == "unclassified" and counts["progress"])):
            return False
    return sum(counts["attempts"] for counts in record["lanes"].values()) == units


def scheduler_lane_observation(log, enabled, layout, legacy_telemetry, summary):
    lines = re.findall(r"\[R2 Scheduler Lane\] ([^\r\n]*)", log)
    if legacy_telemetry or not enabled:
        if lines:
            raise ValueError("scheduler lane telemetry present for uninstrumented trial")
        return None
    names = LANES.get(layout)
    if names is None or len(lines) != len(names) or not isinstance(summary, dict):
        raise ValueError("scheduler lane inventory incomplete")
    lanes = {}
    for line in lines:
        match = ROW.fullmatch(line)
        if not match or match[1] != layout:
            raise ValueError("scheduler lane layout or row differs")
        index = int(match[2])
        if index >= len(names) or names[index] in lanes:
            raise ValueError("duplicate or unknown scheduler lane")
        lanes[names[index]] = dict(zip(FIELDS, map(int, match.groups()[2:])))
    record = {"layout": layout, "scope": SCOPE, "lanes": lanes,
              "attempts": sum(row["attempts"] for row in lanes.values())}
    if not valid_lane_observation(record, layout, summary.get("units")):
        raise ValueError("scheduler lane counters or denominator differ")
    return record
