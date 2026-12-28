#!/usr/bin/env python3
"""Compare new original G08 runs against retained timing."""
import hashlib
import io
import json
from pathlib import Path
import statistics
import sys
import tarfile
import zipfile
from collections import defaultdict

from r2_cognitive_host_review import verified_choices

def metrics(stamps):
    stamps = sorted(set(stamps))
    intervals = [b-a for a,b in zip(stamps,stamps[1:])]
    return {"offers":len(stamps),"first_ns":stamps[0],"last_ns":stamps[-1],
            "median_gap_ns":statistics.median(intervals) if intervals else None,
            "longest_gap_ns":max(intervals) if intervals else None}

def inspect(folder, scenario, source):
    receipt = json.loads((folder / "original-matrix.json").read_text())
    artifact = receipt["id"]
    assert type(artifact) is int and artifact > 0
    exact = json.loads((folder / f"{artifact}-readback.json").read_text())
    assert receipt["source"] == source and receipt["scenario"] == scenario + "-review"
    assert receipt["inner"] == exact["inner"] and receipt["exit"] == exact["exit"]
    orig = (folder / "raw" / f'{receipt["id"]}.zip').read_bytes()
    assert len(orig) == receipt["size"]
    assert hashlib.sha256(orig).hexdigest() == receipt["sha"]
    with zipfile.ZipFile(io.BytesIO(orig)) as z:
        assert z.testzip() is None and z.namelist()==["matched.tar.xz"]
        inner=z.read("matched.tar.xz")
    assert hashlib.sha256(inner).hexdigest()==exact["inner"]
    result={}
    with tarfile.open(fileobj=io.BytesIO(inner)) as tar:
        def read(path):
            with tar.extractfile(path) as item:
                return item.read()
        assert read("revision").decode().strip()==source
        assert int(read("exit-status"))==exact["exit"]
        common=json.loads(read("matched/run/common-6/common.json"))
        native_base=common["bootstrap"]["native_base"]
        for layout in ("one-file","three-file","four-file"):
            trace=json.loads(read(f"matched/run/{scenario}-review/{layout}/model-transcript.json"))
            records=trace["records"] if isinstance(trace,dict) else trace
            ids=set()
            for r in records:
                if r["stage"]!="concept_reasoning":
                    continue
                try:
                    request=json.loads(r["request"]["messages"][-1]["content"])
                except (KeyError,TypeError,ValueError):
                    continue
                if isinstance(request,dict) and isinstance(request.get("extended_semantic_review"),dict):
                    ids.add(request.get("candidate"))
            assert len(ids) < 2
            candidate = next(iter(ids), None)
            groups=defaultdict(list)
            choices = verified_choices(records,candidate,native_base,defer=scenario=="deferred") if candidate is not None else ()
            for r, request, stage, answer in choices:
                prefix=f"{r['phase']}/pass-{stage['review_pass']}/"
                if "extended_review" in answer:
                    key="defer" if answer["extended_review"]["kind"]=="defer" else "assessment"
                elif answer.get("extended_retry") is True:
                    key="retry"
                elif "extended_synthesis" in answer:
                    key="synthesis"
                elif "knowledge" in answer:
                    key="adoption"
                else:
                    continue
                stamp=r["request_elapsed_ns"]
                assert type(stamp) is int and stamp>=0
                groups[prefix+key].append(stamp)
            native=exact["layouts"][layout]
            assert native["sanitized"] and native["scenario"]==scenario+"-review"
            result[layout]={"native_status":native["status"],"durable_counts":native["counts"],"stages":{k:metrics(ts) for k,ts in groups.items()}}
    return {"source": source, "original_artifact": receipt["id"], "original_exit": receipt["exit"], "layouts": result}

def main():
    baseline_path, incoming, output = map(Path, sys.argv[1:])
    baseline = json.loads(baseline_path.read_text())
    sources = {
        "full": "64adc3a056ea87445b81c02b06b4899c7a3501bf",
        "deferred": "c1a39a3d763008c0e4b0d61da5e7831fc865f23e",
    }
    result = {}
    for scenario, source in sources.items():
        folder = incoming / f"original-{scenario}-review-san-independent-readback"
        item = inspect(folder, scenario, source)
        item["same_stage_time_deltas"] = {}
        for layout, native in item["layouts"].items():
            latest = baseline[f"latest/{scenario}"][layout]["stages"]
            deltas = {}
            for name, now in native["stages"].items():
                if name not in latest:
                    continue
                old = latest[name]
                # Comparing elapsed time to the last offer at different
                # coverage can reward a truncated run. Always report counts.
                entry = {"previous_count": old["offers"], "current_count": now["offers"]}
                if old["offers"] == now["offers"]:
                    entry["offer_span_delta_ns"] = (now["last_ns"] - now["first_ns"]) - (old["last_ns"] - old["first_ns"])
                if old["median_gap_ns"] is not None and now["median_gap_ns"] is not None:
                    entry["median_gap_delta_ns"] = now["median_gap_ns"] - old["median_gap_ns"]
                deltas[name] = entry
            item["same_stage_time_deltas"][layout] = deltas
        optional = folder / "worker-pressure-verification.json"
        if optional.exists():
            item["whole_worker_pressure"] = json.loads(optional.read_text())
        result[scenario] = item
    output.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")

if __name__ == "__main__":
    main()
