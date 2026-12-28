"""Compare all retained original G08 review offer chronologies in four pinned archives."""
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

TABLE = {
    ("previous","full"): (17963126763,"1421ba39edb2a8d79e23feac81fd8da50143666e826a8fb6110ca9e9f2e33225","cbcd6a87578ccdd6708da38e533561fc47682d44"),
    ("previous","deferred"): (17963376537,"82a4733797c46be4a4694ce349c0215aecec9ce57d49de1e9de082e5e5290e81","6dee734ed4380f763e4fb5da3f8b1b6ce6eefff7"),
    ("latest","full"): (18003698225,"049b0064f47e38636182ce20a97c3c3f3cff6f64ff6451aaea5db6f425ab384f","f1c484e599cc0ecd312db2026e3d40c6627a2fa9"),
    ("latest","deferred"): (18004823054,"52df872f3e73feb8b3a951ed0b4f5704e089010b5ee359898f191f4322f9b9eb","fac5bc9a55024bba014a1bd46404b617831bee88"),
}
EVIDENCE=Path("docs/cognitive-integration/evidence")
ROOTS={
    "previous": EVIDENCE/"continuation-g08-prepared-owner-matrices/raw",
    "latest": EVIDENCE/"continuation-g08-extended-reuse-matrices/raw-corrected",
}

def metrics(stamps):
    stamps = sorted(set(stamps))
    intervals = [b-a for a,b in zip(stamps,stamps[1:])]
    return {"offers":len(stamps),"first_ns":stamps[0],"last_ns":stamps[-1],
            "median_gap_ns":statistics.median(intervals) if intervals else None,
            "longest_gap_ns":max(intervals) if intervals else None}

def inspect(which, scenario, identity):
    number, dig, source = identity
    folder=ROOTS[which]/f"original-{scenario}-review-san-independent-readback"
    orig=(folder/"raw"/f"{number}.zip").read_bytes()
    assert hashlib.sha256(orig).hexdigest()==dig
    exact=json.loads((folder/f"{number}-readback.json").read_text())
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
            candidate, = ids
            groups=defaultdict(list)
            for r, request, stage, answer in verified_choices(records,candidate,native_base,defer=scenario=="deferred"):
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
            assert groups
            native=exact["layouts"][layout]
            assert native["sanitized"] and native["scenario"]==scenario+"-review"
            result[layout]={"native_status":native["status"],"durable_counts":native["counts"],"stages":{k:metrics(ts) for k,ts in groups.items()}}
    return result

out={}
for (which,scenario),identity in TABLE.items():
    out[f"{which}/{scenario}"]=inspect(which,scenario,identity)
Path(sys.argv[1]).write_text(json.dumps(out,indent=2,sort_keys=True)+"\n")
for arm, values in out.items():
    for layout,x in values.items():
        print(arm,layout,json.dumps(x["stages"],sort_keys=True))
