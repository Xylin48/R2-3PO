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
        "cues", "recent", "concept-source",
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

AUX_SCOPE = "optional host callback outcomes and actual idle fall-through probes; not durable rows or inference tokens"
OPTIONAL_FIELDS = ("visits", "consumed", "preparation_progress", "model_attempts", "accepted")
PROBE_FIELDS = ("recent_idle", "gap_idle", "resume_empty", "projection_idle",
                "reasoning_projection_idle", "knowledge_fallback", "extended_fallback", "discovery_fallback")
OPTIONAL_ROW = re.compile(
    r"layout=(one-file|three-file|four-file) lane=(formation|reasoning) "
    + " ".join(name + r"=([0-9]+)" for name in OPTIONAL_FIELDS)
)
PROBE_ROW = re.compile(
    r"layout=(one-file|three-file|four-file) "
    + " ".join(name + r"=([0-9]+)" for name in PROBE_FIELDS)
)


def valid_aux_observation(record, layout, summary):
    if (layout not in LANES or not isinstance(summary, dict) or
            any(type(summary.get(k)) is not int or summary[k] < 0 for k in ("units", "optional")) or
            not isinstance(record, dict) or set(record) != {"layout", "scope", "optional", "probes"} or
            record["layout"] != layout or record["scope"] != AUX_SCOPE):
        return False
    optional, probes = record["optional"], record["probes"]
    if (not isinstance(optional, dict) or set(optional) != {"formation", "reasoning"} or
            not isinstance(probes, dict) or set(probes) != set(PROBE_FIELDS) or
            any(type(v) is not int or v < 0 for v in probes.values())):
        return False
    for counts in optional.values():
        if (not isinstance(counts, dict) or set(counts) != set(OPTIONAL_FIELDS) or
                any(type(v) is not int or v < 0 for v in counts.values()) or
                counts["consumed"] > counts["visits"] or
                counts["preparation_progress"] + counts["model_attempts"] > counts["consumed"] or
                counts["accepted"] > counts["model_attempts"]):
            return False
    if sum(c["consumed"] for c in optional.values()) != summary["optional"]:
        return False
    if layout != "three-file":
        if (type(summary.get("model_attempts")) is not int or
                sum(c["model_attempts"] for c in optional.values()) != summary["model_attempts"]):
            return False
    if layout != "four-file" and (probes["projection_idle"] or probes["reasoning_projection_idle"]):
        return False
    if layout == "one-file" and any(probes[k] for k in
            ("gap_idle", "resume_empty", "knowledge_fallback", "extended_fallback")):
        return False
    units = summary["units"]
    return (all(probes[k] <= units for k in ("recent_idle", "gap_idle", "resume_empty", "discovery_fallback")) and
            probes["knowledge_fallback"] + probes["extended_fallback"] <= units and
            probes["projection_idle"] <= 2 * units and
            probes["reasoning_projection_idle"] <= optional["reasoning"]["visits"])


def scheduler_aux_observation(log, enabled, layout, legacy_telemetry, summary):
    optional_rows = re.findall(r"\[R2 Scheduler Optional\] ([^\r\n]*)", log)
    probe_rows = re.findall(r"\[R2 Scheduler Probes\] ([^\r\n]*)", log)
    if legacy_telemetry or not enabled:
        if optional_rows or probe_rows:
            raise ValueError("optional/probe telemetry present for uninstrumented trial")
        return None
    if len(optional_rows) != 2 or len(probe_rows) != 1:
        raise ValueError("optional/probe inventory incomplete")
    optional = {}
    for row in optional_rows:
        m = OPTIONAL_ROW.fullmatch(row)
        if not m or m[1] != layout or m[2] in optional:
            raise ValueError("optional lane identity differs")
        optional[m[2]] = dict(zip(OPTIONAL_FIELDS, map(int, m.groups()[2:])))
    m = PROBE_ROW.fullmatch(probe_rows[0])
    if not m or m[1] != layout:
        raise ValueError("scheduler probe identity differs")
    record = {"layout": layout, "scope": AUX_SCOPE, "optional": optional,
              "probes": dict(zip(PROBE_FIELDS, map(int, m.groups()[1:])))}
    if not valid_aux_observation(record, layout, summary):
        raise ValueError("optional/probe counters or denominator differ")
    return record
