import Counter, defaultdict
from pathlib import Path
import json
import re
import statistics
import sys
import zipfile

def trace(lines, prefix):
    return [{k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", line)}
            for line in lines if line.startswith(f"[G08 {prefix}]")]

def analyze(archive, arm):
    base = f"{arm}/four-file/"
    report = json.loads(archive.read(base+"overlap-result.json"))
    clock = json.loads(archive.read(base+"scoped-clock.json"))
    requests = json.loads(archive.read(base+"model-transcript.json"))["records"]
    events = []
    for item in requests:
        if item["phase"] != "restart_process" or item["stage"] != "concept_reasoning" or item["response"] is None:
            continue
        payload = json.loads(item["request"]["messages"][-1]["content"]).get("extended_semantic_review")
        if payload and payload.get("review_pass")==1 and payload.get("next_native_event") in range(36,44):
            events.append((payload["next_native_event"], item["request_elapsed_ns"]+clock["started_ns"]))
    assert [i for i, _ in events] == list(range(36,44))
    lines = archive.read(base+"phase-1.log").decode().splitlines()
    dispatch = trace(lines, "Native Dispatch")
    writes = trace(lines, "Writer Stage")
    counts = Counter((item["phase"], item["stage"]) for item in requests)
    lanes = defaultdict(lambda: Counter())
    outcomes = defaultdict(list)
    windows = []
    for (seq, begin), (_, end) in zip(events, events[1:]):
        window = report["windows"][seq - 36]
        active = [d for d in dispatch if begin <= d["begin"] < end]
        for work in active:
            key = f'{work["outer"]}/{work["recurrent"]}'
            lanes[key].update(visits=1, dispatch_ns=work["end"]-work["begin"])
        local_counts = Counter()
        for w in writes:
            if not (begin <= w["begin"] and w["end"] <= end):
                continue
            owners = [d for d in active if d["begin"] <= w["begin"] and w["end"] <= d["end"]]
            assert len(owners) <= 1
            key = f'{owners[0]["outer"]}/{owners[0]["recurrent"]}' if owners else "outside_dispatch"
            size = 0 if w["first"] == 0 else w["last"]-w["first"]+1
            tag = "local" if w["local_only"] else "bounded" if w["bounded"] else "fallback"
            row = (key, tag, size)
            outcomes[row].append({p: w[b]-w[a] for p,a,b in (
                ("reserve","begin","reserved"),("auth","reserved","authenticated"),
                ("stage","authenticated","staged"),("preview","staged","previewed"),
                ("validate","previewed","validated"),("next_cut","validated","next_cut"),
                ("commit","next_cut","commit"),("release","commit","end"))})
            local_counts[f"{key}/{tag}"] += 1
        windows.append({"start_event":seq,"elapsed_s":window["elapsed_s"],
                        "requested_pause_ms":sum(int(k)*v for k,v in window["sleep_requested"].items()),
                        "measured_sleep_ms":window["sleep_ms"],"tick_ms":window["tick_ms"],
                        "source_moves":window["source_moves"],"source_debt":window["source_move_debt"],
                        "formation_count":len(window["formation"]),"writers":dict(local_counts)})
    return {"windows":windows, "lanes":dict(lanes),
            "request_counts":{"/".join(k):v for k,v in sorted(counts.items())},
            "writer_categories":{f"{lane}/{tag}/{size}":{"n":len(rows),
                "mean_ns":{key:statistics.mean(row[key] for row in rows) for key in rows[0]}}
                for (lane,tag,size), rows in sorted(outcomes.items())}}

root = Path(sys.argv[1])
results = {}
for id in (18207259085,18207188736):
    with zipfile.ZipFile(root/f"{id}.zip") as archive:
        results[id] = {arm:analyze(archive,arm) for arm in ("control","preview")}
(root/"early-attribution.json").write_text(json.dumps(results,indent=2,sort_keys=True)+"\n")
for id, arms in results.items():
    for arm, data in arms.items():
        print(id, arm, data["request_counts"], "sleep", round(sum(w["measured_sleep_ms"] for w in data["windows"])/1000,3),
              "source-debt", [w["source_debt"] for w in data["windows"]])
        print("lanes", {k:(v["visits"],round(v["dispatch_ns"]/1e9,3)) for k,v in data["lanes"].items()})
        print("writes", {k:(v["n"],round(v["mean_ns"]["stage"]/1e6,3),round(v["mean_ns"]["preview"]/1e6,3))
                        for k,v in data["writer_categories"].items()})
