"""Reconcile extended progress timings from the raw selection traces."""
import collections
import hashlib
import json
import sys
from pathlib import Path

CUTS = {"initial": (101, 9646, 46, 47), "later": (106, 10540, 51, 52)}
ARMS = ("control-1", "profile-1", "profile-2", "control-2")
STABLE_KEYS = ("version", "head", "done", "next_ref")
DIRECT = {"progress_base", "cache_read", "gap_progress", "deferred_progress"}
FOCUS = {"session_plan", "retry_plan", "retry_read", "gap_fence", "session_read",
         "session_hash", "intervening_review", "review_edges_present", "assessment_read",
         "assessment_prepare", "assessment_step", "assessment_done", "assessment_hash",
         "cache_scope", "cache_proof", "cache_hash"} | DIRECT
FOCUS |= {"deferral_aggregate", "deferral_presence_prepare", "deferral_presence_step", "deferral_presence_schema",
          "deferral_scan_prepare", "deferral_scan_step", "retry_receipt_prepare", "retry_receipt_step",
          "retry_receipt_schema"}

def read_arm(path, done, count, verified):
    # The original reader verifies the event stream's structural and clock
    # invariants. Rewalk each root here to check call paths and exact outcomes.
    groups = {}
    tags = {}
    parents = {}
    totals = collections.defaultdict(collections.Counter)
    cache_results = collections.Counter()
    raw = path.read_bytes()
    for line in raw.decode("ascii").splitlines()[1:]:
        i, parent, tag, detail, rc, _, _, w0, w1, c0, c1 = line.split("\t")
        i, parent, detail, rc, w0, w1, c0, c1 = map(int, (i, parent, detail, rc, w0, w1, c0, c1))
        parents[i] = parent
        tags[i] = tag
        if tag == "extended_progress":
            assert rc == 1 and detail == 0
            assert not parent or tags[parent] == "extended_attention"
            groups[i] = []
        ancestor = parent
        receipt = None
        while ancestor and ancestor not in groups:
            if tags[ancestor] == "assessment_read":
                for row in assessments:
                    if row[0] == ancestor:
                        receipt = row[3]
                        break
            ancestor = parents[ancestor]
        if tag == "slice":
            assessments = []
        if ancestor:
            row = (i, parent, tag, detail, rc, w1 - w0, c1 - c0, receipt)
            groups[ancestor].append(row)
            if tag == "assessment_read":
                assessments.append(row)

    assert len(groups) == count
    for rows in groups.values():
        direct = collections.Counter(tag for _, parent, tag, *_ in rows if parent in groups)
        cache = [row[4] for row in rows if row[2] == "cache_read"]
        assert len(cache) == 1 and cache[0] in (0, 1)
        cache_results[cache[0]] += 1
        expected = {"progress_base": 1, "cache_read": 1}
        if not cache[0]:
            expected.update(gap_progress=1, deferred_progress=1)
        assert direct == expected
        assert [(row[3], row[4]) for row in rows if row[2] == "assessment_read"] == [(0, 1), (done - 1, 1)]
        counts = collections.Counter(row[2] for row in rows)
        for tag in ("session_plan", "session_read", "retry_plan", "intervening_review"):
            assert counts[tag] == 1, (tag, counts)
        for tag, rc in (("assessment_prepare", 0), ("assessment_step", 100),
                        ("assessment_done", 101), ("assessment_hash", 0)):
            assert counts[tag] == 2 and all(row[4] == rc for row in rows if row[2] == tag), tag
        assert counts["cache_proof"] == cache[0]
        assert counts["deferral_aggregate"] == counts["deferral_scan_prepare"] == 1
        assert counts["deferral_scan_step"] == 2
        contained = collections.defaultdict(lambda: [0, 0])
        for _, parent, _, _, _, wall, cpu, _ in rows:
            contained[parent][0] += wall
            contained[parent][1] += cpu
        for i, _, tag, detail, _, wall, cpu, receipt in rows:
            assert tag in FOCUS, tag
            key = tag
            if tag.startswith("assessment_"):
                key += "_tail" if (detail if tag == "assessment_read" else receipt) == 0 else "_predecessor"
            totals[key].update(calls=1, cpu_ns=cpu, wall_ns=wall,
                exclusive_cpu_ns=cpu-contained[i][1], exclusive_wall_ns=wall-contained[i][0])
    outer = verified["scopes"]["extended_progress"]
    assert sum(x["exclusive_cpu_ns"] for x in totals.values()) + outer["exclusive_cpu_ns"] == outer["cpu_ns"]
    assert sum(x["exclusive_wall_ns"] for x in totals.values()) + outer["exclusive_wall_ns"] == outer["wall_ns"]
    return {"events": verified["events"], "sha256": hashlib.sha256(raw).hexdigest(),
            "cache_returns": dict(cache_results), "subscopes": dict(totals), "extended_progress": outer}

def main(root):
    reference = json.loads((root / "selection-readback.json").read_text())
    result = {}
    for cut, values in CUTS.items():
        baseline = (root / cut / ARMS[0] / "before.json").read_bytes()
        result[cut] = {}
        for arm in ARMS:
            p = root / cut / arm
            retained = reference[cut][arm]
            r = retained["result"]
            assert tuple(r[k] for k in STABLE_KEYS) == values
            assert r["count"] == 200 and r["deferred"] == 0 and r["selection_begin_units"] == 1
            assert (p / "before.json").read_bytes() == (p / "after.json").read_bytes() == baseline
            assert not (p / "stderr.log").stat().st_size
            metrics = {"cpu_ns": r["cpu_ns"], "wall_ns": r["wall_ns"]}
            if arm.startswith("profile"):
                metrics.update(read_arm(p / "selection-trace.tsv", r["done"], r["count"], retained["trace"]))
            result[cut][arm] = metrics
    serialized = json.dumps(result, sort_keys=True)
    (root / "extended-progress-readback.json").write_text(serialized + "\n")
    print(serialized)

if __name__ == "__main__":
    main(Path(sys.argv[1]))
