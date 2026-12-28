"""Verify archived native replay witnesses without the producer's report code."""
from collections import Counter
from contextlib import closing
import hashlib
import io
import json
from pathlib import Path
import sqlite3
import sys
import tarfile
import tempfile
import zipfile

EVENTS = list(range(57, 62))
PROJECTION = 9081


def native_timings(lines, name):
    prefix = "[G08 " + name + "] "
    return [
        dict((key, int(value)) for key, value in (field.split("=") for field in line[len(prefix):].split()))
        for line in lines if line.startswith(prefix)
    ]


def verify_trial(inner, expected_digest, prefix):
    with tarfile.open(fileobj=io.BytesIO(inner), mode="r:xz") as native:
        def payload(name):
            with native.extractfile(prefix + "/" + name) as f:
                return f.read()

        result = json.loads(payload("result.json"))
        profile = json.loads(payload("opportunity-timing.json"))
        transcript = json.loads(payload("model-transcript.json"))
        assert result["events"] == profile["events"] == EVENTS
        assert result["native_rows"] == 4230
        assert all(result["initial_projection"][field] == PROJECTION for field in ("head", "applied", "acknowledged"))
        assert transcript["format"] == 1
        clocks = result["request_elapsed_ns"]
        matching = [row for row in transcript["records"]
                    if row["request_elapsed_ns"] in clocks]
        assert [row["request_elapsed_ns"] for row in matching] == clocks
        observed = []
        for row in matching:
            assert row["stage"] == "concept_reasoning"
            request = json.loads(row["request"]["messages"][-1]["content"])
            semantic = request["extended_semantic_review"]
            assert semantic["review_pass"] == 2
            answer = json.loads(row["response"]["message"]["content"])
            assert "extended_review" in answer
            observed.append(semantic["next_native_event"])
        assert observed == EVENTS
        assert result["offer_span_ns"] == clocks[-1] - clocks[0]
        binary = payload("r2-offline-conversation")
        assert hashlib.sha256(binary).hexdigest() == result["binary_sha256"]
        # The original compiler embeds each trial's absolute workspace in
        # R2_ROOT, R2_HOME, R2_WORKSPACE and the diary path macros.
        assert b"/g08-opportunity/" + prefix.encode() + b"/workspace" in binary

        assessment_counts = None
        with tempfile.TemporaryDirectory() as tmp:
            for i, member in enumerate(native):
                if not member.isfile() or not member.name.startswith(prefix + "/workspace/") or not member.name.endswith(".db"):
                    continue
                path = Path(tmp) / f"{i}.db"
                with native.extractfile(member) as f:
                    path.write_bytes(f.read())
                with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
                    assert db.execute("PRAGMA quick_check").fetchall() == [("ok",)]
                    assert db.execute("PRAGMA foreign_key_check").fetchall() == []
                    if not db.execute("SELECT name FROM sqlite_master WHERE name='ci_extended_assessment'").fetchone():
                        continue
                    assert assessment_counts is None
                    assessment_counts = db.execute(
                        "SELECT count(*) FROM ci_extended_assessment GROUP BY start_version ORDER BY start_version"
                    ).fetchall()
                    assert db.execute("SELECT count(*) FROM ci_extended_deferred_v1").fetchone() == (1,)
        assert assessment_counts == [(52,), (43,)]

        lines = payload("continued.log").decode(errors="replace").splitlines()
    ticks = native_timings(lines, "Host Tick Time")
    reasoning = native_timings(lines, "Reasoning Time")
    native_dispatch = native_timings(lines, "Native Dispatch")
    visits = native_timings(lines, "Selection Visit")
    snapshots = native_timings(lines, "Selection Snapshot")
    assert visits and snapshots
    assert all(v["begin"] <= v["checked"] <= v["observed"] <= v["end"] for v in visits)
    assert all(s["begin"] <= s["checkpoint"] <= s["review"] <= s["attention"] <= s["end"]
               for s in snapshots)
    assert sum(record["attempted"] for record in reasoning) == 5
    assert all(tick["end"] <= following["begin"] for tick, following in zip(ticks, ticks[1:]))
    stamps = [result["observer_started_ns"] + clock for clock in clocks]
    for start, end, row in zip(stamps[:-1], stamps[1:], profile["windows"], strict=True):
        overlapping_ticks = [tick for tick in ticks if tick["begin"] < end and tick["end"] > start]
        work = sum(min(end, tick["end"]) - max(start, tick["begin"]) for tick in overlapping_ticks)
        optional = [item for item in reasoning if start <= item["begin"] < end]
        assert row["span_ns"] == end - start
        assert row["inside_host_tick_ns"] == work
        assert row["between_host_ticks_ns"] == end - start - work
        assert row["optional_calls"] == len(optional)
        assert row["selected_result_counts"] == dict(Counter(str(item["selected"]) for item in optional))
        assert row["no_selected_thread"] == sum(not item["thread"] for item in optional)
        assert row["model_not_due"] == sum(not item["due"] for item in optional)
        if native_dispatch:
            dispatches = [item for item in native_dispatch if start <= item["begin"] < end]
            lanes = Counter(f'{item["outer"]}/{item["recurrent"]}' for item in dispatches)
            assert {lane: entry["units"] for lane, entry in row["dispatch_by_lane"].items()} == lanes
            elapsed = Counter()
            advances = 0
            for item in dispatches:
                elapsed[f'{item["outer"]}/{item["recurrent"]}'] += item["end"] - item["begin"]
                advances += ((item["outer"], item["recurrent"]) == (1, 8)
                             and item["before_thread"] == item["after_thread"]
                             and item["before_version"] == item["after_version"]
                             and item["before_next"] + 1 == item["after_next"])
            assert elapsed == {lane: entry["ns"] for lane, entry in row["dispatch_by_lane"].items()}
            assert row["source_cursor_advances"] == advances
            edges = list(zip(overlapping_ticks, overlapping_ticks[1:]))
            assert row["complete_intertick_edges"] == len(edges)
            assert row["requested_pause_ns"] == sum(a["pause_ms"] for a, _ in edges) * 1_000_000
            assert row["matched_intertick_ns"] == sum(b["begin"] - a["end"] for a, b in edges)
    stage_windows = []
    for start, end in zip(stamps, stamps[1:]):
        window = [visit for visit in visits if start <= visit["begin"] <= visit["end"] <= end]
        assert [visit["next"] for visit in window] == list(range(1,35))
        guarded = []
        for visit in window:
            contained = [snap for snap in snapshots if visit["begin"] <= snap["begin"] <= snap["end"] <= visit["end"]]
            assert len(contained) == 2
            assert all(snap["thread"] == visit["thread"] and snap["version"] == visit["version"] for snap in contained)
            assert contained[0]["next"] + 1 == contained[1]["next"] == visit["next"]
            guarded.extend(contained)
        def elapsed(records, first, last):
            return sum(record[last] - record[first] for record in records)
        stage_windows.append({"n":len(window),
                              "pre_ns":elapsed(window,"begin","checked"),
                              "native_ns":elapsed(window,"checked","observed"),
                              "post_ns":elapsed(window,"observed","end"),
                              "checkpoint_ns":elapsed(guarded,"begin","checkpoint"),
                              "review_ns":elapsed(guarded,"checkpoint","review"),
                              "attention_ns":elapsed(guarded,"review","attention"),
                              "cursor_ns":elapsed(guarded,"attention","end")})
    evidence = native_timings(lines,"Evidence Stage")
    feedback = native_timings(lines,"Evidence Feedback")
    keys = ("begin","opened","registry","read","written","projected","acked","confirmed")
    native_windows = []
    for start, end in zip(stamps,stamps[1:]):
        counts = Counter()
        feedback_ns = 0
        feedback_count = 0
        for visit in (v for v in visits if start <= v["begin"] <= v["end"] <= end):
            witnesses = [e for e in evidence if visit["checked"] <= e["begin"] <= e["confirmed"] <= visit["observed"]]
            assert len(witnesses) == 1
            event = witnesses[0]
            counts["n"] += 1
            for before,after in zip(keys,keys[1:]):
                assert event[after] >= event[before]
                counts[after] += event[after]-event[before]
            for followup in (f for f in feedback if visit["checked"] <= f["begin"] <= f["end"] <= visit["observed"]):
                assert event["native_id"] == followup["native_id"]
                feedback_ns += followup["end"]-followup["begin"]
                feedback_count += 1
        native_windows.append(dict(counts,feedback_ns=feedback_ns,feedback_n=feedback_count))
    assert native_windows == profile["native_evidence_stages"]
    writer = native_timings(lines,"Writer Stage")
    fields=("begin","reserved","authenticated","staged","previewed","validated","next_cut","commit","end")
    writer_windows=[]
    for start,end in zip(stamps,stamps[1:]):
        totals=Counter()
        for visit in (v for v in visits if start <= v["begin"] <= v["end"] <= end):
            source_rows=[e for e in evidence if visit["checked"] <= e["begin"] <= e["confirmed"] <= visit["observed"]]
            assert len(source_rows)==1
            record=source_rows[0]
            matching=[w for w in writer if record["read"] <= w["begin"] <= w["end"] <= record["written"]]
            assert len(matching)==1
            observed=matching[0]
            totals["n"]+=1
            for name in ("reusable","bounded","local_only","trace_uncertain"):
                assert observed[name] in (0,1)
                totals[name]+=observed[name]
            for before,after in zip(fields,fields[1:]):
                assert observed[before] <= observed[after]
                totals[after]+=observed[after]-observed[before]
        writer_windows.append(dict(totals))
    assert writer_windows == profile["source_writer_stages"]
    assert stage_windows == profile["selection_stages"]
    assert len(profile["windows"]) == 4
    return {"raw_sha256": expected_digest, "binary_sha256": result["binary_sha256"],
            "deferred_assessments_by_pass": [52, 43], "dispatch_records": len(native_dispatch), **profile}


if __name__ == "__main__":
    archive, sha256 = sys.argv[1:]
    raw = Path(archive).read_bytes()
    assert hashlib.sha256(raw).hexdigest() == sha256
    with zipfile.ZipFile(io.BytesIO(raw)) as wrapper:
        assert wrapper.namelist() == ["g08-opportunity.tar.xz"] and wrapper.testzip() is None
        inner = wrapper.read("g08-opportunity.tar.xz")
    arms = ("candidate-1",)
    reports = {arm: verify_trial(inner, sha256, "results/" + arm) for arm in arms}
    assert len({report["binary_sha256"] for report in reports.values()}) == len(arms)
    elapsed = {arm: sum(row["span_ns"] for row in reports[arm]["windows"]) for arm in arms}
    source_ns = {arm: sum(row["dispatch_by_lane"]["1/8"]["ns"] for row in reports[arm]["windows"])
                 for arm in arms}
    for report in reports.values():
        assert [row["source_cursor_advances"] for row in report["windows"]] == [34] * 4
    print(json.dumps({"raw_sha256": sha256, "operation": "detached native evidence observation profile",
                      "events": EVENTS,
                      "source_writer_stages": reports["candidate-1"]["source_writer_stages"],
                      "first_to_fifth_offer_ns": elapsed, "source_dispatch_ns": source_ns,
                      "binaries": {arm: reports[arm]["binary_sha256"] for arm in arms}},
                     indent=2, sort_keys=True))
